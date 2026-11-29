/* SPDX-License-Identifier: GPL-3.0-or-later */
/* MDC-1200 signaling on an analog FM channel: the data burst a radio sends to
 * identify itself (PTT ID). 1200 bit/s, one tone per bit: 1200 Hz (one cycle)
 * when the bit equals the one before it, 1800 Hz (a cycle and a half) when it
 * differs. A burst is a preamble of alternating bits, a 40-bit sync word and
 * 112 coded bits: op, argument, the 16-bit unit ID and a CRC, with their
 * rate 1/2 convolutional parity, interleaved. This side builds the tone
 * sequence of a burst; the board's modulator (hal_afsk.h) sends it. Plain C,
 * no RTOS, no board. */
#ifndef MDC1200_H
#define MDC1200_H
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define MDC1200_BAUD     1200u
#define MDC1200_MARK_HZ  1200u  /* tone bit 1: the bit repeats */
#define MDC1200_SPACE_HZ 1800u  /* tone bit 0: the bit changes */

/* PTT ID: op 0x01, argument 0x80 at the start of a transmission, 0x00 at its end */
#define MDC1200_OP_PTT_ID    0x01u
#define MDC1200_ARG_PTT_PRE  0x80u
#define MDC1200_ARG_PTT_POST 0x00u

#define MDC1200_PREAMBLE_BYTES 7u
#define MDC1200_SYNC_BYTES     5u
#define MDC1200_DATA_BYTES     14u  /* 7 bytes and their parity */
#define MDC1200_BURST_BYTES    (MDC1200_PREAMBLE_BYTES + MDC1200_SYNC_BYTES + MDC1200_DATA_BYTES)
#define MDC1200_BURST_BITS     (8u * MDC1200_BURST_BYTES)  /* 208 bits: 173 ms on air */

/* The CRC over op, argument and unit ID (CRC-16/CCITT bit-reversed, start 0, inverted) */
uint16_t mdc1200_crc(const uint8_t *p, size_t n);

/* The burst as it goes on air, before the tones: preamble, sync, coded data; sent high bit first */
void mdc1200_frame(uint8_t op, uint8_t arg, uint16_t unit, uint8_t frame[MDC1200_BURST_BYTES]);

/* The burst as a tone sequence for hal_afsk_t.tx_start: one bit per symbol, low bit first in each byte,
 * 1 = MDC1200_MARK_HZ. Returns the number of symbols (MDC1200_BURST_BITS) */
uint16_t mdc1200_tones(uint8_t op, uint8_t arg, uint16_t unit, uint8_t tones[MDC1200_BURST_BYTES]);

/* --- Receive: a burst out of FM receive audio ---
 *
 * The tones are phase continuous and a bit lasts a whole cycle of 1200 Hz or a cycle and a half of 1800 Hz, so the
 * wave ends each bit rising or falling as the bit is 1 or 0: the decoder reads that, one bit at a time, by
 * correlating the bit's samples with both tones ending at the bit's end and taking the sign of the stronger. It does
 * so at MDC1200_DEC_PHASES bit timings side by side (no clock recovery: the preamble is one steady tone), looks for
 * the sync word in each (as sent or inverted: audio paths differ), then takes 112 bits, undoes the interleave,
 * corrects errors with the parity bits and checks the CRC. 8 kHz samples only; integer; no RTOS, no board. */

#define MDC1200_DEC_RATE   8000u
#define MDC1200_DEC_PHASES 6u
#define MDC1200_DEC_TAPS   7u   /* samples of one bit */

typedef struct {
    uint8_t op, arg;
    uint16_t unit;
} mdc1200_packet_t;

typedef struct {
    uint32_t sync_lo;       /* the last 40 bits, newest in bit 0 */
    uint8_t sync_hi;
    uint8_t invert;         /* the burst's bits arrive inverted */
    uint8_t count;          /* 0: looking for the sync word; else data bits taken so far, plus one */
    uint8_t bits[MDC1200_DATA_BYTES];   /* as sent, high bit first */
} mdc1200_dec_phase_t;

typedef struct {
    int16_t hist[8];        /* the last samples, high passed */
    uint8_t pos;
    int16_t hp_x;           /* the input high pass: hum and sub-audio tones out */
    int32_t hp_y;
    uint32_t clock;         /* bit clock, 2^32 = one bit */
    uint32_t bursts, bad;   /* bursts decoded; sync words found whose data failed the CRC */
    mdc1200_dec_phase_t phase[MDC1200_DEC_PHASES];
} mdc1200_dec_t;

void mdc1200_dec_init(mdc1200_dec_t *d);
/* n samples of receive audio. Returns how many bursts were decoded in them (0 or 1 unless n covers more than a
 * burst); *out is the last one */
unsigned mdc1200_dec(mdc1200_dec_t *d, const int16_t *s, size_t n, mdc1200_packet_t *out);
/* Whether a burst's data is coming in after the samples given so far: from its sync word to its end (GPL fork,
 * N2UGS: the speaker is muted for it, so a burst is heard as its preamble and sync word, a short chirp) */
bool mdc1200_dec_busy(const mdc1200_dec_t *d);

#endif
