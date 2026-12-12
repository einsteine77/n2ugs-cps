// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The UI's APRS services over core/aprs (ui_svc_aprs.h)
#include "config.h"
#if CONFIG_APRS
#include "ui_svc_aprs.h"
#include "aprs/aprs_fmt.h"
#include "ui_svc.h"
#include "board.h"
#include "storage/storage.h"
#include "hal_time.h"

#if CONFIG_APRS_MAP
#include "aprs/aprs_map.h"
// N2UGS: the APRS Map's street map (docs/spec/aprs-map.md): the top 2 MiB of the open-firmware flash image, where the
// CPS's APRS Map page writes it (on the DM-32UV data flash 0xD00000-0xEFFFFF, the ID database kept below it)
bool ui_svc_map_read(uint32_t off, void *buf, uint32_t len)
{
	if (board.flash == NULL || board.flash->size == 0 || board.flash->map == NULL)
		return false;
	const hal_flash_map_t *m = board.flash->map;
	if (m->openfw_end < m->openfw_flash + 2u * APRS_MAP_MAX || off >= APRS_MAP_MAX || len > APRS_MAP_MAX - off)
		return false;
	return board.flash->read(m->openfw_end - APRS_MAP_MAX + off, buf, len);
}
#endif

bool ui_svc_aprs_view(aprs_view_t *v)
{
	aprs_get_view(v);
	return true;
}

void ui_svc_aprs_cfg(aprs_cfg_t *c)
{
	aprs_get_cfg(c);
}

// The path and the SSID also live in the codeplug's APRS record (aprs.md 11): written there by the housekeeping task
static void codeplug_job(void *ctx)
{
	(void)ctx;
	(void)aprs_to_codeplug();
}

void ui_svc_aprs_set_cfg(const aprs_cfg_t *c)
{
	aprs_cfg_t old;
	aprs_get_cfg(&old);
	aprs_set_cfg(c, hal_millis());
	if (c->path != old.path || c->ssid != old.ssid) {
		(void)storage_job_post(codeplug_job, NULL);	// busy with another job: the codeplug keeps its own
	}
}

bool ui_svc_aprs_send_now(void)
{
	return aprs_send_now();
}

bool ui_svc_aprs_send_message(const char *to, const char *text, uint8_t flags)
{
	return aprs_send_message_opts(to, text, flags);
}

#if CONFIG_APRS_RX
uint8_t ui_svc_aprs_msg_count(void) { return aprs_msg_count(); }
bool ui_svc_aprs_msg(uint8_t i, aprs_msg_t *out, bool read)
{
	return read ? aprs_msg(i, out) : aprs_msg_peek(i, out);
}
bool ui_svc_aprs_msg_delete(uint8_t i) { return aprs_msg_delete(i); }
#endif

#if CONFIG_APRS_RX
size_t ui_svc_aprs_last_frame(uint8_t *out, size_t max)
{
	return aprs_last_frame(out, max);
}

bool ui_svc_aprs_scope(int16_t out[APRS_SCOPE_SAMPLES], uint32_t *seq, uint32_t *stamp, aprs_rx_stats_t *stats)
{
	aprs_rx_stats(stats);
	return aprs_scope_snapshot(out, seq, stamp);
}

bool ui_svc_aprs_sonde(imet_view_t *out, uint32_t *hz, bool *active)
{
	return aprs_sonde_snapshot(out, hz, active);
}

uint32_t ui_svc_gps_distance(int32_t lat1, int32_t lon1, int32_t lat2, int32_t lon2)
{
	return aprs_distance_m(lat1, lon1, lat2, lon2);
}

uint8_t ui_svc_aprs_station_count(void)
{
	return aprs_station_count();
}

bool ui_svc_aprs_station(uint8_t i, aprs_station_t *out)
{
	return aprs_station(i, out);
}

bool ui_svc_aprs_station_find(const char *call, aprs_station_t *out)
{
	return aprs_station_find(call, out);
}

bool ui_svc_aprs_range(const aprs_station_t *s, uint32_t *m, uint16_t *deg)
{
	int32_t lat, lon;
	uint32_t err_m;
	bool dmr_gps;
	if (!s->has_pos || !position_now(&lat, &lon, &err_m, &dmr_gps, hal_millis())) {
		return false;
	}
	*m = aprs_distance_m(lat, lon, s->lat, s->lon);
	*deg = aprs_bearing_deg(lat, lon, s->lat, s->lon);
	return true;
}
#endif
#endif
