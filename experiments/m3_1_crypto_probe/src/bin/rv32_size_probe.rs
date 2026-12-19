#![cfg_attr(target_os = "none", no_std)]
#![cfg_attr(target_os = "none", no_main)]

#[cfg(target_os = "none")]
use core::panic::PanicInfo;

#[cfg(target_os = "none")]
use m3_1_crypto_probe::{
    derive_commit_subkeys, derive_purpose_keys, open_chunk_in_place, seal_chunk_in_place,
    seal_commit_metadata, verify_commit_metadata, ChunkMetadata, PAL_CKPT_V2_MAGIC,
    PAL_CKPT_V2_VERSION, PAL_SEC_MAX_CHUNK_BYTES,
};
#[cfg(target_os = "none")]
use sha2::{Digest, Sha256};

#[cfg(target_os = "none")]
#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    loop {}
}

#[cfg(target_os = "none")]
static mut WORK_BUF: [u8; PAL_SEC_MAX_CHUNK_BYTES] = [0x5Au8; PAL_SEC_MAX_CHUNK_BYTES];

#[cfg(target_os = "none")]
#[no_mangle]
#[link_section = ".text._start"]
pub extern "C" fn _start() -> ! {
    let rc = run_rv32_probe();
    unsafe {
        core::ptr::write_volatile(&raw mut LAST_RC, rc);
    }
    loop {}
}

#[cfg(target_os = "none")]
static mut LAST_RC: u32 = 0xFFFF_FFFF;

#[cfg(target_os = "none")]
#[inline(never)]
fn run_rv32_probe() -> u32 {
    let secret = [0xA5u8; 96];
    let public = [0x3Cu8; 32];
    let uuid = [0x11u8; 32];
    let cp_id = [0x22u8; 32];
    let receipts = [0x44u8; 128];

    let keys = match derive_purpose_keys(&secret, &public, &uuid, &cp_id, &receipts, 1, 1) {
        Ok(k) => k,
        Err(_) => return 1,
    };
    let sub = match derive_commit_subkeys(&keys, 1, 42) {
        Ok(s) => s,
        Err(_) => return 2,
    };
    let meta = ChunkMetadata {
        magic: PAL_CKPT_V2_MAGIC,
        version: PAL_CKPT_V2_VERSION,
        slot_idx: 0,
        reserved: 0,
        epoch: 1,
        commit_seq: 42,
        chunk_idx: 0,
        plain_len: PAL_SEC_MAX_CHUNK_BYTES as u16,
        total_chunks: 1,
        pad: 0,
    };

    let buf = unsafe { &mut *(&raw mut WORK_BUF) };
    let tag = match seal_chunk_in_place(&sub.k_tx, &meta, buf) {
        Ok(t) => t,
        Err(_) => return 3,
    };

    let mut h = Sha256::new();
    h.update(tag);
    let digest: [u8; 32] = h.finalize().into();

    let ctag = match seal_commit_metadata(&sub.k_commit, PAL_CKPT_V2_VERSION, 0, 1, 42, &digest) {
        Ok(t) => t,
        Err(_) => return 4,
    };
    if verify_commit_metadata(&sub.k_commit, PAL_CKPT_V2_VERSION, 0, 1, 42, &digest, &ctag).is_err() {
        return 5;
    }
    if open_chunk_in_place(&sub.k_tx, &meta, buf, &tag).is_err() {
        return 6;
    }
    0
}

#[cfg(not(target_os = "none"))]
fn main() {}
