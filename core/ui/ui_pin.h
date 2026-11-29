// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
#ifndef UI_PIN_H
#define UI_PIN_H
#include <stdbool.h>
#include "ui_nav.h"

// Only the boot task reads the physical keypad. It starts radio and host tasks after the owner unlocks the radio.
void ui_pin_startup(void);
typedef enum {
	UI_PIN_CHANGE, UI_PIN_REMOVE, UI_PIN_PROGRAMMING_SETUP, UI_PIN_PROGRAMMING_ACCESS, UI_PIN_READ_SET, UI_PIN_READ_REMOVE,
} ui_pin_mode_t;
void ui_pin_menu(ui_pin_mode_t mode);
extern const ui_scr_def_t ui_pin_screen;
#endif
