# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
# Copyright (c) 2026 lyra XE1POC (changes)
"""The receive-only bands (docs/spec/airband-and-broadcast.md): the FM VFO tuned into the air band is received in AM,
tuned into the broadcast band it plays on the broadcast receiver. Radio only: nothing keys, since a fault in the TX
refusal would put the radio on the air in a band it must never transmit in. The host tests cover the refusal."""
import pytest

from rfoundry_hil import skip

AIR_HZ = 118000000  # an air band frequency on the 25 kHz grid
BCAST_HZ = 100100000  # an odd tenth, on every broadcast receiver's grid


def tune(radio, hz):
    radio.link.vfo_set(hz)
    return radio.wait_for(lambda v: v.get("rx_hz") == str(hz), 3.0, what=f"VFO at {hz}")


def need_vfo(radio, switch):
    # the feature marker only files the test under its checklist feature (bringup_plugin.py); the switch decides
    if switch not in radio.features():
        skip("not_built", f"built without CONFIG_{switch} (no such receiver on this radio, or switched off)")
    if "VFO_FM" not in radio.features():
        skip("not_built", "built without the FM VFO")
    radio.go_home()
    if radio.screen() == "hotspot":
        skip("state", "the radio is in hotspot mode")


@pytest.mark.feature("am_rx")
def test_air_band_am(radio):
    need_vfo(radio, "AM_RX")
    with radio.vfo_session():
        v = tune(radio, AIR_HZ)
        assert v.get("am") == "1" and v.get("bcast") == "0", v
        assert v.get("mode") == "fm", v


@pytest.mark.feature("bcast_fm")
def test_broadcast_receiver(radio):
    need_vfo(radio, "BCAST_FM")
    with radio.vfo_session():
        v = tune(radio, BCAST_HZ)
        assert v.get("bcast") == "1" and v.get("am") == "0", v
        assert v.get("bcast_fault") == "0", "the broadcast receiver didn't answer"
    v = radio.core()
    assert v.get("bcast") == "0", "the broadcast receiver stayed on after the VFO left the band"


@pytest.mark.feature("bcast_fm")
def test_broadcast_vfo_scan_grid(radio):
    need_vfo(radio, "BCAST_FM")
    if radio.link.view(["features"]).get("scan.built") != "1":
        skip("not_built", "built without CONFIG_SCAN")
    with radio.vfo_session():
        v = tune(radio, BCAST_HZ)
        step = int(v["vfo_step_hz"])
        assert step in (100000, 200000), v
        last = BCAST_HZ + step
        tune(radio, last)
        # The requested range starts between stations. Wrapping must land on the first station on the grid.
        radio.link.scan_vfo(BCAST_HZ - step - step // 4, last + step // 4)
        try:
            v = radio.wait_for(lambda view: view.get("scan") == "vfo" and view.get("rx_hz") != str(last),
                               sections=("core", "features"), what="broadcast scan past its wrap")
            assert v.get("bcast") == "1" and int(v["rx_hz"]) in (BCAST_HZ - step, BCAST_HZ), v
        finally:
            radio.link.scan("cancel")
            radio.wait_for(lambda view: view.get("scan") == "off", sections=("features",), what="scan off")


@pytest.mark.feature("fm")
def test_receive_only_fm_vfo_bandwidth(radio):
    need_vfo(radio, "FM")
    if "66000000-88000000" not in radio.core().get("bands", "").split(","):
        skip("no_hw", "the radio has no 66–88 MHz analog FM band")
    with radio.vfo_session():
        wide_before = radio.view(["channel"])["ch.bw"] == "25k"
        try:
            v = tune(radio, 70012500)
            assert v.get("mode") == "fm" and v.get("bcast") == "0" and v.get("am") == "0", v
            for wide, bw in ((False, "12k5"), (True, "25k")):
                radio.link.bandwidth(wide)
                radio.wait_for(lambda v: v.get("ch.bw") == bw and v.get("ch.rx_only") == "1",
                               sections=("channel",), what=f"receive-only FM at {bw}")
        finally:
            radio.link.bandwidth(wide_before)
            radio.wait_for(lambda v: v.get("ch.bw") == ("25k" if wide_before else "12k5"),
                           sections=("channel",), what="VFO bandwidth restored")
