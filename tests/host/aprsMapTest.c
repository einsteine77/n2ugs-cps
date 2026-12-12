// SPDX-License-Identifier: MIT
// Copyright (c) 2026 N2UGS
// The APRS Map's reader (core/aprs/aprs_map.c) on a map the CPS built (data/aprsmap_town.n2map: the synthetic town of
// the CPS's tools/check_aprsmap.mjs): its header, its checksum a part at a time, every level's segments as many as
// the CPS's own reader finds, a rectangle's cells only, a changed byte and a short read refused
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "aprs/aprs_map.h"

static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static uint8_t map[APRS_MAP_MAX];
static long map_len;

static bool rd(uint32_t off, void *buf, uint32_t len)
{
	if ((long)off + (long)len > map_len)
		return false;
	memcpy(buf, map + off, len);
	return true;
}

typedef struct { long segs; int32_t minx, miny, maxx, maxy; } count_t;
static void seg(void *ctx, uint8_t cls, int32_t ax, int32_t ay, int32_t bx, int32_t by)
{
	count_t *c = ctx;
	(void)cls;
	c->segs++;
	int32_t v[4] = { ax, bx, ay, by };
	for (int i = 0; i < 2; i++) {
		if (v[i] < c->minx) c->minx = v[i];
		if (v[i] > c->maxx) c->maxx = v[i];
		if (v[2 + i] < c->miny) c->miny = v[2 + i];
		if (v[2 + i] > c->maxy) c->maxy = v[2 + i];
	}
}

int main(void)
{
	FILE *f = fopen("data/aprsmap_town.n2map", "rb");
	if (f == NULL) {
		printf("FAIL no data/aprsmap_town.n2map\n");
		return 1;
	}
	map_len = (long)fread(map, 1, sizeof map, f);
	fclose(f);
	aprs_map_t m;
	CHECK(aprs_map_open(&m, rd));
	CHECK(strcmp(m.name, "Test Town") == 0 && m.levels == 3 && m.size == (uint32_t)map_len);
	CHECK(m.width > 11900 && m.width < 12100 && m.lv[2].cell == 1024 && m.lv[0].shift == 4);

	// The checksum in parts
	uint32_t off = 0, crc = 0;
	int r, calls = 0;
	while ((r = aprs_map_check(&m, rd, &off, &crc, 4096)) >= 0 && r < 100)
		calls++;
	CHECK(r == 100 && calls >= 3);

	// Every segment, as many as the CPS's reader finds (tools/check_aprsmap.mjs's town: 20, 67, 2202)
	static const long want[3] = { 20, 67, 2202 };
	for (uint8_t k = 0; k < 3; k++) {
		count_t c = { 0, 1 << 30, 1 << 30, -(1 << 30), -(1 << 30) };
		CHECK(aprs_map_walk(&m, rd, k, 0, 0, (int32_t)m.width, (int32_t)m.height, seg, &c));
		CHECK(c.segs == want[k]);
		CHECK(c.minx > -200 && c.miny > -200 && c.maxx < (int32_t)m.width + 200 && c.maxy < (int32_t)m.height + 200);
	}
	// A rectangle reads only its cells: fewer segments, all near it
	count_t part = { 0, 1 << 30, 1 << 30, -(1 << 30), -(1 << 30) };
	CHECK(aprs_map_walk(&m, rd, 2, 5000, 5000, 6000, 6000, seg, &part));
	CHECK(part.segs > 0 && part.segs < 2202 / 4 && part.minx > 3000 && part.maxx < 8100);

	// Positions: the center of the town about the middle of the map, and back
	int32_t x, y, la, lo;
	aprs_map_xy(&m, 429600000, -787000000, &x, &y);
	CHECK(abs(x - (int32_t)m.width / 2) < 5 && abs(y - (int32_t)m.height / 2) < 5);
	aprs_map_latlon(&m, x, y, &la, &lo);
	CHECK(abs(la - 429600000) < 200 && abs(lo + 787000000) < 200);	// a meter is about 90 units

	// A changed byte fails the checksum; a short read fails the walk
	map[map_len - 3] ^= 0x40;
	off = crc = 0;
	while ((r = aprs_map_check(&m, rd, &off, &crc, 1 << 20)) >= 0 && r < 100)
		;
	CHECK(r == -1);
	map[map_len - 3] ^= 0x40;
	long keep = map_len;
	map_len = m.lv[2].data + 100;
	count_t cut = { 0, 0, 0, 0, 0 };
	CHECK(!aprs_map_walk(&m, rd, 2, 0, 0, (int32_t)m.width, (int32_t)m.height, seg, &cut));
	map_len = keep;
	// Not a map
	memset(map, 0xFF, 16);
	CHECK(!aprs_map_open(&m, rd));

	printf("# aprsMapTest: %d checks, %s\n", checks, failed ? "FAILED" : "PASSED");
	return failed != 0;
}
