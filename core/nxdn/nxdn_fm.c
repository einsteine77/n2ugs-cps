// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// W2WFP: NXDN 4800 bit/s as shaped 8 kHz PCM (nxdn_fm.h, docs/spec/w2wfp.md 14)
#include <string.h>
#include "nxdn_fm.h"
#include "../air/air_syms.h"

// Root raised cosine, roll-off 0.2, at 2400 symbols/s, sampled at 8 kHz: a sample n lies 0.3 n symbols in, so ten
// phases cover every sample. H[f][j] is the pulse of symbol k - 3 + j at k + f / 10, Q14 with the centre at 16384
// (tools: the table was computed with the closed-form RRC and rounded)
static const int16_t H[10][NXDN_FM_TAPS] = {
	{   -586,    724,   -816,  16384,   -816,    724,   -586,    425 },
	{   -799,   1227,  -2060,  16079,    834,     58,   -272,    296 },
	{   -898,   1537,  -2867,  15184,   2825,   -715,    118,    110 },
	{   -885,   1643,  -3242,  13760,   5059,  -1522,    546,   -117 },
	{   -774,   1560,  -3221,  11905,   7411,  -2272,    964,   -360 },
	{   -589,   1319,  -2870,   9742,   9742,  -2870,   1319,   -589 },
	{   -360,    964,  -2272,   7411,  11905,  -3221,   1560,   -774 },
	{   -117,    546,  -1522,   5059,  13760,  -3242,   1643,   -885 },
	{    110,    118,   -715,   2825,  15184,  -2867,   1537,   -898 },
	{    296,   -272,     58,    834,  16079,  -2060,   1227,   -799 },
};

void nxdn_fm_begin(nxdn_fm_t *m, const nxdn_vcall_t *v, uint8_t ran, uint8_t rf, uint8_t extra_heads,
		   const uint8_t *silence, int16_t amp, bool invert)
{
	memset(m, 0, sizeof *m);
	nxdn_call_tx_begin(&m->tx, v, ran, NXDN_DIR_INBOUND, false);
	m->tx.rf_ns = m->tx.rf_sf = rf;
	m->tx.extra_heads = extra_heads;
	m->silence = silence;
	m->amp = amp;
	m->invert = invert;
	m->lead = NXDN_FM_LEAD;
}

// The next symbol's level: the call's, then nothing (0) while the filter empties; false when all is out
static bool next_level(nxdn_fm_t *m, int8_t *lv)
{
	if (m->end_req && !m->ending) {
		m->ending = true;
		nxdn_call_tx_end(&m->tx, m->silence);
	}
	while (!nxdn_call_tx_done(&m->tx)) {
		uint16_t first, n = nxdn_call_tx_ready(&m->tx, &first);
		if (n) {
			*lv = air_sym_level(air_sym_get(nxdn_call_tx_syms(&m->tx), first));
			nxdn_call_tx_sent(&m->tx, 1);
			return true;
		}
		if (!nxdn_call_tx_voice(&m->tx, m->silence)) {
			// nothing ready and no voice wanted: a state with nothing to send (the end) moves on by itself
			if (!nxdn_call_tx_wants_voice(&m->tx) && nxdn_call_tx_ready(&m->tx, &first) == 0)
				break;
		}
	}
	if (m->flush >= NXDN_FM_TAPS)
		return false;
	m->flush++;
	*lv = 0;
	return true;
}

uint16_t nxdn_fm_samples(nxdn_fm_t *m, int16_t *out, uint16_t n)
{
	uint16_t i = 0;

	for (; i < n && m->lead; i++, m->lead--)
		out[i] = 0;
	for (; i < n && !m->done; i++) {
		uint32_t pos = m->n * 3u;		// tenths of a symbol
		uint32_t k = pos / 10u;			// the symbol the sample lies in
		uint8_t f = (uint8_t)(pos % 10u);
		// the taps reach symbol k + 4: take symbols up to there
		while (m->have < k + 5u) {
			int8_t lv;
			if (!next_level(m, &lv)) {
				m->done = true;
				break;
			}
			m->sym[m->have & 15u] = lv;
			m->have++;
		}
		if (m->done)
			break;
		int32_t acc = 0;
		for (uint8_t j = 0; j < NXDN_FM_TAPS; j++) {
			int32_t s = (int32_t)k - 3 + j;
			if (s >= 0)
				acc += (int32_t)m->sym[(uint32_t)s & 15u] * H[f][j];
		}
		// an outer symbol (3) at its centre (16384) gives amp
		int32_t v = (int32_t)((int64_t)acc * m->amp / (3 * 16384));
		if (m->invert)
			v = -v;
		out[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
		m->n++;
	}
	return i;
}
