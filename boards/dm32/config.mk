# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
# DM-32UV feature defaults (config/features.mk lists them all). 880 KB of code space before the codec slot, so RAM is
# the limit: 211,456 B below the codec's RAM window (boards/dm32/memory.ld, docs/spec/hardware-dm32.md 17.1), the
# The RTOS heap is included in that region (freertos_board.h). The codec's encoder and decoder share a state block
# (platform/hrc7000/vocoder.c), which P25 borrows while it runs.
# The programming cable's UART0 carries the host link and PPP (platform/hrc7000/config.mk).
# The 240x320 panel at full resolution in 16 colors (display_dm32.c, board.mk). The 16x32 font is the large class's
# channel name; text is anti-aliased, and lists and labels are one size up (9x18)
# D-STAR's voice is the software MBE core (CONFIG_IMBE, with P25): on with it, off in a build without P25 (no-DMR)
CONFIG_DSTAR ?= $(CONFIG_IMBE)
# N2UGS: 16x32 extra-large font kept (Jer needs it)
CONFIG_FONT_XL ?= y
CONFIG_DMR_REPLAY ?= $(CONFIG_DMR)
# The default image omits the single-frequency repeater to save main RAM.
CONFIG_SFR ?= n
CONFIG_FONT_AA ?= y
# FONT_BIG needs FONT_AA: off with it
CONFIG_FONT_BIG ?= $(CONFIG_FONT_AA)
# The bezel hides the panel's edges, in panel pixels: text 6 px from the left or right edge was still clipped on the
# radio, so 10 px left and right (the 8 px measured on the right leaves no more 8 px columns), 5 px top and bottom
CONFIG_DISPLAY_INSET_LEFT ?= 10
CONFIG_DISPLAY_INSET_RIGHT ?= 10
CONFIG_DISPLAY_INSET_TOP ?= 5
CONFIG_DISPLAY_INSET_BOTTOM ?= 5
# The FD6818 has a configurable receive tone detector.
CONFIG_TONE_SCAN ?= $(CONFIG_SUBTONE)
# VOX reads the microphone level through hal_power_t.mic_level, which this board doesn't have yet
CONFIG_VOX ?= n
# The speaker amplifier has an analog knob; decoded digital voice can be quieter before the amplifier.
CONFIG_DIGITAL_RX_TRIM ?= $(CONFIG_DMR)
# N2UGS: Tools > RX past bands starts On (receive only past the rated bands, 700/800/900 MHz included; PTT is always
# denied there). A saved explicit Off stays Off (settings.c, SETTINGS_CP_RX_EXT_SET)
CONFIG_RX_EXT_ON ?= y
CONFIG_RSSI_GRAPH ?= y
# Conventional P25 DES-OFB is available when both of its dependencies are enabled.
CONFIG_P25_DES ?= $(if $(and $(filter y,$(CONFIG_P25)),$(filter y,$(CONFIG_AIR_AES))),y,n)
# N2UGS: P25 ARC4-40 (ADP), the same way
CONFIG_P25_ADP ?= $(if $(and $(filter y,$(CONFIG_P25)),$(filter y,$(CONFIG_AIR_AES))),y,n)
CONFIG_NXDN_SCRAMBLER ?= $(CONFIG_NXDN)
# N2UGS: TETRA receive (TMO and DMO channels, Tools > TETRA)
CONFIG_TETRA ?= y
# N2UGS: AUTO channels (the digital modes tried in turn) and Tools > Monitor Scan, receive only
CONFIG_MONITOR_SCAN ?= $(if $(and $(filter y,$(CONFIG_FM)),$(filter y,$(CONFIG_VFO))),y,n)
# N2UGS: P25 Phase 2 calls on trunked channels, receive only (experimental)
CONFIG_P25_PHASE2 ?= $(CONFIG_P25_TRUNK)
# N2UGS: the name a P25 Phase 1 caller sends with its voice
CONFIG_P25_ALIAS ?= $(CONFIG_P25)
# N2UGS: the site's Screen mirror page shows the screen as it changes (EasyDV's changed rows, by OE4JHW)
CONFIG_SCREEN_MIRROR ?= $(CONFIG_DEBUGLINK)
# Keep two simultaneous TCP connections and omit optional IP services in the default DM-32UV image.
TCP_CONNS ?= 2
CONFIG_STARTUP_PIN ?= y
CONFIG_NET_HTTP ?= n
CONFIG_NET_WEBCTL ?= n
CONFIG_NET_RIGCTL ?= n
CONFIG_NET_USRP ?= n
CONFIG_SNMP ?= n
CONFIG_NET_APRSIS ?= n
BOARD_UNSUPPORTED += NAND_STORAGE	# the data flash is SPI NOR, GD25Q128 class (docs/spec/hardware-dm32.md 10)
# What the hardware can do but this radio's driver or glue doesn't yet (docs/build-config.md, "Unsupported, not
# written, unconfirmed"): off by default, and off in ci's maximal configuration too
BOARD_NOT_WRITTEN += VOX	# no hal_power_t.mic_level hook yet
BOARD_NOT_WRITTEN += AUDIO_PROBE	# no board.audio_tap yet
# W2WFP display styles (docs/spec/w2wfp.md 30): Home as Tactical or Future, in Bright or Dark mode
CONFIG_W2_STYLES ?= y
# W2WFP (Will, 2026-11-29): no MMDVM hotspot mode or split duplex repeater: unused here, and they cost about 34 KB of
# flash and 12 KB of RAM that new features need
CONFIG_HOTSPOT ?= n
# W2WFP audio (docs/spec/w2wfp.md 36): EQ styles and receive sensitivity
CONFIG_W2_AUDIO ?= y
# N2UGS: link time optimization (about 32 KB of code and 2 KB of RAM). The files the linker script places in SRAM by
# name (.ramfunc: the slot engine, the BS outbound, the DMR glue), the platform's (file-scope assembly, RAM code) and
# Codec 2's fixed decoder (RFOUNDRY_FAST_CODE) stay out of it so their placement is exactly as without LTO. Inlining
# is held to small stack frame growth: unbounded, it took the start, dmr and UI tasks past make stack-check's margin.
# -fipa-pta and -fno-jump-tables: about 4 KB more (switches as compare chains, no tables in flash)
LTO ?= 1
LTO_EXCLUDE ?= drivers/modem/hrc7000/hrc7000_dmr.c drivers/modem/hrc7000/hrc7000_bs.c platform/hrc7000/dmr_glue.c \
	core/codec2/codec2_fixed_3200.c $(wildcard platform/hrc7000/*.c)
OPT ?= -Os --param=large-stack-frame=96 --param=large-stack-frame-growth=50 $(if $(filter 1,$(LTO)),-fipa-pta) -fno-jump-tables

# N2UGS (Dec 2026): features this build leaves out, as the owner chose. The CPS and the flasher need none of them
# (they speak the debug link and CPS_FAST over the cable; codeplug.bin for TFTP is only a file the CPS can save).
# The IP stack over the cable (PPP, TCP, mDNS, TFTP, KISS, the DMR IP gateway and control station, UDP compression)
CONFIG_NET_PPP ?= n
CONFIG_DMR_IP_GATEWAY ?= n
CONFIG_DMR_CONTROL_STATION ?= n
CONFIG_DMR_UDP_COMPRESS ?= n
# Developer extras: task stack statistics, fault trace, sending crash reports. The on-radio Crash Log stays
CONFIG_TASK_STACKS ?= n
CONFIG_FAULT_TRACE ?= n
CONFIG_CRASH_REPORT ?= n
# APRS-IS iGate, Spanish menus (English stays), zone sharing, the UTM grid (position stays). The GPS sky view stays
# on (the owner's choice, 2026-12-20): the radio has the receiver, and Tools > Position shows the sky plot
CONFIG_APRS_IGATE ?= n
CONFIG_LANG_ES ?= n
CONFIG_ZONE_SHARE ?= n
CONFIG_GPS_SKY ?= $(CONFIG_GPS)
CONFIG_GPS_UTM ?= n
# Left out of tools/ci.sh's maximal configuration (N2UGS): everything on doesn't fit the DM-32UV's 880 KB of code and
# 211 KB of RAM, so the maximal build checks what this fork ships, plus everything that fits. Left out: the IP stack
# over the cable and what rides on it (PPP, TCP, KISS, HTTP, the web and rig control, APRS-IS, USRP, mDNS, TFTP,
# SNMP, the DMR IP gateway, control station and UDP compression), the MMDVM hotspot and split duplex repeater, the
# single-frequency repeater, the developer extras (task stack statistics, fault trace, crash reports), the APRS-IS
# iGate, the second languages, zone sharing and the UTM grid: the owner's release leaves each of them out (above)
MAXIMAL_SKIP := NET_PPP NET_TCP NET_KISS NET_HTTP NET_HTTP_GZIP NET_WEBCTL NET_RIGCTL NET_APRSIS NET_USRP MDNS TFTP \
	TFTP_IDDB SNMP DMR_IP_GATEWAY DMR_CONTROL_STATION DMR_UDP_COMPRESS HOTSPOT HOTSPOT_SPLIT SFR SFR_DUALPATH_RX \
	SFR_CWID TASK_STACKS FAULT_TRACE CRASH_REPORT APRS_IGATE LANG_ES LANG_IT LANG_FR LANG_ZH LANG_DEFAULT_ES \
	LANG_DEFAULT_IT LANG_DEFAULT_FR LANG_DEFAULT_ZH ZONE_SHARE GPS_UTM
