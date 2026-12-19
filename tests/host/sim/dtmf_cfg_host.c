// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// What core/dtmf/dtmf_cfg.c reads, for a test without the radio: no codeplug settings area, the settings in RAM
#include <stdint.h>
#include <string.h>
#include "settings/settings.h"

static settings_t st;
int codeplug_kv_get(uint16_t key, void *buf, uint16_t max);
uint32_t codeplug_serial(void);
uint32_t hal_millis(void);
int codeplug_kv_get(uint16_t key, void *buf, uint16_t max) { (void)key; (void)buf; (void)max; return -1; }
uint32_t codeplug_serial(void) { return 1; }
uint32_t hal_millis(void) { return 0; }
settings_t *settings_begin(void) { return &st; }
void settings_end(uint32_t now_ms) { (void)now_ms; }
