// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
#ifndef SETTINGS_PIN_H
#define SETTINGS_PIN_H
#include <stdbool.h>
#include <stdint.h>

#define SETTINGS_PIN_DIGITS 6u
#define SETTINGS_PIN_LIMIT 1000000u

bool settings_pin_enabled(void);
bool settings_pin_matches(uint32_t pin);
uint8_t settings_startup_digits(void);
void settings_pin_set(uint32_t pin, uint32_t salt, uint8_t digits);
bool settings_read_pin_enabled(void);
void settings_read_pin_set(uint32_t pin, uint32_t salt);
void settings_read_pin_clear(void);
bool settings_read_pin_matches(uint32_t pin);
bool settings_read_pin_available(void);
bool settings_read_pin_authorize(const uint8_t ascii[6], uint32_t now);
void settings_pin_clear(void);
bool settings_pin_can_store(void);

void settings_pin_boot(void);
// Close programming temporarily while a user types a PIN, even in an authorized host session.
void settings_pin_prompt(bool on);
bool settings_programming_protected(void);
bool settings_programming_allowed(void);
void settings_programming_protect(bool on);
void settings_programming_grant(bool on);
#endif
