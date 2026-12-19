// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 lyra XE1POC
// M17 frames (m17_frame.h). Section numbers in comments are the M17 Protocol Specification's chapter names.
#include "m17_frame.h"

#include <string.h>

#include "air/air_syms.h"
#include "fec/conv.h"
#include "fec/golay.h"
#include "../../hal/hal_air.h"

// Convolutional Encoder: G1 = 1 + D^3 + D^4, G2 = 1 + D + D^2 + D^4 (bit k = D^k)
static const fec_conv_code_t code = { 0x19, 0x17 };

// Randomizer Sequence: payload bit k is XORed with bit 7 - (k % 8) of byte (k / 8) % 46
static const uint8_t rnd[46] = {
	0xD6, 0xB5, 0xE2, 0x30, 0x82, 0xFF, 0x84, 0x62, 0xBA, 0x4E, 0x96, 0x90, 0xD8, 0x98, 0xDD, 0x5D,
	0x0C, 0xC8, 0x52, 0x43, 0x91, 0x1D, 0xF8, 0x6E, 0x68, 0x2F, 0x35, 0xDA, 0x14, 0xEA, 0xCD, 0x76,
	0x19, 0x8D, 0xD5, 0x80, 0xD1, 0x33, 0x87, 0x13, 0x57, 0x18, 0x2D, 0x29, 0x78, 0xC3,
};

// Interleaving: Type 3 bit x goes to Type 4 bit pi(x) (the polynomial is its own inverse over 368)
static uint16_t qpp(uint16_t x)
{
	return (uint16_t)((45u * x + 92u * (uint32_t)x * x) % M17_PAYLOAD_BITS);
}

// Code Puncturing. P1: a leading 1, then 1 0 1 1 fifteen times (61 entries, 46 kept), used 8 times over the LSF's 488
// coded bits. P2: every 12th of the stream contents' 296 coded bits dropped
static bool p1_keeps(uint16_t j)
{
	j %= 61;
	return j == 0 || ((j - 1) & 3) != 1;
}

static bool p2_keeps(uint16_t j)
{
	return j % 12 != 11;
}

// P3 (packet frames): 1 1 1 1 1 1 1 0 over the 420 coded bits, 368 kept
static bool p3_keeps(uint16_t j)
{
	return (j & 7u) != 7u;
}

uint16_t m17_crc(const uint8_t *p, size_t n)
{
	uint16_t crc = 0xFFFF;

	while (n--) {
		crc ^= (uint16_t)(*p++ << 8);
		for (int b = 0; b < 8; b++)
			crc = (uint16_t)(crc & 0x8000u ? (unsigned)(crc << 1) ^ 0x5935u : (unsigned)(crc << 1));
	}
	return crc;
}

// The M17 alphabet: space, A-Z, 0-9, '-', '/', '.'
static const char alphabet[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-/.";

static unsigned b40(char c)
{
	if (c >= 'a' && c <= 'z')
		c = (char)(c - 'a' + 'A');
	for (unsigned v = 1; v < 40; v++)
		if (alphabet[v] == c)
			return v;
	return 0;
}

uint64_t m17_addr_encode(const char *cs)
{
	size_t n = strlen(cs);
	uint64_t a = 0;

	if (n > M17_CALLSIGN_LEN)
		n = M17_CALLSIGN_LEN;
	// Callsign Encoding: the first character in the least significant digit
	while (n--)
		a = a * 40u + b40(cs[n]);
	return a;
}

void m17_addr_decode(uint64_t a, char out[M17_CALLSIGN_LEN + 1])
{
	size_t n = 0;

	if (a == M17_ADDR_BROADCAST) {
		strcpy(out, M17_DEST_ALL);
		return;
	}
	if (a <= M17_ADDR_MAX) {
		for (; a != 0 && n < M17_CALLSIGN_LEN; a /= 40u)
			out[n++] = alphabet[a % 40u];
	}
	while (n && out[n - 1] == ' ')
		n--;
	out[n] = '\0';
}

uint64_t m17_dest_encode(const char *cs)
{
	uint64_t a = m17_addr_encode(cs);

	return a == 0 || a == m17_addr_encode(M17_DEST_ALL) ? M17_ADDR_BROADCAST : a;
}

static void put48(uint8_t *p, uint64_t v)
{
	for (int i = 5; i >= 0; i--, v >>= 8)
		p[i] = (uint8_t)v;
}

static uint64_t get48(const uint8_t *p)
{
	uint64_t v = 0;

	for (int i = 0; i < 6; i++)
		v = v << 8 | p[i];
	return v;
}

void m17_lsf_pack(const m17_lsf_t *l, uint8_t out[M17_LSF_BYTES])
{
	put48(out, l->dst);
	put48(out + 6, l->src);
	out[12] = (uint8_t)(l->type >> 8);
	out[13] = (uint8_t)l->type;
	memcpy(out + 14, l->meta, sizeof(l->meta));
	uint16_t crc = m17_crc(out, 28);
	out[28] = (uint8_t)(crc >> 8);
	out[29] = (uint8_t)crc;
}

bool m17_lsf_unpack(const uint8_t in[M17_LSF_BYTES], m17_lsf_t *l)
{
	if (m17_crc(in, M17_LSF_BYTES) != 0)	// the CRC over the whole LSF, its own field included, is zero
		return false;
	l->dst = get48(in);
	l->src = get48(in + 6);
	l->type = m17_type_from_v3((uint16_t)(in[12] << 8 | in[13]));
	memcpy(l->meta, in + 14, sizeof(l->meta));
	return true;
}

// N2UGS: a TYPE in the version 3 layout (payload in bits 15-12, never 0: encryption 11-9, signed 8, META type 7-4,
// CAN 3-0) as this firmware's older layout, so the rest of the engine reads one form. Payload 0xF (packet data) is a
// packet, 0x2 (3200 bit/s voice) a voice stream, 0x1 and 0x3 streams of those data types. Encryption becomes a
// nonzero encryption type (heard, never played); META GNSS and extended callsign become their old subtypes, text and
// none subtype 0. A TYPE whose top nibble is 0 is already the older layout and is returned as it is
uint16_t m17_type_from_v3(uint16_t t)
{
	uint16_t pay = (uint16_t)(t >> 12), enc = (uint16_t)((t >> 9) & 7u), meta = (uint16_t)((t >> 4) & 15u);
	uint16_t can = (uint16_t)(t & 15u), out;

	if (pay == 0)
		return t;
	if (pay == 0xF)
		out = M17_TYPE_PACKET(can);
	else
		out = (uint16_t)(M17_TYPE_STREAM | ((pay & 3u) << 1) | (can << 7));
	if (enc != 0)
		out |= (uint16_t)((enc >= 4 ? 2u : 1u) << 3);
	else if (meta == 1 || meta == 2)
		out |= (uint16_t)(meta << 5);
	else if (meta != 0 && meta != 3)
		out |= (uint16_t)(3u << 5);	// a META type this firmware doesn't read: never taken as text
	if (t & 0x0100u)
		out |= 0x0800u;			// signed
	return out;
}

// ── Transmit ──

// Type 3 bits (368, packed) to the frame: interleaved, randomized, behind the sync burst
static void frame_out(uint16_t sync, const uint8_t t3[M17_PAYLOAD_BITS / 8], uint8_t syms[M17_FRAME_BYTES])
{
	uint8_t *t4 = syms + 2;

	syms[0] = (uint8_t)(sync >> 8);
	syms[1] = (uint8_t)sync;
	memset(t4, 0, M17_PAYLOAD_BITS / 8);
	for (uint16_t i = 0; i < M17_PAYLOAD_BITS; i++)
		air_bit_put(t4, qpp(i), air_bit_get(t3, i));
	for (unsigned k = 0; k < M17_PAYLOAD_BITS / 8; k++)
		t4[k] ^= rnd[k];
}

void m17_lsf_frame(const uint8_t lsf[M17_LSF_BYTES], uint8_t syms[M17_FRAME_BYTES])
{
	uint8_t in[31], coded[61], t3[M17_PAYLOAD_BITS / 8];
	uint16_t n = 0;

	memcpy(in, lsf, M17_LSF_BYTES);
	in[30] = 0;			// the 4 flush bits
	fec_conv_encode(&code, in, 244, coded);
	for (uint16_t j = 0; j < 488; j++)
		if (p1_keeps(j))
			air_bit_put(t3, n++, air_bit_get(coded, j));
	frame_out(M17_SYNC_LSF, t3, syms);
}

void m17_stream_frame(const uint8_t lsf[M17_LSF_BYTES], uint8_t cnt, uint16_t fn,
		      const uint8_t data[M17_STREAM_BYTES], uint8_t syms[M17_FRAME_BYTES])
{
	uint8_t lich[M17_LICH_BYTES], in[19], coded[37], t3[M17_PAYLOAD_BITS / 8];
	uint16_t n = 96;

	// LICH: the cnt-th 40 bits of the LSF and the counter, in four Golay (24,12) words
	memcpy(lich, lsf + 5 * cnt, 5);
	lich[5] = (uint8_t)(cnt << 5);
	for (unsigned w = 0; w < 4; w++) {
		const uint8_t *p = lich + 3 * (w >> 1);
		uint16_t d = w & 1 ? (uint16_t)((p[1] & 0x0F) << 8 | p[2]) : (uint16_t)(p[0] << 4 | p[1] >> 4);
		uint32_t cw = fec_golay24_encode(d);

		t3[3 * w] = (uint8_t)(cw >> 16);
		t3[3 * w + 1] = (uint8_t)(cw >> 8);
		t3[3 * w + 2] = (uint8_t)cw;
	}
	// Stream contents: FN and 128 bits, the flush bits, coded and P2 punctured
	in[0] = (uint8_t)(fn >> 8);
	in[1] = (uint8_t)fn;
	memcpy(in + 2, data, M17_STREAM_BYTES);
	in[18] = 0;
	fec_conv_encode(&code, in, 148, coded);
	for (uint16_t j = 0; j < 296; j++)
		if (p2_keeps(j))
			air_bit_put(t3, n++, air_bit_get(coded, j));
	frame_out(M17_SYNC_STREAM, t3, syms);
}

void m17_packet_frame(const uint8_t in[M17_PKT_FRAME_BYTES], uint8_t syms[M17_FRAME_BYTES])
{
	uint8_t t1[M17_PKT_FRAME_BYTES + 1], coded[53], t3[M17_PAYLOAD_BITS / 8];
	uint16_t n = 0;

	// 206 Type 1 bits: 200 of data, the metadata's 6 (the top of byte 25), then the 4 flush bits at once: 210
	memcpy(t1, in, M17_PKT_FRAME_BYTES);
	t1[M17_PKT_CHUNK] &= 0xFCu;
	t1[M17_PKT_FRAME_BYTES] = 0;
	fec_conv_encode(&code, t1, 210, coded);
	for (uint16_t j = 0; j < 420; j++)
		if (p3_keeps(j))
			air_bit_put(t3, n++, air_bit_get(coded, j));
	frame_out(M17_PKT_TX_SYNC, t3, syms);
}

void m17_eot_frame(uint8_t syms[M17_FRAME_BYTES])
{
	for (unsigned k = 0; k < M17_FRAME_BYTES; k += 2) {
		syms[k] = (uint8_t)(M17_SYNC_EOT >> 8);
		syms[k + 1] = (uint8_t)M17_SYNC_EOT;
	}
}

// ── Receive ──

static int8_t clamp8(int v)
{
	return (int8_t)(v > 127 ? 127 : v < -127 ? -127 : v);
}

// Type 3 bit x as a soft value (positive says 1): its Type 4 position's dibit, derandomized. Of a dibit (+3 01, +1 00,
// -1 10, -3 11) the first bit says the sign is negative and the second that the symbol is an outer one
static int8_t t3_soft(const uint8_t *hard, const int8_t *soft, uint16_t x)
{
	uint16_t k = qpp(x);
	uint16_t sym = (uint16_t)(M17_SYNC_SYMS + k / 2);
	int v;

	if (soft) {
		int s = soft[sym];

		v = k & 1 ? (s < 0 ? -s : s) - 2 * AIR_SOFT_OUTER / 3 : -s;
	} else {
		uint8_t d = air_sym_get(hard, sym);

		v = ((k & 1 ? d : d >> 1) & 1) ? 64 : -64;
	}
	if ((rnd[k >> 3] >> (7 - (k & 7))) & 1)
		v = -v;
	return clamp8(v);
}

int m17_lsf_decode(const uint8_t *hard, const int8_t *soft, m17_work_t *w, uint8_t lsf[M17_LSF_BYTES])
{
	uint16_t n = 0;

	for (uint16_t j = 0; j < 488; j++)
		w->soft[j] = p1_keeps(j) ? t3_soft(hard, soft, n++) : 0;
	int errs = fec_conv_decode(&code, w->soft, 244, w->dec, w->bits);
	memcpy(lsf, w->bits, M17_LSF_BYTES);
	return m17_crc(lsf, M17_LSF_BYTES) == 0 ? errs : -1;
}

void m17_stream_decode(const uint8_t *hard, const int8_t *soft, m17_work_t *w, m17_stream_t *out)
{
	uint16_t n = 96;

	out->lich_ok = true;
	for (unsigned k = 0; k < 4; k++) {
		uint32_t cw = 0;
		uint16_t d = 0;

		for (uint16_t b = 0; b < 24; b++)
			cw = cw << 1 | (t3_soft(hard, soft, (uint16_t)(24 * k + b)) > 0);
		if (fec_golay24_decode(cw, &d) < 0)
			out->lich_ok = false;
		uint8_t *p = out->lich + 3 * (k >> 1);
		if (k & 1) {
			p[1] = (uint8_t)((p[1] & 0xF0) | (d >> 8));
			p[2] = (uint8_t)d;
		} else {
			p[0] = (uint8_t)(d >> 4);
			p[1] = (uint8_t)((d & 0x0F) << 4);
		}
	}
	if ((out->lich[5] >> 5) > 5)
		out->lich_ok = false;
	for (uint16_t j = 0; j < 296; j++)
		w->soft[j] = p2_keeps(j) ? t3_soft(hard, soft, n++) : 0;
	out->errs = fec_conv_decode(&code, w->soft, 148, w->dec, w->bits);
	out->fn = (uint16_t)(w->bits[0] << 8 | w->bits[1]);
	memcpy(out->data, w->bits + 2, M17_STREAM_BYTES);
}

int m17_packet_decode(const uint8_t *hard, const int8_t *soft, m17_work_t *w, uint8_t out[M17_PKT_FRAME_BYTES])
{
	uint16_t n = 0;

	for (uint16_t j = 0; j < 420; j++)
		w->soft[j] = p3_keeps(j) ? t3_soft(hard, soft, n++) : 0;
	int errs = fec_conv_decode(&code, w->soft, 210, w->dec, w->bits);
	memcpy(out, w->bits, M17_PKT_FRAME_BYTES);
	out[M17_PKT_CHUNK] &= 0xFCu;	// the 2 bits past the metadata are the flush bits' start: zero
	return errs;
}
