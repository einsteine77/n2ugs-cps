// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
// The automated UI checks of docs/ux/usability-tests.md 2, in the host simulator:
// - press budgets: each task flow of docs/ux/task-flows.md as a script on the reference key maps, at most its budget
//   (impossible on a key map that should have it = failure);
// - operate only: flows that only operate the radio never write the codeplug (P7);
// - crawler: every screen reachable from Home is left by BACK, long BACK reaches Home, field-use screens are at most
//   3 levels deep, the status strip (or the title row that carries the state pill) is drawn, PTT shows TX (P2, P4);
// - long presses keep their one meaning on every screen: long BACK Home, long QUICK lock, long CONTEXT the talk target picker on DMR (P3);
// - the Transmitting screen names a private call's contact and tells it apart from a group call (P2).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sim/ui_sim.h"
#include "ui/gfx.h"
#include "ui/ui_app.h"
#include "ui/ui_nav.h"
#include "ui/ui_svc.h"
#include "ui/ui_screens.h"
#include "ui/i18n.h"
#include "config.h"

// Settings > Advanced: Backlight tests (CONFIG_BACKLIGHT_TEST) sits under Diagnostics and moves the rows below it
// (Factory reset, Crash log) down one, so the flows that reach them press Down once more. Not ideal: hardcoded row
// positions should go once flows can find a row by its name
#if CONFIG_BACKLIGHT_TEST
#define ADV_BELOW_DIAG		"down "
#define ADV_BELOW_DIAG_N	1
#else
#define ADV_BELOW_DIAG		""
#define ADV_BELOW_DIAG_N	0
#endif

// The last of the tools these flows know: past the ones after it (RSSI graph; N2UGS: APRS Map, the last row)
#if CONFIG_APRS_MAP
#define TOOLS_UP_MAP " up"
#else
#define TOOLS_UP_MAP ""
#endif
#if CONFIG_RSSI_GRAPH
#define TOOLS_LAST_EXISTING "ok 6 up up" TOOLS_UP_MAP
#else
#define TOOLS_LAST_EXISTING "ok 6 up" TOOLS_UP_MAP
#endif

static int fails, flows_run;

typedef struct {
	const char *name;
	const char *setup;	// not counted
	const char *script;	// counted
	const char *expect;	// checks after the script (expect: tokens)
	int budget;
	bool writes;		// the flow saves on purpose (else: zero codeplug writes)
} flow_t;

#define CALLER	"call:9991234,91,g wait:11000 "
// 143 characters (UI_MSG_TEXT_MAX), the last word LAST
#define LONG_TEXT	"Your_Special_Configuration_is:_Active_SMS:_LONG_SMS_Delay:_2.5_s_Retries:_3_Language:_English_" \
	"Time_zone:_UTC_Units:_metric_Echo:_off_End_LAST"
// A text the message screen shortens: Full message first, a page that scrolls to its end. For the displays that
// shorten it (240x320 shows all 143 characters, and so no Full message)
#define LONG_MESSAGE_FLOWS \
	{ "7 long message offers Full message", "msg:9991234," LONG_TEXT " wait:9000 ok 2 ok", "", \
	  "screen=message focus=Full_message", 0, false }, \
	{ "7 Full message scrolls to the end", "msg:9991234," LONG_TEXT " wait:9000 ok 2 ok", \
	  "ok down down down down down down down down down down", "screen=message-read shows=LAST", 11, false }, \
	{ "7 Full message goes back to the replies", "msg:9991234," LONG_TEXT " wait:9000 ok 2 ok ok", "back", \
	  "screen=message focus=Full_message", 1, false }, \
	{ "7 PTT in Full message calls the sender", "msg:9991234," LONG_TEXT " wait:9000 ok 2 ok ok", "ptt", \
	  "txid=9991234 txpriv=1", 1, false },
#define TALK_BACK	"ok 7 3 down down down down down down ok long:back quick 7 ctx 3 5 ok "	// on, and A 3 / B 5
#define BCAST_881	"bcast ok 4 up ok 0 8 8 1 ok"

static const flow_t flows[] = {
	{ "menu entry keeps an available first row", "", "ok", "screen=hub focus=Contacts", 1, false },
	{ "menu disabled row still explains why", "ok 7 5", "up ok", "focus=Send_position toast=No_GPS_on_this_radio", 2, false },
	{ "menu return preserves focus", "ok 7 down down ok", "back", "screen=settings focus=Talk_&_listen", 1, false },
	{ "menu entry skips unavailable GPS", "", "ok 7 5", "screen=group focus=Answer_GPS_requests", 3, false },
	{ "1 next channel", "", "up", "pos=4", 1, false },
	{ "1 channel 12 by number", "", "1 2 ok", "pos=12 screen=home", 3, false },
	// A P25 channel (the debug link's mode): named P25 in the strip; FM's tiles say why they are off
	{ "P25 channel shows its mode", "dlmode:p25", "", "mode=p25 screen=home shows=P25 hides=No_tone hides=12.5k hides=25k hides=SQ5", 0, false },
#if CONFIG_NXDN
	// NXDN the same way: the power, the RAN sent and the rate in the chips, the group PTT calls on the talk line
	{ "NXDN channel shows its mode", "dlmode:nxdn", "", "mode=nxdn screen=home shows=NXDN shows=RAN_1_9600 shows=TG_1 hides=No_tone hides=SQ5", 0, false },
	{ "NXDN channel: bandwidth is FM only", "dlmode:nxdn", "quick 3", "mode=nxdn toast=FM_only:_this_is_NXDN", 2, false },
	{ "NXDN Quick: RAN", "dlmode:nxdn", "quick 2 4 2 ok", "screen=quick shows=RAN aircode=42 temporary=1", 5, false },
	{ "NXDN Quick: TG", "dlmode:nxdn", "quick 8 2 0 ok", "screen=quick shows=TG airtalk=20 temporary=1", 5, false },
#endif
#if CONFIG_YSF
	{ "YSF VFO is labeled on Home", "vfokey quick 4 4 back wait:4000", "",
	  "mode=ysf vfo=1 screen=home shows=YSF hides=FM", 0, false },
	{ "YSF VFO DT change keeps the mode", "vfokey quick 4 4 3 back wait:4000", "",
	  "mode=ysf vfo=1 screen=home shows=YSF hides=FM", 0, false },
	{ "YSF caller on Home", "dlmode:ysf ysfrx:K1ABC", "", "screen=home shows=K1ABC", 0, false },
	{ "YSF call ended", "dlmode:ysf ysfrx:K1ABC", "ysfrxend", "screen=home hides=K1ABC", 0, false },
	{ "YSF Quick: two-digit DG-ID 99", "dlmode:ysf", "quick 2 9 9 ok", "screen=quick shows=DG-ID aircode=99 temporary=1", 5, false },
	{ "YSF Quick: DG-ID 00", "dlmode:ysf", "quick 2 0 0 ok", "screen=quick shows=00 aircode=0 temporary=1", 5, false },
	// N2UGS: WIRES-X from Quick (key 9 on YSF), its rows, and typing a room ID (Back deletes a digit)
	{ "YSF Quick: WIRES-X", "dlmode:ysf ysfon", "quick 9", "screen=wiresx shows=Find_node shows=Connect_by_ID shows=Disconnect", 2, false },
	{ "WIRES-X: needs a running YSF channel", "dlmode:ysf", "quick 9", "screen=quick", 2, false },
	{ "WIRES-X: room ID typed", "dlmode:ysf ysfon quick 9", "down ok 3 2 4 5 3 9 back", "screen=wiresx shows=3245", 10, false },
	{ "WIRES-X: connect waits for the node", "dlmode:ysf ysfon quick 9", "down ok 3 2 4 5 3 ok", "screen=wiresx shows=Waiting_for_node", 8, false },
	{ "WIRES-X: the node's answer", "dlmode:ysf ysfon quick 9 down ok 3 2 4 5 3 ok", "wxreply:2", "screen=wiresx shows=Connected", 1, false },
	{ "WIRES-X: a short ID is refused", "dlmode:ysf ysfon quick 9", "down ok 1 2 ok", "screen=wiresx toast=Enter_a_5-digit_ID", 5, false },
	{ "YSF Quick: destination", "dlmode:ysf", "quick 8 back back back back back back ok",
	  "screen=quick airdest=ALL temporary=1", 9, false },
#if CONFIG_P25 && CONFIG_IMBE
	{ "YSF VFO Quick: DN to VW", "vfokey dlmode:ysf ysfdt:2", "quick 3",
	  "screen=quick shows=DT shows=VW", 2, false },
	{ "YSF VFO Quick: VW to V/D-1", "vfokey dlmode:ysf ysfdt:2", "quick 3 3",
	  "screen=quick shows=V/D-1", 3, false },
	{ "YSF VFO Quick: V/D-1 to DN", "vfokey dlmode:ysf ysfdt:0", "quick 3",
	  "screen=quick shows=DN", 2, false },
#endif
	{ "YSF VFO Quick: DG-ID stays in RAM", "vfokey dlmode:ysf", "quick 2 9 9 ok",
	  "screen=quick aircode=99 temporary=0 vfo=1", 5, false },
#endif
	{ "P25 channel: bandwidth is FM only", "dlmode:p25", "quick 3", "mode=p25 toast=FM_only:_this_is_a_P25_channel",
	  2, false },
#if CONFIG_P25
	{ "P25 Quick: hexadecimal NAC", "dlmode:p25", "quick 2 1 9 up 5 ok", "screen=quick shows=NAC aircode=1A5 temporary=1", 7, false },
	{ "P25 Quick: TG", "dlmode:p25", "quick 8 3 1 0 0 ok", "screen=quick shows=TG airtalk=3100 temporary=1", 7, false },
	{ "P25 VFO Quick: TG", "p25 vfokey dlmode:p25", "quick 8 3 1 0 0 ok",
	  "screen=quick shows=TG airtalk=3100 vfo=1 temporary=0", 7, false },
	{ "P25 Quick: repeater NAC refused", "dlmode:p25",
	  "quick 2 7 up up up up up up up up 7 7 up up up up up up up up ok",
	  "screen=quick toast=F7F_is_for_repeaters shows=F7F_", 22, false },
	{ "P25 VFO Quick: RAM, not temporary", "p25 vfokey dlmode:p25", "quick 2 1 2 3 ok",
	  "screen=quick aircode=123 temporary=0 vfo=1", 6, false },
	// P25 on Home: what PTT calls on the talk line, the NAC in the chips, the caller while a call comes in
	{ "P25 home: talk group and NAC", "dlmode:p25", "", "screen=home shows=TG_1 shows=NAC_293", 0, false },
	{ "P25 home: the caller", "dlmode:p25", "p25rx:3101234,7", "screen=home shows=ID_3101234 shows=TG_7", 0, false },
	{ "P25 home: a unit call", "dlmode:p25", "p25rx:3101234,3105555,u", "shows=Private_to_3105555", 0, false },
	{ "P25 home: encrypted", "dlmode:p25", "p25rx:3101234,7,e", "shows=Encrypted:_not_played hides=ID_3101234", 0,
	  false },
	{ "P25 home: lock with decrypted voice", "dlmode:p25", "p25rx:3101234,7,a", "markbefore=AES hides=Encrypted:", 0, false },
	{ "P25 home: another talk group", "dlmode:p25", "p25rx:3101234,7,o", "shows=Other_TG:_not_played", 0, false },
#if CONFIG_P25_ALIAS
	// The name the caller sent (p25.md 4.1): in the ID's place, before a contact's, under Show talker alias
	{ "P25 home: the name the caller sent", "dlmode:p25", "p25rx:3101234,7 p25name:N0CALL",
	  "screen=home shows=N0CALL shows=TG_7 hides=ID_3101234", 0, false },
	{ "P25 home: no caller yet, no name", "dlmode:p25", "p25rx:0,7 p25name:N0CALL", "shows=TG_7 hides=N0CALL", 0, false },
	{ "P25 home: the sent name before the contact's", "dlmode:p25", "p25rx:3101234,7 w2name:3101234,Engine_4 p25name:N0CALL",
	  "shows=N0CALL hides=Engine_4", 0, false },
	{ "P25 home: Show talker alias off, the ID", "dlmode:p25 aliasshow:off", "p25rx:3101234,7 p25name:N0CALL",
	  "shows=ID_3101234 hides=N0CALL", 0, false },
	{ "P25 home: Show talker alias off, the contact", "dlmode:p25 aliasshow:off",
	  "p25rx:3101234,7 w2name:3101234,Engine_4 p25name:N0CALL", "shows=Engine_4 hides=N0CALL", 0, false },
	{ "P25 home: not played, no name", "dlmode:p25", "p25rx:3101234,7,o p25name:N0CALL",
	  "shows=Other_TG:_not_played hides=N0CALL", 0, false },
	{ "P25 home: the next call has no name", "dlmode:p25 p25rx:3101234,7 p25name:N0CALL p25rxend", "p25rx:3101235,7",
	  "shows=ID_3101235 hides=N0CALL", 0, false },
#endif
	{ "P25 home: the call ends", "dlmode:p25 p25rx:3101234,7", "p25rxend", "screen=home hides=ID_3101234", 0, false },
	// Dual watch with A on P25: the pane names the mode, no tone or bandwidth for it
	{ "P25 dual watch: A in P25", "dlmode:p25", "quick 7", "dual=1 sel=A shows=P25 hides=No_tone hides=12.5k", 2, false },
#if CONFIG_P25_TRUNK
	// A trunked channel: the talk line says what the follower does, never what PTT calls (it is receive only)
	{ "P25 trunked home: finding the system", "dlmode:p25", "p25t:1", "screen=home shows=Finding_system hides=TG_1",
	  0, false },
	{ "P25 trunked home: control channel", "dlmode:p25", "p25t:2", "screen=home shows=Control_channel hides=RX_only",
	  0, false },
	{ "P25 trunked home: following a call", "dlmode:p25", "p25t:3,201", "screen=home shows=Following_TG_201", 0,
	  false },
	{ "P25 trunked home: P25T, not Phase 2", "dlmode:p25", "p25t:3,201", "screen=home shows=P25T hides=P25_P2", 0,
	  false },
#if CONFIG_P25_PHASE2
	// Phase 2 (p25-trunking.md 10): the mode says "P25 P2" on a TDMA control channel and through a TDMA call; the
	// talk line is the same as on Phase 1
	{ "P25 Phase 2 home: following a call", "dlmode:p25", "p25t2:3,201",
	  "screen=home shows=P25_P2 shows=Following_TG_201 hides=P25T", 0, false },
	{ "P25 Phase 2 home: the control channel", "dlmode:p25", "p25t2:2",
	  "screen=home shows=P25_P2 shows=Control_channel hides=P25T", 0, false },
	{ "P25 Phase 2 home: finding the system says P25T", "dlmode:p25 p25t2:3,201", "p25t2:1",
	  "screen=home shows=P25T hides=P25_P2", 0, false },
	{ "P25 Phase 2 home: back on a Phase 1 control channel", "dlmode:p25 p25t2:3,201", "p25t:2",
	  "screen=home shows=P25T hides=P25_P2", 0, false },
	{ "P25 Phase 2 home: another channel's mode", "dlmode:p25 p25t2:3,201", "up", "hides=P25_P2", 1, false },
#endif
#endif
#if CONFIG_CHANNEL_EDIT
	// A channel saved from P25 (New from current): P25 and its NAC, no FM or DMR-only rows, talkaround automatic
	{ "P25 new from current: its rows", "dlmode:p25", "ok 5 up up up ok down down down",
	  "screen=channel shows=P25 focus=NAC shows=293", 9, false },
	{ "P25 new from current: talkaround", "dlmode:p25 ok 5 up up up ok",
	  "down down down down down down down down down down",
	  "focus=Talkaround shows=Auto hides=Bandwidth hides=Color_code hides=Timeslot", 10, false },
	// The NAC typed in hex: digits, and Up steps the last one past 9
	{ "P25 NAC: typed, A by Up", "dlmode:p25 ok 5 up up up ok down down down", "ok 1 9 up 5",
	  "focus=NAC shows=1A5", 5, false },
	{ "P25 NAC: set", "dlmode:p25 ok 5 up up up ok down down down", "ok 1 9 up 5 ok", "focus=NAC shows=1A5", 6,
	  false },
	{ "P25 NAC: saved with the channel", "dlmode:p25 ok 5 up up up ok down down down ok 1 9 up 5 ok", "long:ok",
	  "writes=1 toast=Saved_as_channel_41", 1, true },
#if CONFIG_P25_ALIAS
	// Talker alias (p25.md 4.1): our name in the low speed data, off until set. The record's bit for timeslot 1, the
	// row DMR's "Talker alias TS1" sets; P25 has one
	{ "P25 new from current: talker alias, off", "dlmode:p25 ok 5 up up up ok", "down down down down down down down down down down down",
	  "focus=Talker_alias hides=On hides=TS1 hides=TS2", 11, false },
	{ "P25 talker alias: on", "dlmode:p25 ok 5 up up up ok down down down down down down down down down down down", "ok", "focus=Talker_alias shows=On", 1, false },
	{ "P25 talker alias: off again, nothing to save", "dlmode:p25 ok 5 up up up ok down down down down down down down down down down down", "ok ok",
	  "focus=Talker_alias hides=On hides=Save_changes", 2, false },
	{ "P25 talker alias: saved with the channel", "dlmode:p25 ok 5 up up up ok down down down down down down down down down down down ok", "long:ok",
	  "writes=1 toast=Saved_as_channel_41 saved_alias_tx=1", 1, true },
#endif
	{ "P25 new from current, saved", "dlmode:p25", "ok 5 up up up ok long:ok", "writes=1 toast=Saved_as_channel_41",
	  7, true },
	// Mode steps on through NXDN at both rates to FM, a plain FM channel with no NAC
	{ "P25 channel's mode to NXDN 4800", "p25 nxdn dlmode:p25 ok 5 up up up ok down down", "ok",
	  "focus=Mode shows=NXDN_4800 shows=RAN hides=NAC", 1, false },
	{ "P25 channel's mode to NXDN 9600", "p25 nxdn dlmode:p25 ok 5 up up up ok down down", "ok ok",
	  "focus=Mode shows=NXDN_9600", 2, false },
	{ "P25 channel's mode to FM", "p25 nxdn dlmode:p25 ok 5 up up up ok down down", "ok ok ok", "shows=FM hides=NAC", 3,
	  false },
	// A slip on Mode is taken back by stepping on: NXDN twice, FM, DMR, then P25 again with its NAC
	{ "P25 channel's mode: back to P25", "p25 nxdn dlmode:p25 ok 5 up up up ok down down", "ok ok ok ok ok",
	  "focus=Mode shows=P25 shows=NAC shows=293", 5, false },
	// A stored P25 channel: stepping all the way round (NXDN twice, FM, DMR) is back to it, nothing to save
#if CONFIG_P25_ALIAS
	// The same on a stored P25 channel: set and saved there, and off again
	{ "stored P25 channel: talker alias on, saved", "chkind:3,p25 ok 5 ok down down down down down down down down down down down",
	  "expect:focus=Talker_alias expect:hides=On ok expect:shows=On long:ok",
	  "screen=channel writes=1 toast=Saved_channel_3 saved_alias_tx=1", 2, true },
	{ "stored P25 channel: talker alias off, saved", "chkind:3,p25 ok 5 ok down down down down down down down down down down down ok long:ok", "ok long:ok",
	  "writes=2 toast=Saved_channel_3 saved_alias_tx=0", 2, true },
#endif
	{ "P25 edit: pick and save talkgroup", "chkind:3,p25 ok 5 ok down down down down down down down down",
	  "expect:focus=Talkgroup_/_unit expect:shows=TG_3100 ok expect:screen=chpick down ok long:ok",
	  "screen=channel shows=TG_91 writes=1", 4, true },
	{ "stored P25 channel: Mode steps back to P25", "p25 nxdn chkind:3,p25 ok 5 ok down down", "ok ok ok ok ok long:ok",
	  "focus=Mode shows=P25 shows=NAC toast=No_changes_to_save", 6, false },
	{ "stored P25 channel made DMR: a change", "chkind:3,p25 ok 5 ok down down ok ok", "back",
	  "screen=discard shows=Discard_the_changes", 1, false },
	// Saving it as FM takes its P25 settings away: asked first, keep editing the default
	{ "stored P25 channel as FM: Save asks", "chkind:3,p25 ok 5 ok down down ok", "long:ok",
	  "screen=discard shows=Save_as_FM? shows=P25_settings_will_be shows=removed shows=Yes,_save focus=No,_keep_editing writes=0", 1, false },
	{ "stored P25 channel as FM: keep editing", "chkind:3,p25 ok 5 ok down down ok long:ok", "ok",
	  "screen=channel focus=Mode shows=FM", 1, false },
	{ "stored P25 channel as FM: Back keeps editing", "chkind:3,p25 ok 5 ok down down ok long:ok", "back",
	  "screen=channel focus=Mode shows=FM", 1, false },
	{ "stored P25 channel as FM: yes saves", "chkind:3,p25 ok 5 ok down down ok long:ok", "down ok",
	  "screen=channel writes=1 toast=Saved_channel_3 shows=FM hides=NAC", 2, true },
	// Save as new channel takes nothing from the stored one: not asked
	{ "stored P25 channel as FM: a new channel isn't asked", "chkind:3,p25 ok 5 ok down down ok", "up up up ok",
	  "screen=channel writes=1 toast=Saved_as_channel_41", 4, true },
#if CONFIG_P25_TRUNK
	// N2UGS: a trunked channel can't be watched, and must not stop a watch of the others: it is not picked as B,
	// Up passes over it, and a visit to it leaves the last pair (A 3, B 5) as it was, over a power off too
	{ "11 dual watch: B is never a trunked channel", "chkind:4,p25t", "quick 7", "dual=1 sel=A pos=3 bpos=5", 2, false },
	{ "11 dual watch: Up passes over a trunked channel", "chkind:4,p25t quick 7 ctx 3 5 ok", "up",
	  "dual=1 sel=A pos=6", 1, false },
	{ "11 dual watch: Up can't rest on a trunked B", "chkind:4,p25t quick 7 ctx 3 5 ok ctx 1", "down",
	  "dual=1 sel=B uipos=2", 1, false },
	{ "11 dual watch: on a trunked channel it ends", "chkind:4,p25t quick 7 ctx 3 5 ok goch:4 wait:2000", "", "dual=0 pos=4", 0, false },
	{ "11 dual watch: again after a trunked channel (A)", "chkind:4,p25t quick 7 ctx 3 5 ok goch:4 wait:2000 goch:3 wait:1000",
	  "quick 7", "dual=1 sel=A pos=3 bpos=5", 2, false },
	{ "11 dual watch: again after a trunked channel (B)", "chkind:4,p25t quick 7 ctx 3 5 ok ctx 1 goch:4 wait:2000 goch:3 wait:1000",
	  "quick 7", "dual=1 sel=A pos=3 bpos=5", 2, false },
	{ "11 dual watch: on B's channel after a trunked one", "chkind:4,p25t quick 7 ctx 3 5 ok goch:4 wait:2000 goch:5 wait:1000",
	  "quick 7", "dual=1 sel=A pos=5 bpos=3", 2, false },
	{ "11 dual watch: after a trunked channel and power off",
	  "chkind:4,p25t quick 7 ctx 3 5 ok ctx 1 goch:4 wait:2000 goch:3 wait:1000 reboot", "quick 7", "dual=1 sel=A pos=3", 2, false },
	{ "11 dual watch: asked for on a trunked channel, then off it", "chkind:4,p25t quick 7 ctx 3 5 ok back back goch:4 wait:1000 quick 7 goch:3 wait:1000",
	  "quick 7", "dual=1 sel=A pos=3 bpos=5", 2, false },
	// N2UGS: a P25 trunked channel's "follow every group", set on the radio (its system stays the CPS's)
	{ "P25 trunked: Follow every group under Mode, off", "chkind:3,p25t ok 5 ok", "down down down",
	  "focus=Follow_every_group shows=Off shows=P25T", 3, false },
	{ "P25 trunked: Follow every group as the CPS stored it", "chkind:3,p25t p25tfollow:3 ok 5 ok down down down", "",
	  "focus=Follow_every_group shows=On", 0, false },
	{ "P25 trunked: Follow every group turned on and saved", "chkind:3,p25t ok 5 ok down down down", "ok long:ok",
	  "screen=channel writes=1 saved_follow_all=1 toast=Saved_channel_3 shows=On", 2, true },
	{ "P25 trunked: Follow every group turned off and saved", "chkind:3,p25t p25tfollow:3 ok 5 ok down down down",
	  "ok long:ok", "screen=channel writes=1 saved_follow_all=0 toast=Saved_channel_3 shows=Off", 2, true },
	{ "P25 trunked: Follow every group back as it was, nothing to save", "chkind:3,p25t ok 5 ok down down down", "ok ok long:ok",
	  "toast=No_changes_to_save writes=0", 3, false },
	{ "P25 trunked: Follow every group changed, Back asks", "chkind:3,p25t ok 5 ok down down down", "ok back",
	  "screen=discard shows=Discard_the_changes", 2, false },
	{ "P25 trunked: Follow every group saved as a new channel", "chkind:3,p25t ok 5 ok down down down", "ok up up up up ok",
	  "writes=1 toast=Saved_as_channel_41 saved41_follow_all=1", 6, true },
	{ "conventional P25 channel: no Follow every group row", "chkind:3,p25 ok 5 ok", "down down down",
	  "hides=Follow_every_group", 3, false },
#endif
#if CONFIG_NXDN
	// The same from NXDN: its RAN and rate, no color code or timeslot; an ID past NXDN's range is refused
	{ "NXDN new from current: RAN", "dlmode:nxdn", "ok 5 up up up ok down down down",
	  "screen=channel shows=NXDN focus=RAN hides=Color_code hides=Timeslot", 9, false },
	{ "NXDN RAN: typed", "dlmode:nxdn ok 5 up up up ok down down down", "ok 1 7 ok", "focus=RAN shows=17", 4, false },
	{ "NXDN rate: 4800", "dlmode:nxdn ok 5 up up up ok down down down down", "ok", "focus=Rate shows=4800_bit/s", 1,
	  false },
	{ "NXDN ID: past 65519 refused", "dlmode:nxdn ok 5 up up up ok down down down down down down down down down down down",
	  "ok 7 0 0 0 0 ok", "toast=NXDN_IDs_go_up_to_65519", 7, false },
	// Type-C trunking (nxdn-trunking.md): the row under Rate cycles off, our group, every group
	{ "NXDN trunk: off", "dlmode:nxdn ok 5 up up up ok down down down down down", "",
	  "focus=Trunk shows=Off", 0, false },
	{ "NXDN trunk: group", "dlmode:nxdn ok 5 up up up ok down down down down down", "ok",
	  "focus=Trunk shows=Group", 1, false },
	{ "NXDN trunk: every group", "dlmode:nxdn ok 5 up up up ok down down down down down", "ok ok",
	  "focus=Trunk shows=All_groups", 2, false },
#if CONFIG_NXDN_SCRAMBLER
	{ "NXDN scrambler installed key", "scrambler-key dlmode:nxdn ok 5 up up up ok up up", "ok up ok long:ok",
	  "writes=1 saved_scrambler_id=7 toast=Saved_as_channel_41", 4, true },
#endif
	{ "NXDN RAN: saved with the channel", "dlmode:nxdn ok 5 up up up ok down down down ok 1 7 ok", "long:ok",
	  "writes=1 toast=Saved_as_channel_41", 1, true },
	// From NXDN 9600 the row goes to FM, then round through DMR and P25 to NXDN at 4800 and back to 9600
	{ "NXDN channel's mode to FM", "p25 nxdn dlmode:nxdn ok 5 up up up ok down down", "ok", "shows=FM hides=RAN", 1, false },
	{ "NXDN channel's mode: 4800", "p25 nxdn dlmode:nxdn ok 5 up up up ok down down", "ok ok ok ok",
	  "focus=Mode shows=NXDN_4800 shows=RAN", 4, false },
	{ "NXDN channel's mode: back to NXDN", "p25 nxdn dlmode:nxdn ok 5 up up up ok down down", "ok ok ok ok ok",
	  "focus=Mode shows=NXDN_9600 shows=RAN", 5, false },
	// dPMR, receive only, on a radio whose engine receives it: after NXDN 9600, saved as a dPMR channel
	{ "NXDN channel's mode: dPMR", "p25 dpmr dlmode:nxdn ok 5 up up up ok down down", "ok",
	  "focus=Mode shows=dPMR hides=RAN hides=Power", 1, false },
	{ "dPMR channel: saved receive only", "p25 dpmr dlmode:nxdn ok 5 up up up ok down down ok", "long:ok",
	  "writes=1 saved_kind=10", 1, true },
	{ "stored NXDN channel as FM: Save asks", "chkind:3,nxdn ok 5 ok down down ok", "long:ok",
	  "screen=discard shows=Save_as_FM? shows=NXDN_settings_will_be shows=removed writes=0", 1, false },
#endif
#endif
#endif
#if CONFIG_TETRA
	// Tools > TETRA: every screen it has, and the page that comes first when the image has no speech tables
	{ "TETRA: receiver", "tetra:idle", "", "screen=tetra shows=No_call shows=999/12", 0, false },
	{ "TETRA: a followed call", "tetra:call", "", "screen=tetra shows=10201 shows=From_1002003", 0, false },
	{ "TETRA: encrypted, not played", "tetra:enc", "", "screen=tetra shows=Encrypted", 0, false },
	{ "TETRA: direct mode call through a repeater", "tetra:directcall", "", "screen=tetra shows=direct shows=10201", 0, false },
	{ "TETRA: not on this radio", "tetra:none", "", "screen=tetra shows=Not_on_this_radio", 0, false },
	{ "TETRA: no speech tables", "tetra:novoice", "", "screen=tetra-voice shows=TETRA", 0, false },
	{ "TETRA: no speech tables, on to the receiver", "tetra:novoice", "ok", "screen=tetra shows=No_sound", 1, false },
	{ "TETRA: options", "tetra:idle", "ok", "screen=tetra-groups", 1, false },
	{ "TETRA: marked groups", "tetra:mark tetra:idle", "ok", "screen=tetra-groups", 1, false },
	{ "TETRA: info", "tetra:idle", "ctx", "screen=tetra-info shows=999/12", 1, false },
	{ "TETRA: info without a receiver", "tetra:none", "ctx", "screen=tetra-info", 1, false },
	{ "TETRA: search", "tetra:idle ok", "down ok", "screen=tetra-search shows=Search_now", 2, false },
	{ "TETRA: memories", "tetra:idle ok", "down down ok", "screen=tetra-mems", 3, false },
	{ "TETRA: a memory's page", "tetra:idle ok down down ok ok wait:50 ok wait:50", "ctx", "screen=tetra-mem", 1, false },
	{ "TETRA channel mode", "p25 dpmr dlmode:nxdn ok 5 up up up ok down down", "ok ok", "focus=Mode shows=TETRA_TMO hides=RAN hides=Power", 2, false },
	{ "TETRA DMO channel: saved receive only", "p25 dpmr dlmode:nxdn ok 5 up up up ok down down ok ok ok", "long:ok", "writes=1 saved_kind=13", 1, true },
	{ "AUTO channel: saved receive only", "p25 dpmr dlmode:nxdn ok 5 up up up ok down down ok ok ok ok", "long:ok", "writes=1 saved_kind=11", 1, true },
	{ "TETRA: frequency typed", "tetra:idle", "4 3 3 5", "screen=tetra shows=433.5", 4, false },
#endif
	// The status strip's USB word (#58): IP as a network adapter, with the link arrows once the computer has it up,
	// none on serial
	{ "1 USB network: IP on the strip, no link arrows", "usbnet:on", "", "shows=IP nomarkafter=IP", 0, false },
	{ "1 USB network brought up by the PC: the link arrows", "usbnet:up", "", "shows=IP markafter=IP", 0, false },
	{ "1 USB serial again: no word", "usbnet:on", "usbnet:off", "hides=IP", 0, false },
	{ "1 USB network: the PC brings the link up, the arrows appear", "usbnet:on", "usbnet:up", "markafter=IP", 0, false },
	{ "1 USB network: the link goes down, the arrows go", "usbnet:up", "usbnet:on", "shows=IP nomarkafter=IP", 0, false },
	{ "1 USB network: SCAN wins the strip's word", "usbnet:on", "ok 6 1", "scanning=1 shows=SCAN hides=IP", 3, false },
	{ "Tools omits Hotspot, USB network and Single-freq repeater", "", "ok 6",
	  "screen=tools hides=Hotspot hides=USB_network hides=Single-freq_repeater", 2, false },
#if CONFIG_RSSI_GRAPH
	{ "RSSI graph from Tools", "", "ok 6 up ok rssi:-113 expect:screen=rssi-graph expect:shows=-113 up ok rssi:-72",
	  "screen=rssi-graph shows=-72 shows=10_s shows=Auto", 6, false },
	{ "RSSI graph shows a gap for unavailable measurements", "ok 6 up ok rssi:-113", "rssi:0",
	  "screen=rssi-graph shows=--_dBm", 0, false },
	{ "RSSI graph exits with Back", "ok 6 up ok", "back", "screen=tools", 1, false },
#endif
	{ "Tools shortcut 3 is reserved", "ok 6", "3", "screen=tools toast=No_item", 1, false },
	{ "Tools shortcut 4 is reserved", "ok 6", "4", "screen=tools toast=No_item usbnet=0", 1, false },
	{ "Tools shortcut 5 is reserved", "ok 6", "5", "screen=tools toast=No_item", 1, false },
	{ "2 zone 2 positions away", "", "ok 4 down down ok", "zone=2 screen=home", 5, false },
	{ "3 one-shot TG, 2nd in picker", "", "tt down ptt", "txid=91 txpriv=0", 3, false },
	{ "3 one-shot typed TG 3100", "", "3 1 0 0 ptt", "txid=3100 txpriv=0", 5, false },
	{ "3 permanent TG", "", "tt down long:ok", "talk=91 writes=1", 4, true },
	{ "4 reply in the window", "call:9991234,91,g", "ptt", "txid=91", 1, false },
	{ "4 call back after the window", CALLER, "ctx ptt", "txid=91", 2, false },
	{ "4 3rd station in Recent", "call:9991234,91,g call:9995678,3100,g call:9992222,93,g wait:11000",
	  "ok 3 down down ptt", "txid=91", 5, false },
	{ "5 private call by name", "", "5 6 3 ptt", "txid=9991234 txpriv=1", 4, false },
	{ "5 private call by ID", "", "9 9 9 9 9 9 9 down ptt", "txid=9999999 txpriv=1", 9, false },
	{ "6 canned reply to last caller", CALLER, "ctx 3 ok", "sent=1 text=OK", 4, false },
	{ "6 canned to contact by name", "", "5 6 3 ctx 3 ok", "sent=1 text=OK", 6, false },
	{ "6 custom message opens editor", "", "5 6 3 ctx 3 down down down down ok",
	  "screen=message-text", 10, false },
	{ "6 custom message sends typed text", "", "5 6 3 ctx 3 down down down down ok 4 4 wait:1100 4 4 4 ok",
	  "sent=1 text=HI screen=home", 16, false },
#if CONFIG_LANG_ES
	{ "6 preset sends in selected language", "ok 7 2 up ok down ok long:back", "5 6 3 ctx 3 down ok",
	  "sent=1 text=En_camino", 7, false },
#endif
	{ "7 read message, banner up", "msg:9991234,Meet_at_the_north_lot", "ctx", "screen=message", 1, false },
	{ "7 read message later", "msg:9991234,Meet_at_the_north_lot wait:9000", "ok 2 ok", "screen=message", 3, false },
	{ "7 short message has no Full message", "msg:9991234,Meet_at_the_north_lot wait:9000 ok 2 ok", "",
	  "focus=Reply hides=Full_message", 0, false },
#if CONFIG_ZONE_SHARE
	// An offer's banner has no timer: it waits for #, BACK or the offer's end (zone-share.md 5.2)
	{ "zone offer banner still up a minute later", "zoneoffer:9991234", "wait:60000", "shows=Zone_from", 0, false },
	{ "zone offer banner opens a minute later", "zoneoffer:9991234 wait:60000", "ctx", "shows=Import", 1, false },
	{ "zone offer banner hidden with Back", "zoneoffer:9991234", "back", "banner=none screen=home", 1, false },
	{ "zone offer banner goes with the offer", "zoneoffer:9991234 wait:5000", "zoneexpire", "banner=none", 0, false },
	{ "zone offer banner hidden with Back on a menu", "zoneoffer:9991234 ok", "back", "banner=none screen=hub", 1, false },
	{ "zone offer banner goes when Tools opens the offer", "zoneoffer:9991234", "ok 6 0", "banner=none shows=Import", 3,
	  false },
	// Trunked channels whose system isn't set up here: dimmed in the preview, said after the import (and in the offer's
	// text, where the screen has room for it)
	{ "zone offer preview marks a trunked channel", "zoneoffer:9991234 ctx 2", "up", "shows=ystem", 1, false },
	{ "zone import result names trunked channels", "zoneoffer:9991234 ctx", "1", "shows=trunked", 1, false },
#endif
	{ "8 radio check last caller", CALLER, "ctx 4", "checks=1", 2, false },
	{ "8 radio check by name", "", "5 6 3 ctx 4", "checks=1", 5, false },
	{ "9 power one step", "", "quick 1 back", "power=8 screen=home", 3, false },
	{ "9 squelch 2 steps (FM)", "down", "quick 2 up up back", "sq=7 screen=home", 5, false },
	{ "10 privacy", "", "quick 6 back", "privacy=1 screen=home", 3, false },
	{ "Clear DMR voice is marked on Home", "", "", "markafter=DMR", 0, false },
	{ "Voice lock on Home with a cipher key", "cipher:ready", "", "markafter=DMR", 0, false },
	{ "No voice lock with a missing cipher key", "cipher:missing", "", "nomarkafter=DMR hides=Priv", 0, false },
	{ "Voice lock and ENC during a DMR over", "cipher:ready", "pttdown", "shows=ENC markbefore=TS1", 1, false },
	{ "Basic privacy shows its lock on Home", "", "quick 6 back", "shows=Priv markafter=DMR", 3, false },
	{ "Basic privacy shows the TX lock", "quick 6 back", "pttdown", "shows=ENC markbefore=TS1", 1, false },
	{ "Digi voice sent in the clear has no TX lock", "", "pttdown", "hides=ENC nomarkbefore=TS1", 1, false },
	{ "DMR decrypted RX marks the caller", "", "rx:9991234,201,a", "markbefore=Joe hides=Encrypted:", 0, false },
	{ "Encrypted DMR RX does not inherit the channel clear marker", "", "rx:9991234,201,e", "nomarkbefore=Joe shows=Encrypted:", 0, false },
	{ "DMR encrypted RX without a usable cipher warns", "cipher:ready", "rx:9991234,201,e", "nomarkbefore=Joe shows=Encrypted:", 0, false },
	{ "DMR clear RX ignores the transmit key", "cipher:ready", "rx:9991234,201,g", "nomarkbefore=Joe hides=Encrypted:", 0, false },
#if CONFIG_TONE_SCAN
	{ "11 tone search opens on FM", "down tone-search", TOOLS_LAST_EXISTING " ok", "screen=tonescan shows=Search_CTCSS", 4 + CONFIG_RSSI_GRAPH + CONFIG_APRS_MAP, false },
	{ "11 tone search shows the detected DCS code", "down tone-search " TOOLS_LAST_EXISTING " ok", "down ok",
	  "screen=tonescan shows=D023I", 2, false },
#endif
	{ "11 scan start (Tools > Scan)", "", "ok 6 1", "scanning=1", 3, false },
	{ "11 extended RX appears in Tools", "extended-bands " TOOLS_LAST_EXISTING, "",
	  "screen=tools shows=RX_past_bands shows=On", 3, false },
	{ "11 extended RX turns off in Tools", "extended-bands " TOOLS_LAST_EXISTING, "ok",
	  "screen=tools shows=RX_past_bands shows=Off", 4, false },
	{ "11 extended RX Tools choice survives restart", "extended-bands " TOOLS_LAST_EXISTING " ok reboot " TOOLS_LAST_EXISTING, "",
	  "screen=tools shows=RX_past_bands shows=Off", 6, false },
	{ "11 extended RX turns back on in Tools", "extended-bands " TOOLS_LAST_EXISTING " ok", "ok",
	  "screen=tools toast=Receive_only._Sensitivity_not_rated", 5, false },
	{ "11 extended RX On choice survives restart", "extended-bands " TOOLS_LAST_EXISTING " ok ok reboot " TOOLS_LAST_EXISTING, "",
	  "screen=tools shows=RX_past_bands shows=On", 7, false },
	{ "11 zone scan speed opens from Tools", "", TOOLS_LAST_EXISTING " ok",
	  "screen=group shows=Zone_scan_speed shows=Empty-channel_dwell shows=20_ms shows=Resume_after_call", 4 + CONFIG_RSSI_GRAPH + CONFIG_APRS_MAP, false },
	{ "11 zone scan speed survives a restart", TOOLS_LAST_EXISTING " ok ok", "reboot " TOOLS_LAST_EXISTING,
	  "screen=tools shows=Zone_scan_speed shows=25_ms", 3 + CONFIG_RSSI_GRAPH + CONFIG_APRS_MAP, false },
	{ "11 scan resume delay is saved", TOOLS_LAST_EXISTING " ok down ok",
	  "reboot " TOOLS_LAST_EXISTING " ok", "screen=group shows=Resume_after_call shows=3_s",
	  4 + CONFIG_RSSI_GRAPH + CONFIG_APRS_MAP, false },
#if CONFIG_VFO && CONFIG_SCAN
	{ "11 VFO scan low uses the tuned frequency", "ok 4 up ok " TOOLS_LAST_EXISTING " up", "ok",
	  "screen=tools focus=Scan_low shows=146.520", 1, false },
	{ "11 VFO scan high uses the tuned frequency", "ok 4 up ok " TOOLS_LAST_EXISTING, "ok",
	  "screen=tools focus=Scan_high shows=146.520", 1, false },
	{ "11 VFO scan high can be cleared", "ok 4 up ok " TOOLS_LAST_EXISTING " ok", "long:ok",
	  "screen=tools focus=Scan_high shows=Auto hides=146.520", 1, false },
#endif
	{ "11 nuisance skip", "ok 6 1", "ctx 1", "pos=4 scanning=1", 2, false },
	{ "11 scan stop", "ok 6 1", "back", "scanning=0", 1, false },
	{ "N2UGS Hub: 8 is Scan, one press", "", "ok 8", "screen=home scanning=1", 2, false },
	{ "N2UGS Hub: Scan again stops it", "ok 8", "ok 8", "scanning=0", 2, false },
	{ "N2UGS Hub: 9 is APRS", "", "ok 9", "screen=aprs", 2, false },
	{ "N2UGS Hub: 7 is still Settings", "", "ok 7", "screen=settings", 2, false },
	// W2WFP (docs/spec/w2wfp.md 18.6): a zone set to a scan list scans it, and the strip names it, P on a priority stop
	{ "W scan of a zone set to a list", "scanlist:County", "ok 6 1", "scanning=1 scanlist=County scanpri=0", 3, false },
	// N2UGS: Home shows the zone and SCANNING until a stop holds a signal; the codeplug can ask for each channel, or the
	// start channel
	{ "N2UGS scan: Home says SCANNING", "goch:1 ok 6 1 scanstop:2", "scanstop:3", "scanning=1 pos=3 shows=SCANNING hides=COUNTY", 1, false },
	{ "N2UGS scan: ... while a stop is probed", "goch:1 ok 6 1 scanstop:2", "scanstop:3,1", "shows=SCANNING hides=COUNTY", 1, false },
	{ "N2UGS scan: ... after the call too", "goch:1 ok 6 1 scanstop:2", "scanstop:3,3", "shows=COUNTY hides=SCANNING", 1, false },
	{ "N2UGS scan: SCANNING for the value older codeplugs stored", "scanshow:1 goch:1 ok 6 1 scanstop:2", "scanstop:3", "shows=SCANNING hides=COUNTY", 1, false },
	{ "N2UGS scan: each channel", "scanshow:2 goch:1 ok 6 1 scanstop:2", "scanstop:3", "scanning=1 pos=3 shows=COUNTY hides=Base", 1, false },
	{ "N2UGS scan: a call shows its channel", "goch:1 ok 6 1 scanstop:2", "scanstop:3,2", "scanning=1 pos=3 shows=COUNTY hides=SCANNING", 1, false },
	{ "N2UGS scan: static display, searching", "scanshow:0 goch:1 ok 6 1 scanstop:2", "scanstop:3", "scanning=1 pos=3 shows=Base hides=COUNTY", 1, false },
	{ "N2UGS scan: static display, a call", "scanshow:0 goch:1 ok 6 1 scanstop:2", "scanstop:3,2", "scanning=1 pos=3 shows=COUNTY hides=Base", 1, false },
	// N2UGS: stopping a scan that is still searching goes back to the channel it started on; on a call it stays there
	{ "N2UGS scan: Back while searching", "goch:1 ok 6 1 scanstop:3", "back", "scanning=0 pos=1", 1, false },
	{ "N2UGS scan: Back on a call", "goch:1 ok 6 1 scanstop:3,2", "back", "scanning=0 pos=3", 1, false },
	{ "N2UGS scan: the scan key stops it, searching", "goch:1 scankey scanstop:3", "scankey", "scanning=0 pos=1", 1, false },
	{ "N2UGS scan: the scan key stops it, on a call", "goch:1 scankey scanstop:3,2", "scankey", "scanning=0 pos=3", 1, false },
	{ "N2UGS scan: the Scan tile stops it, searching", "goch:1 ok 8 scanstop:3", "ok 8", "scanning=0 pos=1", 2, false },
	{ "N2UGS scan: Stay here stays", "goch:1 ok 6 1 scanstop:3", "ctx 2", "scanning=0 pos=3", 2, false },
	{ "W scan: a priority stop", "scanlist:County,P", "ok 6 1", "scanning=1 scanlist=County scanpri=1", 3, false },
	// Dual watch (docs/ux/dual-watch.md): on in a few presses, PTT on the selected channel, the other one press away
#if CONFIG_DSTAR
	{ "D-STAR receive and activity history in Dual Watch", "dstar chkind:3,dstar quick 7 dlmode:dstar",
	  "fmrx expect:livecaller=D-STAR fmrxend", "dual=1 calls=1 histcaller=D-STAR", 0, false },
#endif
	{ "11 dual watch: start, B the next channel", "", "quick 7", "dual=1 sel=A pos=3 bpos=4 screen=home", 2, false },
	{ "Dual watch: retain A transmit privacy while tuned to B", "quick 7 ctx 3 5 ok tune:a cipher:ready",
	  "tune:b cipher:missing", "dual=1 sel=A dualtxlock=10", 0, false },
	{ "Dual watch: mark the decrypted caller on A", "quick 7 tune:a", "rx:9991234,201,a",
	  "dualrxlock=10 hides=Encrypted:", 0, false },
	{ "Dual watch: warn encrypted receive without a key", "quick 7 tune:a cipher:ready", "rx:9991234,201,e",
	  "dualrxlock=00 dualrxblocked=10 hides=Joe", 0, false },
	{ "11 dual watch: start, then B by number", "", "quick 7 ctx 3 5 ok", "dual=1 sel=A pos=3 bpos=5 screen=home", 6, false },
	{ "11 dual watch: again with the last B", "quick 7 ctx 3 5 ok back back", "quick 7", "dual=1 sel=A", 2, false },
	{ "11 dual watch: B in another zone", "", "quick 7 ctx 1 zone+", "dual=1 sel=B bzone=1 screen=home", 5, false },
	{ "11 dual watch: B on the VFO", "", "quick 7 ctx 1 vfokey", "dual=1 bvfo=1 sel=B", 5, false },
#if CONFIG_NXDN
	{ "11 dual watch: the NXDN VFO keeps its mode label", "nxdn vfokey dlmode:nxdn vfokey quick 7 ctx 1 vfokey",
	  "wait:1000", "dual=1 bvfo=1 sel=B shows=VFO_NXDN hides=VFO_FM", 0, false },
#endif
#if CONFIG_YSF
	{ "YSF VFO is labeled in dual watch", "vfokey dlmode:ysf vfokey quick 7 ctx 1 vfokey",
	  "wait:1000", "dual=1 bvfo=1 sel=B shows=YSF hides=FM", 0, false },
#endif
	{ "11 dual watch: talk on B from #", "quick 7 ctx 3 5 ok", "ctx 1", "dual=1 sel=B uipos=5", 2, false },
	{ "11 dual watch: the A/B key", "quick 7 ctx 3 5 ok", "abkey", "dual=1 sel=B", 1, false },
	{ "11 dual watch: PTT keeps it on", "quick 7 ctx 3 5 ok ctx 1", "pttdown wait:1000 pttup wait:1000", "dual=1 sel=B pos=5", 2, false },
	{ "11 dual watch: Up moves the selected", "quick 7 ctx 3 5 ok", "up", "dual=1 sel=A pos=4", 1, false },
	{ "11 dual watch: stop stays on B", "quick 7 ctx 3 5 ok ctx 1", "back back", "dual=0 pos=5", 2, false },
	// One Back press says how to stop it; it goes on. A second one later is a first press again
	{ "11 dual watch: one Back keeps it", "quick 7 ctx 3 5 ok", "back", "dual=1 toast=Press_Back_again", 1, false },
	{ "11 dual watch: Back, later Back", "quick 7 ctx 3 5 ok", "back wait:2500 back", "dual=1 toast=Press_Back_again", 2,
	  false },
	// Back clears the selected channel's changes first, then asks
	{ "11 dual watch: Back undoes changes first", "quick 7 ctx 3 5 ok quick 2 back", "back", "dual=1 temporary=0 toast=Changes_undone",
	  1, false },
	{ "11 dual watch: quick 7 stops it", "quick 7 ctx 3 5 ok", "quick 7", "dual=0 pos=3", 2, false },
	{ "11 dual watch: a quick setting keeps it on", "down quick 7 ctx 3 5 ok", "quick 8 back", "dual=1 sel=A", 3, false },
	{ "11 dual watch, two receivers: a call on each", "receivers:2 quick 7 ctx 3 5 ok",
	  "rxa:9991234,91,g wait:300 rxb:9997777,3100,g wait:300", "dual=1 sel=A rx=A calls=0", 0, false },
	{ "11 dual watch, two receivers: A's call ends", "receivers:2 quick 7 ctx 3 5 ok",
	  "rxa:9991234,91,g wait:300 rxb:9997777,3100,g wait:300 rxaend wait:300", "dual=1 rx=B calls=1 last=A", 0, false },
	{ "11 dual watch, two receivers: talk on B", "receivers:2 quick 7 ctx 3 5 ok rxb:9997777,3100,g wait:300 rxbend",
	  "ctx 1", "dual=1 sel=B last=B uipos=5", 2, false },
	{ "11 dual watch: long SK2", "quick 7 ctx 3 5 ok back back", "long:user2", "dual=1 sel=A bpos=5", 1, false },
	{ "11 dual watch: Tools > Scan, a zone scan instead", "quick 7 ctx 3 5 ok", "ok 6 1", "dual=0 scanning=1", 3, false },
	{ "11 dual watch: the last B after power off", "quick 7 ctx 3 5 ok back back reboot", "quick 7", "dual=1 sel=A bpos=5",
	  2, false },
	// Settings > Advanced > Hardware (last row): OK steps a choice without storing ("*"), holding OK stores it
	{ "S hardware options open", "hwopt", "ok 7 up ok up ok", "screen=hwopt shows=Not_set", 6, false },
	{ "S hardware option stepped, not stored", "hwopt ok 7 up ok up ok", "ok ok", "shows=V2*", 2, false },
	{ "S hardware option stored on hold", "hwopt ok 7 up ok up ok", "ok long:ok", "toast=Stored:_restart hides=V1*", 2, false },
	{ "S stepping another row drops the first", "hwopt ok 7 up ok up ok ok", "down ok", "shows=Not_set shows=On*", 2, false },
	// An option the radio still needs (board_hwopt_pending): the home screen says what and where, until it is stored
	{ "S unset hardware option on the home screen", "hwopt", "wait:1000", "screen=home shows=Set:_Board_revision", 0, false },
	{ "S stored hardware option leaves the home screen", "hwopt ok 7 up ok up ok ok long:ok", "long:back",
	  "screen=home hides=Set:_Board_revision", 1, false },
	{ "S freq trim opens its page", "trim", "ok 7 up ok up ok", "screen=freq-trim shows=440_MHz shows=144_MHz", 9, false },
	{ "S freq trim: Down steps 0.1 ppm at once", "trim ok 7 up ok up ok", "down down",
	  "set77=-200 shows=-0.2 shows=-88_Hz", 2, false },
	{ "S freq trim: # 4 5 OK types -4.5 ppm", "trim ok 7 up ok up ok", "ctx 4 5 ok",
	  "set77=-4500 shows=-1980_Hz screen=freq-trim", 4, false },
	{ "S freq trim: # flips the sign", "trim ok 7 up ok up ok up up", "ctx", "set77=-200", 1, false },
	{ "S freq trim: BACK takes a digit back", "trim ok 7 up ok up ok 1 2", "back ok", "set77=100", 2, false },
	{ "S freq trim: past 10.0 ppm is refused", "trim ok 7 up ok up ok 1 0", "1", "toast=Up_to_10.0", 1, false },
	{ "S freq trim: OK leaves", "trim ok 7 up ok up ok", "ok", "screen=group shows=Freq_trim", 1, false },
	{ "S no freq trim without the hook", "", "ok 7 up ok", "hides=Freq_trim", 4, false },
#if CONFIG_BACKLIGHT_TEST
	// Settings > Advanced > Backlight tests, under Diagnostics. The sim's display has the raw hooks (4096 counts, three
	// rates, 7324 Hz standard), so the compare value page comes first
	{ "S backlight tests", "", "ok 7 up ok down down down ok", "screen=bltest shows=CV", 8, false },
	{ "S backlight tests: digits set the value", "ok 7 up ok down down down ok", "2 1 3 7", "shows=CV_2137", 4, false },
	{ "S backlight tests: # applies fewer digits", "ok 7 up ok down down down ok", "5 0 ctx", "shows=CV_50", 3, false },
	{ "S backlight tests: Up steps 50", "ok 7 up ok down down down ok 2 1 3 7", "up", "shows=CV_2187", 1, false },
	{ "S backlight tests: OK to brightness", "ok 7 up ok down down down ok", "ok", "shows=Brightness", 1, false },
	{ "S backlight tests: OK to the rate", "ok 7 up ok down down down ok", "ok ok", "shows=PWM_rate", 2, false },
	{ "S backlight tests: BACK leaves", "ok 7 up ok down down down ok", "back", "screen=group", 1, false },
#endif
	// Settings > Display > Language, the last row (i18n.h; set78 = UI_SET_LANGUAGE, 'e' << 8 | 's' = 25971 Spanish,
	// 'e' << 8 | 'n' = 25966 English picked; 0 never picked)
	{ "S language list", "", "ok 7 2 up ok", "screen=language shows=English", 5, false },
#if CONFIG_LANG_ES
	{ "S language: Spanish", "", "ok 7 2 up ok down ok", "set78=25971 screen=group shows=Idioma", 7, false },
	// A long banner title breaks before the station's name, also at a name that holds the word (" de ")
	{ "S language: a banner keeps the name whole", "ok 7 2 up ok down ok back back back", "privcall:9991500,Maria_de_la_Cruz",
	  "shows=Llamada_privada shows=Maria_de_la_Cruz", 0, false },
	{ "S language: back to English", "ok 7 2 up ok down ok", "ok up ok", "set78=25966 shows=Language", 3, false },
#else
	{ "S language not in this build: dimmed", "", "ok 7 2 up ok down ok",
	  "set78=0 toast=Not_in_this_build screen=language", 7, false },
#endif
#if CONFIG_BCAST_FM
	{ "S FM broadcast step on a radio with the receiver", "bcast", "ok 7 3 down down down down", "shows=FM_broadcast_step",
	  7, false },
	{ "Broadcast FM with RX past bands off", "bcast " TOOLS_LAST_EXISTING, "", "shows=RX_past_bands shows=Off", 0, false },
	{ "Broadcast FM tunes with RX past bands off", "bcast ok 4 up ok", "1 0 5 7 ok",
	  "screen=home freq=105700000 mode=fm shows=Broadcast_FM", 5, false },
	{ "Broadcast FM needs a receiver", "ok 4 up ok", "0 8 8 1 ok", "freq=146520000 hides=Broadcast_FM", 5, false },
	{ "Broadcast FM does not enable unrelated bands", "bcast ok 4 up ok", "2 2 2 ok", "freq=146520000", 4, false },
	{ "Broadcast FM tunes with RX past bands on", "bcast " TOOLS_LAST_EXISTING " ok long:back ok 4 up ok", "0 8 8 1 ok",
	  "screen=home freq=88100000 mode=fm shows=Broadcast_FM", 5, false },
	{ "Broadcast FM steps to the next station", BCAST_881, "up", "freq=88300000", 1, false },
	{ "Broadcast FM can use a 100 kHz step", BCAST_881 " ok 7 3 down down down down ok long:back", "up",
	  "freq=88200000", 1, false },
	{ "Broadcast FM denies PTT", BCAST_881, "pttdown", "shows=Broadcast:_receive_only tx=0", 1, false },
	{ "Broadcast FM scan uses the VFO", BCAST_881, "ok 6 1", "scanning=1", 3, false },
#if CONFIG_CHANNEL_EDIT
	{ "Broadcast FM saves a receive-only station", BCAST_881, "ok 5 ok long:ok",
	  "writes=1 saved_rxonly_hz=88100000 toast=Saved_as_channel_41", 4, true },
#endif
#endif
	{ "11 dual watch talk back on", "", "ok 7 3 down down down down down down ok", "shows=Dual_watch_talk_back", 13,
	  false },
	{ "11 dual watch: anonymous DMR sync does not become a call", TALK_BACK, "tune:b rx:0,0,g rxend wait:300",
	  "dual=1 sel=A calls=0 hides=DMR_call", 0, false },
	{ "11 dual watch talk back: a call on B", TALK_BACK, "tune:b call:9991234,91,g wait:4000", "dual=1 sel=B", 0,
	  false },
	{ "11 dual watch talk back: then back on A", TALK_BACK, "tune:b call:9991234,91,g wait:4000 wait:11000",
	  "dual=1 sel=A", 0, false },
	{ "11 dual watch talk back: # 1 goes back at once", TALK_BACK "tune:b call:9991234,91,g wait:4000", "ctx 1",
	  "dual=1 sel=A", 2, false },
	// A reply target lapses with its window: B's pane shows B's own talk group once the receiver has gone back to A
	{ "11 dual watch: no stale reply target on B", "quick 7 ctx 3 5 ok wait:3000",
	  "tune:b call:9991234,91,g tune:a call:9997777,3100,g wait:4000", "dual=1 sel=A hides=World", 0, false },
	// B on the VFO, selected before the receiver has been there (a new selection doesn't retune): digits are a frequency
	{ "11 dual watch: digits on B the VFO, receiver on A", "quick 7 ctx 1 vfokey wait:3000 tune:a", "1 4",
	  "dual=1 sel=B bvfo=1 entry=14", 2, false },
	// Stopped with B selected, the radio stays on B: the next start keeps the pair (A the channel it is on)
	{ "11 dual watch: again after a stop on B", "quick 7 ctx 1 back back", "quick 7", "dual=1 sel=A apos=4 bpos=3", 2,
	  false },
	{ "11 dual watch: again after a stop on B and power off", "quick 7 ctx 1 back back reboot", "quick 7",
	  "dual=1 sel=A apos=4 bpos=3", 2, false },
	{ "11 dual watch: again on the last B's channel", "quick 7 back back up", "quick 7", "dual=1 sel=A apos=4 bpos=3", 2,
	  false },
	{ "11 dual watch key on and off", "quick 7 ctx 3 5 ok back back", "dualkey", "dual=1", 1, false },
	// Changes and requests act on the selected channel wherever the receiver is, and stay with it over hops
	{ "11 dual watch: power goes to the selected", "quick 7 ctx 3 5 ok tune:b", "quick 2 back", "dual=1 sel=A pos=3 temporary=1",
	  3, false },
	{ "11 dual watch: the screens show the selected", "quick 7 ctx 3 5 ok quick 2 back tune:b", "",
	  "dual=1 pos=5 temporary=0 uipos=3 uitemp=1", 0, false },
	{ "11 dual watch: changes kept over hops", "quick 7 ctx 3 5 ok quick 2 back", "tune:b tune:a", "pos=3 temporary=1", 0,
	  false },
	{ "11 dual watch: talk target for the selected", "quick 7 tune:b", "tt", "dual=1 screen=picker", 1, false },
	{ "11 dual watch: VFO entry over a hop", "quick 7 ctx 1 vfokey", "1 4 6 tune:a 5", "dual=1 sel=B bvfo=1 entry=1465",
	  4, false },
	{ "11 dual watch: set B VFO frequency while A is tuned", "quick 7 ctx 1 vfokey tune:a", "1 4 6 5 5 0 0 ok wait:1000",
	  "dual=1 sel=B bvfo=1 bfreq=146550000 screen=home", 8, false },
	{ "11 dual watch: # sets B VFO frequency", "quick 7 ctx 1 vfokey tune:a expect:sel=B expect:screen=home expect:bvfo=1", "1 4 6 5 5 0 0 expect:entry=1465500 ctx wait:1000",
	  "dual=1 sel=B bvfo=1 bfreq=146550000 screen=home entry=none", 8, false },
	{ "11 dual watch: B VFO shows typed frequency", "quick 7 ctx 1 vfokey tune:a", "1 4 6 5",
	  "dual=1 sel=B entry=1465 showsraw=146.5__", 4, false },
	{ "11 dual watch: B VFO shows a deleted digit", "quick 7 ctx 1 vfokey tune:a", "1 4 6 5 back",
	  "dual=1 sel=B entry=146 showsraw=146.___", 5, false },
#if CONFIG_YSF
	{ "YSF caller on Large text Home", "ok 7 2 down down down down down ok long:back dlmode:ysf ysfrx:K1ABC", "",
	  "screen=home shows=K1ABC", 0, false },
#endif
	{ "11 dual watch: Large text shows typed B VFO frequency", "ok 7 2 down down down down down ok long:back quick 7 ctx 1 vfokey",
	  "1 4 6 5", "dual=1 sel=B entry=1465 showsraw=146.5__", 4, false },
	// Up / Down with nothing to step to says why
	{ "11 dual watch: one channel in the zone", "zonesize:1,1 quick 7 ctx 1 zone+", "up",
	  "dual=1 sel=B toast=Only_one_channel", 1, false },
	{ "11 dual watch: the zone's other channel is A", "zonesize:0,2 quick 7 ctx 1", "up",
	  "dual=1 sel=B apos=1 bpos=2 toast=No_other_channel_here", 1, false },
	// Nothing ends it but the user: a channel change from elsewhere becomes the selected channel or selects the other
	{ "11 dual watch: a channel from elsewhere", "quick 7 ctx 3 5 ok", "dlpos:7 wait:1000", "dual=1 sel=A apos=7 bpos=5",
	  0, false },
	{ "11 dual watch: the other channel from elsewhere", "quick 7 ctx 3 5 ok", "dlpos:5 wait:1000",
	  "dual=1 sel=B apos=3 bpos=5 toast=Talking_on_B", 0, false },
	// The debug link: its stop is the user's (the watch stays off); A or B selected there is followed, and a channel it
	// sets after that goes to that one
	{ "11 dual watch: started by the debug link", "", "dldual:5 wait:1000", "dual=1 sel=A bpos=5 toast=Dual_watch_on", 0,
	  false },
	{ "11 dual watch: started by the debug link, a channel for B", "dldual:5 wait:1000", "dlsel:b wait:200 dlpos:7 wait:1000",
	  "dual=1 sel=B bpos=7", 0, false },
	{ "11 dual watch: started by the debug link, then its stop", "dldual:5 wait:1000", "dlstop wait:1500", "dual=0", 0,
	  false },
	// Started again right after its stop (before START_GRACE_MS): the UI takes it on, so the B change goes on watching
	{ "11 dual watch: the debug link's stop, then its start", "dldual:5 wait:1000 dlstop wait:100",
	  "dldual:5 dlsel:b wait:100 dlpos:7 wait:1000", "dual=1 sel=B bpos=7", 0, false },
	{ "11 dual watch: stopped by the debug link", "quick 7 ctx 3 5 ok", "dlstop wait:1500",
	  "dual=0 pos=3 toast=Dual_watch_off:_on_A", 0, false },
	{ "11 dual watch: stopped by the debug link on B", "quick 7 ctx 3 5 ok ctx 1", "dlstop wait:1500",
	  "dual=0 pos=5 toast=Dual_watch_off:_on_B", 0, false },
	{ "11 dual watch: B selected by the debug link", "quick 7 ctx 3 5 ok", "dlsel:b wait:500",
	  "dual=1 sel=B toast=Talking_on_B", 0, false },
	{ "11 dual watch: B selected and a channel at once", "quick 7 ctx 3 5 ok", "dlsel:b dlpos:7 wait:1000",
	  "dual=1 sel=B apos=3 bpos=7", 0, false },
	{ "11 dual watch: a channel for B from the debug link", "quick 7 ctx 3 5 ok", "dlsel:b wait:200 dlpos:7 wait:1000",
	  "dual=1 sel=B apos=3 bpos=7", 0, false },
	{ "11 dual watch: Zones menu sets the selected", "quick 7 ctx 3 5 ok", "ok 4 down ok wait:1000",
	  "dual=1 sel=A azone=1 apos=1 bzone=0 bpos=5", 4, false },
	{ "11 dual watch: after hotspot mode", "quick 7 ctx 3 5 ok", "hotspot:on wait:1000 hotspot:off wait:1000",
	  "dual=1 sel=A apos=3 bpos=5", 0, false },
	{ "11 dual watch: a codeplug write", "quick 7 ctx 3 5 ok", "cpwrite wait:1000", "dual=1 sel=A apos=4 bpos=6 pos=4", 0,
	  false },
	{ "11 dual watch: B deleted", "quick 7 ctx 3 5 ok", "cpdel:5 wait:1000", "dual=0 pos=3 toast=Dual_watch_off:_on_COUNTY",
	  0, false },
	// It comes back at power on, as it was
	{ "11 dual watch: back after power off", "quick 7 ctx 3 5 ok reboot wait:1000", "", "dual=1 sel=A apos=3 bpos=5", 0,
	  false },
	{ "11 dual watch: back with B selected", "quick 7 ctx 3 5 ok ctx 1 reboot wait:1000", "", "dual=1 sel=B apos=3 bpos=5",
	  0, false },
	{ "11 dual watch: off stays off", "quick 7 ctx 3 5 ok back back reboot wait:1000", "", "dual=0", 0, false },
	// The VFO key and Copy to VFO act on the selected channel
	{ "11 dual watch: VFO key", "quick 7 ctx 3 5 ok", "vfokey", "dual=1 sel=A avfo=1 bpos=5", 1, false },
	{ "11 dual watch: VFO key back", "quick 7 ctx 3 5 ok vfokey", "vfokey", "dual=1 sel=A avfo=0 apos=3 bpos=5", 1, false },
	// Each channel has its own VFO: with B on one, the VFO key takes A to the other (apos / bpos: which VFO, 1 or 2)
	{ "11 dual watch: VFO key, B the VFO", "quick 7 ctx 1 vfokey ctx 1", "vfokey",
	  "dual=1 sel=A avfo=1 apos=2 bvfo=1 bpos=1", 1, false },
	{ "11 dual watch: VFO key, B the VFO, and back", "quick 7 ctx 1 vfokey ctx 1 vfokey", "vfokey",
	  "dual=1 sel=A avfo=0 apos=3 bvfo=1 bpos=1", 1, false },
	{ "11 dual watch: Copy to VFO", "quick 7 ctx 3 5 ok", "quick 4 wait:1000", "dual=1 sel=A avfo=1 bpos=5", 2, false },
	{ "11 dual watch: Copy to VFO, B the VFO", "quick 7 ctx 1 vfokey ctx 1", "quick 4 wait:1000",
	  "dual=1 sel=A avfo=1 apos=2 bvfo=1 bpos=1", 2, false },
	// The A/B key only switches; off, it says how to start
	{ "11 dual watch: A/B with the watch off", "", "abkey", "dual=0 pos=3 toast=Turn_on_dual_watch_first", 1, false },
	// The zone keys move the selected channel to another zone; the watch goes on
	{ "11 dual watch: next zone moves A", "quick 7 ctx 3 5 ok", "zone+", "dual=1 sel=A azone=1 apos=1 bzone=0 bpos=5 toast=A_zone:_Simplex", 1, false },
	{ "11 dual watch: previous zone moves B", "quick 7 ctx 3 5 ok ctx 1", "zone-", "dual=1 sel=B bzone=2 bpos=1 azone=0 apos=3", 1, false },
	{ "11 dual watch: home zone", "quick 7 ctx 3 5 ok zone+ zone+", "homekey", "dual=1 azone=0 apos=1 bzone=0 bpos=5", 1, false },
	// The first channel of the zone is the other pane's: the next one
	{ "11 dual watch: the zone's first channel is A", "down down quick 7 ctx 3 5 ok ctx 1 zone+", "homekey",
	  "dual=1 sel=B azone=0 apos=1 bzone=0 bpos=2", 1, false },
	{ "11 dual watch: the zone key on the VFO", "quick 7 ctx 1 vfokey ctx 1 ctx 1", "zone+", "dual=1 sel=B bvfo=0 bzone=0 bpos=1", 1, false },
	{ "11 dual watch: Up/Down on zone moves the selected", "ok 7 8 down down ok long:back quick 7 ctx 3 5 ok", "up",
	  "dual=1 azone=1 bzone=0", 1, false },
#if CONFIG_CHANNEL_LIST
	// task-flows.md 12 says 3: the VFO row is first but Channels opens on the current zone (flow 2), so one Up
	{ "C channels: every channel", "", "ok 5", "screen=channels focus=3_", 2, false },
	{ "C a channel's settings", "", "ok 5 ok", "screen=channel", 3, false },
	// The channel's last rows are Tune to this ch, Share channel to... (with zone sharing) and Save as new channel: Ups from
	// the first row (lists wrap)
#if CONFIG_ZONE_SHARE
#define CE_SHARE_UP	" up"
#define CE_SHARE_PRESS	1
#else
#define CE_SHARE_UP	""
#define CE_SHARE_PRESS	0
#endif
	{ "C go to it from its settings", "ok 5 down down ok", "up up" CE_SHARE_UP " ok", "screen=home pos=5",
	  3 + CE_SHARE_PRESS, false },
#if CONFIG_ZONE_SHARE
	// Share channel to... sends the channel by its number, then the editor stays (zone-share.md 7)
	{ "C share channel to... from its settings", "ok 5 down down ok", "up up ok", "shows=Share_To zs_sends=0", 3,
	  false },
	{ "C the channel goes, back in its settings", "ok 5 down down ok up up ok", "ok",
	  "screen=channel zs_sends=1 zs_one=1 zs_zone=65535 zs_pos=5", 1, false },
#endif
#endif
#if CONFIG_CHANNEL_EDIT
	// task-flows.md 21 and 22 (ui.md 2.1). On channel 3 (DMR) the timeslot is the ninth row, the TX contact the tenth
	{ "21 timeslot of the channel in use, saved", "", "ok 5 ok down down down down down down down down ok long:ok", "writes=1 toast=Saved_channel_3",
	  13, true },
	{ "21 TX contact opens the picker", "ok 5 ok down down down down down down down down down", "ok", "screen=chpick shows=TX_Contact", 1, false },
	{ "21 a change asks before discarding", "ok 5 ok down down down down down down down down ok", "back", "screen=discard shows=Unsaved_Changes", 1, false },
	{ "21 keep editing", "ok 5 ok down down down down down down down down ok back", "ok", "screen=channel", 1, false },
	{ "21 discard goes back to Channels", "ok 5 ok down down down down down down down down ok back", "down ok", "screen=channels", 2, false },
	{ "21 the name opens text entry", "ok 5 ok", "ok", "screen=text", 1, false },
	// Back deletes in text entry, and leaves once the field is empty (principles 4's one exception)
	{ "21 Back deletes in text entry", "ok 5 ok ok 4 6", "back", "screen=text focus=COUNTY_DMRG", 1, false },
	{ "21 Back on an empty name leaves", "ok 5 ok ok", "back back back back back back back back back back back",
	  "screen=channel", 11, false },
	// Text entry (ui.md 2.1): * deletes, multi-tap letters move on with another key, # cycles ABC -> 123 -> abc
	{ "21 * deletes the name", "ok 5 ok ok", "quick quick quick quick quick quick quick quick quick quick long:7", "focus=7 screen=text", 11, false },
	{ "21 a name by multi-tap", "ok 5 ok ok quick quick quick quick quick quick quick quick quick quick", "9 2 2 2 7 7 7 2", "focus=WCRA", 8, false },
	{ "21 # to digits", "ok 5 ok ok quick quick quick quick quick quick quick quick quick quick", "ctx 3 1 3", "focus=313", 4, false },
	{ "21 # twice to lower case", "ok 5 ok ok quick quick quick quick quick quick quick quick quick quick", "ctx ctx 4 4 4", "focus=i", 5, false },
	{ "21 more presses: digit, then lower case", "ok 5 ok ok quick quick quick quick quick quick quick quick quick quick", "2 2 2 2 2", "focus=a", 5, false },
	{ "21 1 cycles punctuation", "ok 5 ok ok quick quick quick quick quick quick quick quick quick quick", "1 1 1 1", "focus=,", 4, false },
	{ "21 a slow * deletes, no key lock", "ok 5 ok ok 4 6", "long:quick", "focus=COUNTY_DMRG locked=0", 1, false },
	{ "21 a held digit types itself", "ok 5 ok ok quick quick quick quick quick quick quick quick quick quick", "long:7", "focus=7", 1, false },
	{ "22 new from current settings, saved", "", "ok 5 up up up ok long:ok",
	  "writes=1 toast=Saved_as_channel_41", 7, true },
	// The channel editor's rules (ui.md 2.1). Channel 1 is an FM repeater (146.940, TX 600 kHz below), channel 3 DMR
	// simplex; on channel 3 the own ID is row 12 and the TX time-out row 17
	{ "E new RX keeps the repeater offset", "ok 5 up up ok down down down", "ok 1 4 7 0 0 ok",
	  "shows=147.000 shows=146.4 shows=600_kHz", 7, false },
	{ "E new RX in another band: simplex", "ok 5 up up ok down down down", "ok 4 4 6 0 0 0 ok",
	  "shows=446.000 hides=445.4 hides=-600", 8, false },
	{ "E new RX: an offset off the bands makes it simplex", "ok 5 up up ok down down down", "ok 1 3 6 0 0 ok",
	  "shows=136.000 hides=135.4 hides=-600", 7, false },
	{ "E RX in a receive-only band: RX only, saved", "ok 5 up up ok down down down", "ok 1 2 1 5 0 0 ok long:ok",
	  "writes=1", 9, true },
	{ "E RX in a receive-only band: RX only and FM before the save", "ok 5 up up ok down down down", "ok 1 2 1 5 0 0 ok down down down",
	  "shows=FM shows=RX_only shows=Yes", 11, false },
	// DMR goes wherever FM goes but a listen band (ui.md 2.1). Without AM receive the air band is a receive-only band
	// like any other: a DMR channel there stays DMR, RX only. With AM it is a listen band: AM, never DMR
	{ "E a DMR channel's RX in a receive-only band: DMR, RX only, saved", "ok 5 ok down down down",
	  "ok 1 2 1 5 0 0 ok long:ok", "shows=121.500 hides=FM toast=Saved_channel_3 writes=1", 9, true },
	{ "E on a radio with AM: a DMR channel's air band RX makes it AM", "am ok 5 ok down down down", "ok 1 2 1 5 0 0 ok",
	  "shows=121.500 shows=AM hides=Color_code", 8, false },
	{ "E on a radio with AM: an air band RX makes the Mode AM", "am ok 5 up up ok down down down", "ok 1 2 1 5 0 0 ok",
	  "shows=121.500 shows=AM hides=FM", 8, false },
	{ "E on a radio with AM: OK on the Mode row keeps it AM", "am ok 5 up up ok down down down ok 1 2 1 5 0 0 ok up",
	  "ok", "toast=Air_band:_receive_only shows=AM hides=FM hides=Color_code hides=RX_CTCSS", 1, false },
#if CONFIG_DSTAR
	{ "D-STAR stored channel shows fixed width in Quick", "dstar dlmode:dstar",
	  "quick 8 expect:toast=D-STAR_bandwidth_is_fixed wait:4000", "mode=dstar vfo=0 screen=quick shows=6.25k hides=12.5k", 2, false },
	{ "D-STAR VFO shows fixed width in Quick", "dstar vfokey dlmode:dstar",
	  "quick 8 expect:toast=D-STAR_bandwidth_is_fixed wait:4000", "mode=dstar vfo=1 screen=quick shows=6.25k hides=12.5k", 2, false },
	{ "D-STAR is selectable in a stored channel", "dstar ok 5 ok down down", "ok",
	  "focus=Mode shows=D-STAR hides=Color_code hides=RX_CTCSS", 1, false },
	{ "D-STAR can save a stored channel", "dstar ok 5 ok down down ok", "long:ok",
	  "writes=1 toast=Saved_channel_3 shows=D-STAR", 1, true },
	{ "D-STAR channel editor offers hotspot routing", "dstar ok 5 ok down down ok", "down down down",
	  "focus=RPT2 shows=URCALL shows=RPT1 shows=CQCQCQ shows=DIRECT", 3, false },
	{ "D-STAR channel editor refuses only one repeater field", "dstar ok 5 ok down down ok down down",
	  "ok 2 long:1 3 0 2 2 ok long:ok", "writes=0 toast=Check_URCALL,_RPT1_and_RPT2", 9, true },
	{ "D-STAR channel editor saves and reloads hotspot routing", "dstar ok 5 ok down down ok down",
	  "ok 3 3 ok down ok 2 long:1 3 0 2 2 ok down ok 2 long:1 3 0 4 ok long:ok back ok down down down down down",
	  "writes=1 focus=RPT2 shows=A1D", 30, true },
#endif
	// The Mode row steps FM, AM (where the radio receives it), DMR, P25, NXDN 4800, NXDN 9600. A DMR channel (3) goes on
	// to P25 and NXDN; each keeps its own rows; saved, it is the stored channel in that mode
#if CONFIG_P25 && CONFIG_NXDN
	{ "M DMR channel's mode to P25", "p25 nxdn ok 5 ok down down", "ok", "focus=Mode shows=P25 shows=NAC hides=Color_code", 1,
	  false },
	{ "M DMR channel's mode to NXDN 4800", "p25 nxdn ok 5 ok down down", "ok ok",
	  "focus=Mode shows=NXDN_4800 shows=RAN hides=Timeslot", 2, false },
	{ "M DMR channel's mode to NXDN 9600", "p25 nxdn ok 5 ok down down", "ok ok ok", "shows=NXDN_9600", 3, false },
	{ "M DMR channel's mode to FM", "p25 nxdn ok 5 ok down down", "ok ok ok ok", "shows=FM hides=Color_code hides=NAC", 4,
	  false },
	{ "M DMR channel made P25: saved", "p25 nxdn ok 5 ok down down ok", "long:ok", "writes=1 toast=Saved_channel_3 shows=P25", 1,
	  true },
	{ "M DMR channel made NXDN 9600: saved", "p25 nxdn ok 5 ok down down ok ok ok", "long:ok",
	  "writes=1 toast=Saved_channel_3 shows=NXDN_9600", 1, true },
#endif
	// An FM channel (1): DMR next; with AM receive, AM first, a receive-only channel with no TX or tones
	{ "M FM channel's mode to DMR", "ok 5 up up ok down down", "ok", "focus=Mode shows=DMR hides=Bandwidth", 1,
	  false },
	{ "M on a radio with AM: an FM channel's mode to AM", "am ok 5 up up ok down down", "ok",
	  "focus=Mode shows=AM hides=RX_CTCSS hides=Power hides=Color_code", 1, false },
	{ "M on a radio with AM: AM then DMR", "am ok 5 up up ok down down ok", "ok", "focus=Mode shows=DMR hides=AM", 1,
	  false },
	{ "M on a radio with AM: an FM channel made AM, saved", "am ok 5 up up ok down down ok", "long:ok",
	  "writes=1 toast=Saved_channel_1 shows=AM", 1, true },
#if CONFIG_P25 && CONFIG_NXDN
	{ "M on a radio with AM: a DMR channel's mode round to AM", "am p25 nxdn ok 5 ok down down", "ok ok ok ok ok",
	  "focus=Mode shows=AM hides=Color_code", 5, false },
#endif
	// With no P25 or NXDN radio the row goes FM, AM, DMR
	{ "M on a radio with AM: a DMR channel goes to FM then AM", "am ok 5 ok down down", "ok ok",
	  "focus=Mode shows=AM hides=Color_code", 2, false },
	{ "E RX refuses a digit no band starts with", "ok 5 up up ok down down down", "ok 2", "toast=Bands:", 2, false },
	{ "E RX needs the MHz digits", "ok 5 up up ok down down down", "ok 1 4 ok", "toast=Type_at_least screen=channel",
	  4, false },
	{ "E own ID refuses a digit past 16777215", "ok 5 ok down down down down down down down down down down down",
	  "ok 1 6 7 7 7 2 1 6", "toast=IDs_go_up shows=1677721", 9, false },
	{ "E own ID: Back takes back a digit", "ok 5 ok down down down down down down down down down down down",
	  "ok 5 5 5 1 back ok", "shows=555 hides=5551", 7, false },
	{ "E own ID: at most 8 digits", "ok 5 ok down down down down down down down down down down down",
	  "ok 0 0 0 0 0 0 0 0 0 0", "shows=00000000 hides=000000000", 11, false },
	// How a CTCSS transmission ends (radio-features.md 3.3b): channel 1, a row under the TX tone while that is CTCSS
#define CE_FM_TAIL	"ok 5 up up ok down down down down down down down down down down"
	{ "E CTCSS tail: off by default", CE_FM_TAIL, "", "shows=CTCSS_tail shows=Off", 0, false },
	{ "E CTCSS tail: 180 degrees", CE_FM_TAIL, "ok", "shows=180\xB0", 1, false },
	{ "E CTCSS tail: 120 degrees", CE_FM_TAIL, "ok ok", "shows=120\xB0", 2, false },
	{ "E CTCSS tail: 55 Hz, saved", CE_FM_TAIL, "ok ok ok long:ok", "toast=Saved_channel shows=55_Hz writes=1", 4, true },
	{ "E CTCSS tail: round to off", CE_FM_TAIL, "ok ok ok ok", "hides=55_Hz hides=180", 4, false },
	{ "E CTCSS tail: no row without a CTCSS TX tone", CE_FM_TAIL " up", "ok 0 2 3 ok", "hides=CTCSS_tail", 5, false },
	{ "E a DMR channel has no CTCSS tail", "ok 5 ok", "", "hides=CTCSS_tail", 0, false },
#if CONFIG_MDC1200
	// An FM channel's signaling ID (radio-features.md 3.8): channel 1, the ID type on row 14. MDC-1200 brings the rows
	// for when it is sent and the ID, typed in hex as a P25 NAC (the knob steps the last digit through 0-F)
#define CE_FM_ID	"ok 5 up up ok down down down down down down down down down down down down down"
	{ "E FM ID type: off, no rows for it", CE_FM_ID, "", "shows=ID_type hides=Send_ID hides=Own_ID hides=MDC-1200", 0, false },
	{ "E FM ID type MDC-1200: its rows appear", CE_FM_ID, "ok down down",
	  "shows=MDC-1200 shows=Send_ID shows=Own_ID shows=None", 3, false },
	{ "E FM ID type off again: the rows go", CE_FM_ID, "ok ok", "hides=MDC-1200 hides=Send_ID", 2, false },
	{ "E FM send ID: at start", CE_FM_ID " ok down", "ok", "shows=At_start", 1, false },
	{ "E FM send ID: at end", CE_FM_ID " ok down", "ok ok", "shows=At_end", 2, false },
	{ "E FM send ID: both, then off", CE_FM_ID " ok down", "ok ok ok", "shows=Start_and_end", 3, false },
	{ "E MDC ID typed, the knob steps a letter", CE_FM_ID " ok down down", "ok 1 0 down 2 3 ok", "shows=1F23", 7, false },
	{ "E MDC ID: Back takes back a hex digit", CE_FM_ID " ok down down", "ok 1 0 down back 2 ok", "shows=0012", 7, false },
	{ "E MDC ID: at most 4 digits", CE_FM_ID " ok down down", "ok 1 2 3 4 5", "shows=1234 hides=12345", 6, false },
	{ "E MDC ID, sent at start and end, saved", CE_FM_ID " ok down ok ok ok down", "ok 1 2 3 4 ok long:ok",
	  "toast=Saved_channel shows=1234 shows=Start_and_end writes=1", 7, true },
	{ "E a DMR channel has no FM ID rows", "ok 5 ok", "", "hides=ID_type hides=Send_ID", 0, false },
	{ "E FM decode IDs: off, then on", CE_FM_ID " ok down down down", "ok", "shows=Decode_IDs shows=On", 1, false },
	// The ID heard on an FM channel that decodes MDC-1200, as a P25 channel's last caller
	{ "1 MDC-1200: the last ID heard and how long ago", "mdc:idle", "", "shows=Last_ID_0644 shows=s_ago", 0, false },
	// (under the meter where the activity area has two lines; the smallest displays show the meter alone)
	{ "1 MDC-1200: receiving, the last ID line gives way", "mdc:rx", "", "shows=-82_dBm hides=Last_ID", 0, false },
	{ "1 MDC-1200: nothing heard yet", "mdc:quiet", "", "hides=Last_ID hides=0644", 0, false },
#endif
	{ "E time-out in steps of 15", "ok 5 ok down down down down down down down down down down down down down down down "
	  "down", "ok 7 ok", "toast=Not_changed", 3, false },
	{ "E time-out spinner", "ok 5 ok down down down down down down down down down down down down down down down down",
	  "ok up up ok", "shows=30_s", 4, false },
#if CONFIG_SUBTONE
	// Channel 1's RX tone is row 9 (none), its TX tone row 10 (100.0): the spinner walks the standard tone list
	{ "E RX tone spinner from none", "ok 5 up up ok down down down down down down down down", "ok up ok",
	  "shows=67.0", 3, false },
	{ "E TX tone spinner, Up", "ok 5 up up ok down down down down down down down down down", "ok up ok",
	  "shows=103.5 hides=100.0", 3, false },
	{ "E TX tone spinner, Down", "ok 5 up up ok down down down down down down down down down", "ok down ok",
	  "shows=97.4", 3, false },
	// Digits type the tone: CTCSS with the last digit the tenths, whole Hz under 60; a leading 0 types a DCS code
	{ "E RX tone typed, tenths", "ok 5 up up ok down down down down down down down down", "ok 8 8 5 ok", "shows=88.5 writes=0", 5, false },
	{ "E RX tone typed, whole Hz", "ok 5 up up ok down down down down down down down down", "ok 6 7 ok", "shows=67.0", 4, false },
	{ "E TX tone typed over the stored one", "ok 5 up up ok down down down down down down down down down", "ok 1 3 1 8 ok", "shows=131.8 hides=100.0", 6, false },
	{ "E TX tone shows the digits as typed", "ok 5 up up ok down down down down down down down down down", "ok 8 8", "shows=88.0", 3, false },
	{ "E RX tone typed DCS", "ok 5 up up ok down down down down down down down down", "ok 0 2 3 ok", "shows=D023N", 5, false },
	{ "E DCS refuses digits past 7", "ok 5 up up ok down down down down down down down down", "ok 0 2 8", "toast=DCS_codes_use shows=D2", 4, false },
	{ "E DCS not on the list is refused", "ok 5 up up ok down down down down down down down down", "ok 0 7 7 7 ok", "toast=Not_a_DCS_code", 6, false },
	{ "E CTCSS out of range is refused", "ok 5 up up ok down down down down down down down down", "ok 9 9 9 9 ok", "toast=CTCSS_goes", 6, false },
	{ "E BACK takes a tone digit back", "ok 5 up up ok down down down down down down down down", "ok 8 8 5 back ok", "shows=88.0", 6, false },
	{ "E the knob steps on from a typed tone", "ok 5 up up ok down down down down down down down down", "ok 8 8 5 up ok", "shows=91.5", 6, false },
#endif
#if CONFIG_YSF
	{ "E stored YSF saves without a TX contact", "chkind:3,ysf ok 5 ok", "ok long:7 ok long:ok",
	  "toast=Saved_channel_3 writes=1 shows=YSF", 4, true },
#endif
#if CONFIG_DSTAR
	{ "E stored D-STAR saves without a TX contact", "dstar chkind:3,dstar ok 5 ok", "ok long:7 ok long:ok",
	  "toast=Saved_channel_3 writes=1 shows=D-STAR", 4, true },
#endif
#if CONFIG_M17
	{ "E stored M17 saves without a TX contact", "chkind:3,m17 ok 5 ok", "ok long:7 ok long:ok",
	  "toast=Saved_channel_3 writes=1 shows=M17", 4, true },
#endif
	{ "E DMR needs a TX contact to save", "ok 5 ok down down down down down down down down down", "ok up ok long:ok",
	  "toast=Pick_a_TX writes=0", 4, false },
	// The contact is whom PTT calls: an RX only channel saves without one (row 6 is RX only, the contact row stays 9)
	{ "E DMR RX only saves without a TX contact", "ok 5 ok down down down down down down", "ok down down down ok up ok long:ok",
	  "toast=Saved_channel_3 writes=1", 8, true },
	// A radio with no transmit band ("rxonly") keeps a DMR channel that is RX only, as any radio does in a receive-only
	// band. Channel 3 is DMR on 453.625, its RX only row is 6
	{ "E no transmit band: DMR needs RX only", "rxonly ok 5 ok", "long:ok down down down down down down",
	  "toast=TX_can't_transmit writes=0 focus=RX_only", 7, false },
	{ "E no transmit band: DMR RX only, saved", "rxonly ok 5 ok down down down down down down", "ok long:ok",
	  "toast=Saved_channel_3 writes=1", 2, true },
	{ "E no transmit band: new RX keeps DMR, RX only", "rxonly ok 5 ok down down down", "ok 4 4 6 0 0 0 ok long:ok",
	  "toast=Saved_channel_3 writes=1 hides=FM shows=446.000", 9, true },
	{ "E no transmit band: DMR after the new RX", "rxonly ok 5 ok down down ok down", "ok 1 4 6 5 2 0 ok up ok long:ok",
	  "toast=Saved_channel_3 writes=1 hides=FM shows=146.520", 11, true },
	{ "E a name to save", "ok 5 ok ok quick quick quick quick quick quick quick quick quick quick", "ok long:ok",
	  "toast=Give_it_a_name writes=0", 2, false },
	{ "E nothing changed to save", "ok 5 ok", "long:ok", "toast=No_changes writes=0", 1, false },
	{ "E go to it asks for a save first", "ok 5 ok down down ok", "up up up up up" CE_SHARE_UP " ok",
	  "toast=Save_first screen=channel",
	  6 + CE_SHARE_PRESS, false },
#if CONFIG_ZONE_SHARE
	{ "E share asks for a save first", "ok 5 ok down down ok", "up up up up up ok",
	  "toast=Save_first screen=channel zs_sends=0", 6, false },
#endif
	{ "E saved: Back leaves without asking", "ok 5 ok down down ok", "long:ok back", "screen=channels writes=1", 2,
	  true },
	{ "E save as new takes the next free number", "ok 5 ok up ok", "ok", "toast=Saved_as_channel_42 writes=2", 1, true },
	{ "E the new channel is in the list", "ok 5 up up up ok long:ok", "back up", "focus=41_COUNTY_DMR_2", 2, true },
	{ "E new from the VFO is named by its frequency", "ok 4 up ok", "ok 5 ok", "shows=146.520 shows=41", 3, false },
#endif
#if CONFIG_CHANNEL_LIST
	{ "C go to it from the list", "ok 5 down", "ctx", "screen=home pos=4", 1, false },
#endif
	{ "12 into the VFO", "", "ok 4 up ok", "vfo=1 screen=home", 4, false },
	{ "12 VFO keypad accepts 50 MHz", "extended-bands ok 4 up ok", "0 5 0 0 0 0 ok",
	  "freq=50000000 vfo=1", 7, false },
	{ "12 VFO keypad keeps eight-digit 112 MHz", "extended-bands ok 4 up ok", "1 1 2 0 0 0 0 0 ok",
	  "freq=112000000 vfo=1", 9, false },
	{ "12 VFO keypad accepts 1120 MHz with nine digits", "extended-bands ok 4 up ok", "1 1 2 0 0 0 0 0 0 ok",
	  "freq=1120000000 vfo=1 shows=1120.000", 10, false },
	{ "12 VFO keypad tunes 851.0125 (800 MHz)", "extended-bands ok 4 up ok", "8 5 1 0 1 2 5 0 ok",
	  "freq=851012500 vfo=1 shows=851.012", 9, false },
	{ "12 VFO keypad tunes 935.5 (900 MHz)", "extended-bands ok 4 up ok", "9 3 5 5 ok",
	  "freq=935500000 vfo=1 shows=935.500", 5, false },
	{ "12 VFO keypad tunes 770.10625 (700 MHz)", "extended-bands ok 4 up ok", "7 7 0 1 0 6 2 5 ok",
	  "freq=770106250 vfo=1 shows=770.106", 9, false },
	{ "12 VFO keypad tunes 1100.0 with nine digits", "extended-bands ok 4 up ok", "1 1 0 0 0 0 0 0 0 ok",
	  "freq=1100000000 vfo=1 shows=1100.000", 10, false },
	// N2UGS: past the rated bands the board reads the synthesizer's lock; no lock is a warning on the home screen
	{ "12 past the bands: no lock warns on home", "extended-bands pll-unlock ok 4 up ok", "8 5 1 0 1 2 5 0 ok",
	  "freq=851012500 shows=No_lock_on_this_frequency", 9, false },
	{ "12 past the bands: Diagnostics shows the lock and RF section", "extended-bands pll-lock-b", "ok 6 7",
	  "screen=diag shows=synth_lock_rf_B", 3, false },
	{ "12 VFO GHz entry draws four MHz digits", "extended-bands ok 4 up ok", "1 1 2 0 0 0 0 0 0",
	  "entry=112000000 shows=1120.00000", 9, false },
	{ "12 VFO rejects a GHz frequency past 1120 MHz", "extended-bands ok 4 up ok", "1 1 2 0 0 0 0 0 1",
	  "toast=Bands:_16-1120 entry=11200000", 9, false },
	{ "12 446.000 in the VFO", "ok 4 up ok", "4 4 6 0 0 0 ok", "freq=446000000", 7, false },
	{ "13 lock", "", "long:quick", "locked=1", 1, false },
	{ "13 unlock", "long:quick", "long:quick", "locked=0", 1, false },
	{ "14 GPS details", "", "ok 6 2", "screen=gps", 3, false },
	{ "15 stop hotspot", "hotspot:on", "ok", "hotspot=0", 2, false },
	// Tile 4 on a channel copies it to the VFO (docs/spec/dmr-voice.md 2.2); the VFO's own tile 4 stays Mode
	// The VFO's TX freq tile (5 on FM, 6 on DMR, where a channel has Monitor / Privacy): Up / Down walk the band's
	// usual offsets out from Off; digits a TX frequency; a new RX in the same band keeps the offset
	{ "18 VFO split: Up adds the repeater offset", "ok 4 up ok", "quick 5 up ok",
	  "freq=146520000 txfreq=147120000 shows=+600k", 4, false },
	{ "18 VFO split: Down from Off subtracts it", "ok 4 up ok", "quick 5 down ok", "txfreq=145920000", 4, false },
	{ "18 VFO split: back to Off", "ok 4 up ok quick 5 up ok", "5 down ok", "txfreq=146520000 shows=Off", 3, false },
	{ "18 VFO split: a typed TX frequency", "ok 4 up ok", "quick 5 1 4 7 0 0 ok", "freq=146520000 txfreq=147000000",
	  8, false },
	{ "18 VFO split: BACK takes a digit back", "ok 4 up ok quick 5 1 4 7", "back", "screen=quick shows=14", 1, false },
	{ "18 VFO split: too few digits keep the editor", "ok 4 up ok quick 5 1 4", "ok",
	  "screen=quick toast=Type_at_least txfreq=146520000", 1, false },
	{ "18 VFO split: a new RX keeps the offset", "ok 4 up ok quick 5 up ok back", "1 4 6 0 0 0 ok",
	  "freq=146000000 txfreq=146600000", 7, false },
	{ "18 VFO split on 2 m: Up again 1 MHz", "ok 4 up ok", "quick 5 up up ok", "txfreq=147520000 shows=+1M", 5,
	  false },
	{ "18 VFO split: the hint says Up/Dn and the digits", "ok 4 up ok", "quick 5", "shows=Up/Dn shows=0-9", 2,
	  false },
	{ "18 VFO split: the typed TX frequency whole in the hint", "ok 4 up ok", "quick 5 1 4 7 0 2",
	  "shows=TX_147.02 shows=<TX>", 7, false },
	{ "18 VFO split on 70 cm: Up 5 MHz first", "ok 4 up ok 4 4 6 0 0 0 0 ok", "quick 5 up ok", "txfreq=451000000 shows=+5M", 4, false },
	{ "18 VFO split on 70 cm: Up again 7.6 MHz", "ok 4 up ok 4 4 6 0 0 0 0 ok", "quick 5 up up ok", "txfreq=453600000 shows=+7.6M", 5, false },
	{ "18 VFO split on 70 cm: Down twice -7.6 MHz", "ok 4 up ok 4 4 6 0 0 0 0 ok", "quick 5 down down ok", "txfreq=438400000", 5, false },
	{ "18 VFO split on 70 cm: the line stops at 1.6 MHz", "ok 4 up ok 4 4 6 0 0 0 0 ok", "quick 5 up up up up up ok",
	  "txfreq=447600000 shows=+1.6M", 8, false },
	{ "18 VFO split: a typed TX goes to the usual offset its way", "ok 4 up ok 4 4 6 0 0 0 0 ok quick 5 4 4 7 0 0 0 0 ok", "5 down ok",
	  "txfreq=441000000", 3, false },
	{ "18 VFO split: a new RX in another band is simplex", "ok 4 up ok quick 5 up ok back", "4 4 6 0 0 0 0 ok",
	  "freq=446000000 txfreq=446000000", 8, false },
	{ "18 VFO split: Home digits start fresh after Split", "ok 4 up ok quick 5 1 4 7 long:back", "1 4 6 0 0 0 ok",
	  "freq=146000000", 7, false },
	{ "18 VFO split on DMR: tile 6", "ok 4 up ok quick 4", "6 up ok", "mode=dmr txfreq=147120000", 3, false },
	{ "18 VFO split: transmitting shows the TX frequency", "ok 4 up ok quick 5 up ok back", "pttdown",
	  "shows=147.120", 1, false },
	{ "18 a channel keeps Monitor", "down", "quick 5", "hides=TX_freq hides=TXFreq txfreq=147660000", 2, false },
	{ "18 Copy to VFO from a DMR channel", "", "quick 4", "vfo=1 mode=dmr screen=home toast=Copied_to_VFO temporary=0",
	  2, false },
	{ "18 Copy to VFO from an FM channel", "down", "quick 4", "vfo=1 mode=fm freq=147060000 toast=Copied_to_VFO", 2,
	  false },
	{ "18 Copy to VFO: a temporary color code goes along", "quick 3 7 ok back", "quick 4", "vfo=1 cc=7 temporary=0",
	  2, false },
	{ "18 Copy to VFO: the talk target goes along", "tt down ok", "quick 4", "vfo=1 talk=91 temporary=0", 2,
	  false },
	{ "18 Copy to VFO: the channel is unchanged", "quick 3 7 ok back quick 4", "ok 4 ok", "vfo=0 cc=1 temporary=0",
	  3, false },
	{ "18 Copy to VFO writes no codeplug", "quick 3 7 ok back", "quick 4", "writes=0", 2, false },
	{ "19 hear all latched", "", "quick 5", "hearall=1", 2, false },
	{ "19 hear all off on BACK", "quick 5 back", "back", "hearall=0", 1, false },
	{ "19 hear all ends with the channel", "quick 5 back", "up", "hearall=0", 1, false },
	{ "21 VOX on (FM)", "down", "quick 6", "vox=1", 2, false },
	{ "21 VOX off again", "down quick 6", "6", "vox=0", 1, false },
	{ "21 monitor latch (FM)", "down", "quick 5", "monitor=1", 2, false },
	{ "3 focus follows the row", "", "tt down", "focusid=91", 2, false },
	{ "3 focus cleared on Home", "tt down", "long:back", "focusid=0", 1, false },
	{ "20 timeslot", "", "quick 2 back", "ts=2 screen=home", 3, false },
	{ "20 color code 7", "", "quick 3 7 ok", "cc=7", 4, false },
	{ "20 save to channel", "quick 2", "long:ok", "writes=1", 1, true },
	// Another firmware's codeplug: the first write asks first, Cancel the default (codeplug-native.md 2)
	{ "20 save over another firmware's codeplug asks", "foreign quick 2", "long:ok",
	  "screen=codeplug-foreign shows=Start_new writes=0", 1, false },
	{ "20 foreign codeplug: Cancel saves nothing", "foreign quick 2 long:ok", "ok", "writes=0 toast=Not_saved", 1, false },
	{ "20 foreign codeplug: Back cancels", "foreign quick 2 long:ok", "back", "writes=0 toast=Not_saved", 1, false },
	{ "20 foreign codeplug: Start new saves", "foreign quick 2 long:ok", "down ok", "writes=1 toast=New_codeplug", 2,
	  true },
	{ "20 foreign codeplug: Use anyway keeps it", "foreign quick 2 long:ok", "down down ok",
	  "writes=0 toast=Old_codeplug_kept", 3, false },
	{ "20 foreign codeplug: after Use anyway a save writes", "foreign quick 2 long:ok down down ok", "long:ok",
	  "writes=1", 1, true },
	{ "20 VFO Quick save explains itself", "ok 4 up ok", "quick 1 long:ok",
	  "vfo=1 toast=VFO_settings_save_automatically writes=0", 3, false },
	// Settings the radio core acts on reach it (ui_svc_apply), key presses ask for a key beep
	{ "S TX timeout to the radio", "", "ok 7 3 down ok", "radio_tot=300", 5, false },
	{ "S backlight time to the radio", "", "ok 7 2 down ok", "radio_backlight=60", 5, false },
	{ "S backlight dim only to the radio", "", "ok 7 2 down ok ok ok ok", "radio_backlight=-30", 8, false },
	{ "S key beep", "", "up", "beeps=1", 1, false },
	{ "S long press time to input", "", "ok 7 8 ok up ok", "longpress=700", 6, false },
	{ "S auto lock after 30 s", "ok 7 9 ok long:back", "wait:31000", "locked=1", 0, false },
	{ "S auto lock waits for keys", "ok 7 4 down down ok long:back", "wait:20000 up wait:20000", "locked=0", 1, false },
	// DMR repeater roaming (docs/spec/dmr-roaming.md 6.2): Tools 8
	{ "R roaming on for this zone", "", "ok 6 6 1", "roamzone=1 roam=1 toast=Roaming_on_for", 4, false },
	{ "R roaming off again", "ok 6 6 1", "1", "roamzone=0 roam=0 toast=Roaming_off", 1, false },
	{ "R roam now", "ok 6 6 1 long:back", "ok 6 6 2", "roams=1 screen=home toast=Moved_to", 4, false },
	{ "R lock to this site", "ok 6 6 1", "3", "roam=3 toast=Locked_to", 1, false },
	{ "R roam now ends the lock", "ok 6 6 1 3", "2", "roam=1 roams=1", 1, false },
	{ "R not on the VFO", "ok 4 up ok", "ok 6 6 1", "roamzone=0 toast=Roaming_works", 4, false },
	// The survey and beacon rows (set33 survey, set34 beacon interval, set36 wake probe): radio-wide, OK cycles
	{ "R site survey per site", "", "ok 6 6 4", "set33=2", 4, false },
	{ "R beacon interval", "", "ok 6 6 5", "set34=120 toast=Must_match", 4, false },
	{ "R wake probe on", "", "ok 6 6 7", "set36=1 toast=Wake_probe_on", 4, false },
	{ "T22 Home and undo", "quick 2 back ok 6", "long:back back", "screen=home temporary=0", 2, false },
	// Settings that act now (uifix). set<N> = ui_setting_t N: 7 theme, 31 privacy key type, 32 privacy key
	{ "S PTT on when locked (default)", "long:quick", "ptt", "tx=1 pttblock=0", 1, false },
	{ "S PTT off when locked", "ok 7 9 down ok long:back long:quick", "ptt",
	  "tx=0 pttblock=1 toast=PTT_is_off", 1, false },
	{ "S PTT back with the unlock", "ok 7 4 down down down ok long:back long:quick", "long:quick ptt",
	  "tx=1 pttblock=0", 2, false },
	{ "S Up/Down on Home: zone", "ok 7 8 down down ok long:back", "up", "zone=1 screen=home", 1, false },
	{ "S Up/Down on Home: talk target", "ok 7 8 down down ok ok long:back", "up", "talk=91 toast=Talking_to", 1,
	  false },
	{ "S Up/Down: back to the default", "ok 7 8 down down ok ok long:back up", "down", "talk=3100", 1, false },
	{ "S hear all by default", "ok 7 3 down down down down ok long:back", "up up", "hearall=1 pos=5", 2, false },
	{ "S hear all by default: BACK", "ok 7 3 down down down down ok long:back up up", "back", "hearall=0", 1, false },
	{ "S mic noise reduction off", "", "ok 7 up up ok down down down ok", "set70=0", 9, false },
	// Mic AGC on: Mic gain (the row above) shows "AGC", is dimmed and says why
	{ "S mic AGC on", "", "ok 7 up up ok down down ok", "set71=1 shows=AGC", 8, false },
	{ "S mic gain while AGC is on", "ok 7 up up ok down down ok", "up ok", "toast=Mic_AGC_sets set13=5", 2, false },
	// W2WFP (w2wfp.md 36): Settings > Audio, the group before Advanced: the microphone rows, then EQ and sensitivity
	{ "S audio group opens", "", "ok 7 up up ok", "screen=group shows=Mic_sensitivity shows=Medium", 5, false },
#if CONFIG_W2_AUDIO
	{ "S audio: EQ and receive sensitivity rows", "", "ok 7 up up ok down down down down down down",
	  "screen=group focus=Receive_sensitivity", 11, false },
#endif
	{ "S message tone", "", "msg:9991234,Hi", "beep=2", 0, false },
	// The own DMR ID (Settings > My radio, set76, the codeplug's): digits type it, OK saves, BACK takes the last digit
	// back and with none typed leaves it; 0 is refused
	{ "S DMR ID opens", "", "ok 7 0 ok", "screen=dmr-id shows=DMR_ID", 4, false },
#if CONFIG_DTMF_RX	// the row that clears a remote DTMF stun or kill comes before it
	{ "S About from My radio", "", "ok 7 0 down down ok", "screen=about shows=Build:", 6, false },
#else
	{ "S About from My radio", "", "ok 7 0 down ok", "screen=about shows=Build:", 5, false },
#endif
	{ "S DMR ID typed and saved", "ok 7 0 ok", "9 9 9 9 9 9 9 ok", "set76=9999999 toast=DMR_ID_saved", 8, false },
	{ "S DMR ID: BACK takes a digit back", "ok 7 0 ok", "3 1 back ok", "set76=3 toast=DMR_ID_saved", 4, false },
	{ "S DMR ID: BACK with none typed leaves it", "ok 7 0 ok 9 9 9 9 9 9 9 ok", "3 1 back back back",
	  "set76=9999999 screen=dmr-id shows=9999999", 5, false },
	{ "S DMR ID: OK with none typed leaves it", "ok 7 0 ok 9 9 9 9 9 9 9 ok", "ok ok", "set76=9999999 shows=9999999", 2,
	  false },
	{ "S DMR ID: the last own ID", "ok 7 0 ok", "1 6 7 7 6 4 1 5 ok", "set76=16776415 toast=DMR_ID_saved", 9, false },
	// Above 16776415 are the network's IDs: the digit that would go past it is refused, as the channel editor's Own ID
	{ "S DMR ID: past the last is refused", "ok 7 0 ok", "1 6 7 7 6 4 1 6", "toast=IDs_go_up", 8, false },
	{ "S DMR ID: the refused digit isn't kept", "ok 7 0 ok", "1 6 7 7 6 4 1 6 ok", "set76=1677641", 9, false },
	{ "S DMR ID 0 is refused", "ok 7 0 ok 3 1 ok", "0 ok", "set76=31 toast=IDs_start screen=dmr-id", 2, false },
	// Data services (Settings > Connections, the last row; set86 ARS server, set87 IP gateway, the codeplug's settings
	// area): typed as the DMR ID, 0 turns the service off
	{ "S data services opens", "", "ok 7 6 up ok", "screen=data-services shows=ARS_server shows=IP_gateway shows=Off", 5,
	  false },
	{ "S ARS server typed and saved", "ok 7 6 up ok", "3 1 0 0 9 9 9 ok", "set86=3100999 toast=Saved shows=3100999", 8,
	  false },
	{ "S IP gateway typed and saved", "ok 7 6 up ok", "down 3 1 0 0 5 0 0 ok", "set87=3100500 set86=0 toast=Saved", 9,
	  false },
	{ "S ARS server 0 turns it off", "ok 7 6 up ok 3 1 ok", "0 ok", "set86=0 shows=Off", 2, false },
	{ "S ARS server: BACK with none typed leaves it", "ok 7 6 up ok 3 1 ok", "3 back back", "set86=31 screen=data-services",
	  3, false },
	{ "S ARS server: past the last ID is refused", "ok 7 6 up ok", "1 6 7 7 6 4 1 6", "toast=IDs_go_up", 8, false },
	// My radio's names (the codeplug's radio name and boot lines): OK types the row's text, OK saves it
	{ "S radio name opens text entry", "ok 7 0 ok", "down ok", "screen=text", 2, false },
	{ "S radio name typed and saved", "ok 7 0 ok down ok", "2 ok", "screen=dmr-id toast=Saved writes=1 shows=Q0TESTA", 2, true },
	{ "S boot line 2 typed and saved", "ok 7 0 ok down down down ok", "2 ok", "screen=dmr-id toast=Saved writes=1 shows=Jamie_ThompsonA", 2,
	  true },
	{ "S preview the edited boot text", "ok 7 0 ok down down down ok 2 ok", "down ok",
	  "screen=splash-preview shows=Q0TEST shows=Jamie_ThompsonA writes=1", 2, true },
	{ "S leave the boot preview", "ok 7 0 ok down down down down ok", "back", "screen=dmr-id", 1, false },
	{ "S the boot splash uses the saved text", "ok 7 0 ok down down down ok 2 ok", "reboot splash",
	  "shows=Q0TEST shows=Jamie_ThompsonA", 0, true },
	{ "S digits on a name row type no ID", "ok 7 0 ok down", "3 1",
	  "screen=dmr-id focus=Radio_name toast=No_item_with_that_number", 2, false },
	// Vibrate (Settings > Sound, radio-features.md 4.1): ui_vibe_t 0 message, 1 call, 2 emergency
	{ "S vibrate on a message", "", "msg:9991234,Hi", "vibes=1 vibe=0", 0, false },
	{ "S ring and vibrate on a call alert", "", "alert:91", "beeps=1 beep=4 vibes=1 vibe=1", 0, false },
	{ "S vibrate on a private call", "", "privcall:91", "vibes=1 vibe=1", 0, false },
	{ "S vibrate on an emergency", "", "emergency:91", "vibes=1 vibe=2", 0, false },
	{ "S vibrate off", "ok 7 1 down down down down down down down down down down down ok long:back", "msg:9991234,Hi", "vibes=0 beep=2", 0,
	  false },
	{ "S low battery warning", "", "battery:14", "banner=Battery_14%", 0, false },
	// What reaches the user lights the screen; the radio's own traffic doesn't (radio_view_wakes covers the radio side)
	{ "S a message lights the screen", "", "msg:9991234,Hi", "wake=1", 0, false },
	{ "S a private call lights the screen", "", "privcall:91", "wake=1", 0, false },
	{ "S an emergency lights the screen", "", "emergency:91", "wake=1", 0, false },
	{ "S nothing new, no wake", "", "wait:1000", "wake=0", 0, false },
	{ "S privacy key typed", "", "ok 7 4 ok down ok 1 2 3 ok", "set31=1 set32=123", 10, false },
	{ "S privacy key out of range", "ok 7 4 ok down", "ok 3 0 0 ok", "toast=Not_changed set32=0", 5, false },
	{ "S privacy key needs a type", "ok 7 4 down", "ok", "toast=Pick_a_key", 1, false },
	{ "S number typed", "", "ok 7 3 down down ok 3 ok", "sq=5 set12=3", 8, false },
	{ "S voice prompts not built", "ok 7 1 down down down down down down down down down", "ok", "toast=Voice_prompts", 1, false },
	{ "S mode tile in the VFO", "ok 4 up ok", "quick 4", "toast=VFO:_DMR mode=dmr temporary=0 vfo=1", 2, false },
	{ "S VFO manual AM uses quick tile 4", "amvfo vfokey", "quick 4 4 4",
	  "toast=VFO:_AM_RX shows=AM_RX mode=fm vfo=1", 4, false },
	{ "S VFO manual AM cycles back to FM", "amvfo vfokey quick 4 4 4", "4",
	  "toast=VFO:_FM mode=fm vfo=1", 1, false },
	{ "S Copy to VFO key", "", "copykey", "vfo=1 screen=home toast=Copied_to_VFO", 1, false },
	{ "S Copy to VFO key, long press", "", "long:copykey", "vfo=1 toast=Copied_to_VFO", 1, false },
	{ "S Copy to VFO key in the VFO", "ok 4 up ok", "copykey", "vfo=1 toast=Already_in_VFO", 1, false },
	{ "S Copy to VFO: tile 4 in the VFO is Mode", "copykey", "quick 4 4", "toast=VFO:_FM mode=fm vfo=1", 3, false },
	{ "S VFO/MR key: channel to VFO and back", "", "vfokey vfokey", "vfo=0 toast=Back_to_channels", 2, false },
	{ "S VFO/MR key: into the VFO", "", "vfokey", "vfo=1", 1, false },
	// The VFO's step: Auto follows the width (12.5 kHz narrow, 25 kHz wide); one set in Settings > Talk stays
	{ "S VFO entry: OK tunes the typed frequency", "vfokey", "1 4 6 5 2 ok", "freq=146520000", 6, false },
	{ "S VFO entry: # tunes it too", "vfokey", "1 4 6 5 2 ctx", "freq=146520000", 6, false },
	{ "S VFO entry: # tunes it with a banner up", "vfokey msg:9991234,Meet_at_the_north_lot", "1 4 6 5 2 ctx",
	  "freq=146520000 screen=home", 6, false },
	{ "S VFO step: auto, wide", "vfokey", "up", "freq=146545000", 1, false },
	{ "S VFO step: auto, narrow", "vfokey quick 8 back", "up", "freq=146532500", 1, false },
	{ "S VFO step: 2.5 kHz", "ok 7 3 down down down ok long:back vfokey", "up", "freq=146522500", 1, false },
	// Page titles are in Title Case; the row that opens the page keeps its sentence case (ui.md 1)
	{ "S a group's title in Title Case", "", "ok 7 3", "screen=group shows=Talk_&_Listen hides=Talk_&_listen", 3, false },
	{ "S the group's row as it was", "", "ok 7", "screen=settings shows=Talk_&_listen", 2, false },
	// Quick settings in the FM VFO: tile 8 is Width, as on a channel
	{ "Q FM VFO: Width on 8", "vfokey", "quick 8", "toast=Bandwidth", 2, false },
	{ "S VFO mode back to FM", "ok 4 up ok quick 4 back", "quick 4 4", "toast=VFO:_FM mode=fm temporary=0", 3, false },
	// Digital modes appear before wrapping back to FM.
	{ "S VFO mode: DMR to P25", "p25 ok 4 up ok quick 4 back", "quick 4", "toast=VFO:_P25 mode=p25 temporary=0 vfo=1",
	  2, false },
	{ "S VFO mode: P25 back to FM", "p25 ok 4 up ok quick 4 back quick 4 back", "quick 4 4",
	  "toast=VFO:_FM mode=fm temporary=0", 3, false },
	{ "S VFO mode: DMR to NXDN", "nxdn ok 4 up ok quick 4 back", "quick 4", "toast=VFO:_NXDN48 mode=nxdn temporary=0 vfo=1",
	  2, false },
	{ "S VFO mode: P25 to NXDN", "p25 nxdn ok 4 up ok quick 4 back quick 4 back", "quick 4", "toast=VFO:_NXDN48 mode=nxdn",
	  2, false },
	{ "S VFO mode: NXDN48 to NXDN96", "nxdn ok 4 up ok quick 4 4 back", "quick 4", "toast=VFO:_NXDN96 mode=nxdn", 2, false },
	{ "S VFO mode: single YSF entry", "ok 4 up ok quick 4 back", "quick 4", "toast=VFO:_YSF mode=ysf", 2, false },
#if CONFIG_AIR_AES	// the AES tile needs an air-framed mode (config/features.mk)
	{ "S VFO P25: select a CPS AES key", "p25 vfokey quick 4 4 back", "quick 3 up ok", "vfoaes=4660", 4, false },
	{ "S VFO NXDN96: select KID zero", "nxdn vfokey quick 4 4 4 back", "quick 3 up ok", "vfoaes=0", 4, false },
	{ "S VFO DMR: select a CPS AES key", "vfokey quick 4 back", "quick 5 up up ok", "vfoaes=7", 5, false },
	{ "S VFO DMR: select a CPS AES-128 key", "vfokey quick 4 back", "quick 5 up up up ok", "vfoaes=354", 6, false },
	{ "S VFO DMR: AES-128 is distinct in Quick", "vfokey quick 4 back", "quick 5 up up up", "screen=quick shows=128 shows=98", 5, false },
#endif
	{ "S VFO mode: NXDN back to FM", "nxdn ok 4 up ok quick 4 back quick 4 back", "quick 4 4 4", "toast=VFO:_FM mode=fm",
	  4, false },
	{ "S VFO mode: P25 shows on the strip", "p25 ok 4 up ok quick 4 back quick 4 back", "", "mode=p25 screen=home shows=P25",
	  0, false },
	{ "S VFO DMR: color code 7", "ok 4 up ok quick 4 back", "quick 3 7 ok", "cc=7 temporary=0", 4, false },
	{ "S VFO DMR: timeslot 2", "ok 4 up ok quick 4 back", "quick 2 back", "ts=2 temporary=0", 3, false },
	{ "S VFO DMR: talk to a typed TG", "ok 4 up ok quick 4 back", "quick 8 down ok 3 1 0 0 ok", "talk=3100 temporary=0",
	  9, false },
	{ "S VFO DMR: the mode stays across a channel", "ok 4 up ok quick 4 back ok 4 ok", "ok 4 up ok", "mode=dmr vfo=1", 4,
	  false },
	{ "S scan in the VFO: the band", "ok 4 up ok", "ok 6 1", "toast=Scanning_the_band scanning=1", 3, false },
	{ "S scan on a channel: the zone", "", "ok 6 1", "toast=Scanning_Local_repeaters scanning=1", 3, false },
	{ "S message failed text", "", "", "screen=home", 0, false },
	// APRS (docs/spec/aprs.md 10): Tools 9, one row each
	{ "A APRS page", "", "ok 6 8", "screen=aprs", 3, false },
#if CONFIG_DMR_TRUNK
	// Trunked channels (dmr-trunking.md 12.4): "t3" makes channel 3 a channel of "County" and 5 one of "Metro", not set up
	{ "T a trunked channel names its system in the zone", "t3", "ok 4 ctx", "screen=zone shows=County", 3, false },
	{ "T a channel without its system is locked out", "t3 ok 4 ctx", "down down ok",
	  "screen=zone focus=05_Metro_DMR toast=System_not_set_up", 3, false },
	{ "T Home on a trunked channel: the system and Ready", "t3 dlpos:3", "", "screen=home shows=County shows=Ready hides=CC",
	  0, false },
	{ "T Home while hunting", "t3 dlpos:3 t3state:hunt", "", "screen=home shows=Searching", 0, false },
	{ "T Home on the fallback channel", "t3 dlpos:3 t3state:fallback", "", "screen=home shows=Fallback", 0, false },
	{ "T back on the system", "t3 dlpos:3 t3state:fallback", "t3state:back", "screen=home toast=Back_on_County", 0, false },
	{ "T Home on a channel without its system", "t3 dlpos:5", "", "screen=home shows=System_not_set_up", 0, false },
	// N2UGS: Up / Down on a listen-only trunked channel: all talkgroups, then each of its RX list alone
	{ "T Up/Down opens the talkgroups monitored", "t3 dlpos:3 t3solo", "down",
	  "screen=talkgroups shows=All_talkgroups shows=TG_3100_USA", 1, false },
	{ "T talkgroup list: the channel's own first, once", "t3 dlpos:3 t3solo", "down down ok",
	  "screen=home toast=Only:_TG_3100_USA", 3, false },
	{ "T talkgroup list: pick one to hear", "t3 dlpos:3 t3solo", "up up ok", "screen=home toast=Only:_TG_310_TAC_310",
	  3, false },
	{ "T talkgroup list: the one in use marked", "t3 dlpos:3 t3solo up up ok", "down", "screen=talkgroups shows=Now",
	  1, false },
	{ "T talkgroup list: back to all talkgroups", "t3 dlpos:3 t3solo up up ok", "down down ok",
	  "screen=home toast=All_talkgroups", 3, false },
	{ "T talkgroup list: Back changes nothing", "t3 dlpos:3 t3solo", "down up back", "screen=home toast=", 3, false },
	// Short data polling (dmr-trunking.md 7.6): an action on a person while on a trunked system, not elsewhere
	{ "T the actions on a person offer a poll, last", "t3 dlpos:3 9 9 9 1 2 3 4 ctx", "up",
	  "screen=actions shows=Poll_short_data", 1, false },
	{ "T no poll on a conventional channel", "9 9 9 1 2 3 4 ctx", "up", "screen=actions hides=Poll_short_data", 1, false },
	{ "T a poll sent", "t3 dlpos:3 9 9 9 1 2 3 4 ctx", "9", "screen=home toast=Polling_Q1ABC_Joe", 1, false },
	{ "T a poll with no answer", "t3 dlpos:3", "t3state:pollfail", "toast=Poll:_no_short_data", 0, false },
#if CONFIG_DMR_TRUNK_GW
	// Telephone calls through the PSTN gateway (dmr-trunking.md 7.6): a typed number on a trunked system, last in Find
	{ "T Find offers a phone call on a trunked system", "t3 dlpos:3", "5 5 5 1 2 3 4",
	  "screen=find shows=Phone_call_5551234 dial=", 7, false },	// typed, not chosen: the dial stays
	{ "T no phone call on a conventional channel", "", "5 5 5 1 2 3 4", "screen=find hides=Phone_call dial=", 7, false },
	{ "T PTT on the phone call row calls the gateway", "t3 dlpos:3 5 5 5 1 2 3 4", "up",
	  "focus=Phone_call focusid=16776896 dial=5551234", 1, false },
	{ "T OK on it talks to the gateway", "t3 dlpos:3 5 5 5 1 2 3 4", "up ok",
	  "screen=home talk=16776896 toast=Talking_to_5551234", 2, false },
	{ "T no actions on a phone call", "t3 dlpos:3 5 5 5 1 2 3 4 up", "ctx", "screen=find toast=No_actions", 1, false },
	{ "T a gateway call shows the caller's number", "t3 dlpos:3 t3state:follow t3cli:8005551212", "rx:16776896,1,p",
	  "shows=8005551212 hides=16776896", 0, false },
	{ "T a gateway call without a number", "t3 dlpos:3 t3state:follow", "rx:16776896,1,p",
	  "shows=Phone_line hides=16776896", 0, false },
#endif
#endif
	{ "A APRS RF keeps Home with a TX APRS pill", "", "aprstx",
	  "screen=home shows=TX_APRS shows=SENDING hides=144.390 hides=0:00 hides=left_of", 0, false },
	{ "A APRS RF returns to the channel", "aprstx", "aprsend",
	  "screen=home hides=TX_APRS hides=SENDING", 0, false },
	{ "A send position now", "", "ok 6 8 1", "aprs_sent=1 toast=Sending_position", 4, false },
	{ "A send without a callsign", "aprs:nocall", "ok 6 8 1", "aprs_sent=0 toast=Set_your_callsign", 4, false },
	{ "A beacons on", "", "ok 6 8 2", "aprs_auto=1 toast=Beacons_on", 4, false },
	{ "A beacons off again", "ok 6 8 2", "2", "aprs_auto=0 toast=Beacons_off", 1, false },
	{ "A next region", "", "ok 6 8 3", "aprs_region=1", 4, false },
	{ "A Brazil with an unset custom frequency", "ok 6 8 3 3 3 3 3", "3",
	  "aprs_region=7 shows=Brazil shows=145.57", 1, false },
	{ "A regions wrap after Brazil", "ok 6 8 3 3 3 3 3 3", "3", "aprs_region=0 shows=144.39", 1, false },
	{ "A regions with a custom frequency", "aprs:custom ok 6 8 3 3 3 3 3", "3", "aprs_region=6", 1, false },
	{ "A Brazil after a configured custom frequency", "aprs:custom ok 6 8 3 3 3 3 3 3", "3",
	  "aprs_region=7 shows=Brazil shows=145.57", 1, false },
	{ "A power as the channel", "ok 6 8", "down down down", "shows=As_channel aprs_power=0", 3, false },
	{ "A power of its own", "", "ok 6 8 4", "aprs_power=1", 4, false },
	{ "A path shows the default", "ok 6 8", "down down down down", "shows=WIDE1-1,WIDE2-1 aprs_path=2", 4, false },
	{ "A path: the next choice", "", "ok 6 8 5", "aprs_path=3 shows=WIDE2-1", 4, false },
	{ "A path: WIDE2-2 then none", "ok 6 8 5 5", "5", "aprs_path=0 shows=None", 1, false },
	{ "A path wraps to WIDE1-1", "ok 6 8 5 5 5", "5", "aprs_path=1", 1, false },
	{ "A interval", "", "ok 6 8 6", "aprs_interval=60", 4, false },
	{ "A SmartBeaconing", "", "ok 6 8 7", "aprs_smart=1", 4, false },
	{ "A send via DMR", "", "ok 6 8 8", "aprs_via=1", 4, false },
	// Settings > Location: what every position report sends (the position service; ui_position.c). The page opens on
	// Answer GPS requests (no GPS here: the rows above are dimmed); the position rows follow it
	{ "L position source", "ok 7 5 down", "ok", "pos_source=1 shows=GPS", 1, false },
	{ "L position source wraps to auto", "ok 7 5 down ok ok ok", "ok", "pos_source=0 shows=Auto", 1, false },
	{ "L position in DMR calls", "ok 7 5 down down down", "ok", "pos_dmrgps=1 focus=Send_in_DMR_calls", 1, false },
	{ "L fixed position page", "ok 7 5 down down", "ok", "screen=fixed-pos", 1, false },
	{ "L no fixed position yet", "ok 7 5 down down", "ok", "shows=Not_set", 1, false },
	{ "L fixed position found by latitude", "", "5 2 8 4 8 8 3 3", "shows=Fixed_position", 8, false },
	{ "L latitude while typed", "ok 7 5 down down ok", "1 3 3 7 4", "shows=33.74 pos_lat=0", 5, false },
	{ "L fixed latitude", "ok 7 5 down down ok", "1 3 3 7 4 9 0 ok", "pos_lat=337490000", 8, false },
	{ "L fixed longitude west", "ok 7 5 down down ok", "2 0 8 4 3 8 8 0 down ok", "pos_lon=-843880000", 10, false },
	{ "L longitude's leading zero by itself", "ok 7 5 down down ok", "2 8 4 3 8 8 0 down ok", "pos_lon=-843880000", 9, false },
	{ "L longitude of 100 or more", "ok 7 5 down down ok", "2 1 2 2 5 ok", "pos_lon=1225000000", 6, false },
	{ "L latitude digits not typed are zeros", "ok 7 5 down down ok", "1 4 5 ok", "pos_lat=450000000", 4, false },
	{ "L latitude past 90 refused", "ok 7 5 down down ok", "1 9 5", "toast=Up_to_90", 3, false },
	{ "L latitude after a refused digit", "ok 7 5 down down ok", "1 9 5 ok", "pos_lat=900000000", 4, false },
	{ "L latitude BACK takes a digit back", "ok 7 5 down down ok", "1 3 9 back 3 ok", "pos_lat=330000000", 6, false },
	{ "L latitude BACK leaves unchanged", "ok 7 5 down down ok", "1 1 back back", "pos_lat=0 screen=fixed-pos", 4, false },
	// Tools > Position's pages (CONFIG_GPS_SKY, ui_gps.c): Up / Down or the digits turn them
	{ "G GPS status page", "", "ok 6 2", "shows=3D_Fix", 3, false },
	{ "G GPS sky page", "ok 6 2", "down", "screen=gps shows=Sky", 1, false },
	{ "G GPS signal page", "ok 6 2", "3", "shows=9_of_14_in_the_fix", 1, false },
	{ "G GPS clock page", "ok 6 2", "up", "shows=2026-11-23", 1, false },
	{ "G GPS grid page", "ok 6 2", "4", "shows=FN42li", 1, false },
	{ "G GPS pages wrap", "ok 6 2", "up down", "shows=Status", 2, false },
	{ "A KISS on USB", "ok 6 8", "up up up ok", "aprs_kiss=1", 4, false },
	// SSID: the last row (set once); OK steps up and wraps, a long OK steps back
	{ "A SSID shows the default", "ok 6 8", "up", "focus=SSID shows=7 aprs_ssid=7", 1, false },
	{ "A SSID: the next one", "ok 6 8 up", "ok ok", "aprs_ssid=9 shows=9", 2, false },
	{ "A SSID: long OK steps back", "ok 6 8 up", "long:ok", "aprs_ssid=6", 1, false },
	{ "A SSID wraps 15 to 0", "ok 6 8 up ok ok ok ok ok ok ok ok", "ok", "aprs_ssid=0", 1, false },
	{ "A stations heard", "", "ok 6 8 up up ok", "screen=aprs-heard count=2", 6, false },
	{ "A station message survives a newer packet", "ok 6 8 up up ok ok aprs:reorder", "ok",
	  "screen=compose shows=Q4WABC-15", 1, false },
	{ "A station opens its Message action", "ok 6 8 up up ok", "ok", "screen=aprs-station shows=Message", 1, false },
	{ "A station Message fills its callsign", "ok 6 8 up up ok ok", "ok", "screen=compose shows=Q4WABC-15", 1, false },
	{ "A new APRS message appears independently of DMR format", "", "ok 2", "shows=New_APRS_message", 2, false },
	{ "A new APRS message opens its composer", "ok 2", "ok", "screen=compose shows=To_callsign", 1, false },
	{ "A new APRS message needs our callsign", "aprs:nocall ok 2", "", "hides=New_APRS_message", 0, false },
	{ "A received APRS message opens in Messages", "aprs:message ok 2", "ok", "screen=message shows=Hello_APRS", 1, false },
	{ "A received APRS message replies over APRS", "aprs:message ok 2 ok", "ok", "sent=1 aprs_to=Q4WAB-9 text=OK", 1, false },
#if CONFIG_M17_PACKET
	// N2UGS: M17 messages share the store: marked M17, answered by M17 to the sender, a New M17 message row on M17
	{ "M17 message marked in Messages", "aprs:m17message", "ok 2", "screen=messages shows=M17_N0CALL", 2, false },
	{ "M17 message opens with its source", "aprs:m17message ok 2", "ok", "screen=message shows=Hello_M17 shows=(M17)", 1, false },
	{ "M17 message replies over M17", "m17here aprs:m17message ok 2 ok", "ok",
	  "sent=1 m17_sent=1 m17_to=N0CALL text=OK aprs_to=", 1, false },
	{ "M17 reply off an M17 channel says so", "aprs:m17message ok 2 ok", "ok", "sent=0 toast=Use_an_M17_channel", 1, false },
	{ "New M17 message on an M17 channel", "m17here ok 2", "", "shows=New_M17_message", 0, false },
	{ "New M17 message only on M17", "ok 2", "", "hides=New_M17_message", 0, false },
	{ "New M17 message composes to ALL", "m17here ok 2", "up ok", "screen=compose shows=To_callsign shows=ALL", 2, false },
#endif
	{ "A received APRS message opens a typed reply", "aprs:message ok 2 ok", "ctx",
	  "screen=compose shows=Q4WAB-9", 1, false },
	{ "A DMR message context uses its sender", "msg:9991234,Hi wait:9000 ok 2 ok", "ctx 3 ok",
	  "sent=1 txid=9991234 text=OK", 3, false },
	{ "A newer APRS message sorts before DMR", "msg:9991234,Older wait:9000 aprs:message ok 2", "ok",
	  "screen=message shows=Hello_APRS", 1, false },
	{ "A newer DMR message sorts before APRS", "aprs:message wait:1100 msg:9991234,Newer wait:9000 ok 2", "ok",
	  "screen=message shows=Newer", 1, false },
	{ "A new DMR message does not change an open APRS reply", "aprs:message ok 2 ok msg:9991234,Newer wait:9000", "ok",
	  "sent=1 aprs_to=Q4WAB-9 text=OK", 1, false },
	{ "A not in this build", "aprs:off", "ok 6 8 2", "toast=APRS:_not aprs_auto=0", 4, false },
	// The crash log and its report (docs/spec/crash-log.md): Settings > Advanced > Crash log, after the restart
	{ "C crash log from Advanced", "crash:on", "ok 7 up ok down down down " ADV_BELOW_DIAG "down ok", "screen=crash shows=Fault_3 shows=Crash_Log crash_seen=1",
	  9 + ADV_BELOW_DIAG_N, false },
	{ "C crash: Off neither asks nor sends", "crash:on wait:2500", "", "screen=home crash_sends=0 crash_seen=0", 0, false },
	{ "C crash: Ask prompts after the restart", "crash:ask wait:2500", "", "screen=crash shows=USA?",
	  0, false },
	{ "C crash: send from the prompt", "crash:ask wait:2500", "ok", "screen=home crash_sends=1", 1, false },
	{ "C crash: not now from the prompt", "crash:ask wait:2500", "down ok", "screen=home crash_sends=0 crash_seen=1", 2,
	  false },
	{ "C crash: Auto sends without a prompt", "crash:auto wait:2500", "", "screen=home crash_sends=1 crash_seen=1", 0,
	  false },
	{ "C crash: send needs a target", "crash:on ok 7 up ok down down down " ADV_BELOW_DIAG "down ok", "1", "crash_sends=0 toast=Pick_Send_to",
	  1, false },
	{ "C crash: Send to picks a contact", "crash:on ok 7 up ok down down down " ADV_BELOW_DIAG "down ok", "2 ok", "screen=crash shows=USA", 2,
	  false },
	{ "C crash: send from the menu", "crash:on ok 7 up ok down down down " ADV_BELOW_DIAG "down ok 2 ok", "1", "crash_sends=1", 1, false },
	{ "C crash: After a crash cycles", "crash:on ok 7 up ok down down down " ADV_BELOW_DIAG "down ok", "3", "shows=Ask", 1, false },
	{ "C crash: cleared", "crash:on ok 7 up ok down down down " ADV_BELOW_DIAG "down ok", "4", "crash_have=0 shows=No_crash_recorded", 1, false },
	{ "C crash: nothing to clear", "ok 7 up ok down down down " ADV_BELOW_DIAG "down ok", "4", "toast=none shows=No_crash_recorded", 1, false },
	{ "C crash: nothing to send", "ok 7 up ok down down down " ADV_BELOW_DIAG "down ok", "1", "toast=No_crash crash_sends=0", 1, false },
	{ "C crash: a send that can't start says so", "crash:on crashtx:refuse ok 7 up ok down down down " ADV_BELOW_DIAG "down ok 2 ok", "1",
	  "toast=Can't_send crash_sends=0", 1, false },
	{ "C crash: Ask without a target asks for one", "crash:on ok 7 up ok down down down " ADV_BELOW_DIAG "down ok", "3",
	  "shows=Ask toast=Pick_Send_to_as_well", 1, false },
	{ "C crash: Auto says when the report is out", "crash:auto wait:2500", "", "toast=Crash_report_sent", 0, false },
	{ "C crash: Auto says when the report failed", "crash:auto crashtx:fail wait:2500", "",
	  "toast=Crash_report_not_sent crash_sends=1", 0, false },
	{ "C crash: Auto that can't start stays quiet", "crash:auto crashtx:refuse wait:2500", "",
	  "screen=home crash_sends=0 crash_seen=0 toast=none", 0, false },
	{ "C crash: no prompt off Home", "crash:ask ok wait:2500", "", "screen=hub crash_seen=0", 0, false },
	{ "C crash: the prompt once back on Home", "crash:ask ok wait:2500 back wait:100", "", "screen=crash shows=USA?", 0,
	  false },
	{ "C crash: a seen record isn't asked about", "crash:ask ok 7 up ok down down down " ADV_BELOW_DIAG "down ok long:back wait:2500", "",
	  "screen=home crash_sends=0", 0, false },
	// Digit keys while transmitting (#37)
	{ "T FM transmitting: a digit does nothing (#37)", "down pttdown", "5", "screen=home toast=none", 1, false },
	{ "T FM transmitting: a held digit does nothing (#37)", "down pttdown", "long:5", "screen=home toast=none", 1, false },
	{ "T DMR transmitting: a digit does nothing (#37)", "pttdown", "5", "screen=home toast=none", 1, false },
	// DMR data without PTT (#148): Home stays, the activity line says SENDING, a call's screen is for voice
	{ "T DMR data on the air: Home says SENDING", "", "datatx", "screen=home shows=SENDING hides=TALKING", 0, false },
	{ "T DMR data done: Home goes back", "datatx", "dataend", "screen=home hides=SENDING", 0, false },
	{ "T DMR voice: still TALKING", "", "pttdown", "shows=TALKING hides=SENDING", 1, false },
	{ "T after the transmission a digit opens Find again", "down pttdown pttup", "5", "screen=find", 1, false },
	{ "T a transmission without PTT (beacon) leaves the digits alone", "down autotx", "5", "screen=find", 1, false },
	{ "T a refused transmission (RX only) leaves the digits alone", "ok 4 down ok up up up up up up up up pttdown", "5", "zone=1 pos=9 screen=find", 1, false },
#if CONFIG_ZONE_EDIT
	// The zone editor (task-flows.md 23-26, ui.md 2.2). The radio is on channel 3, position 3 of zone 0 "Local
	// repeaters" (channels 1-16); a zone's list is "Add channel", the channels, "Zone options"
	// With zone sharing, Channel actions has Share channel to... before Remove and Zone options Share zone to... before
	// Delete zone (zone-share.md 7)
#if CONFIG_ZONE_SHARE
#define ZC_REMOVE_KEY	"6"
#define ZO_DELETE_KEY	"4"
	{ "Z share channel to... from Channel actions", "ok 4 ctx ctx", "5", "shows=Share_To zs_sends=0", 1, false },
	{ "Z the channel goes, back on the zone's list", "ok 4 ctx ctx 5", "ok",
	  "screen=zone zs_sends=1 zs_one=1 zs_zone=0 zs_pos=2", 1, false },
	{ "Z share zone to... from Zone options", "ok 4 ctx up up up up ok", "3 ok",
	  "screen=zone zs_sends=1 zs_one=0 zs_zone=0", 2, false },
#else
#define ZC_REMOVE_KEY	"5"
#define ZO_DELETE_KEY	"3"
#endif
	{ "23 move the channel in use down", "", "ok 4 ctx ctx 2", "pos=4 writes=1 toast=Position_4_of_16 screen=zchannel",
	  5, true },
	{ "23 the menu stays: the digit again moves it on", "ok 4 ctx ctx 2", "2 2", "pos=6 writes=3 toast=Position_6_of_16",
	  2, true },
	{ "23 back on the list, on the moved channel", "ok 4 ctx ctx 2", "back", "screen=zone focus=04_COUNTY_DMR", 1,
	  true },
	{ "23 move up", "ok 4 ctx", "ctx 1", "pos=2 writes=1 toast=Position_2_of_16", 2, true },
	{ "23 the first can't move up", "ok 4 ctx up up", "ctx 1", "writes=0 toast=Already_first", 2, false },
	{ "24 copy here, saved unchanged", "", "ok 4 ctx ctx 3 long:ok", "writes=2 toast=Saved_as_channel_41", 6, true },
	{ "24 the copy follows its source", "ok 4 ctx ctx 3 long:ok", "back", "screen=zone focus=04_COUNTY_DMR_2", 1,
	  true },
	{ "24 copy here opens an unsaved copy", "ok 4 ctx ctx 3", "", "screen=channel shows=COUNTY_DMR_2 writes=0", 0,
	  false },
	{ "24 copy here asks before discarding", "ok 4 ctx ctx 3", "back", "screen=discard writes=0", 1, false },
	{ "24 edit channel opens the editor", "ok 4 ctx ctx", "4", "screen=channel shows=COUNTY_DMR depth=4", 1, false },
	{ "25 add channel 20 after the channel in use", "", "ok 4 ctx 2 ok 2 0 ok",
	  "screen=zone writes=1 toast=Added_to focus=04_", 8, true },
	{ "25 add channel offers only what the zone doesn't hold", "ok 4 ctx 2", "ok", "screen=zpick count=24", 1, false },
	{ "25 remove from zone", "ok 4 ctx ctx", ZC_REMOVE_KEY, "screen=zone writes=1 toast=Removed_from_Local", 1, true },
	{ "26 copy the zone in use", "", "ok 4 ctx up up up up ok 2",
	  "screen=zones count=6 writes=1 toast=Copied_as_Local_repeater_2", 9, true },
	{ "26 rename a zone", "ok 4 ctx up up up up ok 1", "back 2 ok", "screen=zoneedit writes=1 toast=Renamed shows=repeaterA",
	  3, true },
	{ "26 delete asks first, No focused", "ok 4 ctx up up up up ok", ZO_DELETE_KEY, "screen=zonedel focus=No writes=0", 1, false },
	{ "26 delete: No keeps it", "ok 4 ctx up up up up ok " ZO_DELETE_KEY, "ok", "screen=zoneedit writes=0", 1, false },
	{ "26 delete a zone ahead of the zone in use: the radio follows", "ok 4 down down ok",
	  "ok 4 up ctx up ok " ZO_DELETE_KEY " down ok", "screen=zones count=4 zone=1 writes=1 toast=Deleted_Simplex", 9, true },
	// The channel editor's Zones row: every zone, OK puts the channel in or takes it out
	{ "26 channel editor: Zones opens every zone", "ok 5 ok up up up up", "ok", "screen=chzones count=3 shows=In", 1,
	  false },
	{ "26 channel editor: Zones adds it to a zone", "", "ok 5 ok up up up up ok down ok",
	  "screen=chzones writes=1 toast=Added_to_Simplex", 10, true },
	{ "26 channel editor: Zones takes it out of one", "ok 5 ok up up up up ok", "ok",
	  "screen=chzones writes=1 toast=Removed_from_Local_repeaters", 1, true },
	{ "26 channel editor: back on the Zones row", "ok 5 ok up up up up ok down ok", "back", "screen=channel focus=Zones",
	  1, false },
	// Zones > Create New Zone (the last row): named, written empty, then focused on Zones; OK opens it
	{ "26 new zone: the last row of Zones", "ok 4", "down down down", "screen=zones focus=Create_New_Zone", 3, false },
	{ "26 new zone: named, then focused on Zones", "", "ok 4 down down down ok 2 ok",
	  "screen=zones writes=1 toast=Added_A focus=A count=6", 8, true },
	{ "26 new zone: an empty name makes none", "ok 4 down down down ok", "back", "screen=zones writes=0", 1, false },
	{ "26 new zone: its list adds channels", "ok 4 down down down ok 2 ok", "ctx", "screen=zone shows=A count=2 focus=Add_channel", 1, false },
	// Another task's zone delete (an import, through the same storage job) with a zone's screens open
	{ "26 another task deletes the open zone: its screens close", "ok 4 down ctx", "zonejob:1",
	  "screen=zones toast=That_zone_was_deleted", 0, true },
	{ "26 another task deletes the open zone: from Zone options too", "ok 4 down ctx up ok", "zonejob:1",
	  "screen=zones toast=That_zone_was_deleted", 0, true },
	{ "26 another task deletes a zone ahead: the open one stays", "ok 4 down down ctx", "zonejob:0",
	  "screen=zone toast=none shows=Hotspots", 0, true },
	{ "26 delete a zone ahead of dual watch's B: B follows its zone", "quick 7 ctx 1 zone+ zone+",
	  "ok 4 up ctx up ok " ZO_DELETE_KEY " down ok back wait:500", "dual=1 azone=0 bzone=1 writes=1", 11, true },
	{ "26 delete dual watch's B zone: B's channel is in no other zone, the watch ends", "quick 7 ctx 1 zone+",
	  "ok 4 ctx up up ok " ZO_DELETE_KEY " down ok back wait:500", "dual=0 zone=1 writes=1 toast=Dual_watch_off", 11, true },
#endif
#if CONFIG_VFO_FM || CONFIG_VFO_DMR
	// Find's Tune VFO row (#275): the digits as VFO entry reads them, inside a band only, first after a channel number
	{ "12 a frequency typed on Home tunes the VFO", "", "4 6 3 2 5 0 ok", "vfo=1 freq=463250000 screen=home", 7, false },
	{ "F the Tune VFO row", "", "1 4 6 5 2", "screen=find focus=Tune_VFO_to_146.520", 5, false },
	{ "F no Tune VFO row outside the bands", "", "5 2 3 4 5 6", "screen=find hides=Tune_VFO", 6, false },
	{ "F no Tune VFO row for too few digits", "", "4 4", "screen=find hides=Tune_VFO", 2, false },
	{ "F a channel number still comes first", "", "1 2", "screen=find focus=Ch_12 hides=Tune_VFO", 2, false },
#endif
#if CONFIG_CONTACT_EDIT
	// The contact editor (ui.md 2.4). 9999876 is no contact: Find lists the talkgroup, the private call, then Create
	// contact; 7 digits start it on a person
	{ "C create a contact from Find", "", "9 9 9 9 8 7 6 down down ok",
	  "screen=contactedit shows=New_Contact shows=Private shows=9999876", 10, false },
	{ "C a contact's ID in Find: no create row", "", "9 9 9 1 2 3 4", "screen=find hides=Create_contact", 7, false },
	{ "27 a typed ID saved as a contact", "", "9 9 9 9 8 7 6 down down ok long:ok",
	  "screen=home writes=1 toast=Saved_contact_9999876", 11, true },
	{ "27 the last caller saved as a contact", "call:9991999,91,g wait:11000", "ctx 7 long:ok",
	  "screen=actions writes=1 toast=Saved_contact_9991999", 3, true },
	{ "C the saved contact is found", "9 9 9 9 8 7 6 down down ok long:ok", "9 9 9 9 8 7 6",
	  "screen=find focus=9999876_9999876 hides=Create_contact", 7, true },
	{ "C the type flips", "9 9 9 9 8 7 6 down down ok", "down down ok", "shows=Talkgroup hides=Private", 3, false },
	{ "C a short number starts as a talkgroup", "", "8 8 8 8 down down ok", "screen=contactedit shows=TG_8888 shows=Talkgroup",
	  7, false },
	{ "C the timeslot steps", "9 9 9 9 8 7 6 down down ok", "up up ok", "shows=TS_1", 3, false },
	{ "C an ID typed in", "9 9 9 9 8 7 6 down down ok", "down ok 5 5 5 ok", "shows=555 hides=9999876_", 6, false },
	{ "C a contact twice is refused", "9 9 9 9 8 7 6 down down ok", "down ok 9 9 9 1 2 3 4 ok long:ok",
	  "toast=Already_a_contact:_Q1ABC_Joe writes=0", 11, false },
	{ "C Back asks before discarding", "9 9 9 9 8 7 6 down down ok", "back", "screen=discard shows=new_contact", 1, false },
	{ "C discard goes back to Find", "9 9 9 9 8 7 6 down down ok back", "down ok", "screen=find writes=0", 2, false },
	{ "C the name by text entry", "9 9 9 9 8 7 6 down down ok", "ok", "screen=text", 1, false },
	// Contacts' first row is New contact: the editor starts empty, on a talkgroup, and a save goes back to Contacts
	{ "C New contact in Contacts", "", "ok 1 ok", "screen=contactedit shows=New_Contact shows=Talkgroup", 3, false },
	{ "C a new contact needs a name", "ok 1 ok", "down ok 9 9 9 ok long:ok", "toast=Give_it_a_name_first writes=0", 7,
	  false },
	{ "27 a contact made in Contacts", "", "ok 1 ok ok 2 ok down ok 9 9 9 ok long:ok",
	  "screen=contacts writes=1 toast=Saved_contact_A", 13, true },
	{ "C Contacts lists the new contact", "ok 1 ok ok 2 ok down ok 9 9 9 ok long:ok", "9 9 9",
	  "screen=contacts shows=TG_999", 3, true },
	// A caller who isn't a contact: Save as contact is item 7 of the actions, and they show In contacts after
	{ "C save a caller as a contact", "call:9991999,91,g wait:11000 ctx", "7", "screen=contactedit shows=9991999", 1,
	  false },
	{ "C saved from the actions, back on them", "call:9991999,91,g wait:11000 ctx 7", "long:ok",
	  "screen=actions shows=In_contacts writes=1", 1, true },
	// A talkgroup not saved: Save as contact is item 4
	{ "C save a talkgroup as a contact", "9 9 9 9 8 7 6 ctx", "4", "screen=contactedit shows=TG_9999876 shows=Talkgroup",
	  1, false },
#endif
#if CONFIG_ZONE_EDIT && CONFIG_ZONE_SHARE
	// Share To a station that isn't a contact: the digits typed as an ID, private first (zone-share.md 7)
	{ "Z share to a typed ID", "ok 4 ctx ctx 5", "9 9 9 9 8 7 6", "shows=Private_ID_9999876 shows=TG_9999876", 7, false },
	{ "Z the channel goes to the typed ID, via the channel's frequency", "ok 4 ctx ctx 5 9 9 9 9 8 7 6", "ok",
	  "screen=zone zs_sends=1 toast=Sending_to_9999876_via_453.625", 1, false },
	{ "Z after a send by name the zone's list isn't filtered", "ok 4 ctx ctx 5 2 2 5 4", "ok",
	  "screen=zone zs_sends=1 hides=Find:_2254", 1, false },
	{ "Z a share from an FM channel is refused", "up ok 4 ctx ctx 5", "ok", "zs_sends=0 toast=Go_to_a_DMR", 1, false },
#endif
};

// GD-77 key map on its 128x64 monochrome screen only (it has the Left / Right arrow keys)
static const flow_t flows_mono[] = {
	LONG_MESSAGE_FLOWS
	{ "2 Right steps to the next zone on Home", "", "right", "zone=1 screen=home", 1, false },
	{ "2 Left steps back a zone", "right", "left", "zone=0 screen=home", 1, false },
	{ "2 Right past the last zone wraps to the first", "right right", "right", "zone=0 screen=home", 1, false },
	{ "2 Left on the first zone wraps to the last", "", "left", "zone=2 screen=home", 1, false },
	{ "Settings: Talk & listen has Default power, last", "", "ok 7 3 up", "shows=Default_power", 4, false },
	{ "Settings: OK steps Default power to the next level", "ok 7 3 up", "ok", "shows=Default_power", 1, false },
	// N2UGS: a zone the radio can't use now (6 m FM with RX past bands off) is passed over, both ways, the toast naming
	// the zone it lands on; with RX past bands on, or on a board without the narrow-FM band, it is a stop like any other
	{ "2 Right passes over a zone the radio can't use", "nfmband zone6m:1", "right", "zone=2 toast=Zone:_Hotspots screen=home",
	  1, false },
	{ "2 Left passes over a zone the radio can't use", "nfmband zone6m:1 right", "left", "zone=0 screen=home", 1, false },
	{ "2 The 6 m zone is a stop with RX past bands on", "extended-bands nfmband zone6m:1", "right", "zone=1", 1, false },
	{ "2 The 6 m zone is a stop without the narrow-FM band", "zone6m:1", "right", "zone=1", 1, false },
	// The talk line on the smallest display (#336): an icon, not "PTT->" or "Reply->", so the label keeps its room
	{ "2 the talk line: an arrow, no PTT word", "", "", "screen=home shows=TG_3100_USA hides=PTT", 0, false },
	{ "4 reply window: a long label is cut, not dropped", "call:3101234,201,g", "", "shows=TG_201_Main_O hides=Reply", 0, false },
	// The side key's TG name / number (Settings > Display > Talkgroup name first): the name leads. The choice is saved,
	// so the next flow starts with it and turns it back off
	{ "4 a side key puts the TG name first", "call:3101234,201,g", "labelkey",
	  "shows=Main_Ops hides=TG_201_Main toast=Talkgroup_name_first", 1, false },
	{ "4 kept, and pressed again: the number first", "call:3101234,201,g", "labelkey",
	  "shows=TG_201_Main toast=Talkgroup_number_first", 1, false },
#if CONFIG_UI_COLOR
	{ "S theme on a monochrome screen: dimmed", "", "ok 7 2 down down ok", "toast=Colors_are_for set7=0", 6, false },
	{ "S highlight color on a monochrome screen: dimmed", "", "ok 7 2 down down down ok",
	  "toast=Colors_are_for set61=0", 7, false },
	{ "S filled status bar on a monochrome screen: dimmed", "", "ok 7 2 down down down down ok",
	  "toast=Colors_are_for set62=1", 8, false },	// unchanged: on by default
#else
	{ "S no color rows on a monochrome screen", "", "ok 7 2", "hides=Theme hides=Highlight hides=Filled", 3, false },
#endif
};

// DM-1701 key map only: the top side key, long waits
static const flow_t flows_k[] = {
	LONG_MESSAGE_FLOWS
	// Dual watch on the side keys: SK2 is A/B pressed, Dual watch held; P1 / P2 (zones) and the knob act on the
	// selected channel
	{ "11 dual watch: SK2 pressed is A/B", "quick 7 ctx 3 5 ok", "sk2", "dual=1 sel=B", 1, false },
		{ "11 dual watch: SK2 pressed with the watch off", "", "sk2", "dual=0 toast=Turn_on_dual_watch_first", 1, false },
		{ "11 dual watch: SK2 held starts it", "quick 7 ctx 3 5 ok back back", "long:sk2", "dual=1 sel=A bpos=5", 1, false },
		{ "11 dual watch: SK2 held stops it", "quick 7 ctx 3 5 ok", "long:sk2", "dual=0", 1, false },
		{ "11 dual watch: P2 moves the selected", "quick 7 ctx 3 5 ok", "user4", "dual=1 azone=1", 1, false },
		{ "11 dual watch: P1 moves the selected", "quick 7 ctx 3 5 ok", "user1", "dual=1 azone=2", 1, false },
		{ "11 dual watch: Up/Down on zone, the knob still steps", "ok 7 8 down down ok long:back quick 7 ctx 3 5 ok", "enc+",
	  "dual=1 azone=0 apos=4", 1, false },
#if CONFIG_UI_COLOR
	{ "S theme light (color screens)", "", "ok 7 2 down down ok", "set7=1", 6, false },
	{ "S highlight color red (the first after Default)", "", "ok 7 2 down down down ok", "set61=1", 7, false },
	{ "S filled status bar off (on by default)", "", "ok 7 2 down down down down ok", "set62=0", 8, false },
#else
	// Built without CONFIG_UI_COLOR: Display has no color rows; the third row is Large text
	{ "S no color rows in this build", "", "ok 7 2", "hides=Theme hides=Highlight hides=Filled", 3, false },
	{ "S large text is the third row", "", "ok 7 2 down down ok", "set8=1", 6, false },
#endif
#if CONFIG_SUBTONE && CONFIG_CHANNEL_EDIT
	{ "E TX tone spinner, the knob", "ok 5 up up ok down down down down down down down down down", "ok enc+ enc+ ok",
	  "shows=107.2", 4, false },
#endif
	{ "E emergency: hold the top key", "", "long:emerg", "toast=EMERGENCY_sent", 1, false },
	{ "E emergency: hold again cancels", "long:emerg", "long:emerg", "toast=Emergency_canceled", 1, false },
	{ "E top key short: power", "", "user3", "power=5", 1, false },
	// Side keys (Settings > Keys rows 4-9, core/input/keyassign.h; set42 = side key 1 ... set47 = top key hold)
	{ "K side key 1: the next choice", "ok 7 8", "down down down ok", "set42=1 shows=Nothing", 4, false },
#if CONFIG_FM_TX_TONES
	{ "K side key 1: tone burst", "ok 7 8 down down down ok ok ok ok ok ok ok ok ok", "ok",
	  "set42=18 shows=Tone_burst", 1, false },
#endif
	{ "K side key 1: monitor", "ok 7 8 down down down ok", "ok", "set42=2", 1, false },
	{ "K side key 1 hold while it monitors (DMR)", "ok 7 8", "down down down down ok", "set43=1", 5, false },
	{ "K side key 1 hold once it doesn't", "ok 7 8 down down down ok down", "ok", "set43=1", 1, false },
	{ "K side key 2 hold", "ok 7 8", "down down down down down down ok", "set45=1", 7, false },
	{ "K top key hold: emergency after scan", "ok 7 8 up ok ok ok ok ok ok", "ok", "set47=8 shows=Emergency", 1,
	  false },
	{ "K top key hold: copy to VFO", "ok 7 8 up ok ok ok ok ok ok ok ok ok", "ok", "set47=14 shows=Copy_to_VFO", 1,
	  false },
	{ "K top key hold: VFO/Channel after copy to VFO", "ok 7 8 up ok ok ok ok ok ok ok ok ok ok", "ok",
	  "set47=17 shows=VFO/Channel", 1, false },
	{ "K top key hold: call back last", "ok 7 8 up ok ok ok ok ok ok ok ok ok ok ok", "ok", "set47=12 shows=Call_back",
	  1, false },
	{ "K top key hold wraps to default", "ok 7 8 up ok ok ok ok ok ok ok ok ok ok ok ok ok ok ok"
#if CONFIG_DMR_REPLAY
	  " ok"
#endif
	  " ok ok"	/* W2WFP's night mode and scan list / zone, then Bright / Dark mode with the styles */
#if CONFIG_W2_STYLES
	  " ok"
#endif
#if CONFIG_APRS_MAP
	  " ok"	/* N2UGS: APRS Map */
#endif
#if CONFIG_YSF
	  " ok"	/* N2UGS: WIRES-X */
#endif
	  " ok"	/* N2UGS: Talkaround */
	  , "ok", "set47=0", 1,
	  false },
	{ "K top key hold: TG name / number after call back", "ok 7 8 up ok ok ok ok ok ok ok ok ok ok ok ok", "ok",
	  "set47=19 shows=TG_name", 1, false },
	{ "K W2WFP night mode key", "", "nightkey", "shows=Night_mode_on", 1, false },
	{ "K W2WFP night mode works locked", "long:quick", "nightkey", "shows=Night_mode_on", 1, false },
	// N2UGS Talkaround: on and off, TA on every Home style, off with a channel change, refused where it can't be
	{ "K talkaround on", "down down", "takey", "talkaround=1 toast=Talkaround_on", 1, false },
	{ "K talkaround: the TA mark stays", "down down takey", "wait:9000", "screen=home shows=TA", 0, false },
	{ "K talkaround off", "down down takey", "long:takey", "talkaround=0 toast=Talkaround_off", 1, false },
	{ "K talkaround isn't undone by Back", "down down takey", "back", "talkaround=1 temporary=0", 1, false },
	{ "K talkaround off with the channel", "down down takey", "up", "talkaround=0", 1, false },
	{ "K talkaround refused with the keys locked", "down down long:quick", "takey", "talkaround=0", 1, false },
	{ "K talkaround on a simplex channel", "", "takey", "talkaround=0 toast=Already_simplex", 1, false },
	{ "K talkaround while scanning", "down down scankey", "takey", "talkaround=0 toast=Stop_the_scan", 1, false },
	{ "K a key set to power", "", "powerkey", "power=5", 1, false },
	{ "K a key set to power, long", "", "long:powerkey", "power=5", 1, false },
	{ "K a key set to the next zone", "", "zone+", "zone=1", 1, false },
	{ "K a key set to the previous zone", "", "zone-", "zone=2", 1, false },
	{ "K a key set to scan, from a menu", "ok 7", "scankey", "scanning=1", 1, false },
	// VFO/Channel (KEYFN_VFO_TOGGLE) sends what a VFO/MR key does, on a press or a long press, on any screen
	{ "K a key set to VFO/Channel", "", "vfokey", "vfo=1 toast=VFO", 1, false },
	{ "K a key set to VFO/Channel, back", "vfokey", "vfokey", "vfo=0 toast=Back_to_channels", 1, false },
	{ "K a key set to VFO/Channel, long", "", "long:vfokey", "vfo=1 toast=VFO", 1, false },
	{ "K a key set to VFO/Channel, long, back", "vfokey", "long:vfokey", "vfo=0 toast=Back_to_channels", 1, false },
	{ "K a key set to VFO/Channel, from a menu", "ok 7", "vfokey", "vfo=1", 1, false },
	{ "K talk target on a long press", "", "long:tt", "screen=picker", 1, false },
	// The picker's last row, Select contact..., opens Contacts: every contact, PTT, OK and hold OK as in the picker
	{ "C Select contact in the picker", "", "tt up", "screen=picker focus=Select_contact", 2, false },
	{ "C Select contact opens Contacts", "tt up", "ok", "screen=contacts", 1, false },
	{ "C a contact picked from there", "tt up ok", "9 6 7 5 3 ok", "screen=home talk=91 toast=Talking_to", 6, false },
	// An untyped list goes past the filter's 128 kept rows to its end (693 contacts, with gaps), and back up
	{ "C a long list reaches its end", "contacts:full ok 1", "up", "screen=contacts focus=Long_1024", 1, false },
	{ "C a long list steps back past a gap", "contacts:full ok 1 up", "up", "focus=Long_1022", 1, false },
	{ "C a long list wraps through its top", "contacts:full ok 1 up", "down up", "focus=Long_1024", 2, false },
	// Past the 127 rows the filter keeps, one slot is a cursor stepped over the raw rows: back into the kept rows and
	// out again, and a codeplug write (the list rebuilt) under a focus past them
#define UP40	"up up up up up up up up up up up up up up up up up up up up up up up up up up up up up up up up up up up up up up up up"
#define DOWN40	"down down down down down down down down down down down down down down down down down down down down down down down down down down down down down down down down down down down down down down down down"
	{ "C a long list steps back into the kept rows", "contacts:220 ok 1 up", UP40, "focus=Long_160", 40, false },
	{ "C and out of them to its end", "contacts:220 ok 1 up " UP40, DOWN40, "focus=Long_220", 40, false },
	{ "C a long list rebuilt past the kept rows", "contacts:full ok 1 up", "cpwrite wait:1000",
	  "screen=contacts focus=Long_1024", 0, false },
	// The same for channels (696 with gaps), whose list reads the names a block at a time and steps over the in-use map
	{ "C a long channel list reaches its end", "channels:full ok 5", "up up up up", "screen=channels focus=1024_Far_1024",
	  4, false },
	{ "C a long channel list steps back past a gap", "channels:full ok 5 up up up up", "up", "focus=1022_Far_1022", 1,
	  false },
	{ "C a long channel list finds one far down", "channels:full ok 5", "1 0 0 0", "screen=channels count=1", 4, false },
	{ "C a long channel list keeps the first matches", "channels:full ok 5", "3 2 7",
	  "screen=channels count=128 focus=41_Far_41", 3, false },
	{ "25 add channel: a long list to its end", "channels:full ok 4 ctx 2", "ok up", "screen=zpick focus=1024_Far_1024", 2,
	  false },
	{ "K monitor key on DMR: digital monitor", "", "mon", "hearall=1 toast=Digital_monitor_on", 1, false },
	{ "K DMR monitor shows received slot and color code", "mon wait:4000 rx:9991234,3100,g",
	  "rxmeta:2,7", "shows=TS2_CC7 shows=TG_3100", 0, false },
	{ "K monitor key on DMR, again: off", "mon", "mon", "hearall=0 toast=Digital_monitor_off", 1, false },
#if CONFIG_P25
	// P25 and NXDN have digital monitor too (every NAC or RAN, every call): the same key, toast, chip and quick tile
	{ "K monitor key on P25: digital monitor", "p25 dlmode:p25", "mon", "hearall=1 toast=Digital_monitor_on", 1, false },
	// (on a small panel the toast covers the chips for a moment)
	{ "K P25 digital monitor: the DMon chip", "p25 dlmode:p25 mon wait:4000", "", "hearall=1 shows=DMon", 0, false },
	{ "K monitor key on P25, again: off", "p25 dlmode:p25 mon wait:4000", "mon wait:4000", "hearall=0 hides=DMon", 1,
	  false },
	{ "K P25 monitor shows received NAC and TG", "p25 dlmode:p25 mon wait:4000",
	  "p25rx:3101234,3100,e", "shows=NAC_2A7_TG_3100", 0, false },
	{ "K P25 quick tile 5 is digital monitor", "p25 dlmode:p25", "quick 5", "hearall=1 toast=Digital_monitor_on", 2,
	  false },
#endif
#if CONFIG_NXDN
	{ "K monitor key on NXDN: digital monitor", "nxdn dlmode:nxdn", "mon", "hearall=1 toast=Digital_monitor_on", 1, false },
	{ "K NXDN digital monitor: the DMon chip", "nxdn dlmode:nxdn mon wait:4000", "", "hearall=1 shows=DMon", 0, false },
	{ "K NXDN monitor shows the received RAN and TG", "nxdn dlmode:nxdn mon wait:4000",
	  "nxdnrx:22,3100", "shows=RAN_22_TG_3100", 0, false },
#endif
	{ "K a key set to key lock", "", "lockkey", "locked=1", 1, false },
	{ "K key lock unlocks too", "lockkey", "lockkey", "locked=0", 1, false },
	{ "K call back: the last talkgroup", CALLER, "cbkey ptt", "txid=91 txpriv=0", 2, false },
	{ "K call back: nothing heard", "", "cbkey", "toast=No_calls", 1, false },
	// The volume key of a radio without a knob (UI_FEAT_VOLUME, "softvol"): the editor, the encoder / Up / Down, the ends
	{ "V volume key opens the editor", "softvol", "volkey", "screen=volume vol=8", 1, false },
	{ "V volume up and down", "softvol volkey", "up up down", "vol=9 screen=volume", 3, false },
	{ "V volume stops at the top", "softvol volkey", "up up up up up up up up up up", "vol=16", 10, false },
	{ "V volume down to mute", "softvol volkey", "down down down down down down down down", "vol=0", 8, false },
	{ "V volume stops at mute", "softvol volkey", "down down down down down down down down down down", "vol=0", 10, false },
	{ "V volume OK closes it", "softvol volkey up", "ok", "screen=home vol=9", 1, false },
	{ "V volume BACK closes it", "softvol volkey up", "back", "screen=home vol=9", 1, false },
	{ "V volume key again closes it", "softvol volkey up", "volkey", "screen=home vol=9", 1, false },
	{ "V volume closes after a pause", "softvol volkey", "up wait:3500", "screen=home vol=9", 1, false },
	{ "V volume stays while keys come", "softvol volkey", "up wait:2000 up wait:2000", "screen=volume vol=10", 2, false },
	{ "V volume from a menu, back returns to it", "softvol ok", "volkey back", "screen=hub", 2, false },
	{ "V a knob radio: no editor", "", "volkey", "screen=home toast=Volume:_use", 1, false },
#if CONFIG_DIGITAL_RX_TRIM
	{ "Digital RX level: the last row of Settings > Sound", "ok 7 ok", "up", "focus=Digital_RX_level", 1, false },
	{ "Digital RX level: Auto level can be picked", "ok 7 ok up", "ok", "focus=Digital_RX_level shows=Auto_level", 1, false },
#endif
	{ "V volume is in Settings > Sound", "softvol ok 7", "ok", "shows=Volume", 1, false },
	// A volume knob the MCU reads ("knob:<percent>"): Settings > Key lock > Knob when locked, on by default
	{ "V knob: the option is in Settings > Key lock", "knob:50 ok 7 9", "down down", "focus=Knob_when_locked", 2, false },
	{ "V knob: no option without a knob", "ok 7 9", "down down", "focus=Auto_lock", 2, false },
	{ "V knob: on, locking holds nothing", "knob:50", "long:lockkey", "locked=1 volhold=0", 1, false },
	{ "V knob: on, a turn while locked sets the level and shows the bar", "knob:50 long:lockkey wait:3000", "knob:75",
	  "toast=none volhold=0 volbar=12", 0, false },
	{ "V knob: off, locking holds the level", "knob:50 ok 7 9 down down ok long:back", "long:lockkey",
	  "locked=1 volhold=1", 1, false },
	{ "V knob: off, a turn while locked gives the unlock hint and no bar",
	  "knob:50 ok 7 9 down down ok long:back long:lockkey wait:3000", "knob:75",
	  "toast=Keys_locked volhold=1 volbar=-1", 0, false },
	{ "V knob: off, unlocking lets go", "knob:50 ok 7 9 down down ok long:back long:lockkey", "long:lockkey",
	  "locked=0 volhold=0", 1, false },
	{ "V knob: off, unlocked, a turn shows no hint", "knob:50 ok 7 9 down down ok long:back", "knob:70",
	  "toast=none volhold=0", 0, false },
	{ "K locked: the channel knob does nothing", "lockkey", "enc+", "pos=3 screen=home toast=Keys_locked", 1, false },
	{ "K locked: call back is ignored", CALLER "lockkey", "cbkey", "talk=3100 toast=Keys_locked", 1, false },
	{ "K unlocked again: call back works", CALLER "lockkey lockkey", "cbkey", "talk=91 toast=Talking_to", 1, false },
	{ "K call back: a private call talks to the caller", "call:9991234,1,p wait:11000", "cbkey ptt",
	  "txid=9991234 txpriv=1", 2, false },
	{ "K call back: a caller in Contacts by its saved name", "call:9991234,1,p wait:11000", "cbkey",
	  "talk=9991234 toast=Talking_to_Q1ABC_Joe", 1, false },
	{ "K call back: a caller not in Contacts by its ID", "call:9999999,1,p wait:11000", "cbkey ptt",
	  "txid=9999999 txpriv=1", 2, false },
	{ "K call back: a group call names its talkgroup", CALLER, "cbkey", "talk=91 toast=Talking_to", 1, false },
	{ "K call back on FM: DMR only, nothing changes", CALLER "down", "cbkey", "talk=3100 toast=Call_back:_DMR", 1,
	  false },
	{ "K call back skips what we sent", CALLER "ptt wait:3000", "cbkey", "talk=91 toast=Talking_to", 1, false },
	{ "K call back: only our own call so far", "ptt wait:3000", "cbkey", "toast=No_calls", 1, false },
	{ "H hold # opens the talk target picker", "", "long:ctx", "screen=picker", 1, false },
	{ "H DMR dial bypasses Find's channel matches", "", "long:ctx 2",
	  "screen=dmr-dial query=2 shows=Talk_to_TG_2 shows=Private_call_2 hides=Ch_2", 2, false },
	{ "H DMR dial: one-shot unsaved group", "", "long:ctx 2 ptt", "txid=2 txpriv=0 writes=0", 3, false },
	{ "H DMR dial: named group", "", "long:ctx 9 1", "screen=dmr-dial shows=World", 3, false },
	{ "H DMR dial: named private contact", "", "long:ctx 9 9 9 1 2 3 4 down",
	  "screen=dmr-dial focus=Private_call_9991234 shows=Q1ABC", 9, false },
	{ "H DMR dial: one-shot private reflector ID", "", "long:ctx 4 0 0 1 down ptt",
	  "txid=4001 txpriv=1 writes=0", 7, false },
	{ "H DMR dial: long OK is temporary", "", "long:ctx 9 1 long:ok",
	  "screen=home talk=91 writes=0", 4, false },
	{ "H DMR dial: Back restores the channel default", "long:ctx 9 ok", "back",
	  "screen=home talk=3100 temporary=0 writes=0", 1, false },
	{ "H DMR dial: invalid number and correction", "", "long:ctx 1 6 7 7 7 2 1 5 expect:hides=Talk_to_TG back",
	  "screen=dmr-dial query=1677721 shows=Talk_to_TG", 10, false },
	{ "H DMR dial: picker row opens dial without digits", "", "tt up up ok",
	  "screen=dmr-dial count=0 shows=Enter_1", 4, false },
	{ "H DMR dial: returning to Find keeps its query", "", "2 long:ctx 9 back back",
	  "screen=find query=2", 5, false },
	{ "H hold # on FM: DMR only", "down", "long:ctx", "screen=home toast=Talk_target:_DMR", 1, false },
	{ "H FM monitor held: the pill says RX, MON stays", "down", "mondown", "shows=RX shows=MON", 1, false },
	{ "H FM monitor released: IDLE again", "down mondown", "monup", "shows=IDLE hides=MON", 0, false },
	{ "H DMR monitor: digital monitor, the pill stays IDLE", "", "mon", "shows=IDLE", 1, false },
	// The encoder: forward = the next channel on Home, the next row down a list, the next quick tile; back = up
	{ "N encoder: next channel", "", "enc+", "pos=4 screen=home", 1, false },
	{ "N encoder: previous channel", "", "enc-", "pos=2 screen=home", 1, false },
	{ "N Up/Down on zone: the knob still steps the channel", "ok 7 8 down down ok long:back", "enc+",
	  "zone=0 pos=4 screen=home", 1, false },
	{ "N Up/Down on zone: Up steps the zone", "ok 7 8 down down ok long:back", "up", "zone=1 screen=home", 1, false },
	{ "N Up/Down on talk target: the knob still steps the channel", "ok 7 8 down down ok ok long:back", "enc+",
	  "talk=3100 pos=4 screen=home", 1, false },
	{ "N encoder: down a list", "ok", "enc+ enc+", "focus=Recent", 2, false },
	{ "N encoder: back up a list", "ok enc+ enc+", "enc-", "focus=Messages", 1, false },
	{ "N encoder: wraps up to the last row (N2UGS: APRS)", "ok", "enc-", "focus=APRS", 1, false },
	{ "N encoder: a number goes up", "ok 7 2 ok", "enc+", "focus=Brightness", 1, false },
	{ "P auto power off warns", "ok 7 7 down ok long:back", "wait:1741000", "banner=Switching_off poweroff=0", 0,
	  false },
	{ "P auto power off", "ok 7 7 down ok long:back", "wait:1801000", "poweroff=1", 0, false },
	{ "P a key keeps it on", "ok 7 7 down ok long:back wait:1700000", "up wait:200000", "poweroff=0", 1, false },
	{ "P the knob holds it", "ok 7 7 down ok long:back wait:1801000", "offfailed", "poweroff=0 softoff=1", 0,
	  false },
	{ "P soft off wakes on a key", "ok 7 7 down ok long:back wait:1801000", "offfailed up", "softoff=0 poweroff=0", 1,
	  false },
};

// Few-key radios (7.5): fallbacks
static const flow_t flows_f[] = {
	{ "F next channel", "", "up", "pos=4", 1, false },
	{ "F quick settings (long OK)", "", "long:ok", "screen=quick", 1, false },
	{ "F last caller (Hub item 0)", CALLER, "ok ok ptt", "txid=91", 3, false },
	{ "F zone", "", "ok down down down down ok down ok", "zone=1", 8, false },
	// A key set to key lock on a key map with no QUICK: long Back still unlocks as well
	{ "F a key set to key lock", "", "lockkey", "locked=1 toast=Keys_locked", 1, false },
	{ "F a key set to key lock, long", "", "long:lockkey", "locked=1", 1, false },
	{ "F key lock unlocks", "lockkey", "lockkey", "locked=0 toast=Keys_unlocked", 1, false },
	{ "F key lock unlocks on a long press", "lockkey", "long:lockkey", "locked=0", 1, false },
	{ "F locked: long Back unlocks", "lockkey", "long:back", "locked=0", 1, false },
	{ "F locked: call back is ignored", CALLER "lockkey", "cbkey", "talk=3100 toast=Keys_locked", 1, false },
#if CONFIG_CHANNEL_EDIT
	// Text entry without a keypad (ui.md 2.1): Down steps the last character, OK adds one, long OK keeps; long OK on
	// the channel saves
	{ "F text entry by Up / Down", "ok down down down down down ok ok ok", "down ok long:ok",
	  "screen=channel shows=COUNTY_DMQQ", 3, false },
	{ "F long OK saves the channel", "ok down down down down down ok ok ok down ok long:ok", "long:ok",
	  "writes=1 toast=Saved_channel_3", 1, true },
#endif
	// No programmable keys: the Keys group ends at its three general rows (ui.md 3.1)
	{ "F no key rows without keys", "ok up up up ok up up up up up ok", "down down down", "focus=Long hides=Key_1", 3, false },
#if CONFIG_ZONE_EDIT
	// No CONTEXT: long OK opens a zone's list in Zones and Channel actions in the list (information-architecture 7.5)
	{ "F 23 move the channel in use down", "", "ok down down down down ok long:ok long:ok down ok",
	  "pos=4 writes=1 toast=Position_4_of_16", 10, true },
#endif
};

// The MD-9600's front panel alone on its 128x64 screen (information-architecture.md 7.4): no digits, P1 / P2 as QUICK /
// CONTEXT and named so in the hints, the encoder, P3 / P4 / the orange key as side keys
static const flow_t flows_p[] = {
	{ "P next channel", "", "up", "pos=4", 1, false },
	{ "P next channel by the knob", "", "enc+", "pos=4", 1, false },
	{ "P hints name P1, not *", "", "", "shows=P1_Quick", 0, false },
	{ "P quick settings on P1", "", "quick", "screen=quick", 1, false },
	{ "P key lock on a long P1", "", "long:quick", "locked=1", 1, false },
	{ "P key unlock on a long P1", "long:quick", "long:quick", "locked=0", 1, false },
	{ "P call back on P2", CALLER, "ctx ptt", "txid=91", 2, false },
	{ "P radio check last caller", CALLER, "ctx down down down ok", "checks=1", 5, false },
	{ "P one-shot talk group on P4", "", "tt down ptt", "txid=91 txpriv=0", 3, false },
};
// Side keys only (no QUICK, no Back): no key can unlock, so auto lock never locks; a side key set to key lock still
// locks and unlocks
static const flow_t flows_s[] = {
	{ "S auto lock without an unlock key", "autolock:30", "wait:31000", "locked=0", 0, false },
	{ "S a side key set to key lock", "autolock:30", "lockkey", "locked=1", 1, false },
	{ "S the side key unlocks", "lockkey", "lockkey", "locked=0", 1, false },
};

#if CONFIG_W2_STYLES
// W2WFP display styles (w2wfp.md 30), on the 16-color 240x320 panel: each style's Home, its call states, the received
// emergency, the fallback to the standard Home in the themes a style doesn't take, and the Bright / Dark mode key
#define W2_P25	"p25 chkind:3,p25,OPS_1 dlpos:3 dlmode:p25 wait:300 "
#define W2_DARK	"theme:dark "
static const flow_t flows_w2[] = {
	{ "W2 Tactical Home: preset, protocol, NAC and TG", W2_DARK "style:tactical " W2_P25, "",
	  "screen=home shows=PRESET_03 shows=P25 shows=NAC_293 shows=TG_1", 0, false },
	{ "W2 Tactical Home: a call", W2_DARK "style:tactical " W2_P25, "p25rx:3101234,101",
	  "screen=home shows=RX shows=ID_3101234 shows=TG_101", 0, false },
#if CONFIG_P25_ALIAS
	{ "W2 Tactical Home: the name the caller sent", W2_DARK "style:tactical " W2_P25, "p25rx:3101234,101 p25name:N0CALL",
	  "screen=home shows=N0CALL hides=ID_3101234", 0, false },
	{ "W2 Tactical simple: the last caller's sent name", W2_DARK "w2home style:tactical w2opt:4 " W2_P25
	  "p25rx:3101234,101 p25name:N0CALL wait:500 p25rxend", "wait:300", "screen=home shows=LAST:_N0CALL", 0, false },
	{ "W2 Modern Home: the name the caller sent", W2_DARK "style:modern " W2_P25, "p25rx:3101234,101 p25name:N0CALL",
	  "screen=home centered=N0CALL", 0, false },
	{ "W2 WaveX Home: the name the caller sent", W2_DARK "style:wavex " W2_P25, "p25rx:3101234,101 p25name:N0CALL",
	  "screen=home shows=N0CALL", 0, false },
#endif
	// A caller's name too long for its line scrolls (ui_name_fit): the start, then the end, then the start again
	{ "W2 Tactical Home: a long alias starts at its start", W2_DARK "style:tactical", "rx:9991234,91,g,Alexander_Longname_Of_Station_1",
	  "screen=home shows=ALEXANDER_LO hides=STATION_1", 0, false },
	{ "W2 Tactical Home: a long alias scrolls to its end", W2_DARK "style:tactical",
	  "rx:9991234,91,g,Alexander_Longname_Of_Station_1 wait:7200", "screen=home shows=STATION_1 hides=ALEXANDER", 0, false },
	{ "W2 Tactical Home: a long alias starts again", W2_DARK "style:tactical",
	  "rx:9991234,91,g,Alexander_Longname_Of_Station_1 wait:8800", "screen=home shows=ALEXANDER_LO hides=STATION_1", 0, false },
	{ "W2 WaveX Home: a long alias scrolls to its end", W2_DARK "style:wavex",
	  "rx:9991234,91,g,Alexander_Longname_Of_Station_1 wait:6200", "screen=home shows=Station_1 hides=Alexander", 0, false },
	{ "W2 WaveX Home: the last caller's name whole under LAST", W2_DARK "style:wavex " W2_P25 "w2name:3101234,Alexander_Long16 p25rx:3101234,101 wait:500 p25rxend", "wait:3300",
	  "screen=home shows=LAST shows=Alexander_Long16", 0, false },
	{ "Home: a long talk target scrolls to its end", "style:standard worst", "wait:5000",
	  "screen=home shows=North_America_TG hides=TG_16776415", 0, false },
	{ "Home: a long talk target rests, cut, after two passes", "style:standard worst", "wait:20000",
	  "screen=home shows=TG_16776415_Nor hides=America", 0, false },
	{ "W2 Tactical Home: TA", W2_DARK "style:tactical down down", "takey wait:9000", "screen=home shows=TA", 1, false },
	{ "W2 Modern Home: TA", W2_DARK "style:modern down down", "takey wait:9000", "screen=home shows=TA", 1, false },
	{ "W2 WaveX Home: TA", W2_DARK "style:wavex down down", "takey wait:9000", "screen=home shows=TA", 1, false },
	{ "W2 Tactical Home: a name that fits stays", W2_DARK "style:tactical", "rx:9991234,91,g,N0CALL_Joe wait:6500",
	  "screen=home shows=N0CALL_JOE", 0, false },
	{ "W2 Tactical simple: no preset, protocol or TG", W2_DARK "w2home style:tactical " W2_P25, "p25rx:3101234,101",
	  "screen=home shows=ID_3101234 hides=PRESET hides=TG_101 hides=NAC", 0, false },
	{ "W2 Tactical Home: transmitting", W2_DARK "style:tactical " W2_P25, "pttdown", "screen=home shows=TX", 1, false },
	{ "W2 Tactical simple: the last caller", W2_DARK "w2home style:tactical w2opt:4 " W2_P25 "w2name:3101234,Engine_4 p25rx:3101234,101 wait:500 p25rxend",
	  "wait:300", "screen=home shows=LAST:_ENGINE_4", 0, false },
	{ "W2 Modern Home: channel and zone centered", W2_DARK "style:modern " W2_P25, "",
	  "screen=home centered=OPS_1 hides=PRESET", 0, false },
	{ "W2 Tactical menus: the main menu in the style", W2_DARK "style:tactical " W2_P25, "ok",
	  "screen=hub shows=Contacts", 1, false },
	{ "W2 Tactical menus: Settings in the style", W2_DARK "style:tactical " W2_P25, "ok 7",
	  "screen=*", 2, false },
	{ "W2 Modern menus: the main menu in the style", W2_DARK "style:modern " W2_P25, "ok",
	  "screen=hub shows=Contacts", 1, false },
	{ "W2 Modern menus: Bright mode's contacts", "theme:light style:modern " W2_P25, "ok 1",
	  "screen=*", 2, false },
	// W2WFP (w2wfp.md 33): the menus' status strip and soft keys in the style, and the style set from the radio
	{ "W2 Tactical menus: the style's status strip", W2_DARK "style:tactical " W2_P25, "ok",
	  "screen=hub shows=PT shows=BAT_84% hides=IDLE", 1, false },
	{ "W2 Modern menus: a call's chip in the strip", "theme:light style:modern " W2_P25, "p25rx:3101234,101 ok",
	  "screen=hub shows=RX hides=IDLE", 1, false },
	{ "W2 menus: Display style set on the radio", "theme:light style:modern " W2_P25, "ok 7 2 up up ok ok",	// Modern, WaveX, Standard
	  "shows=Display_style shows=Standard shows=IDLE", 7, false },
	{ "W2 Modern Home: the mode beside the power", W2_DARK "style:modern " W2_P25, "",
	  "screen=home shows=P25", 0, false },
	{ "W2 Modern Home: a long name scaled whole", W2_DARK "style:modern p25 chkind:3,p25,NC_LE_Dispatch_2 dlpos:3 dlmode:p25 wait:300 ", "",
	  "screen=home shows=NC_LE_Dispatch_2", 0, false },
	{ "W2 Tactical Home: a long name whole", W2_DARK "style:tactical p25 chkind:3,p25,NC_LE_Dispatch_2 dlpos:3 dlmode:p25 wait:300 ", "",
	  "screen=home shows=H", 0, false },	// (drawn a letter at a time: the 14th, past where it was cut)
	{ "W2 Modern Home: a call's banner and caller", W2_DARK "style:modern " W2_P25, "p25rx:3101234,101",
	  "screen=home shows=RX centered=ID_3101234 shows=TG_101", 0, false },
	{ "W2 Modern simple: no TG under the caller", W2_DARK "w2home style:modern " W2_P25, "p25rx:3101234,101",
	  "screen=home centered=ID_3101234 hides=TG_101", 0, false },
	{ "W2 Modern Home: transmitting", W2_DARK "style:modern " W2_P25, "pttdown", "screen=home shows=TX", 1, false },
	{ "W2 Modern Home: scanning names the list", W2_DARK "style:modern scanlist:County " W2_P25, "ok 6 1",
	  "scanning=1 shows=County", 3, false },
	{ "W2 Modern Home: the protocol line", W2_DARK "style:modern w2opt:2 " W2_P25, "wait:300",
	  "shows=P25__TG_1__NAC_293", 0, false },
#if 0	// this fork's simulator has no gps: state yet (upstream's came after its base): the clock is checked on the radio
	{ "W2 Modern Home: the clock from GPS time and the offset", W2_DARK "style:modern gps:fix utcoff:-5 " W2_P25, "wait:300",
	  "shows=07:35", 0, false },
#endif
	{ "W2 Modern Home: no GPS time, no clock", W2_DARK "style:modern utcoff:-5 " W2_P25, "wait:300", "hides=07:35 hides=12:35",
	  0, false },
	{ "W2 Modern received emergency", W2_DARK "style:modern " W2_P25, "emergency:3101234,ENGINE_4",
	  "screen=emergency shows=EMERGENCY centered=ENGINE_4", 0, false },
	{ "W2 Tactical received emergency", W2_DARK "style:tactical " W2_P25, "emergency:3101234,ENGINE_4",
	  "screen=emergency shows=EMER shows=ENGINE_4", 0, false },
	{ "W2 a style in high contrast: the standard Home", "style:modern theme:high_contrast " W2_P25, "wait:300",
	  "screen=home shows=Local_repeaters shows=NAC_293", 0, false },
	{ "W2 Bright / Dark mode key: to Bright mode", W2_DARK "style:modern " W2_P25, "brightdarkkey",
	  "toast=Bright_mode set7=1", 1, false },
	{ "W2 Bright / Dark mode key: back to Dark mode", W2_DARK "style:modern " W2_P25 "brightdarkkey wait:3000", "brightdarkkey",
	  "toast=Dark_mode set7=0", 1, false },
	{ "W2 Bright / Dark mode key works locked", W2_DARK "long:quick " W2_P25, "brightdarkkey", "toast=Bright_mode set7=1", 1,
	  false },
	// N2UGS: WaveX's menus: Hub an app grid (its captions in capitals, the digit keys still open), lists in a card
	// N2UGS: a trunked channel's Home names where its receiver really is: the control channel held, or "VC" and the
	// voice channel during a call; a channel set to any NAC (F7E) shows the NAC heard
	{ "Trunk P25: the control channel held, not the channel's", W2_DARK "dlmode:p25 p25ch:F7E,1 p25t:2,0,851012500",
	  "", "screen=home shows=851.0125 hides=VC_", 0, false },
	{ "Trunk P25: VC and the voice channel during a call", W2_DARK "dlmode:p25 p25t:3,201,851537500", "",
	  "screen=home shows=VC_851.5375", 0, false },
	{ "Trunk P25: back on the control channel after the call", W2_DARK "dlmode:p25 p25t:3,201,851537500",
	  "p25t:2,0,851012500", "screen=home shows=851.0125 hides=VC_", 0, false },
	{ "Trunk P25: the control channel's NAC for F7E", W2_DARK "dlmode:p25 p25ch:F7E,1 p25t:2,0,851012500 p25heard:2C1",
	  "", "screen=home shows=NAC_2C1 hides=NAC_F7E", 0, false },
	// The VFO's typed digits show in every style and with Large text (Home kept the old frequency there), and a DMR call
	// doesn't cover them; an AM receiver says AM
	{ "VFO entry: WaveX shows the digits", W2_DARK "style:wavex vfokey", "1 4 6 5",
	  "screen=home entry=1465 showsraw=146.5__ shows=SQ_", 4, false },
	{ "VFO entry: WaveX, Back takes one back", W2_DARK "style:wavex vfokey", "1 4 6 5 back",
	  "screen=home entry=146 showsraw=146.___", 5, false },
	{ "VFO entry: WaveX, OK tunes and the frequency is back", W2_DARK "style:wavex vfokey", "1 4 6 5 5 0 0 ok wait:300",
	  "screen=home entry=none shows=146.5500", 8, false },
	{ "VFO entry: WaveX keys said", W2_DARK "style:wavex vfokey", "1 4 6", "shows=OK_tune__Back_delete", 3, false },
	{ "VFO entry: Large text shows the digits", W2_DARK "ok 7 2 down down down down down ok long:back vfokey", "1 4 6 5",
	  "screen=home entry=1465 showsraw=146.5__", 4, false },
	{ "VFO AM: WaveX says AM", W2_DARK "amvfo style:wavex vfokey quick 4 4 4 back wait:4000", "",
	  "screen=home shows=AM hides=FM", 0, false },
	{ "Trunk P25 WaveX: VC and the voice channel", W2_DARK "style:wavex dlmode:p25 p25t:3,201,851537500", "",
	  "screen=home shows=VC shows=851.5375", 0, false },
	{ "Trunk P25 WaveX: the control channel held", W2_DARK "style:wavex dlmode:p25 p25t:2,0,851012500", "",
	  "screen=home shows=851.0125 hides=VC", 0, false },
#if CONFIG_P25_PHASE2
	// The WaveX call card and a menu's strip name Phase 2 too
	{ "Phase 2 WaveX: the call card", W2_DARK "style:wavex dlmode:p25 p25t2:3,201,851537500 p25rx:3101234,201", "",
	  "screen=home shows=RECEIVING shows=\x81_P25_P2 shows=ID_3101234 shows=TG_201", 0, false },
	{ "Phase 2 Modern: the protocol line", W2_DARK "style:modern w2opt:2 dlmode:p25 p25ch:293,65001 p25t2:3,65001,851537500", "wait:300",
	  "shows=P25_P2_TG_65001_NAC_293", 0, false },
	{ "Phase 2 Tactical menus: the strip", W2_DARK "style:tactical dlmode:p25 p25t2:3,201,851537500", "ok",
	  "screen=hub shows=P25_P2 shows=SITE shows=BAT", 1, false },
	{ "Phase 2 Tactical menus: SITE beside a full battery", W2_DARK "battery:100 style:tactical dlmode:p25 p25t2:3,201,851537500",
	  "ok", "screen=hub shows=P25_P2 shows=SITE shows=BAT_100%", 1, false },
	{ "Phase 2 Standard Home: SITE beside a full battery", W2_DARK "battery:100 dlmode:p25 p25t2:3,201,851537500", "",
	  "screen=home shows=P25_P2 shows=SITE shows=100%", 0, false },
	{ "Phase 2 WaveX: the mode chip beside a four-digit channel", W2_DARK "style:wavex dlmode:p25 p25t2:3,201,851537500 chnumber:3999 wait:300",
	  "", "screen=home shows=CH_3999 shows=SQ_5 shows=P25_P2", 0, false },
#endif
	{ "NAC F7E: shown until a call is heard", W2_DARK "dlmode:p25 p25ch:F7E,1 wait:300", "", "screen=home shows=NAC_F7E", 0,
	  false },
	{ "NAC F7E: the call's NAC while heard", W2_DARK "dlmode:p25 p25ch:F7E,1", "p25rx:3101234,7",
	  "shows=NAC_2A7 hides=NAC_F7E", 0, false },
	{ "NAC F7E: the last NAC heard after the call", W2_DARK "dlmode:p25 p25ch:F7E,1 p25rx:3101234,7", "p25rxend",
	  "screen=home shows=NAC_2A7", 0, false },
	{ "NAC F7E: another channel starts over", W2_DARK "dlmode:p25 p25ch:F7E,1 p25rx:3101234,7 p25rxend",
	  "p25ch:F7E,2 wait:300", "screen=home shows=NAC_F7E hides=NAC_2A7", 0, false },
	{ "NAC set: stays the channel's", W2_DARK "dlmode:p25 p25ch:293,1", "p25rx:3101234,7",
	  "shows=NAC_293 hides=NAC_2A7", 0, false },
	{ "NAC F7E WaveX: the NAC heard", W2_DARK "style:wavex dlmode:p25 p25ch:F7E,1 p25rx:3101234,7", "p25rxend",
	  "screen=home shows=NAC_2A7", 0, false },
	{ "NAC F7E Tactical: the NAC heard", W2_DARK "style:tactical dlmode:p25 p25ch:F7E,1 p25rx:3101234,7", "p25rxend",
	  "screen=home shows=NAC_2A7", 0, false },
	{ "Trunk NXDN: VC and the voice channel", W2_DARK "nxdnt:451250000", "", "screen=home shows=VC_451.25", 0,
	  false },
	{ "Trunk NXDN: the control channel, no VC", W2_DARK "nxdnt:451250000", "nxdnt:0", "screen=home hides=VC_", 0,
	  false },
	{ "Trunk NXDN WaveX: VC and the voice channel", W2_DARK "style:wavex nxdnt:451250000", "",
	  "screen=home shows=VC shows=451.25", 0, false },
#if CONFIG_DMR_TRUNK
	{ "Trunk T3: the TSCC's frequency", W2_DARK "t3 wait:500", "", "screen=home shows=453.625 hides=VC_", 0, false },
	{ "Trunk T3: VC and the payload channel", W2_DARK "t3 wait:300", "t3call:201,452125000",
	  "screen=home shows=VC_452.125", 0, false },
	{ "Trunk T3 WaveX: VC and the payload channel", W2_DARK "style:wavex t3 wait:300", "t3call:201,452125000",
	  "screen=home shows=VC shows=452.125", 0, false },
#endif
	// N2UGS: zones go round like a carousel: P2 (Right) past the last zone comes back to the first, P1 (Left) from the
	// first goes to the last, on the WaveX Home and with the Next / Prev zone keys
	{ "W2 WaveX Home: P2 past the last zone wraps to the first", W2_DARK "style:wavex", "user4 user4 user4",
	  "zone=0 screen=home", 3, false },
	{ "W2 WaveX Home: P1 on the first zone wraps to the last", W2_DARK "style:wavex", "user1", "zone=2 screen=home", 1,
	  false },
	{ "W2 WaveX Home: Next zone key wraps", W2_DARK "style:wavex zone+ zone+", "zone+", "zone=0", 1, false },
	{ "W2 WaveX Home: Prev zone key wraps", W2_DARK "style:wavex", "zone-", "zone=2", 1, false },
	{ "W2 WaveX menus: Hub is an app grid", "theme:light style:wavex", "ok", "screen=hub shows=CONTACTS shows=SETTINGS",
	  1, false },
	{ "W2 WaveX menus: a digit opens a tile", "theme:light style:wavex", "ok 6", "screen=tools shows=Tools", 2, false },
	{ "W2 WaveX menus: all nine tiles on one page", "theme:dark style:wavex", "ok", "shows=SETTINGS shows=SCAN shows=APRS",
	  1, false },
	{ "W2 WaveX menus: Down moves through the tiles", "theme:dark style:wavex", "ok down ok", "screen=messages", 3,
	  false },
	{ "W2 WaveX menus: a list's rows and values", "theme:light style:wavex", "ok 6", "shows=Scan shows=Off", 2,
	  false },
#if CONFIG_APRS_MAP
	// N2UGS: the APRS Map (Tools, last row): the mode first, then the map, or radar rings with no map loaded
#define MAP_AT "theme:light style:wavex pos:429597000,-787000000 "
#define MAP_TOWN MAP_AT "mapfile:data/aprsmap_town.n2map "
	{ "APRS Map: Tools opens the mode", MAP_AT, "ok 6 up ok", "screen=aprs-map-mode shows=Tracking shows=tunes_APRS shows=My_position",
	  4, false },
	{ "APRS Map: no map loaded shows radar", MAP_AT, "ok 6 up ok 2", "screen=aprs-map shows=APRS_Radar hides=Test_Town",
	  5, false },
	{ "APRS Map: a loaded map is checked, then drawn", MAP_TOWN, "ok 6 up ok 2 wait:3000",
	  "screen=aprs-map shows=APRS_Map shows=Test_Town hides=damaged", 6, false },
	{ "APRS Map: a damaged map falls back to radar", MAP_AT "mapfile:data/aprsmap_town_bad.n2map ", "ok 6 up ok 2 wait:3000",
	  "screen=aprs-map shows=Map_damaged", 6, false },
	{ "APRS Map: heard stations are drawn with their calls", MAP_TOWN "aprsst:N2XYZ-9,429650000,-786900000,/> ",
	  "ok 6 up ok 2 wait:3000", "screen=aprs-map shows=N2XYZ-9", 6, false },
	{ "APRS Map: no GPS fix is said", "theme:dark style:wavex pos:nofix ", "ok 6 up ok 2", "screen=aprs-map shows=No_GPS_fix",
	  5, false },
	{ "APRS Map: zoom keys work", MAP_TOWN, "ok 6 up ok 2 up up down 3 1 5", "screen=aprs-map shows=APRS_Map", 11,
	  false },
	{ "APRS Map: tracking tunes the APRS frequency", MAP_TOWN, "ok 6 up ok 1", "screen=aprs-map shows=APRS_Track "
	  "freq=144390000 mode=fm", 5, false },
	{ "APRS Map: leaving tracking gives the channel back", MAP_TOWN, "ok 6 up ok 1 back", "screen=tools vfo=0 pos=3", 6,
	  false },
	{ "APRS Map: My position leaves the radio alone", MAP_TOWN, "ok 6 up ok 2", "screen=aprs-map vfo=0 pos=3", 5,
	  false },
#endif
	// N2UGS: the WaveX Home's status card on a trunked channel: the talkgroup monitored, or the one a call lands on
	{ "W2 WaveX card: an RX group list before any call: GPS", "theme:light style:wavex t3 dlpos:3 t3solo", "",
	  "screen=home hides=MONITORING hides=County hides=ON_TG hides=LAST", 0, false },
	{ "W2 WaveX card: the talkgroup a call lands on", "theme:light style:wavex t3 dlpos:3 t3solo t3call:310", "",
	  "screen=home shows=ON_TG_310 shows=TAC_310 hides=MONITORING", 0, false },
	{ "W2 WaveX card: the last talkgroup landed on", "theme:light style:wavex t3 dlpos:3 t3solo t3call:310 t3call:0",
	  "", "screen=home shows=LAST_TG_310 shows=TAC_310 hides=MONITORING hides=GPS", 0, false },
	{ "W2 WaveX card: a channel with one talkgroup", "theme:light style:wavex t3 dlpos:3 t3solo t3one", "",
	  "screen=home shows=MONITORING_TG_3100 shows=USA hides=County", 0, false },
	{ "W2 WaveX card: a talkgroup picked alone", "theme:light style:wavex t3 dlpos:3 t3solo t3alone t3call:3100", "",
	  "screen=home shows=MONITORING_TG_3100 shows=USA hides=ON_TG hides=County", 0, false },
	{ "W2 WaveX card: names only", "theme:light style:wavex w2tg:2 t3 dlpos:3 t3solo t3call:310", "",
	  "screen=home shows=ON shows=TAC_310 hides=ON_TG", 0, false },
	{ "W2 WaveX card: IDs only", "theme:light style:wavex w2tg:1 t3 dlpos:3 t3solo t3call:310", "",
	  "screen=home shows=ON shows=TG_310 hides=TAC_310", 0, false },
#if CONFIG_SELCALL
	// N2UGS five-tone SelCall (selcall.md): Quick's key 9 on its channel, calls and groups typed, the radio's own ID
	{ "SelCall: Quick 9 opens it", "selcall:idle", "quick 9", "screen=selcall shows=Last_heard shows=My_SelCall_ID shows=100_ms shows=500_ms", 2, false },
	{ "SelCall: Quick 9 is Bright on another channel", "dlmode:fm", "quick 9", "screen=quick", 2, false },
	{ "SelCall: an ID typed, Back deletes a digit", "selcall:idle quick 9", "1 2 3 4 5 back", "screen=selcall shows=1234 hides=12345", 6, false },
	{ "SelCall: OK calls it", "selcall:idle quick 9", "1 2 3 4 5 ok", "tx=1 shows=12345", 6, false },
	{ "SelCall: fewer digits are a group, shown first", "selcall:idle quick 9", "1 2 3 ok", "screen=selcall shows=123AA toast=Group_call:_OK_sends_it tx=0", 4, false },
	{ "SelCall: and the next OK calls it", "selcall:idle quick 9 1 2 3 ok", "ok", "tx=1", 1, false },
	{ "SelCall: the radio's ID is five digits", "selcall:idle quick 9 down down", "4 0 3 ok", "screen=selcall toast=Type_5_digits", 4, false },
	{ "SelCall: the radio's ID is saved", "selcall:idle quick 9 down down", "4 0 3 2 1 ok", "screen=selcall shows=40321 hides=Not_set", 6, false },
	{ "SelCall: tone length and lead-in go round", "selcall:idle quick 9 down down down", "ok down ok", "screen=selcall shows=40_ms shows=1000_ms", 3, false },
	{ "SelCall: Home says it waits for a call", "theme:light style:wavex selcall:wait", "", "screen=home shows=SELCALL", 0, false },
	{ "SelCall: called", "selcall:called", "", "screen=home shows=12345", 0, false },
	{ "SelCall: another radio's call is the last heard", "theme:light style:wavex selcall:other", "", "screen=home shows=LAST_SELCALL shows=54321", 0, false },
#endif
	// The card as it was wherever there is no talkgroup to show: the last caller (MDC-1200 unit, fire tone, DMR)
#if CONFIG_MDC1200
	{ "W2 WaveX card: an analog channel's last MDC-1200 unit", "theme:light style:wavex mdc:idle", "",
	  "screen=home shows=LAST_MDC hides=MONITORING", 0, false },
#endif
#if CONFIG_FIRE_TONES
	{ "W2 WaveX card: an analog channel's last fire tone", "theme:light style:wavex fire:idle", "",
	  "screen=home shows=TONE shows=ENGINE_1 hides=MONITORING", 0, false },
#if CONFIG_DTMF_RX
	{ "Mute until paged: Home says so while a carrier is heard", "theme:light style:wavex fire:mute", "",
	  "screen=home shows=MUTED", 0, false },
	{ "Mute until paged: a page opens the speaker", "theme:light style:wavex fire:latch", "",
	  "screen=home hides=MUTED", 0, false },
	{ "Mute until paged: a key resets it, hiding the banner too", "theme:light style:wavex fire:latch", "back wait:200",
	  "screen=home shows=MUTED", 1, false },
	{ "Mute until paged: PTT doesn't reset it", "theme:light style:wavex fire:latch", "ptt pttup",
	  "screen=home hides=MUTED", 1, false },
#endif
#endif
#if CONFIG_DSTAR
	{ "W2 WaveX Home: a D-STAR channel says D-STAR, not FM", "theme:light style:wavex dstar dlmode:dstar", "",
	  "mode=dstar screen=home shows=D-STAR hides=CSQ", 0, false },
#endif
	{ "W2 WaveX card: a DMR channel's last caller", "theme:light style:wavex " CALLER, "",
	  "screen=home shows=LAST shows=Joe hides=MONITORING", 0, false },
	{ "W2 WaveX card: a trunked channel's last caller before a talkgroup", "theme:light style:wavex t3 dlpos:3 t3solo "
	  CALLER, "", "screen=home shows=LAST shows=Joe hides=ON_TG hides=LAST_TG", 0, false },
	{ "W2 WaveX card: a conventional channel names no talkgroup", "theme:light style:wavex t3 dlpos:1", "",
	  "screen=home hides=GPS hides=MONITORING hides=ON_TG", 0, false },
	{ "W2 WaveX card: no talkgroup on a trunked channel before a call", "theme:light style:wavex gpson t3 dlpos:3 t3solo "
	  "wait:1500", "", "screen=home hides=GPS hides=MONITORING hides=LAST_TG", 0, false },
	{ "W2 WaveX card: a talkgroup once a call lands", "theme:light style:wavex gpson t3 dlpos:3 t3solo "
	  "wait:1500 t3call:310", "", "screen=home shows=ON_TG_310", 0, false },
	{ "W2 Bright / Dark mode from high contrast goes dark", "theme:high_contrast " W2_P25, "brightdarkkey",
	  "toast=Dark_mode set7=0", 1, false },
};
#endif

static void run_flow(const flow_t *f, const sim_geom_t *g, sim_map_t map, const char *mapname)
{
#if CONFIG_TETRA
	// The other flows count key presses through the Mode row and Tools as they are without the optional receivers:
	// uiFlowTest runs them
	if (strncmp(f->name, "TETRA", 5) != 0 && strncmp(f->name, "AUTO", 4) != 0)
		return;
#endif
	if (strcmp(f->name, "G GPS grid page") == 0 && g->h - 2 * g->inset_tb >= UI_TALL_PX)
		return; // On a tall panel the locator already appears on Status.

	char err[300];
	char exp[300];
	sim_reset(g, map);
	flows_run++;
	if (!sim_run(f->setup, err, sizeof err)) {
		printf("FAIL %s [%s] setup: %s\n", f->name, mapname, err);
		fails++;
		return;
	}
	uint32_t writes0 = sim_rec.codeplug_writes;
	sim_count_reset();
	if (!sim_run(f->script, err, sizeof err)) {
		printf("FAIL %s [%s]: %s\n", f->name, mapname, err);
		fails++;
		return;
	}
	int n = sim_presses();
	// expect tokens: "a=b c=d" -> "expect:a=b expect:c=d"
	char *o = exp;
	const char *p = f->expect;
	while (*p && o < exp + sizeof exp - 16) {
		while (*p == ' ')
			p++;
		if (!*p)
			break;
		memcpy(o, "expect:", 7);
		o += 7;
		while (*p && *p != ' ' && o < exp + sizeof exp - 2)
			*o++ = *p++;
		*o++ = ' ';
	}
	*o = 0;
	if (!sim_run(exp, err, sizeof err)) {
		printf("FAIL %s [%s]: %s\n", f->name, mapname, err);
		fails++;
	}
	if (n > f->budget) {
		printf("FAIL %s [%s]: %d presses, budget %d\n", f->name, mapname, n, f->budget);
		fails++;
	}
	if (!f->writes && sim_rec.codeplug_writes != writes0) {
		printf("FAIL %s [%s]: wrote the codeplug while only operating (P7)\n", f->name, mapname);
		fails++;
	}
}

// ---- crawler ----

#define CRAWL_MAX	400
static const char *const crawl_keys[] = { "ok", "down", "up", "ctx", "quick", "1", "2", "3", "4", "5", "6", "7", "0" };
#define NKEYS	(sizeof crawl_keys / sizeof crawl_keys[0])

typedef struct {
	char path[96];
	char sig[40];
} node_t;
static node_t nodes[CRAWL_MAX];
static int n_nodes;

#define WORLD	"msg:9991234,Meet_at_the_north_lot call:9995678,3100,g wait:11000 "

static bool replay(const sim_geom_t *g, sim_map_t map, const char *path, ui_app_status_t *st)
{
	char err[300], buf[200];
	sim_reset(g, map);
	snprintf(buf, sizeof buf, WORLD "%s", path);
	if (!sim_run(buf, err, sizeof err))
		return false;
	ui_app_status(st);
	return true;
}

static void signature(const ui_app_status_t *st, char *sig, size_t len)
{
	snprintf(sig, len, "%s/%u/%s", st->screen, st->depth, st->locked ? "L" : "");
}

static void crawl(const sim_geom_t *g, sim_map_t map, const char *mapname)
{
	ui_app_status_t st;
	n_nodes = 0;
	if (!replay(g, map, "", &st))
		return;
	snprintf(nodes[0].path, sizeof nodes[0].path, "%s", "");
	signature(&st, nodes[0].sig, sizeof nodes[0].sig);
	n_nodes = 1;
	for (int i = 0; i < n_nodes; i++) {
		if (strlen(nodes[i].path) > 60)
			continue;
		for (size_t k = 0; k < NKEYS && n_nodes < CRAWL_MAX; k++) {
			char path[96];
			snprintf(path, sizeof path, "%s%s%s", nodes[i].path, nodes[i].path[0] ? " " : "", crawl_keys[k]);
			if (!replay(g, map, path, &st))
				continue;	// a key this map doesn't have
			if (strcmp(st.screen, "confirm") == 0 && strstr(path, "ok ok"))
				continue;
			char sig[40];
			signature(&st, sig, sizeof sig);
			bool seen = false;
			for (int j = 0; j < n_nodes && !seen; j++)
				seen = strcmp(nodes[j].sig, sig) == 0;
			if (seen)
				continue;
			snprintf(nodes[n_nodes].path, sizeof nodes[n_nodes].path, "%s", path);
			snprintf(nodes[n_nodes].sig, sizeof nodes[n_nodes].sig, "%s", sig);
			n_nodes++;
		}
	}
	// Field-use screens: the shortest way there is at most 3 levels (P4; quick settings and actions also open on
	// top of deeper screens, which is fine)
	for (int i = 0; i < n_nodes; i++) {
		char name[sizeof nodes[i].sig];
		snprintf(name, sizeof name, "%s", nodes[i].sig);
		char *slash = strchr(name, '/');
		if (slash != NULL)
			*slash = 0;
		int best = 99;
		bool field = false;
		for (int j = 0; j < n_nodes; j++) {
			ui_app_status_t s;
			if (strncmp(nodes[j].sig, name, strlen(name)) != 0 || nodes[j].sig[strlen(name)] != '/')
				continue;
			unsigned d = 0;
			sscanf(nodes[j].sig + strlen(name) + 1, "%u", &d);
			if ((int)d < best)
				best = (int)d;
			if (j == i && replay(g, map, nodes[j].path, &s))
				field = s.field_use;
		}
		if (field && best > 3) {
			printf("FAIL crawl [%s] %s: field-use screen %d levels deep at best (P4)\n", mapname, name, best);
			fails++;
		}
	}
	// Check each screen found
	int screens = 0;
	for (int i = 0; i < n_nodes; i++) {
		ui_app_status_t s0, s1;
		char path[160], err[300];
		if (!replay(g, map, nodes[i].path, &s0) || s0.locked)
			continue;
		screens++;
		// About has no strip while idle (the owner's call); it comes back with RX / TX (checked below with PTT)
		if (!s0.strip_drawn && strcmp(s0.screen, "diag") != 0 && strcmp(s0.screen, "about") != 0) {
			printf("FAIL crawl [%s] %s: no status strip (P2)\n", mapname, s0.screen);
			fails++;
		}
		// Text entry is the one exception to P4 (principles 4): BACK deletes, and leaves once the field is empty
		if (s0.depth > 0 && strcmp(s0.screen, "text") != 0) {
			snprintf(path, sizeof path, "%s back", nodes[i].path);
			if (replay(g, map, path, &s1) && s1.depth >= s0.depth && strcmp(s1.screen, s0.screen) == 0) {
				printf("FAIL crawl [%s] %s: BACK doesn't leave it (P4) via '%s'\n", mapname, s0.screen,
				       nodes[i].path);
				fails++;
			}
		}
		snprintf(path, sizeof path, "%s long:back", nodes[i].path);
		if (replay(g, map, path, &s1) && (s1.depth != 0 || strcmp(s1.screen, "home") != 0) &&
				strcmp(s0.screen, "hotspot") != 0) {
			printf("FAIL crawl [%s] %s: long BACK doesn't reach Home (P4)\n", mapname, s0.screen);
			fails++;
		}
		if (map != SIM_MAP_F) {
			// Long QUICK locks from Home only; in a menu it must not lock mid-task (P3)
			snprintf(path, sizeof path, "%s long:quick", nodes[i].path);
			bool home = s0.depth == 0 && strcmp(s0.screen, "home") == 0;
			if (replay(g, map, path, &s1) && s1.locked != home) {
				printf("FAIL crawl [%s] %s: long QUICK %s (P3)\n", mapname, s0.screen,
				       home ? "doesn't lock on Home" : "locks in a menu");
				fails++;
			}
			snprintf(path, sizeof path, "%s long:ctx", nodes[i].path);
			if (replay(g, map, path, &s1) && sim_view()->ch.mode == RADIO_MODE_DMR &&
					strcmp(s1.screen, "picker") != 0 && strcmp(s0.screen, "hotspot") != 0) {
				printf("FAIL crawl [%s] %s: long CONTEXT isn't the talk target picker (P3)\n", mapname,
				       s0.screen);
				fails++;
			}
		}
		// PTT from any screen: the strip shows TX
		snprintf(path, sizeof path, "%s pttdown", nodes[i].path);
		if (replay(g, map, path, &s1)) {
			if (sim_view()->state != RS_TX && sim_view()->state != RS_TX_DENIED) {
				printf("FAIL crawl [%s] %s: PTT didn't transmit\n", mapname, s0.screen);
				fails++;
			} else if (!s1.strip_drawn && strcmp(s1.screen, "diag") != 0) {
				printf("FAIL crawl [%s] %s: no TX pill while transmitting (P2)\n", mapname, s0.screen);
				fails++;
			}
		}
		(void)err;
	}
	printf("# crawl [%s]: %d screens and states checked\n", mapname, screens);
}

// About (Settings > Advanced): every word readable at every display class (nothing shortened with an ellipsis, all
// the way to the end), no status strip while idle, the strip back while transmitting
static void about_checks(void)
{
	char err[300];
	for (int g = 0; g < sim_geom_count; g++) {
		const char *gn = sim_geoms[g].name;
		ui_app_status_t st;
		sim_reset(&sim_geoms[g], SIM_MAP_K);
		if (!sim_run("ok 7 up ok ok", err, sizeof err)) {
			printf("FAIL about [%s]: %s\n", gn, err);
			fails++;
			continue;
		}
		sim_rec.shortened = 0;
		sim_run("wait:200 down down down down down down down down down down down down down down down down down down down "
			"down down down", err, sizeof err);
		ui_app_status(&st);
		if (strcmp(st.screen, "about") != 0 || sim_rec.shortened != 0) {
			printf("FAIL about [%s]: on %s, %u texts shortened\n", gn, st.screen, (unsigned)sim_rec.shortened);
			fails++;
		}
		if (st.strip_drawn) {
			printf("FAIL about [%s]: the status strip is drawn while idle\n", gn);
			fails++;
		}
		sim_run("pttdown wait:200", err, sizeof err);
		ui_app_status(&st);
		if (!st.strip_drawn) {
			printf("FAIL about [%s]: no strip while transmitting (P2)\n", gn);
			fails++;
		}
		sim_run("pttup", err, sizeof err);
		// In every language built, the whole text fits its buffer: scrolling a line at a time passes where the
		// contributors are listed and ends on the last line (the codec's)
		for (uint8_t l = 0; l < lang_count(); l++) {
			if (!lang_built(l))
				continue;
			bool where = false, last = false;
			sim_reset(&sim_geoms[g], SIM_MAP_K);
			lang_set(l);
			if (sim_run("ok 7 up ok ok wait:200", err, sizeof err)) {
				for (int i = 0; i < 40 && !last; i++) {
					where = where || sim_run("expect:shows=github.com/radiofoundry", err, sizeof err);
					last = sim_run("expect:shows=DVSI", err, sizeof err);
					sim_run("down", err, sizeof err);
				}
			}
			if (!where || !last) {
				printf("FAIL about [%s %s]: %s not shown\n", gn, lang_code(l), !where ? "the contributors line" :
					"the last line");
				fails++;
			}
		}
		lang_set(LANG_ENGLISH);
	}
}

// Transmitting, at every display class: a private call shows the contact's name, even a 16-character one (the ID
// gives way first), and its title says "Private" where a group call's has "TG"; a group call never says "Private"
static void call_screen_checks(void)
{
	static const struct { const char *name, *script, *expect; } cases[] = {
		{ "private to a contact", "9 9 9 1 2 3 4 ok wait:5000 pttdown", "txpriv=1 shows=Q1ABC_Joe shows=Private_999" },
		{ "private, long name", "worst 9 9 9 9 9 9 9 ok wait:5000 pttdown",
		  "txpriv=1 shows=Christo shows=Wood shows=Private_999" },
		{ "private, no contact", "9 9 9 5 5 5 5 down ok wait:5000 pttdown", "txpriv=1 shows=9995555 shows=Private_999" },
		{ "group", "3 1 0 0 ok wait:5000 pttdown", "txpriv=0 shows=TG_3100 hides=Private" },
		{ "FM", "down pttdown wait:1000", "shows=TALKING shows=0:02/3:00 shows=147.660" },
#if CONFIG_P25
		{ "P25", "dlmode:p25 pttdown", "shows=TALKING shows=NAC_293 shows=TG_1" },
#endif
#if CONFIG_NXDN
		{ "NXDN96", "dlmode:nxdn pttdown", "shows=TALKING shows=RAN_1_9600 shows=TG_1" },
		{ "NXDN48", "nxdn ok 4 up ok quick 4 back quick 4 back wait:4000 pttdown",
		  "mode=nxdn shows=TALKING shows=RAN_1_4800 shows=TG_1" },
#endif
#if CONFIG_YSF
		{ "YSF V/D1", "dlmode:ysf ysfdt:0 pttdown", "shows=TALKING shows=N0CALL shows=DG_42_V/D-1" },
		{ "YSF DN", "dlmode:ysf pttdown", "shows=TALKING shows=N0CALL shows=DG_42_DN" },
		{ "YSF VW", "dlmode:ysf ysfdt:3 pttdown", "shows=TALKING shows=N0CALL shows=DG_42_VW" },
#endif
	};
	char err[300], buf[200];
	for (int g = 0; g < sim_geom_count; g++) {
		for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
			sim_reset(&sim_geoms[g], SIM_MAP_K);
			snprintf(buf, sizeof buf, "%s", cases[i].script);
			bool ok = sim_run(buf, err, sizeof err);
			char *o = buf;	// "a=b c=d" -> "expect:a=b expect:c=d"
			for (const char *p = cases[i].expect; ok && *p && o < buf + sizeof buf - 16;) {
				while (*p == ' ')
					p++;
				memcpy(o, "expect:", 7);
				o += 7;
				while (*p && *p != ' ' && o < buf + sizeof buf - 2)
					*o++ = *p++;
				*o++ = ' ';
			}
			*o = 0;
			if (ok)
				ok = sim_run(buf, err, sizeof err);
			if (!ok) {
				printf("FAIL call screen %s [%s]: %s\n", cases[i].name, sim_geoms[g].name, err);
				fails++;
			}
		}
	}
}

// Tools > APRS > Stations heard, at every display class: a station with a position shows how far and which way it is
// from ours, beside the longest call there is, kept whole. No position of ours, or none of the station's: the row is
// the call and its age, as before.
// EP: our position none / fixed x the station's none / valid (QJ4XYZ has none)
static void heard_checks(void)
{
	static const struct { const char *name, *setup; bool range; } cases[] = {
		{ "both positions", "", true },
		{ "no position of ours", "aprs:nopos ", false },
	};
	char err[300], buf[200];
	for (int g = 0; g < sim_geom_count; g++) {
		for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
			sim_reset(&sim_geoms[g], SIM_MAP_K);
			snprintf(buf, sizeof buf, "%sok 6 8 up up ok expect:screen=aprs-heard expect:shows=Q4WABC-15 "
				 "expect:shows=QJ4XYZ expect:%s=14.5_km_NE", cases[i].setup,
				 cases[i].range ? "shows" : "hides");
			if (!sim_run(buf, err, sizeof err)) {
				printf("FAIL stations heard %s [%s]: %s\n", cases[i].name, sim_geoms[g].name, err);
				fails++;
			}
		}
	}
	// Packets without a position since the last one: the row's age is the position's (10 min), not the last
	// packet's (1 min), so it says how old the range is
	sim_reset(&sim_geoms[0], SIM_MAP_K);
	if (!sim_run("wait:600000 ok 6 8 up up ok expect:shows=14.5_km_NE expect:shows=10m expect:hides=1m", err,
		     sizeof err)) {
		printf("FAIL stations heard position age [%s]: %s\n", sim_geoms[0].name, err);
		fails++;
	}
	// BVA on the row's width: a display too narrow for the call, the range and the age gives up the range, never
	// the call (96 px: under 20 cells, the call and the range alone are 20)
	sim_reset(sim_geom_find("96x64m"), SIM_MAP_K);
	if (!sim_run("ok 6 8 up up ok expect:screen=aprs-heard expect:shows=Q4WABC-15 expect:hides=km", err, sizeof err)) {
		printf("FAIL stations heard narrow [96x64m]: %s\n", err);
		fails++;
	}
}

// Detail rows remain reachable on the smallest panel; only Message opens another screen.
static void station_checks(void)
{
	static const struct { const char *name, *script; } cases[] = {
		{ "position", "wait:600000 ok 6 8 up up ok ok expect:screen=aprs-station expect:count=10 "
		  "down expect:shows=14.5_km_NE down expect:shows=1m down expect:shows=Direct "
		  "down expect:shows=10m down expect:shows=19_km/h down expect:shows=40 "
		  "down expect:shows=/> down expect:shows=On_the_road down expect:focus=Packets expect:shows=3 "
		  "ok expect:screen=aprs-station" },
		{ "no local position", "aprs:nopos ok 6 8 up up ok ok expect:count=8 down expect:shows=Heard" },
		{ "no speed", "aprs:nospeed ok 6 8 up up ok ok expect:count=7 down down down down expect:shows=/>" },
		{ "no station position", "ok 6 8 up up ok down ok expect:count=5 down down "
		  "expect:shows=Via_digipeater down expect:shows=At_home down expect:shows=Packets" },
		{ "speed unknown", "aprs:speedunknown ok 6 8 up up ok ok expect:count=8 "
		  "down down down down expect:focus=Course expect:shows=40 expect:hides=Speed" },
		{ "course unknown", "aprs:courseunknown ok 6 8 up up ok ok expect:count=8 "
		  "down down down down expect:focus=Speed expect:shows=19_km/h down expect:focus=Symbol" },
		{ "known zero motion", "aprs:zero ok 6 8 up up ok ok expect:count=9 "
		  "down down down down expect:focus=Speed expect:shows=0_km/h down expect:focus=Course expect:shows=0" },
		{ "equal ages", "wait:600000 aprs:sameage ok 6 8 up up ok ok expect:count=9 "
		  "down down expect:focus=Heard expect:shows=1m down expect:focus=Direct down expect:focus=Speed" },
		{ "position lost while open", "wait:600000 ok 6 8 up up ok ok aprs:stationnopos down "
		  "expect:count=6 expect:shows=Q4WABC-15 expect:focus=Heard expect:hides=km "
		  "down expect:focus=Direct down expect:focus=Symbol" },
		{ "empty text and symbol", "aprs:emptytext ok 6 8 up up ok ok expect:count=7 "
		  "up expect:focus=Packets up expect:focus=Course" },
		{ "retained text", "aprs:longtext ok 6 8 up up ok ok up up "
		  "expect:focus=12345678901234567890123" },
		{ "reordered detail", "ok 6 8 up up ok ok aprs:reorder down expect:count=9 "
		  "expect:shows=Q4WABC-15 expect:shows=14.5_km_NE up ok expect:screen=compose expect:shows=Q4WABC-15" },
		{ "evicted", "ok 6 8 up up ok ok aprs:evict down expect:count=2 expect:shows=No_longer_in_list "
		  "up ok expect:screen=compose expect:shows=Q4WABC-15" },
	};
	char err[300];
	for (int g = 0; g < sim_geom_count; g++) {
		for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
			sim_reset(&sim_geoms[g], SIM_MAP_K);
			if (!sim_run(cases[i].script, err, sizeof err)) {
				printf("FAIL station detail %s [%s]: %s\n", cases[i].name, sim_geoms[g].name, err);
				fails++;
			}
		}
	}
}

// A radio without a battery (CAP_NO_BATTERY), at every display class: no percentage in the status strip, no battery
// warning, and no Battery page, Battery saver or Low battery warning in the lists (Tools keep their numbers, Battery
// is the last one; in Settings the other rows move up). With a
// battery they are all there
// A split DMR VFO on Home, at every display class: the whole TX frequency in the top row, or the whole offset among
// the chips where there is no top row; never shortened (the step gives way first)
static void vfo_split_dmr_checks(void)
{
	char err[300];
	for (int g = 0; g < sim_geom_count; g++) {
		sim_reset(&sim_geoms[g], SIM_MAP_K);
		bool ok = sim_run("ok 4 up ok quick 4 6 1 4 7 0 1 2 5 0 ok back", err, sizeof err);
		if (ok)
			ok = sim_run(ui_layout.zone_y >= 0 ? "expect:txfreq=147012500 expect:shows=VFO__TX_147.0125" :
				     "expect:txfreq=147012500 expect:shows=+492.5k", err, sizeof err);
		if (!ok) {
			printf("FAIL VFO split on DMR [%s]: %s\n", sim_geoms[g].name, err);
			fails++;
		}
	}
}

#if CONFIG_GPS_SKY
static void gps_format_checks(void)
{
	static const struct { uint8_t format; const char *expect; } cases[] = {
		{ UI_POS_DEGREES, "expect:shows=42.360100_N" },
		{ UI_POS_DMS, "expect:shows=42_21'36.3\"N expect:hides=42.360100_N" },
		{ UI_POS_GRID, "expect:shows=FN42li expect:hides=42.360100_N" },
#if CONFIG_GPS_UTM
		// Boston (42.3601 N, 71.0589 W), independently projected with PROJ EPSG:32619.
		{ UI_POS_UTM, "expect:shows=19N_330448E expect:shows=4691812N expect:hides=42.360100_N" },
#endif
	};
	char err[300];
	for (int g = 0; g < sim_geom_count; g++) {
		for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
			sim_reset(&sim_geoms[g], SIM_MAP_K);
			ui_svc_setting_set(UI_SET_POS_FORMAT, cases[i].format);
			if (!sim_run("ok 6 2 expect:screen=gps expect:shows=4_km/h", err, sizeof err) ||
			    !sim_run(cases[i].expect, err, sizeof err)) {
				printf("FAIL GPS format %u [%s]: %s\n", cases[i].format, sim_geoms[g].name, err);
				fails++;
			}
		}
	}
}
#endif

static void no_battery_checks(void)
{
	static const struct { const char *name, *script, *expect; } cases[] = {
		{ "strip with a battery", "", "shows=84%" },
		{ "strip", "nobattery", "hides=%" },
		{ "no warning", "nobattery battery:14", "banner=none" },
		{ "Tools with a battery", "ok 6 9", "screen=info shows=Battery" },
		{ "Battery voltage", "battery-mv:7600 ok 6 9", "screen=info shows=7.6_V" },
		{ "Tools", "nobattery ok 6", "hides=Battery" },
		{ "Tools keep their numbers", "nobattery ok 6 7", "screen=diag" },
		{ "Tools: Roaming is 6", "nobattery ok 6 6", "screen=roaming" },
		{ "Tools: no Battery to open", "nobattery ok 6 9", "toast=No_item" },
		{ "Power settings with a battery", "ok 7 7", "shows=Battery_saver shows=Low_battery" },
		{ "Power settings", "nobattery ok 7 7", "hides=Battery_saver hides=Low_battery shows=Auto_power_off" },
		// a radio that measures its DC input: the last tool is Supply with the reading, nothing battery-only
		{ "Tools: Supply", "supply:13800 " TOOLS_LAST_EXISTING, "shows=Supply shows=13.8_V hides=Battery" },
		{ "Supply page", "supply:13800 ok 6 9", "screen=info shows=13.8_V hides=%" },
		{ "Supply: no warning", "supply:9000 battery:14", "banner=none hides=%" },
		{ "Supply: no battery settings", "supply:13800 ok 7 7", "hides=Battery_saver hides=Low_battery" },
	};
	char err[300], buf[200];
	for (int g = 0; g < sim_geom_count; g++) {
		for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
			sim_reset(&sim_geoms[g], SIM_MAP_K);
			snprintf(buf, sizeof buf, "%s", cases[i].script);
			bool ok = sim_run(buf, err, sizeof err);
			char *o = buf;	// "a=b c=d" -> "expect:a=b expect:c=d"
			for (const char *p = cases[i].expect; ok && *p && o < buf + sizeof buf - 16;) {
				while (*p == ' ')
					p++;
				memcpy(o, "expect:", 7);
				o += 7;
				while (*p && *p != ' ' && o < buf + sizeof buf - 2)
					*o++ = *p++;
				*o++ = ' ';
			}
			*o = 0;
			if (ok)
				ok = sim_run(buf, err, sizeof err);
			if (!ok) {
				printf("FAIL no battery %s [%s]: %s\n", cases[i].name, sim_geoms[g].name, err);
				fails++;
			}
		}
	}
}

// The volume bar when the knob turns (#354): over whatever screen is open, 3 s after the last change; never at
// power-up, for an unchanged level, a radio without a knob or the debug link taking over. EP and BVA cases, then a
// seeded property run: the bar shows exactly when the knob's level changed in the last 3 s, at that level
#if CONFIG_VOLUME_BAR
static bool vol_run(const sim_geom_t *g, const char *script, const char *expect, char *err, size_t len)
{
	char buf[600];
	sim_reset(g, SIM_MAP_K);
	snprintf(buf, sizeof buf, "%s", script);
	if (!sim_run(buf, err, len))
		return false;
	char *o = buf;
	for (const char *p = expect; *p && o < buf + sizeof buf - 16;) {
		while (*p == ' ')
			p++;
		memcpy(o, "expect:", 7);
		o += 7;
		while (*p && *p != ' ' && o < buf + sizeof buf - 2)
			*o++ = *p++;
		*o++ = ' ';
	}
	*o = 0;
	return sim_run(buf, err, len);
}

static void volume_bar_checks(void)
{
	static const struct { const char *name, *script, *expect; } cases[] = {
		{ "a turn shows the level", "knob:50 knob:75", "volbar=12 shows=Vol wake=1 screen=home" },
		{ "power-up: none", "knob:50", "volbar=-1" },
		{ "the same level: none", "knob:50 wait:4000 knob:50", "volbar=-1" },
		{ "down to silent", "knob:50 knob:0", "volbar=0" },
		{ "a whisper is not silent", "knob:50 knob:1", "volbar=1" },
		{ "full", "knob:50 knob:100", "volbar=16" },
		{ "still there at 2.9 s", "knob:50 knob:60 wait:2900", "volbar=10" },
		{ "gone at 3 s", "knob:50 knob:60 wait:3000", "volbar=-1 hides=Vol" },
		{ "a turn at 2 s keeps it", "knob:50 knob:60 wait:2000 knob:70 wait:2900", "volbar=11" },
		{ "over a menu, which stays", "ok knob:50 knob:60", "volbar=10 screen=hub" },
		{ "no knob: none", "softvol knob:50 knob:75", "volbar=-1" },
		{ "the debug link takes over: none", "knob:50 override:80", "volbar=-1" },
		{ "and gives it back: none", "knob:50 override:80 knob:30", "volbar=-1" },
		{ "a turn after it gave back", "knob:50 override:80 knob:30 knob:40", "volbar=6" },
		{ "the debug link takes over while it shows: gone", "knob:50 knob:75 override:0", "volbar=-1 hides=Vol" },
		{ "Home: in the hint row", "knob:50 knob:60", "volbar_at=bottom" },
		{ "over Quick", "quick knob:50 knob:60", "volbar=10 screen=quick" },
		{ "hints off: in the strip", "hints:off knob:50 knob:60", "volbar=10 volbar_at=top" },
	};
	char err[300];
	for (int g = 0; g < sim_geom_count; g++) {
		for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
			if (!vol_run(&sim_geoms[g], cases[i].script, cases[i].expect, err, sizeof err)) {
				printf("FAIL volume bar %s [%s]: %s\n", cases[i].name, sim_geoms[g].name, err);
				fails++;
			}
		}
	}
	// Where Quick's tiles fill the bottom row (160x128) the bar goes to the strip and cuts no tile
	if (!vol_run(sim_geom_find("160x128"), "quick knob:50 knob:60", "volbar_at=top", err, sizeof err)) {
		printf("FAIL volume bar Quick 160x128 in the strip: %s\n", err);
		fails++;
	}
	// Property: random turns and pauses against a model of the rule
	uint32_t seed = 0x354u;
	const sim_geom_t *g = sim_geom_find("160x128");
	for (int it = 0; it < 200; it++) {
		char script[500] = "knob:50", expect[40], err2[300];
		int level = 50, since = 1 << 20;	// ms since the last change
		size_t n = strlen(script);
		for (int k = 0; k < 6; k++) {
			seed = seed * 1103515245u + 12345u;
			int pct = (int)((seed >> 8) % 101u), wait = (int)((seed >> 20) % 5u) * 1000;
			if ((seed >> 4) % 3u == 0)
				pct = level;		// the same level again
			int w = snprintf(script + n, sizeof script - n, " knob:%d wait:%d", pct, wait);
			if (w < 0 || (size_t)w >= sizeof script - n) {
				script[n] = 0;	// the buffer is full: drop the cut step, the steps so far make the case
				break;
			}
			n += (size_t)w;
			since = pct != level ? wait : since + wait;
			level = pct;
		}
		int step = level == 0 ? 0 : (level * RADIO_VOLUME_MAX + 50) / 100;
		step = level != 0 && step < 1 ? 1 : step;
		snprintf(expect, sizeof expect, "volbar=%d", since < 3000 ? step : -1);
		if (!vol_run(g, script, expect, err2, sizeof err2)) {
			printf("FAIL volume bar property [%s]: %s\n", script, err2);
			fails++;
			break;
		}
	}
}
#endif

// A page's title is centered on every display class. Where it shares the status strip (displays under UI_TALL_PX)
// the battery gives way to it; on tall displays the strip above the title row keeps the battery
static void title_row_checks(void)
{
	char err[300], buf[200];
	for (int g = 0; g < sim_geom_count; g++) {
		bool merged = sim_geoms[g].h - 2 * sim_geoms[g].inset_tb < UI_TALL_PX;	// as ui_draw_top's gfx_height()
		sim_reset(&sim_geoms[g], SIM_MAP_K);
		snprintf(buf, sizeof buf, "ok 7 expect:screen=settings expect:centered=Settings expect:%s=%%", merged ? "hides" : "shows");
		bool ok = sim_run(buf, err, sizeof err);
		if (ok) {	// a group page, opened from its sentence case row
			sim_reset(&sim_geoms[g], SIM_MAP_K);
			snprintf(buf, sizeof buf, "ok 7 3 expect:centered=Talk_&_Listen");
			ok = sim_run(buf, err, sizeof err);
		}
		if (!ok) {
			printf("FAIL title row [%s]: %s\n", sim_geoms[g].name, err);
			fails++;
		}
	}
}

// Home's talk target line drops a contact name that only repeats the ID ("TG 201 TG 201" on the DB25-D, 2026-10-17)
#if CONFIG_DMR_REPLAY
static void replay_key_checks(void)
{
	char err[240];
	sim_reset(&sim_geoms[3], SIM_MAP_K);
	if (!sim_run("replaykey expect:toast=Enable_Record_calls_first expect:shows=Record", err, sizeof err)) {
		printf("FAIL DMR recording off message: %s\n", err);
		fails++;
	}
	if (!ui_svc_setting_set(UI_SET_DMR_REPLAY, 1) ||
	    !sim_run("replaykey", err, sizeof err) || !sim_view()->dmr.replay_playing ||
	    !sim_run("replaykey", err, sizeof err) || sim_view()->dmr.replay_playing) {
		printf("FAIL DMR Replay programmable action: %s\n", err);
		fails++;
	}
#if CONFIG_NXDN
	if (!sim_run("vfokey dlmode:nxdn replaykey", err, sizeof err) || !sim_view()->dmr.replay_playing ||
	    !sim_run("replaykey", err, sizeof err) || sim_view()->dmr.replay_playing) {
		printf("FAIL NXDN Replay programmable action: %s\n", err);
		fails++;
	}
#endif
}
#endif

static void home_options_checks(void)
{
	char err[240];
	const sim_geom_t *g = &sim_geoms[0];
#if CONFIG_DUAL_WATCH
	sim_reset(g, SIM_MAP_K);
	bool dual_ok = sim_run("quick 7 ctx 3 5 ok expect:dual=1 expect:shows=DUAL", err, sizeof err);
	ui_apply_setting(UI_SET_HOME_COMPACT_DUAL, 1);
	if (!dual_ok || !sim_run("wait:200 expect:dual=1 expect:shows=DUAL expect:hides=Heard", err, sizeof err)) {
		printf("FAIL compact Dual Watch: %s\n", err);
		fails++;
	}
#endif
	sim_reset(g, SIM_MAP_K);
	bool zone_ok = sim_run("expect:shows=Local", err, sizeof err);
	ui_apply_setting(UI_SET_HOME_ZONE, 0);
	if (!zone_ok || !sim_run("wait:200 expect:hides=Local", err, sizeof err)) {
		printf("FAIL Home zone option: %s\n", err);
		fails++;
	}
}

#if CONFIG_SCAN
static void scan_channel_number_checks(void)
{
	static const struct { const char *geom; unsigned style; bool pink; } cases[] = {
		{ "128x64", UI_STYLE_RADIOFOUNDRY, false },
	};
	static const char name[] = "NORTHERN LINK FM";
	for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
		char error[240] = "";
		const char *number = cases[i].pink ? "100 NORTHERN LINK FM" : "100";
		sim_reset(sim_geom_find(cases[i].geom), SIM_MAP_K);
		ui_svc_setting_set(UI_SET_CLASSIC_STYLE, cases[i].style);
		ui_apply_setting(UI_SET_CLASSIC_STYLE, cases[i].style);
		const radio_view_t *v = sim_view();
		channel_t ch = v->ch;
		zone_t zone;
		strcpy(ch.name, name);
		if (!codeplug_zone(v->zone_index, &zone)) {
			puts("FAIL scan channel number: no test zone");
			fails++;
			return;
		}
		zone.channels[v->zone_pos] = 100;
		if (!codeplug_set_channel(100, &ch) || !codeplug_set_zone(v->zone_index, &zone) ||
		    !sim_run("scanshow:2 dlpos:3 scankey expect:scanning=1", error, sizeof error) || !sim_text_height(number)) {
			printf("FAIL scan channel number default [%s, style %u]: %s\n", cases[i].geom, cases[i].style, error);
			fails++;
			continue;
		}
		int name_height = sim_text_height(name);
		if (!sim_run("back ok 7 2 up up "
#if CONFIG_W2_STYLES
			     "up "	/* past W2WFP's Display style row */
#endif
			     "expect:focus=Scan_channel_number ok long:back wait:2000",
			     error, sizeof error) || ui_svc_setting_get(UI_SET_SCAN_CHANNEL_NUMBER) != 0 ||
		    !sim_run("reboot expect:scanning=0", error, sizeof error) || !sim_text_height(number) ||
		    !sim_run("scanshow:2 scankey expect:scanning=1 expect:shows=SCAN", error, sizeof error) ||
		    sim_text_height(number) || !sim_text_height(name) ||
		    (strcmp(cases[i].geom, "128x64") == 0 && sim_text_height(name) <= name_height) ||
		    !sim_run("back expect:scanning=0", error, sizeof error) || !sim_text_height(number)) {
			printf("FAIL scan channel number [%s, style %u]: %s\n", cases[i].geom, cases[i].style, error);
			fails++;
		}
	}
}
#endif

#if CONFIG_SCAN
// The picture; but_wave: without the rows of WaveX's wave under SCANNING, which moves by the clock
static uint32_t frame_hash(bool but_wave)
{
	uint32_t h = 2166136261u;	// FNV-1a
	for (int y = 0; y < gfx_height(); y++)
		for (int x = 0; x < gfx_width() && !(but_wave && y >= 94 && y < 174); x++)
			h = (h ^ gfx_get_pixel(x, y)) * 16777619u;
	return h;
}

// RFOUNDRY_LAYOUT_SHOTS=DIR, as uiSim: the first stops of each, as DIR/scan-<display>-<style>-<extra>-<stop>.png
static void scan_shot(const char *geom, const char *style, size_t extra, unsigned stop)
{
	const char *dir = getenv("RFOUNDRY_LAYOUT_SHOTS");
	char path[300];
	if (dir == NULL || stop > 4)
		return;
	snprintf(path, sizeof path, "%s/scan-%s-%s-%u-%u.png", dir, geom, style, (unsigned)extra, stop);
	sim_save_png(path, 1);
}

// N2UGS (w2wfp.md 19): while a scan searches, the same picture at every stop, in every Home style and display class:
// nothing of the channel the radio is on for 20 ms. The channel is there once a stop holds
#if CONFIG_W2_STYLES
// WaveX's wave (w2wfp.md 19): it moves by the clock and comes round again, the stops don't draw it, and it ends with
// the scan and when a signal stops it
static void scan_wave_checks(void)
{
	static const char *const themes[] = { "", "theme:light " };
	for (int g = 0; g < sim_geom_count; g++) {
		if (strcmp(sim_geoms[g].name, "240x320i10x5") != 0)
			continue;
		for (size_t t = 0; t < sizeof themes / sizeof themes[0]; t++) {
			char err[300] = "", script[200];
			const char *bad = NULL;
			sim_reset(&sim_geoms[g], SIM_MAP_K);
			snprintf(script, sizeof script, "%sstyle:wavex goch:1 wait:300 scankey wait:5000 expect:scanning=1", themes[t]);
			if (!sim_run(script, err, sizeof err) || !sim_run("scanstop:1", err, sizeof err))
				bad = err;
			else if (!ui_wave_on())
				bad = "no wave";
			uint32_t first = frame_hash(false), rest = frame_hash(true);
			if (bad == NULL && (!sim_run("wait:100", err, sizeof err) || frame_hash(false) == first))
				bad = "the wave stands still";
			if (bad == NULL && frame_hash(true) != rest)
				bad = "more than the wave moves";
			if (bad == NULL && (!sim_run("wait:2300", err, sizeof err) || frame_hash(false) != first))
				bad = "the wave doesn't come round";
			if (bad == NULL && (!sim_run("scanstop:2,2 wait:300 expect:shows=MHz", err, sizeof err) || ui_wave_on()))
				bad = "the wave stays on a stop with a signal";
			if (bad == NULL && (!sim_run("scanstop:3 wait:300", err, sizeof err) || !ui_wave_on()))
				bad = "no wave as the scan goes on";
			if (bad == NULL && (!sim_run("scankey wait:4000 expect:scanning=0 expect:shows=MHz", err, sizeof err) || ui_wave_on()))
				bad = "the wave stays after the scan";
			if (bad != NULL) {
				printf("FAIL scan wave [%s]: %s (%s)\n", themes[t], bad, err);
				fails++;
			}
		}
	}
}
#endif

#if CONFIG_W2_STYLES && CONFIG_GPS_SKY
// WaveX's status card: how many satellites the position uses and a satellite after it at its right end, the number in its state's color, on
// every kind of channel and beside the last caller or a talkgroup. The status row: the signal and the GPS pin left,
// the clock in the middle or as near as the site and the key lock let it, the battery's percentage beside the battery
static void gps_card_checks(void)
{
	const color_t green = RGB565(48, 209, 88), red = RGB565(255, 69, 58), yellow = RGB565(255, 214, 10),
		      deep = RGB565(190, 130, 0);
	const struct { const char *name, *script; color_t dark, light; const char *sats; } st[] = {
		{ "locked", "dlpos:1 gpson wait:1500", green, green, "9" },
		{ "searching", "dlpos:1 gpson pos:nofix wait:1500", yellow, deep, "0" },
		{ "nothing-heard", "dlpos:1 gpson pos:nosat wait:1500", red, red, "0" },
		{ "off", "dlpos:1 wait:1500", 0, 0, NULL },
		{ "lost-again", "dlpos:1 gpson wait:1500 pos:nofix wait:1500", yellow, deep, "0" },
		{ "dmr", "dlpos:3 gpson wait:1500", green, green, "9" },
		{ "caller", "gpson " CALLER "wait:1500 expect:shows=LAST expect:shows=Joe", green, green, "9" },
		{ "talkgroup", "gpson t3 dlpos:3 t3solo wait:1500 t3call:310 wait:300 expect:shows=ON_TG_310", green,
		  green, "9" },
		{ "locked-keys", "dlpos:1 gpson lockkey wait:4000 battery:100 wait:1500 expect:locked=1 expect:hides=LOCKED", green, green, "9" },
		{ "site-locked-keys", "gpson t3 dlpos:3 t3solo lockkey wait:4000 battery:100 wait:1500 expect:locked=1 expect:hides=SITE", green, green,
		  "9" },
		{ "site-full", "gpson t3 dlpos:3 t3solo battery:100 wait:1500 expect:shows=100%", green, green, "9" },
	};
	const sim_geom_t *g = sim_geom_find("240x320i10x5");
	const char *dir = getenv("RFOUNDRY_LAYOUT_SHOTS");
	for (size_t i = 0; i < 2 * sizeof st / sizeof st[0]; i++) {
		size_t n = i / 2;
		bool light = i % 2 != 0;
		char err[300] = "", script[300], found[4][160];
		sim_reset(g, SIM_MAP_K);
		snprintf(script, sizeof script, "%sstyle:wavex %s expect:hides=GPS expect:shows=%s expect:shows=%%",
			 light ? "theme:light " : "", st[n].script, st[n].sats != NULL ? "12:35" : "--:--");
		bool ok = sim_run(script, err, sizeof err);
		if (dir != NULL) {
			char path[300];
			snprintf(path, sizeof path, "%s/gps-%s-%s.png", dir, light ? "light" : "dark", st[n].name);
			sim_save_png(path, 1);
		}
		// The number's own color left of the satellite, which ends the card, and none of the other states'
		int word = 0, other = 0, late = 0;
		for (int y = gfx_height() - 38; y < gfx_height(); y++) {
			for (int x = gfx_width() - 60; x < gfx_width(); x++) {
				color_t c = gfx_get_pixel(x, y);
				if (st[n].sats != NULL && c == (light ? st[n].light : st[n].dark))
					x < gfx_width() - 34 ? word++ : late++;
				else if (c == green || c == red || c == yellow || c == deep)
					other++;
			}
		}
		if (ok && ((st[n].sats != NULL && word < 10) || other != 0)) {
			ok = false;
			snprintf(err, sizeof err, "%d pixels in its color, %d in another state's", word, other);
		}
		if (ok && late != 0) {
			ok = false;
			snprintf(err, sizeof err, "the number is not left of the satellite");
		}
		if (ok && st[n].sats != NULL ? !sim_text_height(st[n].sats) : ok && (sim_text_height("0") || sim_text_height("9"))) {
			ok = false;
			snprintf(err, sizeof err, "the number of satellites");
		}
		if (ok && sim_layout_issues(found, 4) > 0) {
			ok = false;
			snprintf(err, sizeof err, "layout: %s", found[0]);
		}
		if (!ok) {
			printf("FAIL GPS card %s [%s]: %s\n", st[n].name, light ? "light" : "dark", err);
			fails++;
		}
	}
}
#endif

#if CONFIG_W2_STYLES
// WaveX's card through a scan: the last caller stays, small LAST over it, the same at every stop; a name too long for
// it scrolls for as long as the scan searches; a caller heard at a stop takes its place
static void card_shot(const char *name)
{
	const char *dir = getenv("RFOUNDRY_LAYOUT_SHOTS");
	char path[300];
	if (dir == NULL)
		return;
	snprintf(path, sizeof path, "%s/last-%s.png", dir, name);
	sim_save_png(path, 1);
}

static void scan_last_checks(void)
{
	static const struct { const char *name, *script; } steps[] = {
		{ "before", "style:wavex goch:3 wait:300 " CALLER "expect:shows=LAST expect:shows=Joe" },
		{ "scan", "scankey wait:5000 expect:scanning=1 scanstop:1 expect:shows=SCANNING expect:shows=LAST expect:shows=Joe" },
		{ "long-name", "scanstop:3,2 rx:9995678,91,g,Christopher_Montgomery_W1XYZ wait:500 rxend scanstop:1 expect:shows=SCANNING "
		  "expect:shows=LAST expect:hides=Joe" },
		{ "heard", "scanstop:3,2 rx:9995678,91,g,Dana_K6XYZ wait:500 rxend wait:300" },
		{ "after", "scanstop:1 expect:shows=SCANNING expect:shows=LAST expect:shows=Dana_K6XYZ expect:hides=Christopher" },
		{ "no-caller", "scanstop:2,2 wait:300 expect:hides=SCANNING expect:shows=LAST expect:shows=Dana_K6XYZ" },
		{ "ended", "scanstop:1 scankey wait:4000 expect:scanning=0" },
	};
	char err[300] = "", found[4][160];
	sim_reset(sim_geom_find("240x320i10x5"), SIM_MAP_K);
	for (size_t i = 0; i < sizeof steps / sizeof steps[0]; i++) {
		bool ok = sim_run(steps[i].script, err, sizeof err);
		card_shot(steps[i].name);
		if (ok && sim_layout_issues(found, 4) > 0) {
			ok = false;
			snprintf(err, sizeof err, "layout: %s", found[0]);
		}
		if (ok && strcmp(steps[i].name, "long-name") == 0) {
			// Still moving a minute into the scan
			(void)sim_run("wait:60000 scanstop:1", err, sizeof err);
			int moves = 0;
			uint32_t was = frame_hash(true);
			for (int k = 0; k < 100; k++) {
				(void)sim_run(k % 2 ? "scanstop:1" : "scanstop:2", err, sizeof err);
				uint32_t h = frame_hash(true);
				moves += h != was;
				was = h;
			}
			if (moves < 5) {
				ok = false;
				snprintf(err, sizeof err, "the name moved %d times in 10 s", moves);
			}
			card_shot("scrolled");
		}
		if (!ok) {
			printf("FAIL scan's last caller, %s: %s\n", steps[i].name, err);
			fails++;
		}
	}
}
#endif

static void scan_search_checks(void)
{
	static const char *const styles[] = {
		"standard",
#if CONFIG_W2_STYLES
		"tactical", "modern", "wavex",
#endif
	};
	static const char *const extras[] = { "", "w2home ", "ok 7 2 down down down down down ok long:back wait:4000 ",
		"rx:9991234,3100,g wait:500 rxend wait:4000 " };
	uint32_t first = 0;
	int seen = 0;
	for (int g = 0; g < sim_geom_count; g++) {
		bool styled = CONFIG_W2_STYLES && strcmp(sim_geoms[g].name, "240x320i10x5") == 0;
		for (size_t st = 0; st < (styled ? sizeof styles / sizeof styles[0] : 1); st++) {
			for (size_t x = 0; x < sizeof extras / sizeof extras[0]; x++) {
				char err[300] = "", script[300], found[4][160];
				sim_reset(&sim_geoms[g], SIM_MAP_K);
				snprintf(script, sizeof script, "%s%s %sgoch:1 wait:300 scankey wait:5000 expect:scanning=1",
					 styled ? "style:" : "", styled ? styles[st] : "", extras[x]);
				bool ok = sim_run(script, err, sizeof err);
				unsigned size = sim_view()->zone_size;
				for (unsigned n = 1; ok && n <= size; n++) {
					char stop[40];
					snprintf(stop, sizeof stop, "scanstop:%u", n);
					ok = sim_run(stop, err, sizeof err);
					scan_shot(sim_geoms[g].name, styles[st], x, n);
					if (n == 1) {
						first = frame_hash(strcmp(styles[st], "wavex") == 0);
						const char *said = strcmp(styles[st], "tactical") == 0 ?
								   "expect:shows=LOCAL_REPEATERS" :	// SCANNING is drawn a letter at a time
								   "expect:shows=SCANNING expect:shows=Local_repeaters";
						ok = ok && sim_run(said, err, sizeof err);
						if (ok && sim_layout_issues(found, 4) > 0) {
							ok = false;
							snprintf(err, sizeof err, "layout: %s", found[0]);
						}
					} else if (ok && frame_hash(strcmp(styles[st], "wavex") == 0) != first) {
						ok = false;
						snprintf(err, sizeof err, "stop %u draws another picture", n);
					}
					seen++;
				}
				if (!ok || size < 3) {
					printf("FAIL scan search [%s] %s: %s\n", sim_geoms[g].name, script, err);
					fails++;
				}
			}
		}
	}
	printf("# %d scan stops checked\n", seen);
}
#endif

static int check_name_is_id(void)
{
	int bad = 0;
	static const struct { const char *name; uint32_t id; bool priv, want; } c[] = {
		{ "TG 201", 201, false, true }, { "TG201", 201, false, true }, { "tg 201 ", 201, false, true }, { "201", 201, false, true },
		{ "9996543", 9996543, true, true }, { "TG 202", 201, false, false }, { "Main Ops", 201, false, false },
		{ "TG 201 Ops", 201, false, false }, { "TG 9996543", 9996543, true, false }, { "", 201, false, false },
		{ "99999999999", 201, false, false },
	};
	for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) {
		if (ui_name_is_id(c[i].name, c[i].id, c[i].priv) != c[i].want) {
			printf("FAIL ui_name_is_id(\"%s\", %u, %d)\n", c[i].name, (unsigned)c[i].id, c[i].priv);
			bad++;
		}
	}
	return bad;
}


#if CONFIG_P25_PHASE2
// "P25 P2" on Home (docs/spec/p25-trunking.md 10) in every display style, theme and display class, on the control
// channel, following a call and with its caller, plain, large text, locked with GPS on, and scanning: the mode is
// there exactly while Phase 2 is, and the longer word takes nothing the Phase 1 screen shows (SITE, the frequency) and
// causes no layout problem it doesn't have
static void phase2_home_checks(void)
{
	static const char *const styles[] = {
		"standard",
#if CONFIG_W2_STYLES
		"tactical", "modern", "wavex",
#endif
	};
	static const char *const themes[] = { "dark", "light", "high_contrast" };
	static const char *const extras[] = {
		"", "ok 7 2 down down down down down ok long:back ", "autolock:0 long:quick ", "gpson ",
	};
	static const struct { const char *state, *more; } states[] = {
		{ "2,0,851012500", "" }, { "3,65001,851537500", "" }, { "3,65001,851537500", " p25rx:16777215,65001" },
	};
	static const char *const keeps[] = {
		"expect:shows=SITE", "expect:shows=VC", "expect:shows=851.5375", "expect:shows=851.0125", "expect:shows=NAC",
		"expect:shows=TG_65001", "expect:shows=16777215", "expect:shows=Control_channel",
	};
	int ran = 0;
	for (int g = 0; g < sim_geom_count; g++) {
		const char *gn = sim_geoms[g].name;
		bool dm32 = strcmp(gn, "240x320i10x5") == 0;
		for (size_t c = 0; c < (sizeof styles / sizeof styles[0]) * 3 * 4 * 3; c++) {
			const char *style = styles[c / 36], *theme = themes[c / 12 % 3], *extra = extras[c / 3 % 4];
			if (c / 36 > 0 && !dm32)
				continue;	// the styles are the tall color panel's
			char err[300], script[300], found[2][8][160];
			int n[2];
			unsigned kept[2] = { 0, 0 };
			for (int p2 = 0; p2 < 2; p2++) {
				sim_reset(&sim_geoms[g], SIM_MAP_K);
				snprintf(script, sizeof script, "theme:%s style:%s %sdlmode:p25 p25t%s:%s%s wait:100 expect:screen=home "
					"expect:%s=P25_P2", theme, style, extra, p2 ? "2" : "", states[c % 3].state,
					states[c % 3].more, p2 ? "shows" : "hides");
				ran++;
				if (!sim_run(script, err, sizeof err)) {
					printf("FAIL Phase 2 Home [%s] %s: %s\n", gn, script, err);
					fails++;
				}
				n[p2] = sim_layout_issues(found[p2], 8);
				for (unsigned k = 0; k < sizeof keeps / sizeof keeps[0]; k++)
					kept[p2] |= (sim_run(keeps[k], err, sizeof err) ? 1u : 0u) << k;
			}
			if (dm32 && (kept[0] & ~kept[1]) != 0) {	// the radio with Phase 2
				printf("FAIL Phase 2 Home [%s] %s: a text of the Phase 1 screen is gone (mask %x)\n", gn, script,
				       kept[0] & ~kept[1]);
				fails++;
			}
			if (n[1] > n[0]) {
				printf("FAIL Phase 2 Home layout [%s] %s: %d problems, Phase 1 has %d: %s\n", gn, script, n[1], n[0],
				       found[1][0]);
				fails++;
			}
		}
	}
	printf("# %d Phase 1 and Phase 2 Home screens checked\n", ran);
}
#endif

int main(void)
{
	if (check_name_is_id() != 0)
		return 1;
#if CONFIG_SCAN
	scan_channel_number_checks();
	scan_search_checks();
#if CONFIG_W2_STYLES
	scan_wave_checks();
	scan_last_checks();
#if CONFIG_GPS_SKY
	gps_card_checks();
#endif
#endif
#endif
	static const struct { sim_map_t map; const char *name, *geom; } runs[] = {
		{ SIM_MAP_K, "K DM-1701", "160x120i5" },
		{ SIM_MAP_M, "M GD-77", "128x64" },
		{ SIM_MAP_V, "V MD-9600 + mic", "128x64" },
		{ SIM_MAP_K, "K 240x320", "240x320" },
	};
	for (size_t r = 0; r < sizeof runs / sizeof runs[0]; r++) {
		const sim_geom_t *g = sim_geom_find(runs[r].geom);
		for (size_t i = 0; i < sizeof flows / sizeof flows[0]; i++)
			run_flow(&flows[i], g, runs[r].map, runs[r].name);
	}
	for (size_t i = 0; i < sizeof flows_mono / sizeof flows_mono[0]; i++)
		run_flow(&flows_mono[i], sim_geom_find("128x64"), SIM_MAP_M, "M GD-77");
	for (size_t i = 0; i < sizeof flows_k / sizeof flows_k[0]; i++)
		run_flow(&flows_k[i], sim_geom_find("160x120i5"), SIM_MAP_K, "K DM-1701");
	for (size_t i = 0; i < sizeof flows_p / sizeof flows_p[0]; i++)
		run_flow(&flows_p[i], sim_geom_find("128x64"), SIM_MAP_P, "P MD-9600 panel");
	const sim_geom_t *gf = sim_geom_find("160x128");
	for (size_t i = 0; i < sizeof flows_f / sizeof flows_f[0]; i++)
		run_flow(&flows_f[i], gf, SIM_MAP_F, "F few keys");
	for (size_t i = 0; i < sizeof flows_s / sizeof flows_s[0]; i++)
		run_flow(&flows_s[i], sim_geom_find("128x64"), SIM_MAP_S, "S side keys");
#if CONFIG_W2_STYLES
	for (size_t i = 0; i < sizeof flows_w2 / sizeof flows_w2[0]; i++)
		run_flow(&flows_w2[i], sim_geom_find("240x320i10x5"), SIM_MAP_K, "K DM-32 styles");
#endif
	printf("# %d flows run\n", flows_run);
	about_checks();
	call_screen_checks();
	heard_checks();
	station_checks();
	vfo_split_dmr_checks();
	no_battery_checks();
#if CONFIG_GPS_SKY
	gps_format_checks();
#endif
#if CONFIG_VOLUME_BAR
	volume_bar_checks();
#endif
	title_row_checks();
	home_options_checks();
#if CONFIG_P25_PHASE2
	phase2_home_checks();
#endif
#if CONFIG_DMR_REPLAY
	replay_key_checks();
#endif

	crawl(sim_geom_find("160x120i5"), SIM_MAP_K, "K DM-1701");
	crawl(sim_geom_find("128x64"), SIM_MAP_M, "M GD-77");
	crawl(gf, SIM_MAP_F, "F few keys");
	crawl(sim_geom_find("128x64"), SIM_MAP_P, "P MD-9600 panel");

	printf(fails ? "# FAILED uiFlowTest: %d\n" : "# PASSED uiFlowTest\n", fails);
	return fails != 0;
}
