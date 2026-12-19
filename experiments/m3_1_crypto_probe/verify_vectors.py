"""Independent Python reference verification for M3.1.0 using `cryptography` (OpenSSL).

Generates deterministic test-only synthetic vectors for:
- HKDF-SHA256 key hierarchy & domain separation
- AES-256-GCM-SIV for 0 B (empty), 13 B (short), 32 B, 3968 B (max PALIMPSEST chunk),
  4096 B (4 KiB), and empty-plaintext commit metadata authentication.
"""

from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.ciphers.aead import AESGCMSIV
from cryptography.hazmat.primitives.kdf.hkdf import HKDF


def derive_keys(
    secret_96b: bytes,
    public_32b: bytes,
    uuid_32b: bytes,
    cp_id_32b: bytes,
    boot1_receipts_128b: bytes,
    oem_mode: int,
    dev_mode: int,
):
    salt = uuid_32b + cp_id_32b
    receipts_digest = hashes.Hash(hashes.SHA256())
    receipts_digest.update(boot1_receipts_128b)
    receipts_digest.update(public_32b)
    rd = receipts_digest.finalize()

    ctx = (
        b"palimpsest-sec-v1|"
        + bytes([1 if dev_mode != 0 else 0, 1 if oem_mode != 0 else 0])
        + rd
    )

    def exp(label: bytes) -> bytes:
        return HKDF(
            algorithm=hashes.SHA256(),
            length=32,
            salt=salt,
            info=label + ctx,
        ).derive(secret_96b)

    pal_id = exp(b"palimpsest-v1|app-id|")
    ckpt_enc = exp(b"palimpsest-v1|ckpt-enc|")
    ckpt_auth = exp(b"palimpsest-v1|ckpt-auth|")

    pub_h = hashes.Hash(hashes.SHA256())
    pub_h.update(b"pub-id-v1")
    pub_h.update(pal_id)
    pub_tag = pub_h.finalize()[:16]
    return pal_id, ckpt_enc, ckpt_auth, pub_tag


def derive_subkeys(ckpt_enc: bytes, ckpt_auth: bytes, epoch: int, commit_seq: int):
    nonce_ctx = epoch.to_bytes(4, "little") + commit_seq.to_bytes(8, "little")
    k_tx = HKDF(
        algorithm=hashes.SHA256(),
        length=32,
        salt=None,
        info=b"gcm-siv-chunk-v1|" + nonce_ctx,
    ).derive(ckpt_enc)
    # Using HKDF-Expand with salt=None over ckpt_enc/ckpt_auth PRK matches Hkdf::from_prk?
    # Note: RFC 5869 HKDF::new(salt, ikm) computes Extract; from_prk skips Extract!
    return k_tx, nonce_ctx


def hkdf_expand_from_prk(prk: bytes, info: bytes, length: int = 32) -> bytes:
    """RFC 5869 HKDF-Expand directly from PRK (matches hkdf::Hkdf::from_prk)."""
    import hmac
    import hashlib

    out = b""
    t = b""
    counter = 1
    while len(out) < length:
        t = hmac.new(prk, t + info + bytes([counter]), hashlib.sha256).digest()
        out += t
        counter += 1
    return out[:length]


def main():
    secret = bytes([0xA5] * 96)
    public = bytes([0x3C] * 32)
    uuid = bytes([0x11] * 32)
    cp_id = bytes([0x22] * 32)
    receipts = bytes([0x44] * 128)

    pal_id, ckpt_enc, ckpt_auth, pub_tag = derive_keys(
        secret, public, uuid, cp_id, receipts, oem_mode=1, dev_mode=1
    )
    epoch = 1
    commit_seq = 42
    nonce_ctx = epoch.to_bytes(4, "little") + commit_seq.to_bytes(8, "little")
    k_tx = hkdf_expand_from_prk(ckpt_enc, b"gcm-siv-chunk-v1|" + nonce_ctx, 32)
    k_commit = hkdf_expand_from_prk(ckpt_auth, b"gcm-siv-commit-v1|" + nonce_ctx, 32)

    print("PAL_ID   =", pal_id.hex())
    print("CKPT_ENC =", ckpt_enc.hex())
    print("CKPT_AUTH=", ckpt_auth.hex())
    print("PUB_TAG  =", pub_tag.hex())
    print("K_TX     =", k_tx.hex())
    print("K_COMMIT =", k_commit.hex())

    def chunk_aad(slot_idx: int, chunk_idx: int, plain_len: int, total_chunks: int = 1) -> bytes:
        return (
            (0x50414C32).to_bytes(4, "little")
            + (2).to_bytes(2, "little")
            + bytes([slot_idx, 0])
            + epoch.to_bytes(4, "little")
            + commit_seq.to_bytes(8, "little")
            + chunk_idx.to_bytes(2, "little")
            + plain_len.to_bytes(2, "little")
            + total_chunks.to_bytes(2, "little")
            + (0).to_bytes(2, "little")
        )

    def chunk_nonce(slot_idx: int, chunk_idx: int) -> bytes:
        return (
            epoch.to_bytes(4, "little")
            + (commit_seq & 0xFFFFFFFF).to_bytes(4, "little")
            + chunk_idx.to_bytes(2, "little")
            + bytes([slot_idx, 0x01])
        )

    aead = AESGCMSIV(k_tx)
    for label, pt in [
        ("EMPTY_0", b""),
        ("SHORT_13", b"PALIMPSEST-M3"),
        ("B32", bytes(range(32))),
        ("MAX_3968", bytes((i * 7 + 3) & 0xFF for i in range(3968))),
        ("RAW_4096", bytes((i * 11 + 5) & 0xFF for i in range(4096))),
    ]:
        aad = chunk_aad(0, 0, len(pt))
        nonce = chunk_nonce(0, 0)
        ct_tag = aead.encrypt(nonce, pt, aad)
        ct, tag = ct_tag[:-16], ct_tag[-16:]
        sha = hashes.Hash(hashes.SHA256())
        sha.update(ct)
        ct_sha = sha.finalize().hex()
        print(f"{label}: tag={tag.hex()} ct_sha256={ct_sha}")

    # Empty plaintext commit metadata auth
    transcript_sha = bytes(range(0x80, 0xA0))
    c_aad = (
        (2).to_bytes(2, "little")
        + bytes([0, 0xAA])
        + epoch.to_bytes(4, "little")
        + commit_seq.to_bytes(8, "little")
        + transcript_sha
    )
    c_nonce = (
        epoch.to_bytes(4, "little")
        + (commit_seq & 0xFFFFFFFF).to_bytes(4, "little")
        + bytes([0])
        + b"CMT"
    )
    commit_tag = AESGCMSIV(k_commit).encrypt(c_nonce, b"", c_aad)
    print("COMMIT_META_TAG =", commit_tag.hex())


if __name__ == "__main__":
    main()
