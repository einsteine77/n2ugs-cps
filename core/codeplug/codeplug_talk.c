// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// A channel's default talk target (codeplug.h, docs/spec/dmr-voice.md 2), and (N2UGS) a whole RX group list walked over
// its continuation slots. Only codeplug_contact(), codeplug_listen_list() and codeplug_list_next() underneath, so the
// host tests' codeplug fakes serve it too
#include "config.h"
#include "codeplug/codeplug.h"

#if CONFIG_DMR

// One slot's contacts: its record on this frame's stack only, so the link lookup after it (the settings area read)
// doesn't stack on top of it. 0: unused or unreadable, 1: walked, 2: fn stopped
__attribute__((noinline)) static uint8_t each_slot(uint16_t slot, codeplug_member_fn fn, void *ctx)
{
	listen_list_t list;
	if (!codeplug_listen_list(slot, &list)) {
		return 0;
	}
	for (uint8_t i = 0; i < list.count; i++) {
		if (!fn(list.contacts[i], ctx)) {
			return 2;
		}
	}
	return 1;
}

bool codeplug_listen_list_each(uint16_t index, codeplug_member_fn fn, void *ctx)
{
	uint16_t slot = index;
	if (index == 0) {
		return false;
	}
	for (uint8_t k = 0; k < CODEPLUG_LIST_CHAIN; k++) {
		uint8_t r = each_slot(slot, fn, ctx);
		if (r == 0) {
			return k != 0;	// the first slot unused: no list; a later one: the list ends there
		}
		if (r == 2) {
			break;
		}
		// The next slot, never back to the first (a link loop ends at CODEPLUG_LIST_CHAIN slots either way)
		slot = codeplug_list_next(slot);
		if (slot == 0 || slot == index) {
			break;
		}
	}
	return true;
}

typedef struct {
	uint16_t found;
} first_t;

static bool first_group(uint16_t idx, void *ctx)
{
	contact_t c;
	if (codeplug_contact(idx, &c) && c.type != CONTACT_PRIVATE) {
		((first_t *)ctx)->found = idx;
		return false;
	}
	return true;
}

uint16_t codeplug_channel_talk_contact(const channel_t *ch)
{
	if (ch->contact != 0) {
		return ch->contact;
	}
	// No TX contact: the first talkgroup of the RX group list. qdmr's open-firmware encoder writes a channel's TX
	// contact or its group list, never both
	first_t f = { 0 };
	if (ch->listen_list != 0) {
		(void)codeplug_listen_list_each(ch->listen_list, first_group, &f);
	}
	return f.found;
}

#endif
