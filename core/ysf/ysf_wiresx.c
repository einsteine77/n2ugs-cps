// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 lyra XE1POC (github.com/donttellmeimcute, the nxdn-p25 fork, integration/current/ysf-wiresx*.patch)
// Copyright (c) 2026 N2UGS
// WIRES-X Data FR layout and command codes interoperate with YSFGateway
// (g4klx/YSFClients, YSFGateway/WiresX.cpp).
#include <string.h>
#include "ysf_wiresx.h"

#define WX_ETX 0x03u

static uint8_t checksum(const uint8_t *data, unsigned len)
{
	uint8_t sum = 0;

	for (unsigned i = 0; i < len; i++)
		sum += data[i];
	return sum;
}

bool ysf_wx_request(uint8_t command, uint32_t room, uint8_t serial, uint8_t out[YSF_WX_UNIT])
{
	static const uint8_t codes[] = { [YSF_WX_DX] = 0x71, [YSF_WX_LINK] = 0x23, [YSF_WX_UNLINK] = 0x2a };

	if (command < YSF_WX_DX || command > YSF_WX_UNLINK ||
	    (command == YSF_WX_LINK && room > YSF_WX_ID_MAX))
		return false;
	memset(out, ' ', YSF_WX_UNIT);
	out[0] = serial;
	out[1] = 0x5d;
	out[2] = codes[command];
	out[3] = 0x5f;
	unsigned end = 4;

	if (command == YSF_WX_LINK) {
		for (unsigned i = 10; i > 5; room /= 10)
			out[--i] = (uint8_t)('0' + room % 10);
		end = 10;
	}
	out[end] = WX_ETX;
	out[end + 1] = checksum(out, end + 1);
	return true;
}

static bool read_id(const uint8_t *in, uint32_t *out)
{
	uint32_t id = 0;

	for (unsigned i = 0; i < 5; i++) {
		if (in[i] < '0' || in[i] > '9')
			return false;
		id = id * 10 + (uint32_t)(in[i] - '0');
	}
	*out = id;
	return true;
}

static void read_text(char *out, const uint8_t *in, unsigned len)
{
	while (len && in[len - 1] == ' ')
		len--;
	for (unsigned i = 0; i < len; i++)
		out[i] = in[i] >= ' ' && in[i] <= '~' ? (char)in[i] : '?';
	out[len] = '\0';
}

static bool read_reply(const uint8_t *data, unsigned len, ysf_wx_reply_t *reply)
{
	// Unused bytes after the checksum can be zero or spaces. Search every
	// candidate in bounds since the checksum itself can equal ETX.
	unsigned end = len - 2;
	for (; end >= 36; end--) {
		if (data[end] == WX_ETX && checksum(data, end + 1) == data[end + 1])
			break;
		if (data[end + 1] != ' ' && data[end + 1] != 0 && data[end] != WX_ETX)
			return false;
	}
	if (end < 36 || data[1] != 0x5d || data[3] != 0x5f || data[4] != 0x26 ||
	    (data[2] != 0x51 && data[2] != 0x41) || data[35] < '0' || data[35] > '3')
		return false;
	memset(reply, 0, sizeof(*reply));
	if (!read_id(data + 5, &reply->node_id))
		return false;
	reply->command = data[2] == 0x51 ? YSF_WX_DX : YSF_WX_LINK;
	reply->status = (uint8_t)(data[35] - '0');
	if (reply->status == YSF_WX_LINKED) {
		if (end < 57 || !read_id(data + 36, &reply->room))
			return false;
		read_text(reply->name, data + 41, sizeof(reply->name) - 1);
	}
	read_text(reply->node, data + 10, sizeof(reply->node) - 1);
	return true;
}

bool ysf_wx_rx_frame(ysf_wx_rx_t *rx, const ysf_rx_frame_t *f, ysf_wx_reply_t *reply)
{
	if (f == NULL || f->fich.fi != YSF_FI_COMMUNICATION) {
		rx->next = 0;
		return false;
	}
	const ysf_fich *h = &f->fich;
	if (h->dt != YSF_DT_DATA_FR || h->bn || h->bt || h->ft < 2 || h->ft > 7 || !h->fn ||
	    h->fn > h->ft || f->dch_len != YSF_WX_UNIT) {
		rx->next = 0;
		return false;
	}
	if (h->fn == 1) {
		rx->count = h->ft;
		rx->next = 2;
		memcpy(rx->data, f->dch2, YSF_WX_UNIT);
		return false;
	}
	if (h->fn != rx->next || h->ft != rx->count) {
		rx->next = 0;
		return false;
	}
	unsigned at = (2u * h->fn - 3u) * YSF_WX_UNIT;
	memcpy(rx->data + at, f->dch, YSF_WX_UNIT);
	memcpy(rx->data + at + YSF_WX_UNIT, f->dch2, YSF_WX_UNIT);
	rx->next++;
	if (h->fn != h->ft)
		return false;
	rx->next = 0;
	return read_reply(rx->data, at + 2 * YSF_WX_UNIT, reply);
}
