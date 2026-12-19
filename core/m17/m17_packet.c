// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// M17 Packet Mode (m17_packet.h)
#include "m17_packet.h"

#include <string.h>

void m17_pkt_rx_open(m17_pkt_rx_t *r, uint8_t *buf)
{
	r->buf = buf;
	r->len = 0;
	r->next = 0;
	r->on = true;
}

uint8_t m17_pkt_rx_frame(m17_pkt_rx_t *r, const uint8_t f[M17_PKT_FRAME_BYTES])
{
	if (!r->on)
		return M17_PKT_IDLE;
	uint8_t meta = f[M17_PKT_CHUNK];
	uint8_t cnt = (uint8_t)((meta >> 2) & 31u);

	if (!(meta & M17_PKT_EOF)) {
		// A numbered frame: the next one, with room for it and a last frame after it
		if (cnt != r->next || r->len + 2u * M17_PKT_CHUNK > M17_PKT_MAX) {
			r->on = false;
			return M17_PKT_BAD;
		}
		memcpy(r->buf + r->len, f, M17_PKT_CHUNK);
		r->len = (uint16_t)(r->len + M17_PKT_CHUNK);
		r->next++;
		return M17_PKT_MORE;
	}
	// The last frame: cnt of its bytes belong to the packet (1-25; 0 does not conform)
	r->on = false;
	if (cnt == 0 || cnt > M17_PKT_CHUNK || r->len + cnt > M17_PKT_MAX)
		return M17_PKT_BAD;
	memcpy(r->buf + r->len, f, cnt);
	r->len = (uint16_t)(r->len + cnt);
	// At least a byte of data and the CRC; the CRC over the data and itself is zero
	if (r->len < 3 || m17_crc(r->buf, r->len) != 0)
		return M17_PKT_BAD;
	return M17_PKT_DONE;
}

uint16_t m17_pkt_seal(uint8_t *buf, uint16_t n)
{
	if (n == 0 || n > M17_PKT_MAX - 2u)
		return 0;
	uint16_t crc = m17_crc(buf, n);

	buf[n] = (uint8_t)(crc >> 8);
	buf[n + 1] = (uint8_t)crc;
	return (uint16_t)(n + 2u);
}

uint8_t m17_pkt_frames(uint16_t total)
{
	return (uint8_t)((total + M17_PKT_CHUNK - 1u) / M17_PKT_CHUNK);
}

bool m17_pkt_tx_frame(const uint8_t *buf, uint16_t total, uint8_t k, uint8_t out[M17_PKT_FRAME_BYTES])
{
	uint16_t at = (uint16_t)(k * M17_PKT_CHUNK);
	uint16_t left = at < total ? (uint16_t)(total - at) : 0;
	bool last = left <= M17_PKT_CHUNK;
	uint16_t n = last ? left : M17_PKT_CHUNK;

	memset(out, 0, M17_PKT_FRAME_BYTES);	// the last chunk padded with zeros
	memcpy(out, buf + at, n);
	out[M17_PKT_CHUNK] = last ? (uint8_t)(M17_PKT_EOF | (n << 2)) : (uint8_t)(k << 2);
	return !last;
}

uint16_t m17_sms_encode(const char *text, uint16_t max, uint8_t *out, uint16_t room)
{
	uint16_t n = 0;

	while (n < max && text[n] != '\0')
		n++;
	if ((uint32_t)n + 2u > room)
		return 0;
	out[0] = M17_PROTO_SMS;
	for (uint16_t i = 0; i < n; i++) {
		uint8_t c = (uint8_t)text[i];

		out[1 + i] = (c < 0x20u && c != '\t' && c != '\n') || c == 0x7Fu ? (uint8_t)' ' : c;
	}
	out[1 + n] = 0;
	return (uint16_t)(n + 2u);
}

bool m17_sms_decode(const uint8_t *data, uint16_t n, char *out, size_t outlen)
{
	size_t o = 0;

	if (outlen == 0)
		return false;
	out[0] = '\0';
	if (n == 0 || data[0] != M17_PROTO_SMS)
		return false;
	for (uint16_t i = 1; i < n && data[i] != 0 && o + 1 < outlen; i++) {
		uint8_t c = data[i];

		if (c >= 0x80u) {
			// One '?' for a UTF-8 sequence: its lead byte; the continuation bytes (10xxxxxx) are skipped
			if ((c & 0xC0u) == 0x80u)
				continue;
			c = '?';
		} else if (c == '\t' || c == '\n' || c == '\r') {
			c = ' ';
		} else if (c < 0x20u || c == 0x7Fu) {
			c = '?';
		}
		out[o++] = (char)c;
	}
	out[o] = '\0';
	return true;
}
