/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (c) 2026 lyra XE1POC (changes) */
/* Phase 2 (TDMA) following, receive only. From lyra XE1POC's test_tdma_access.inc: test_nid_dwell, test_lcch_follow,
 * test_lcch_regroup, mbt_air, and the receive half of test_fdma_explicit and test_tdma_access. The rest is this fork's. */
#include "p25p2/p2.h"

static void test_nid_dwell(void)
{
    static const p25_follow_cc_t cc[] = { { .hz = 450000000u } };
    p25_follow_cfg_t cfg = { .nac = NAC, .tdma_rx = true, .tdma_cc = true, .ncc = 1, .cc = cc };
    p25_follow_t f;
    uint8_t b[P25_TSBK_BYTES], air[P25_UNIT_BYTES_MAX];
    p25_rx_unit_t u = { .duid = P25_DUID_TSDU, .nac = NAC, .nsyms = 180, .air = air };
    cc_alive = false;
    for (unsigned mode = 0; mode < 3; ++mode) {
        ntunes = 0;
        now_ms = 10000;
        p25_follow_begin(&f, &cfg, &fhooks, NULL, now_ms);
        retune(&f);
        mk_net(b, WACN, SYSID);
        b[10] ^= 1; // valid NID, bad block CRC
        u.nac = mode == 2 ? NAC ^ 1u : NAC;
        p25_unit_begin(air, 180, u.nac, P25_DUID_TSDU, P25_SS_IDLE);
        p25_block_put(air, 0, b);
        p25_follow_unit(&f, &u, now_ms);
        run_ms(&f, P25_FOLLOW_DWELL_MS);
        CHECK(view(&f).state == P25_FOLLOW_HUNT && !view(&f).blocks, "NID alone cannot lock");
        if (mode == 2) {
            CHECK(ntunes == 2 && view(&f).cc_tdma, "foreign NAC gets no extra dwell");
        } else if (mode == 1) {
            p25_follow_unit(&f, &u, now_ms);
            run_ms(&f, P25_FOLLOW_DWELL_MS);
            CHECK(ntunes == 2 && view(&f).cc_tdma, "invalid blocks cannot pin the FDMA probe");
            run_ms(&f, P25_FOLLOW_DWELL_MS);
            CHECK(ntunes == 3 && !view(&f).cc_tdma, "TDMA still gets one normal probe");
        } else {
            CHECK(ntunes == 1 && !view(&f).cc_tdma, "matching NID gets one extra dwell");
            cc_unit_ss(&f, P25_SS_IDLE);
            CHECK(view(&f).state == P25_FOLLOW_CONTROL && view(&f).nac == NAC,
                  "CRC-checked network status completes the lock");
        }
        p25_follow_end(&f);
    }
}

static void test_lcch_follow(void)
{
    static const p25_follow_cc_t cc[] = { { .hz = HZ_CC1, .tx_hz = HZ_CC1_IN } };
    p25_follow_t f;
    p25_follow_cfg_t cfg = { .wacn = WACN, .sysid = SYSID, .nac = P25_NAC_ANY,
        .flags = P25_FOLLOW_TX | P25_FOLLOW_NO_REG | P25_FOLLOW_SKIP_ENC,
        .tdma_rx = true, .tdma_cc = true, .unit_id = OUR_UNIT, .talk_group = 100, .ncc = 1, .cc = cc };
    uint8_t b[P25_TSBK_BYTES];
    uint8_t pdu[P2_LCCH_BYTES] = { [0] = 0x1C, [19] = NAC >> 4, [20] = (NAC & 15u) << 4 };

    ntunes = nsends = 0;
    now_ms = 10000;
    cc_alive = false;
    p25_follow_begin(&f, &cfg, &ahooks, NULL, now_ms);
    retune(&f);
    mk_net(b, WACN, SYSID);
    pdu[1] = 0x7B;
    memcpy(pdu + 2, b + 2, 8);
    p25_follow_lcch(&f, pdu, now_ms);
    CHECK(view(&f).state == P25_FOLLOW_HUNT, "LCCH callback cannot preempt the FDMA probe");
    run_ms(&f, P25_FOLLOW_DWELL_MS);
    CHECK(ntunes == 2 && tunes[1].what == P25_FOLLOW_TUNE_LCCH && tunes[1].hz == HZ_CC1,
          "TDMA control probe follows the FDMA probe on the same carrier");
    p25_follow_lcch(&f, pdu, now_ms);
    CHECK(view(&f).state == P25_FOLLOW_CONTROL && view(&f).cc_tdma &&
          view(&f).nac == NAC && view(&f).wacn == WACN && view(&f).sysid == SYSID,
          "LCCH network broadcast qualifies the control channel");

    p25_follow_ptt(&f, true, now_ms);
    run_ms(&f, 200);
    CHECK(view(&f).req == P25_REQ_IDLE && nsends == 0, "LCCH cannot send an FDMA access request");
    p25_follow_ptt(&f, false, now_ms);

    mk_iden(b, P25_OP_IDEN_UP_TDMA, 2, 3, 450006250u, 100);
    pdu[1] = 0x73;
    memcpy(pdu + 2, b + 2, 8);
    mk_grant(b, P25_OP_GRP_V_GRANT, 0, 0x2003, 100, 4444);
    pdu[10] = 0x40;
    memcpy(pdu + 11, b + 2, 8);
    pdu[20] ^= 0x10;
    p25_follow_lcch(&f, pdu, now_ms);
    CHECK(ntunes == 2 && !(view(&f).idens & 4u), "foreign NAC cannot change the channel plan or grant a call");
    pdu[20] ^= 0x10;
    pdu[0] |= 1u;
    p25_follow_lcch(&f, pdu, now_ms);
    CHECK(ntunes == 2 && !(view(&f).idens & 4u), "protected LCCH cannot change the band plan or grant a call");
    pdu[0] &= ~1u;
    p25_follow_lcch(&f, pdu, now_ms);
    p25_follow_view_t v = view(&f);
    CHECK(v.state == P25_FOLLOW_VOICE && v.voice_tdma && v.voice_slot == 1 && v.src == 4444 &&
          v.tg == 100 && ntunes == 3 && tunes[2].what == P25_FOLLOW_TUNE_GROUP && tunes[2].hz == 450018750u,
          "combined LCCH band plan and grant select the right voice carrier and slot");

    retune(&f);
    p25_follow_tdma_voice(&f, 4444, now_ms);
    p25_follow_tdma_end(&f, now_ms);
    CHECK(ntunes == 4 && tunes[3].what == P25_FOLLOW_TUNE_LCCH && tunes[3].hz == HZ_CC1,
          "voice terminator returns to TDMA control");
    retune(&f);
    run_ms(&f, 360);
    CHECK(ntunes == 4 && view(&f).state == P25_FOLLOW_CONTROL && view(&f).cc_tdma,
          "allow a complete superframe for LCCH reacquisition after voice");
    memset(pdu + 1, 0, 18);
    pdu[1] = 0x7B;
    mk_net(b, WACN, SYSID);
    memcpy(pdu + 2, b + 2, 8);
    p25_follow_lcch(&f, pdu, now_ms);
    run_ms(&f, 240);
    CHECK(view(&f).state == P25_FOLLOW_HUNT && ntunes == 5,
          "normal LCCH loss timeout after reacquisition");
    p25_follow_end(&f);
}

static void test_lcch_regroup(void)
{
    static const p25_follow_cc_t cc[] = { { .hz = HZ_CC1 } };
    p25_follow_t f;
    p25_follow_cfg_t cfg = { .wacn = WACN, .sysid = SYSID, .nac = NAC, .tdma_rx = true,
        .tdma_cc = true, .talk_group = 32101, .flags = P25_FOLLOW_SKIP_ENC, .ncc = 1, .cc = cc };
    uint8_t net[P2_LCCH_BYTES] = { [0] = 0x1C, [1] = 0x7B, [19] = NAC >> 4, [20] = (NAC & 15u) << 4 };
    uint8_t plan[P2_LCCH_BYTES] = { [0] = 0x1C, [1] = 0x73, [19] = NAC >> 4, [20] = (NAC & 15u) << 4 };
    uint8_t grant[P2_LCCH_BYTES] = { 0x1C, 0xA4, 0x90, 13, 0, 0x20, 3, 0x40, 5, 0x7D, 0x65, 0, 0x11, 0x5C,
        [19] = NAC >> 4, [20] = (NAC & 15u) << 4 };
    const uint8_t update[P2_LCCH_BYTES] = { 0x1C, 0xA5, 0x90, 11, 0x20, 3, 0, 99, 0x20, 1, 0x7D, 0x65,
        [19] = NAC >> 4, [20] = (NAC & 15u) << 4 };
    uint8_t b[P25_TSBK_BYTES];

    ntunes = 0;
    now_ms = 10000;
    cc_alive = false;
    p25_follow_begin(&f, &cfg, &ahooks, NULL, now_ms);
    retune(&f);
    run_ms(&f, P25_FOLLOW_DWELL_MS);
    mk_net(b, WACN, SYSID);
    memcpy(net + 2, b + 2, 8);
    p25_follow_lcch(&f, net, now_ms);
    mk_iden(b, P25_OP_IDEN_UP_TDMA, 2, 3, 450006250u, 100);
    memcpy(plan + 2, b + 2, 8);
    p25_follow_lcch(&f, plan, now_ms);
    grant[3] = 12;
    p25_follow_lcch(&f, grant, now_ms);
    CHECK(ntunes == 2, "a Motorola grant with an invalid length cannot tune");
    grant[3] = 13;
    grant[2] = 0x91;
    p25_follow_lcch(&f, grant, now_ms);
    CHECK(ntunes == 2, "a different manufacturer cannot author a Motorola grant");
    grant[2] = 0x90;
    grant[4] = P25_SVC_PROTECTED;
    p25_follow_lcch(&f, grant, now_ms);
    CHECK(ntunes == 2 && view(&f).enc_skip == 1, "a protected supergroup grant is skipped");
    grant[4] = 0;
    p25_follow_lcch(&f, grant, now_ms);
    CHECK(ntunes == 2, "this follower skips the call for the rejoin time after its encrypted grant");
    for (unsigned t = 0; t < P25_FOLLOW_REJOIN_MS; t += 60) {
        run_ms(&f, 60);
        p25_follow_lcch(&f, net, now_ms);
    }
    p25_follow_lcch(&f, grant, now_ms);
    CHECK(ntunes == 3 && view(&f).tg == 32101 && view(&f).src == 4444 && view(&f).voice_slot == 1 &&
          tunes[2].hz == 450018750u && tunes[2].what == P25_FOLLOW_TUNE_GROUP,
          "explicit Motorola grant tunes the supergroup's downlink");
    retune(&f);
    p25_follow_tdma_voice(&f, 4444, now_ms);
    p25_follow_tdma_end(&f, now_ms);
    retune(&f);
    p25_follow_lcch(&f, update, now_ms);
    CHECK(ntunes == 5 && view(&f).tg == 32101 && tunes[4].hz == 450006250u,
          "a dual Motorola update can follow the listed second supergroup");
    retune(&f);
    p25_follow_tdma_voice(&f, 4444, now_ms);
    p25_follow_tdma_end(&f, now_ms);
    retune(&f);
    const uint8_t mixed[P2_LCCH_BYTES] = { 0x1C, 0x83, 0x90, 0, 0, 99, 0x20, 1,
        0xA3, 0x90, 11, 0, 0x20, 3, 0x7D, 0x65, 0, 0x11, 0x5C, NAC >> 4, (NAC & 15u) << 4 };
    p25_follow_lcch(&f, mixed, now_ms);
    CHECK(ntunes == 7 && view(&f).tg == 32101 && view(&f).src == 4444 && tunes[6].hz == 450018750u,
          "an implicit grant after the seven-byte Motorola update still tunes the wanted supergroup");
    p25_follow_end(&f);
}

static void mbt_air(p25_rx_unit_t *unit, uint8_t *air, uint8_t head[P25_TSBK_BYTES],
                    const uint8_t data[P25_TSBK_BYTES])
{
    unit->nsyms = p25_blocks_syms(2);
    p25_tsbk_seal(head);
    p25_unit_begin(air, unit->nsyms, unit->nac, P25_DUID_PDU, P25_SS_IDLE);
    p25_block_put(air, 0, head);
    p25_block_put(air, 1, data);
}

// A Phase 1 control channel held, identifier 1 (FDMA) and identifier 2 (two slots, 450.00625 MHz, 12.5 kHz) known
static void p2_hold(p25_follow_t *f, const p25_follow_cfg_t *cfg)
{
	uint8_t b[P25_TSBK_BYTES];

	ntunes = nsends = nfallback = 0;
	now_ms = 10000;
	cc_alive = true;
	send_refuse = false;
	p25_follow_begin(f, cfg, &ahooks, NULL, now_ms);
	retune(f);
	site_ident(f, 3);
	mk_iden(b, P25_OP_IDEN_UP, 1, 0, 851006250, 50);
	p25_follow_tsbk(f, b, NAC, now_ms);
	mk_iden(b, P25_OP_IDEN_UP_TDMA, 2, 3, 450006250u, 100);
	p25_follow_tsbk(f, b, NAC, now_ms);
}
static void p2_grant(p25_follow_t *f, uint8_t op, uint8_t svc, uint16_t ch, uint32_t src)
{
	uint8_t b[P25_TSBK_BYTES];

	mk_grant(b, op, svc, ch, 100, src);
	p25_follow_tsbk(f, b, NAC, now_ms);
}
// The same block as the first message of a LCCH PDU
static void p2_lcch_msg(p25_follow_t *f, uint8_t mac_op, const uint8_t b[P25_TSBK_BYTES])
{
	uint8_t pdu[P2_LCCH_BYTES] = { [0] = 0x1C, [1] = mac_op, [19] = NAC >> 4, [20] = (NAC & 15u) << 4 };

	memcpy(pdu + 2, b + 2, 8);
	p25_follow_lcch(f, pdu, now_ms);
}
// A LCCH held (from begin: the Phase 1 probe, then the Phase 2 one), its network status repeated for ms
static void p2_lcch_run(p25_follow_t *f, uint32_t ms)
{
	uint8_t b[P25_TSBK_BYTES];

	mk_net(b, WACN, SYSID);
	for (uint32_t end = now_ms + ms; now_ms < end;) {
		p2_lcch_msg(f, 0x7B, b);
		run_ms(f, 60);
	}
}

// Patches (TIA-102.AABH): a supergroup is followed for a member we follow, however the control channel announces it
static void patch_begin(p25_follow_t *f, const p25_follow_cfg_t *cfg)
{
	p2_hold(f, cfg);
	CHECK(view(f).state == P25_FOLLOW_CONTROL, "patch: control channel held");
}
static void patch_tsbk(p25_follow_t *f, uint8_t op, uint8_t mfid, const uint8_t arg[8], uint16_t nac)
{
	uint8_t b[P25_TSBK_BYTES] = { op, mfid };

	memcpy(b + 2, arg, 8);
	p25_follow_tsbk(f, b, nac, now_ms);
}
static void patch_leave(p25_follow_t *f)
{
	retune(f);
	unit_duid(f, P25_DUID_LDU1);
	unit_duid(f, P25_DUID_TDULC);
	retune(f);
	run_ms(f, P25_FOLLOW_REJOIN_MS + 100);
	CHECK(view(f).state == P25_FOLLOW_CONTROL, "patch: back on the control channel");
}
static void test_patch_tsbk(void)
{
	static const p25_follow_cc_t cc[] = { { .hz = HZ_CC1 } };
	static const uint16_t groups[] = { 100, 200 };
	p25_follow_cfg_t cfg = { .wacn = WACN, .sysid = SYSID, .nac = NAC, .talk_group = 100, .groups = groups,
				 .ngroups = 2, .flags = P25_FOLLOW_SKIP_ENC, .ncc = 1, .cc = cc };
	// Supergroup 258 of 99, 98 and 200; its grant on iden 1 channel 10, source 42; its update, second of two
	const uint8_t add[8] = { 1, 2, 0, 99, 0, 98, 0, 200 }, other[8] = { 1, 2, 0, 99, 0, 98, 0, 97 };
	const uint8_t grant[8] = { 0, 0x10, 10, 1, 2, 0, 0, 42 }, enc[8] = { P25_SVC_PROTECTED, 0x10, 10, 1, 2, 0, 0, 42 };
	const uint8_t update[8] = { 0x10, 9, 0, 99, 0x10, 10, 1, 2 };
	uint8_t cmd[8] = { 0x61, 1, 2, 0, 0, 0, 0, 100 };
	uint8_t b[P25_TSBK_BYTES];
	p25_follow_t f;
	p25_call_t call = { .have_lc = true, .algid = P25_ALGID_CLEAR, .lc = { .lcf = P25_LCF_GROUP, .tgid = 258, .src = 42 } };

	patch_begin(&f, &cfg);
	patch_tsbk(&f, 2, 0x90, grant, NAC);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL, "patch: an unannounced supergroup is not followed");
	patch_tsbk(&f, 0, 0x90, other, NAC);
	patch_tsbk(&f, 0x40, 0x90, add, NAC);
	patch_tsbk(&f, 0, 0x91, add, NAC);
	patch_tsbk(&f, 0, 0x90, add, NAC + 1);
	patch_tsbk(&f, 2, 0x90, grant, NAC);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL, "patch: strangers', protected, foreign and other systems' patches ignored");
	patch_tsbk(&f, 0, 0x90, add, NAC);
	patch_tsbk(&f, 2, 0x90, grant, NAC);
	CHECK(view(&f).state == P25_FOLLOW_VOICE && view(&f).tg == 258 && view(&f).patch_tg == 200 &&
	      view(&f).src == 42 && view(&f).voice_hz == HZ_VA && tunes[ntunes - 1].id == 258,
	      "patch: Motorola patch of a followed group");
	retune(&f);
	unit_duid(&f, P25_DUID_LDU1);
	p25_follow_call(&f, &call, now_ms);
	CHECK(view(&f).state == P25_FOLLOW_VOICE && !view(&f).wrong_call, "patch: its own link control keeps the call");
	call.lc.tgid = 777;
	p25_follow_call(&f, &call, now_ms);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL && view(&f).wrong_call == 1, "patch: another group's call is left");
	retune(&f);
	run_ms(&f, P25_FOLLOW_REJOIN_MS + 100);
	patch_tsbk(&f, 3, 0x90, update, NAC);
	CHECK(view(&f).state == P25_FOLLOW_VOICE && view(&f).tg == 258, "patch: the second call of an update");
	patch_leave(&f);
	patch_tsbk(&f, 2, 0x90, enc, NAC);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL && view(&f).enc_skip == 1, "patch: a protected grant is skipped");
	run_ms(&f, P25_FOLLOW_REJOIN_MS + 100);
	mk_grant(b, P25_OP_GRP_V_GRANT, 0, 0x100A, 258, 42);
	p25_follow_tsbk(&f, b, NAC, now_ms);
	CHECK(view(&f).state == P25_FOLLOW_VOICE && view(&f).patch_tg == 200, "patch: granted by the standard's grant");
	patch_leave(&f);
	patch_tsbk(&f, 1, 0x90, add, NAC);
	patch_tsbk(&f, 2, 0x90, grant, NAC);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL, "patch: deleted");
	patch_tsbk(&f, 0, 0x90, add, NAC);
	run_ms(&f, P25_FOLLOW_REGROUP_MS + 100);
	patch_tsbk(&f, 2, 0x90, grant, NAC);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL, "patch: not announced again, forgotten");

	// The other command (MFID A4): sequence 1, add, group; then its removal, a stale one first
	patch_tsbk(&f, 0x30, 0xA4, cmd, NAC);
	p25_follow_tsbk(&f, b, NAC, now_ms);
	CHECK(view(&f).state == P25_FOLLOW_VOICE && view(&f).patch_tg == 100, "patch: MFID A4 patch followed");
	patch_leave(&f);
	cmd[0] = 2;
	patch_tsbk(&f, 0x30, 0xA4, cmd, NAC);
	p25_follow_tsbk(&f, b, NAC, now_ms);
	CHECK(view(&f).state == P25_FOLLOW_VOICE, "patch: another sequence's removal is ignored");
	patch_leave(&f);
	cmd[0] = 1;
	patch_tsbk(&f, 0x30, 0xA4, cmd, NAC);
	p25_follow_tsbk(&f, b, NAC, now_ms);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL, "patch: MFID A4 patch removed");
	// A member's own grant ends a patch, but not a simulselect, whose calls may carry either group
	cmd[0] = 0x61;
	patch_tsbk(&f, 0x30, 0xA4, cmd, NAC);
	mk_grant(b, P25_OP_GRP_V_GRANT, 0, 0x100A, 100, 42);
	p25_follow_tsbk(&f, b, NAC, now_ms);
	CHECK(view(&f).tg == 100 && !view(&f).patch_tg && !view(&f).alias, "patch: a member's own grant");
	patch_leave(&f);
	patch_tsbk(&f, 2, 0x90, grant, NAC);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL, "patch: ended by its member's own grant");
	cmd[0] = 0xE1;
	patch_tsbk(&f, 0x30, 0xA4, cmd, NAC);
	p25_follow_tsbk(&f, b, NAC, now_ms);
	CHECK(view(&f).tg == 100 && !view(&f).patch_tg && view(&f).alias == 258, "patch: simulselect survives");
	retune(&f);
	call.lc.tgid = 258;
	p25_follow_call(&f, &call, now_ms);
	CHECK(view(&f).state == P25_FOLLOW_VOICE, "patch: a simulselect call under its supergroup is kept");
	p25_follow_end(&f);
}
// The same on a Phase 2 control channel
static void test_patch_lcch(void)
{
	static const p25_follow_cc_t cc[] = { { .hz = HZ_CC1 } };
	static const uint16_t groups[] = { 100 };
	p25_follow_cfg_t cfg = { .wacn = WACN, .sysid = SYSID, .nac = NAC, .tdma_rx = true, .tdma_cc = true,
				 .talk_group = 1, .groups = groups, .ngroups = 1, .ncc = 1, .cc = cc };
	uint8_t add[P2_LCCH_BYTES] = { 0x1C, 0x81, 0x90, 9, 0x7D, 0x65, 0, 99, 0, 100, [19] = NAC >> 4, [20] = (NAC & 15u) << 4 };
	const uint8_t grant[P2_LCCH_BYTES] = { 0x1C, 0xA3, 0x90, 11, 0, 0x20, 3, 0x7D, 0x65, 0, 0x11, 0x5C,
		[19] = NAC >> 4, [20] = (NAC & 15u) << 4 };
	uint8_t b[P25_TSBK_BYTES];
	p25_follow_t f;

	ntunes = 0;
	now_ms = 10000;
	cc_alive = false;
	p25_follow_begin(&f, &cfg, &ahooks, NULL, now_ms);
	retune(&f);
	run_ms(&f, P25_FOLLOW_DWELL_MS);
	retune(&f);
	p2_lcch_run(&f, 60);
	mk_iden(b, P25_OP_IDEN_UP_TDMA, 2, 3, 450006250u, 100);
	p2_lcch_msg(&f, 0x73, b);
	p25_follow_lcch(&f, grant, now_ms);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL, "patch (Phase 2): unannounced");
	p25_follow_lcch(&f, add, now_ms);
	p25_follow_lcch(&f, grant, now_ms);
	CHECK(view(&f).state == P25_FOLLOW_VOICE && view(&f).tg == 32101 && view(&f).patch_tg == 100 &&
	      view(&f).voice_tdma && tunes[ntunes - 1].id == 32101, "patch (Phase 2): followed for its member");
	retune(&f);
	p25_follow_tdma_voice(&f, 4444, now_ms);
	p25_follow_tdma_end(&f, now_ms);
	retune(&f);
	p2_lcch_run(&f, P25_FOLLOW_REJOIN_MS + 100);
	add[1] = 0x89;
	p25_follow_lcch(&f, add, now_ms);
	p25_follow_lcch(&f, grant, now_ms);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL, "patch (Phase 2): member deleted");
	add[1] = 0x81;
	p25_follow_lcch(&f, add, now_ms);
	add[1] = 0x89;
	add[3] = 5;	// no member named: the whole patch
	add[6] = add[7] = add[8] = add[9] = 0;
	p25_follow_lcch(&f, add, now_ms);
	p25_follow_lcch(&f, grant, now_ms);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL, "patch (Phase 2): whole patch deleted");
	p25_follow_end(&f);
}

// Both slots of a carrier, granted on a Phase 1 control channel (lyra's cases), then the timers around a call
static void test_tdma_voice(void)
{
	static const p25_follow_cc_t cc[] = { { .hz = HZ_CC1 } };
	static p25_follow_t f;
	p25_follow_cfg_t cfg = { .wacn = WACN, .sysid = SYSID, .nac = NAC, .flags = P25_FOLLOW_SKIP_ENC, .tdma_rx = true,
				 .unit_id = OUR_UNIT, .talk_group = 100, .ncc = 1, .cc = cc };
	p25_follow_view_t v;
	unsigned n;

	p2_hold(&f, &cfg);
	for (uint8_t slot = 0; slot < 2; slot++) {
		n = ntunes;
		p2_grant(&f, P25_OP_GRP_V_GRANT, 0, (uint16_t)(0x2002 + slot), 1);
		v = view(&f);
		CHECK(v.state == P25_FOLLOW_VOICE && v.voice_tdma && v.voice_slot == slot && v.voice_hz == 450018750u &&
		      ntunes == n + 1 && tunes[n].what == P25_FOLLOW_TUNE_GROUP, "Phase 2 grant and slot %u", slot);
		p25_follow_tdma_end(&f, now_ms);
		p25_follow_tdma_encrypted(&f, now_ms);
		CHECK(view(&f).state == P25_FOLLOW_VOICE && !view(&f).enc, "before the retune nothing heard counts");
		retune(&f);
		p25_follow_tdma_end(&f, now_ms);
		CHECK(view(&f).state == P25_FOLLOW_VOICE, "the end of the call before this one does not end it");
		run_ms(&f, 750);
		p25_follow_tdma_voice(&f, 0, now_ms);
		CHECK(view(&f).src == 1, "a talker not known yet keeps the grant's");
		p25_follow_tdma_voice(&f, 9876, now_ms);
		run_ms(&f, 950);
		CHECK(view(&f).state == P25_FOLLOW_VOICE && view(&f).src == 9876, "Phase 2 voice refresh");
		p25_follow_tdma_end(&f, now_ms);
		CHECK(view(&f).state == P25_FOLLOW_CONTROL && view(&f).cc_hz == HZ_CC1 &&
		      tunes[ntunes - 1].what == P25_FOLLOW_TUNE_CONTROL, "Phase 2 return");
		retune(&f);
		// Its updates are not joined again for P25_FOLLOW_REJOIN_MS, and get no short look
		n = ntunes;
		for (uint32_t t = 0; t + 100 < P25_FOLLOW_REJOIN_MS; t += 100) {
			p2_grant(&f, P25_OP_GRP_V_UPDT, 0, (uint16_t)(0x2002 + slot), 0);
			run_ms(&f, 100);
		}
		CHECK(ntunes == n && view(&f).state == P25_FOLLOW_CONTROL, "updates of the call left: no look");
		run_ms(&f, 100);
		p2_grant(&f, P25_OP_GRP_V_UPDT, 0, (uint16_t)(0x2002 + slot), 0);
		CHECK(ntunes == n + 1 && view(&f).state == P25_FOLLOW_VOICE, "a later update is followed");
		retune(&f);
		run_ms(&f, P25_FOLLOW_VOICE_LOST_MS + 10);
		CHECK(view(&f).state == P25_FOLLOW_CONTROL && view(&f).voice_lost == slot + 1u, "nothing heard: back");
	}
	// A new grant right after the end is another call
	p2_grant(&f, P25_OP_GRP_V_GRANT, 0, 0x2002, 1);
	retune(&f);
	p25_follow_tdma_voice(&f, 1, now_ms);
	p25_follow_tdma_end(&f, now_ms);
	retune(&f);
	p2_grant(&f, P25_OP_GRP_V_GRANT, 0, 0x2002, 2);
	CHECK(view(&f).state == P25_FOLLOW_VOICE && view(&f).src == 2, "a new grant is followed at once");
	retune(&f);
	// Phase 2 reports do nothing on a Phase 1 call
	p25_follow_tdma_voice(&f, 1, now_ms);
	p25_follow_tdma_end(&f, now_ms);
	retune(&f);
	p2_grant(&f, P25_OP_GRP_V_GRANT, 0, 0x100A, 3);
	CHECK(view(&f).state == P25_FOLLOW_VOICE && !view(&f).voice_tdma && view(&f).voice_hz == HZ_VA, "a Phase 1 grant");
	retune(&f);
	p25_follow_tdma_voice(&f, 55, now_ms);
	p25_follow_tdma_encrypted(&f, now_ms);
	p25_follow_tdma_end(&f, now_ms);
	CHECK(view(&f).state == P25_FOLLOW_VOICE && view(&f).src == 3 && !view(&f).enc, "Phase 2 reports ignored there");
	p25_follow_end(&f);

	// Refused without a receiver, without the network's identity (the scrambler needs it), as a unit call, on four slots
	uint8_t b[P25_TSBK_BYTES];

	cfg.wacn = P25_FOLLOW_WACN_ANY;
	now_ms = 10000;
	ntunes = 0;
	p25_follow_begin(&f, &cfg, &ahooks, NULL, now_ms);
	retune(&f);
	mk_rfss(b, P25_TSBK_RFSS, SYSID, 3, 0x1004);
	p25_follow_tsbk(&f, b, NAC, now_ms);
	mk_iden(b, P25_OP_IDEN_UP_TDMA, 2, 3, 450006250u, 100);
	p25_follow_tsbk(&f, b, NAC, now_ms);
	p2_grant(&f, P25_OP_GRP_V_GRANT, 0, 0x2002, 1);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL && view(&f).refused == P25_REFUSE_TDMA && ntunes == 1, "no WACN yet: refused");
	mk_net(b, WACN, SYSID);
	p25_follow_tsbk(&f, b, NAC, now_ms);
	mk_grant(b, P25_OP_UU_V_GRANT, 0, 0x2002, OUR_UNIT, 4242);
	p25_follow_tsbk(&f, b, NAC, now_ms);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL && view(&f).tdma == 2, "a unit call on Phase 2: refused");
	mk_iden(b, P25_OP_IDEN_UP_TDMA, 4, 4, 450006250u, 100);
	p25_follow_tsbk(&f, b, NAC, now_ms);
	p2_grant(&f, P25_OP_GRP_V_GRANT, 0, 0x4002, 1);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL && view(&f).tdma == 3, "four slots: refused");
	p2_grant(&f, P25_OP_GRP_V_GRANT, 0, 0x2002, 1);
	CHECK(view(&f).state == P25_FOLLOW_VOICE && view(&f).voice_tdma, "with the identity: followed");
	p25_follow_end(&f);
}

static void test_tdma_enc(void)
{
	static const p25_follow_cc_t cc[] = { { .hz = HZ_CC1 } };
	static p25_follow_t f;
	p25_follow_cfg_t cfg = { .wacn = WACN, .sysid = SYSID, .nac = NAC, .flags = P25_FOLLOW_SKIP_ENC, .tdma_rx = true,
				 .talk_group = 100, .ncc = 1, .cc = cc };
	p25_follow_view_t v;
	unsigned n;

	// Granted clear, found encrypted on the channel: left at once, and not joined while its updates and its grant repeat
	p2_hold(&f, &cfg);
	p2_grant(&f, P25_OP_GRP_V_GRANT, 0, 0x2003, 7);
	retune(&f);
	p25_follow_tdma_encrypted(&f, now_ms);
	v = view(&f);
	CHECK(v.state == P25_FOLLOW_CONTROL && v.enc && v.enc_skip == 1 && v.refused == P25_REFUSE_ENC && v.refused_tg == 100 &&
	      tunes[ntunes - 1].what == P25_FOLLOW_TUNE_CONTROL, "encrypted: left at once");
	retune(&f);
	n = ntunes;
	for (unsigned k = 0; k < 20; k++) {
		run_ms(&f, 900);
		p2_grant(&f, P25_OP_GRP_V_UPDT, 0, 0x2003, 0);
		p2_grant(&f, P25_OP_GRP_V_GRANT, 0, 0x2003, 7);
	}
	CHECK(ntunes == n && view(&f).follows == 1, "not followed again while it repeats");
	// Another group's call on the carrier's other slot is not that call
	p2_grant(&f, P25_OP_GRP_V_GRANT, 0, 0x2002, 8);
	CHECK(view(&f).state == P25_FOLLOW_VOICE && view(&f).voice_slot == 0, "the other slot is followed");
	retune(&f);
	p25_follow_tdma_encrypted(&f, now_ms);
	retune(&f);
	run_ms(&f, P25_FOLLOW_REJOIN_MS);
	p2_grant(&f, P25_OP_GRP_V_UPDT, 0, 0x2002, 0);
	CHECK(view(&f).state == P25_FOLLOW_VOICE, "gone quiet for the rejoin time: followed again");
	p25_follow_end(&f);
	// Marked encrypted in the grant: never tuned
	p2_hold(&f, &cfg);
	n = ntunes;
	p2_grant(&f, P25_OP_GRP_V_GRANT, P25_SVC_PROTECTED, 0x2003, 7);
	CHECK(ntunes == n && view(&f).enc_skip == 1 && view(&f).refused == P25_REFUSE_ENC, "an encrypted grant is skipped");
	p25_follow_end(&f);

	// Without the skip: held, marked, for as long as it is heard; its terminator ends it as a clear call's does
	cfg.flags = 0;
	p2_hold(&f, &cfg);
	p2_grant(&f, P25_OP_GRP_V_GRANT, 0, 0x2003, 7);
	retune(&f);
	for (unsigned k = 0; k < 10; k++) {
		p25_follow_tdma_encrypted(&f, now_ms);
		run_ms(&f, 500);
	}
	v = view(&f);
	CHECK(v.state == P25_FOLLOW_VOICE && v.enc && v.enc_skip == 0 && v.voice_lost == 0 && v.src == 7, "held, encrypted");
	p25_follow_tdma_end(&f, now_ms);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL && view(&f).voice_lost == 0, "its terminator ends it");
	retune(&f);
	n = ntunes;
	p2_grant(&f, P25_OP_GRP_V_UPDT, 0, 0x2003, 0);
	CHECK(ntunes == n, "its trailing update is skipped");
	p2_grant(&f, P25_OP_GRP_V_GRANT, 0, 0x2003, 9);
	CHECK(view(&f).state == P25_FOLLOW_VOICE && !view(&f).enc, "the next call starts clear");
	p25_follow_end(&f);
}

// Multi-block grants and broadcasts on a Phase 1 control channel, receive side. The octets are lyra's vectors
static void test_mbt_follow(void)
{
	static const p25_follow_cc_t cc[] = { { .hz = HZ_CC1 } };
	static const uint8_t net[] = { 0xBE, 0xE0, 0, 0x10, 4, 0x30, 0, 0x70, 0x35, 0xAE, 0xB7, 0xCE };
	static const uint8_t site[] = { 1, 3, 0x10, 4, 0x30, 0, 0x70, 0, 0x8F, 0x5B, 0x78, 0x99 };
	uint8_t grant[] = { 0, 0, 0x20, 3, 0x40, 5, 0, 100, 0x24, 0xA2, 0xE0, 0x34 };
	uint8_t head[P25_TSBK_BYTES] = { 0x37, 0xFD, 0, 1, SYSID >> 8, SYSID & 0xFF, 0x81, P25_OP_NET_STS_BCST };
	uint8_t air[P25_UNIT_BYTES_MAX], b[P25_TSBK_BYTES];
	p25_rx_unit_t unit = { .duid = P25_DUID_PDU, .nac = NAC, .air = air };
	p25_follow_cfg_t cfg = { .wacn = WACN, .sysid = SYSID, .nac = P25_NAC_ANY, .flags = P25_FOLLOW_SKIP_ENC,
				 .tdma_rx = true, .talk_group = 100, .ncc = 1, .cc = cc };
	static p25_follow_t f;
	p25_follow_view_t v;

	nsends = ntunes = 0;
	now_ms = 10000;
	cc_alive = false;
	p25_follow_begin(&f, &cfg, &ahooks, NULL, now_ms);
	retune(&f);
	mbt_air(&unit, air, head, net);
	p25_follow_unit(&f, &unit, now_ms);
	v = view(&f);
	CHECK(v.state == P25_FOLLOW_CONTROL && v.wacn == WACN && v.sysid == SYSID && v.nac == NAC && v.cc_pair_known,
	      "explicit network status qualifies the control channel");
	head[7] = P25_OP_RFSS_STS_BCST;
	mbt_air(&unit, air, head, site);
	p25_follow_unit(&f, &unit, now_ms);
	CHECK(view(&f).site == 3 && view(&f).rfss == 1, "explicit RFSS status identifies the site");
	mk_iden(b, P25_OP_IDEN_UP_TDMA, 2, 3, 450006250u, 100);
	p25_follow_tsbk(&f, b, NAC, now_ms);

	head[3] = 0; head[4] = 0x11; head[5] = 0x5C;	// unit 4444
	head[7] = P25_OP_GRP_V_GRANT;
	mbt_air(&unit, air, head, grant);
	unit.nsyms = p25_blocks_syms(1);
	p25_follow_unit(&f, &unit, now_ms);
	CHECK(ntunes == 1, "a truncated grant is not followed");
	unit.nac ^= 1;
	mbt_air(&unit, air, head, grant);
	p25_follow_unit(&f, &unit, now_ms);
	CHECK(ntunes == 1, "a foreign NAC's grant is not followed");
	unit.nac ^= 1;
	head[0] = 0x17;	// an outbound packet has bit 5 set
	mbt_air(&unit, air, head, grant);
	p25_follow_unit(&f, &unit, now_ms);
	head[0] = 0x37;
	head[2] = 0x90;
	mbt_air(&unit, air, head, grant);
	p25_follow_unit(&f, &unit, now_ms);
	head[2] = 0;
	CHECK(ntunes == 1, "an inbound packet or a manufacturer's is not a grant");
	grant[7] ^= 2;
	mbt_air(&unit, air, head, grant);
	uint32_t bad = view(&f).crc_fail;
	p25_follow_unit(&f, &unit, now_ms);
	CHECK(view(&f).crc_fail == bad + 1 && ntunes == 1, "a bad packet CRC is not followed");
	grant[7] ^= 2;
	head[8] = P25_SVC_PROTECTED;
	mbt_air(&unit, air, head, grant);
	p25_follow_unit(&f, &unit, now_ms);
	CHECK(ntunes == 1 && view(&f).enc_skip == 1, "an encrypted explicit grant is skipped");
	head[8] = 0;
	run_ms(&f, P25_FOLLOW_CC_LOST_MS - 10);
	mk_net(b, WACN, SYSID);
	p25_follow_tsbk(&f, b, NAC, now_ms);
	run_ms(&f, P25_FOLLOW_CC_LOST_MS - 10);
	mbt_air(&unit, air, head, grant);
	p25_follow_unit(&f, &unit, now_ms);
	v = view(&f);
	CHECK(v.state == P25_FOLLOW_VOICE && v.voice_tdma && v.voice_slot == 1 && v.voice_hz == 450018750u && v.tg == 100 &&
	      v.src == 4444 && ntunes == 2 && tunes[1].what == P25_FOLLOW_TUNE_GROUP && nsends == 0,
	      "an explicit Phase 2 grant is followed on its receive channel");
	p25_follow_end(&f);

	// Another system's explicit status refuses the candidate
	cfg.sysid = SYSID ^ 1u;
	p25_follow_begin(&f, &cfg, &ahooks, NULL, now_ms);
	retune(&f);
	head[3] = 1; head[4] = SYSID >> 8; head[5] = SYSID & 0xFF;
	head[7] = P25_OP_NET_STS_BCST;
	mbt_air(&unit, air, head, net);
	p25_follow_unit(&f, &unit, now_ms);
	CHECK(view(&f).state == P25_FOLLOW_HUNT && view(&f).wrong_sys == 1, "another system's explicit status: refused");
	p25_follow_end(&f);
}

// The Phase 2 control channel lost and found again; a Phase 1 one found instead; other systems and NACs
static void test_lcch_loss(void)
{
	static const p25_follow_cc_t cc[] = { { .hz = HZ_CC1 }, { .hz = HZ_CC2 } };
	static p25_follow_t f;
	p25_follow_cfg_t cfg = { .wacn = WACN, .sysid = SYSID, .nac = NAC, .tdma_rx = true, .tdma_cc = true,
				 .talk_group = 100, .ncc = 2, .cc = cc };
	uint8_t b[P25_TSBK_BYTES];
	p25_follow_view_t v;
	unsigned n;

	cc_alive = false;
	ntunes = 0;
	now_ms = 10000;
	p25_follow_begin(&f, &cfg, &ahooks, NULL, now_ms);
	retune(&f);
	// Each candidate is tried as Phase 1, then as Phase 2, in the list's order; then the wait on the first
	run_ms(&f, 4 * (P25_FOLLOW_DWELL_MS + 10));
	CHECK(ntunes == 5 && tunes[0].hz == HZ_CC1 && tunes[0].what == P25_FOLLOW_TUNE_CONTROL && tunes[1].hz == HZ_CC1 &&
	      tunes[1].what == P25_FOLLOW_TUNE_LCCH && tunes[2].hz == HZ_CC2 && tunes[2].what == P25_FOLLOW_TUNE_CONTROL &&
	      tunes[3].hz == HZ_CC2 && tunes[3].what == P25_FOLLOW_TUNE_LCCH && tunes[4].hz == HZ_CC1 &&
	      tunes[4].what == P25_FOLLOW_TUNE_CONTROL, "hunt order with Phase 2: %u tunes", ntunes);
	run_ms(&f, P25_FOLLOW_BACKOFF_MS + 3 * P25_FOLLOW_DWELL_MS + 100);
	CHECK(f.view.cc_tdma && f.view.cc_hz == HZ_CC2, "the second pass reaches the second candidate's Phase 2 probe");
	mk_net(b, WACN, SYSID ^ 1u);
	n = ntunes;
	p2_lcch_msg(&f, 0x7B, b);
	CHECK(view(&f).state == P25_FOLLOW_HUNT && view(&f).wrong_sys == 1 && ntunes == n + 1 && !view(&f).cc_tdma,
	      "another system's LCCH: the next candidate");
	p25_follow_end(&f);

	ntunes = 0;
	now_ms = 10000;
	p25_follow_begin(&f, &cfg, &ahooks, NULL, now_ms);
	retune(&f);
	run_ms(&f, 3 * (P25_FOLLOW_DWELL_MS + 10));
	p2_lcch_run(&f, 5000);
	v = view(&f);
	CHECK(v.state == P25_FOLLOW_CONTROL && v.cc_tdma && v.cc == 1 && v.cc_lost == 0, "held while its messages come");
	mk_net(b, WACN, SYSID);
	{
		uint8_t pdu[P2_LCCH_BYTES] = { [0] = 0x1C, [1] = 0x7B, [19] = NAC >> 4, [20] = ((NAC & 15u) << 4) ^ 0x10 };

		memcpy(pdu + 2, b + 2, 8);
		for (unsigned k = 0; k < 3; k++) {
			p25_follow_lcch(&f, pdu, now_ms);
			run_ms(&f, 60);
		}
		run_ms(&f, 80);
		CHECK(view(&f).state == P25_FOLLOW_HUNT && view(&f).cc_lost == 1, "a foreign NAC's messages do not hold it");
	}
	// The hunt starts from the channel that was held, as the kind it was: Phase 2, then Phase 1
	CHECK(f.view.cc_hz == HZ_CC2 && f.view.cc_tdma, "from the one held, as Phase 2");
	run_ms(&f, P25_FOLLOW_DWELL_MS + 10);
	CHECK(f.view.cc_hz == HZ_CC2 && !f.view.cc_tdma, "its Phase 1 probe");
	run_ms(&f, P25_FOLLOW_DWELL_MS + 10);
	CHECK(f.view.cc_hz == HZ_CC1 && f.view.cc_tdma, "the next candidate, Phase 2 first too");
	run_ms(&f, 4 * P25_FOLLOW_DWELL_MS);
	CHECK(f.view.cc_hz == HZ_CC2 && f.view.cc_tdma, "between passes it waits on the one held, as Phase 2");
	p2_lcch_run(&f, 600);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL && view(&f).cc_tdma, "reacquired");
	// Nothing after a retune back from a call: the longer time, then the hunt
	mk_iden(b, P25_OP_IDEN_UP_TDMA, 2, 3, 450006250u, 100);
	p2_lcch_msg(&f, 0x73, b);
	mk_grant(b, P25_OP_GRP_V_GRANT, 0, 0x2002, 100, 5);
	p2_lcch_msg(&f, 0x40, b);
	CHECK(view(&f).state == P25_FOLLOW_VOICE, "a call from the LCCH");
	retune(&f);
	p25_follow_tdma_voice(&f, 5, now_ms);
	p25_follow_tdma_end(&f, now_ms);
	retune(&f);
	run_ms(&f, P25_FOLLOW_DWELL_MS - 20);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL, "waiting for the first LCCH after a call");
	run_ms(&f, 30);
	CHECK(view(&f).state == P25_FOLLOW_HUNT && view(&f).cc_lost == 2, "none came: hunting");
	// The site answers with a Phase 1 control channel now
	run_ms(&f, P25_FOLLOW_DWELL_MS + 10);
	CHECK(!f.view.cc_tdma, "its Phase 1 probe");
	mk_net(b, WACN, SYSID);
	p25_follow_tsbk(&f, b, NAC, now_ms);
	v = view(&f);
	CHECK(v.state == P25_FOLLOW_CONTROL && !v.cc_tdma, "a Phase 1 control channel");
	run_ms(&f, 900);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL, "with the Phase 1 loss time");
	p25_follow_end(&f);
}

// A Phase 1 control channel lost and found with a Phase 2 try between: what it had told of the system still stands, so a
// registration names the WACN (system WACN "any", the site's RFSS status heard before its network status)
static void test_tdma_identity_kept(void)
{
	static const p25_follow_cc_t cc[] = { { .hz = HZ_CC1, .tx_hz = HZ_CC1_IN } };
	p25_follow_cfg_t cfg = { .wacn = P25_FOLLOW_WACN_ANY, .sysid = P25_FOLLOW_SYSID_ANY, .nac = P25_NAC_ANY, .tdma_rx = true,
				 .tdma_cc = true, .unit_id = OUR_UNIT, .talk_group = 100, .ncc = 1, .cc = cc };
	p25_follow_t f;
	uint8_t b[P25_TSBK_BYTES];

	ntunes = 0;
	now_ms = 10000;
	cc_alive = false;
	p25_follow_begin(&f, &cfg, &ahooks, NULL, now_ms);
	retune(&f);
	mk_net(b, WACN, SYSID);
	p25_follow_tsbk(&f, b, NAC, now_ms);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL && view(&f).wacn == WACN, "held, identity known");
	run_ms(&f, P25_FOLLOW_CC_LOST_MS + P25_FOLLOW_DWELL_MS + 50);
	CHECK(view(&f).state == P25_FOLLOW_HUNT && view(&f).cc_tdma && view(&f).wacn == UINT32_MAX && view(&f).sysid == UINT16_MAX,
	      "the Phase 2 try starts with no identity");
	run_ms(&f, P25_FOLLOW_DWELL_MS + 10);
	CHECK(!view(&f).cc_tdma && view(&f).wacn == WACN && view(&f).sysid == SYSID, "Phase 1's is back after it");
	p25_follow_end(&f);
}

// ── No transmission towards Phase 2 (P25_FOLLOW_TX set throughout) ──
static bool talk_tuned(void)
{
	for (unsigned i = 0; i < ntunes; i++)
		if (tunes[i].what == P25_FOLLOW_TUNE_TALK)
			return true;
	return false;
}
static void test_tdma_no_tx(void)
{
	static const p25_follow_cc_t cc[] = { { .hz = HZ_CC1, .tx_hz = HZ_CC1_IN, .chan = 0x1004 } };
	static p25_follow_t f;
	p25_follow_cfg_t cfg = { .wacn = WACN, .sysid = SYSID, .nac = P25_NAC_ANY, .flags = P25_FOLLOW_TX, .tdma_rx = true,
				 .tdma_cc = true, .unit_id = OUR_UNIT, .talk_group = 100, .ncc = 1, .cc = cc };
	uint8_t b[P25_TSBK_BYTES], air[P25_UNIT_BYTES_MAX];
	uint8_t grant[] = { 0, 0, 0x20, 3, 0x40, 5, 0, 100, 0x24, 0xA2, 0xE0, 0x34 };
	uint8_t head[P25_TSBK_BYTES] = { 0x37, 0xFD, 0, 0, OUR_UNIT >> 8, OUR_UNIT & 0xFF, 0x81, P25_OP_GRP_V_GRANT };
	p25_rx_unit_t unit = { .duid = P25_DUID_TSDU, .nac = NAC, .nsyms = 180, .air = air };
	p25_follow_view_t v;
	unsigned n, s;

	// Registered on a Phase 1 control channel; a Phase 2 channel answers our request on either slot
	p2_hold(&f, &cfg);
	run_ms(&f, 300);
	answer_reg(&f, P25_RV_ACCEPT);
	run_ms(&f, 300);
	answer_aff(&f, P25_RV_ACCEPT, 100);
	CHECK(view(&f).reg == P25_REG_READY && nsends == 2, "registered and affiliated");
	mk_iden(b, P25_OP_IDEN_UP_TDMA, 4, 3, 446000000u, 100);
	p25_follow_tsbk(&f, b, NAC, now_ms);
	n = ntunes;
	for (uint8_t vch = 0; vch < 3; vch++) {
		s = nsends;
		p25_follow_ptt(&f, true, now_ms);
		run_ms(&f, 200);
		CHECK(nsends == s + 1 && last_isp().opcode == P25_ISP_GRP_V_REQ && view(&f).req == P25_REQ_WAIT, "asked");
		p2_grant(&f, P25_OP_GRP_V_GRANT, 0, (uint16_t)(0x2002 + (vch & 1)), 4444);
		CHECK(view(&f).req == P25_REQ_WAIT && ntunes == n, "another subscriber's grant has no effect");
		mk_grant(b, P25_OP_GRP_V_GRANT, 0, (uint16_t)(0x2002 + (vch & 1)), 100, OUR_UNIT);
		p25_follow_tsbk(&f, b, NAC ^ 1u, now_ms);
		CHECK(view(&f).req == P25_REQ_WAIT && ntunes == n, "a different site's NAC has no effect");
		if (vch < 2) {
			b[3] ^= 1u;
			unit.duid = P25_DUID_TSDU;
			unit.nsyms = 180;
			p25_unit_begin(air, 180, NAC, P25_DUID_TSDU, P25_SS_IDLE);
			p25_block_put(air, 0, b);
			p25_follow_unit(&f, &unit, now_ms);
			CHECK(view(&f).req == P25_REQ_WAIT && ntunes == n, "a bad CRC has no effect");
			b[3] ^= 1u;
			p25_block_put(air, 0, b);
		} else {	// ... in a multi-block packet, with an inbound channel of its own
			unit.duid = P25_DUID_PDU;
			mbt_air(&unit, air, head, grant);
		}
		p25_follow_unit(&f, &unit, now_ms);
		v = view(&f);
		CHECK(v.req == P25_REQ_NO_CHAN && v.state == P25_FOLLOW_CONTROL && v.talk_hz == 0 && ntunes == n &&
		      nsends == s + 1, "granted on Phase 2: no channel for us (%u)", v.req);
		run_ms(&f, 3000);
		p25_follow_tsbk(&f, b, NAC, now_ms);
		CHECK(nsends == s + 1 && ntunes == n && view(&f).req == P25_REQ_NO_CHAN, "nothing sent or tuned after it");
		p25_follow_ptt(&f, false, now_ms);
		CHECK(view(&f).req == P25_REQ_IDLE, "released");
	}

	// A request in hand, the control channel lost and a Phase 2 one found: the request ends, nothing goes there
	p25_follow_ptt(&f, true, now_ms);
	run_ms(&f, 200);
	CHECK(view(&f).req == P25_REQ_WAIT, "asked on Phase 1");
	cc_alive = false;
	while (!(f.view.state == P25_FOLLOW_HUNT && f.view.cc_tdma) && now_ms < 100000)
		run_ms(&f, 10);
	CHECK(f.view.cc_tdma && view(&f).req == P25_REQ_TIMEOUT, "the request ended with the control channel");
	s = nsends;
	CHECK(p25_follow_can_talk(&f.view, cfg.flags) != P25_TALK_OK, "no talking while a Phase 2 one is tried");
	p25_follow_ptt(&f, true, now_ms);
	p2_lcch_run(&f, 1000);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL && view(&f).cc_tdma, "Phase 2 control channel held");

	// There: nothing is ever sent, with PTT held, pressed again, during a call, or with answers naming us
	for (uint8_t noreg = 0; noreg < 2; noreg++) {
		CHECK(p25_follow_can_talk(&f.view, cfg.flags) == P25_TALK_OFF, "Phase 2 control: listen only");
		mk_iden(b, P25_OP_IDEN_UP_TDMA, 2, 3, 450006250u, 100);
		p2_lcch_msg(&f, 0x73, b);
		mk_rfss(b, P25_TSBK_RFSS, SYSID, 4, 0x1004);	// another site: registration would be due
		p2_lcch_msg(&f, 0x7A, b);
		p2_lcch_run(&f, 25000);
		p25_follow_ptt(&f, false, now_ms);
		p25_follow_ptt(&f, true, now_ms);
		CHECK(view(&f).req == P25_REQ_IDLE, "PTT asks nothing");
		p2_lcch_run(&f, 2000);
		n = ntunes;
		mk_grant(b, P25_OP_GRP_V_GRANT, 0, 0x2002, 100, OUR_UNIT);
		p2_lcch_msg(&f, 0x40, b);
		CHECK(ntunes == n && view(&f).req == P25_REQ_IDLE, "a grant naming us is not taken");
		mk_grant(b, P25_OP_GRP_V_GRANT, 0, 0x2002, 100, 4444);
		p2_lcch_msg(&f, 0x40, b);
		CHECK(view(&f).state == P25_FOLLOW_VOICE && tunes[ntunes - 1].what == P25_FOLLOW_TUNE_GROUP, "listening goes on");
		retune(&f);
		p25_follow_tdma_voice(&f, 4444, now_ms);
		p25_follow_ptt(&f, false, now_ms);
		p25_follow_ptt(&f, true, now_ms);
		CHECK(view(&f).state == P25_FOLLOW_VOICE && view(&f).req == P25_REQ_IDLE, "PTT in a call does not leave it");
		p25_follow_tdma_end(&f, now_ms);
		retune(&f);
		p2_lcch_run(&f, 3000);
		v = view(&f);
		CHECK(nsends == s && v.req == P25_REQ_IDLE && v.reg != P25_REG_WAIT && v.reg != P25_REG_AFF && !talk_tuned(),
		      "nothing sent on a Phase 2 control channel: %u", nsends - s);
		p25_follow_end(&f);
		if (noreg)
			break;
		// The same without registering, started on the Phase 2 channel
		cfg.flags |= P25_FOLLOW_NO_REG;
		ntunes = nsends = s = 0;
		p25_follow_begin(&f, &cfg, &ahooks, NULL, now_ms);
		retune(&f);
		run_ms(&f, P25_FOLLOW_DWELL_MS + 10);
		p2_lcch_run(&f, 600);
	}
}

// Both Phase 2 options off: the released Phase 1 follower, its hunt and its timers
static void test_tdma_off(void)
{
	static const p25_follow_cc_t cc[] = { { .hz = HZ_CC1 }, { .hz = HZ_CC2 } };
	static p25_follow_t f;
	p25_follow_cfg_t cfg = { .wacn = WACN, .sysid = SYSID, .nac = NAC, .talk_group = 100, .ncc = 2, .cc = cc };
	uint8_t grant[] = { 0, 0, 0x20, 3, 0x40, 5, 0, 100, 0x24, 0xA2, 0xE0, 0x34 };
	uint8_t head[P25_TSBK_BYTES] = { 0x37, 0xFD, 0, 0, 0x11, 0x5C, 0x81, P25_OP_GRP_V_GRANT };
	uint8_t b[P25_TSBK_BYTES], air[P25_UNIT_BYTES_MAX];
	p25_rx_unit_t u = { .duid = P25_DUID_TSDU, .nac = NAC, .nsyms = 180, .air = air };

	cc_alive = false;
	ntunes = 0;
	now_ms = 10000;
	p25_follow_begin(&f, &cfg, &ahooks, NULL, now_ms);
	retune(&f);
	// A control channel's NID with bad blocks buys no time
	mk_net(b, WACN, SYSID);
	b[10] ^= 1;
	p25_unit_begin(air, 180, NAC, P25_DUID_TSDU, P25_SS_IDLE);
	p25_block_put(air, 0, b);
	p25_follow_unit(&f, &u, now_ms);
	run_ms(&f, P25_FOLLOW_DWELL_MS - 10);
	CHECK(ntunes == 1, "first candidate: %u tunes", ntunes);
	run_ms(&f, 10);
	CHECK(ntunes == 2 && tunes[1].hz == HZ_CC2 && tunes[1].at == 10000 + P25_FOLLOW_DWELL_MS, "the second after one dwell");
	p25_follow_unit(&f, &u, now_ms);
	run_ms(&f, P25_FOLLOW_DWELL_MS);
	CHECK(ntunes == 3 && tunes[2].hz == HZ_CC1, "then the wait on the first");
	run_ms(&f, P25_FOLLOW_BACKOFF_MS);
	CHECK(ntunes == 4 && tunes[3].at == tunes[2].at + P25_FOLLOW_BACKOFF_MS, "then the next pass");
	for (unsigned i = 0; i < ntunes; i++)
		CHECK(tunes[i].what == P25_FOLLOW_TUNE_CONTROL, "no Phase 2 probe");
	// Held: LCCH messages are nothing, the Phase 1 loss time, two-slot and multi-block grants as before
	cc_alive = true;
	site_ident(&f, 3);
	mk_iden(b, P25_OP_IDEN_UP_TDMA, 2, 3, 450006250u, 100);
	p25_follow_tsbk(&f, b, NAC, now_ms);
	mk_grant(b, P25_OP_GRP_V_GRANT, 0, 0x2003, 100, 1);
	p2_lcch_msg(&f, 0x40, b);
	CHECK(view(&f).grants == 0, "LCCH ignored");
	p25_follow_tsbk(&f, b, NAC, now_ms);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL && view(&f).refused == P25_REFUSE_TDMA && view(&f).tdma == 1, "two slots: refused");
	u.duid = P25_DUID_PDU;
	mbt_air(&u, air, head, grant);
	uint32_t blocks = view(&f).blocks;
	p25_follow_unit(&f, &u, now_ms);
	CHECK(view(&f).mbt == 1 && view(&f).mbt_op == P25_OP_GRP_V_GRANT && view(&f).blocks == blocks && view(&f).grants == 1,
	      "a multi-block packet is counted only");
	cc_alive = false;
	p25_follow_retuned(&f, now_ms);
	run_ms(&f, P25_FOLLOW_CC_LOST_MS - 10);
	CHECK(view(&f).state == P25_FOLLOW_CONTROL, "held for the Phase 1 loss time");
	run_ms(&f, 10);
	CHECK(view(&f).state == P25_FOLLOW_HUNT && view(&f).cc_lost == 1, "then lost");
	p25_follow_end(&f);
}

// Random control channels of both kinds with the transmit side on: nothing goes out while a Phase 2 control channel is
// tried or held, and the voice channel granted to us is never a two-slot one
static p25_follow_t *p2_fuzz_f;
static unsigned p2_fuzz_sends, p2_fuzz_bad;
static bool p2_fuzz_send(uint32_t hz, const uint8_t blk[P25_TSBK_BYTES], void *ctx)
{
	(void)hz; (void)blk; (void)ctx;
	p2_fuzz_sends++;
	if (p2_fuzz_f->view.cc_tdma || p2_fuzz_f->view.state != P25_FOLLOW_CONTROL)
		p2_fuzz_bad++;
	return true;
}
static void test_tdma_fuzz(void)
{
	static const uint8_t ops[] = { 0x40, 0x42, 0x73, 0x74, 0x79, 0x7A, 0x7B, 0x7C, 0x7D, 0xC0, 0xC3, 0xFA, 0xFB, 0x61, 0x67,
				       0x68, 0x6C, 0xE8, 0xEC, 0x05, 0x25, 0x08, 0x81, 0x83, 0x89, 0xA3, 0xA4, 0xA5 };
	static const p25_follow_cc_t cc[] = { { .hz = HZ_CC1, .tx_hz = HZ_CC1_IN } };
	static const p25_follow_hooks_t hooks = { h_tune, NULL, p2_fuzz_send };
	static p25_follow_t f;
	p25_follow_cfg_t cfg = { .wacn = P25_FOLLOW_WACN_ANY, .sysid = SYSID, .nac = P25_NAC_ANY, .flags = P25_FOLLOW_TX,
				 .tdma_rx = true, .tdma_cc = true, .unit_id = OUR_UNIT, .talk_group = 100, .ncc = 1, .cc = cc };
	unsigned held = 0, heard = 0, no_chan = 0, bad = 0;
	uint8_t b[P25_TSBK_BYTES];

	p2_fuzz_f = &f;
	p2_fuzz_sends = p2_fuzz_bad = 0;
	ntunes = 0;
	now_ms = 10000;
	p25_follow_begin(&f, &cfg, &hooks, NULL, now_ms);
	bool lcch = false;
	for (unsigned i = 0; i < 300000; i++) {
		now_ms += rng() % 30;
		if (rng() % 3000 == 0)
			lcch = !lcch;	// the site changes its control channel's kind
		if (tune_pending && (rng() & 3))
			retune(&f);
		switch (rng() % 9) {
		case 0: mk_net(b, WACN, SYSID); break;
		case 1: mk_rfss(b, P25_TSBK_RFSS, SYSID, (uint8_t)(3 + (rng() % 50 == 0)), 0x1004); break;
		case 2: mk_iden(b, P25_OP_IDEN_UP_TDMA, 2, 3, 450006250u, 100); break;
		case 3: mk_iden(b, P25_OP_IDEN_UP, 1, 0, 851006250, 50); break;
		case 4: mk_grant(b, P25_OP_GRP_V_GRANT, 0, (uint16_t)((rng() % 4 ? 0x2002 : 0x100A) + rng() % 2), 100, OUR_UNIT); break;
		case 5: mk_grant(b, P25_OP_GRP_V_GRANT, 0, 0x2003, 100, 1 + rng() % 9); break;
		default: {
			p25_tsbk_t reg = { .kind = P25_TSBK_REG_RSP, .u.reg = { .sysid = SYSID, .id = OUR_UNIT, .addr = OUR_UNIT } };
			p25_tsbk_t aff = { .kind = P25_TSBK_AFF_RSP, .u.aff = { .ann = 100, .tg = 100, .dst = OUR_UNIT } };

			p25_tsbk_make(rng() & 1 ? &reg : &aff, b);
			break;
		}
		}
		if (f.view.state == P25_FOLLOW_VOICE) {
			if (f.view.voice_tdma && f.view.req != P25_REQ_TALK)
				heard++;
			if (f.view.voice_tdma && f.view.req == P25_REQ_TALK)
				bad++;
			switch (rng() % 40) {
			case 0: p25_follow_tdma_end(&f, now_ms); break;
			case 1: p25_follow_tdma_encrypted(&f, now_ms); break;
			case 2: p25_follow_talk_end(&f, now_ms); break;
			default: p25_follow_tdma_voice(&f, rng() & 0xFFFFFF, now_ms); break;
			}
		} else if (!lcch && !f.view.cc_tdma) {
			p25_follow_tsbk(&f, b, NAC, now_ms);
		} else if (lcch) {
			uint8_t op = (uint8_t)(0x40 | (b[0] & 63)), pdu[P2_LCCH_BYTES];

			p2_lcch_msg(&f, op, b);
			if (rng() % 4 == 0) {	// a known opcode, the rest random
				for (unsigned k = 0; k < sizeof pdu; k++)
					pdu[k] = (uint8_t)rng();
				pdu[0] = 0x1C;
				pdu[1] = ops[rng() % sizeof ops];
				pdu[19] = NAC >> 4;
				pdu[20] = (NAC & 15u) << 4;
				if (rng() & 1)
					pdu[2] = 0x90;
				p25_follow_lcch(&f, pdu, now_ms);
			}
		}
		if (rng() % 60 == 0)
			p25_follow_ptt(&f, rng() & 1, now_ms);
		p25_follow_tick(&f, now_ms);
		held += f.view.cc_tdma && f.view.state == P25_FOLLOW_CONTROL;
		no_chan += f.view.req == P25_REQ_NO_CHAN;
		if (ntunes >= 300)
			ntunes = 0;
	}
	CHECK(p2_fuzz_bad == 0 && bad == 0, "fuzz: %u sends towards Phase 2, %u talks on it", p2_fuzz_bad, bad);
	CHECK(held > 1000 && heard > 1000 && no_chan > 0 && p2_fuzz_sends > 20,
	      "fuzz reached: held %u, heard %u, refused %u, sent %u", held, heard, no_chan, p2_fuzz_sends);
	p25_follow_end(&f);
}
