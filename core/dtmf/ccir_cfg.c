// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// The five-tone selective call settings in the codeplug (ccir.h)
#include "dtmf/ccir.h"
#include "codeplug/codeplug.h"
#include "codeplug/codeplug_kv.h"

const ccir_cfg_t *ccir_cfg(void)
{
	static ccir_cfg_t cfg;
	static uint32_t serial;
	static uint8_t kv;
	static bool loaded;
	if (!loaded || serial != codeplug_serial() || kv != codeplug_kv_serial()) {
		uint8_t v[CCIR_REC_LEN];
		serial = codeplug_serial();
		kv = codeplug_kv_serial();
		ccir_cfg_parse(&cfg, v, codeplug_kv_get(CODEPLUG_KEY_FORK_SELCALL, v, sizeof(v)));
		loaded = true;
	}
	return &cfg;
}
