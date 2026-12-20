// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// Fire tone page loudness (N2UGS, mdc/firetone.h): the alert plays at twice the level of a beep, and with the volume
// all the way down the alert and the traffic after it play at a fixed alert volume, as a pager does.
//
// The second half needs a radio whose firmware sets the speaker level (radio_volume_settable): a knob the MCU reads,
// or a radio without a knob. Where the knob works in analog hardware only (a volume pot ahead of the amplifier), the
// firmware can't raise the speaker, and only the alert's doubled level applies.
#ifndef RADIO_FIRE_LOUD_H
#define RADIO_FIRE_LOUD_H

#include <stdint.h>
#include <stdbool.h>
#include "radio/radio.h"
#include "radio/beep.h"

// The fixed alert volume (a step 0..RADIO_VOLUME_MAX): what the alert would be at the default step, twice, capped
#ifndef FIRE_ALERT_VOLUME_STEP
#define FIRE_ALERT_VOLUME_STEP	(2u * RADIO_VOLUME_DEFAULT > RADIO_VOLUME_MAX ? RADIO_VOLUME_MAX : 2u * RADIO_VOLUME_DEFAULT)
#endif
// The traffic after the page has ended once the channel has been quiet this long
#ifndef FIRE_LOUD_HOLD_MS
#define FIRE_LOUD_HOLD_MS	8000u
#endif
// And at the latest this long after the page
#ifndef FIRE_LOUD_MAX_MS
#define FIRE_LOUD_MAX_MS	120000u
#endif

// The alert's level: twice a beep's level now (beep_level_now), up to BEEP_LEVEL_LOUD_MAX
static inline uint8_t fire_alert_level(uint8_t beep_level)
{
	unsigned l = 2u * beep_level;
	return (uint8_t)(l > BEEP_LEVEL_LOUD_MAX ? BEEP_LEVEL_LOUD_MAX : l);
}

// The volume held at the alert volume after a page heard with the volume all the way down
typedef struct {
	bool on;
	uint32_t start_ms;	// the page
	uint32_t heard_ms;	// the channel last heard (the squelch open)
} fire_loud_t;

// A page: whether the alert volume takes over (settable: the firmware sets the speaker level; volume_percent: the
// level in force, 0 = all the way down)
static inline bool fire_loud_page(fire_loud_t *f, bool settable, int16_t volume_percent, uint32_t now_ms)
{
	if (!settable || volume_percent != 0) {
		return f->on;		// the traffic plays at the volume set (a page during a hold keeps the hold)
	}
	f->on = true;
	f->start_ms = f->heard_ms = now_ms;
	return true;
}

// Every poll while on: false once the traffic has ended (the channel quiet FIRE_LOUD_HOLD_MS) or FIRE_LOUD_MAX_MS
// have passed since the page. heard: the squelch is open on the paged channel
static inline bool fire_loud_poll(fire_loud_t *f, bool heard, uint32_t now_ms)
{
	if (!f->on) {
		return false;
	}
	if (heard) {
		f->heard_ms = now_ms;
	}
	if (now_ms - f->start_ms >= FIRE_LOUD_MAX_MS || now_ms - f->heard_ms >= FIRE_LOUD_HOLD_MS) {
		f->on = false;
	}
	return f->on;
}

// The user turned the volume, pressed a key or changed the channel: the volume set is in force again
static inline void fire_loud_stop(fire_loud_t *f)
{
	f->on = false;
}

#endif
