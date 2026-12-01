// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
// NXDN conventional channels in the codeplug (nxdn_codeplug.h, docs/spec/nxdn-codeplug.md)
#include <string.h>
#include "config.h"
#include "nxdn/nxdn_codeplug.h"
#include "codeplug/codeplug_tag.h"
#include "codeplug/codeplug_records.h"
#if CONFIG_NXDN_SCRAMBLER
#include "codeplug/codeplug_kv.h"
#include "nxdn/nxdn.h"
#endif

#if CONFIG_NXDN

void nxdn_conv_decode(const uint8_t *b, int len, nxdn_conv_t *out)
{
	uint8_t f = len >= 1 ? b[0] : 0u;
	uint8_t rx = len >= 2 ? b[1] : 0u;
	uint8_t tx = len >= 3 ? b[2] : 0u;

	out->squelch = (f & 0x03u) == NXDN_SQUELCH_SELECTIVE ? NXDN_SQUELCH_SELECTIVE : NXDN_SQUELCH_RAN;
	out->rate9600 = (f & NXDN_CP_4800) == 0;
	out->no_group = (f & NXDN_CP_NO_GROUP) != 0;
	out->rtch = (f & NXDN_CP_RTCH) != 0;
	if (rx > NXDN_CP_RAN_MAX)
		rx = 0;			// every RAN
	out->rx_ran = rx;
	// A TX RAN field: its value when set, else the RX RAN (RAN 1 when that is every RAN); bit 6 set is no value
	if ((tx & 0xC0u) == NXDN_CP_TX_RAN_SET)
		out->tx_ran = (uint8_t)(tx & NXDN_CP_RAN_MAX);
	else
		out->tx_ran = rx != 0 ? rx : (uint8_t)NXDN_CP_TX_RAN_DEFAULT;
	out->aes = len >= 4 && (b[3] & NXDN_CP_ENC_AES) != 0;
	out->scramble = false;
	out->kid = out->aes && len >= 5 ? (uint8_t)(b[4] & NXDN_CP_KID_MAX) : 0u;
	// Trunking (bytes 5-11, nxdn-trunking.md 3): a shorter block is conventional
	uint8_t t = len >= 6 ? b[5] : 0u;
	out->trunk = (t & NXDN_CP_TRUNK) != 0;
	out->trunk_all = out->trunk && (t & NXDN_CP_TRUNK_ALL) != 0;
	out->plan_base_hz = len >= 10 ? (uint32_t)b[6] | (uint32_t)b[7] << 8 | (uint32_t)b[8] << 16 | (uint32_t)b[9] << 24 : 0u;
	out->plan_spacing_hz = len >= 12 ? (uint32_t)(b[10] | b[11] << 8) * NXDN_CP_SPACING_UNIT : 0u;
	if (out->plan_spacing_hz == 0)
		out->plan_base_hz = 0;	// no plan without a spacing
}

void nxdn_conv_encode(const nxdn_conv_t *c, uint8_t out[NXDN_CP_CONV_LEN])
{
	uint8_t rx = c->rx_ran <= NXDN_CP_RAN_MAX ? c->rx_ran : 0u;
	uint8_t tx_dflt = rx != 0 ? rx : (uint8_t)NXDN_CP_TX_RAN_DEFAULT;

	out[0] = (uint8_t)((c->squelch == NXDN_SQUELCH_SELECTIVE ? NXDN_SQUELCH_SELECTIVE : NXDN_SQUELCH_RAN) |
			   (c->rate9600 ? 0u : NXDN_CP_4800) | (c->no_group ? NXDN_CP_NO_GROUP : 0u) |
			   (c->rtch ? NXDN_CP_RTCH : 0u));
	out[1] = rx;
	out[2] = c->tx_ran == tx_dflt ? 0u : (uint8_t)(NXDN_CP_TX_RAN_SET | (c->tx_ran & NXDN_CP_RAN_MAX));
	out[3] = c->aes ? NXDN_CP_ENC_AES : 0u;
	out[4] = c->aes ? (uint8_t)(c->kid & NXDN_CP_KID_MAX) : 0u;
}

static bool unit_ok(uint32_t id)
{
	return id >= 1u && id <= NXDN_CP_UNIT_MAX;
}

uint16_t nxdn_unit_id_decode(const uint8_t *b, int len, uint32_t dmr_id)
{
	uint32_t id = len >= 2 ? (uint32_t)(b[0] | (b[1] << 8)) : 0u;

	if (unit_ok(id))
		return (uint16_t)id;
	return unit_ok(dmr_id) ? (uint16_t)dmr_id : 1u;
}

uint16_t nxdn_radio_unit_id(void)
{
	uint8_t b[8];

	return nxdn_unit_id_decode(b, codeplug_mode_settings(CODEPLUG_KIND_NXDN, b, sizeof b), codeplug_dmr_id());
}

// The talk target from the record's contact (2): a group, a unit, all call; none or an ID out of range = group 1
static void talk_target(const channel_t *ch, uint16_t *target, bool *unit)
{
	contact_t c;
#if CONFIG_DMR
	uint16_t idx = codeplug_channel_talk_contact(ch);	// the contact, else the RX group list's first group
#else
	uint16_t idx = ch->contact;
#endif

	*target = NXDN_CP_GROUP_DEFAULT;
	*unit = false;
	if (idx == 0u || !codeplug_contact(idx, &c))
		return;
	if (c.type == CONTACT_ALL_CALL) {
		*target = NXDN_CP_ID_ALL;
	} else if (c.type == CONTACT_PRIVATE) {
		if (unit_ok(c.id)) {
			*target = (uint16_t)c.id;
			*unit = true;
		}
	} else if (c.id >= 1u && c.id <= 0xFFFFu) {
		*target = (uint16_t)c.id;
	}
}

bool nxdn_conv_load(uint16_t number, const channel_t *ch, nxdn_conv_cfg_t *out)
{
	uint8_t b[NXDN_CP_TRUNK_LEN + 8u + CODEPLUG_TAG_HEAD_MAX];
	const int cap = (int)(sizeof b - CODEPLUG_TAG_HEAD_MAX);
	int len;

	if (!nxdn_cp_kind(ch->kind))
		return false;
	len = codeplug_tag_params(number, ch, b, (uint16_t)cap);
	if (len < 0)
		return false;
	nxdn_conv_decode(b, len < cap ? len : cap, &out->conv);
	if (ch->kind == CODEPLUG_KIND_NXDN_SCRAMBLER) {
		out->conv.scramble = true;
		out->conv.aes = false;
		// A malformed scramble tag stays scrambled with an unavailable key. It never selects clear TX.
		out->conv.kid = len >= (int)NXDN_CP_CONV_LEN && b[3] == NXDN_CP_ENC_SCRAMBLER &&
				b[4] <= NXDN_CP_KID_MAX && !out->conv.trunk ? b[4] : UINT8_MAX;
		out->conv.trunk = out->conv.trunk_all = false;
	}
	out->unit_id = unit_ok(ch->dmr_id) ? (uint16_t)ch->dmr_id : nxdn_radio_unit_id();
	talk_target(ch, &out->target, &out->target_unit);
	if (out->conv.no_group) {
		out->target = 0;	// W2WFP: no group calls (a Kenwood without Group IDs calls group 0)
		out->target_unit = false;
	}
	return true;
}

bool nxdn_conv_save(uint16_t number, const channel_t *ch, const nxdn_conv_t *conv)
{
	channel_t c = *ch;
	uint8_t blk[NXDN_CP_SAVE_LEN];
	if (conv->scramble && (!CONFIG_NXDN_SCRAMBLER || conv->aes || conv->trunk || conv->kid > NXDN_CP_KID_MAX))
		return false;
	// A channel of the kind already keeps the system it names
	uint8_t kind = conv->scramble ? CODEPLUG_KIND_NXDN_SCRAMBLER : CODEPLUG_KIND_NXDN;
	uint8_t system = kind == CODEPLUG_KIND_NXDN && nxdn_cp_kind(ch->kind) ? ch->system : CODEPLUG_SYSTEM_NONE;
	codeplug_tag_t t = { .kind = kind, .system = system, .flags = ch->rx_only ? 0u : CODEPLUG_TAG_TX };

	// The safe stand-in: DMR, receive only (the tag carries transmit allowed). Under a tag that says the base record
	// is a channel of its own, codeplug_set_channel keeps that channel's mode instead
	c.kind = kind;
	c.system = system;
	c.mode = RADIO_MODE_DMR;
	c.rx_only = true;
	nxdn_conv_encode(conv, blk);
	if (conv->scramble) {
		blk[3] = NXDN_CP_ENC_SCRAMBLER;
		blk[4] = conv->kid;
	}
	blk[5] = (uint8_t)((conv->trunk ? NXDN_CP_TRUNK : 0u) | (conv->trunk && conv->trunk_all ? NXDN_CP_TRUNK_ALL : 0u));
	// A tag of the kind that followed the record keeps its fallback, its other flags and what it stores after this
	// block (an editor's or a later firmware's); else a new one
	return codeplug_set_channel(number, &c) && (codeplug_tag_rewrite(number, c.name, &t, blk, sizeof blk) ||
						     codeplug_tag_write(number, c.name, &t, blk, sizeof blk));
}

#if CONFIG_NXDN_SCRAMBLER
void nxdn_scrambler_keyring(uint16_t keys[NXDN_CP_KID_MAX + 1u])
{
	uint8_t rec[CODEPLUG_TRAFFIC_HDR + 2u];
	codeplug_kv_cursor_t c;
	uint16_t key;
	int len;

	memset(keys, 0, sizeof(*keys) * (NXDN_CP_KID_MAX + 1u));
	codeplug_kv_begin(&c, CODEPLUG_KEY_TRAFFIC, CODEPLUG_KEY_TRAFFIC + 0x3FFu);
	while ((len = codeplug_kv_next(&c, &key, rec, sizeof rec)) >= 0) {
		if (len != (int)sizeof rec || rec[0] != CODEPLUG_SYSTEM_NONE || rec[1] != NXDN_CIPHER_SCRAMBLE ||
		    rec[3] != 0u || rec[2] > NXDN_CP_KID_MAX)
			continue;
		uint16_t id = rec[2];
		uint16_t seed = (uint16_t)(rec[5] | rec[6] << 8);
		// Ambiguous duplicate IDs fail closed. The editor rejects duplicate algorithm/ID pairs.
		keys[id] = keys[id] || seed == 0u || seed > NXDN_CP_SEED_MAX ? UINT16_MAX : seed;
	}
	for (size_t i = 0; i <= NXDN_CP_KID_MAX; i++)
		if (keys[i] == UINT16_MAX)
			keys[i] = 0u;
}
#endif

#endif	// CONFIG_NXDN
