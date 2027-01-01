// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The radio core's task: a request queue in front of the state machine (radio_sm.c), a status poll every
// RADIO_POLL_MS, the DMR call stack every RADIO_TICK_MS, and a snapshot of the view that other tasks copy under a
// mutex. It also implements the hotspot's radio operations (hotspot_radio_ops_t): they post requests and never wait,
// so the host link's MMDVM replies stay fast (docs/testing/mmdvm-audit.md A-15).
#include <string.h>
#include "radio/radio.h"
#include "radio/radio_deadline.h"
#include "radio/radio_sm.h"
#include "radio/radio_trunk.h"
#include "hal_time.h"
#include "config.h"
#if CONFIG_MONITOR_SCAN
#include "board.h"
#endif
#if CONFIG_HOTSPOT
#include "hotspot/hotspot.h"
#include "radio/radio_hotspot.h"
#endif
#if CONFIG_DMR
#include "dmr/call/dmr_call.h"
#endif
#if CONFIG_DMR_DATA_CORE
#include "dmr/dmrDataService.h"
#endif
#if CONFIG_DMR_REPLAY
#include "dmr/ambe/ambeVoice.h"
#endif
#if CONFIG_DMR_EMERGENCY
#include "dmr/dmr_emergency.h"
#endif
#if CONFIG_APRS
#include "aprs/aprs.h"
#endif
#if CONFIG_POSITION
#include "position/position.h"
#endif
#if CONFIG_ZONE_WRITE
#include "codeplug/zone_edit.h"
#endif
#if CONFIG_AIR_RAW
#include "debuglink/debuglink_air.h"
#endif
#if CONFIG_M17_PACKET
#include "radio/radio_m17.h"
#endif
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"

// Task layout (see core/app/app.c for the whole picture)
#define RADIO_TASK_PRIORITY	4
#ifndef RADIO_TASK_STACK
#if CONFIG_DMR
#define RADIO_TASK_STACK	768	// words: the DMR call stack and the AMBE FEC run here
#else
#define RADIO_TASK_STACK	512	// words
#endif
#endif
#define RADIO_QUEUE_LEN		16

static radio_sm_t sm RFOUNDRY_CPU_RAM;	// owned by the radio task; CPU only
static radio_settings_t pending_settings;	// radio_set_settings -> the radio task, under view_lock
#if CONFIG_MONITOR_SCAN
static struct mc_cfg pending_monitor;
static bool monitor_start_pending;	// both under view_lock
#endif
static radio_settings_t shared_settings;	// the published copy, under view_lock
// Settings generations, under view_lock: radio_set_settings counts sent, the radio task notes the one it copied
// (taken) and publish() the one shared_settings now holds (published). While published lags sent, the last sent
// settings are the ones in force soon, so radio_get_settings answers with them
static uint32_t settings_sent, settings_taken, settings_published;
static radio_view_t shared_view;	// the published copy, under view_lock
#if CONFIG_CW
static char cw_pending_text[MORSE_TEXT_MAX];	// one text submission at a time, under view_lock
static uint8_t cw_pending_len;
#endif
#if CONFIG_P25
static radio_p25_settings_t pending_p25;	// radio_req_p25_settings -> the radio task, under view_lock
#endif
#if CONFIG_NXDN
static radio_nxdn_settings_t pending_nxdn;	// radio_req_nxdn_settings -> the radio task, under view_lock
#endif
#if CONFIG_YSF
static radio_ysf_settings_t pending_ysf;	// radio_req_ysf_settings -> the radio task, under view_lock
#ifdef YSF_WX_SECTION
__attribute__((section(YSF_WX_SECTION)))
#endif
static radio_ysf_wx_view_t shared_ysf_wx;	// WIRES-X's state for the UI, under view_lock (cleared before the first view)
#endif
#if CONFIG_AIR_RAW
static volatile bool bench_held, bench_keyed;	// published sm.air_bench, sm.bench_keyed
static volatile uint8_t bench_ack;		// published sm.bench_seq
static uint8_t bench_seq;			// the debug link task's
static const debuglink_air_core_t bench_core;	// below
#endif
#if CONFIG_DMR_TRUNK
static radio_t3_view_t shared_t3;	// ... and the whole trunking view (radio_get_t3_view)
#endif
static volatile bool dtmf_ready;	// shared_view.dtmf_ready, read without the lock (radio_dtmf_ready)
static volatile bool fire_loud;		// shared_view.fire.loud, likewise (radio_fire_loud)
static volatile bool fire_latched;	// shared_view.fire.latched, likewise (radio_fire_latched)
static volatile bool dtmf_sel_open;	// shared_view.dtmf_rx.selcall_open, likewise (radio_dtmf_sel_open)
#if CONFIG_DUAL_WATCH
static channel_t shared_vfo[2];		// the VFOs' settings (radio_get_vfo), under view_lock
static bool shared_vfo_ok[2];
#endif
#if CONFIG_SCAN
static radio_dual_ref_t shared_dual[2];	// dual watch (radio_get_dual), under view_lock
static uint8_t shared_dual_sel, shared_dual_at;
static bool shared_dual_on;
#endif
static volatile uint32_t shared_serial;
static volatile bool power_off_busy;	// radio_req_power_off until the radio core is done
static volatile bool power_off_wanted;	// published view.power_off
static SemaphoreHandle_t view_lock;
static QueueHandle_t requests;

static volatile uint32_t req_handled, req_dropped;

#if CONFIG_MONITOR_SCAN
static bool auto_navigation_enabled;
#endif

static bool send(const radio_req_t *req, TickType_t wait)
{
#if CONFIG_MONITOR_SCAN
	// A producer that arrives before Stop finishes must not wait behind Stop
	// in the queue and key the restored channel.
	if (board.radio->monitor_tx_blocked != NULL && board.radio->monitor_tx_blocked() &&
	    !radio_monitor_gate_passes(req->type, __atomic_load_n(&auto_navigation_enabled, __ATOMIC_ACQUIRE)))
		return false;
#endif
	if (xQueueSend(requests, req, wait) != pdTRUE) {
		req_dropped++;	// the queue was full: the request is lost
		return false;
	}
	return true;
}

#if CONFIG_DMR
// The DMR stack's wake (dmr_call_set_wake): the end of a transmission is acted on at once, not at the next tick up to
// RADIO_TICK_MS later, so the receiver is back for a reply 30 ms after the last burst. One in the queue at a time.
// Only the modem's event callback posts it, from one task, so the flag needs no atomics
static volatile bool wake_posted;

static void wake(void)
{
	if (!wake_posted) {
		wake_posted = true;
		radio_req_t req = { .type = RREQ_WAKE };
		if (xQueueSend(requests, &req, 0) != pdTRUE) {
			wake_posted = false;	// the queue was full: the tick comes anyway
		}
	}
}
#endif

#if CONFIG_HOTSPOT
// radio_hotspot.c's way into the queue: from the host link task, never waiting except for a request that must not be
// lost (the leave: the channel comes back with it)
static void hs_post(const radio_req_t *req, bool must)
{
	if (requests != NULL) {
		send(req, must ? pdMS_TO_TICKS(50) : 0);
	}
}
#endif

// The published copy of the radio core's view, under view_lock (or before the tasks run)
static void share_view(void)
{
	shared_view = sm.view;
#if CONFIG_MONITOR_SCAN
	__atomic_store_n(&auto_navigation_enabled, sm.monitor_session.owns_rx && shared_view.monitor_scan.auto_digital, __ATOMIC_RELEASE);
	if (sm.monitor_session.owns_rx && shared_view.monitor_scan.auto_digital) {
		// AUTO: the screens show its own channel, not the receiver being tried
		shared_view.ch = sm.monitor_saved_ch;
		shared_view.ch.rx_only = true;
		shared_view.vfo = sm.monitor_saved_vfo;
		shared_view.channel_number = sm.monitor_saved_number;
	}
#endif
}

static void publish(void)
{
	xSemaphoreTake(view_lock, portMAX_DELAY);
#if CONFIG_DMR_TRUNK
	radio_sm_t3_brief(&sm);
	shared_t3 = radio_t3v;
#endif
	share_view();
	dtmf_ready = sm.view.dtmf_ready;
#if CONFIG_DTMF_RX
	dtmf_sel_open = sm.view.dtmf_rx.selcall_open;
#endif
#if CONFIG_FIRE_TONES
	fire_loud = sm.view.fire.loud;
	fire_latched = sm.view.fire.latched;
#endif
	radio_sm_shown_view(&sm, &shared_view);	// a roaming survey visit: the screens keep the site it left
#if CONFIG_YSF
	radio_ysf_wx_snapshot(&shared_ysf_wx);
#endif
	shared_serial = sm.serial;
	shared_settings = sm.set;
	settings_published = settings_taken;
#if CONFIG_DUAL_WATCH
	shared_vfo[sm.vfo_idx & 1u] = sm.vfo_ch;
	shared_vfo_ok[sm.vfo_idx & 1u] = sm.vfo_seeded;
	shared_vfo[!sm.vfo_idx] = sm.vfo_other.ch;
	shared_vfo_ok[!sm.vfo_idx] = sm.vfo_other.seeded;
#endif
#if CONFIG_SCAN
	shared_dual_on = sm.scan.kind == SCAN_DUAL;
	shared_dual[0] = sm.dual[0];
	shared_dual[1] = sm.dual[1];
	shared_dual_sel = sm.dual_sel;
	shared_dual_at = sm.dual_at;
#endif
	xSemaphoreGive(view_lock);
	power_off_wanted = sm.view.power_off;
	if (sm.power_off_req) {
		power_off_busy = sm.power_off_busy;
	}
#if CONFIG_HOTSPOT
	radio_hs_publish(&sm);
#endif
#if CONFIG_AIR_RAW
	bench_held = sm.air_bench;
	bench_keyed = sm.bench_keyed;
	bench_ack = sm.bench_seq;
#endif
}


static void radio_task(void *arg)
{
	(void)arg;
	TickType_t period = pdMS_TO_TICKS(RADIO_POLL_MS);
	TickType_t tick_period = pdMS_TO_TICKS(RADIO_TICK_MS);
	TickType_t next_poll = xTaskGetTickCount() + period;
	TickType_t next_tick = xTaskGetTickCount() + tick_period;

	for (;;) {
		TickType_t due = (int32_t)(next_tick - next_poll) < 0 ? next_tick : next_poll;
		int32_t left = (int32_t)(due - xTaskGetTickCount());
		radio_req_t req;
		bool woken = false;
		if (xQueueReceive(requests, &req, left > 0 ? (TickType_t)left : 0) == pdTRUE) {
			do {
				req_handled++;
				if (req.type == RREQ_WAKE) {
#if CONFIG_DMR
					wake_posted = false;
#endif
					woken = true;
#if CONFIG_P25
				} else if (req.type == RREQ_P25_SET) {
					radio_p25_settings_t p;
					xSemaphoreTake(view_lock, portMAX_DELAY);
					p = pending_p25;
					xSemaphoreGive(view_lock);
					if (req.arg != 0)
						radio_p25_set_quick(&p, (uint8_t)req.arg, sm.view.vfo);
					else
						radio_p25_set_settings(&p);
					radio_sm_request(&sm, &req, hal_millis());
#endif
#if CONFIG_NXDN
				} else if (req.type == RREQ_NXDN_SET) {
					radio_nxdn_settings_t n;
					xSemaphoreTake(view_lock, portMAX_DELAY);
					n = pending_nxdn;
					xSemaphoreGive(view_lock);
					if (req.arg != 0)
						radio_nxdn_set_quick(&n, (uint8_t)req.arg, sm.view.vfo);
					else
						radio_nxdn_set_settings(&n);
					radio_sm_request(&sm, &req, hal_millis());
#endif
#if CONFIG_YSF
				} else if (req.type == RREQ_YSF_SET) {
					radio_ysf_settings_t y;
					xSemaphoreTake(view_lock, portMAX_DELAY);
					y = pending_ysf;
					xSemaphoreGive(view_lock);
					if (req.arg != 0)
						radio_ysf_set_quick(&y, (uint8_t)req.arg, sm.view.vfo);
					else
						radio_ysf_set_settings(&y);
					radio_sm_request(&sm, &req, hal_millis());
#endif
#if CONFIG_MONITOR_SCAN
				} else if (req.type == RREQ_MONITOR_SCAN_START) {
					xSemaphoreTake(view_lock, portMAX_DELAY);
					struct mc_cfg cfg = pending_monitor;
					monitor_start_pending = false;
					xSemaphoreGive(view_lock);
					radio_sm_monitor_start(&sm, &cfg, hal_millis());
#endif
#if CONFIG_CW
				} else if (req.type == RREQ_CW_TOOL && ((uint8_t)req.arg == CW_PREVIEW_TEXT || (uint8_t)req.arg == CW_SEND_TEXT)) {
					char text[MORSE_TEXT_MAX];
					xSemaphoreTake(view_lock, portMAX_DELAY);
					uint8_t len = cw_pending_len;
					memcpy(text, cw_pending_text, len);
					cw_pending_len = 0;
					xSemaphoreGive(view_lock);
					if (len != 0) {
						if ((uint8_t)req.arg == CW_SEND_TEXT)
							radio_sm_cw_send_text(&sm, text, len, (uint32_t)req.arg, hal_millis());
						else
							radio_sm_cw_text(&sm, text, len, (uint32_t)req.arg);
					}
#endif
				} else if (req.type == RREQ_SETTINGS) {
					radio_settings_t set;
					xSemaphoreTake(view_lock, portMAX_DELAY);
					set = pending_settings;
					settings_taken = settings_sent;
					xSemaphoreGive(view_lock);
					radio_sm_set_settings(&sm, &set, hal_millis());
				} else {
					radio_sm_request(&sm, &req, hal_millis());
				}
			} while (xQueueReceive(requests, &req, 0) == pdTRUE);
		}
		TickType_t now = xTaskGetTickCount();
		if (woken || (int32_t)(now - next_tick) >= 0) {
			radio_sm_tick(&sm, hal_millis());
			now = xTaskGetTickCount();
			next_tick = radio_deadline_advance(woken ? now : next_tick, tick_period, now);
		}
		if ((int32_t)(now - next_poll) >= 0) {
			radio_sm_poll(&sm, hal_millis());
#if CONFIG_HOTSPOT
			radio_hs_watch(&sm, hal_millis());
#endif
			// A scan retune can take a whole poll period. Check the clock after it so repeated retunes
			// leave CPU time for the UI and the watchdog's idle task.
			next_poll = radio_deadline_advance(next_poll, period, xTaskGetTickCount());
		}
		publish();
	}
}

#if CONFIG_DMR_DATA_CORE
// The data service's API (dmr_data_api.h) is called from the UI and debug link tasks: its copies are short (an inbox
// message), so the scheduler is held rather than a mutex taken (no priority games with the radio task)
static void data_lock(void) { vTaskSuspendAll(); }
static void data_unlock(void) { (void)xTaskResumeAll(); }
#endif

#if CONFIG_POSITION || CONFIG_DMR_REPLAY
// Short copies shared across tasks. Replay also serializes its audio queue producer with the NXDN provider.
static void copy_lock(void) { vTaskSuspendAll(); }
static void copy_unlock(void) { (void)xTaskResumeAll(); }
#endif

void radio_core_start(void)
{

#if CONFIG_APRS
	aprs_set_lock(copy_lock, copy_unlock);
#endif
#if CONFIG_POSITION
	position_set_lock(copy_lock, copy_unlock);
#endif
#if CONFIG_DMR_REPLAY
	ambeVoiceReplaySetLock(copy_lock, copy_unlock);
#endif
#if CONFIG_DMR_DATA_CORE
	dmrDataServiceSetLock(data_lock, data_unlock);
#endif
#if CONFIG_DMR_EMERGENCY
	dmr_emergency_set_lock(data_lock, data_unlock);	// the same short copies
#endif
#if CONFIG_YSF
	memset(&shared_ysf_wx, 0, sizeof(shared_ysf_wx));
#endif
	view_lock = xSemaphoreCreateMutex();
	requests = xQueueCreate(RADIO_QUEUE_LEN, sizeof(radio_req_t));
	configASSERT(view_lock != NULL && requests != NULL);
#if CONFIG_ZONE_WRITE
	// A zone add or delete a power cut interrupted: the saved zone indexes match the zones before the radio core reads
	// them. Here, not in radio_sm_init: its frame isn't live under the settings save down to the flash driver
	zone_edit_settle();
#endif
	radio_sm_init(&sm, hal_millis());
#if CONFIG_DMR
	dmr_call_set_wake(wake);
#endif
#if CONFIG_DMR_TRUNK
	radio_sm_t3_brief(&sm);
	shared_t3 = radio_t3v;
#endif
	share_view();
	shared_serial = sm.serial;
	shared_settings = sm.set;
#if CONFIG_HOTSPOT
	radio_hs_init(hs_post);
#endif
	xTaskCreate(radio_task, "radio", RADIO_TASK_STACK, NULL, RADIO_TASK_PRIORITY, NULL);
#if CONFIG_AIR_RAW
	debuglink_air_set_core(&bench_core);
#endif
#if CONFIG_HOTSPOT
	hotspot_set_radio(&radio_hs_ops);
#endif
}

void radio_get_view(radio_view_t *v)
{
	if (view_lock == NULL) {
		memset(v, 0, sizeof(*v));
		return;
	}
	xSemaphoreTake(view_lock, portMAX_DELAY);
	*v = shared_view;
	xSemaphoreGive(view_lock);
}

#if CONFIG_DMR_TRUNK
void radio_with_t3_view(void (*fn)(const radio_t3_view_t *x, void *ctx), void *ctx)
{
	if (view_lock == NULL) {
		fn(&shared_t3, ctx);	// all zero: the radio task hasn't started
		return;
	}
	xSemaphoreTake(view_lock, portMAX_DELAY);
	fn(&shared_t3, ctx);
	xSemaphoreGive(view_lock);
}
#endif

radio_state_t radio_get_state(void)
{
	if (view_lock == NULL) {
		return RS_IDLE;		// as radio_get_view's zeroed view
	}
	xSemaphoreTake(view_lock, portMAX_DELAY);
	radio_state_t st = shared_view.state;
	xSemaphoreGive(view_lock);
	return st;
}

bool radio_get_zone_pos(uint16_t *zone, uint16_t *pos, uint16_t *size)
{
	if (view_lock == NULL) {
		*zone = 0;
		*pos = 0;
		*size = 0;
		return false;
	}
	xSemaphoreTake(view_lock, portMAX_DELAY);
	*zone = shared_view.zone_index;
	*pos = shared_view.zone_pos;
	*size = shared_view.zone_size;
	bool ready = shared_view.state != RS_TX && !shared_view.hotspot;	// radio_sm_request's busy
	xSemaphoreGive(view_lock);
	return ready;
}

uint32_t radio_view_serial(void)
{
	return shared_serial;
}

static void post(uint8_t type, int32_t arg, TickType_t wait)
{
	if (requests == NULL) {
		return;
	}
	radio_req_t req = { .type = type, .arg = arg };
	send(&req, wait);
}

void radio_req_stats(uint32_t *handled, uint32_t *dropped)
{
	*handled = req_handled;
	*dropped = req_dropped;
}


void radio_req_channel_step(int8_t dir) { post(RREQ_CH_STEP, dir, 0); }
void radio_req_zone_pos(uint16_t pos) { post(RREQ_ZONE_POS, pos, 0); }
void radio_req_zone(uint16_t index) { post(RREQ_ZONE, index, 0); }
void radio_req_vfo(bool on) { post(RREQ_VFO, on, 0); }
void radio_req_vfo_step(int8_t dir) { post(RREQ_VFO_STEP, dir, 0); }
void radio_req_vfo_copy(void) { post(RREQ_VFO_COPY, 0, 0); }

radio_vfo_copy_t radio_req_vfo_copy_checked(void)
{
	radio_vfo_copy_t r = VFO_COPY_NO_VFO;
	if (view_lock != NULL) {
		xSemaphoreTake(view_lock, portMAX_DELAY);
		r = radio_vfo_copy_check(&shared_view.ch, shared_view.vfo);
		xSemaphoreGive(view_lock);
	}
	if (r == VFO_COPY_OK) {
		radio_req_vfo_copy();
	}
	return r;
}
void radio_req_vfo_set(uint32_t hz) { post(RREQ_VFO_SET, (int32_t)hz, 0); }
#if CONFIG_CW
static int32_t cw_control(uint8_t action, uint8_t wpm, uint16_t pitch_hz)
{
	return (int32_t)((uint32_t)pitch_hz << 16 | (uint32_t)wpm << 8 | action);
}

void radio_req_cw(uint8_t action, uint8_t wpm, uint16_t pitch_hz)
{
	if (action != CW_PREVIEW_TEXT && action < CW_SEND_TEXT)
		post(RREQ_CW_TOOL, cw_control(action, wpm, pitch_hz), pdMS_TO_TICKS(50));
}

static bool cw_queue_text(const char *text, uint8_t len, uint8_t wpm, uint16_t pitch_hz, uint8_t action)
{
	if (text == NULL || len == 0 || len > MORSE_TEXT_MAX || requests == NULL || view_lock == NULL)
		return false;
	xSemaphoreTake(view_lock, portMAX_DELAY);
	bool queued = false;
	if (cw_pending_len == 0) {
		memcpy(cw_pending_text, text, len);
		cw_pending_len = len;
		radio_req_t req = { .type = RREQ_CW_TOOL, .arg = cw_control(action, wpm, pitch_hz) };
		queued = send(&req, 0);
		if (!queued)
			cw_pending_len = 0;
	}
	xSemaphoreGive(view_lock);
	return queued;
}

bool radio_req_cw_text(const char *text, uint8_t len, uint8_t wpm, uint16_t pitch_hz)
{
	return cw_queue_text(text, len, wpm, pitch_hz, CW_PREVIEW_TEXT);
}

bool radio_req_cw_send_text(const char *text, uint8_t len, uint8_t wpm, uint16_t pitch_hz)
{
	return cw_queue_text(text, len, wpm, pitch_hz, CW_SEND_TEXT);
}
#endif
void radio_req_talkaround(bool on) { post(RREQ_TALKAROUND, on, 0); }
void radio_req_vfo_tx(uint32_t hz) { post(RREQ_VFO_TX, (int32_t)hz, 0); }
void radio_req_vfo_step_size(uint32_t hz) { post(RREQ_VFO_STEP_SIZE, (int32_t)hz, 0); }
// PTT and monitor edges must not be lost (a lost release would keep transmitting until the time-out)
void radio_req_ptt(bool down) { post(RREQ_PTT, down, pdMS_TO_TICKS(50)); }
void radio_req_ptt_host(bool down) { post(RREQ_PTT, down ? 2 : 0, pdMS_TO_TICKS(50)); }
void radio_req_monitor(bool down) { post(RREQ_MONITOR, down, pdMS_TO_TICKS(50)); }
#if CONFIG_MONITOR_SCAN
bool radio_req_monitor_scan_start(uint32_t lo_hz, uint32_t hi_hz, uint32_t step_hz, int16_t threshold_dbm, uint8_t filter)
{
	if (requests == NULL || step_hz < 6250 || lo_hz > hi_hz || threshold_dbm < -150 ||
	    threshold_dbm > -30 || !filter || (filter & ~(MC_BOTH | MC_MORSE)))
		return false;
	xSemaphoreTake(view_lock, portMAX_DELAY);
	bool sent = false;
	if (!monitor_start_pending) {
		static const radio_req_t req = { .type = RREQ_MONITOR_SCAN_START };
		pending_monitor = (struct mc_cfg){ .lo = lo_hz, .hi = hi_hz, .step = step_hz,
			.threshold = threshold_dbm, .filter = filter };
		sent = monitor_start_pending = send(&req, 0);
	}
	xSemaphoreGive(view_lock);
	return sent;
}

bool radio_req_monitor_scan_list(const uint32_t *hz, uint8_t count, uint16_t mask)
{
	if (!requests || !view_lock || !hz || !count || count > MC_LIST_MAX)
		return false;
	xSemaphoreTake(view_lock, portMAX_DELAY);
	bool sent = false;
	if (!monitor_start_pending) {
		static const radio_req_t req = { .type = RREQ_MONITOR_SCAN_START };
		pending_monitor = (struct mc_cfg){ .lo = UINT32_MAX, .step = 10u,
			.threshold = -105, .filter = MC_BOTH, .probe_mask = mask, .auto_resume = true };
		for (unsigned i = 0; i < count; ++i) {
			uint32_t f = hz[i];
			if (!f) continue;
			bool duplicate = false;
			for (unsigned j = 0; j < pending_monitor.list_count; ++j)
				if (pending_monitor.list[j] == f) duplicate = true;
			if (duplicate) continue;
			pending_monitor.list[pending_monitor.list_count++] = f;
			if (f < pending_monitor.lo) pending_monitor.lo = f;
			if (f > pending_monitor.hi) pending_monitor.hi = f;
		}
		if (pending_monitor.list_count)
			sent = monitor_start_pending = send(&req, 0);
	}
	xSemaphoreGive(view_lock);
	return sent;
}
void radio_req_monitor_scan(uint8_t cmd) { post(RREQ_MONITOR_SCAN, cmd, pdMS_TO_TICKS(50)); }
#endif
void radio_req_monitor_held_up(void) { post(RREQ_MONITOR, 2, pdMS_TO_TICKS(50)); }
void radio_req_power(int8_t dir) { post(RREQ_POWER, dir, 0); }
void radio_req_squelch(int8_t dir) { post(RREQ_SQUELCH, dir, 0); }
// The level must not be lost: the user looks at the bar, and the setting is already saved
void radio_req_volume(uint8_t step) { post(RREQ_VOLUME, step, pdMS_TO_TICKS(50)); }
void radio_req_volume_override(int8_t step) { post(RREQ_VOLUME_OVERRIDE, step, pdMS_TO_TICKS(50)); }
void radio_req_volume_hold(bool hold) { post(RREQ_VOLUME_HOLD, hold, pdMS_TO_TICKS(50)); }
void radio_req_clear_temporary(void) { post(RREQ_CLEAR_TEMP, 0, 0); }
void radio_req_retune(void) { post(RREQ_RETUNE, 0, pdMS_TO_TICKS(50)); }
void radio_req_reload(void) { post(RREQ_RELOAD, 0, pdMS_TO_TICKS(50)); }
void radio_req_bandwidth(radio_bw_t bw) { post(RREQ_BANDWIDTH, bw, 0); }
#if CONFIG_TONE_SCAN
void radio_req_tone_scan(radio_tscan_cmd_t cmd) { post(RREQ_TONE_SCAN, cmd, pdMS_TO_TICKS(50)); }
#endif
void radio_req_tone(uint8_t which, subtone_t tone) { post(RREQ_TONE, radio_tone_arg(which, tone), 0); }
#if CONFIG_DMR
void radio_req_reply_cancel(void) { post(RREQ_REPLY_CANCEL, 0, 0); }
void radio_req_dmr_target(uint32_t id, bool private_call)
{
	post(RREQ_DMR_TARGET, (int32_t)((id & 0xFFFFFFu) | (private_call ? 1u << 24 : 0u)), 0);
}
void radio_req_dmr_contact(uint16_t index) { post(RREQ_DMR_CONTACT, index, 0); }
void radio_req_dmr_call_back(void) { post(RREQ_DMR_CALL_BACK, 0, 0); }
void radio_req_dmr_target_clear(void) { post(RREQ_DMR_TARGET_CLEAR, 0, 0); }
void radio_req_dmr_timeslot(uint8_t ts) { post(RREQ_DMR_TS, ts, 0); }
void radio_req_dmr_color_code(uint8_t cc) { post(RREQ_DMR_CC, cc, 0); }
void radio_req_vfo_sfr(uint8_t a) { post(RREQ_VFO_SFR, a, 0); }
void radio_req_dmr_hear_all(bool on) { post(RREQ_DMR_HEAR_ALL, on, 0); }
// A lost focus change would send the next PTT to the wrong target: wait a little for room in the queue
void radio_req_dmr_focus(uint32_t id, bool private_call)
{
	post(RREQ_DMR_FOCUS, (int32_t)((id & 0xFFFFFFu) | (private_call ? 1u << 24 : 0u)), pdMS_TO_TICKS(20));
}
#if CONFIG_DMR_PRIVACY
void radio_req_dmr_privacy(uint8_t type, uint16_t key) { post(RREQ_DMR_PRIVACY, (int32_t)(((uint32_t)type << 16) | key), 0); }
#endif
#endif

static void post_pair(uint8_t type, int32_t arg, uint32_t arg2, TickType_t wait)
{
	if (requests == NULL) {
		return;
	}
	radio_req_t req = { .type = type, .arg = arg, .arg2 = arg2 };
	send(&req, wait);
}

#if CONFIG_DMR || CONFIG_P25 || CONFIG_NXDN || CONFIG_YSF
void radio_req_mode(uint8_t mode) { post(RREQ_MODE, mode, 0); }
void radio_req_vfo_mode(uint8_t mode, uint8_t variant) { post_pair(RREQ_MODE, mode, variant, 0); }
#if CONFIG_AIR_AES
void radio_req_vfo_aes(uint8_t mode, int32_t kid) { post_pair(RREQ_VFO_AES, kid, mode, 0); }
#endif
#endif
#if CONFIG_P25
static void p25_post(const radio_p25_settings_t *s, uint8_t quick)
{
	if (view_lock == NULL) {
		return;
	}
	xSemaphoreTake(view_lock, portMAX_DELAY);
	pending_p25 = *s;
	xSemaphoreGive(view_lock);
	post(RREQ_P25_SET, quick, pdMS_TO_TICKS(50));
}
void radio_req_p25_settings(const radio_p25_settings_t *s) { p25_post(s, 0); }
void radio_req_p25_quick(const radio_p25_settings_t *s, uint8_t mask) { p25_post(s, mask); }
#endif
#if CONFIG_NXDN
static void nxdn_post(const radio_nxdn_settings_t *s, uint8_t quick)
{
	if (view_lock == NULL) {
		return;
	}
	xSemaphoreTake(view_lock, portMAX_DELAY);
	pending_nxdn = *s;
	xSemaphoreGive(view_lock);
	post(RREQ_NXDN_SET, quick, pdMS_TO_TICKS(50));
}
void radio_req_nxdn_settings(const radio_nxdn_settings_t *s) { nxdn_post(s, 0); }
void radio_req_nxdn_quick(const radio_nxdn_settings_t *s, uint8_t mask) { nxdn_post(s, mask); }
#endif
#if CONFIG_YSF
static void ysf_post(const radio_ysf_settings_t *s, uint8_t quick)
{
	if (view_lock == NULL) {
		return;
	}
	xSemaphoreTake(view_lock, portMAX_DELAY);
	pending_ysf = *s;
	xSemaphoreGive(view_lock);
	post(RREQ_YSF_SET, quick, pdMS_TO_TICKS(50));
}
void radio_req_ysf_settings(const radio_ysf_settings_t *s) { ysf_post(s, 0); }

bool radio_req_ysf_wx(uint8_t command, uint32_t room, uint32_t rx_hz)
{
	radio_req_t req = { .type = RREQ_YSF_WX, .arg = (int32_t)((room << 8) | command), .arg2 = rx_hz };
	return requests != NULL && room <= YSF_WX_ID_MAX && send(&req, pdMS_TO_TICKS(50));
}

#if CONFIG_M17_PACKET
bool radio_req_m17_sms(const char *to, const char *text, uint32_t rx_hz)
{
	if (requests == NULL || !radio_m17_sms_queue(to, text))
		return false;
	radio_req_t req = { .type = RREQ_M17_SMS, .arg2 = rx_hz };
	if (send(&req, pdMS_TO_TICKS(50)))
		return true;
	radio_m17_sms_cancel();
	return false;
}
#endif

void radio_get_ysf_wx(radio_ysf_wx_view_t *out)
{
	if (view_lock == NULL) {
		memset(out, 0, sizeof(*out));
		return;
	}
	xSemaphoreTake(view_lock, portMAX_DELAY);
	*out = shared_ysf_wx;
	xSemaphoreGive(view_lock);
}
void radio_req_ysf_quick(const radio_ysf_settings_t *s, uint8_t mask) { ysf_post(s, mask); }
#endif

#if CONFIG_AIR_RAW
// The air interface bench's way to the radio (debuglink_air_core_t), from the debug link task. Enter and keying wait
// for the radio task's answer: it runs above the debug link, so it is normally there when the post returns, but a
// retune or a keying may sleep (a synthesizer locking). The unkey comes from the modem's task too: it only posts
static bool bench_wait(uint8_t type, int32_t arg, uint32_t arg2)
{
	uint8_t seq = ++bench_seq;
	post_pair(type, arg | ((int32_t)seq << 8), arg2, pdMS_TO_TICKS(50));
	for (int i = 0; i < 50 && bench_ack != seq; i++) {
		vTaskDelay(pdMS_TO_TICKS(2));
	}
	return bench_ack == seq;
}

static bool bench_enter(void)
{
	return bench_held || (bench_wait(RREQ_AIR_BENCH, 1, 0) && bench_held);
}

static void bench_leave(void)
{
	post_pair(RREQ_AIR_BENCH, 0, 0, pdMS_TO_TICKS(50));	// must not be lost: the channel comes back with it
}

static bool bench_tx(bool on, uint16_t max_ms)
{
	if (!on) {
		post_pair(RREQ_AIR_TX, 0, 0, 0);
		return true;
	}
	return bench_wait(RREQ_AIR_TX, 1, max_ms) && bench_keyed;
}

static const debuglink_air_core_t bench_core = { bench_enter, bench_leave, bench_tx };
#endif

#if CONFIG_DMR_REPLAY
bool radio_req_dmr_replay(radio_dmr_replay_cmd_t cmd)
{
	radio_req_t req = { .type = RREQ_DMR_REPLAY, .arg = cmd };
	return requests != NULL && send(&req, pdMS_TO_TICKS(50));
}
#endif

void radio_req_scan(uint8_t cmd) { post(RREQ_SCAN, cmd, 0); }
void radio_req_scan_w2(uint8_t cmd, bool zone_only) { post_pair(RREQ_SCAN, cmd, zone_only ? 1u : 0u, 0); }
void radio_req_scan_vfo(uint32_t lo_hz, uint32_t hi_hz) { post_pair(RREQ_SCAN_VFO, (int32_t)lo_hz, hi_hz, 0); }
void radio_req_scan_dual(uint16_t pos) { post_pair(RREQ_SCAN, RSCAN_DUAL, pos, 0); }
bool radio_dtmf_ready(void)
{
	return dtmf_ready;
}

// A lost key up would hold the tone until PTT is released: wait a little for room, as PTT does. Without CONFIG_DTMF
// the radio core drops it
void radio_req_dtmf(char digit, bool down) { post(RREQ_DTMF, (uint8_t)digit | (down ? 0x100 : 0), pdMS_TO_TICKS(50)); }
bool radio_req_selcall(const char *id, uint32_t rx_hz)
{
#if RADIO_SELCALL
	if (requests == NULL || !ccir_id_ok(id, true))
		return false;
	radio_req_t req = { .type = RREQ_SELCALL, .arg2 = rx_hz };
	for (unsigned i = 0; i < CCIR_ID_LEN; i++)	// a digit a nibble, the first highest; 10 the group tone
		req.arg = req.arg * 16 + (id[i] == 'A' ? 10 : id[i] - '0');
	return send(&req, pdMS_TO_TICKS(50));
#else
	(void)id, (void)rx_hz;
	return false;
#endif
}
void radio_req_dtmf_sel(uint8_t cmd) { post(RREQ_DTMF_SEL, cmd, 0); }
bool radio_dtmf_sel_open(void)
{
	return dtmf_sel_open;
}

bool radio_fire_latched(void) { return fire_latched; }
void radio_req_fire_reset(void) { post(RREQ_FIRE_RESET, 0, 0); }
void radio_req_fire_quiet(void) { post(RREQ_FIRE_QUIET, 0, 0); }
bool radio_fire_loud(void)
{
	return fire_loud;
}

void radio_req_dual(const radio_dual_ref_t ref[2], uint8_t sel)
{
	if (ref == NULL) {
		post_pair(RREQ_DUAL, 0, 0, 0);
		return;
	}
	post_pair(RREQ_DUAL, (int32_t)radio_dual_arg(&ref[0], sel == 0), radio_dual_arg(&ref[1], sel != 0), 0);
}

bool radio_get_vfo(uint8_t index, channel_t *out)
{
#if CONFIG_DUAL_WATCH
	if (view_lock == NULL) {
		return false;
	}
	xSemaphoreTake(view_lock, portMAX_DELAY);
	*out = shared_vfo[index & 1u];
	bool ok = shared_vfo_ok[index & 1u];
	xSemaphoreGive(view_lock);
	return ok;
#else
	(void)index;
	(void)out;
	return false;
#endif
}
bool radio_get_dual(radio_dual_ref_t ref[2], uint8_t *sel, uint8_t *at)
{
#if CONFIG_SCAN
	if (view_lock == NULL) {
		return false;
	}
	xSemaphoreTake(view_lock, portMAX_DELAY);
	ref[0] = shared_dual[0];
	ref[1] = shared_dual[1];
	*sel = shared_dual_sel;
	*at = shared_dual_at;
	bool on = shared_dual_on;
	xSemaphoreGive(view_lock);
	return on;
#else
	(void)ref;
	(void)sel;
	(void)at;
	return false;
#endif
}
void radio_req_beep(uint8_t b) { post(RREQ_BEEP, b, 0); }
void radio_req_beep_after(uint8_t b, uint32_t delay_ms) { post_pair(RREQ_BEEP, b, delay_ms, 0); }
void radio_req_vibrate(uint8_t pattern) { post(RREQ_VIBRATE, pattern, 0); }
void radio_req_roam(uint8_t cmd) { post(RREQ_ROAM, cmd, 0); }
void radio_req_t3(uint8_t cmd) { post(RREQ_T3, cmd, 0); }
void radio_req_t3_poll(uint32_t dst) { post_pair(RREQ_T3_POLL, 0, dst, 0); }
void radio_req_t3_dial(const char *digits)
{
#if CONFIG_DMR_TRUNK_GW
	uint32_t w[2];
	radio_t3_dial_args(digits, w);
	post_pair(RREQ_T3_DIAL, (int32_t)w[0], w[1], 0);
#else
	(void)digits;
#endif
}
// A lost release would leave the burst keyed until the time-out
void radio_req_tone_burst(bool on, uint32_t max_ms) { post_pair(RREQ_TONE_BURST, on, max_ms, pdMS_TO_TICKS(50)); }
void radio_req_tone_burst_key(bool down) { post(RREQ_TONE_BURST_KEY, down, pdMS_TO_TICKS(50)); }

void radio_set_settings(const radio_settings_t *s)
{
	if (view_lock == NULL) {
		return;
	}
	xSemaphoreTake(view_lock, portMAX_DELAY);
	pending_settings = *s;
	settings_sent++;
	xSemaphoreGive(view_lock);
	post(RREQ_SETTINGS, 0, pdMS_TO_TICKS(50));
}

void radio_get_settings(radio_settings_t *s)
{
	if (view_lock == NULL) {
		radio_settings_default(s);
		return;
	}
	xSemaphoreTake(view_lock, portMAX_DELAY);
	*s = settings_published == settings_sent ? shared_settings : pending_settings;
	xSemaphoreGive(view_lock);
}

void radio_req_power_off(void)
{
	power_off_busy = true;
	post(RREQ_POWER_OFF, 0, pdMS_TO_TICKS(50));
}

void radio_req_power_off_cancel(void)
{
	power_off_busy = false;
	post(RREQ_POWER_OFF, 1, pdMS_TO_TICKS(50));
}

void radio_req_standby(bool on)
{
	post(RREQ_STANDBY, on ? 1 : 0, pdMS_TO_TICKS(50));
}

bool radio_power_off_busy(void)
{
	return power_off_busy;
}

bool radio_power_off_wanted(void)
{
	return power_off_wanted;
}

uint8_t radio_backlight_pct(uint8_t brightness, uint32_t idle_ms)
{
	if (view_lock == NULL) {
		return brightness;
	}
	xSemaphoreTake(view_lock, portMAX_DELAY);
	uint16_t dim_s = shared_settings.backlight_dim_s, off_s = shared_settings.backlight_off_s;
	uint8_t level = shared_view.battery;
	xSemaphoreGive(view_lock);
	return batt_backlight_pct(brightness, dim_s, off_s, idle_ms, level);
}

#if CONFIG_HOTSPOT
uint32_t radio_hotspot_serial(void)
{
	return radio_hs_serial();
}
#endif
