use std::collections::HashSet;

use m3_1_crypto_probe::crash_model::{
    seal_reservation_record, CrashPoint, KeyDomain, ModelError, NonceUseEvent,
    PersistentProtocolController, ProtocolState, ReservationKind, SimulatedNvDevice,
    MODEL_RES_RECORD_BYTES,
};
use m3_1_crypto_probe::{derive_purpose_keys, PalProbeError, PAL_APP_OWC_MAX_EPOCH, PAL_ERA_VALUE_U8};

fn test_keys() -> m3_1_crypto_probe::DerivedPurposeKeys {
    derive_purpose_keys(
        &[0xA5u8; 96],
        &[0x3Cu8; 32],
        &[0x11u8; 32],
        &[0x22u8; 32],
        &[0x44u8; 128],
        1,
        1,
    )
    .unwrap()
}

struct NonceOracle {
    used_for_encryption: HashSet<(u32, u64)>,
}

impl NonceOracle {
    fn new() -> Self {
        Self {
            used_for_encryption: HashSet::new(),
        }
    }

    fn record_and_assert_unique(&mut self, epoch: u32, seq: u64) {
        assert!(
            self.used_for_encryption.insert((epoch, seq)),
            "FATAL NONCE REUSE DETECTED for (epoch={}, commit_seq={})",
            epoch,
            seq
        );
    }
}

#[test]
fn crash_before_and_after_reservation_preserve_uniqueness_and_backup() {
    let mut oracle = NonceOracle::new();
    let mut nv = SimulatedNvDevice::new(1);

    // Seed baseline committed checkpoint at (epoch=1, seq=1) on slot 0
    {
        let (mut ctrl, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
        let res = ctrl
            .save_checkpoint(&mut nv, 0, 10, &[b"tick10-chunk0", b"tick10-chunk1"], |e, s| {
                oracle.record_and_assert_unique(e, s)
            })
            .unwrap();
        assert_eq!(res, (1, 1));
    }

    // 1. Crash BEFORE reservation -> seq=2 was never reserved or used; restart re-allocates cleanly
    nv.arm_crash(CrashPoint::BeforeReservation);
    {
        let (mut ctrl, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
        let err = ctrl
            .save_checkpoint(&mut nv, 1, 20, &[b"tick20"], |e, s| {
                oracle.record_and_assert_unique(e, s)
            })
            .unwrap_err();
        assert!(matches!(err, ModelError::Crashed(_)));
    }
    nv.arm_crash(CrashPoint::None);
    {
        let (mut ctrl, best) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
        assert_eq!(ctrl.state(), ProtocolState::Available);
        assert_eq!(ctrl.last_consumed_seq(), 1);
        assert_eq!(best.unwrap().commit_seq, 1);

        // Save now consumes (1, 2) on slot 1 cleanly
        assert_eq!(
            ctrl.save_checkpoint(&mut nv, 1, 20, &[b"tick20"], |e, s| oracle.record_and_assert_unique(e, s))
                .unwrap(),
            (1, 2)
        );
    }

    // 2. Crash AFTER reservation (before footer invalidation or chunk encryption):
    // Even though encryption never started, durable seq=3 MUST remain burned across restart!
    nv.arm_crash(CrashPoint::AfterReservation);
    {
        let (mut ctrl, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
        let err = ctrl
            .save_checkpoint(&mut nv, 0, 30, &[b"tick30"], |e, s| {
                oracle.record_and_assert_unique(e, s)
            })
            .unwrap_err();
        assert!(matches!(err, ModelError::Crashed(_)));
    }
    nv.arm_crash(CrashPoint::None);
    {
        let (mut ctrl, best) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
        assert_eq!(ctrl.state(), ProtocolState::Available);
        assert_eq!(ctrl.last_consumed_seq(), 3);
        assert_eq!(best.unwrap().commit_seq, 2); // Slot 1 (seq=2) intact!

        // Next save gets seq=4, zero OWC wear, zero reuse of seq=3
        assert_eq!(
            ctrl.save_checkpoint(&mut nv, 0, 31, &[b"tick31"], |e, s| oracle.record_and_assert_unique(e, s))
                .unwrap(),
            (1, 4)
        );
    }
    assert_eq!(nv.hw_owc, 1);
}

#[test]
fn crash_during_reservation_enters_fail_closed_recovery_and_advances_epoch() {
    for byte_cut in [1usize, 15, 16, 31] {
        let mut oracle = NonceOracle::new();
        let mut nv = SimulatedNvDevice::new(1);
        {
            let (mut ctrl, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
            ctrl.save_checkpoint(&mut nv, 0, 100, &[b"baseline-slot0"], |e, s| {
                oracle.record_and_assert_unique(e, s)
            })
            .unwrap();
        }

        nv.arm_crash(CrashPoint::DuringReservationWrite { byte_cut });
        {
            let (mut ctrl, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
            let err = ctrl
                .save_checkpoint(&mut nv, 1, 200, &[b"torn-res"], |e, s| {
                    oracle.record_and_assert_unique(e, s)
                })
                .unwrap_err();
            assert!(matches!(err, ModelError::Crashed(_)));
        }

        // Restart sees torn 32B reservation -> MUST NOT silently mark sequence unused!
        nv.arm_crash(CrashPoint::None);
        let (mut ctrl, best) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
        assert_eq!(ctrl.state(), ProtocolState::RecoveryRequired);
        // Existing committed backup in slot 0 (epoch 1, seq 1) is still readable/authentic
        assert_eq!(best.unwrap().commit_seq, 1);
        let mut plain = [0u8; 32];
        let plen = ctrl.open_slot_chunk(&nv, 0, 0, &mut plain).unwrap();
        assert_eq!(&plain[..plen], b"baseline-slot0");

        // Writing in RecoveryRequired is strictly denied (Invariant #3 & #5)
        assert_eq!(
            ctrl.save_checkpoint(&mut nv, 1, 200, &[b"blocked"], |e, s| oracle.record_and_assert_unique(e, s)),
            Err(ModelError::RecoveryRequired)
        );

        // Explicit epoch resolution bumps OWC 1 -> 2, writes EpochFence replacing torn slot
        assert_eq!(ctrl.resolve_via_epoch_advance(&mut nv).unwrap(), 2);
        assert_eq!(ctrl.state(), ProtocolState::Available);
        assert_eq!(nv.hw_owc, 2);

        // Reboot again cleanly in epoch 2 -> Available, allocates (epoch=2, seq=1)
        let (mut ctrl2, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
        assert_eq!(ctrl2.state(), ProtocolState::Available);
        assert_eq!(ctrl2.active_epoch(), 2);
        assert_eq!(ctrl2.last_consumed_seq(), 0);
        let saved = ctrl2
            .save_checkpoint(&mut nv, 1, 201, &[b"epoch2-ok"], |e, s| {
                oracle.record_and_assert_unique(e, s)
            })
            .unwrap();
        assert_eq!(saved, (2, 1));
    }
}

#[test]
fn crash_during_payload_after_payload_and_during_footer_never_reuse_nonce() {
    let mut oracle = NonceOracle::new();
    let crash_points = [
        CrashPoint::DuringFooterInvalidation { byte_cut: 16 },
        CrashPoint::DuringHeaderWrite { byte_cut: 20 },
        CrashPoint::DuringChunkWrite {
            chunk_idx: 0,
            byte_cut: 5,
        },
        CrashPoint::DuringChunkWrite {
            chunk_idx: 1,
            byte_cut: 4,
        },
        CrashPoint::AfterPayloadWrite,
        CrashPoint::DuringCommitFooterWrite { byte_cut: 32 },
    ];

    let mut nv = SimulatedNvDevice::new(1);
    {
        let (mut ctrl, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
        ctrl.save_checkpoint(&mut nv, 0, 10, &[b"stable-A", b"stable-B"], |e, s| {
            oracle.record_and_assert_unique(e, s)
        })
        .unwrap();
    }

    let mut expected_floor = 1u64;
    for cp in crash_points {
        nv.arm_crash(cp);
        {
            let (mut ctrl, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
            let err = ctrl
                .save_checkpoint(&mut nv, 1, 99, &[b"chunk-zero", b"chunk-one!!"], |e, s| {
                    oracle.record_and_assert_unique(e, s)
                })
                .unwrap_err();
            assert!(matches!(err, ModelError::Crashed(_)));
            expected_floor += 1;
        }

        nv.arm_crash(CrashPoint::None);
        let (ctrl, best) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
        assert_eq!(ctrl.state(), ProtocolState::Available);
        assert_eq!(ctrl.last_consumed_seq(), expected_floor);
        // Incomplete slot 1 MUST NOT become valid; slot 0 (seq=1, tick=10) stays recovered!
        let b = best.unwrap();
        assert_eq!(b.commit_seq, 1);
        assert_eq!(b.tick, 10);

        let mut out0 = [0u8; 32];
        let l0 = ctrl.open_slot_chunk(&nv, 0, 0, &mut out0).unwrap();
        assert_eq!(&out0[..l0], b"stable-A");
        // Opening incomplete slot 1 fails closed and zeroes buffer
        out0.fill(0xAA);
        assert!(ctrl.open_slot_chunk(&nv, 1, 0, &mut out0).is_err());
        assert_eq!(out0, [0u8; 32]);
    }

    // Finally complete a commit on slot 1 after all crashes -> consumes next seq
    let (mut ctrl, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
    let (ep, final_seq) = ctrl
        .save_checkpoint(&mut nv, 1, 500, &[b"recovered-ok"], |e, s| {
            oracle.record_and_assert_unique(e, s)
        })
        .unwrap();
    assert_eq!(ep, 1);
    assert_eq!(final_seq, expected_floor + 1);
}

#[test]
fn crash_after_commit_footer_and_during_recovery_are_safe() {
    let mut oracle = NonceOracle::new();
    let mut nv = SimulatedNvDevice::new(1);

    // Commit slot 0 cleanly
    {
        let (mut ctrl, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
        ctrl.save_checkpoint(&mut nv, 0, 1, &[b"s0"], |e, s| oracle.record_and_assert_unique(e, s))
            .unwrap();
    }

    // Save slot 1 and crash right AFTER Commit Footer completed
    nv.arm_crash(CrashPoint::AfterCommitFooter);
    {
        let (mut ctrl, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
        assert!(matches!(
            ctrl.save_checkpoint(&mut nv, 1, 2, &[b"s1-new"], |e, s| oracle.record_and_assert_unique(e, s)),
            Err(ModelError::Crashed(_))
        ));
    }

    // Crash DURING recovery probe twice -> must be read-only / non-destructive!
    nv.arm_crash(CrashPoint::DuringRecoveryRead);
    for _ in 0..2 {
        assert!(matches!(
            PersistentProtocolController::boot_from_nv(test_keys(), &nv, None),
            Err(ModelError::Crashed(_))
        ));
    }

    // Clean recovery selects newly committed slot 1 (seq=2), and next save gets seq=3
    nv.arm_crash(CrashPoint::None);
    let (mut ctrl, best) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
    assert_eq!(ctrl.state(), ProtocolState::Available);
    assert_eq!(best.unwrap().commit_seq, 2);
    assert_eq!(ctrl.last_consumed_seq(), 2);
    assert_eq!(
        ctrl.save_checkpoint(&mut nv, 0, 3, &[b"s0-v3"], |e, s| oracle.record_and_assert_unique(e, s))
            .unwrap(),
        (1, 3)
    );
}

#[test]
fn corrupted_reservations_and_torn_recovery_fence_fail_closed() {
    let mut oracle = NonceOracle::new();
    let mut nv = SimulatedNvDevice::new(1);
    {
        let (mut ctrl, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
        ctrl.save_checkpoint(&mut nv, 0, 10, &[b"slot0"], |e, s| oracle.record_and_assert_unique(e, s))
            .unwrap();
    }

    // 1. Corrupt AEAD tag bit on active reservation -> RecoveryRequired
    let mut nv_tag_bad = nv.clone();
    nv_tag_bad.res_slots[0][31] ^= 0x01;
    let (c1, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv_tag_bad, None).unwrap();
    assert_eq!(c1.state(), ProtocolState::RecoveryRequired);

    // 2. Corrupt reservation epoch/seq byte -> RecoveryRequired
    let mut nv_seq_bad = nv.clone();
    nv_seq_bad.res_slots[0][8] ^= 0x80;
    let (c2, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv_seq_bad, None).unwrap();
    assert_eq!(c2.state(), ProtocolState::RecoveryRequired);

    // 3. Erase both reservation slots while a committed checkpoint exists -> RecoveryRequired (tamper anomaly)
    let mut nv_erased = nv.clone();
    nv_erased.res_slots[0].fill(PAL_ERA_VALUE_U8);
    nv_erased.res_slots[1].fill(PAL_ERA_VALUE_U8);
    let (c3, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv_erased, None).unwrap();
    assert_eq!(c3.state(), ProtocolState::RecoveryRequired);

    // 4. Both reservations corrupted + torn EpochFence during recovery -> stays fail-closed!
    nv.res_slots[0][0] ^= 0xFF;
    nv.res_slots[1].copy_from_slice(&[0x42u8; MODEL_RES_RECORD_BYTES]);
    let (mut c4, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
    assert_eq!(c4.state(), ProtocolState::RecoveryRequired);
    nv.arm_crash(CrashPoint::DuringRecoveryEpochFence { byte_cut: 10 });
    assert!(matches!(
        c4.resolve_via_epoch_advance(&mut nv),
        Err(ModelError::Crashed(_))
    ));
    nv.arm_crash(CrashPoint::None);
    // Reboot after torn EpochFence -> STILL RecoveryRequired (never silently Available!)
    let (mut c5, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
    assert_eq!(c5.state(), ProtocolState::RecoveryRequired);
    assert_eq!(c5.resolve_via_epoch_advance(&mut nv).unwrap(), 3);
    assert_eq!(c5.state(), ProtocolState::Available);
}

#[test]
fn replay_handling_dual_valid_slots_and_repeated_restart_stress() {
    let mut oracle = NonceOracle::new();
    let mut nv = SimulatedNvDevice::new(1);

    // Both slots valid with different sequences: slot 0 = (1, 1), slot 1 = (1, 2)
    {
        let (mut ctrl, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
        ctrl.save_checkpoint(&mut nv, 0, 100, &[b"slot0-seq1"], |e, s| {
            oracle.record_and_assert_unique(e, s)
        })
        .unwrap();
        ctrl.save_checkpoint(&mut nv, 1, 200, &[b"slot1-seq2"], |e, s| {
            oracle.record_and_assert_unique(e, s)
        })
        .unwrap();
    }
    let (ctrl, best) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
    assert_eq!(best.unwrap().commit_seq, 2);
    assert_eq!(best.unwrap().tick, 200);
    assert_eq!(ctrl.last_consumed_seq(), 2);

    // Simulated intra-epoch rollback attack on checkpoint slots ONLY:
    // Attacker overwrites slot 1 (seq=2) with erased, leaving slot 0 (seq=1) valid,
    // while authentic ResSlot still remembers seq=2!
    let mut nv_intra_replay = nv.clone();
    nv_intra_replay.ckpt_slots[1] = Default::default();
    let (mut ctrl_replay, best_replay) =
        PersistentProtocolController::boot_from_nv(test_keys(), &nv_intra_replay, None).unwrap();
    assert_eq!(best_replay.unwrap().commit_seq, 1); // Old authentic checkpoint readable (Invariant #6)
    assert_eq!(ctrl_replay.last_consumed_seq(), 2); // Sequence floor STILL >= 2!
    let next = ctrl_replay
        .save_checkpoint(&mut nv_intra_replay, 1, 201, &[b"seq3"], |e, s| {
            oracle.record_and_assert_unique(e, s)
        })
        .unwrap();
    assert_eq!(next, (1, 3)); // Never reuses seq=2!

    // Reservation rollback tamper check: valid checkpoint seq=2 alongside downgraded ResSlot=1 -> RecoveryRequired!
    let mut nv_res_replay = nv.clone();
    let old_res = seal_reservation_record(&test_keys(), 0, 0, ReservationKind::Reserved, 1, 1).unwrap();
    nv_res_replay.res_slots[0] = old_res;
    nv_res_replay.res_slots[1] = [PAL_ERA_VALUE_U8; MODEL_RES_RECORD_BYTES];
    let (c_res_replay, _) =
        PersistentProtocolController::boot_from_nv(test_keys(), &nv_res_replay, None).unwrap();
    assert_eq!(c_res_replay.state(), ProtocolState::RecoveryRequired);

    // Cross-epoch replay rejection after explicit OWC advance:
    {
        let (mut ctrl_ep, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
        assert_eq!(ctrl_ep.resolve_via_epoch_advance(&mut nv).unwrap(), 2);
    }
    let (ctrl_e2, best_e2) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
    assert!(best_e2.is_none()); // Both epoch=1 slots rejected once hw_owc=2
    let mut dummy = [0u8; 32];
    assert_eq!(
        ctrl_e2.open_slot_chunk(&nv, 1, 0, &mut dummy),
        Err(ModelError::Probe(PalProbeError::EpochRejected))
    );
    assert_eq!(dummy, [0u8; 32]);

    // 25-cycle mixed crash/restart/commit/resolve stress loop verifying zero collisions globally
    let pattern = [
        CrashPoint::None,
        CrashPoint::BeforeReservation,
        CrashPoint::AfterReservation,
        CrashPoint::DuringChunkWrite {
            chunk_idx: 0,
            byte_cut: 7,
        },
        CrashPoint::DuringReservationWrite { byte_cut: 11 },
        CrashPoint::None,
        CrashPoint::DuringCommitFooterWrite { byte_cut: 20 },
        CrashPoint::AfterCommitFooter,
        CrashPoint::DuringFooterInvalidation { byte_cut: 4 },
        CrashPoint::None,
    ];
    for i in 0..25usize {
        let cp = pattern[i % pattern.len()];
        nv.arm_crash(cp);
        let (mut c, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
        if c.state() == ProtocolState::RecoveryRequired {
            nv.arm_crash(CrashPoint::None);
            c.resolve_via_epoch_advance(&mut nv).unwrap();
            continue;
        }
        let target_slot = (i % 2) as u8;
        let _ = c.save_checkpoint(
            &mut nv,
            target_slot,
            1000 + i as u32,
            &[b"stress-a", b"stress-b"],
            |e, s| oracle.record_and_assert_unique(e, s),
        );
        nv.arm_crash(CrashPoint::None);
    }
}

#[test]
fn three_domain_nonce_ledger_and_slot_binding_audit() {
    let mut per_domain: HashSet<(KeyDomain, u32, [u8; 12])> = HashSet::new();
    let mut raw_12b_global: HashSet<[u8; 12]> = HashSet::new();
    let mut res_count = 0usize;
    let mut chunk_count = 0usize;
    let mut commit_count = 0usize;

    let mut record_event = |ev: NonceUseEvent| {
        assert!(
            per_domain.insert((ev.domain, ev.epoch, ev.nonce)),
            "PER-DOMAIN NONCE REUSE: {:?}",
            ev
        );
        assert!(
            raw_12b_global.insert(ev.nonce),
            "GLOBAL 12-BYTE WIRE NONCE COLLISION ACROSS DOMAINS: {:?}",
            ev
        );
        match ev.domain {
            KeyDomain::Reservation => {
                assert_eq!(&ev.nonce[10..12], b"RS");
                res_count += 1;
            }
            KeyDomain::Chunk => {
                assert_eq!(ev.nonce[11], 0x01);
                chunk_count += 1;
            }
            KeyDomain::CommitMetadata => {
                assert_eq!(&ev.nonce[9..12], b"CMT");
                commit_count += 1;
            }
        }
    };

    let mut nv = SimulatedNvDevice::new(1);

    // 1. Clean dual-chunk commits + faults + torn reservation retries + EpochFence writes
    let ops = [
        CrashPoint::None,
        CrashPoint::DuringChunkWrite {
            chunk_idx: 1,
            byte_cut: 3,
        },
        CrashPoint::None,
        CrashPoint::DuringReservationWrite { byte_cut: 12 },
        CrashPoint::None,
        CrashPoint::DuringCommitFooterWrite { byte_cut: 16 },
        CrashPoint::None,
        CrashPoint::AfterReservation,
        CrashPoint::None,
    ];
    for (idx, &cp) in ops.iter().enumerate() {
        nv.arm_crash(cp);
        let (mut ctrl, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
        if ctrl.state() == ProtocolState::RecoveryRequired {
            nv.arm_crash(CrashPoint::None);
            ctrl.resolve_via_epoch_advance_with_ledger(&mut nv, &mut record_event)
                .unwrap();
            let (mut ctrl2, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
            ctrl2
                .save_checkpoint_with_ledger(
                    &mut nv,
                    (idx % 2) as u8,
                    50 + idx as u32,
                    &[b"chunk-a", b"chunk-b"],
                    |_, _| {},
                    &mut record_event,
                )
                .unwrap();
            continue;
        }
        let _ = ctrl.save_checkpoint_with_ledger(
            &mut nv,
            (idx % 2) as u8,
            50 + idx as u32,
            &[b"chunk-a", b"chunk-b"],
            |_, _| {},
            &mut record_event,
        );
        nv.arm_crash(CrashPoint::None);
    }

    assert!(res_count >= 9);
    assert!(chunk_count >= 12);
    assert!(commit_count >= 5);

    // 2. Reservation slot transposition check: copying ResSlot 0 verbatim into ResSlot 1
    // must FAIL authentication because `res_slot_idx` is bound into `nonce[8]`.
    let mut nv_transposed = nv.clone();
    nv_transposed.res_slots[1] = nv_transposed.res_slots[0];
    let (ctrl_tr, _) =
        PersistentProtocolController::boot_from_nv(test_keys(), &nv_transposed, None).unwrap();
    assert_eq!(ctrl_tr.state(), ProtocolState::RecoveryRequired);
}

#[test]
fn owc_exhaustion_and_disagreement_fail_closed_matrix() {
    let mut nv = SimulatedNvDevice::new(PAL_APP_OWC_MAX_EPOCH);
    {
        let (mut ctrl, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
        ctrl.save_checkpoint(&mut nv, 0, 700, &[b"max-epoch-ok"], |_, _| {})
            .unwrap();
    }

    // 1. OWC exhausted at 10,000 + torn reservation -> permanent RecoveryRequired write deadlock,
    // while committed epoch=10,000 backup slot remains readable read-only!
    nv.arm_crash(CrashPoint::DuringReservationWrite { byte_cut: 8 });
    {
        let (mut ctrl, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
        assert!(matches!(
            ctrl.save_checkpoint(&mut nv, 1, 701, &[b"torn-at-max"], |_, _| {}),
            Err(ModelError::Crashed(_))
        ));
    }
    nv.arm_crash(CrashPoint::None);
    let (mut deadlocked, best) =
        PersistentProtocolController::boot_from_nv(test_keys(), &nv, None).unwrap();
    assert_eq!(deadlocked.state(), ProtocolState::RecoveryRequired);
    assert_eq!(best.unwrap().tick, 700);
    let mut buf = [0u8; 32];
    let len = deadlocked.open_slot_chunk(&nv, 0, 0, &mut buf).unwrap();
    assert_eq!(&buf[..len], b"max-epoch-ok");
    // Cannot advance epoch beyond PAL_APP_OWC_MAX_EPOCH (10,000) -> fails closed!
    assert_eq!(
        deadlocked.resolve_via_epoch_advance(&mut nv),
        Err(ModelError::Probe(PalProbeError::EpochRejected))
    );
    assert_eq!(
        deadlocked.save_checkpoint(&mut nv, 1, 702, &[b"blocked"], |_, _| {}),
        Err(ModelError::RecoveryRequired)
    );

    // 2. OWC ahead of BOTH valid reservations (replayed epoch-1 slots while hw_owc=2) -> RecoveryRequired!
    let mut nv_owc_ahead = SimulatedNvDevice::new(1);
    {
        let (mut c, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv_owc_ahead, None).unwrap();
        c.save_checkpoint(&mut nv_owc_ahead, 0, 1, &[b"e1-s1"], |_, _| {})
            .unwrap();
        c.save_checkpoint(&mut nv_owc_ahead, 1, 2, &[b"e1-s2"], |_, _| {})
            .unwrap();
    }
    // Simulate OWC externally / previously bumped to 2 while attacker left old epoch-1 ResSlots in place
    nv_owc_ahead.hw_owc = 2;
    let (c_ahead, _) =
        PersistentProtocolController::boot_from_nv(test_keys(), &nv_owc_ahead, None).unwrap();
    assert_eq!(c_ahead.state(), ProtocolState::RecoveryRequired);

    // 3. Same-epoch valid reservation disagreement (gap >= 2 -> restored old slot 0) -> RecoveryRequired!
    let mut nv_gap = SimulatedNvDevice::new(1);
    nv_gap.res_slots[0] =
        seal_reservation_record(&test_keys(), 0, 0, ReservationKind::Reserved, 1, 1).unwrap();
    nv_gap.res_slots[1] =
        seal_reservation_record(&test_keys(), 1, 1, ReservationKind::Reserved, 1, 4).unwrap();
    let (c_gap, _) = PersistentProtocolController::boot_from_nv(test_keys(), &nv_gap, None).unwrap();
    assert_eq!(c_gap.state(), ProtocolState::RecoveryRequired);

    // 4. Same-epoch valid reservation clone (both seq=2 -> abnormal state) -> RecoveryRequired!
    let mut nv_clone = SimulatedNvDevice::new(1);
    nv_clone.res_slots[0] =
        seal_reservation_record(&test_keys(), 0, 0, ReservationKind::Reserved, 1, 2).unwrap();
    nv_clone.res_slots[1] =
        seal_reservation_record(&test_keys(), 1, 1, ReservationKind::Reserved, 1, 2).unwrap();
    let (c_clone, _) =
        PersistentProtocolController::boot_from_nv(test_keys(), &nv_clone, None).unwrap();
    assert_eq!(c_clone.state(), ProtocolState::RecoveryRequired);

    // 5. Cross-epoch disagreement where old slot persisted alongside seq=1 (missing seq=1 overwrite) -> RecoveryRequired!
    let mut nv_cross_bad = SimulatedNvDevice::new(2);
    nv_cross_bad.res_slots[0] =
        seal_reservation_record(&test_keys(), 0, 0, ReservationKind::Reserved, 1, 5).unwrap();
    nv_cross_bad.res_slots[1] =
        seal_reservation_record(&test_keys(), 1, 0, ReservationKind::Reserved, 2, 1).unwrap();
    let (c_cross, _) =
        PersistentProtocolController::boot_from_nv(test_keys(), &nv_cross_bad, None).unwrap();
    assert_eq!(c_cross.state(), ProtocolState::RecoveryRequired);

    // 6. Future reservation ahead of hw_owc (un-incremented OWC) -> RecoveryRequired!
    let mut nv_future = SimulatedNvDevice::new(1);
    nv_future.res_slots[0] =
        seal_reservation_record(&test_keys(), 0, 0, ReservationKind::EpochFence, 2, 0).unwrap();
    let (c_fut, _) =
        PersistentProtocolController::boot_from_nv(test_keys(), &nv_future, None).unwrap();
    assert_eq!(c_fut.state(), ProtocolState::RecoveryRequired);
}
