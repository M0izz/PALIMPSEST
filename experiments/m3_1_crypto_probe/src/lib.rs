#![no_std]

//! Isolated M3.1.0 cryptographic feasibility prototype for PALIMPSEST.
//!
//! Validates HKDF-SHA256 domain separation, AES-256-GCM-SIV in-place chunk
//! encryption/authentication, empty-plaintext metadata authentication, full-slice
//! synthetic collateral validation, and explicit secret zeroization without
//! heap allocation or upstream runtime modifications.

use aes_gcm_siv::aead::generic_array::GenericArray;
use aes_gcm_siv::aead::AeadInPlace;
use aes_gcm_siv::{Aes256GcmSiv, KeyInit, Nonce, Tag};
use hkdf::Hkdf;
use sha2::{Digest, Sha256};
use subtle::ConstantTimeEq;
use zeroize::{Zeroize, Zeroizing};

/// Protocol / format constants matching M3.0.3/M3.0.4 design contract.
pub const PAL_CKPT_V2_MAGIC: u32 = 0x5041_4C32; // "PAL2"
pub const PAL_CKPT_V2_VERSION: u16 = 2;
pub const PAL_SEC_MAX_CHUNK_BYTES: usize = 3968;
pub const PAL_ERA_VALUE_U8: u8 = 0x03;

/// Fixed 28-byte AAD layout serialized in canonical little-endian byte order.
pub const PAL_CHUNK_AAD_LEN: usize = 28;
/// Fixed 48-byte Commit Footer AAD layout.
pub const PAL_COMMIT_AAD_LEN: usize = 48;

#[derive(Copy, Clone, Debug, Eq, PartialEq)]
pub enum PalProbeError {
    CollateralInvalid,
    InvalidArgument,
    VersionMismatch,
    AuthFailed,
    CryptoFailure,
}

#[derive(Copy, Clone, Debug, Eq, PartialEq)]
pub struct ChunkMetadata {
    pub magic: u32,
    pub version: u16,
    pub slot_idx: u8,
    pub reserved: u8,
    pub epoch: u32,
    pub commit_seq: u64,
    pub chunk_idx: u16,
    pub plain_len: u16,
    pub total_chunks: u16,
    pub pad: u16,
}

impl ChunkMetadata {
    pub fn to_aad_bytes(&self) -> [u8; PAL_CHUNK_AAD_LEN] {
        let mut out = [0u8; PAL_CHUNK_AAD_LEN];
        out[0..4].copy_from_slice(&self.magic.to_le_bytes());
        out[4..6].copy_from_slice(&self.version.to_le_bytes());
        out[6] = self.slot_idx;
        out[7] = self.reserved;
        out[8..12].copy_from_slice(&self.epoch.to_le_bytes());
        out[12..20].copy_from_slice(&self.commit_seq.to_le_bytes());
        out[20..22].copy_from_slice(&self.chunk_idx.to_le_bytes());
        out[22..24].copy_from_slice(&self.plain_len.to_le_bytes());
        out[24..26].copy_from_slice(&self.total_chunks.to_le_bytes());
        out[26..28].copy_from_slice(&self.pad.to_le_bytes());
        out
    }

    pub fn nonce_bytes(&self) -> [u8; 12] {
        let mut n = [0u8; 12];
        n[0..4].copy_from_slice(&self.epoch.to_le_bytes());
        n[4..8].copy_from_slice(&(self.commit_seq as u32).to_le_bytes());
        n[8..10].copy_from_slice(&self.chunk_idx.to_le_bytes());
        n[10] = self.slot_idx;
        n[11] = 0x01; // chunk domain tag inside nonce
        n
    }
}

/// Purpose-separated keys derived strictly inside trusted memory.
#[derive(Zeroize)]
#[zeroize(drop)]
pub struct DerivedPurposeKeys {
    pub pal_id: [u8; 32],
    pub ckpt_enc: [u8; 32],
    pub ckpt_auth: [u8; 32],
    pub pub_tag: [u8; 16],
}

#[derive(Zeroize)]
#[zeroize(drop)]
pub struct CommitSubkeys {
    pub k_tx: [u8; 32],
    pub k_commit: [u8; 32],
}

/// Constant-time check ensuring every 32-byte slot is non-erased, non-zero,
/// non-0xFF, and not strictly checkerboard {0x00, 0xFF}.
fn is_slot_valid_ct(slot: &[u8; 32]) -> bool {
    let mut is_all_zero = 1u8;
    let mut is_all_erase = 1u8;
    let mut is_all_ff = 1u8;
    let mut is_checker = 1u8;

    let mut i = 0usize;
    while i < 32 {
        let b = slot[i];
        is_all_zero &= b.ct_eq(&0x00u8).unwrap_u8();
        is_all_erase &= b.ct_eq(&PAL_ERA_VALUE_U8).unwrap_u8();
        is_all_ff &= b.ct_eq(&0xFFu8).unwrap_u8();
        let b_is_z_or_ff = b.ct_eq(&0x00u8).unwrap_u8() | b.ct_eq(&0xFFu8).unwrap_u8();
        is_checker &= b_is_z_or_ff;
        i += 1;
    }

    (is_all_zero | is_all_erase | is_all_ff | is_checker) == 0
}

pub fn validate_synthetic_collateral(
    secret_96b: &[u8; 96],
    public_32b: &[u8; 32],
    oem_mode: u32,
) -> Result<(), PalProbeError> {
    if oem_mode == 0 {
        return Err(PalProbeError::CollateralInvalid);
    }

    let mut ok = 1u8;
    let mut slot = Zeroizing::new([0u8; 32]);
    for chunk_idx in 0..3usize {
        slot.copy_from_slice(&secret_96b[chunk_idx * 32..(chunk_idx + 1) * 32]);
        ok &= u8::from(is_slot_valid_ct(&slot));
    }
    slot.copy_from_slice(public_32b);
    ok &= u8::from(is_slot_valid_ct(&slot));

    if ok == 1u8 {
        Ok(())
    } else {
        Err(PalProbeError::CollateralInvalid)
    }
}

pub fn derive_purpose_keys(
    secret_96b: &[u8; 96],
    public_32b: &[u8; 32],
    uuid_32b: &[u8; 32],
    cp_id_32b: &[u8; 32],
    boot1_receipts_128b: &[u8; 128],
    oem_mode: u32,
    dev_mode: u32,
) -> Result<DerivedPurposeKeys, PalProbeError> {
    validate_synthetic_collateral(secret_96b, public_32b, oem_mode)?;

    let mut salt = [0u8; 64];
    salt[0..32].copy_from_slice(uuid_32b);
    salt[32..64].copy_from_slice(cp_id_32b);

    let mut receipts_hasher = Sha256::new();
    receipts_hasher.update(boot1_receipts_128b);
    receipts_hasher.update(public_32b);
    let receipts_digest = receipts_hasher.finalize();

    // CTX length: 18 ("palimpsest-sec-v1|") + 1 + 1 + 32 = 52 bytes
    let mut ctx = [0u8; 52];
    ctx[0..18].copy_from_slice(b"palimpsest-sec-v1|");
    ctx[18] = u8::from(dev_mode != 0);
    ctx[19] = u8::from(oem_mode != 0);
    ctx[20..52].copy_from_slice(&receipts_digest);

    let hk = Hkdf::<Sha256>::new(Some(&salt), secret_96b);

    let mut out = DerivedPurposeKeys {
        pal_id: [0u8; 32],
        ckpt_enc: [0u8; 32],
        ckpt_auth: [0u8; 32],
        pub_tag: [0u8; 16],
    };

    expand_labeled(&hk, b"palimpsest-v1|app-id|", &ctx, &mut out.pal_id)?;
    expand_labeled(&hk, b"palimpsest-v1|ckpt-enc|", &ctx, &mut out.ckpt_enc)?;
    expand_labeled(&hk, b"palimpsest-v1|ckpt-auth|", &ctx, &mut out.ckpt_auth)?;

    let mut pub_hasher = Sha256::new();
    pub_hasher.update(b"pub-id-v1");
    pub_hasher.update(out.pal_id);
    let pub_digest = pub_hasher.finalize();
    out.pub_tag.copy_from_slice(&pub_digest[0..16]);

    Ok(out)
}

fn expand_labeled(
    hk: &Hkdf<Sha256>,
    label: &[u8],
    ctx: &[u8; 52],
    out: &mut [u8; 32],
) -> Result<(), PalProbeError> {
    let info_slices = [label, &ctx[..]];
    hk.expand_multi_info(&info_slices, out)
        .map_err(|_| PalProbeError::CryptoFailure)
}

pub fn derive_commit_subkeys(
    keys: &DerivedPurposeKeys,
    epoch: u32,
    commit_seq: u64,
) -> Result<CommitSubkeys, PalProbeError> {
    let mut nonce_ctx = [0u8; 12];
    nonce_ctx[0..4].copy_from_slice(&epoch.to_le_bytes());
    nonce_ctx[4..12].copy_from_slice(&commit_seq.to_le_bytes());

    let mut sub = CommitSubkeys {
        k_tx: [0u8; 32],
        k_commit: [0u8; 32],
    };

    let hk_enc = Hkdf::<Sha256>::from_prk(&keys.ckpt_enc).map_err(|_| PalProbeError::CryptoFailure)?;
    hk_enc
        .expand_multi_info(&[b"gcm-siv-chunk-v1|", &nonce_ctx], &mut sub.k_tx)
        .map_err(|_| PalProbeError::CryptoFailure)?;

    let hk_auth = Hkdf::<Sha256>::from_prk(&keys.ckpt_auth).map_err(|_| PalProbeError::CryptoFailure)?;
    hk_auth
        .expand_multi_info(&[b"gcm-siv-commit-v1|", &nonce_ctx], &mut sub.k_commit)
        .map_err(|_| PalProbeError::CryptoFailure)?;

    Ok(sub)
}

pub fn seal_chunk_in_place(
    k_tx: &[u8; 32],
    meta: &ChunkMetadata,
    buf: &mut [u8],
) -> Result<[u8; 16], PalProbeError> {
    if meta.magic != PAL_CKPT_V2_MAGIC {
        return Err(PalProbeError::InvalidArgument);
    }
    if meta.version != PAL_CKPT_V2_VERSION {
        return Err(PalProbeError::VersionMismatch);
    }
    if buf.len() > PAL_SEC_MAX_CHUNK_BYTES || usize::from(meta.plain_len) != buf.len() {
        return Err(PalProbeError::InvalidArgument);
    }

    let aad = meta.to_aad_bytes();
    let nonce_raw = meta.nonce_bytes();
    let cipher = Aes256GcmSiv::new(GenericArray::from_slice(k_tx));
    let nonce = Nonce::from_slice(&nonce_raw);

    let tag = cipher
        .encrypt_in_place_detached(nonce, &aad, buf)
        .map_err(|_| PalProbeError::CryptoFailure)?;

    let mut out_tag = [0u8; 16];
    out_tag.copy_from_slice(tag.as_slice());
    Ok(out_tag)
}

pub fn open_chunk_in_place(
    k_tx: &[u8; 32],
    meta: &ChunkMetadata,
    buf: &mut [u8],
    tag: &[u8; 16],
) -> Result<(), PalProbeError> {
    if meta.magic != PAL_CKPT_V2_MAGIC {
        return Err(PalProbeError::InvalidArgument);
    }
    if meta.version != PAL_CKPT_V2_VERSION {
        return Err(PalProbeError::VersionMismatch);
    }
    if buf.len() > PAL_SEC_MAX_CHUNK_BYTES || usize::from(meta.plain_len) != buf.len() {
        return Err(PalProbeError::InvalidArgument);
    }

    let aad = meta.to_aad_bytes();
    let nonce_raw = meta.nonce_bytes();
    let cipher = Aes256GcmSiv::new(GenericArray::from_slice(k_tx));
    let nonce = Nonce::from_slice(&nonce_raw);
    let gcm_tag = Tag::from_slice(tag);

    cipher
        .decrypt_in_place_detached(nonce, &aad, buf, gcm_tag)
        .map_err(|_| PalProbeError::AuthFailed)
}

pub fn build_commit_aad(
    version: u16,
    slot_idx: u8,
    epoch: u32,
    commit_seq: u64,
    transcript_sha256: &[u8; 32],
) -> [u8; PAL_COMMIT_AAD_LEN] {
    let mut aad = [0u8; PAL_COMMIT_AAD_LEN];
    aad[0..2].copy_from_slice(&version.to_le_bytes());
    aad[2] = slot_idx;
    aad[3] = 0xAA;
    aad[4..8].copy_from_slice(&epoch.to_le_bytes());
    aad[8..16].copy_from_slice(&commit_seq.to_le_bytes());
    aad[16..48].copy_from_slice(transcript_sha256);
    aad
}

pub fn commit_nonce(epoch: u32, commit_seq: u64, slot_idx: u8) -> [u8; 12] {
    let mut n = [0u8; 12];
    n[0..4].copy_from_slice(&epoch.to_le_bytes());
    n[4..8].copy_from_slice(&(commit_seq as u32).to_le_bytes());
    n[8] = slot_idx;
    n[9..12].copy_from_slice(b"CMT");
    n
}

/// Empty-plaintext AEAD tag authenticating checkpoint metadata and SHA-256 transcript.
pub fn seal_commit_metadata(
    k_commit: &[u8; 32],
    version: u16,
    slot_idx: u8,
    epoch: u32,
    commit_seq: u64,
    transcript_sha256: &[u8; 32],
) -> Result<[u8; 16], PalProbeError> {
    if version != PAL_CKPT_V2_VERSION {
        return Err(PalProbeError::VersionMismatch);
    }
    let aad = build_commit_aad(version, slot_idx, epoch, commit_seq, transcript_sha256);
    let nonce_raw = commit_nonce(epoch, commit_seq, slot_idx);
    let cipher = Aes256GcmSiv::new(GenericArray::from_slice(k_commit));
    let mut empty = [];
    let tag = cipher
        .encrypt_in_place_detached(Nonce::from_slice(&nonce_raw), &aad, &mut empty)
        .map_err(|_| PalProbeError::CryptoFailure)?;
    let mut out = [0u8; 16];
    out.copy_from_slice(tag.as_slice());
    Ok(out)
}

pub fn verify_commit_metadata(
    k_commit: &[u8; 32],
    version: u16,
    slot_idx: u8,
    epoch: u32,
    commit_seq: u64,
    transcript_sha256: &[u8; 32],
    tag: &[u8; 16],
) -> Result<(), PalProbeError> {
    if version != PAL_CKPT_V2_VERSION {
        return Err(PalProbeError::VersionMismatch);
    }
    let aad = build_commit_aad(version, slot_idx, epoch, commit_seq, transcript_sha256);
    let nonce_raw = commit_nonce(epoch, commit_seq, slot_idx);
    let cipher = Aes256GcmSiv::new(GenericArray::from_slice(k_commit));
    let mut empty = [];
    cipher
        .decrypt_in_place_detached(
            Nonce::from_slice(&nonce_raw),
            &aad,
            &mut empty,
            Tag::from_slice(tag),
        )
        .map_err(|_| PalProbeError::AuthFailed)
}
