// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Jeremy Medinac N2UGS
// Motorola Connect Plus control channel PDUs, for following a Connect Plus site listen only.
//
// The logical slot layout agrees with DSD-FME (GPL-2.0-or-later, dmr_csbk.c): octet 8's top four bits the LCN, bit 3
// the slot; and octet 9 holds the call type there (2 group, 3 private).
//
// Connect Plus is proprietary; there is no public specification. The layouts here follow the public decoding work
// in SDRTrunk (GPL-3.0, io.github.dsheirer.module.decode.dmr: ConnectPlusVoiceChannelUser, ConnectPlusDataChannelGrant,
// ConnectPlusControlChannel / TrafficChannel short LCs). This file is therefore GPL and is not part of the MIT
// RadioFoundry core; keep it out of any upstream contribution.
//
// A Connect Plus CSBK is an ordinary DMR CSBK (BPTC, CRC-CCITT masked 0xA5A5) with feature set ID 0x06. Bits are
// numbered from the most significant bit of octet 0: octet 0 LB/PF/CSBKO, octet 1 the FID, then the fields.
#ifndef RFOUNDRY_CP_PDU_H
#define RFOUNDRY_CP_PDU_H

#include <stdbool.h>
#include <stdint.h>

#define CP_FID			0x06u

// CSBK opcodes with FID 0x06
#define CP_OP_NEIGHBOR		1	// neighbor site report
#define CP_OP_VOICE_USER	3	// voice channel user: a group call on a logical slot (repeated while it lasts)
#define CP_OP_DATA_GRANT	6	// data channel grant to a radio
#define CP_OP_TERMINATE		12	// terminate channel grant (sent to a radio, on the traffic channel)
#define CP_OP_REG_REQ		17
#define CP_OP_REG_RESP		18
#define CP_OP_TG_AFFIL		24

// Short LC opcodes (CACH) of Connect Plus sites: 12-bit network, 8-bit site
#define CP_SLCO_TRAFFIC		9
#define CP_SLCO_CONTROL		10

typedef struct {
	uint8_t op;		// CSBKO
	uint32_t src;		// voice user: the talking radio
	uint32_t dst;		// voice user: the talkgroup; data grant: the target radio
	uint8_t lsn;		// logical slot number, 1-based (LSN 1 = LCN 1 slot 1, LSN 2 = LCN 1 slot 2, ...); 0 = none
	uint16_t lcn;		// from lsn: (lsn - 1) / 2 + 1
	uint8_t slot;		// from lsn: (lsn - 1) % 2 + 1
	uint8_t opt;		// voice user, octet 9: CP_CALL_GROUP, CP_CALL_PRIVATE (DSD-FME's observation), else unknown
} cp_csbk_t;

#define CP_CALL_GROUP		0x02
#define CP_CALL_PRIVATE		0x03

typedef struct {
	bool control;		// SLCO 10 (control channel) rather than 9 (traffic channel)
	uint16_t network;	// 12 bits
	uint8_t site;		// 8 bits
} cp_slc_t;

// A Connect Plus CSBK (FID 0x06, CRC already checked by the caller). False for another FID. Opcodes without a known
// layout come back with op set and the address fields 0
bool cp_csbk_parse(const uint8_t pdu[12], cp_csbk_t *out);

// The 28-bit short LC (SLCO in bits 27-24) of a Connect Plus site; false for any other SLCO
bool cp_slc_parse(uint32_t slc, cp_slc_t *out);

// Whether a CSBK with this opcode marks the channel it came on as the site's control channel. A terminate is sent on
// the traffic channel and doesn't
bool cp_is_control_op(uint8_t op);

// Test helpers: build the 10 PDU octets (the caller appends the CRC)
void cp_voice_user_build(uint32_t src, uint32_t tg, uint8_t lsn, uint8_t pdu[12]);
void cp_csbk_build(uint8_t op, uint8_t pdu[12]);

#endif
