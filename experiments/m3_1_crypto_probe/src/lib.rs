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

pub mod crash_model;

/// Protocol / format constants matching M3.0.3/M3.0.4 design contract.
pub const PAL_CKPT_V2_MAGIC: u32 = 0x5041_4C32; // "PAL2"
pub const PAL_CKPT_V2_VERSION: u16 = 2;
pub const PAL_SEC_MAX_CHUNK_BYTES: usize = 3968;
pub const PAL_ERA_VALUE_U8: u8 = 0x03;

/// Hardened M3.1.1 protocol bounds (preserving existing 12-byte wire nonces).
pub const PAL_MAX_SLOTS: u8 = 2;
pub const PAL_MAX_CHUNKS_PER_SLOT: u16 = 32;
pub const PAL_MAX_SLOT_PLAINTEXT_BYTES: u32 = (PAL_MAX_CHUNKS_PER_SLOT as u32) * (PAL_SEC_MAX_CHUNK_BYTES as u32);
pub const PAL_MIN_COMMIT_SEQ: u64 = 1;
/// Highest commit sequence encodable in the 32-bit `commit_seq_lo_le32` nonce field
/// without silent truncation or wraparound within an epoch.
pub const PAL_MAX_EPOCH_COMMIT_SEQ: u64 = u32::MAX as u64;
/// Upstream Baochip OWC limit (`ONEWAY_MAX_VALUE = 10_000` in `acram.rs:27-28`).
pub const PAL_APP_OWC_MAX_EPOCH: u32 = 10_000;

/// Domain tag for canonical M3.1.1 commit transcript hashing.
pub const PAL_COMMIT_TRANSCRIPT_MAGIC: [u8; 8] = *b"PAL2TRN1";
pub const PAL_CKPT_FLAG_NONE: u32 = 0;
pub const PAL_CKPT_FLAG_EPOCH_BUMP: u32 = 1 << 0;
pub const PAL_CKPT_KNOWN_FLAGS_MASK: u32 = PAL_CKPT_FLAG_EPOCH_BUMP;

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
    InvalidSequence,
    SequenceExhausted,
    EpochRejected,
    NonceReusePrevented,
}

/// Validates a commit sequence against the 32-bit per-epoch nonce domain.
/// Rejects `0` (malformed / uninitialized) and any `commit_seq > u32::MAX`
/// before low-32-bit truncation can wrap to a previously used nonce.
pub fn validate_epoch_sequence(commit_seq: u64) -> Result<u32, PalProbeError> {
    if commit_seq < PAL_MIN_COMMIT_SEQ {
        return Err(PalProbeError::InvalidSequence);
    }
    if commit_seq > PAL_MAX_EPOCH_COMMIT_SEQ {
        return Err(PalProbeError::SequenceExhausted);
    }
    Ok(commit_seq as u32)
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

    /// Checked 12-byte chunk nonce builder rejecting `slot_idx >= 2`, `commit_seq == 0`,
    /// or `commit_seq > u32::MAX` (no silent 64->32 truncation).
    pub fn checked_nonce_bytes(&self) -> Result<[u8; 12], PalProbeError> {
        if self.slot_idx >= PAL_MAX_SLOTS {
            return Err(PalProbeError::InvalidArgument);
        }
        let seq_lo = validate_epoch_sequence(self.commit_seq)?;
        let mut n = [0u8; 12];
        n[0..4].copy_from_slice(&self.epoch.to_le_bytes());
        n[4..8].copy_from_slice(&seq_lo.to_le_bytes());
        n[8..10].copy_from_slice(&self.chunk_idx.to_le_bytes());
        n[10] = self.slot_idx;
        n[11] = 0x01;
        Ok(n)
    }

    fn validate_common(&self, buf_len: usize) -> Result<(), PalProbeError> {
        if self.magic != PAL_CKPT_V2_MAGIC {
            return Err(PalProbeError::InvalidArgument);
        }
        if self.version != PAL_CKPT_V2_VERSION {
            return Err(PalProbeError::VersionMismatch);
        }
        if self.slot_idx >= PAL_MAX_SLOTS || self.reserved != 0 || self.pad != 0 {
            return Err(PalProbeError::InvalidArgument);
        }
        validate_epoch_sequence(self.commit_seq)?;
        if buf_len > PAL_SEC_MAX_CHUNK_BYTES || usize::from(self.plain_len) != buf_len {
            return Err(PalProbeError::InvalidArgument);
        }
        Ok(())
    }
}

/// Purpose-separated keys derived strictly inside trusted memory.
#[derive(Clone, Zeroize)]
#[zeroize(drop)]
pub struct DerivedPurposeKeys {
    pub pal_id: [u8; 32],
    pub ckpt_enc: [u8; 32],
    pub ckpt_auth: [u8; 32],
    pub pub_tag: [u8; 16],
}

/// Optional epoch-scoped intermediate keys bound explicitly to `epoch_le32`.
/// Note: in M3.0.4/M3.1.0, `DerivedPurposeKeys` (`ckpt_enc`, `ckpt_auth`) are
/// static across epochs while `CommitSubkeys` (`k_tx`, `k_commit`) bind `epoch`.
#[derive(Zeroize)]
#[zeroize(drop)]
pub struct EpochPurposeKeys {
    pub epoch: u32,
    pub epoch_enc: [u8; 32],
    pub epoch_auth: [u8; 32],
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

/// Derives explicit epoch-scoped keys from the root purpose keys.
pub fn derive_epoch_keys(
    keys: &DerivedPurposeKeys,
    epoch: u32,
) -> Result<EpochPurposeKeys, PalProbeError> {
    let ep_le = epoch.to_le_bytes();
    let mut out = EpochPurposeKeys {
        epoch,
        epoch_enc: [0u8; 32],
        epoch_auth: [0u8; 32],
    };
    let hk_enc =
        Hkdf::<Sha256>::from_prk(&keys.ckpt_enc).map_err(|_| PalProbeError::CryptoFailure)?;
    hk_enc
        .expand_multi_info(&[b"palimpsest-v1|epoch-enc|", &ep_le], &mut out.epoch_enc)
        .map_err(|_| PalProbeError::CryptoFailure)?;

    let hk_auth =
        Hkdf::<Sha256>::from_prk(&keys.ckpt_auth).map_err(|_| PalProbeError::CryptoFailure)?;
    hk_auth
        .expand_multi_info(&[b"palimpsest-v1|epoch-auth|", &ep_le], &mut out.epoch_auth)
        .map_err(|_| PalProbeError::CryptoFailure)?;

    Ok(out)
}

pub fn derive_commit_subkeys(
    keys: &DerivedPurposeKeys,
    epoch: u32,
    commit_seq: u64,
) -> Result<CommitSubkeys, PalProbeError> {
    validate_epoch_sequence(commit_seq)?;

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
    meta.validate_common(buf.len())?;
    if meta.total_chunks == 0
        || meta.total_chunks > PAL_MAX_CHUNKS_PER_SLOT
        || meta.chunk_idx >= meta.total_chunks
    {
        return Err(PalProbeError::InvalidArgument);
    }

    let aad = meta.to_aad_bytes();
    let nonce_raw = meta.checked_nonce_bytes()?;
    let cipher = Aes256GcmSiv::new(GenericArray::from_slice(k_tx));
    let nonce = Nonce::from_slice(&nonce_raw);

    let tag = cipher
        .encrypt_in_place_detached(nonce, &aad, buf)
        .map_err(|_| PalProbeError::CryptoFailure)?;

    let mut out_tag = [0u8; 16];
    out_tag.copy_from_slice(tag.as_slice());
    Ok(out_tag)
}

/// Decrypts and authenticates a checkpoint chunk in place.
/// Fail-closed guarantee: EVERY error path explicitly zeroizes `buf` before
/// returning so unauthenticated CTR output or stale buffer contents cannot
/// leak across an IPC boundary.
pub fn open_chunk_in_place(
    k_tx: &[u8; 32],
    meta: &ChunkMetadata,
    buf: &mut [u8],
    tag: &[u8; 16],
) -> Result<(), PalProbeError> {
    if let Err(e) = meta.validate_common(buf.len()) {
        buf.zeroize();
        return Err(e);
    }

    let nonce_raw = match meta.checked_nonce_bytes() {
        Ok(n) => n,
        Err(e) => {
            buf.zeroize();
            return Err(e);
        }
    };
    let aad = meta.to_aad_bytes();
    let cipher = Aes256GcmSiv::new(GenericArray::from_slice(k_tx));
    let nonce = Nonce::from_slice(&nonce_raw);
    let gcm_tag = Tag::from_slice(tag);

    if cipher
        .decrypt_in_place_detached(nonce, &aad, buf, gcm_tag)
        .is_err()
    {
        buf.zeroize();
        return Err(PalProbeError::AuthFailed);
    }

    if meta.total_chunks == 0
        || meta.total_chunks > PAL_MAX_CHUNKS_PER_SLOT
        || meta.chunk_idx >= meta.total_chunks
    {
        buf.zeroize();
        return Err(PalProbeError::InvalidArgument);
    }

    Ok(())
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

pub fn checked_commit_nonce(
    epoch: u32,
    commit_seq: u64,
    slot_idx: u8,
) -> Result<[u8; 12], PalProbeError> {
    if slot_idx >= PAL_MAX_SLOTS {
        return Err(PalProbeError::InvalidArgument);
    }
    let seq_lo = validate_epoch_sequence(commit_seq)?;
    let mut n = [0u8; 12];
    n[0..4].copy_from_slice(&epoch.to_le_bytes());
    n[4..8].copy_from_slice(&seq_lo.to_le_bytes());
    n[8] = slot_idx;
    n[9..12].copy_from_slice(b"CMT");
    Ok(n)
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
    let nonce_raw = checked_commit_nonce(epoch, commit_seq, slot_idx)?;
    let aad = build_commit_aad(version, slot_idx, epoch, commit_seq, transcript_sha256);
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
    let nonce_raw = checked_commit_nonce(epoch, commit_seq, slot_idx)?;
    let aad = build_commit_aad(version, slot_idx, epoch, commit_seq, transcript_sha256);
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

/// Complete canonical commit metadata fields folded into `T_slot` so every
/// interpretation and recovery-affecting field is cryptographically bound.
#[derive(Copy, Clone, Debug, Eq, PartialEq)]
pub struct CommitHeaderMetadata {
    pub magic: u32,
    pub version: u16,
    pub slot_idx: u8,
    pub reserved: u8,
    pub epoch: u32,
    pub commit_seq: u64,
    pub tick: u32,
    pub total_payload_len: u32,
    pub total_chunks: u16,
    pub pad: u16,
    pub plain_crc32: u32,
    pub recovery_flags: u32,
}

impl CommitHeaderMetadata {
    pub fn validate(&self) -> Result<(), PalProbeError> {
        if self.magic != PAL_CKPT_V2_MAGIC {
            return Err(PalProbeError::InvalidArgument);
        }
        if self.version != PAL_CKPT_V2_VERSION {
            return Err(PalProbeError::VersionMismatch);
        }
        if self.slot_idx >= PAL_MAX_SLOTS || self.reserved != 0 || self.pad != 0 {
            return Err(PalProbeError::InvalidArgument);
        }
        validate_epoch_sequence(self.commit_seq)?;
        if self.total_chunks == 0 || self.total_chunks > PAL_MAX_CHUNKS_PER_SLOT {
            return Err(PalProbeError::InvalidArgument);
        }
        if self.total_payload_len > PAL_MAX_SLOT_PLAINTEXT_BYTES {
            return Err(PalProbeError::InvalidArgument);
        }
        if (self.recovery_flags & !PAL_CKPT_KNOWN_FLAGS_MASK) != 0 {
            return Err(PalProbeError::InvalidArgument);
        }
        Ok(())
    }

    fn init_transcript_hasher(&self) -> Sha256 {
        let mut h = Sha256::new();
        h.update(PAL_COMMIT_TRANSCRIPT_MAGIC);
        h.update(self.magic.to_le_bytes());
        h.update(self.version.to_le_bytes());
        h.update([self.slot_idx, self.reserved]);
        h.update(self.epoch.to_le_bytes());
        h.update(self.commit_seq.to_le_bytes());
        h.update(self.tick.to_le_bytes());
        h.update(self.total_payload_len.to_le_bytes());
        h.update(self.total_chunks.to_le_bytes());
        h.update(self.pad.to_le_bytes());
        h.update(self.plain_crc32.to_le_bytes());
        h.update(self.recovery_flags.to_le_bytes());
        h
    }
}

/// Deterministically computes the commit transcript digest binding header metadata,
/// per-chunk index/length pairs, and every chunk AEAD tag.
pub fn compute_commit_transcript(
    hdr: &CommitHeaderMetadata,
    chunk_entries: &[(u16, u16, [u8; 16])],
) -> Result<[u8; 32], PalProbeError> {
    hdr.validate()?;
    if chunk_entries.len() != usize::from(hdr.total_chunks) {
        return Err(PalProbeError::InvalidArgument);
    }

    let mut h = hdr.init_transcript_hasher();
    let mut sum_len: u32 = 0;
    for (expected_idx, &(chunk_idx, plain_len, ref tag)) in chunk_entries.iter().enumerate() {
        if usize::from(chunk_idx) != expected_idx || usize::from(plain_len) > PAL_SEC_MAX_CHUNK_BYTES {
            return Err(PalProbeError::InvalidArgument);
        }
        sum_len = sum_len
            .checked_add(u32::from(plain_len))
            .ok_or(PalProbeError::InvalidArgument)?;
        h.update(chunk_idx.to_le_bytes());
        h.update(plain_len.to_le_bytes());
        h.update(tag);
    }
    if sum_len != hdr.total_payload_len {
        return Err(PalProbeError::InvalidArgument);
    }
    Ok(h.finalize().into())
}

#[derive(Zeroize)]
#[zeroize(drop)]
struct ActiveCommitTx {
    slot_idx: u8,
    epoch: u32,
    commit_seq: u64,
    total_chunks: u16,
    total_payload_len: u32,
    next_chunk_idx: u16,
    bytes_sealed: u32,
    commit_sealed: bool,
    subkeys: CommitSubkeys,
    #[zeroize(skip)]
    transcript_hasher: Sha256,
}

/// Fail-closed stateful sequence, epoch, and nonce-uniqueness session controller
/// modeling trusted PID 3 `PalSec` commit/recovery discipline.
#[derive(Zeroize)]
#[zeroize(drop)]
pub struct PalSecSession {
    keys: DerivedPurposeKeys,
    active_epoch: u32,
    min_accepted_epoch: u32,
    max_epoch: u32,
    last_issued_seq: u64,
    active_tx: Option<ActiveCommitTx>,
}

impl PalSecSession {
    pub fn new(
        keys: DerivedPurposeKeys,
        initial_epoch: u32,
        min_accepted_epoch: u32,
        recovered_seq_in_epoch: u64,
    ) -> Result<Self, PalProbeError> {
        Self::new_with_epoch_limit(
            keys,
            initial_epoch,
            min_accepted_epoch,
            PAL_APP_OWC_MAX_EPOCH,
            recovered_seq_in_epoch,
        )
    }

    pub fn new_with_epoch_limit(
        keys: DerivedPurposeKeys,
        initial_epoch: u32,
        min_accepted_epoch: u32,
        max_epoch: u32,
        recovered_seq_in_epoch: u64,
    ) -> Result<Self, PalProbeError> {
        if initial_epoch < min_accepted_epoch || initial_epoch > max_epoch {
            return Err(PalProbeError::EpochRejected);
        }
        if recovered_seq_in_epoch > PAL_MAX_EPOCH_COMMIT_SEQ {
            return Err(PalProbeError::SequenceExhausted);
        }
        Ok(Self {
            keys,
            active_epoch: initial_epoch,
            min_accepted_epoch,
            max_epoch,
            last_issued_seq: recovered_seq_in_epoch,
            active_tx: None,
        })
    }

    pub fn active_epoch(&self) -> u32 {
        self.active_epoch
    }

    pub fn min_accepted_epoch(&self) -> u32 {
        self.min_accepted_epoch
    }

    pub fn last_issued_seq(&self) -> u64 {
        self.last_issued_seq
    }

    /// Explicit monotonic epoch transition: rejects active open transactions,
    /// same/lower epochs, OWC exhaustion (`max_epoch`), and `u32` wraparound.
    pub fn transition_epoch(&mut self, next_epoch: u32) -> Result<(), PalProbeError> {
        if self.active_tx.is_some() {
            return Err(PalProbeError::InvalidArgument);
        }
        if next_epoch <= self.active_epoch || next_epoch > self.max_epoch {
            return Err(PalProbeError::EpochRejected);
        }
        self.active_epoch = next_epoch;
        if next_epoch > self.min_accepted_epoch {
            self.min_accepted_epoch = next_epoch;
        }
        self.last_issued_seq = 0;
        Ok(())
    }

    pub fn advance_epoch(&mut self) -> Result<u32, PalProbeError> {
        let next = self
            .active_epoch
            .checked_add(1)
            .ok_or(PalProbeError::EpochRejected)?;
        self.transition_epoch(next)?;
        Ok(next)
    }

    /// Begins a save transaction, reserving and burning `commit_seq` monotonically
    /// BEFORE deriving `CommitSubkeys` or sealing chunk 0 so aborted retries never
    /// reuse `(epoch, commit_seq)` within this session.
    pub fn begin_commit(
        &mut self,
        slot_idx: u8,
        requested_seq: Option<u64>,
        total_chunks: u16,
        total_payload_len: u32,
        tick: u32,
        plain_crc32: u32,
        recovery_flags: u32,
    ) -> Result<u64, PalProbeError> {
        if self.active_tx.is_some() {
            return Err(PalProbeError::InvalidArgument);
        }
        if self.active_epoch < self.min_accepted_epoch || self.active_epoch > self.max_epoch {
            return Err(PalProbeError::EpochRejected);
        }

        let commit_seq = match requested_seq {
            Some(seq) => {
                validate_epoch_sequence(seq)?;
                if seq <= self.last_issued_seq {
                    return Err(PalProbeError::NonceReusePrevented);
                }
                seq
            }
            None => {
                let next = self
                    .last_issued_seq
                    .checked_add(1)
                    .ok_or(PalProbeError::SequenceExhausted)?;
                validate_epoch_sequence(next)?;
                next
            }
        };

        let hdr = CommitHeaderMetadata {
            magic: PAL_CKPT_V2_MAGIC,
            version: PAL_CKPT_V2_VERSION,
            slot_idx,
            reserved: 0,
            epoch: self.active_epoch,
            commit_seq,
            tick,
            total_payload_len,
            total_chunks,
            pad: 0,
            plain_crc32,
            recovery_flags,
        };
        hdr.validate()?;

        let subkeys = derive_commit_subkeys(&self.keys, self.active_epoch, commit_seq)?;
        // Burn sequence number only after header/subkey validation succeeds.
        self.last_issued_seq = commit_seq;
        let transcript_hasher = hdr.init_transcript_hasher();

        self.active_tx = Some(ActiveCommitTx {
            slot_idx,
            epoch: self.active_epoch,
            commit_seq,
            total_chunks,
            total_payload_len,
            next_chunk_idx: 0,
            bytes_sealed: 0,
            commit_sealed: false,
            subkeys,
            transcript_hasher,
        });
        Ok(commit_seq)
    }

    pub fn seal_next_chunk(
        &mut self,
        chunk_idx: u16,
        buf: &mut [u8],
    ) -> Result<(ChunkMetadata, [u8; 16]), PalProbeError> {
        let tx = self.active_tx.as_mut().ok_or(PalProbeError::InvalidArgument)?;
        if tx.commit_sealed {
            return Err(PalProbeError::NonceReusePrevented);
        }
        if chunk_idx < tx.next_chunk_idx {
            return Err(PalProbeError::NonceReusePrevented);
        }
        if chunk_idx != tx.next_chunk_idx || chunk_idx >= tx.total_chunks {
            return Err(PalProbeError::InvalidArgument);
        }
        let plain_len_u16 =
            u16::try_from(buf.len()).map_err(|_| PalProbeError::InvalidArgument)?;
        let new_bytes = tx
            .bytes_sealed
            .checked_add(u32::from(plain_len_u16))
            .ok_or(PalProbeError::InvalidArgument)?;
        if new_bytes > tx.total_payload_len {
            return Err(PalProbeError::InvalidArgument);
        }
        if chunk_idx + 1 == tx.total_chunks && new_bytes != tx.total_payload_len {
            return Err(PalProbeError::InvalidArgument);
        }

        let meta = ChunkMetadata {
            magic: PAL_CKPT_V2_MAGIC,
            version: PAL_CKPT_V2_VERSION,
            slot_idx: tx.slot_idx,
            reserved: 0,
            epoch: tx.epoch,
            commit_seq: tx.commit_seq,
            chunk_idx,
            plain_len: plain_len_u16,
            total_chunks: tx.total_chunks,
            pad: 0,
        };
        let tag = seal_chunk_in_place(&tx.subkeys.k_tx, &meta, buf)?;

        tx.transcript_hasher.update(chunk_idx.to_le_bytes());
        tx.transcript_hasher.update(plain_len_u16.to_le_bytes());
        tx.transcript_hasher.update(tag);
        tx.next_chunk_idx += 1;
        tx.bytes_sealed = new_bytes;

        Ok((meta, tag))
    }

    pub fn finalize_commit(&mut self) -> Result<(u64, [u8; 32], [u8; 16]), PalProbeError> {
        let res = {
            let tx = self.active_tx.as_mut().ok_or(PalProbeError::InvalidArgument)?;
            if tx.commit_sealed {
                return Err(PalProbeError::NonceReusePrevented);
            }
            if tx.next_chunk_idx != tx.total_chunks || tx.bytes_sealed != tx.total_payload_len {
                return Err(PalProbeError::InvalidArgument);
            }
            tx.commit_sealed = true;
            let transcript: [u8; 32] = tx.transcript_hasher.clone().finalize().into();
            let ctag = seal_commit_metadata(
                &tx.subkeys.k_commit,
                PAL_CKPT_V2_VERSION,
                tx.slot_idx,
                tx.epoch,
                tx.commit_seq,
                &transcript,
            )?;
            (tx.commit_seq, transcript, ctag)
        };
        self.active_tx = None;
        Ok(res)
    }

    pub fn abort_commit(&mut self) {
        self.active_tx = None;
    }

    /// Authenticates commit metadata and opens chunk with fail-closed epoch gate
    /// and guaranteed buffer wipe on every failure path.
    pub fn verify_commit_and_open_chunk(
        &self,
        hdr: &CommitHeaderMetadata,
        chunk_entries: &[(u16, u16, [u8; 16])],
        commit_tag: &[u8; 16],
        chunk_idx: u16,
        buf: &mut [u8],
    ) -> Result<[u8; 32], PalProbeError> {
        if hdr.epoch < self.min_accepted_epoch || hdr.epoch > self.max_epoch {
            buf.zeroize();
            return Err(PalProbeError::EpochRejected);
        }
        let transcript = match compute_commit_transcript(hdr, chunk_entries) {
            Ok(t) => t,
            Err(e) => {
                buf.zeroize();
                return Err(e);
            }
        };
        let subkeys = match derive_commit_subkeys(&self.keys, hdr.epoch, hdr.commit_seq) {
            Ok(s) => s,
            Err(e) => {
                buf.zeroize();
                return Err(e);
            }
        };
        if let Err(e) = verify_commit_metadata(
            &subkeys.k_commit,
            hdr.version,
            hdr.slot_idx,
            hdr.epoch,
            hdr.commit_seq,
            &transcript,
            commit_tag,
        ) {
            buf.zeroize();
            return Err(e);
        }

        let entry = match chunk_entries.get(usize::from(chunk_idx)) {
            Some(e) if e.0 == chunk_idx => e,
            _ => {
                buf.zeroize();
                return Err(PalProbeError::InvalidArgument);
            }
        };
        let meta = ChunkMetadata {
            magic: hdr.magic,
            version: hdr.version,
            slot_idx: hdr.slot_idx,
            reserved: 0,
            epoch: hdr.epoch,
            commit_seq: hdr.commit_seq,
            chunk_idx,
            plain_len: entry.1,
            total_chunks: hdr.total_chunks,
            pad: 0,
        };
        open_chunk_in_place(&subkeys.k_tx, &meta, buf, &entry.2)?;
        Ok(transcript)
    }
}
