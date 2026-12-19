// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// The DTMF signaling settings (dtmf_cfg.h). The codeplug's record (CODEPLUG_KEY_FORK_DTMF) is read again whenever the
// codeplug changes (codeplug_serial). A remote stun or kill lives in the radio's settings, not the codeplug, so a
// codeplug write never undoes it by itself: only a record whose clear token differs from the last one taken clears
// it (the CPS sets a new token when its owner asks to clear the radio).
//
// Record, version 1: u8 1; ANI, selcall, stun, kill, revive: 16 bytes each, the digits then NULs; u8 tone ms; u8 gap
// ms (0: the default); u16 little endian clear token (0: none)
#include <string.h>
#include "dtmf/dtmf_cfg.h"
#include "dtmf/dtmf_seq.h"
#include "codeplug/codeplug.h"
#include "codeplug/codeplug_kv.h"
#include "settings/settings.h"
#include "hal_time.h"

#define REC_STR		16u
#define REC_LEN		(1u + 5u * REC_STR + 2u + 2u)

static dtmf_cfg_t cfg;
static uint32_t cfg_serial;
static bool cfg_loaded;

static void take_str(char *dst, const uint8_t *src)
{
	char raw[REC_STR + 1];
	memcpy(raw, src, REC_STR);
	raw[REC_STR] = '\0';
	(void)dtmf_seq_clean(raw, dst);
}

// The record parsed into c; the clear token in *token (0 none)
void dtmf_cfg_parse(dtmf_cfg_t *c, const uint8_t *v, int len, uint16_t *token)
{
	uint8_t inhibit = c->inhibit;
	memset(c, 0, sizeof(*c));
	c->inhibit = inhibit;
	c->tone_ms = DTMF_TONE_MS_DEFAULT;
	c->gap_ms = DTMF_GAP_MS_DEFAULT;
	*token = 0;
	if (len < (int)(1u + 5u * REC_STR) || v[0] != 1u)
		return;		// absent, short or a later version: nothing set
	take_str(c->ani, v + 1);
	take_str(c->selcall, v + 1 + REC_STR);
	take_str(c->stun, v + 1 + 2 * REC_STR);
	take_str(c->kill, v + 1 + 3 * REC_STR);
	take_str(c->revive, v + 1 + 4 * REC_STR);
	if (len >= (int)(1u + 5u * REC_STR + 2u)) {
		uint8_t t = v[1 + 5 * REC_STR], g = v[2 + 5 * REC_STR];
		c->tone_ms = t >= DTMF_TIME_MIN_MS ? t : DTMF_TONE_MS_DEFAULT;
		c->gap_ms = g >= DTMF_TIME_MIN_MS ? g : DTMF_GAP_MS_DEFAULT;
	}
	if (len >= (int)REC_LEN)
		*token = (uint16_t)(v[3 + 5 * REC_STR] | (v[4 + 5 * REC_STR] << 8));
}

static void load(void)
{
	uint8_t v[REC_LEN];
	int n = codeplug_kv_get(CODEPLUG_KEY_FORK_DTMF, v, sizeof(v));
	uint16_t token;
	settings_t *s = settings_begin();
	cfg.inhibit = s->dtmf_inhibit <= 2u ? s->dtmf_inhibit : 0u;
	dtmf_cfg_parse(&cfg, v, n, &token);
	uint16_t seen = (uint16_t)(s->dtmf_clear_token[0] | (s->dtmf_clear_token[1] << 8));
	if (token != 0 && token != seen) {
		// The CPS asked to clear a stun or kill: taken once per token
		s->dtmf_clear_token[0] = (uint8_t)token;
		s->dtmf_clear_token[1] = (uint8_t)(token >> 8);
		s->dtmf_inhibit = 0;
		cfg.inhibit = 0;
	}
	settings_end(hal_millis());
	cfg_serial = codeplug_serial();
	cfg_loaded = true;
}

const dtmf_cfg_t *dtmf_cfg(void)
{
	if (!cfg_loaded || cfg_serial != codeplug_serial())
		load();
	return &cfg;
}

void dtmf_cfg_set_inhibit(uint8_t v)
{
	if (v > 2u)
		v = 2u;
	settings_t *s = settings_begin();
	s->dtmf_inhibit = v;
	settings_end(hal_millis());
	cfg.inhibit = v;
}
