/*
 * Virtual 5 GHz Wi-Fi station bridge over USB CDC-ECM (en0) for Darwin/iOS.
 *
 * Exposes the host-tethered USB Ethernet link as an associated open 5 GHz Wi-Fi
 * network ("HakiOS-USB") via HakiOS's hakios.sta.c / hakios.apple80211.c /
 * HakiosWLAN stack, so configd, wifid, SpringBoard's Wi-Fi icon, Settings -> Wi-Fi,
 * and Safari/Maps/Weather treat USB-NAT as live Wi-Fi without disturbing NBD.
 *
 * Boot arg: usb_wifi=1
 */

#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <stdarg.h>
#include <sys/errno.h>
#include <sys/hakios.input.h>
#include <sys/hakios.sta.h>
#include <sys/systm.h>
#include <sys/types.h>

extern void HakiosWLANStart(const char *interface, const uint8_t *address);

#ifndef HAKIOS_WIFI
int
hakios_wifi_tell(const char *format, ...)
{
	va_list ap;
	va_start(ap, format);
	vprintf(format, ap);
	va_end(ap);
	return 0;
}
#endif

#define USB_WIFI_SSID      "HakiOS-USB"
#define USB_WIFI_SSID_LEN  10u
#define USB_WIFI_FREQ_MHZ  5180u
#define USB_WIFI_RSSI      (-38)

static const uint8_t usb_wifi_bssid[6] = { 0x02, 0x00, 0x5e, 0x77, 0xee, 0x01 };
static bool usb_wifi_powered = true;
static bool usb_wifi_joined  = false;
static bool usb_wifi_started = false;

static void
fill_usb_bss(struct hakios_sta_bss *bss)
{
	bzero(bss, sizeof(*bss));
	memcpy(bss->bssid, usb_wifi_bssid, 6);
	memcpy(bss->ssid, USB_WIFI_SSID, USB_WIFI_SSID_LEN);
	bss->ssid_length = USB_WIFI_SSID_LEN;
	bss->frequency = USB_WIFI_FREQ_MHZ;
	bss->rssi = USB_WIFI_RSSI;
	bss->beacon_interval = 100;
	bss->capability = 0x0401; /* ESS | Short Slot Time; open network */
	bss->age_ms = 0;

	/* Valid 802.11 Information Elements: SSID (0) + Supported Rates (1) */
	uint8_t *p = bss->elements;
	*p++ = 0; /* SSID IE */
	*p++ = USB_WIFI_SSID_LEN;
	memcpy(p, USB_WIFI_SSID, USB_WIFI_SSID_LEN);
	p += USB_WIFI_SSID_LEN;

	static const uint8_t rates[] = { 0x8c, 0x12, 0x98, 0x24, 0xb0, 0x48, 0x60, 0x6c };
	*p++ = 1; /* Supported Rates IE */
	*p++ = sizeof(rates);
	memcpy(p, rates, sizeof(rates));
	p += sizeof(rates);

	bss->elements_length = (uint16_t)(p - bss->elements);
}

static int
usb_wifi_power(bool on)
{
	usb_wifi_powered = on;
	if (!on) {
		usb_wifi_joined = false;
	}
	return 0;
}

static int
usb_wifi_scan(__unused const struct hakios_sta_scan *what)
{
	return usb_wifi_powered ? 0 : ENETDOWN;
}

static void
usb_wifi_heard(void (*each)(const struct hakios_sta_bss *bss, void *context), void *context)
{
	if (!usb_wifi_powered || each == NULL) {
		return;
	}
	struct hakios_sta_bss bss;
	fill_usb_bss(&bss);
	each(&bss, context);
}

static int
usb_wifi_join(const struct hakios_sta_join *what)
{
	if (!usb_wifi_powered) {
		return ENETDOWN;
	}
	if (what == NULL || what->ssid_length != USB_WIFI_SSID_LEN ||
	    memcmp(what->ssid, USB_WIFI_SSID, USB_WIFI_SSID_LEN) != 0) {
		return ENOENT;
	}
	usb_wifi_joined = true;
	return 0;
}

static int
usb_wifi_leave(void)
{
	usb_wifi_joined = false;
	return 0;
}

static void
usb_wifi_state(struct hakios_sta_state *state)
{
	bzero(state, sizeof(*state));
	if (!usb_wifi_powered) {
		state->phase = HAKIOS_STA_OFF;
		return;
	}
	if (usb_wifi_joined) {
		state->phase = HAKIOS_STA_JOINED;
		fill_usb_bss(&state->bss);
	} else {
		state->phase = HAKIOS_STA_IDLE;
	}
}

static unsigned
usb_wifi_channels(struct hakios_sta_channel *channels, unsigned most)
{
	static const struct hakios_sta_channel list[] = {
		{ .frequency = 2412, .flags = 0 },
		{ .frequency = 2437, .flags = 0 },
		{ .frequency = 2462, .flags = 0 },
		{ .frequency = 5180, .flags = 0 },
		{ .frequency = 5220, .flags = 0 },
	};
	unsigned n = (unsigned)(sizeof(list) / sizeof(list[0]));
	if (n > most) {
		n = most;
	}
	if (channels != NULL) {
		memcpy(channels, list, n * sizeof(*channels));
	}
	return n;
}

static struct hakios_sta_ops usb_wifi_ops = {
	.power    = usb_wifi_power,
	.scan     = usb_wifi_scan,
	.heard    = usb_wifi_heard,
	.join     = usb_wifi_join,
	.leave    = usb_wifi_leave,
	.state    = usb_wifi_state,
	.channels = usb_wifi_channels,
	.address  = { 0x02, 0x00, 0x5e, 0x77, 0xee, 0x02 },
};

void
hakios_usb_wifi_start(const uint8_t *mac)
{
	uint32_t en = 0;
	if (!PE_parse_boot_argn("usb_wifi", &en, sizeof(en)) || en == 0) {
		return;
	}
	if (usb_wifi_started) {
		return;
	}
	usb_wifi_started = true;
	if (mac != NULL) {
		memcpy(usb_wifi_ops.address, mac, 6);
	}

	HakiosWLANStart("en0", usb_wifi_ops.address);
	hakios_sta_attach(&usb_wifi_ops);

	struct hakios_sta_join j;
	bzero(&j, sizeof(j));
	memcpy(j.ssid, USB_WIFI_SSID, USB_WIFI_SSID_LEN);
	j.ssid_length = USB_WIFI_SSID_LEN;
	memcpy(j.bssid, usb_wifi_bssid, 6);
	j.security = HAKIOS_STA_OPEN;
	(void)hakios_sta_ask_join_standing(&j);
	printf("usb_wifi: attached virtual 5 GHz Wi-Fi '%s' over USB-ECM en0\n", USB_WIFI_SSID);
}
