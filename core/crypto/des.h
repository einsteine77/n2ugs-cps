// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
#ifndef RFOUNDRY_DES_H
#define RFOUNDRY_DES_H

#include <stddef.h>
#include <stdint.h>

#define DES_KEY_BYTES 8u
#define DES_BLOCK_BYTES 8u

// Single DES in full-block OFB mode (FIPS 46-3, SP 800-38A).
typedef struct {
	uint64_t key;			// the 56 effective key bits, in PC-1 order
	uint64_t feedback;		// the keystream block
	uint8_t pos;			// octets already consumed in the block
} des_ofb_t;

void des_ofb_init(des_ofb_t *o, const uint8_t key[DES_KEY_BYTES], const uint8_t iv[DES_BLOCK_BYTES]);
void des_ofb_xor(des_ofb_t *o, uint8_t *buf, size_t n);
void des_ofb_skip(des_ofb_t *o, size_t n);

#endif
