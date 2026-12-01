// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Microphone gain (mic_gain.h; docs/spec/radio-features.md 3.6)
#include "radio/mic_gain.h"
#include "radio/voice_audio.h"
#if CONFIG_DMR
#include "dmr/ambe/ambeVoice.h"
#endif
#if CONFIG_P25 && CONFIG_IMBE
#include "p25/p25Voice.h"
#endif
#if CONFIG_M17
#include "m17/m17_voice.h"
#endif

static volatile uint8_t mic_step = MIC_GAIN_UNITY;
#if CONFIG_DSTAR
static volatile uint8_t manual_step = MIC_GAIN_UNITY;
#endif
static volatile uint8_t mic_sens = MIC_SENS_MEDIUM;	// W2WFP (w2wfp.md 36)

// The step and the sensitivity to the board's gain or the voice paths' scaling. Sensitivity Medium sends the step as
// it always went, so a radio that never sets it behaves as before
static void apply(void)
{
	uint8_t step = mic_step;
	int db = mic_gain_offset_db(step) + mic_sens_db(mic_sens);
	bool hw = mic_gain_on_board();
	if (hw) {
		board.radio->mic_gain((int8_t)db);
	}
	// With the board's gain the samples stay as they are: scaling them too would count the step twice
#if CONFIG_DMR
	if (hw) {
		ambeVoiceSetMicGain((uint8_t)MIC_GAIN_UNITY);
	} else if (mic_sens == MIC_SENS_MEDIUM) {
		ambeVoiceSetMicGain(step);
	} else {
		ambeVoiceSetMicGainDb((int8_t)db);
	}
#endif
#if CONFIG_P25 && CONFIG_IMBE
	if (hw) {
		p25VoiceSetMicGain((uint8_t)MIC_GAIN_UNITY);
	} else if (mic_sens == MIC_SENS_MEDIUM) {
		p25VoiceSetMicGain(step);
	} else {
		p25VoiceSetMicGainDb((int8_t)db);
	}
#endif
#if CONFIG_M17
	m17VoiceSetMicGain(hw ? (uint8_t)MIC_GAIN_UNITY : step);
#endif
}

void radio_set_mic_gain(uint8_t step)
{
	radio_set_mic_gain_with_agc(step, false);
}

void radio_set_mic_gain_with_agc(uint8_t step, bool agc)
{
	if (step > MIC_GAIN_STEPS) {
		step = MIC_GAIN_STEPS;
	}
#if CONFIG_DSTAR
	manual_step = step;
#endif
	if (agc) {
		step = MIC_GAIN_UNITY;
	}
	mic_step = step;
	apply();
}

void radio_set_mic_sens(uint8_t sens)
{
	mic_sens = sens <= MIC_SENS_HIGH ? sens : MIC_SENS_MEDIUM;
	apply();
}

uint8_t radio_mic_sens(void)
{
	return mic_sens;
}

uint8_t radio_mic_gain(void)
{
	return mic_step;
}

#if CONFIG_DSTAR
uint8_t radio_dstar_mic_gain(void)
{
	return mic_gain_on_board() ? MIC_GAIN_UNITY : manual_step;
}
#endif
