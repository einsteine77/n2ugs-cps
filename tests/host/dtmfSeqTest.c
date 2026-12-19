// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// N2UGS DTMF PTT ID: the digit sequencer's timing and the codeplug record's parsing (core/dtmf)
#include <stdio.h>
#include <string.h>
#include "dtmf/dtmf_seq.h"
#include "dtmf/dtmf_cfg.h"

void dtmf_cfg_parse(dtmf_cfg_t *c, const uint8_t *v, int len, uint16_t *token);

static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static void test_clean(void)
{
	char out[DTMF_SEQ_MAX + 1];
	CHECK(dtmf_seq_clean("12-ab cd*#9e", out) == 9 && strcmp(out, "12ABCD*#9") == 0);
	CHECK(dtmf_seq_clean("", out) == 0 && out[0] == 0);
	CHECK(dtmf_seq_clean(NULL, out) == 0);
	CHECK(dtmf_seq_clean("01234567890123456789", out) == DTMF_SEQ_MAX);
}

static void test_seq(void)
{
	dtmf_seq_t q;
	char d = 0;
	CHECK(!dtmf_seq_start(&q, "xyz", 80, 80, 1000) && !q.active);
	CHECK(dtmf_seq_poll(&q, 1000, &d) == DTMF_SEQ_IDLE);
	CHECK(dtmf_seq_start(&q, "1#", 80, 60, 1000));
	CHECK(dtmf_seq_poll(&q, 1000, &d) == DTMF_SEQ_ON && d == '1');
	CHECK(dtmf_seq_poll(&q, 1079, &d) == DTMF_SEQ_IDLE);
	CHECK(dtmf_seq_poll(&q, 1080, &d) == DTMF_SEQ_OFF);
	CHECK(dtmf_seq_poll(&q, 1139, &d) == DTMF_SEQ_IDLE);
	CHECK(dtmf_seq_poll(&q, 1140, &d) == DTMF_SEQ_ON && d == '#');
	CHECK(dtmf_seq_poll(&q, 1220, &d) == DTMF_SEQ_OFF);
	CHECK(dtmf_seq_poll(&q, 1279, &d) == DTMF_SEQ_IDLE);
	CHECK(dtmf_seq_poll(&q, 1280, &d) == DTMF_SEQ_DONE && !q.active);
	CHECK(dtmf_seq_poll(&q, 2000, &d) == DTMF_SEQ_IDLE);
	// Too short: the defaults; the clock wrapping
	CHECK(dtmf_seq_start(&q, "5", 10, 0, 0xFFFFFFF0u) && q.tone_ms == DTMF_TONE_MS_DEFAULT && q.gap_ms == DTMF_GAP_MS_DEFAULT);
	CHECK(dtmf_seq_poll(&q, 0xFFFFFFF0u, &d) == DTMF_SEQ_ON);
	CHECK(dtmf_seq_poll(&q, 0xFFFFFFF0u + DTMF_TONE_MS_DEFAULT, &d) == DTMF_SEQ_OFF);
	CHECK(dtmf_seq_duration("12", 100, 50) == 300 && dtmf_seq_duration("", 100, 50) == 0);
}

static void test_parse(void)
{
	uint8_t v[85];
	memset(v, 0, sizeof(v));
	v[0] = 1;
	memcpy(v + 1, "101", 3);
	memcpy(v + 17, "2468", 4);
	memcpy(v + 33, "*99#", 4);
	memcpy(v + 49, "*98#", 4);
	memcpy(v + 65, "*97x#", 5);
	v[81] = 120;
	v[82] = 30;
	v[83] = 0x34;
	v[84] = 0x12;
	dtmf_cfg_t c;
	uint16_t tok;
	memset(&c, 0, sizeof(c));
	c.inhibit = 1;
	dtmf_cfg_parse(&c, v, 85, &tok);
	CHECK(strcmp(c.ani, "101") == 0 && strcmp(c.selcall, "2468") == 0 && strcmp(c.stun, "*99#") == 0);
	CHECK(strcmp(c.kill, "*98#") == 0 && strcmp(c.revive, "*97#") == 0);
	CHECK(c.tone_ms == 120 && c.gap_ms == DTMF_GAP_MS_DEFAULT && tok == 0x1234 && c.inhibit == 1);
	// Full 16 digits with no NUL
	memset(v + 1, '7', 16);
	dtmf_cfg_parse(&c, v, 85, &tok);
	CHECK(strlen(c.ani) == 16);
	// Absent, short, a later version: nothing set, the defaults
	dtmf_cfg_parse(&c, v, -1, &tok);
	CHECK(c.ani[0] == 0 && c.tone_ms == DTMF_TONE_MS_DEFAULT && tok == 0 && c.inhibit == 1);
	v[0] = 2;
	dtmf_cfg_parse(&c, v, 85, &tok);
	CHECK(c.ani[0] == 0);
	v[0] = 1;
	dtmf_cfg_parse(&c, v, 81, &tok);	// version 1 without the timing and token
	CHECK(c.ani[0] == '7' && c.tone_ms == DTMF_TONE_MS_DEFAULT && tok == 0);
}

int main(void)
{
	test_clean();
	test_seq();
	test_parse();
	printf("# dtmfSeqTest: %d checks, %s\n", checks, failed ? "FAILED" : "PASSED");
	return failed != 0;
}
