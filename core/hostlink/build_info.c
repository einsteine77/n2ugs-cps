// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
// What this build is, for VERSION in either listener (see build_info.h)
#include "config.h"
#include "hostlink/build_info.h"
#include "ui/i18n.h"
#include <string.h>
#if CONFIG_P25
#include "radio/radio_p25.h"
#endif
#if CONFIG_NXDN
#include "radio/radio_nxdn.h"
#endif
#if CONFIG_YSF
#include "radio/radio_ysf.h"
#endif
#if CONFIG_M17
#include "radio/radio_m17.h"
#endif
#if CONFIG_DSTAR
#include "dstar/radio_dstar.h"
#endif

#ifndef RFOUNDRY_PRESET
#define RFOUNDRY_PRESET "unknown"
#endif
#ifndef RFOUNDRY_FEATURES_OFF
#define RFOUNDRY_FEATURES_OFF ""
#endif

const char build_preset[] = RFOUNDRY_PRESET;
const char build_off[] = RFOUNDRY_FEATURES_OFF;

// The language an empty setting means, as the UI picks it (i18n.c lang_find)
const char *build_start_now(void) { return lang_code(lang_find(0)); }

// The air-framed modes, each only where the board runs it (build_modes_now)
#if CONFIG_P25_TRUNK
#define P25_FEATURES	"P25,P25_TRUNK,"
#elif CONFIG_P25
#define P25_FEATURES	"P25,"
#endif
#if CONFIG_P25_DES
#define P25_DES_FEATURE	"P25_DES,"
#else
#define P25_DES_FEATURE	""
#endif
#if CONFIG_P25_ADP
#define P25_ADP_FEATURE	"P25_ADP,"
#else
#define P25_ADP_FEATURE	""
#endif

static const char features[] =
#if CONFIG_TETRA
	"TETRA,"
#endif
#if CONFIG_FM
	"FM,"
#endif
#if CONFIG_SUBTONE
	"SUBTONE,"
#endif
#if CONFIG_DMR
	"DMR,"
#endif
#if CONFIG_DMR_PRIVACY
	"DMR_PRIVACY,"
#endif
#if CONFIG_DMR_TALKER_ALIAS
	"DMR_TALKER_ALIAS,"
#endif
#if CONFIG_DMR_GPS
	"DMR_GPS,"
#endif
#if CONFIG_GPS
	"GPS,"
#endif
#if CONFIG_APRS
	"APRS,"
#endif
#if CONFIG_APRS_AFSK
	"APRS_AFSK,"
#endif
#if CONFIG_APRS_DMR
	"APRS_DMR,"
#endif
#if CONFIG_APRS_RX
	"APRS_RX,"
#endif
#if CONFIG_APRS_IGATE
	"APRS_IGATE,"
#endif
#if CONFIG_DMR_DATA_CORE
	"DMR_DATA_CORE,"
#endif
#if CONFIG_DMR_SMS
	"DMR_SMS,"
#endif
#if CONFIG_DMR_ARS
	"DMR_ARS,"
#endif
#if CONFIG_DMR_LRRP
	"DMR_LRRP,"
#endif
#if CONFIG_DMR_SIGNALING
	"DMR_SIGNALING,"
#endif
#if CONFIG_DMR_ROAMING
	"DMR_ROAMING,"
#endif
#if CONFIG_DMR_TRUNK
	"DMR_TRUNK,"
#endif
#if CONFIG_DMR_TRUNK_TX
	"DMR_TRUNK_TX,"
#endif
#if CONFIG_SFR
	"SFR,"
#endif
#if CONFIG_HOTSPOT
	"HOTSPOT,"
#endif
#if CONFIG_HOTSPOT_SPLIT
	"HOTSPOT_SPLIT,"
#endif
#if CONFIG_USB_NETWORK
	"USB_NETWORK,"
#endif
#if CONFIG_DMR_IP_GATEWAY
	"DMR_IP_GATEWAY,"
#endif
#if CONFIG_DMR_UDP_COMPRESS && CONFIG_DMR_DATA_CORE
	"DMR_UDP_COMPRESS,"
#endif
#if CONFIG_NET_TCP
	"NET_TCP,"
#endif
#if CONFIG_NET_PPP
	"NET_PPP,"
#endif
#if CONFIG_NET_KISS
	"NET_KISS,"
#endif
#if CONFIG_NET_HTTP
	"NET_HTTP,"
#endif
#if CONFIG_NET_HTTP_GZIP
	"NET_HTTP_GZIP,"
#endif
#if CONFIG_NET_RIGCTL
	"NET_RIGCTL,"
#endif
#if CONFIG_NET_APRSIS
	"NET_APRSIS,"
#endif
#if CONFIG_NET_USRP
	"NET_USRP,"
#endif
#if CONFIG_MDNS
	"MDNS,"
#endif
#if CONFIG_TFTP
	"TFTP,"
#endif
#if CONFIG_TFTP_IDDB
	"TFTP_IDDB,"
#endif
#if CONFIG_IDDB_COMPACT
	"IDDB_COMPACT,"
#endif
#if CONFIG_SNMP
	"SNMP,"
#endif
#if CONFIG_VFO
	"VFO,"
#endif
#if CONFIG_VFO_FM
	"VFO_FM,"
#endif
#if CONFIG_VFO_DMR
	"VFO_DMR,"
#endif
#if CONFIG_AM_RX
	"AM_RX,"
#endif
#if CONFIG_AIR_RAW
	"AIR_RAW,"
#endif
#if CONFIG_BCAST_FM
	"BCAST_FM,"
#endif
#if CONFIG_DIAG
	"DIAG,"
#endif
#if CONFIG_UI_SETTINGS
	"UI_SETTINGS,"
#endif
#if CONFIG_CHANNEL_LIST
	"CHANNEL_LIST,"
#endif
#if CONFIG_CRASH_LOG
	"CRASH_LOG,"
#endif
#if CONFIG_SCAN
	"SCAN,"
#endif
#if CONFIG_MONITOR_SCAN
	"MONITOR_SCAN,AUTO_DIGITAL,"
#endif
#if CONFIG_CW
	"CW,"
#endif
#if CONFIG_BEEP
	"BEEP,"
#endif
#if CONFIG_FM_TX_TONES
	"FM_TX_TONES,"
#endif
#if CONFIG_DTMF
	"DTMF,"
#endif
#if CONFIG_VOX
	"VOX,"
#endif
#if CONFIG_BATTERY_SAVE
	"BATTERY_SAVE,"
#endif
#if CONFIG_CPS_FAST
	"CPS_FAST,"
#endif
#if CONFIG_FIRE_TONES
	"FIRE_TONES,"	// the old color boot image's area holds the fire tone table (mdc/firetone.h); no SPLASH_COLOR
#endif
#if CONFIG_APRS_MAP
	"APRS_MAP,"	// N2UGS: a map in the image's last 2 MiB (docs/spec/aprs-map.md); the ID database ends below it
#endif
#if CONFIG_USB
	"USB,"
#endif
#if CONFIG_DEBUGLINK
	"DEBUGLINK,"
#endif
	"HOSTLINK";	// both listeners run on the host link (USB CDC or a UART)

// P25, NXDN and YSF run where the board's air interface carries them: the Codeplug Editor offers their channels only there
const char *build_modes_now(void)
{
	static char modes[144];
	modes[0] = '\0';
#if CONFIG_P25
	if (radio_p25_fits())
		strcat(modes, P25_FEATURES P25_DES_FEATURE P25_ADP_FEATURE);
#endif
#if CONFIG_NXDN
	if (radio_nxdn_fits()) {
		strcat(modes, "NXDN,");
#if CONFIG_NXDN_SCRAMBLER
		strcat(modes, "NXDN_SCRAMBLER,");
#endif
		if (radio_dpmr_fits())
			strcat(modes, "DPMR,");
	}
#endif
#if CONFIG_YSF
	if (radio_ysf_fits())
		strcat(modes, "YSF,");
#endif
#if CONFIG_M17
	if (radio_m17_fits())
		strcat(modes, "M17,");
#endif
#if CONFIG_DSTAR
	if (radio_dstar_fits())
		strcat(modes, "DSTAR,");
#endif
	return modes;
}

const char *build_features_now(void)
{
	return features;
}
