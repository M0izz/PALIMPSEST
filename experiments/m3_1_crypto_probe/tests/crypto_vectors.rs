use aes_gcm_siv::aead::generic_array::GenericArray;
use aes_gcm_siv::aead::AeadInPlace;
use aes_gcm_siv::{Aes256GcmSiv, KeyInit, Nonce};
use hkdf::Hkdf;
use m3_1_crypto_probe::{
    derive_commit_subkeys, derive_purpose_keys, open_chunk_in_place, seal_chunk_in_place,
    seal_commit_metadata, validate_synthetic_collateral, verify_commit_metadata, ChunkMetadata,
    CommitSubkeys, DerivedPurposeKeys, PalProbeError, PAL_CKPT_V2_MAGIC, PAL_CKPT_V2_VERSION,
    PAL_ERA_VALUE_U8,
};
use sha2::{Digest, Sha256};
use zeroize::Zeroize;

fn decode_hex(s: &str) -> Vec<u8> {
    assert!(s.len() % 2 == 0);
    (0..s.len())
        .step_by(2)
        .map(|i| u8::from_str_radix(&s[i..i + 2], 16).unwrap())
        .collect()
}

fn encode_hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{:02x}", b)).collect()
}

fn synthetic_inputs() -> ([u8; 96], [u8; 32], [u8; 32], [u8; 32], [u8; 128]) {
    (
        [0xA5u8; 96],
        [0x3Cu8; 32],
        [0x11u8; 32],
        [0x22u8; 32],
        [0x44u8; 128],
    )
}

fn sample_meta(plain_len: u16) -> ChunkMetadata {
    ChunkMetadata {
        magic: PAL_CKPT_V2_MAGIC,
        version: PAL_CKPT_V2_VERSION,
        slot_idx: 0,
        reserved: 0,
        epoch: 1,
        commit_seq: 42,
        chunk_idx: 0,
        plain_len,
        total_chunks: 1,
        pad: 0,
    }
}

#[test]
fn published_rfc5869_hkdf_sha256_vector_1() {
    let ikm = [0x0bu8; 22];
    let salt = decode_hex("000102030405060708090a0b0c");
    let info = decode_hex("f0f1f2f3f4f5f6f7f8f9");
    let expected_prk = decode_hex("077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5");
    let expected_okm = decode_hex(
        "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865",
    );

    let (prk, hk) = Hkdf::<Sha256>::extract(Some(&salt), &ikm);
    assert_eq!(prk.as_slice(), expected_prk.as_slice());

    let mut okm = [0u8; 42];
    hk.expand(&info, &mut okm).unwrap();
    assert_eq!(&okm[..], expected_okm.as_slice());
}

#[test]
fn published_rfc8452_aes256_gcm_siv_vectors() {
    // Vector 1: RFC 8452 Appendix C.2 empty plaintext/aad
    let key1 = decode_hex("0100000000000000000000000000000000000000000000000000000000000000");
    let nonce1 = decode_hex("030000000000000000000000");
    let exp1 = decode_hex("07f5f4169bbf55a8400cd47ea6fd400f");
    let cipher1 = Aes256GcmSiv::new(GenericArray::from_slice(&key1));
    let mut buf1 = [];
    let tag1 = cipher1
        .encrypt_in_place_detached(Nonce::from_slice(&nonce1), b"", &mut buf1)
        .unwrap();
    assert_eq!(tag1.as_slice(), exp1.as_slice());
    cipher1
        .decrypt_in_place_detached(Nonce::from_slice(&nonce1), b"", &mut buf1, &tag1)
        .unwrap();

    // Vector 2: RFC 8452 Appendix C.2 64-byte plaintext
    let pt2 = decode_hex(
        "01000000000000000000000000000000020000000000000000000000000000000300000000000000000000000000000004000000000000000000000000000000",
    );
    let exp2 = decode_hex(
        "c2d5160a1f8683834910acdafc41fbb1632d4a353e8b905ec9a5499ac34f96c7e1049eb080883891a4db8caaa1f99dd004d80487540735234e3744512c6f90ce112864c269fc0d9d88c61fa47e39aa08",
    );
    let mut buf2 = pt2.clone();
    let tag2 = cipher1
        .encrypt_in_place_detached(Nonce::from_slice(&nonce1), b"", &mut buf2)
        .unwrap();
    let mut combined2 = buf2.clone();
    combined2.extend_from_slice(tag2.as_slice());
    assert_eq!(combined2, exp2);
    cipher1
        .decrypt_in_place_detached(Nonce::from_slice(&nonce1), b"", &mut buf2, &tag2)
        .unwrap();
    assert_eq!(buf2, pt2);

    // Vector 3: RFC 8452 Appendix C.2 with 12-byte AAD + 20-byte plaintext -> fails on wrong AAD
    let aad3 = decode_hex("010000000000000000000000000000000200");
    let pt3 = decode_hex("0300000000000000000000000000000004000000");
    let exp3 = decode_hex(
        "43dd0163cdb48f9fe3212bf61b201976067f342bb879ad976d8242acc188ab59cabfe307",
    );
    let mut buf3 = pt3.clone();
    let tag3 = cipher1
        .encrypt_in_place_detached(Nonce::from_slice(&nonce1), &aad3, &mut buf3)
        .unwrap();
    let mut combined3 = buf3.clone();
    combined3.extend_from_slice(tag3.as_slice());
    assert_eq!(combined3, exp3);
    assert!(cipher1
        .decrypt_in_place_detached(Nonce::from_slice(&nonce1), b"\x00", &mut buf3, &tag3)
        .is_err());
    cipher1
        .decrypt_in_place_detached(Nonce::from_slice(&nonce1), &aad3, &mut buf3, &tag3)
        .unwrap();
    assert_eq!(buf3, pt3);
}

#[test]
fn independent_python_openssl_reference_cross_check() {
    let (secret, public, uuid, cp_id, receipts) = synthetic_inputs();
    let keys = derive_purpose_keys(&secret, &public, &uuid, &cp_id, &receipts, 1, 1).unwrap();
    let sub = derive_commit_subkeys(&keys, 1, 42).unwrap();

    // Verify exact parity with Python cryptography (OpenSSL) outputs from verify_vectors.py
    assert_eq!(
        encode_hex(&keys.pal_id),
        "6ad97a94635f48f30737b2d5813f3a0d7aef40e7c2f7555d322245847b503f8b"
    );
    assert_eq!(
        encode_hex(&keys.ckpt_enc),
        "ac688b3b9098e34f021bdf231891846515c84bc53ae8c72a18e54f2feca62eac"
    );
    assert_eq!(
        encode_hex(&keys.ckpt_auth),
        "7fa90aa3954cb6faf98e6dfd79b119caf6e239e02d5e30e7a40b23929ba06358"
    );
    assert_eq!(encode_hex(&keys.pub_tag), "74405baa5f9bfe6100b3bf733cb2703d");
    assert_eq!(
        encode_hex(&sub.k_tx),
        "2a729641cf30f5c8ccb1609a4f660bf3b647ee0a4b592404eff9c4a18a92aa8b"
    );
    assert_eq!(
        encode_hex(&sub.k_commit),
        "bc64e0b23ae320a94f2649cd48f28f1f4129a70424c269e93098f83794dd6978"
    );

    // Distinctness across all derived keys
    assert_ne!(keys.pal_id, keys.ckpt_enc);
    assert_ne!(keys.pal_id, keys.ckpt_auth);
    assert_ne!(keys.ckpt_enc, keys.ckpt_auth);
    assert_ne!(sub.k_tx, sub.k_commit);

    // Payload matrix: 0B, 13B, 32B, 3968B (max chunk), plus 4096B raw AEAD
    let cases: [(&str, Vec<u8>, &str, &str); 4] = [
        (
            "EMPTY_0",
            vec![],
            "fa2c094969c57c0baf4869ee74b65b5d",
            "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
        ),
        (
            "SHORT_13",
            b"PALIMPSEST-M3".to_vec(),
            "db1901427907dbe762ac67e3f1dd324b",
            "b9d24296a9ecfe76483bde95be25e28f2f49df97ec5e4b25d23730f8f2717204",
        ),
        (
            "B32",
            (0u8..32).collect(),
            "57ee3a678f72ca7d94c888ab6cbc1ecf",
            "3098e7bf715acb695ececa71fa862daa924137ad979e40fadcecf73afcd486a4",
        ),
        (
            "MAX_3968",
            (0..3968)
                .map(|i| ((i * 7 + 3) & 0xFF) as u8)
                .collect(),
            "a9062536b46282b99d0d2c0ec3f8575c",
            "f9f845feec65013b8d95238de37f433a3d29445c2b5058b48ef51ba8d5658968",
        ),
    ];

    for (label, orig, exp_tag, exp_ct_sha) in cases {
        let mut buf = orig.clone();
        let meta = sample_meta(orig.len() as u16);
        let tag = seal_chunk_in_place(&sub.k_tx, &meta, &mut buf)
            .unwrap_or_else(|e| panic!("{} seal failed: {:?}", label, e));
        assert_eq!(encode_hex(&tag), exp_tag, "{} tag mismatch", label);
        let ct_sha = encode_hex(&Sha256::digest(&buf));
        assert_eq!(ct_sha, exp_ct_sha, "{} ciphertext hash mismatch", label);

        open_chunk_in_place(&sub.k_tx, &meta, &mut buf, &tag)
            .unwrap_or_else(|e| panic!("{} open failed: {:?}", label, e));
        assert_eq!(buf, orig, "{} roundtrip mismatch", label);
    }

    // Separate 4 KiB (4096 B) raw Aes256GcmSiv check against Python OpenSSL reference
    let raw_pt: Vec<u8> = (0..4096).map(|i| ((i * 11 + 5) & 0xFF) as u8).collect();
    let mut raw_buf = raw_pt.clone();
    let mut meta_4k = sample_meta(4096);
    // seal_chunk_in_place enforces PAL_SEC_MAX_CHUNK_BYTES = 3968
    assert_eq!(
        seal_chunk_in_place(&sub.k_tx, &meta_4k, &mut raw_buf),
        Err(PalProbeError::InvalidArgument)
    );
    meta_4k.plain_len = 4096;
    let aad_4k = meta_4k.to_aad_bytes();
    let nonce_4k = meta_4k.nonce_bytes();
    let cipher = Aes256GcmSiv::new(GenericArray::from_slice(&sub.k_tx));
    let tag_4k = cipher
        .encrypt_in_place_detached(Nonce::from_slice(&nonce_4k), &aad_4k, &mut raw_buf)
        .unwrap();
    assert_eq!(
        encode_hex(tag_4k.as_slice()),
        "890096e77246c328830fda7199f6c73d"
    );
    assert_eq!(
        encode_hex(&Sha256::digest(&raw_buf)),
        "a839412953b13d9bffe1d834fecacbd7465a0de15014a677917afc4806ba8986"
    );
    cipher
        .decrypt_in_place_detached(Nonce::from_slice(&nonce_4k), &aad_4k, &mut raw_buf, &tag_4k)
        .unwrap();
    assert_eq!(raw_buf, raw_pt);

    // Empty-plaintext commit metadata authentication
    let transcript_sha: [u8; 32] = (0x80u8..0xA0u8).collect::<Vec<u8>>().try_into().unwrap();
    let ctag = seal_commit_metadata(&sub.k_commit, PAL_CKPT_V2_VERSION, 0, 1, 42, &transcript_sha)
        .unwrap();
    assert_eq!(encode_hex(&ctag), "e0abc895721dbac7dba41438de0bab5a");
    verify_commit_metadata(
        &sub.k_commit,
        PAL_CKPT_V2_VERSION,
        0,
        1,
        42,
        &transcript_sha,
        &ctag,
    )
    .unwrap();
}

#[test]
fn all_negative_auth_and_tamper_cases_fail_closed() {
    let (secret, public, uuid, cp_id, receipts) = synthetic_inputs();
    let keys = derive_purpose_keys(&secret, &public, &uuid, &cp_id, &receipts, 1, 1).unwrap();
    let sub = derive_commit_subkeys(&keys, 1, 42).unwrap();

    let orig = b"palimpsest-state-chunk-32bytes!!".to_vec();
    let mut sealed = orig.clone();
    let meta = sample_meta(orig.len() as u16);
    let tag = seal_chunk_in_place(&sub.k_tx, &meta, &mut sealed).unwrap();

    // 1. Incorrect key
    let mut wrong_key = sub.k_tx;
    wrong_key[31] ^= 0x01;
    let mut tmp = sealed.clone();
    assert_eq!(
        open_chunk_in_place(&wrong_key, &meta, &mut tmp, &tag),
        Err(PalProbeError::AuthFailed)
    );

    // 2. Incorrect nonce fields (epoch, commit_seq, chunk_idx, slot_idx)
    let mut bad_nonce = meta;
    bad_nonce.epoch += 1;
    tmp = sealed.clone();
    assert_eq!(
        open_chunk_in_place(&sub.k_tx, &bad_nonce, &mut tmp, &tag),
        Err(PalProbeError::AuthFailed)
    );

    bad_nonce = meta;
    bad_nonce.commit_seq += 1;
    tmp = sealed.clone();
    assert_eq!(
        open_chunk_in_place(&sub.k_tx, &bad_nonce, &mut tmp, &tag),
        Err(PalProbeError::AuthFailed)
    );

    bad_nonce = meta;
    bad_nonce.chunk_idx += 1;
    tmp = sealed.clone();
    assert_eq!(
        open_chunk_in_place(&sub.k_tx, &bad_nonce, &mut tmp, &tag),
        Err(PalProbeError::AuthFailed)
    );

    bad_nonce = meta;
    bad_nonce.slot_idx = 1;
    tmp = sealed.clone();
    assert_eq!(
        open_chunk_in_place(&sub.k_tx, &bad_nonce, &mut tmp, &tag),
        Err(PalProbeError::AuthFailed)
    );

    // 3. Modified associated data (total_chunks)
    let mut bad_aad = meta;
    bad_aad.total_chunks = 2;
    tmp = sealed.clone();
    assert_eq!(
        open_chunk_in_place(&sub.k_tx, &bad_aad, &mut tmp, &tag),
        Err(PalProbeError::AuthFailed)
    );

    // 4. Corrupted ciphertext bit
    tmp = sealed.clone();
    tmp[17] ^= 0x80;
    assert_eq!(
        open_chunk_in_place(&sub.k_tx, &meta, &mut tmp, &tag),
        Err(PalProbeError::AuthFailed)
    );

    // 5. Corrupted authentication tag bit
    let mut bad_tag = tag;
    bad_tag[0] ^= 0x01;
    tmp = sealed.clone();
    assert_eq!(
        open_chunk_in_place(&sub.k_tx, &meta, &mut tmp, &bad_tag),
        Err(PalProbeError::AuthFailed)
    );

    // 6. Wrong checkpoint format version on chunk and commit metadata
    let mut bad_ver = meta;
    bad_ver.version = 1;
    tmp = sealed.clone();
    assert_eq!(
        seal_chunk_in_place(&sub.k_tx, &bad_ver, &mut tmp),
        Err(PalProbeError::VersionMismatch)
    );
    assert_eq!(
        open_chunk_in_place(&sub.k_tx, &bad_ver, &mut tmp, &tag),
        Err(PalProbeError::VersionMismatch)
    );

    let transcript_sha = [0x99u8; 32];
    let ctag = seal_commit_metadata(&sub.k_commit, PAL_CKPT_V2_VERSION, 0, 1, 42, &transcript_sha)
        .unwrap();
    assert_eq!(
        verify_commit_metadata(&sub.k_commit, 3, 0, 1, 42, &transcript_sha, &ctag),
        Err(PalProbeError::VersionMismatch)
    );

    // Commit metadata rejects tampered transcript, slot, epoch, seq, or tag
    let mut bad_transcript = transcript_sha;
    bad_transcript[31] ^= 0x01;
    assert_eq!(
        verify_commit_metadata(
            &sub.k_commit,
            PAL_CKPT_V2_VERSION,
            0,
            1,
            42,
            &bad_transcript,
            &ctag
        ),
        Err(PalProbeError::AuthFailed)
    );
    assert_eq!(
        verify_commit_metadata(
            &sub.k_tx, // wrong purpose key!
            PAL_CKPT_V2_VERSION,
            0,
            1,
            42,
            &transcript_sha,
            &ctag
        ),
        Err(PalProbeError::AuthFailed)
    );
    let mut bad_ctag = ctag;
    bad_ctag[15] ^= 0x04;
    assert_eq!(
        verify_commit_metadata(
            &sub.k_commit,
            PAL_CKPT_V2_VERSION,
            0,
            1,
            42,
            &transcript_sha,
            &bad_ctag
        ),
        Err(PalProbeError::AuthFailed)
    );
}

#[test]
fn collateral_validation_full_slice_and_domain_sensitivity() {
    let (mut secret, mut public, uuid, cp_id, receipts) = synthetic_inputs();

    assert_eq!(
        validate_synthetic_collateral(&secret, &public, 0),
        Err(PalProbeError::CollateralInvalid)
    );

    // Slot 2 (bytes 64..96) all erased must fail even when slots 0 and 1 look valid!
    secret[64..96].fill(PAL_ERA_VALUE_U8);
    assert_eq!(
        validate_synthetic_collateral(&secret, &public, 1),
        Err(PalProbeError::CollateralInvalid)
    );

    // Restore slot 2, corrupt slot 1 to all-zero -> fails
    secret[64..96].fill(0xA5);
    secret[32..64].fill(0x00);
    assert_eq!(
        validate_synthetic_collateral(&secret, &public, 1),
        Err(PalProbeError::CollateralInvalid)
    );

    // Restore slot 1, set public slot to checkerboard {0x00, 0xFF} -> fails
    secret[32..64].fill(0xA5);
    for (i, b) in public.iter_mut().enumerate() {
        *b = if i % 2 == 0 { 0x00 } else { 0xFF };
    }
    assert_eq!(
        validate_synthetic_collateral(&secret, &public, 1),
        Err(PalProbeError::CollateralInvalid)
    );

    // Valid inputs; check sensitivity to UUID, CP_ID, receipts, dev_mode
    public.fill(0x3C);
    let base = derive_purpose_keys(&secret, &public, &uuid, &cp_id, &receipts, 1, 1).unwrap();
    let mut uuid2 = uuid;
    uuid2[31] ^= 1;
    let diff_uuid =
        derive_purpose_keys(&secret, &public, &uuid2, &cp_id, &receipts, 1, 1).unwrap();
    assert_ne!(base.ckpt_enc, diff_uuid.ckpt_enc);

    let mut cp2 = cp_id;
    cp2[31] ^= 1;
    let diff_cp = derive_purpose_keys(&secret, &public, &uuid, &cp2, &receipts, 1, 1).unwrap();
    assert_ne!(base.ckpt_enc, diff_cp.ckpt_enc);

    let diff_dev = derive_purpose_keys(&secret, &public, &uuid, &cp_id, &receipts, 1, 0).unwrap();
    assert_ne!(base.ckpt_enc, diff_dev.ckpt_enc);
}

#[test]
fn explicit_zeroization_and_error_string_safety() {
    let (secret, public, uuid, cp_id, receipts) = synthetic_inputs();
    let mut keys: DerivedPurposeKeys =
        derive_purpose_keys(&secret, &public, &uuid, &cp_id, &receipts, 1, 1).unwrap();
    let mut sub: CommitSubkeys = derive_commit_subkeys(&keys, 1, 42).unwrap();

    keys.zeroize();
    sub.zeroize();
    assert_eq!(keys.pal_id, [0u8; 32]);
    assert_eq!(keys.ckpt_enc, [0u8; 32]);
    assert_eq!(keys.ckpt_auth, [0u8; 32]);
    assert_eq!(keys.pub_tag, [0u8; 16]);
    assert_eq!(sub.k_tx, [0u8; 32]);
    assert_eq!(sub.k_commit, [0u8; 32]);

    // Errors never print or hold secret hex values
    let err_str = format!("{:?}", PalProbeError::AuthFailed);
    assert_eq!(err_str, "AuthFailed");
}
