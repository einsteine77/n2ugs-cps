// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 EA1NK (the Reed-Muller (30,14) decoder by syndrome, and its test)
// TETRA trunked downlink (tetra_dl.h). Bits are kept packed, most significant first. Clauses are EN 300 392-2's
#include <stddef.h>
#include <string.h>
#include "tetra_dl.h"
#include "tetra_code.h"

#define BURST_BITS	510u
#define N_TRAIN		0x343A74u		// normal training sequence 1 (9.4.4.3.2)
#define P_TRAIN		0x1E90DEu		// ... 2: the burst carries two half-slot blocks
#define Y_TRAIN		0x30673A7067ull		// synchronization training sequence (9.4.4.3.4)
#define Y_END		252u			// bits from a burst's start to the end of its training sequence
#define N_END		266u
#define BSCH_EVERY	64u			// with the time known, one sync burst in this many is read again

enum { BURST_NONE, BURST_FULL, BURST_HALVES, BURST_SYNC };

static unsigned hist(const tetra_dl_t *m, uint32_t i) { return tetra_get(m->hist, i & (TETRA_HIST_BITS - 1u)); }

// Reed-Muller (30,14) (8.2.3.2). Its minimum distance is 8, so any three bit errors are corrected: the syndrome (the
// parity the 14 bits give, against the 16 received) is the sum of the check matrix's columns where the errors are, and
// up to three columns no other set of three gives. The rows of the generator's parity part, first parity bit on top
static const uint16_t rm_row[14] = { 0x9B60, 0x2DE0, 0xFC20, 0xE03C, 0x983A, 0x5436, 0x2C2E, 0xFFDF, 0x8339, 0x42B5,
				     0x21AD, 0x1273, 0x096B, 0x04E7 };

// Column c of the check matrix: an information bit's row, or a parity bit alone
static uint16_t rm_col(unsigned c) { return c < 14 ? rm_row[c] : (uint16_t)(0x8000u >> (c - 14)); }

// The column equal to t, other than a and b; 30 none
static unsigned rm_find(uint16_t t, unsigned a, unsigned b)
{
	unsigned c = 30;

	if (t && !(t & (t - 1u)))
		c = 14u + (unsigned)__builtin_clz(t) - 16u;
	for (unsigned i = 0; c == 30 && i < 14; i++)
		if (rm_row[i] == t)
			c = i;
	return c == a || c == b ? 30 : c;
}

uint16_t tetra_dl_rm3014(uint32_t w)
{
	uint16_t info = 0, par = 0, syn;
	unsigned e[3] = { 30, 30, 30 };

	// w: bit i is the i-th received
	for (unsigned i = 0; i < 14; i++)
		info = (uint16_t)((info << 1) | ((w >> i) & 1u));
	for (unsigned j = 0; j < 16; j++)
		par = (uint16_t)((par << 1) | ((w >> (14 + j)) & 1u));
	syn = par;
	for (unsigned i = 0; i < 14; i++)
		if (info & (0x2000u >> i))
			syn ^= rm_row[i];
	if (!syn)
		return info;
	e[0] = rm_find(syn, 30, 30);
	for (unsigned a = 0; e[0] == 30 && a < 30; a++) {
		unsigned b = rm_find((uint16_t)(syn ^ rm_col(a)), a, 30);

		if (b != 30) {
			e[0] = a;
			e[1] = b;
		}
	}
	for (unsigned a = 0; e[0] == 30 && a < 30; a++)
		for (unsigned b = a + 1; e[0] == 30 && b < 30; b++) {
			unsigned c = rm_find((uint16_t)(syn ^ rm_col(a) ^ rm_col(b)), a, b);

			if (c != 30) {
				e[0] = a;
				e[1] = b;
				e[2] = c;
			}
		}
	// Four errors or more: the bits as received
	for (unsigned k = 0; k < 3; k++)
		if (e[k] < 14)
			info ^= (uint16_t)(0x2000u >> e[k]);
	return info;
}

uint32_t tetra_dl_hz(const tetra_dl_t *m, uint16_t carrier, uint8_t band, uint8_t offset)
{
	static const int16_t off[4] = { 0, 6250, -6250, 12500 };

	if (!band) {
		band = m->band;
		offset = m->offset;
	}
	if (band < 1 || band > 9)
		return 0;
	return (uint32_t)((int32_t)(band * 100000000u + carrier * 25000u) + off[offset & 3u]);
}

// D-NWRK-BROADCAST (18.4.1.4.1): the neighbor cells
static void nwrk_broadcast(tetra_dl_t *m, const uint8_t *b, unsigned q, unsigned end)
{
	static const uint8_t width[10] = { 10, 10, 14, 14, 3, 4, 16, 12, 5, 6 };	// 18.5.17's optional elements
	tetra_nb_t nb[TETRA_NB_MAX];
	unsigned n = 0, resel;

	memset(nb, 0, sizeof nb);
	if (q + 19 > end)
		return;
	resel = tetra_val(b, q, 16);
	q += 18;
	if (tetra_get(b, q++)) {
		q += q < end && tetra_get(b, q) ? 49 : 1;		// network time
		if (q + 4 <= end && tetra_get(b, q)) {
			n = tetra_val(b, q + 1, 3);
			q += 4;
			for (unsigned i = 0; i < n; i++) {
				if (q + 23 > end)
					return;
				nb[i].cell_id = (uint8_t)tetra_val(b, q, 5);
				nb[i].carrier = (uint16_t)tetra_val(b, q + 10, 12);
				q += 22;
				if (!tetra_get(b, q++))
					continue;
				for (unsigned k = 0; k < 10; k++) {
					if (q >= end)
						return;
					if (!tetra_get(b, q++))
						continue;
					if (q + width[k] > end)
						return;
					if (k == 0) {
						nb[i].band = (uint8_t)tetra_val(b, q, 4);
						nb[i].offset = (uint8_t)tetra_val(b, q + 4, 2);
					} else if (k == 3) {
						nb[i].la = (uint16_t)tetra_val(b, q, 14);
					}
					q += width[k];
				}
			}
		}
	}
	memcpy(m->nb, nb, sizeof nb);
	m->nb_n = (uint8_t)n;
	m->resel = (uint16_t)resel;
}

// The party that talks: presence bit, type, address
static uint32_t party(const uint8_t *b, unsigned q, unsigned end)
{
	if (q + 27 > end || !tetra_get(b, q) || tetra_val(b, q + 1, 2) == 0)
		return 0;
	return tetra_val(b, q + 3, 24);
}

// A clear TM-SDU: LLC basic link (21.2) -> MLE (18.5) -> CMCE (14.7)
static void sdu(tetra_dl_t *m, tetra_res_t *r, const uint8_t *b, unsigned q, unsigned end)
{
	unsigned llc, pd;

	if (q + 4 > end)
		return;
	llc = tetra_val(b, q, 4);
	q += 4;
	if (llc > 6 || llc == 3)
		return;					// not the basic link's data
	q += (llc & 3u) == 0 ? 2 : (llc & 3u) == 1 ? 1 : 0;	// N(R), N(S)
	if (llc >= 4) {					// with a frame check sequence
		if (end < q + 32)
			return;
		end -= 32;
	}
	if (q + 6 > end)
		return;
	pd = tetra_val(b, q, 3);
	if (pd == 5 && tetra_val(b, q + 3, 3) == 2)
		nwrk_broadcast(m, b, q + 6, end);
	if (pd != 2 || q + 8 > end)
		return;
	r->pdu = (uint8_t)tetra_val(b, q + 3, 5);
	q += 8;
	if (r->pdu == TETRA_D_SETUP) {
		if (q + 40 > end)
			return;
		r->call_id = (uint16_t)tetra_val(b, q, 14);
		r->service = (uint8_t)tetra_val(b, q + 20, 8);
		q += 35;
		if (!tetra_get(b, q++))
			return;
		q += q < end && tetra_get(b, q) ? 7 : 1;	// notification indicator
		q += q < end && tetra_get(b, q) ? 25 : 1;	// temporary address
		r->party = party(b, q, end);
	} else if (r->pdu == TETRA_D_TX_GRANTED) {
		if (q + 20 > end)
			return;
		r->call_id = (uint16_t)tetra_val(b, q, 14);
		q += 19;
		if (!tetra_get(b, q++))
			return;
		q += q < end && tetra_get(b, q) ? 7 : 1;
		r->party = party(b, q, end);
	} else if (r->pdu == TETRA_D_CONNECT || r->pdu == TETRA_D_TX_CEASED || r->pdu == TETRA_D_RELEASE) {
		if (q + 14 <= end)
			r->call_id = (uint16_t)tetra_val(b, q, 14);
	}
}

static void frag_add(tetra_dl_t *m, unsigned from, unsigned to)
{
	for (; from < to; from++) {
		if (m->frag_len >= sizeof m->frag * 8) {
			m->frag_on = false;
			return;
		}
		tetra_put(m->frag, m->frag_len++, tetra_get(m->bits, from));
	}
}

static void tell(tetra_dl_t *m, const tetra_res_t *r)
{
	m->resources++;
	if (m->on_res)
		m->on_res(m->res_ctx, r);
}

// MAC-RESOURCE at bit p. Returns where the next PDU starts, 0 nothing more to read
static unsigned resource(tetra_dl_t *m, unsigned p, unsigned nbits)
{
	const uint8_t *b = m->bits;
	bool fill = tetra_get(b, p + 2);
	unsigned li = tetra_val(b, p + 7, 6), at = tetra_val(b, p + 13, 3), q = p + 16, end;
	tetra_res_t r = { .pdu = TETRA_PDU_NONE };
	bool clear;

	if (!at)
		return 0;				// Null PDU
	if (li >= 62) {
		end = nbits;				// 62 the second half slot is stolen too, 63 a first fragment
		if (li == 62)
			m->second_stolen = true;
	} else if (!li || li > 58) {
		return 0;
	} else {
		end = p + li * 8 < nbits ? p + li * 8 : nbits;
	}
	r.addr_type = (uint8_t)at;
	r.enc = (uint8_t)tetra_val(b, p + 4, 2);
	r.tn = m->pend_tn;
	// The address fits whatever the length says: 16 + 24 + 10 bits at most, and the element bits after it
	if (q + 37 > nbits)
		return 0;
	if (at != 2) {
		r.ssi = tetra_val(b, q, 24);
		q += 24;
	}
	if (at == 2 || at == 5 || at == 7)
		q += 10;				// event label
	if (at == 6) {
		r.usage_marker = (uint8_t)tetra_val(b, q, 6);
		q += 6;
	}
	if (q + 3 > end)
		return 0;
	if (tetra_get(b, q++))
		q += 4;					// power control
	if (q < end && tetra_get(b, q++))
		q += 8;					// slot granting
	clear = r.enc == 0;
	if (q < end && tetra_get(b, q++)) {
		r.alloc = clear && q + 22 <= end;
		if (r.alloc) {				// channel allocation (21.5.2)
			unsigned up_down = tetra_val(b, q + 6, 2);

			r.timeslots = (uint8_t)tetra_val(b, q + 2, 4);
			r.carrier = (uint16_t)tetra_val(b, q + 10, 12);
			q += 22;
			if (q < end && tetra_get(b, q))
				q += 10;		// extended carrier numbering
			q++;
			if (q + 2 <= end && tetra_val(b, q, 2) == 0)
				q += 2;			// frame 18's monitoring pattern
			q += 2;
			if (!up_down)
				clear = false;		// an augmented one is not followed
		} else {
			clear = false;
		}
	}
	if (li == 63) {
		m->frag_on = clear;
		m->frag_len = 0;
		m->frag_tn = m->pend_tn;
		m->frag_res = r;
		if (clear)
			frag_add(m, q, tetra_no_fill(b, q, end, fill));
	} else if (clear) {
		sdu(m, &r, b, q, tetra_no_fill(b, q, end, fill));
	}
	tell(m, &r);
	return li >= 62 ? 0 : end;
}

// MAC-FRAG and MAC-END (21.4.3.2, 21.4.3.3)
static unsigned fragment(tetra_dl_t *m, unsigned p, unsigned nbits)
{
	const uint8_t *b = m->bits;
	bool fill = tetra_get(b, p + 3), ours = m->frag_on && m->frag_tn == m->pend_tn;
	unsigned li, end, q = p + 11;

	if (!tetra_get(b, p + 2)) {
		if (ours)
			frag_add(m, p + 4, tetra_no_fill(b, p + 4, nbits, fill));
		return 0;
	}
	li = tetra_val(b, p + 5, 6);
	if (!li || li > 58)
		return 0;
	end = p + li * 8 < nbits ? p + li * 8 : nbits;
	if (tetra_get(b, q++))
		q += 8;					// slot granting
	if (q < end && tetra_get(b, q++))
		ours = false;				// a channel allocation here is not followed
	if (ours && q <= end) {
		frag_add(m, q, tetra_no_fill(b, q, end, fill));
		if (m->frag_on) {
			tetra_res_t r = m->frag_res;

			sdu(m, &r, m->frag, 0, m->frag_len);
			if (r.pdu != TETRA_PDU_NONE)
				tell(m, &r);
		}
	}
	m->frag_on = false;
	return end;
}

// SYSINFO (21.4.4.1), with the D-MLE-SYSINFO behind it
static void sysinfo(tetra_dl_t *m, unsigned p)
{
	const uint8_t *b = m->bits;
	uint8_t band = (uint8_t)tetra_val(b, p + 16, 4);

	if (band >= 1 && band <= 9) {
		m->band = band;
		m->offset = (uint8_t)tetra_val(b, p + 20, 2);
		m->main_hz = tetra_dl_hz(m, (uint16_t)tetra_val(b, p + 4, 12), band, m->offset);
	}
	m->la = (uint16_t)tetra_val(b, p + 82, 14);
	m->services = (uint16_t)tetra_val(b, p + 112, 12);
	m->sysinfo = true;
}

// A signaling block: SCH/F (n 432) or SCH/HD, BNCH, STCH (216) at bits a and b of the history
static void block(tetra_dl_t *m, uint32_t a, uint32_t b, unsigned n)
{
	uint8_t c[54];
	unsigned nbits = n * 2 / 3 - 20, p = 0;

	m->second_stolen = false;
	for (unsigned i = 0; i < n; i++)
		tetra_put(c, i, hist(m, i < 216 ? a + i : b + i - 216) ^ tetra_get(m->seq, i));
	if (!tetra_decode(c, n, m->surv, m->bits)) {
		m->crc_bad++;
		return;
	}
	m->crc_good++;
	while (p + 16 <= nbits) {
		unsigned type = tetra_val(m->bits, p, 2);

		if (type == 2 && !p && nbits == 124 && tetra_val(m->bits, 2, 2) == 0)
			sysinfo(m, 0);
		p = type == 0 ? resource(m, p, nbits) : type == 1 ? fragment(m, p, nbits) : 0;
		if (!p)
			return;				// nothing follows
	}
}

// The synchronization burst's BSCH (21.4.4.2): time and scrambling code
static void bsch(tetra_dl_t *m, uint32_t start)
{
	uint8_t seq[15], d[10];
	uint32_t fn, mn;

	tetra_scramble(seq, 120, 3);
	for (unsigned i = 0; i < 120; i++)
		tetra_put(seq, i, hist(m, start + 94 + i) ^ tetra_get(seq, i));
	if (!tetra_decode(seq, 120, m->surv, d))
		return;
	fn = tetra_val(d, 12, 5);
	mn = tetra_val(d, 17, 6);
	if (fn < 1 || fn > 18 || mn < 1 || mn > 60)
		return;
	// This burst's time; the one being received now, if its training is already in, is counted on from it
	m->tn = (uint8_t)(tetra_val(d, 10, 2) + 1);
	m->fn = (uint8_t)fn;
	m->mn = (uint8_t)mn;
	m->time_ok = true;
	m->bsch++;
	m->cc = (uint8_t)tetra_val(d, 4, 6);
	m->mcc = (uint16_t)tetra_val(d, 31, 10);
	m->mnc = (uint16_t)tetra_val(d, 41, 14);
	// 8.2.5.2: the code is the 30-bit extended color code and two ones
	tetra_scramble(m->seq, 432, ((((uint32_t)m->mcc << 20) | ((uint32_t)m->mnc << 6) | m->cc) << 2) | 3u);
	m->valid = true;
}

static void traffic(tetra_dl_t *m, uint32_t s, uint8_t um, bool stolen)
{
	uint8_t slot[54];

	m->traffic++;
	if (!m->on_slot)
		return;
	for (unsigned i = 0; i < 432; i++)
		tetra_put(slot, i, hist(m, i < 216 ? s + 14 + i : s + 282 + i - 216));
	for (unsigned i = 0; i < sizeof slot; i++)
		slot[i] ^= m->seq[i];
	m->on_slot(m->res_ctx, um, slot, stolen);
}

static void burst(tetra_dl_t *m)
{
	uint32_t s = m->pending, w = 0;
	unsigned aach, f1;
	bool control;

	if (m->pend_type == BURST_SYNC) {
		if (!m->time_ok || (m->sb_count++ % BSCH_EVERY) == 0)
			bsch(m, s);
		return;
	}
	if (!m->valid)
		return;
	for (unsigned i = 0; i < 30; i++)	// the broadcast block, around the training sequence
		w |= (uint32_t)(hist(m, i < 14 ? s + 230 + i : s + 252 + i) ^ tetra_get(m->seq, i)) << i;
	aach = tetra_dl_rm3014(w);
	f1 = (aach >> 6) & 0x3Fu;
	control = m->pend_fn == 18 || (aach >> 12) == 0 || f1 < 4;	// frame 18 is control whatever it says
	if (m->pend_tn && m->pend_fn != 18)
		m->slot[m->pend_tn - 1] = (uint8_t)((aach >> 12) == 0 ? 2 : f1);
	if (!control)
		m->um_seen[f1 >> 5] |= 1u << (f1 & 31u);
	if (control && m->pend_type == BURST_FULL) {
		block(m, s + 14, s + 282, 432);
	} else if (control) {
		block(m, s + 14, 0, 216);
		block(m, s + 282, 0, 216);
	} else if (m->pend_type == BURST_HALVES) {	// a stolen half slot, and maybe the other one
		block(m, s + 14, 0, 216);
		if (m->second_stolen)
			block(m, s + 282, 0, 216);
		else
			traffic(m, s, (uint8_t)f1, true);
	} else {
		traffic(m, s, (uint8_t)f1, false);
	}
}

static void next_slot(tetra_dl_t *m)
{
	if (!m->time_ok || ++m->tn <= 4)
		return;
	m->tn = 1;
	if (++m->fn <= 18)
		return;
	m->fn = 1;
	if (++m->mn > 60)
		m->mn = 1;
}

static void rx_bit(tetra_dl_t *m, unsigned bit)
{
	uint32_t t22, end = 0;
	unsigned en, ep, ey;
	bool at_y, at_n;
	uint8_t type = BURST_NONE;

	tetra_put(m->hist, m->w & (TETRA_HIST_BITS - 1u), bit);
	m->w++;
	m->since++;
	m->sr = (m->sr << 1) | bit;
	t22 = (uint32_t)m->sr & 0x3FFFFFu;
	en = tetra_pop32(t22 ^ N_TRAIN);
	ep = tetra_pop32(t22 ^ P_TRAIN);
	ey = tetra_pop32((uint32_t)(m->sr ^ Y_TRAIN)) + tetra_pop32((uint32_t)((m->sr ^ Y_TRAIN) >> 32) & 0x3Fu);
	// since: bits since the last burst's start. A few errors are taken where a training sequence is due, hardly any
	// elsewhere (a sample lost moves the cadence)
	at_y = m->synced && m->since == BURST_BITS + Y_END;
	at_n = m->synced && m->since == BURST_BITS + N_END;
	if (ey <= (at_y ? 5u : 2u)) {
		type = BURST_SYNC;
		end = Y_END;
	} else if (en <= (at_n ? 3u : 1u)) {
		type = BURST_FULL;
		end = N_END;
	} else if (ep <= (at_n ? 3u : 1u)) {
		type = BURST_HALVES;
		end = N_END;
	}
	if (type != BURST_NONE) {
		m->synced = true;
		m->missed = 0;
		m->since = end;
		m->bursts++;
		next_slot(m);
		m->pending = m->w - end;
		m->pend_type = type;
		m->have_pend = true;
		m->pend_tn = m->time_ok ? m->tn : 0;
		m->pend_fn = m->time_ok ? m->fn : 0;
	} else if (m->synced && m->since > BURST_BITS + N_END + 2) {
		m->since -= BURST_BITS;		// not seen: the cadence holds for a few
		next_slot(m);
		if (++m->missed > 2) {
			m->synced = false;
			m->time_ok = false;
			memset(m->slot, 0xFF, sizeof m->slot);
		}
	}
	if (m->have_pend && m->w - m->pending >= BURST_BITS) {
		m->have_pend = false;
		burst(m);
	}
}

void tetra_dl_rx(tetra_dl_t *m, uint8_t dibit)
{
	rx_bit(m, (dibit >> 1) & 1u);
	rx_bit(m, dibit & 1u);
}

void tetra_dl_init(tetra_dl_t *m, tetra_res_fn fn, void *ctx)
{
	memset(m, 0, sizeof *m);
	memset(m->slot, 0xFF, sizeof m->slot);
	m->on_res = fn;
	m->res_ctx = ctx;
}

void tetra_dl_retune(tetra_dl_t *m, bool same_cell)
{
	if (!same_cell) {
		tetra_slot_fn on_slot = m->on_slot;

		tetra_dl_init(m, m->on_res, m->res_ctx);
		m->on_slot = on_slot;
		return;
	}
	m->synced = m->have_pend = m->time_ok = m->frag_on = false;
	m->missed = m->sb_count = 0;
	memset(m->slot, 0xFF, sizeof m->slot);
}
