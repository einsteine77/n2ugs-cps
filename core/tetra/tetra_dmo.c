// SPDX-License-Identifier: GPL-3.0-or-later
// TETRA direct mode (tetra_dmo.h). Clauses are EN 300 396-3's
#include <stddef.h>
#include <string.h>
#include "tetra_dmo.h"

#define REP_HOLD	160u		// timeslots a repeater is taken to be there after it last showed
#define QUIET_SLOTS	288		// 4 s
#define ECHO_SLOTS	8u		// a repeater still sends what was said before the end
#define BLOCK1		(34u + 14u)	// a normal burst's blocks in its timeslot, and a synchronization burst's
#define BLOCK2		(34u + 252u)
#define SCH_S		(34u + 94u)

enum { COMM_DIRECT, COMM_REPEATER, COMM_GATEWAY, COMM_BOTH };
enum { DM_RESERVED = 0, DM_SETUP = 8, DM_SETUP_PRES = 9, DM_CONNECT_ACK = 12, DM_OCCUPIED = 13, DM_RELEASE = 14,
       DM_TX_CEASED = 15, DM_INFO = 21 };

typedef struct {
	const uint8_t *b;
	unsigned at, end;
} rd_t;

typedef struct {
	uint8_t comm, aie, dst_type, msg;
	uint32_t dst, src, mni;
} head_t;

static uint32_t rd(rd_t *r, unsigned n)
{
	uint32_t v = r->at + n <= r->end ? tetra_val(r->b, r->at, n) : 0;

	r->at += n;
	return v;
}

static unsigned tn(const tetra_dmo_t *m) { return m->idx % 4u + 1u; }
static unsigned fn(const tetra_dmo_t *m) { return m->idx / 4u + 1u; }

static void clear_call(tetra_dmo_t *m)
{
	m->in_call = m->talking = false;
	m->talker = 0;
}

void tetra_dmo_quiet(tetra_dmo_t *m)
{
	clear_call(m);
	m->coded = m->timed = false;
	m->repeater = 0xFFFF;
}

void tetra_dmo_init(tetra_dmo_t *m, tetra_slot_fn on_slot, void *ctx)
{
	memset(m, 0, sizeof *m);
	m->on_slot = on_slot;
	m->ctx = ctx;
	m->repeater = 0xFFFF;
	m->ceased = 0xFF;
	tetra_scramble(m->seq0, 216, 3);	// color code 0
}

// n bits of the timeslot from pos on, descrambled
static void bits(const tetra_burst_t *b, unsigned pos, unsigned n, const uint8_t *seq, unsigned from, uint8_t *out,
		 unsigned to)
{
	for (unsigned i = 0; i < n; i++)
		tetra_put(out, to + i, tetra_get(b->bits, pos + i) ^ tetra_get(seq, from + i));
}

static bool decode(tetra_dmo_t *m, const uint8_t *coded, unsigned n)
{
	bool ok = tetra_decode(coded, n, m->surv, m->pdu);

	if (ok)
		m->crc_good++;
	else
		m->crc_bad++;
	return ok;
}

// The scrambling of a call's bursts (8.2.4): the repeater or the network, and who talks
static void code(tetra_dmo_t *m, const head_t *h)
{
	uint32_t key = h->comm != COMM_DIRECT ? m->relay : h->mni;

	tetra_scramble(m->seq, 432, (((key & 0x3Fu) << 24 | h->src) << 2) | 3u);
	m->coded = true;
}

static bool addresses(rd_t *r, head_t *h, uint32_t src)
{
	unsigned src_type;

	h->dst_type = (uint8_t)rd(r, 2);
	h->dst = h->dst_type != 2 ? rd(r, 24) : 0;
	src_type = rd(r, 2);
	h->src = src_type != 2 ? rd(r, 24) : src;
	// The network's number: through a gateway only with a true address
	h->mni = h->comm <= COMM_REPEATER || h->dst_type == 0 || src_type == 0 ? rd(r, 24) : 0;
	h->msg = (uint8_t)rd(r, 5);
	return r->at <= r->end;
}

// DM-SETUP, DM-CONNECT-ACK, DM-OCCUPIED (tables 31 to 36)
static void circuit(tetra_dmo_t *m, const head_t *h, rd_t *r)
{
	bool enc = h->aie != 0, group = true;

	r->at += 11 + 4 + 4 + 2;		// timing, the circuit's type, priority
	if (h->aie == 0) {
		enc = rd(r, 1) != 0;
		group = rd(r, 1) != 0;
	}
	if (r->at > r->end || (!m->talking && m->master == h->src && m->ceased < ECHO_SLOTS && m->repeater < REP_HOLD))
		return;
	if (!m->in_call || m->dst != h->dst || !m->talking || m->talker != h->src)
		m->overs++;
	code(m, h);
	m->master = h->src;
	if (!m->in_call || m->dst != h->dst || h->aie == 0)
		m->group = group;
	m->in_call = m->talking = true;
	m->dst = h->dst;
	m->talker = h->src;
	m->enc = enc;
	m->mcc = (uint16_t)(h->mni >> 14);
	m->mnc = (uint16_t)(h->mni & 0x3FFFu);
}

static void message(tetra_dmo_t *m, const head_t *h, rd_t *r)
{
	switch (h->msg) {
	case DM_SETUP:
	case DM_CONNECT_ACK:
	case DM_OCCUPIED:
		circuit(m, h, r);
		break;
	case DM_SETUP_PRES:			// a private call that asks whether the other one is there
		if (!m->in_call || m->dst != h->dst)
			m->enc = h->aie != 0;
		m->in_call = true;
		m->group = false;
		m->dst = h->dst;
		break;
	case DM_TX_CEASED:
		if (m->talking)
			m->ceased = 0;
		m->talking = false;
		m->talker = 0;
		break;
	case DM_RELEASE:
		clear_call(m);
		break;
	case DM_RESERVED: {
		unsigned left;

		r->at += 1;
		left = rd(r, 6);
		m->talking = false;
		m->talker = 0;
		if (!left && fn(m) % 6 == 0) {
			clear_call(m);
		} else if (!m->in_call) {
			m->in_call = m->group = true;
			m->enc = false;
			m->dst = h->dst;
		}
		break;
	}
	case DM_INFO:				// who talks behind a gateway
		if (h->aie == 0 && rd(r, 3) == 0) {
			uint32_t ssi;

			r->at += 24;
			ssi = rd(r, 24);
			if (r->at <= r->end && m->talking && ssi && ssi != m->talker) {
				m->talker = ssi;
				m->overs++;
			}
		}
		break;
	default:
		break;
	}
}

static void set_time(tetra_dmo_t *m, unsigned slot, unsigned frame, bool slave)
{
	if (frame < 1 || frame > 18)
		return;
	m->idx = (uint8_t)(((frame - 1) * 4 + slot + (slave ? 3 : 0)) % 72);	// the slave link is 3 timeslots late
	m->timed = true;
}

// DMAC-SYNC and DPRES-SYNC (9.1, 9.3): SCH/S, then SCH/H
static void sync(tetra_dmo_t *m, const tetra_burst_t *b)
{
	uint8_t c[27], s[10];
	rd_t r = { s, 4, 60 };
	head_t h;
	unsigned type, slot, frame, frag;
	bool link, relayed, fill;

	bits(b, SCH_S, 120, m->seq0, 0, c, 0);
	if (!decode(m, c, 120))
		return;
	if (!(m->pdu[0] & 0x80u)) {		// the system code of a network
		m->networks++;
		return;
	}
	m->syncs++;
	memcpy(s, m->pdu, sizeof s);
	type = rd(&r, 2);
	h.comm = (uint8_t)rd(&r, 2);
	if (type == 1) {			// a repeater or gateway says it is there
		bool repeats;

		if (h.comm == COMM_DIRECT)
			return;
		repeats = h.comm != COMM_GATEWAY || tetra_get(s, 10);
		r.at = 20;
		link = rd(&r, 1) != 0;
		r.at += 4;
		slot = rd(&r, 2);
		frame = rd(&r, 5);
		set_time(m, slot, frame, repeats && !link);
		if (repeats)
			m->repeater = 0;
		return;
	}
	if (type != 0)
		return;
	link = rd(&r, 1) != 0;
	r.at += 3;				// made by a gateway, channel A or B
	slot = rd(&r, 2);
	frame = rd(&r, 5);
	h.aie = (uint8_t)rd(&r, 2);
	relayed = h.comm == COMM_REPEATER || h.comm == COMM_BOTH;

	bits(b, BLOCK2, 216, m->seq0, 0, c, 0);
	if (!decode(m, c, 216))
		return;
	set_time(m, slot, frame, relayed && !link);
	if (relayed)
		m->repeater = 0;
	r = (rd_t){ m->pdu, 0, 124 };
	m->comm = h.comm;
	m->relay = (uint16_t)rd(&r, 10);
	if (h.comm == COMM_DIRECT)
		m->relay = 0;
	fill = rd(&r, 1) != 0;
	frag = rd(&r, 1);
	r.at += 2;				// frames left of it
	if (h.aie == 1) {
		m->hidden++;
		return;
	}
	if (frag || !addresses(&r, &h, 0))	// only messages are longer than a burst
		return;
	r.end = tetra_no_fill(m->pdu, r.at, 124, fill);
	message(m, &h, &r);
}

// DMAC-DATA (9.2) in m->pdu, n bits. Returns whether the second half timeslot is signaling too
static bool data(tetra_dmo_t *m, unsigned n)
{
	rd_t r = { m->pdu, 0, n };
	unsigned type = rd(&r, 2);
	bool fill, half2, frag;
	head_t h;

	if (type == 3)				// DMAC-U-SIGNAL
		return rd(&r, 1) != 0;
	if (type != 0)
		return false;
	fill = rd(&r, 1) != 0;
	half2 = rd(&r, 1) != 0;
	frag = rd(&r, 1) != 0;
	if (rd(&r, 1))
		return half2;			// Null PDU
	r.at += 2;
	h.aie = (uint8_t)rd(&r, 2);
	h.comm = m->comm;
	if (h.aie == 1) {
		m->hidden++;
		return half2;
	}
	if (!frag && addresses(&r, &h, m->master)) {
		r.end = tetra_no_fill(m->pdu, r.at, n, fill);
		message(m, &h, &r);
	}
	return half2;
}

static void normal(tetra_dmo_t *m, const tetra_burst_t *b, bool repeated)
{
	uint8_t c[54];
	bool stolen = b->type == TETRA_BURST_HALVES;

	if (stolen) {
		bool half2 = !m->talking;

		bits(b, BLOCK1, 216, m->seq, 0, c, 0);
		if (decode(m, c, 216))
			half2 = data(m, 124);
		if (half2 || !m->talking) {
			bits(b, BLOCK2, 216, m->seq, 0, c, 0);
			if (decode(m, c, 216))
				data(m, 124);
			return;
		}
	}
	// Through a repeater a traffic timeslot comes twice in a frame: the second only if the first was missed
	if (m->talking && repeated && tn(m) == 4 && m->traffic_fn == fn(m))
		return;
	bits(b, BLOCK1, 216, m->seq, 0, c, 0);
	bits(b, BLOCK2, 216, m->seq, 216, c, 216);
	if (!m->talking) {
		if (decode(m, c, 432))
			data(m, 268);
		return;
	}
	m->traffic_fn = (uint8_t)fn(m);
	m->traffic++;
	if (m->on_slot)
		m->on_slot(m->ctx, 1, c, stolen);
}

void tetra_dmo_rx(tetra_dmo_t *m, const tetra_burst_t *b, int32_t slots)
{
	bool repeated;

	if (slots > QUIET_SLOTS || slots < 0)
		tetra_dmo_quiet(m);
	if (m->timed) {
		unsigned was = fn(m);

		m->idx = (uint8_t)((m->idx + (uint32_t)slots) % 72u);
		if (fn(m) != was && m->traffic_fn != fn(m))
			m->traffic_fn = 0;
		m->ceased = (uint8_t)(m->ceased + (uint32_t)slots < 0xFF ? m->ceased + slots : 0xFF);
		if (m->repeater < 0xFF00u)
			m->repeater = (uint16_t)(m->repeater + slots);
	}
	if (b->type == TETRA_BURST_SYNC) {
		sync(m, b);
		return;
	}
	// Normal bursts come in timeslot 1, and from a repeater in 4 (its own 1)
	repeated = m->repeater < REP_HOLD;
	if (m->timed && m->coded && (tn(m) == 1 || (tn(m) == 4 && repeated)))
		normal(m, b, repeated);
}
