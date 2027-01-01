// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// CCIR five-tone selective calling (N2UGS, docs/spec/selcall.md): a radio is called with five tones sent back to back,
// one per digit of its ID. Written from the published tone plan (ITU-R / CCIR 493-1, Wikipedia "Selcall").
//
// An ID here is a string of five characters: digits, then the group tone 'A' in place of trailing digits (1234A calls
// 12340 to 12349). On the air a digit equal to the one before it goes out as the repeat tone 'E' (12334: 1 2 3 E 4),
// so two tones in a row always differ. Integer only, no allocation: the host tests run it as the radio does.
#ifndef CCIR_H
#define CCIR_H

#include <stdbool.h>
#include <stdint.h>

#define CCIR_ID_LEN		5u
#define CCIR_TONES		12u	// 0-9, A (group), E (repeat)

// The settings (codeplug key CODEPLUG_KEY_FORK_SELCALL)
#define CCIR_REC_LEN		9u
#define CCIR_TONE_MIN_MS	40u
#define CCIR_TONE_MAX_MS	100u
#define CCIR_TONE_DEFAULT_MS	100u
#define CCIR_LEAD_MAX_MS	4000u
#define CCIR_LEAD_DEFAULT_MS	500u
typedef struct {
	char id[CCIR_ID_LEN + 1];	// this radio's own ID, "" none: it can call but not be called
	uint8_t tone_ms;
	uint16_t lead_ms;		// silent carrier before the first tone
} ccir_cfg_t;
void ccir_cfg_parse(ccir_cfg_t *c, const uint8_t *v, int len);
void ccir_cfg_build(const ccir_cfg_t *c, uint8_t v[CCIR_REC_LEN]);
// The codeplug's, read again when the codeplug or its settings change (ccir_cfg.c)
const ccir_cfg_t *ccir_cfg(void);

// Five digits; with group, trailing ones may be 'A' (the first never is)
bool ccir_id_ok(const char *id, bool group);
// A heard call is for the radio with ID own
bool ccir_match(const char *own, const char *heard);

uint16_t ccir_hz(char tone);			// 0: not one of the tones
bool ccir_encode(const char *id, char out[CCIR_ID_LEN]);	// the tones of a call, repeats as 'E'

// --- Receive, at 8000 samples/s: Goertzel over 20 ms windows, two sets 10 ms apart; a tone is taken after two windows
// in a row agree, so tones from 40 ms are read ---
#define CCIR_RX_N		160u
#define CCIR_RX_HOP		80u
#define CCIR_RX_END_MS		60u	// no tone this long ends the call
#define CCIR_RX_SYMS		7u	// a lead-in tone, five tones, and one more to tell a longer call

typedef struct {
	int32_t q1[CCIR_TONES], q2[CCIR_TONES];
	int32_t energy;
	uint16_t n;
} ccir_win_t;

typedef struct {
	ccir_win_t w[2];
	uint8_t skip;			// samples until the second set starts
	char cand, held;		// the last window's tone, the tone accepted and still sounding; 0 none
	uint16_t idle;			// samples since a tone sounded, while a call is open
	char sym[CCIR_RX_SYMS];
	uint8_t dur[CCIR_RX_SYMS];	// windows each tone lasted
	uint8_t n;
	char done[CCIR_ID_LEN + 1];	// the last call heard
} ccir_rx_t;

void ccir_rx_init(ccir_rx_t *rx);
// The receive audio, in order. True when a call ended in these samples (ccir_rx_t.done)
bool ccir_rx_feed(ccir_rx_t *rx, const int16_t *s, uint16_t n);

#endif
