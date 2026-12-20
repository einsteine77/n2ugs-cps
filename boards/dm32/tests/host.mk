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

run-boards:: dm32RxExtTest
	./dm32RxExtTest
