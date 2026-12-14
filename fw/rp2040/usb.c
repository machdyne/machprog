/*
 * The Werkzeug's USB device for machprog: one HID interface whose
 * feature reports carry the protocol (docs/protocol.md), as on the
 * Wolfskralle and the Schnecke: 1209:0001, product "Werkzeug".
 *
 * TinyUSB runs on core 0 (main.c); the commands run on core 1. The two
 * meet in mpdev.c under mpdev_port_lock(). TinyUSB takes the report ID
 * off a SET_REPORT and puts it on a GET_REPORT; mpdev.c works on whole
 * reports, ID first, so it is put back and taken off here.
 */

#include <string.h>
#include "pico/stdlib.h"
#include "pico/unique_id.h"
#include "hardware/sync.h"
#include "hardware/watchdog.h"
#include "pico/bootrom.h"
#include "tusb.h"

#include "mpproto.h"
#include "mpdev.h"
#include "board.h"

/* ---- the lock between the cores ---- */

static spin_lock_t *port_lock;
static uint32_t port_irq;

void usb_lock_init(void)
{
	port_lock = spin_lock_init((uint)spin_lock_claim_unused(true));
}

/* mpdev.c calls these on core 1; this file on core 0, from tud_task.
 * Short: copies and flags only. */
void mpdev_port_lock(void)
{
	uint32_t s = spin_lock_blocking(port_lock);
	port_irq = s;
}

void mpdev_port_unlock(void)
{
	spin_unlock(port_lock, port_irq);
}

/* ---- descriptors ---- */

static const tusb_desc_device_t desc_device = {
	.bLength = sizeof(tusb_desc_device_t),
	.bDescriptorType = TUSB_DESC_DEVICE,
	.bcdUSB = 0x0200,
	.bDeviceClass = 0,
	.bDeviceSubClass = 0,
	.bDeviceProtocol = 0,
	.bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
	.idVendor = MP_USB_VID,
	.idProduct = MP_USB_PID,
	.bcdDevice = MP_FW_VERSION,
	.iManufacturer = 1,
	.iProduct = 2,
	.iSerialNumber = 3,
	.bNumConfigurations = 1,
};

const uint8_t *tud_descriptor_device_cb(void)
{
	return (const uint8_t *)&desc_device;
}

/* the same report as the CH32 boards: vendor page 0xFF57, report 1, 127
 * bytes of feature data (fw/ch32v003/usb_config.h) */
static const uint8_t desc_report[] = {
	0x06, 0x57, 0xFF,               /* usage page 0xFF57 */
	0x09, 0x01,                     /* usage 1 */
	0xA1, 0x01,                     /* collection: application */
	0x85, MP_REPORT_ID,             /*   report ID */
	0x09, 0x01,                     /*   usage 1 */
	0x15, 0x00,                     /*   logical min 0 */
	0x26, 0xFF, 0x00,               /*   logical max 255 */
	0x75, 0x08,                     /*   8 bits */
	0x95, MP_REPORT_LEN - 1,        /*   127 of them */
	0xB1, 0x02,                     /*   feature: data, variable, absolute */
	0xC0,
};

const uint8_t *tud_hid_descriptor_report_cb(uint8_t instance)
{
	(void)instance;
	return desc_report;
}

#define CONFIG_LEN (TUD_CONFIG_DESC_LEN + TUD_HID_DESC_LEN)

static const uint8_t desc_config[] = {
	TUD_CONFIG_DESCRIPTOR(1, 1, 0, CONFIG_LEN, 0x00, 100),
	/* an interrupt IN endpoint, as HID requires; it never sends */
	TUD_HID_DESCRIPTOR(0, 0, HID_ITF_PROTOCOL_NONE, sizeof(desc_report), 0x81, 8, 10),
};

const uint8_t *tud_descriptor_configuration_cb(uint8_t index)
{
	(void)index;
	return desc_config;
}

static char serial[MP_SERIAL_CHARS + 1];

static const char *const strings[] = {
	NULL,
	"Machdyne",
	BOARD_NAME,         /* machprog finds its boards by this (MP_PRODUCT_NAMES) */
	serial,
};

void usb_serial_init(void)
{
	/* the flash chip's unique ID, 16 hex digits */
	pico_get_unique_board_id_string(serial, sizeof(serial));
}

const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
	(void)langid;
	static uint16_t d[1 + 32];
	int n;
	if (index == 0) {
		d[1] = 0x0409;
		n = 1;
	} else {
		if (index >= sizeof(strings) / sizeof(strings[0])) return NULL;
		const char *s = strings[index];
		for (n = 0; s[n] && n < 32; n++) d[1 + n] = (uint8_t)s[n];
	}
	d[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 + 2 * n));
	return d;
}

/* ---- the reports ---- */

/* report 0xFD with this key: back to the Toolbelt menu (as the CH32
 * boards' rv003usb goes into its bootloader; docs/boards/werkzeug.md) */
static const uint8_t reboot_key[] = { 0x12, 0x34, 0xAA, 0xBB, 0xCC, 0xDD };
#define TB_MENU_MAGIC   0x544D4E55u     /* Toolbelt: "show the menu, held open" */

static volatile int reboot_pending;

int usb_reboot_pending(void) { return reboot_pending; }

void usb_reboot_now(void)
{
	watchdog_hw->scratch[0] = TB_MENU_MAGIC;
	watchdog_hw->scratch[1] = ~TB_MENU_MAGIC;
	watchdog_reboot(0, 0, 10);
	for (;;) tight_loop_contents();
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t type,
                           const uint8_t *buf, uint16_t len)
{
	(void)instance;
	if (type != HID_REPORT_TYPE_FEATURE) return;
	if (report_id == 0xFD) {
		if (len >= sizeof(reboot_key) && !memcmp(buf, reboot_key, sizeof(reboot_key)))
			reboot_pending = 1;     /* after the status stage: main.c */
		return;
	}
	if (report_id != MP_REPORT_ID) return;
	uint8_t id = MP_REPORT_ID;
	mpdev_port_lock();
	int max = mpdev_set_start(0x0300 | report_id, len + 1);
	if (max > 0) {
		mpdev_set_data(0, &id, 1);
		if (len) mpdev_set_data(1, buf, len < max - 1 ? len : max - 1);
	}
	mpdev_port_unlock();
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t type,
                               uint8_t *buf, uint16_t reqlen)
{
	(void)instance;
	if (type != HID_REPORT_TYPE_FEATURE || report_id != MP_REPORT_ID) return 0;
	int n = 0;
	mpdev_port_lock();
	const uint8_t *f = mpdev_get_start(0x0300 | report_id, reqlen + 1, &n);
	if (f && n > 1) memcpy(buf, f + 1, (size_t)(n - 1));
	mpdev_port_unlock();
	return n > 1 ? (uint16_t)(n - 1) : 0;
}
