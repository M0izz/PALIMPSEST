//! Pure software offline model of persistent 32-byte RRAM sequence reservation,
//! atomic ping-pong checkpoint persistence, and crash-injection verification for M3.1.2.
//!
//! IMPORTANT: This is an offline deterministic simulation model (`#![no_std]`, zero heap).
//! It does NOT claim physical RRAM endurance, IRQ timing, or physical power-loss behavior
//! on Dabao silicon.

use aes_gcm_siv::aead::generic_array::GenericArray;
use aes_gcm_siv::aead::AeadInPlace;
use aes_gcm_siv::{Aes256GcmSiv, KeyInit, Nonce, Tag};
use hkdf::Hkdf;
use sha2::Sha256;
use subtle::ConstantTimeEq;
use zeroize::{Zeroize, Zeroizing};

use crate::{
    build_commit_aad, checked_commit_nonce, compute_commit_transcript, derive_commit_subkeys,
    open_chunk_in_place, seal_chunk_in_place, seal_commit_metadata, validate_epoch_sequence,
    verify_commit_metadata, ChunkMetadata, CommitHeaderMetadata, DerivedPurposeKeys, PalProbeError,
    PAL_APP_OWC_MAX_EPOCH, PAL_CKPT_FLAG_NONE, PAL_CKPT_V2_MAGIC, PAL_CKPT_V2_VERSION,
    PAL_ERA_VALUE_U8, PAL_MAX_SLOTS,
};

#[derive(Copy, Clone, Debug, Eq, PartialEq, Hash)]
pub enum KeyDomain {
    Reservation,
    Chunk,
    CommitMetadata,
}

#[derive(Copy, Clone, Debug, Eq, PartialEq)]
pub struct NonceUseEvent {
    pub domain: KeyDomain,
    pub nonce: [u8; 12],
    pub epoch: u32,
    pub commit_seq: u64,
}

pub const MODEL_RES_MAGIC_V2: u16 = 0x5232; // "R2"
pub const MODEL_RES_RECORD_BYTES: usize = 32; // Single 32 B RRAM write unit
pub const MODEL_RES_SLOTS: usize = 2;

pub const MODEL_MAX_CHUNKS: usize = 4;
pub const MODEL_CHUNK_DATA_CAP: usize = 128; // Small deterministic simulation chunk buffer
pub const MODEL_SLOT_HEADER_BYTES: usize = 64;
pub const MODEL_SLOT_FOOTER_BYTES: usize = 64;
pub const MODEL_CKPT_FOOTER_MAGIC: u32 = 0x434F_4D54; // "COMT"

#[derive(Copy, Clone, Debug, Eq, PartialEq)]
#[repr(u8)]
pub enum ReservationKind {
    Reserved = 1,
    Committed = 2,
    Aborted = 3,
    EpochFence = 4,
}

impl ReservationKind {
    fn from_u8(v: u8) -> Option<Self> {
        match v {
            1 => Some(Self::Reserved),
            2 => Some(Self::Committed),
            3 => Some(Self::Aborted),
            4 => Some(Self::EpochFence),
            _ => None,
        }
    }
}

#[derive(Copy, Clone, Debug, Eq, PartialEq)]
pub enum ProtocolState {
    Available,
    Reserved,
    Encrypting,
    Committed,
    Aborted,
    RecoveryRequired,
}

/// Fault/crash injection points across every persistent NV write boundary.
#[derive(Copy, Clone, Debug, Eq, PartialEq)]
pub enum CrashPoint {
    None,
    BeforeReservation,
    DuringReservationWrite { byte_cut: usize },
    AfterReservation,
    DuringFooterInvalidation { byte_cut: usize },
    DuringHeaderWrite { byte_cut: usize },
    DuringChunkWrite { chunk_idx: u16, byte_cut: usize },
    AfterPayloadWrite,
    DuringCommitFooterWrite { byte_cut: usize },
    AfterCommitFooter,
    DuringRecoveryEpochFence { byte_cut: usize },
    DuringRecoveryRead,
}

#[derive(Copy, Clone, Debug, Eq, PartialEq)]
pub struct ModelCrashInjected {
    pub point: CrashPoint,
}

#[derive(Copy, Clone, Debug, Eq, PartialEq)]
pub enum ModelError {
    Probe(PalProbeError),
    Crashed(ModelCrashInjected),
    RecoveryRequired,
    StateViolation,
    NoValidCheckpoint,
    RollbackConflict,
}

impl From<PalProbeError> for ModelError {
    fn from(e: PalProbeError) -> Self {
        Self::Probe(e)
    }
}

/// Authenticated 32-byte reservation record fitting inside ONE RRAM write unit.
#[derive(Copy, Clone, Debug, Eq, PartialEq)]
pub struct ReservationRecord {
    pub magic_ver: u16,
    pub target_slot: u8,
    pub kind: ReservationKind,
    pub epoch: u32,
    pub commit_seq: u64,
    pub tag: [u8; 16],
}

fn derive_res_key(keys: &DerivedPurposeKeys, epoch: u32) -> Result<Zeroizing<[u8; 32]>, PalProbeError> {
    let mut k_res = Zeroizing::new([0u8; 32]);
    let hk = Hkdf::<Sha256>::from_prk(&keys.ckpt_auth).map_err(|_| PalProbeError::CryptoFailure)?;
    hk.expand_multi_info(&[b"gcm-siv-resv-v1|", &epoch.to_le_bytes()], &mut *k_res)
        .map_err(|_| PalProbeError::CryptoFailure)?;
    Ok(k_res)
}

fn reservation_nonce(epoch: u32, commit_seq_lo: u32, res_slot_idx: u8, kind: ReservationKind) -> [u8; 12] {
    let mut n = [0u8; 12];
    n[0..4].copy_from_slice(&epoch.to_le_bytes());
    n[4..8].copy_from_slice(&commit_seq_lo.to_le_bytes());
    n[8] = res_slot_idx;
    n[9] = kind as u8;
    n[10..12].copy_from_slice(b"RS");
    n
}

fn reservation_aad(target_slot: u8, kind: ReservationKind, epoch: u32, commit_seq: u64) -> [u8; 16] {
    let mut aad = [0u8; 16];
    aad[0..2].copy_from_slice(&MODEL_RES_MAGIC_V2.to_le_bytes());
    aad[2] = target_slot;
    aad[3] = kind as u8;
    aad[4..8].copy_from_slice(&epoch.to_le_bytes());
    aad[8..16].copy_from_slice(&commit_seq.to_le_bytes());
    aad
}

pub fn seal_reservation_record_with_nonce(
    keys: &DerivedPurposeKeys,
    res_slot_idx: u8,
    target_slot: u8,
    kind: ReservationKind,
    epoch: u32,
    commit_seq: u64,
) -> Result<([u8; MODEL_RES_RECORD_BYTES], [u8; 12]), PalProbeError> {
    if usize::from(res_slot_idx) >= MODEL_RES_SLOTS || target_slot >= PAL_MAX_SLOTS {
        return Err(PalProbeError::InvalidArgument);
    }
    let seq_lo = match kind {
        ReservationKind::EpochFence => {
            if commit_seq != 0 {
                return Err(PalProbeError::InvalidSequence);
            }
            0u32
        }
        _ => validate_epoch_sequence(commit_seq)?,
    };

    let k_res = derive_res_key(keys, epoch)?;
    let aad = reservation_aad(target_slot, kind, epoch, commit_seq);
    let nonce_raw = reservation_nonce(epoch, seq_lo, res_slot_idx, kind);
    let cipher = Aes256GcmSiv::new(GenericArray::from_slice(&*k_res));
    let mut empty = [];
    let tag = cipher
        .encrypt_in_place_detached(Nonce::from_slice(&nonce_raw), &aad, &mut empty)
        .map_err(|_| PalProbeError::CryptoFailure)?;

    let mut page = [0u8; MODEL_RES_RECORD_BYTES];
    page[0..16].copy_from_slice(&aad);
    page[16..32].copy_from_slice(tag.as_slice());
    Ok((page, nonce_raw))
}

pub fn seal_reservation_record(
    keys: &DerivedPurposeKeys,
    res_slot_idx: u8,
    target_slot: u8,
    kind: ReservationKind,
    epoch: u32,
    commit_seq: u64,
) -> Result<[u8; MODEL_RES_RECORD_BYTES], PalProbeError> {
    Ok(seal_reservation_record_with_nonce(
        keys,
        res_slot_idx,
        target_slot,
        kind,
        epoch,
        commit_seq,
    )?
    .0)
}

#[derive(Copy, Clone, Debug, Eq, PartialEq)]
enum ReservationSlotDecode {
    Erased,
    Valid(ReservationRecord),
    Corrupt,
}

fn decode_reservation_slot(
    keys: &DerivedPurposeKeys,
    res_slot_idx: u8,
    raw: &[u8; MODEL_RES_RECORD_BYTES],
) -> ReservationSlotDecode {
    if raw.iter().all(|&b| b == PAL_ERA_VALUE_U8) {
        return ReservationSlotDecode::Erased;
    }
    let magic_ver = u16::from_le_bytes([raw[0], raw[1]]);
    if magic_ver != MODEL_RES_MAGIC_V2 {
        return ReservationSlotDecode::Corrupt;
    }
    let target_slot = raw[2];
    if target_slot >= PAL_MAX_SLOTS {
        return ReservationSlotDecode::Corrupt;
    }
    let kind = match ReservationKind::from_u8(raw[3]) {
        Some(k) => k,
        None => return ReservationSlotDecode::Corrupt,
    };
    let epoch = u32::from_le_bytes([raw[4], raw[5], raw[6], raw[7]]);
    let commit_seq = u64::from_le_bytes([
        raw[8], raw[9], raw[10], raw[11], raw[12], raw[13], raw[14], raw[15],
    ]);

    let seq_lo = match kind {
        ReservationKind::EpochFence => {
            if commit_seq != 0 {
                return ReservationSlotDecode::Corrupt;
            }
            0u32
        }
        _ => match validate_epoch_sequence(commit_seq) {
            Ok(s) => s,
            Err(_) => return ReservationSlotDecode::Corrupt,
        },
    };

    let k_res = match derive_res_key(keys, epoch) {
        Ok(k) => k,
        Err(_) => return ReservationSlotDecode::Corrupt,
    };
    let aad = &raw[0..16];
    let mut tag = [0u8; 16];
    tag.copy_from_slice(&raw[16..32]);
    let nonce_raw = reservation_nonce(epoch, seq_lo, res_slot_idx, kind);
    let cipher = Aes256GcmSiv::new(GenericArray::from_slice(&*k_res));
    let mut empty = [];
    if cipher
        .decrypt_in_place_detached(Nonce::from_slice(&nonce_raw), aad, &mut empty, Tag::from_slice(&tag))
        .is_err()
    {
        return ReservationSlotDecode::Corrupt;
    }

    ReservationSlotDecode::Valid(ReservationRecord {
        magic_ver,
        target_slot,
        kind,
        epoch,
        commit_seq,
        tag,
    })
}

#[derive(Copy, Clone)]
pub struct ModelNvChunkSlot {
    pub plain_len: u16,
    pub cipher_bytes: [u8; MODEL_CHUNK_DATA_CAP],
    pub tag: [u8; 16],
    pub written: bool,
}

impl Default for ModelNvChunkSlot {
    fn default() -> Self {
        Self {
            plain_len: 0,
            cipher_bytes: [PAL_ERA_VALUE_U8; MODEL_CHUNK_DATA_CAP],
            tag: [PAL_ERA_VALUE_U8; 16],
            written: false,
        }
    }
}

#[derive(Copy, Clone)]
pub struct ModelCheckpointSlot {
    pub header_raw: [u8; MODEL_SLOT_HEADER_BYTES],
    pub chunks: [ModelNvChunkSlot; MODEL_MAX_CHUNKS],
    pub footer_raw: [u8; MODEL_SLOT_FOOTER_BYTES],
}

impl Default for ModelCheckpointSlot {
    fn default() -> Self {
        Self {
            header_raw: [PAL_ERA_VALUE_U8; MODEL_SLOT_HEADER_BYTES],
            chunks: [ModelNvChunkSlot::default(); MODEL_MAX_CHUNKS],
            footer_raw: [PAL_ERA_VALUE_U8; MODEL_SLOT_FOOTER_BYTES],
        }
    }
}

/// Pure software model of NV persistence + monotonic `APP_OWC[128]` + crash injector.
#[derive(Clone)]
pub struct SimulatedNvDevice {
    pub res_slots: [[u8; MODEL_RES_RECORD_BYTES]; MODEL_RES_SLOTS],
    pub ckpt_slots: [ModelCheckpointSlot; 2],
    pub hw_owc: u32,
    pub max_owc: u32,
    pub crash_point: CrashPoint,
}

impl SimulatedNvDevice {
    pub fn new(initial_owc: u32) -> Self {
        Self {
            res_slots: [[PAL_ERA_VALUE_U8; MODEL_RES_RECORD_BYTES]; MODEL_RES_SLOTS],
            ckpt_slots: [ModelCheckpointSlot::default(), ModelCheckpointSlot::default()],
            hw_owc: initial_owc,
            max_owc: PAL_APP_OWC_MAX_EPOCH,
            crash_point: CrashPoint::None,
        }
    }

    pub fn arm_crash(&mut self, point: CrashPoint) {
        self.crash_point = point;
    }

    fn write_32b_torn(dst: &mut [u8], src: &[u8], byte_cut: usize) -> Result<(), ModelError> {
        let cut = byte_cut.min(src.len());
        dst[..cut].copy_from_slice(&src[..cut]);
        Ok(())
    }

    pub fn inc_owc(&mut self) -> Result<u32, PalProbeError> {
        if self.hw_owc >= self.max_owc {
            return Err(PalProbeError::EpochRejected);
        }
        let next = self
            .hw_owc
            .checked_add(1)
            .ok_or(PalProbeError::EpochRejected)?;
        self.hw_owc = next;
        Ok(next)
    }
}

fn encode_slot_header(hdr: &CommitHeaderMetadata) -> [u8; MODEL_SLOT_HEADER_BYTES] {
    let mut out = [0u8; MODEL_SLOT_HEADER_BYTES];
    out[0..4].copy_from_slice(&hdr.magic.to_le_bytes());
    out[4..6].copy_from_slice(&hdr.version.to_le_bytes());
    out[6] = hdr.slot_idx;
    out[7] = hdr.reserved;
    out[8..12].copy_from_slice(&hdr.epoch.to_le_bytes());
    out[12..20].copy_from_slice(&hdr.commit_seq.to_le_bytes());
    out[20..24].copy_from_slice(&hdr.tick.to_le_bytes());
    out[24..28].copy_from_slice(&hdr.total_payload_len.to_le_bytes());
    out[28..30].copy_from_slice(&hdr.total_chunks.to_le_bytes());
    out[30..32].copy_from_slice(&hdr.pad.to_le_bytes());
    out[32..36].copy_from_slice(&hdr.plain_crc32.to_le_bytes());
    out[36..40].copy_from_slice(&hdr.recovery_flags.to_le_bytes());
    out
}

fn decode_slot_header(raw: &[u8; MODEL_SLOT_HEADER_BYTES]) -> Option<CommitHeaderMetadata> {
    if raw.iter().all(|&b| b == PAL_ERA_VALUE_U8) {
        return None;
    }
    let hdr = CommitHeaderMetadata {
        magic: u32::from_le_bytes([raw[0], raw[1], raw[2], raw[3]]),
        version: u16::from_le_bytes([raw[4], raw[5]]),
        slot_idx: raw[6],
        reserved: raw[7],
        epoch: u32::from_le_bytes([raw[8], raw[9], raw[10], raw[11]]),
        commit_seq: u64::from_le_bytes([
            raw[12], raw[13], raw[14], raw[15], raw[16], raw[17], raw[18], raw[19],
        ]),
        tick: u32::from_le_bytes([raw[20], raw[21], raw[22], raw[23]]),
        total_payload_len: u32::from_le_bytes([raw[24], raw[25], raw[26], raw[27]]),
        total_chunks: u16::from_le_bytes([raw[28], raw[29]]),
        pad: u16::from_le_bytes([raw[30], raw[31]]),
        plain_crc32: u32::from_le_bytes([raw[32], raw[33], raw[34], raw[35]]),
        recovery_flags: u32::from_le_bytes([raw[36], raw[37], raw[38], raw[39]]),
    };
    if hdr.validate().is_err() || raw[40..64].iter().any(|&b| b != 0) {
        return None;
    }
    Some(hdr)
}

fn encode_commit_footer(
    epoch: u32,
    commit_seq: u64,
    transcript: &[u8; 32],
    commit_tag: &[u8; 16],
) -> [u8; MODEL_SLOT_FOOTER_BYTES] {
    let mut out = [0u8; MODEL_SLOT_FOOTER_BYTES];
    out[0..4].copy_from_slice(&MODEL_CKPT_FOOTER_MAGIC.to_le_bytes());
    out[4..8].copy_from_slice(&epoch.to_le_bytes());
    out[8..16].copy_from_slice(&commit_seq.to_le_bytes());
    out[16..48].copy_from_slice(transcript);
    out[48..64].copy_from_slice(commit_tag);
    out
}

fn decode_commit_footer(
    raw: &[u8; MODEL_SLOT_FOOTER_BYTES],
) -> Option<(u32, u64, [u8; 32], [u8; 16])> {
    if raw.iter().all(|&b| b == PAL_ERA_VALUE_U8 || b == 0xFF) {
        return None;
    }
    let magic = u32::from_le_bytes([raw[0], raw[1], raw[2], raw[3]]);
    if magic != MODEL_CKPT_FOOTER_MAGIC {
        return None;
    }
    let epoch = u32::from_le_bytes([raw[4], raw[5], raw[6], raw[7]]);
    let seq = u64::from_le_bytes([
        raw[8], raw[9], raw[10], raw[11], raw[12], raw[13], raw[14], raw[15],
    ]);
    let mut trn = [0u8; 32];
    trn.copy_from_slice(&raw[16..48]);
    let mut ctag = [0u8; 16];
    ctag.copy_from_slice(&raw[48..64]);
    Some((epoch, seq, trn, ctag))
}

#[derive(Copy, Clone, Debug, Eq, PartialEq)]
pub struct ProbedSlotSummary {
    pub valid: bool,
    pub epoch_rejected: bool,
    pub epoch: u32,
    pub commit_seq: u64,
    pub tick: u32,
    pub total_payload_len: u32,
}

#[derive(Zeroize)]
#[zeroize(drop)]
pub struct PersistentProtocolController {
    keys: DerivedPurposeKeys,
    #[zeroize(skip)]
    state: ProtocolState,
    active_epoch: u32,
    min_accepted_epoch: u32,
    last_consumed_seq: u64,
    next_res_slot_idx: u8,
    has_committed_checkpoint: bool,
}

impl PersistentProtocolController {
    /// Boots / restarts a fresh controller from NV storage ONLY (no inherited volatile RAM).
    /// Fails closed into `ProtocolState::RecoveryRequired` on any torn/corrupted reservation,
    /// reservation rollback below committed checkpoints, or missing reservations alongside commits.
    pub fn boot_from_nv(
        keys: DerivedPurposeKeys,
        nv: &SimulatedNvDevice,
        recovered_out: Option<&mut ProbedSlotSummary>,
    ) -> Result<(Self, Option<ProbedSlotSummary>), ModelError> {
        if matches!(nv.crash_point, CrashPoint::DuringRecoveryRead) {
            return Err(ModelError::Crashed(ModelCrashInjected {
                point: CrashPoint::DuringRecoveryRead,
            }));
        }

        let r0 = decode_reservation_slot(&keys, 0, &nv.res_slots[0]);
        let r1 = decode_reservation_slot(&keys, 1, &nv.res_slots[1]);

        let mut ckpt_summaries = [
            ProbedSlotSummary {
                valid: false,
                epoch_rejected: false,
                epoch: 0,
                commit_seq: 0,
                tick: 0,
                total_payload_len: 0,
            },
            ProbedSlotSummary {
                valid: false,
                epoch_rejected: false,
                epoch: 0,
                commit_seq: 0,
                tick: 0,
                total_payload_len: 0,
            },
        ];

        let mut best_ckpt_idx: Option<usize> = None;
        let mut max_valid_ckpt_any_epoch: Option<(u32, u64)> = None;
        let mut max_valid_ckpt_in_hw_epoch: u64 = 0;

        for slot_idx in 0..2usize {
            let slot = &nv.ckpt_slots[slot_idx];
            if let Some(hdr) = decode_slot_header(&slot.header_raw) {
                if hdr.slot_idx as usize != slot_idx {
                    continue;
                }
                if let Some((f_epoch, f_seq, f_trn, f_ctag)) = decode_commit_footer(&slot.footer_raw) {
                    if f_epoch != hdr.epoch || f_seq != hdr.commit_seq {
                        continue;
                    }
                    if hdr.total_chunks == 0 || usize::from(hdr.total_chunks) > MODEL_MAX_CHUNKS {
                        continue;
                    }

                    // Step 1: Verify cryptographic authenticity (independent of epoch rollback check).
                    let subkeys = match derive_commit_subkeys(&keys, hdr.epoch, hdr.commit_seq) {
                        Ok(s) => s,
                        Err(_) => continue,
                    };
                    let mut entries = [(0u16, 0u16, [0u8; 16]); MODEL_MAX_CHUNKS];
                    let n_chunks = usize::from(hdr.total_chunks);
                    let mut chunks_ok = true;
                    for ci in 0..n_chunks {
                        let c = &slot.chunks[ci];
                        if !c.written || usize::from(c.plain_len) > MODEL_CHUNK_DATA_CAP {
                            chunks_ok = false;
                            break;
                        }
                        entries[ci] = (ci as u16, c.plain_len, c.tag);
                    }
                    if !chunks_ok {
                        continue;
                    }
                    let calc_trn = match compute_commit_transcript(&hdr, &entries[..n_chunks]) {
                        Ok(t) => t,
                        Err(_) => continue,
                    };
                    if calc_trn.ct_eq(&f_trn).unwrap_u8() != 1 {
                        continue;
                    }
                    if verify_commit_metadata(
                        &subkeys.k_commit,
                        hdr.version,
                        hdr.slot_idx,
                        hdr.epoch,
                        hdr.commit_seq,
                        &calc_trn,
                        &f_ctag,
                    )
                    .is_err()
                    {
                        continue;
                    }
                    // Verify every chunk inside isolated scratch (wiped on failure).
                    let mut scratch = Zeroizing::new([0u8; MODEL_CHUNK_DATA_CAP]);
                    for ci in 0..n_chunks {
                        let c = &slot.chunks[ci];
                        let len = usize::from(c.plain_len);
                        scratch[..len].copy_from_slice(&c.cipher_bytes[..len]);
                        let meta = ChunkMetadata {
                            magic: hdr.magic,
                            version: hdr.version,
                            slot_idx: hdr.slot_idx,
                            reserved: 0,
                            epoch: hdr.epoch,
                            commit_seq: hdr.commit_seq,
                            chunk_idx: ci as u16,
                            plain_len: c.plain_len,
                            total_chunks: hdr.total_chunks,
                            pad: 0,
                        };
                        if open_chunk_in_place(&subkeys.k_tx, &meta, &mut scratch[..len], &c.tag)
                            .is_err()
                        {
                            chunks_ok = false;
                            break;
                        }
                    }
                    if !chunks_ok {
                        continue;
                    }

                    // Checkpoint is cryptographically authentic!
                    let candidate = (hdr.epoch, hdr.commit_seq);
                    if max_valid_ckpt_any_epoch.map_or(true, |cur| candidate > cur) {
                        max_valid_ckpt_any_epoch = Some(candidate);
                    }

                    // Step 2: Enforce separate rollback check against hardware APP_OWC.
                    if hdr.epoch < nv.hw_owc {
                        ckpt_summaries[slot_idx] = ProbedSlotSummary {
                            valid: false,
                            epoch_rejected: true,
                            epoch: hdr.epoch,
                            commit_seq: hdr.commit_seq,
                            tick: hdr.tick,
                            total_payload_len: hdr.total_payload_len,
                        };
                        continue;
                    }

                    ckpt_summaries[slot_idx] = ProbedSlotSummary {
                        valid: true,
                        epoch_rejected: false,
                        epoch: hdr.epoch,
                        commit_seq: hdr.commit_seq,
                        tick: hdr.tick,
                        total_payload_len: hdr.total_payload_len,
                    };
                    if hdr.epoch == nv.hw_owc && hdr.commit_seq > max_valid_ckpt_in_hw_epoch {
                        max_valid_ckpt_in_hw_epoch = hdr.commit_seq;
                    }
                    if best_ckpt_idx.map_or(true, |bi| {
                        let b = &ckpt_summaries[bi];
                        (hdr.epoch, hdr.commit_seq) > (b.epoch, b.commit_seq)
                    }) {
                        best_ckpt_idx = Some(slot_idx);
                    }
                }
            }
        }

        let best_ckpt = best_ckpt_idx.map(|i| ckpt_summaries[i]);
        if let Some(out) = recovered_out {
            if let Some(b) = best_ckpt {
                *out = b;
            }
        }

        // Step 3: Evaluate reservation durability & strict fail-closed audit rules!
        let active_epoch = nv.hw_owc;
        let mut any_corrupt = false;
        let mut best_res: Option<(usize, ReservationRecord)> = None;
        let mut valid_recs: [Option<ReservationRecord>; MODEL_RES_SLOTS] = [None, None];
        for (idx, dec) in [r0, r1].into_iter().enumerate() {
            match dec {
                ReservationSlotDecode::Erased => {}
                ReservationSlotDecode::Corrupt => any_corrupt = true,
                ReservationSlotDecode::Valid(rec) => {
                    valid_recs[idx] = Some(rec);
                    if let Some((_, cur)) = best_res {
                        if (rec.epoch, rec.commit_seq) > (cur.epoch, cur.commit_seq) {
                            best_res = Some((idx, rec));
                        }
                    } else {
                        best_res = Some((idx, rec));
                    }
                }
            }
        }

        let any_ckpt_non_erased = nv.ckpt_slots.iter().any(|s| {
            !s.header_raw.iter().all(|&b| b == PAL_ERA_VALUE_U8)
                || !s.footer_raw
                    .iter()
                    .all(|&b| b == PAL_ERA_VALUE_U8 || b == 0xFF)
        });

        let mut recovery_required = any_corrupt;
        let mut last_seq = 0u64;
        let mut next_res_slot = 0u8;

        // Audit Rule A: Check pairwise reservation slot consistency when both slots are valid.
        if let (Some(a), Some(b)) = (valid_recs[0], valid_recs[1]) {
            if a.epoch == b.epoch {
                if a.epoch != active_epoch {
                    // Both reservations belong to expired/future epoch != hw_owc -> fail closed!
                    recovery_required = true;
                } else {
                    let hi = a.commit_seq.max(b.commit_seq);
                    let lo = a.commit_seq.min(b.commit_seq);
                    // Alternating slots in same epoch must differ by exactly 1 (catches clone ==0 or replay gap >=2).
                    if hi.saturating_sub(lo) != 1 {
                        recovery_required = true;
                    }
                }
            } else {
                // Distinct epochs: higher must match active_epoch and must be EpochFence(seq=0);
                // otherwise an older epoch slot was replayed over a newer epoch's second slot.
                let hi_rec = if a.epoch > b.epoch { a } else { b };
                if hi_rec.epoch != active_epoch || hi_rec.commit_seq != 0 {
                    recovery_required = true;
                }
            }
        }

        match best_res {
            None => {
                // Erased reservations alongside any checkpoint data -> fail closed!
                if max_valid_ckpt_any_epoch.is_some() || any_ckpt_non_erased {
                    recovery_required = true;
                }
            }
            Some((best_idx, rec)) => {
                next_res_slot = if best_idx == 0 { 1 } else { 0 };
                // Audit Rule B: OWC must match the highest valid reservation epoch!
                // If hw_owc is ahead of BOTH reservations (or behind), do NOT guess seq=0.
                if rec.epoch != active_epoch {
                    recovery_required = true;
                } else {
                    last_seq = rec.commit_seq;
                    if max_valid_ckpt_in_hw_epoch > rec.commit_seq {
                        // A valid checkpoint claims a higher sequence than reservation floor -> rollback tampering!
                        recovery_required = true;
                    }
                }
            }
        }

        // Also enforce ceiling check on initial epoch
        if active_epoch > nv.max_owc || last_seq > u32::MAX as u64 {
            recovery_required = true;
        }

        let state = if recovery_required {
            ProtocolState::RecoveryRequired
        } else {
            ProtocolState::Available
        };

        Ok((
            Self {
                keys,
                state,
                active_epoch,
                min_accepted_epoch: nv.hw_owc,
                last_consumed_seq: last_seq,
                next_res_slot_idx: next_res_slot,
                has_committed_checkpoint: best_ckpt.is_some(),
            },
            best_ckpt,
        ))
    }

    pub fn state(&self) -> ProtocolState {
        self.state
    }

    pub fn active_epoch(&self) -> u32 {
        self.active_epoch
    }

    pub fn last_consumed_seq(&self) -> u64 {
        self.last_consumed_seq
    }

    /// Explicit crash-safe recovery out of `RecoveryRequired` (or explicit epoch advance)
    /// while reporting every generated reservation nonce through `on_nonce_event`.
    pub fn resolve_via_epoch_advance_with_ledger<L>(
        &mut self,
        nv: &mut SimulatedNvDevice,
        mut on_nonce_event: L,
    ) -> Result<u32, ModelError>
    where
        L: FnMut(NonceUseEvent),
    {
        let new_epoch = nv.inc_owc()?;
        let r0 = decode_reservation_slot(&self.keys, 0, &nv.res_slots[0]);
        let r1 = decode_reservation_slot(&self.keys, 1, &nv.res_slots[1]);

        let target_res = match (r0, r1) {
            (ReservationSlotDecode::Corrupt, ReservationSlotDecode::Corrupt) => {
                nv.res_slots[1] = [PAL_ERA_VALUE_U8; MODEL_RES_RECORD_BYTES];
                0u8
            }
            (ReservationSlotDecode::Corrupt, _) => 0u8,
            (_, ReservationSlotDecode::Corrupt) => 1u8,
            _ => self.next_res_slot_idx,
        };

        let (fence, res_nonce) = seal_reservation_record_with_nonce(
            &self.keys,
            target_res,
            0,
            ReservationKind::EpochFence,
            new_epoch,
            0,
        )?;
        on_nonce_event(NonceUseEvent {
            domain: KeyDomain::Reservation,
            nonce: res_nonce,
            epoch: new_epoch,
            commit_seq: 0,
        });

        if let CrashPoint::DuringRecoveryEpochFence { byte_cut } = nv.crash_point {
            SimulatedNvDevice::write_32b_torn(
                &mut nv.res_slots[usize::from(target_res)],
                &fence,
                byte_cut,
            )?;
            return Err(ModelError::Crashed(ModelCrashInjected {
                point: CrashPoint::DuringRecoveryEpochFence { byte_cut },
            }));
        }

        nv.res_slots[usize::from(target_res)].copy_from_slice(&fence);
        self.active_epoch = new_epoch;
        self.min_accepted_epoch = new_epoch;
        self.last_consumed_seq = 0;
        self.next_res_slot_idx = if target_res == 0 { 1 } else { 0 };
        self.state = ProtocolState::Available;
        Ok(new_epoch)
    }

    pub fn resolve_via_epoch_advance(&mut self, nv: &mut SimulatedNvDevice) -> Result<u32, ModelError> {
        self.resolve_via_epoch_advance_with_ledger(nv, |_| {})
    }

    /// Executes the full crash-safe persistent save pipeline, reporting `(epoch, commit_seq)`
    /// back through `on_nonce_about_to_use` strictly *after* durable reservation succeeds and
    /// *before* calling `seal_chunk_in_place`.
    pub fn save_checkpoint<F>(
        &mut self,
        nv: &mut SimulatedNvDevice,
        target_slot: u8,
        tick: u32,
        chunks: &[&[u8]],
        mut on_nonce_about_to_use: F,
    ) -> Result<(u32, u64), ModelError>
    where
        F: FnMut(u32, u64),
    {
        self.save_checkpoint_with_ledger(
            nv,
            target_slot,
            tick,
            chunks,
            |e, s| on_nonce_about_to_use(e, s),
            |_| {},
        )
    }

    /// Executes `save_checkpoint` while reporting every AEAD nonce across all three domains
    /// (`Reservation`, `Chunk`, `CommitMetadata`) into `on_nonce_event`.
    pub fn save_checkpoint_with_ledger<F, L>(
        &mut self,
        nv: &mut SimulatedNvDevice,
        target_slot: u8,
        tick: u32,
        chunks: &[&[u8]],
        mut on_nonce_about_to_use: F,
        mut on_nonce_event: L,
    ) -> Result<(u32, u64), ModelError>
    where
        F: FnMut(u32, u64),
        L: FnMut(NonceUseEvent),
    {
        if self.state == ProtocolState::RecoveryRequired {
            return Err(ModelError::RecoveryRequired);
        }
        if self.state != ProtocolState::Available
            && self.state != ProtocolState::Committed
            && self.state != ProtocolState::Aborted
        {
            return Err(ModelError::StateViolation);
        }
        if target_slot >= PAL_MAX_SLOTS
            || chunks.is_empty()
            || chunks.len() > MODEL_MAX_CHUNKS
        {
            return Err(ModelError::Probe(PalProbeError::InvalidArgument));
        }

        let next_seq = self
            .last_consumed_seq
            .checked_add(1)
            .ok_or(ModelError::Probe(PalProbeError::SequenceExhausted))?;
        validate_epoch_sequence(next_seq)?;

        if matches!(nv.crash_point, CrashPoint::BeforeReservation) {
            return Err(ModelError::Crashed(ModelCrashInjected {
                point: CrashPoint::BeforeReservation,
            }));
        }

        // Step 1: Write single 32B durable reservation record into alternate ResSlot BEFORE any cipher call.
        let res_slot = usize::from(self.next_res_slot_idx);
        let (res_bytes, res_nonce) = seal_reservation_record_with_nonce(
            &self.keys,
            self.next_res_slot_idx,
            target_slot,
            ReservationKind::Reserved,
            self.active_epoch,
            next_seq,
        )?;
        on_nonce_event(NonceUseEvent {
            domain: KeyDomain::Reservation,
            nonce: res_nonce,
            epoch: self.active_epoch,
            commit_seq: next_seq,
        });
        if let CrashPoint::DuringReservationWrite { byte_cut } = nv.crash_point {
            SimulatedNvDevice::write_32b_torn(&mut nv.res_slots[res_slot], &res_bytes, byte_cut)?;
            return Err(ModelError::Crashed(ModelCrashInjected {
                point: CrashPoint::DuringReservationWrite { byte_cut },
            }));
        }
        nv.res_slots[res_slot].copy_from_slice(&res_bytes);
        // Verify independent readback before moving to Reserved state:
        if !matches!(
            decode_reservation_slot(&self.keys, self.next_res_slot_idx, &nv.res_slots[res_slot]),
            ReservationSlotDecode::Valid(_)
        ) {
            self.state = ProtocolState::RecoveryRequired;
            return Err(ModelError::RecoveryRequired);
        }

        self.last_consumed_seq = next_seq;
        self.next_res_slot_idx = if self.next_res_slot_idx == 0 { 1 } else { 0 };
        self.state = ProtocolState::Reserved;

        if matches!(nv.crash_point, CrashPoint::AfterReservation) {
            return Err(ModelError::Crashed(ModelCrashInjected {
                point: CrashPoint::AfterReservation,
            }));
        }

        // Step 2: Derive commit subkeys & invalidate target slot footer (0xFF)
        let subkeys = derive_commit_subkeys(&self.keys, self.active_epoch, next_seq)?;
        let ckpt_slot = &mut nv.ckpt_slots[usize::from(target_slot)];

        if let CrashPoint::DuringFooterInvalidation { byte_cut } = nv.crash_point {
            let ff = [0xFFu8; MODEL_SLOT_FOOTER_BYTES];
            SimulatedNvDevice::write_32b_torn(&mut ckpt_slot.footer_raw, &ff, byte_cut)?;
            return Err(ModelError::Crashed(ModelCrashInjected {
                point: CrashPoint::DuringFooterInvalidation { byte_cut },
            }));
        }
        ckpt_slot.footer_raw = [0xFFu8; MODEL_SLOT_FOOTER_BYTES];

        let mut total_payload_len: u32 = 0;
        let mut plain_crc_acc: u32 = 0x811C_9DC5;
        for &ch in chunks {
            if ch.len() > MODEL_CHUNK_DATA_CAP {
                self.state = ProtocolState::Aborted;
                return Err(ModelError::Probe(PalProbeError::InvalidArgument));
            }
            total_payload_len += ch.len() as u32;
            for &b in ch {
                plain_crc_acc ^= u32::from(b);
                plain_crc_acc = plain_crc_acc.wrapping_mul(0x0100_0193);
            }
        }

        let hdr = CommitHeaderMetadata {
            magic: PAL_CKPT_V2_MAGIC,
            version: PAL_CKPT_V2_VERSION,
            slot_idx: target_slot,
            reserved: 0,
            epoch: self.active_epoch,
            commit_seq: next_seq,
            tick,
            total_payload_len,
            total_chunks: chunks.len() as u16,
            pad: 0,
            plain_crc32: plain_crc_acc,
            recovery_flags: PAL_CKPT_FLAG_NONE,
        };
        let hdr_raw = encode_slot_header(&hdr);
        if let CrashPoint::DuringHeaderWrite { byte_cut } = nv.crash_point {
            SimulatedNvDevice::write_32b_torn(&mut ckpt_slot.header_raw, &hdr_raw, byte_cut)?;
            return Err(ModelError::Crashed(ModelCrashInjected {
                point: CrashPoint::DuringHeaderWrite { byte_cut },
            }));
        }
        ckpt_slot.header_raw = hdr_raw;

        // Step 3: Encrypt and write chunks
        self.state = ProtocolState::Encrypting;
        on_nonce_about_to_use(self.active_epoch, next_seq);

        let mut entries = [(0u16, 0u16, [0u8; 16]); MODEL_MAX_CHUNKS];
        let mut scratch = Zeroizing::new([0u8; MODEL_CHUNK_DATA_CAP]);
        for (idx, &plain) in chunks.iter().enumerate() {
            let len = plain.len();
            scratch[..len].copy_from_slice(plain);
            let meta = ChunkMetadata {
                magic: hdr.magic,
                version: hdr.version,
                slot_idx: target_slot,
                reserved: 0,
                epoch: self.active_epoch,
                commit_seq: next_seq,
                chunk_idx: idx as u16,
                plain_len: len as u16,
                total_chunks: hdr.total_chunks,
                pad: 0,
            };
            let chunk_nonce = meta.checked_nonce_bytes()?;
            on_nonce_event(NonceUseEvent {
                domain: KeyDomain::Chunk,
                nonce: chunk_nonce,
                epoch: self.active_epoch,
                commit_seq: next_seq,
            });
            let tag = seal_chunk_in_place(&subkeys.k_tx, &meta, &mut scratch[..len])?;
            entries[idx] = (idx as u16, len as u16, tag);

            let dst = &mut ckpt_slot.chunks[idx];
            if let CrashPoint::DuringChunkWrite { chunk_idx, byte_cut } = nv.crash_point {
                if usize::from(chunk_idx) == idx {
                    SimulatedNvDevice::write_32b_torn(
                        &mut dst.cipher_bytes[..len],
                        &scratch[..len],
                        byte_cut,
                    )?;
                    dst.plain_len = len as u16;
                    dst.written = true;
                    return Err(ModelError::Crashed(ModelCrashInjected {
                        point: CrashPoint::DuringChunkWrite { chunk_idx, byte_cut },
                    }));
                }
            }
            dst.cipher_bytes[..len].copy_from_slice(&scratch[..len]);
            dst.tag = tag;
            dst.plain_len = len as u16;
            dst.written = true;
        }

        if matches!(nv.crash_point, CrashPoint::AfterPayloadWrite) {
            return Err(ModelError::Crashed(ModelCrashInjected {
                point: CrashPoint::AfterPayloadWrite,
            }));
        }

        // Step 4: Seal and write Commit Footer LAST
        let transcript = compute_commit_transcript(&hdr, &entries[..chunks.len()])?;
        let c_nonce = checked_commit_nonce(self.active_epoch, next_seq, target_slot)?;
        on_nonce_event(NonceUseEvent {
            domain: KeyDomain::CommitMetadata,
            nonce: c_nonce,
            epoch: self.active_epoch,
            commit_seq: next_seq,
        });
        let ctag = seal_commit_metadata(
            &subkeys.k_commit,
            PAL_CKPT_V2_VERSION,
            target_slot,
            self.active_epoch,
            next_seq,
            &transcript,
        )?;
        let ftr_raw = encode_commit_footer(self.active_epoch, next_seq, &transcript, &ctag);

        if let CrashPoint::DuringCommitFooterWrite { byte_cut } = nv.crash_point {
            SimulatedNvDevice::write_32b_torn(&mut ckpt_slot.footer_raw, &ftr_raw, byte_cut)?;
            return Err(ModelError::Crashed(ModelCrashInjected {
                point: CrashPoint::DuringCommitFooterWrite { byte_cut },
            }));
        }
        ckpt_slot.footer_raw = ftr_raw;

        self.state = ProtocolState::Committed;
        self.has_committed_checkpoint = true;

        if matches!(nv.crash_point, CrashPoint::AfterCommitFooter) {
            return Err(ModelError::Crashed(ModelCrashInjected {
                point: CrashPoint::AfterCommitFooter,
            }));
        }

        Ok((self.active_epoch, next_seq))
    }

    pub fn open_slot_chunk(
        &self,
        nv: &SimulatedNvDevice,
        slot_idx: u8,
        chunk_idx: u16,
        out_buf: &mut [u8],
    ) -> Result<usize, ModelError> {
        if slot_idx >= PAL_MAX_SLOTS || usize::from(chunk_idx) >= MODEL_MAX_CHUNKS {
            out_buf.zeroize();
            return Err(ModelError::Probe(PalProbeError::InvalidArgument));
        }
        let slot = &nv.ckpt_slots[usize::from(slot_idx)];
        let hdr = match decode_slot_header(&slot.header_raw) {
            Some(h) => h,
            None => {
                out_buf.zeroize();
                return Err(ModelError::NoValidCheckpoint);
            }
        };
        if hdr.epoch < self.min_accepted_epoch {
            out_buf.zeroize();
            return Err(ModelError::Probe(PalProbeError::EpochRejected));
        }
        let (f_ep, f_sq, f_trn, f_ctag) = match decode_commit_footer(&slot.footer_raw) {
            Some(f) => f,
            None => {
                out_buf.zeroize();
                return Err(ModelError::Probe(PalProbeError::AuthFailed));
            }
        };
        if f_ep != hdr.epoch || f_sq != hdr.commit_seq {
            out_buf.zeroize();
            return Err(ModelError::Probe(PalProbeError::AuthFailed));
        }
        let subkeys = derive_commit_subkeys(&self.keys, hdr.epoch, hdr.commit_seq)?;
        let n_chunks = usize::from(hdr.total_chunks);
        let mut entries = [(0u16, 0u16, [0u8; 16]); MODEL_MAX_CHUNKS];
        for ci in 0..n_chunks {
            entries[ci] = (ci as u16, slot.chunks[ci].plain_len, slot.chunks[ci].tag);
        }
        let calc_trn = compute_commit_transcript(&hdr, &entries[..n_chunks])?;
        if calc_trn != f_trn {
            out_buf.zeroize();
            return Err(ModelError::Probe(PalProbeError::AuthFailed));
        }
        verify_commit_metadata(
            &subkeys.k_commit,
            hdr.version,
            slot_idx,
            hdr.epoch,
            hdr.commit_seq,
            &calc_trn,
            &f_ctag,
        )?;
        let c = &slot.chunks[usize::from(chunk_idx)];
        let plen = usize::from(c.plain_len);
        if out_buf.len() < plen {
            out_buf.zeroize();
            return Err(ModelError::Probe(PalProbeError::InvalidArgument));
        }
        out_buf[..plen].copy_from_slice(&c.cipher_bytes[..plen]);
        let meta = ChunkMetadata {
            magic: hdr.magic,
            version: hdr.version,
            slot_idx,
            reserved: 0,
            epoch: hdr.epoch,
            commit_seq: hdr.commit_seq,
            chunk_idx,
            plain_len: c.plain_len,
            total_chunks: hdr.total_chunks,
            pad: 0,
        };
        open_chunk_in_place(&subkeys.k_tx, &meta, &mut out_buf[..plen], &c.tag)?;
        Ok(plen)
    }

    pub fn build_commit_aad_sanity(&self, slot_idx: u8, epoch: u32, seq: u64, trn: &[u8; 32]) -> [u8; 48] {
        build_commit_aad(PAL_CKPT_V2_VERSION, slot_idx, epoch, seq, trn)
    }
}
