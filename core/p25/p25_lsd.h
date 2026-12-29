// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC
// From lyra XE1POC's firmware (p25-soft-id)
// The caller's name in the low speed data of a P25 voice call (docs/spec/p25.md 4.1, CONFIG_P25_ALIAS). Every LDU
// carries two low speed data octets; in the order sent they are a byte stream. Some radios repeat a
// manufacturer-specific message in it, with no gap between the copies:
//
//	02 08 c1 c2 c3 c4 c5 c6 c7 c8 k1 k2
//
// c1 to c8 the name in 8-bit ASCII, padded on the right with spaces; k1 k2 two check octets: Reed-Solomon parity over
// GF(256) (field polynomial 0x11D), generator x^2 + 6x + 8 = (x + 2)(x + 4), over the nine octets 08 c1 .. c8 (octet
// 0 is not covered). Learned from the air, not from a published format: found from three samples and confirmed on
// four more, from two radios. "N0CALL" gives 63 B7, eight spaces 81 FA.
//
// The collector here takes the octets LDU by LDU and finds the message at any place in the stream. A name is taken
// from one whole copy whose check octets are right. It knows nothing of units or calls and is tested on its own
// (tests/host/p25Test.c). The same message is what our calls send when the channel asks (p25_call_tx_name).
#ifndef P25_LSD_H
#define P25_LSD_H

#include <stdbool.h>
#include <stdint.h>
#include "../config.h"

#define P25_LSD_OCTETS		2	// low speed data octets in an LDU
#define P25_LSD_NAME_MAX	8	// characters of a name
#define P25_LSD_NAME_BYTES	12	// the message: two octets that mark it, the name, two check octets
#define P25_LSD_NAME_TYPE	0x02	// its first octet
#define P25_LSD_NAME_LEN	0x08	// its second: read as the number of characters (no other was seen)

// 11 bytes: the message in hand
typedef struct {
	uint8_t n;		// octets of the message in hand, 0: looking for its first
	uint8_t last[P25_LSD_NAME_MAX + 2];	// the name and the check octets
} p25_lsd_name_t;

// A transmission starts: nothing collected
void p25_lsd_name_reset(p25_lsd_name_t *s);
// The low speed data of the next LDU of the transmission, in the order sent (p25_ldu_lsd_get gave them: octets that
// failed their code are not for here, see p25_lsd_name_gap). True: a name was accepted that is not the one in name
// already, and name is now that one, its trailing spaces cut ("" before: any name is new). Accepted means: one whole
// copy of the message, its check octets right, its eight characters printable ASCII (0x20 to 0x7E) and not all
// spaces. False: name is untouched
bool p25_lsd_name_put(p25_lsd_name_t *s, const uint8_t lsd[P25_LSD_OCTETS], char name[P25_LSD_NAME_MAX + 1]);
// An LDU was lost, or its low speed data failed its code: the octets after it are not the next ones of the stream. The
// message in hand is dropped and the search starts again (a name accepted before stays)
void p25_lsd_name_gap(p25_lsd_name_t *s);
// The check octets of eight characters (k[0] = k1, k[1] = k2)
void p25_lsd_name_check(const uint8_t chars[P25_LSD_NAME_MAX], uint8_t k[2]);
// The whole message for a name: its first eight characters, padded with spaces, each outside 0x20 to 0x7E sent as
// '?', and its check octets. "" gives the blank name (eight spaces)
void p25_lsd_name_message(const char *name, uint8_t msg[P25_LSD_NAME_BYTES]);

#endif
