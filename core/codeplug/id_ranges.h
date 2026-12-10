// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// ID ranges (N2UGS): a name for a span of digital unit IDs, such as 111500-111599 "APD Portable". A private call
// (DMR, P25, NXDN) whose ID no contact names shows the name of the narrowest range that holds it; a contact with the
// exact ID still wins, and a range beats the DMR ID database. Talk groups and MDC-1200 aren't looked up here.
//
// The codeplug: the area at EEPROM image + IDRANGE_AREA, between the two parts qdmr transfers (it reads and writes
// neither this area nor the settings area), IDRANGE_AREA_BYTES long, little endian:
//   0   "RFIR"
//   4   version, 1
//   5   record length, IDRANGE_REC (24)
//   6   u16 records
//   8   u32 CRC-32 of the records
//   12  4 reserved bytes, 0xFF
//   16  the records: u32 first ID, u32 last ID (both 1-16777215, first <= last), the name (16 bytes, NUL padded)
// Anything else (erased flash, a bad CRC, a count past the area) is no ranges. Pure C and allocation-free.
#ifndef RFOUNDRY_ID_RANGES_H
#define RFOUNDRY_ID_RANGES_H

#include <stdbool.h>
#include <stdint.h>

#define IDRANGE_AREA		0x6060u
#define IDRANGE_AREA_BYTES	0x14A0u		// up to 0x7500, where qdmr's second EEPROM part starts
#define IDRANGE_HDR		16u
#define IDRANGE_REC		24u
#define IDRANGE_NAME		16u
#define IDRANGE_MAX		((IDRANGE_AREA_BYTES - IDRANGE_HDR) / IDRANGE_REC)	// 219
#define IDRANGE_ID_MAX		0xFFFFFFu

// Reads len bytes from off in the area; false on failure
typedef bool (*idrange_read_t)(void *ctx, uint32_t off, void *buf, uint32_t len);

// The area's records when its header and CRC are good, else 0
uint16_t idrange_check(idrange_read_t read, void *ctx);
// The name of the narrowest of the first n records (from idrange_check) that holds id, NUL-terminated in out
// (IDRANGE_NAME + 1 bytes); false (out "") when none does
bool idrange_name(idrange_read_t read, void *ctx, uint16_t n, uint32_t id, char *out);

#endif
