// SPDX-License-Identifier: LGPL-2.1-only
#ifndef CODEC2_FIXED_3200_H
#define CODEC2_FIXED_3200_H
#include "codec2_internal.h"
void codec2_fixed_3200_init(struct CODEC2 *c2);
void codec2_fixed_3200_encode(struct CODEC2 *c2, unsigned char *bits, short speech[]);
void codec2_fixed_3200_decode(struct CODEC2 *c2, short speech[], const unsigned char *bits);
#endif
