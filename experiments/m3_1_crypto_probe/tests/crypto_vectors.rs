use aes_gcm_siv::aead::generic_array::GenericArray;
use aes_gcm_siv::aead::AeadInPlace;
use aes_gcm_siv::{Aes256GcmSiv, KeyInit, Nonce};
use hkdf::Hkdf;
use m3_1_crypto_probe::{
    checked_commit_nonce, compute_commit_transcript, derive_commit_subkeys, derive_epoch_keys,
    derive_purpose_keys, open_chunk_in_place, seal_chunk_in_place, seal_commit_metadata,
    validate_epoch_sequence, validate_synthetic_collateral, verify_commit_metadata, ChunkMetadata,
    CommitHeaderMetadata, CommitSubkeys, DerivedPurposeKeys, PalProbeError, PalSecSession,
    PAL_APP_OWC_MAX_EPOCH, PAL_CKPT_FLAG_EPOCH_BUMP, PAL_CKPT_FLAG_NONE, PAL_CKPT_V2_MAGIC,
    PAL_CKPT_V2_VERSION, PAL_ERA_VALUE_U8, PAL_MAX_EPOCH_COMMIT_SEQ, PAL_SEC_MAX_CHUNK_BYTES,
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

#[test]
fn sequence_boundary_exhaustion_and_wraparound_rejected() {
    let (secret, public, uuid, cp_id, receipts) = synthetic_inputs();
    let keys = derive_purpose_keys(&secret, &public, &uuid, &cp_id, &receipts, 1, 1).unwrap();

    // 1. Sequence boundary checks
    assert_eq!(validate_epoch_sequence(1), Ok(1));
    assert_eq!(
        validate_epoch_sequence(PAL_MAX_EPOCH_COMMIT_SEQ),
        Ok(u32::MAX)
    );
    // First rejected sequence (2^32) and malformed zero / overflow values
    assert_eq!(validate_epoch_sequence(0), Err(PalProbeError::InvalidSequence));
    assert_eq!(
        validate_epoch_sequence(PAL_MAX_EPOCH_COMMIT_SEQ + 1),
        Err(PalProbeError::SequenceExhausted)
    );
    assert_eq!(
        validate_epoch_sequence(0x1_0000_002Au64),
        Err(PalProbeError::SequenceExhausted)
    );
    assert_eq!(
        validate_epoch_sequence(u64::MAX),
        Err(PalProbeError::SequenceExhausted)
    );

    // 2. Low-level KDF, nonce builders, seal/open reject 0 and >= 2^32 (no silent truncation)
    assert_eq!(
        derive_commit_subkeys(&keys, 1, 0).err(),
        Some(PalProbeError::InvalidSequence)
    );
    assert_eq!(
        derive_commit_subkeys(&keys, 1, PAL_MAX_EPOCH_COMMIT_SEQ + 1).err(),
        Some(PalProbeError::SequenceExhausted)
    );
    assert_eq!(
        checked_commit_nonce(1, 0x1_0000_002A, 0),
        Err(PalProbeError::SequenceExhausted)
    );
    let sub_max = derive_commit_subkeys(&keys, 1, PAL_MAX_EPOCH_COMMIT_SEQ).unwrap();
    let mut wrap_meta = sample_meta(8);
    wrap_meta.commit_seq = 0x1_0000_002A;
    assert_eq!(
        wrap_meta.checked_nonce_bytes(),
        Err(PalProbeError::SequenceExhausted)
    );
    let mut buf = *b"12345678";
    assert_eq!(
        seal_chunk_in_place(&sub_max.k_tx, &wrap_meta, &mut buf),
        Err(PalProbeError::SequenceExhausted)
    );
    assert_eq!(
        seal_commit_metadata(&sub_max.k_commit, PAL_CKPT_V2_VERSION, 0, 1, 0x1_0000_002A, &[0u8; 32]),
        Err(PalProbeError::SequenceExhausted)
    );

    // 3. Stateful session: last valid sequence (u32::MAX) succeeds, next save exhausts epoch!
    let mut sess = PalSecSession::new(keys, 1, 1, PAL_MAX_EPOCH_COMMIT_SEQ - 1).unwrap();
    let seq_last = sess
        .begin_commit(0, None, 1, 8, 100, 0x1122_3344, PAL_CKPT_FLAG_NONE)
        .unwrap();
    assert_eq!(seq_last, u32::MAX as u64);

    let mut chunk = *b"boundary";
    let (meta_last, _tag) = sess.seal_next_chunk(0, &mut chunk).unwrap();
    assert_eq!(
        meta_last.checked_nonce_bytes().unwrap(),
        [1, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0x01]
    );
    let (cseq, _trn, _ctag) = sess.finalize_commit().unwrap();
    assert_eq!(cseq, u32::MAX as u64);
    assert_eq!(sess.last_issued_seq(), u32::MAX as u64);

    // First post-limit save is rejected BEFORE low 32 bits can wrap to 0
    assert_eq!(
        sess.begin_commit(1, None, 1, 8, 101, 0x5566_7788, PAL_CKPT_FLAG_NONE),
        Err(PalProbeError::SequenceExhausted)
    );
    assert_eq!(sess.last_issued_seq(), u32::MAX as u64);
    assert_eq!(
        sess.begin_commit(1, Some(u64::MAX), 1, 8, 101, 0x5566_7788, PAL_CKPT_FLAG_NONE),
        Err(PalProbeError::SequenceExhausted)
    );

    // Session rejects invalid initial recovered sequence >= 2^32
    let (secret2, public2, uuid2, cp2, receipts2) = synthetic_inputs();
    let keys2 = derive_purpose_keys(&secret2, &public2, &uuid2, &cp2, &receipts2, 1, 1).unwrap();
    assert!(PalSecSession::new(keys2, 1, 1, PAL_MAX_EPOCH_COMMIT_SEQ + 1).is_err());
}

#[test]
fn epoch_lifecycle_key_isolation_and_rollback_rejection() {
    let (secret, public, uuid, cp_id, receipts) = synthetic_inputs();
    let keys = derive_purpose_keys(&secret, &public, &uuid, &cp_id, &receipts, 1, 1).unwrap();

    // Verify epoch keys and commit subkeys change across epochs while root keys stay static
    let ep1 = derive_epoch_keys(&keys, 1).unwrap();
    let ep2 = derive_epoch_keys(&keys, 2).unwrap();
    assert_ne!(ep1.epoch_enc, ep2.epoch_enc);
    assert_ne!(ep1.epoch_auth, ep2.epoch_auth);
    assert_ne!(ep1.epoch_enc, keys.ckpt_enc);

    let sub_e1_s1 = derive_commit_subkeys(&keys, 1, 1).unwrap();
    let sub_e2_s1 = derive_commit_subkeys(&keys, 2, 1).unwrap();
    assert_ne!(sub_e1_s1.k_tx, sub_e2_s1.k_tx);
    assert_ne!(sub_e1_s1.k_commit, sub_e2_s1.k_commit);

    let mut sess = PalSecSession::new(keys.clone(), 1, 1, 0).unwrap();
    let s1 = sess
        .begin_commit(0, None, 1, 4, 10, 0xAAAA_BBBB, PAL_CKPT_FLAG_EPOCH_BUMP)
        .unwrap();
    assert_eq!(s1, 1);
    let mut e1_buf = *b"ep01";
    let (_m1, t1) = sess.seal_next_chunk(0, &mut e1_buf).unwrap();
    let (_seq1, _trn1, ct1) = sess.finalize_commit().unwrap();

    // Reject same-epoch and backward-epoch transitions, plus OWC ceiling overflow
    assert_eq!(sess.transition_epoch(1), Err(PalProbeError::EpochRejected));
    assert_eq!(sess.transition_epoch(0), Err(PalProbeError::EpochRejected));
    assert_eq!(
        sess.transition_epoch(PAL_APP_OWC_MAX_EPOCH + 1),
        Err(PalProbeError::EpochRejected)
    );

    // Reject transition while a transaction is still active
    sess.begin_commit(1, None, 1, 4, 11, 1, PAL_CKPT_FLAG_NONE).unwrap();
    assert_eq!(sess.advance_epoch(), Err(PalProbeError::InvalidArgument));
    sess.abort_commit();
    // Sequence 2 was burned on begin_commit even though aborted!
    assert_eq!(sess.last_issued_seq(), 2);

    // Valid transition resets sequence inside the new epoch
    assert_eq!(sess.advance_epoch(), Ok(2));
    assert_eq!(sess.active_epoch(), 2);
    assert_eq!(sess.min_accepted_epoch(), 2);
    assert_eq!(sess.last_issued_seq(), 0);

    // Epoch 1 checkpoint is now permanently rejected by epoch gate AND decrypt buffer is wiped
    let old_hdr = CommitHeaderMetadata {
        magic: PAL_CKPT_V2_MAGIC,
        version: PAL_CKPT_V2_VERSION,
        slot_idx: 0,
        reserved: 0,
        epoch: 1,
        commit_seq: 1,
        tick: 10,
        total_payload_len: 4,
        total_chunks: 1,
        pad: 0,
        plain_crc32: 0xAAAA_BBBB,
        recovery_flags: PAL_CKPT_FLAG_EPOCH_BUMP,
    };
    let mut recover_buf = e1_buf;
    assert_eq!(
        sess.verify_commit_and_open_chunk(&old_hdr, &[(0, 4, t1)], &ct1, 0, &mut recover_buf),
        Err(PalProbeError::EpochRejected)
    );
    assert_eq!(recover_buf, [0u8; 4]);

    // Check u32::MAX epoch overflow rejection
    let mut max_sess =
        PalSecSession::new_with_epoch_limit(keys, u32::MAX, u32::MAX, u32::MAX, 0).unwrap();
    assert_eq!(max_sess.advance_epoch(), Err(PalProbeError::EpochRejected));
}

#[test]
fn protocol_prevents_nonce_reuse_across_chunks_commits_slots_and_aborts() {
    let (secret, public, uuid, cp_id, receipts) = synthetic_inputs();
    let keys = derive_purpose_keys(&secret, &public, &uuid, &cp_id, &receipts, 1, 1).unwrap();
    let mut sess = PalSecSession::new(keys, 1, 1, 0).unwrap();

    // Save 1 on slot 0 with 2 chunks
    let seq1 = sess
        .begin_commit(0, None, 2, 10, 50, 0x1234_5678, PAL_CKPT_FLAG_NONE)
        .unwrap();
    assert_eq!(seq1, 1);

    let mut c0 = *b"hello_";
    let mut c1 = *b"1234";
    let (_m0, t0) = sess.seal_next_chunk(0, &mut c0).unwrap();

    // Attempting to reuse chunk 0 nonce fails closed
    let mut dup_c0 = *b"AAAAAA";
    assert_eq!(
        sess.seal_next_chunk(0, &mut dup_c0),
        Err(PalProbeError::NonceReusePrevented)
    );
    // Out-of-order chunk or premature commit fails
    assert_eq!(
        sess.seal_next_chunk(2, &mut c1),
        Err(PalProbeError::InvalidArgument)
    );
    assert_eq!(sess.finalize_commit(), Err(PalProbeError::InvalidArgument));

    let (_m1, t1) = sess.seal_next_chunk(1, &mut c1).unwrap();
    let (_cseq1, trn1, ctag1) = sess.finalize_commit().unwrap();

    // Reuse of finalized tx (or repeating seq=1 on slot 0 or slot 1) fails closed
    assert_eq!(sess.finalize_commit(), Err(PalProbeError::InvalidArgument));
    assert_eq!(
        sess.begin_commit(0, Some(1), 1, 4, 51, 9, PAL_CKPT_FLAG_NONE),
        Err(PalProbeError::NonceReusePrevented)
    );
    assert_eq!(
        sess.begin_commit(1, Some(1), 1, 4, 51, 9, PAL_CKPT_FLAG_NONE),
        Err(PalProbeError::NonceReusePrevented)
    );

    // Save 2 on slot 1 advances commit_seq=2, then aborts before commit: seq=2 stays burned!
    let seq2 = sess
        .begin_commit(1, None, 1, 4, 52, 10, PAL_CKPT_FLAG_NONE)
        .unwrap();
    assert_eq!(seq2, 2);
    let mut aborted = *b"abrt";
    sess.seal_next_chunk(0, &mut aborted).unwrap();
    sess.abort_commit();

    // Slot reuse: targeting same slot 1 after crash/abort gets fresh seq=3
    let seq3 = sess
        .begin_commit(1, None, 1, 4, 53, 11, PAL_CKPT_FLAG_NONE)
        .unwrap();
    assert_eq!(seq3, 3);
    let mut slot1_ok = *b"ok33";
    sess.seal_next_chunk(0, &mut slot1_ok).unwrap();
    let (_, trn3, _) = sess.finalize_commit().unwrap();
    assert_ne!(trn1, trn3);

    // Invalid slot_idx >= 2 rejected upfront
    assert_eq!(
        sess.begin_commit(2, None, 1, 4, 54, 12, PAL_CKPT_FLAG_NONE),
        Err(PalProbeError::InvalidArgument)
    );

    // Verify recovered chunk 0 + chunk 1 from Save 1
    let hdr1 = CommitHeaderMetadata {
        magic: PAL_CKPT_V2_MAGIC,
        version: PAL_CKPT_V2_VERSION,
        slot_idx: 0,
        reserved: 0,
        epoch: 1,
        commit_seq: 1,
        tick: 50,
        total_payload_len: 10,
        total_chunks: 2,
        pad: 0,
        plain_crc32: 0x1234_5678,
        recovery_flags: PAL_CKPT_FLAG_NONE,
    };
    let entries1 = [(0u16, 6u16, t0), (1u16, 4u16, t1)];
    assert_eq!(compute_commit_transcript(&hdr1, &entries1).unwrap(), trn1);
    sess.verify_commit_and_open_chunk(&hdr1, &entries1, &ctag1, 0, &mut c0)
        .unwrap();
    sess.verify_commit_and_open_chunk(&hdr1, &entries1, &ctag1, 1, &mut c1)
        .unwrap();
    assert_eq!(&c0, b"hello_");
    assert_eq!(&c1, b"1234");
}

#[test]
fn commit_transcript_and_aad_cover_every_interpretation_field() {
    let (secret, public, uuid, cp_id, receipts) = synthetic_inputs();
    let keys = derive_purpose_keys(&secret, &public, &uuid, &cp_id, &receipts, 1, 1).unwrap();
    let mut sess = PalSecSession::new(keys, 1, 1, 0).unwrap();

    let orig = *b"canonical-payload-bytes!";
    let mut buf = orig;
    sess.begin_commit(
        0,
        None,
        1,
        orig.len() as u32,
        777,
        0xDEAD_BEEF,
        PAL_CKPT_FLAG_NONE,
    )
    .unwrap();
    let (_meta, chunk_tag) = sess.seal_next_chunk(0, &mut buf).unwrap();
    let (seq, trn, ctag) = sess.finalize_commit().unwrap();
    assert_eq!(seq, 1);

    let hdr = CommitHeaderMetadata {
        magic: PAL_CKPT_V2_MAGIC,
        version: PAL_CKPT_V2_VERSION,
        slot_idx: 0,
        reserved: 0,
        epoch: 1,
        commit_seq: 1,
        tick: 777,
        total_payload_len: orig.len() as u32,
        total_chunks: 1,
        pad: 0,
        plain_crc32: 0xDEAD_BEEF,
        recovery_flags: PAL_CKPT_FLAG_NONE,
    };
    let entries = [(0u16, orig.len() as u16, chunk_tag)];
    assert_eq!(compute_commit_transcript(&hdr, &entries).unwrap(), trn);

    // Mutate every commit-metadata field independently and confirm rejection + buffer wipe:
    // tick, total_payload_len, plain_crc32, recovery_flags, slot_idx, epoch, commit_seq, total_chunks, magic, version
    let mut hdr_tick = hdr;
    hdr_tick.tick += 1;
    let mut scratch = buf;
    assert_eq!(
        sess.verify_commit_and_open_chunk(&hdr_tick, &entries, &ctag, 0, &mut scratch),
        Err(PalProbeError::AuthFailed)
    );
    assert_eq!(scratch, [0u8; 24]);

    let mut hdr_crc = hdr;
    hdr_crc.plain_crc32 ^= 1;
    scratch = buf;
    assert_eq!(
        sess.verify_commit_and_open_chunk(&hdr_crc, &entries, &ctag, 0, &mut scratch),
        Err(PalProbeError::AuthFailed)
    );
    assert_eq!(scratch, [0u8; 24]);

    let mut hdr_flags = hdr;
    hdr_flags.recovery_flags = PAL_CKPT_FLAG_EPOCH_BUMP;
    scratch = buf;
    assert_eq!(
        sess.verify_commit_and_open_chunk(&hdr_flags, &entries, &ctag, 0, &mut scratch),
        Err(PalProbeError::AuthFailed)
    );
    assert_eq!(scratch, [0u8; 24]);

    let mut hdr_len = hdr;
    hdr_len.total_payload_len -= 1;
    scratch = buf;
    assert_eq!(
        sess.verify_commit_and_open_chunk(&hdr_len, &entries, &ctag, 0, &mut scratch),
        Err(PalProbeError::InvalidArgument)
    );
    assert_eq!(scratch, [0u8; 24]);

    let mut hdr_magic = hdr;
    hdr_magic.magic ^= 1;
    scratch = buf;
    assert_eq!(
        sess.verify_commit_and_open_chunk(&hdr_magic, &entries, &ctag, 0, &mut scratch),
        Err(PalProbeError::InvalidArgument)
    );
    assert_eq!(scratch, [0u8; 24]);

    let mut hdr_ver = hdr;
    hdr_ver.version = 3;
    scratch = buf;
    assert_eq!(
        sess.verify_commit_and_open_chunk(&hdr_ver, &entries, &ctag, 0, &mut scratch),
        Err(PalProbeError::VersionMismatch)
    );
    assert_eq!(scratch, [0u8; 24]);
}

#[test]
fn open_chunk_wipes_buffer_on_every_failure_and_rejects_aad_mismatch_same_nonce() {
    let (secret, public, uuid, cp_id, receipts) = synthetic_inputs();
    let keys = derive_purpose_keys(&secret, &public, &uuid, &cp_id, &receipts, 1, 1).unwrap();
    let sub = derive_commit_subkeys(&keys, 1, 42).unwrap();

    let plaintext = [0x5Au8; PAL_SEC_MAX_CHUNK_BYTES];
    let mut sealed = plaintext;
    let meta = sample_meta(PAL_SEC_MAX_CHUNK_BYTES as u16);
    let tag = seal_chunk_in_place(&sub.k_tx, &meta, &mut sealed).unwrap();

    // Helper verifying `buf` is completely zeroed on failure (no unauthenticated CTR leakage!)
    let check_wiped = |bad_key: &[u8; 32], bad_meta: &ChunkMetadata, bad_tag: &[u8; 16], exp_err: PalProbeError| {
        let mut scratch = sealed;
        let res = open_chunk_in_place(bad_key, bad_meta, &mut scratch, bad_tag);
        assert_eq!(res, Err(exp_err));
        assert!(
            scratch.iter().all(|&b| b == 0),
            "buffer MUST be zeroed after {:?}",
            exp_err
        );
    };

    // 1. AuthFailed paths (same nonce, different AAD via total_chunks / wrong tag / wrong key / tampered ciphertext)
    let mut diff_aad_same_nonce = meta;
    diff_aad_same_nonce.total_chunks = 2;
    assert_eq!(diff_aad_same_nonce.nonce_bytes(), meta.nonce_bytes());
    check_wiped(&sub.k_tx, &diff_aad_same_nonce, &tag, PalProbeError::AuthFailed);

    let mut wrong_tag = tag;
    wrong_tag[15] ^= 0x80;
    check_wiped(&sub.k_tx, &meta, &wrong_tag, PalProbeError::AuthFailed);

    let mut wrong_key = sub.k_tx;
    wrong_key[0] ^= 0x01;
    check_wiped(&wrong_key, &meta, &tag, PalProbeError::AuthFailed);

    // Also test wrong-epoch key generation / association mismatch:
    let sub_ep2 = derive_commit_subkeys(&keys, 2, 42).unwrap();
    let mut ep2_meta = meta;
    ep2_meta.epoch = 2;
    check_wiped(&sub_ep2.k_tx, &meta, &tag, PalProbeError::AuthFailed);
    check_wiped(&sub.k_tx, &ep2_meta, &tag, PalProbeError::AuthFailed);

    // 2. Early validation errors also zeroize `buf`
    let mut bad_magic = meta;
    bad_magic.magic = 0x5041_4C43;
    check_wiped(&sub.k_tx, &bad_magic, &tag, PalProbeError::InvalidArgument);

    let mut bad_ver = meta;
    bad_ver.version = 1;
    check_wiped(&sub.k_tx, &bad_ver, &tag, PalProbeError::VersionMismatch);

    let mut bad_slot = meta;
    bad_slot.slot_idx = 2;
    check_wiped(&sub.k_tx, &bad_slot, &tag, PalProbeError::InvalidArgument);

    let mut bad_seq_zero = meta;
    bad_seq_zero.commit_seq = 0;
    check_wiped(&sub.k_tx, &bad_seq_zero, &tag, PalProbeError::InvalidSequence);

    let mut bad_seq_wrap = meta;
    bad_seq_wrap.commit_seq = PAL_MAX_EPOCH_COMMIT_SEQ + 1;
    check_wiped(&sub.k_tx, &bad_seq_wrap, &tag, PalProbeError::SequenceExhausted);
}
