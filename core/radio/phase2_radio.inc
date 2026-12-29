/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (c) 2026 lyra XE1POC (changes) */
/* Called by the radio task with the Phase 1 provider stopped. */
static struct {
	p2_pcm pcm;
	uint32_t time;
	uint32_t source;
	uint32_t facch_bad;	// p2_rx's count as last looked at
	bool active, tap, have_time, clear, playing, group_seen, enc;
	uint8_t retries;
	uint8_t alg;		// the encrypted call's algorithm, 0 not known (only its service options said so)
} phase2;

static void phase2_mute(void)
{
	if (phase2.playing) {
		const dmr_voice_sink_t *sink = ambeVoiceSink();

		sink->end(sink->ctx);
	}
	phase2.playing = phase2.clear = phase2.enc = false;
	phase2.group_seen = false;
	phase2.pcm.rx.ch[0].ess_valid = phase2.pcm.rx.ch[1].ess_valid = false;
}

// A signaling burst in the voice's place failed its check: it may have ended this call or begun an encrypted one. Quiet
// until the encryption sync, collected afresh, says clear
static void phase2_doubt(void)
{
	bool seen = phase2.group_seen || phase2.clear;

	phase2_mute();
	phase2.group_seen = seen;
}

// The call followed is encrypted: muted, and the follower told (it leaves it or holds the channel)
static void phase2_encrypted(p25_follow_t *f)
{
	phase2_mute();
	const uint8_t alg = phase2.pcm.rx.ch[phase2.pcm.rx.follow & 1u].algid;
	phase2.alg = alg != P2_ALGID_CLEAR ? alg : 0;
	phase2.enc = true;	// both for the view
	p25_follow_tdma_encrypted(f, hal_millis());
}

// The group of the call followed, or the other one its patch may name
static bool phase2_ours(const p25_follow_t *f, uint16_t group)
{
	return group == f->view.tg || (group != 0 && group == f->view.alias);
}

static void phase2_mac(void *ctx, uint8_t slot, const p2_mac *mac)
{
	p25_follow_t *f = ctx;
	bool accepted = false;
	switch (mac->opcode) {
	case P2_MAC_PTT:
		phase2.facch_bad = phase2.pcm.rx.facch_bad;	// this one was read: it says what follows
		phase2_mute();
		if (mac->algid != P2_ALGID_CLEAR && phase2_ours(f, mac->group)) {
			phase2.source = mac->source;
			phase2_encrypted(f);
			break;
		}
		phase2.clear = phase2_ours(f, mac->group);
		accepted = phase2.clear;
		if (phase2.clear)
			phase2.source = mac->source;
		break;
	case P2_MAC_ACTIVE:
		if (mac->user) {
			if (!phase2_ours(f, mac->user_group)) {
				phase2_mute();
				break;
			}
			phase2.source = mac->user_source ? mac->user_source : (uint32_t)mac->user_suid & 0xFFFFFFu;
			// Encrypted by its service options, or by the encryption sync alone (a call entered late)
			if ((mac->svc & P2_SVC_ENCRYPTED) || phase2.pcm.rx.ch[slot].encrypted) {
				phase2_encrypted(f);
				break;
			}
			phase2.group_seen = true;
			accepted = true;
		}
		break;
	case P2_MAC_END_PTT:
		if (phase2_ours(f, mac->group) && mac->nac == f->view.nac) {
			phase2_mute();
			p25_follow_tdma_end(f, hal_millis());
		}
		break;
	case P2_MAC_IDLE:
	case P2_MAC_HANGTIME:
		phase2_mute();
		break;
	default:
		break;
	}
	// A checked group message confirms this grant while late entry still waits for a complete ESS cycle.
	// Keep its receiver time alive without opening audio before the clear-voice checks succeed.
	if (accepted)
		p25_follow_tdma_voice(f, phase2.source, hal_millis());
}

static void phase2_frame(void *ctx, uint8_t slot, const uint8_t frame[P2_VCW_BYTES], bool encrypted)
{
	p25_follow_t *f = ctx;
	const dmr_voice_sink_t *sink = ambeVoiceSink();

	if (phase2.facch_bad != phase2.pcm.rx.facch_bad) {
		phase2.facch_bad = phase2.pcm.rx.facch_bad;
		if (phase2.clear)
			phase2_doubt();
		else	// not open yet: a sync read before the lost burst may belong to the call that ended there
			phase2.pcm.rx.ch[0].ess_valid = phase2.pcm.rx.ch[1].ess_valid = false;
	}
	if (encrypted) {
		// Ours only once a message named the group (muting forgets it: looked at first)
		if (phase2.group_seen || phase2.enc)
			phase2_encrypted(f);
		else
			phase2_mute();
		return;
	}
	if (!phase2.clear && phase2.group_seen && phase2.pcm.rx.ch[slot].ess_valid)
		phase2.clear = true;
	if (!phase2.clear)
		return;
	if (!phase2.playing) {
		sink->begin(NULL, sink->ctx);
		phase2.playing = true;
	}
	sink->frame(frame, sink->ctx);
	p25_follow_tdma_voice(f, phase2.source, hal_millis());
}

static void phase2_stop(void)
{
	if (!phase2.active)
		return;
	phase2_mute();
	ambeVoiceStop();
	if (phase2.tap)
		board.baseband->rx_stop();
	phase2.active = phase2.tap = false;
	phase2.retries = 0;
}

static void phase2_lcch(void *ctx, uint8_t slot, const uint8_t pdu[P2_LCCH_BYTES])
{
	(void)slot;
	p25_follow_lcch(ctx, pdu, hal_millis());
}

static void phase2_start(p25_follow_t *f, bool control)
{
	phase2.active = true;
	phase2.tap = board.baseband->rx_start();
	phase2.retries = phase2.tap ? 0 : 3;
	phase2.time = hal_millis();	// next retry is timed in ms until the first audio sample
	phase2.have_time = false;
	phase2.source = 0;
	p2_rx_init(&phase2.pcm.rx, control ? P2_RX_CONTROL : f->view.voice_slot, f->view.wacn, f->view.sysid, f->view.nac,
		   phase2_mac, phase2_frame, f);
	phase2.facch_bad = 0;
	if (control)
		phase2.pcm.rx.on_lcch = phase2_lcch;
	p2_pcm_reset(&phase2.pcm);
}

static void phase2_poll(void)
{
	int16_t pcm[64];
	const hal_baseband_t *bb = board.baseband;

	if (!phase2.tap) {
		// The previous provider may still own the modem on the retune tick.
		// Never open a muted/untuned session or reset the grant timer.
		uint32_t ms = hal_millis();
		if (!phase2.active || !phase2.retries || ms - phase2.time < 25u)
			return;
		phase2.time = ms;
		phase2.retries--;
		if (!bb->rx_start())
			return;
		phase2.tap = true;
		phase2.retries = 0;
	}
	for (unsigned block = 0; block < 8; block++) {
		uint32_t now = 0;
		uint16_t n;
		if (bb->rx_read_timed != NULL) {
			n = bb->rx_read_timed(pcm, sizeof pcm / sizeof *pcm, &now);
		} else {
			now = bb->rx_time_us();
			n = bb->rx_read(pcm, sizeof pcm / sizeof *pcm);
		}
		int32_t dt = (int32_t)(now - phase2.time);

		if (!n)
			break;
		if (phase2.have_time && (dt < -125 || dt > 125)) {
			phase2_mute();
			p2_pcm_resume(&phase2.pcm, now);
		}
		phase2.have_time = true;
		phase2.time = now + 125u * n;
		uint32_t losses = phase2.pcm.rx.sync_losses;
		p2_pcm_push(&phase2.pcm, pcm, n, now);
		if (phase2.pcm.rx.sync_losses != losses)
			phase2_mute();
	}
}
