// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 lyra XE1POC
// M17 channels in the codeplug (m17_codeplug.h, docs/spec/m17.md 5)
#include <string.h>
#include "config.h"
#include "m17/m17_codeplug.h"
#include "codeplug/codeplug_tag.h"
#include "codeplug/codeplug_records.h"

#if CONFIG_M17

void m17_callsign_pack(const char *s, uint8_t out[M17_CALLSIGN_LEN])
{
	bool ended = s == NULL;

	for (unsigned i = 0; i < M17_CALLSIGN_LEN; i++) {
		char c = ' ';

		if (!ended) {
			if (s[i] == '\0')
				ended = true;
			else
				c = s[i];
		}
		if (c >= 'a' && c <= 'z')
			c = (char)(c - 'a' + 'A');
		out[i] = (uint8_t)(c >= 0x20 && c <= 0x7E ? c : ' ');
	}
}

void m17_callsign_unpack(const uint8_t b[M17_CALLSIGN_LEN], char out[M17_CALLSIGN_LEN + 1])
{
	unsigned n = 0;

	for (unsigned i = 0; i < M17_CALLSIGN_LEN; i++)
		out[n++] = b[i] >= 0x20 && b[i] <= 0x7E ? (char)b[i] : ' ';
	while (n > 0 && out[n - 1] == ' ')
		n--;
	out[n] = '\0';
}

void m17_conv_decode(const uint8_t *b, int len, m17_conv_t *out)
{
	uint8_t dest[M17_CALLSIGN_LEN];
	int n = len - 1 < (int)M17_CALLSIGN_LEN ? len - 1 : (int)M17_CALLSIGN_LEN;

	out->can = len >= 1 ? (uint8_t)(b[0] & M17_CP_CAN_MASK) : 0u;
	memset(dest, ' ', sizeof dest);
	if (n > 0)
		memcpy(dest, b + 1, (size_t)n);
	m17_callsign_unpack(dest, out->dest);
	if (out->dest[0] == '\0')
		strcpy(out->dest, M17_DEST_ALL);
}

void m17_conv_encode(const m17_conv_t *c, uint8_t out[M17_CP_CONV_LEN])
{
	out[0] = (uint8_t)(c->can & M17_CP_CAN_MASK);
	m17_callsign_pack(c->dest[0] ? c->dest : M17_DEST_ALL, out + 1);
}

void m17_source_load(char out[M17_CALLSIGN_LEN + 1])
{
	uint8_t b[M17_CP_IDENTITY_LEN];
	int len = codeplug_mode_settings(CODEPLUG_KIND_M17, b, sizeof b);

	if (len < (int)M17_CP_IDENTITY_LEN)
		memset(b + (len > 0 ? len : 0), ' ', M17_CP_IDENTITY_LEN - (size_t)(len > 0 ? len : 0));
	m17_callsign_unpack(b, out);
	if (out[0] == '\0') {
		char name[CODEPLUG_NAME_LEN + 1];

		codeplug_radio_name(name);
		m17_callsign_pack(name, b);
		m17_callsign_unpack(b, out);
	}
}

bool m17_conv_load(uint16_t number, const channel_t *ch, m17_conv_t *out)
{
	uint8_t b[M17_CP_CONV_LEN + CODEPLUG_TAG_HEAD_MAX];
	const int cap = (int)M17_CP_CONV_LEN;
	int len;

	if (ch->kind != CODEPLUG_KIND_M17)
		return false;
	len = codeplug_tag_params(number, ch, b, (uint16_t)cap);
	if (len < 0)
		return false;
	m17_conv_decode(b, len < cap ? len : cap, out);
	return true;
}

bool m17_conv_save(uint16_t number, const channel_t *ch, const m17_conv_t *conv)
{
	channel_t c = *ch;
	uint8_t blk[M17_CP_CONV_LEN];
	uint8_t system = ch->kind == CODEPLUG_KIND_M17 ? ch->system : CODEPLUG_SYSTEM_NONE;
	codeplug_tag_t t = { .kind = CODEPLUG_KIND_M17, .system = system, .flags = ch->rx_only ? 0u : CODEPLUG_TAG_TX };

	// The safe stand-in, as every mode's (channel-modes.md 2.4): DMR, receive only; the tag carries transmit allowed
	c.kind = CODEPLUG_KIND_M17;
	c.system = system;
	c.mode = RADIO_MODE_DMR;
	c.rx_only = true;
	m17_conv_encode(conv, blk);
	return codeplug_set_channel(number, &c) && (codeplug_tag_rewrite(number, c.name, &t, blk, sizeof blk) ||
						     codeplug_tag_write(number, c.name, &t, blk, sizeof blk));
}

#endif	// CONFIG_M17
