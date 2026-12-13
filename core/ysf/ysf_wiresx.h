// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 lyra XE1POC (github.com/donttellmeimcute, the nxdn-p25 fork, integration/current/ysf-wiresx*.patch)
// Copyright (c) 2026 N2UGS
#ifndef YSF_WIRESX_H
#define YSF_WIRESX_H

#include "ysf_rx.h"

enum { YSF_WX_UNIT = 20, YSF_WX_ID_MAX = 99999 };

typedef enum {
	YSF_WX_DX = 1, YSF_WX_LINK, YSF_WX_UNLINK,
} ysf_wx_command_t;

typedef enum {
	YSF_WX_OFFLINE, YSF_WX_BUSY, YSF_WX_UNLINKED, YSF_WX_LINKED,
} ysf_wx_status_t;

typedef struct {
	uint32_t node_id, room;
	char node[YSF_CALLSIGN_LEN + 1];
	char name[17];
	uint8_t command, status;
} ysf_wx_reply_t;

typedef struct {
	uint8_t data[260];  // One Data FR block, including padding.
	uint8_t next, count;
} ysf_wx_rx_t;

bool ysf_wx_request(uint8_t command, uint32_t room, uint8_t serial, uint8_t out[YSF_WX_UNIT]);
bool ysf_wx_rx_frame(ysf_wx_rx_t *rx, const ysf_rx_frame_t *f, ysf_wx_reply_t *reply);

#endif
