// SPDX-License-Identifier: GPL-3.0-or-later
// TETRA speech channel TCH/S, full rate (EN 300 395-2 clause 5): a traffic timeslot to its two speech frames
#ifndef TETRA_SPEECH_H
#define TETRA_SPEECH_H

#include <stdint.h>
#include <stdbool.h>

#define TETRA_SLOT_BYTES	54		// 432 bits, most significant first
#define TETRA_FRAME_BYTES	18		// 137 bits, B1 the most significant of the first
#define TETRA_SPEECH_SURV	184		// the workspace: survivors, one word a step

// slot: descrambled. stolen: its first half carried signaling, so only the second frame is there. bad[i]: the frame is
// missing or its CRC wrong; its bits mean nothing
void tetra_speech_decode(const uint8_t slot[TETRA_SLOT_BYTES], bool stolen, uint16_t surv[TETRA_SPEECH_SURV],
			 uint8_t frame[2][TETRA_FRAME_BYTES], bool bad[2]);

#endif
