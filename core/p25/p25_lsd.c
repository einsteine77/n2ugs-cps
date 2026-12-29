// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC
// From lyra XE1POC's firmware (p25-soft-id)
// The caller's name in a P25 call's low speed data (p25_lsd.h, docs/spec/p25.md 4.1)
#include "p25_lsd.h"

#include <string.h>

#if CONFIG_P25_ALIAS

void p25_lsd_name_reset(p25_lsd_name_t *s)
{
	memset(s, 0, sizeof *s);
}

void p25_lsd_name_gap(p25_lsd_name_t *s)
{
	s->n = 0;
}

// a times x in GF(256), field polynomial x^8 + x^4 + x^3 + x^2 + 1 (0x11D)
static uint8_t xtime(uint8_t a)
{
	return (uint8_t)((a << 1) ^ ((a & 0x80u) ? 0x1Du : 0u));
}

void p25_lsd_name_check(const uint8_t chars[P25_LSD_NAME_MAX], uint8_t k[2])
{
	// The remainder of (08 c1 .. c8)(x) x^2 divided by x^2 + 6x + 8, octet by octet: the register's two cells
	// take the feedback times 6 and times 8
	uint8_t r0 = 0, r1 = 0;

	for (uint8_t i = 0; i <= P25_LSD_NAME_MAX; i++) {
		uint8_t f = (uint8_t)((i == 0 ? P25_LSD_NAME_LEN : chars[i - 1]) ^ r0);
		uint8_t f2 = xtime(f), f4 = xtime(f2);

		r0 = (uint8_t)(r1 ^ f4 ^ f2);
		r1 = xtime(f4);
	}
	k[0] = r0;
	k[1] = r1;
}

// The next octet of the stream. A message can start at any octet, so the search goes octet by octet. Its first octet
// (0x02) is no printable character: an octet that does not fit the message in hand never has to be looked at again
// as part of a later start, only as a start itself
static bool octet(p25_lsd_name_t *s, uint8_t b, char name[P25_LSD_NAME_MAX + 1])
{
	if (s->n >= 2) {
		uint8_t i = (uint8_t)(s->n - 2);

		if (i < P25_LSD_NAME_MAX && (b < 0x20 || b > 0x7E))
			goto other;
		s->last[i] = b;
		if (++s->n < P25_LSD_NAME_BYTES)
			return false;
		// A whole copy. The next one starts with the next octet
		s->n = 0;
		uint8_t k[2];
		p25_lsd_name_check(s->last, k);
		if (k[0] != s->last[P25_LSD_NAME_MAX] || k[1] != s->last[P25_LSD_NAME_MAX + 1])
			return false;	// an octet read wrong (or no message at all)
		uint8_t len = P25_LSD_NAME_MAX;
		while (len > 0 && s->last[len - 1] == ' ')
			len--;
		// Eight spaces: a radio with no name set. Not a name
		if (len == 0 || (strlen(name) == len && memcmp(name, s->last, len) == 0))
			return false;
		memcpy(name, s->last, len);
		name[len] = '\0';
		return true;
	}
	if (s->n == 1 && b == P25_LSD_NAME_LEN) {
		s->n = 2;
		return false;
	}
	if (s->n == 0 && b == P25_LSD_NAME_TYPE) {
		s->n = 1;
		return false;
	}
other:
	// Not an octet of the message: perhaps the start of the next
	s->n = b == P25_LSD_NAME_TYPE ? 1 : 0;
	return false;
}

bool p25_lsd_name_put(p25_lsd_name_t *s, const uint8_t lsd[P25_LSD_OCTETS], char name[P25_LSD_NAME_MAX + 1])
{
	bool a = octet(s, lsd[0], name);
	bool b = octet(s, lsd[1], name);

	return a || b;
}

void p25_lsd_name_message(const char *name, uint8_t msg[P25_LSD_NAME_BYTES])
{
	msg[0] = P25_LSD_NAME_TYPE;
	msg[1] = P25_LSD_NAME_LEN;
	for (uint8_t i = 0; i < P25_LSD_NAME_MAX; i++) {
		uint8_t c = (uint8_t)*name;

		if (c != 0)
			name++;
		else
			c = ' ';
		msg[2 + i] = c >= 0x20 && c <= 0x7E ? c : '?';
	}
	p25_lsd_name_check(msg + 2, msg + 2 + P25_LSD_NAME_MAX);
}

#endif
