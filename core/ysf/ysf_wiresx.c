// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 lyra XE1POC (github.com/donttellmeimcute, the nxdn-p25 fork, integration/current/ysf-wiresx*.patch)
// Copyright (c) 2026 N2UGS
// WIRES-X Data FR layout and command codes interoperate with YSFGateway
// (g4klx/YSFClients, YSFGateway/WiresX.cpp). N2UGS, cp35: the requests as commercial radios send them and the answers of
// hardware nodes, after the captures in RadioFoundry PR 999 (docs/spec/ysf.md 9, docs/spec/ysf-app.md 5, MIT)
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
	out[4] = YSF_WX_MODEL;
	// Then a field of ten: blank, or the room's five digits and five spaces. A gateway takes a request without the model
	// and the field; a hardware node doesn't answer it
	unsigned end = 15;

	if (command == YSF_WX_LINK)
		for (unsigned i = 10; i > 5; room /= 10)
			out[--i] = (uint8_t)('0' + room % 10);
	out[end] = WX_ETX;
	// YSFGateway looks for the last ETX: a sum equal to it hides the real one, so that serial is skipped
	if (checksum(out, end + 1) == WX_ETX)
		out[0]++;
	out[end + 1] = checksum(out, end + 1);
	return true;
}

void ysf_wx_radio_id(const uint8_t callsign[YSF_CALLSIGN_LEN], uint8_t out[YSF_WX_RADIO_ID])
{
	static const char digit[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
	uint32_t h = 2166136261u;	// FNV-1a, then a full avalanche

	for (unsigned i = 0; i < YSF_CALLSIGN_LEN; i++)
		h = (h ^ callsign[i]) * 16777619u;
	h = (h ^ h >> 16) * 0x85ebca6bu;
	h = (h ^ h >> 13) * 0xc2b2ae35u;
	h ^= h >> 16;
	for (unsigned i = YSF_WX_RADIO_ID; i-- > 0; h /= 36u)
		out[i] = (uint8_t)digit[h % 36u];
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
	// Two layouts: 0x51 (search) and 0x41 (connect, disconnect) have the node's fields from byte 5; a hardware node answers
	// 0x52 and 0x42, with 18 bytes (its position) before them
	bool search = data[2] == 0x51 || data[2] == 0x52;
	unsigned at = data[2] == 0x52 || data[2] == 0x42 ? 18 : 0;

	if (data[1] != 0x5d || data[3] != 0x5f || (!search && data[2] != 0x41 && data[2] != 0x42))
		return false;
	// The end is the last ETX followed by the sum of all before the sum: what pads the frames past it isn't always blank,
	// and the sum can itself equal ETX
	unsigned end = len - 2;
	while (end >= at + 36 && !(data[end] == WX_ETX && checksum(data, end + 1) == data[end + 1]))
		end--;
	if (end < at + 36)
		return false;
	data += at;
	end -= at;
	memset(reply, 0, sizeof(*reply));
	if (!read_id(data + 5, &reply->node_id))
		reply->node_id = 0;	// not every node's is five digits
	reply->command = search ? YSF_WX_DX : YSF_WX_LINK;
	// The state's second digit: 2 in no room; in one, 5 from a hardware node and 3 from a gateway
	if (data[35] == '3' || data[35] == '5')
		reply->status = YSF_WX_LINKED;
	else if (data[35] >= '0' && data[35] <= '2')
		reply->status = (uint8_t)(data[35] - '0');
	else	// a state not known: in a room when it names one
		reply->status = end >= 57 && read_id(data + 36, &reply->room) ? YSF_WX_LINKED : YSF_WX_UNLINKED;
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
	if (h->dt != YSF_DT_DATA_FR || h->bn || h->ft < 2 || h->ft > 7 || !h->fn ||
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
