# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
# This board's host tests, included by tests/host/Makefile and run from there. HERE is this directory, read while the
# file is included; recipes use $< (the test, first) and $^ instead, which keep the paths they were given
HERE := $(dir $(lastword $(MAKEFILE_LIST)))

# Receive past the bands on the board's real band table and the FD6818's real band select and frequency words:
# 770 / 851 / 935 / 1100 / 1120 MHz receive only, keypad entry, never transmit
TESTS   += dm32RxExtTest
dm32RxExtTest: $(HERE)dm32RxExtTest.c $(ROOT)/hal/board.h $(ROOT)/core/ui/ui_freq_entry.h $(HERE)../dm32_bands.h \
		$(ROOT)/drivers/rf/fd6818/fd6818.c $(ROOT)/core/radio/ref_trim.h $(RFBUS)
	$(CC) $(CFLAGS) -I$(ROOT)/hal -I$(ROOT)/core -I$(ROOT)/drivers -I$(dir $<).. -DCONFIG_FM=1 -DCONFIG_BCAST_FM=1 \
		-DCONFIG_AM_RX=1 -DCONFIG_RX_EXT=1 -Wshadow -o $@ $< $(ROOT)/drivers/rf/fd6818/fd6818.c $(RFBUS) $(SUBAUDIO)

# The board's radio file on a fake FD6818, one RF section a run: set-up B's 0x7D, GPIO 5 and 0x24 writes, none on A
DM32_RADIO := $(ROOT)/drivers/rf/fd6818/fd6818.c $(ROOT)/drivers/rf/fd6818/fd6818_setup_b.c $(RFBUS) $(SUBAUDIO) \
		$(ROOT)/core/radio/pa_keyup.c
TESTS   += dm32RfBTest
dm32RfBTest: $(HERE)dm32RfBTest.c $(HERE)../radio_dm32.c $(HERE)../dm32_bands.h $(DM32_RADIO)
	$(CC) $(CFLAGS) -I$(ROOT)/hal -I$(ROOT)/platform/hrc7000 -I$(dir $<).. -DCONFIG_FM=1 -DCONFIG_DMR=1 -DCONFIG_BCAST_FM=1 \
		-DCONFIG_AM_RX=1 -DCONFIG_RX_EXT=1 -DCONFIG_APRS=1 -DCONFIG_APRS_AFSK=1 -DCONFIG_TONE_SCAN=1 -DCONFIG_REF_TRIM=1 \
		-DCONFIG_DTMF=1 -Wno-unused-function -Wno-unused-variable -o $@ $< $(DM32_RADIO)

run-boards:: dm32RxExtTest dm32RfBTest
	./dm32RxExtTest
	./dm32RfBTest A
	./dm32RfBTest B
