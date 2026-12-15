// usb_descriptors.c
#include "tusb.h"
#include "dolphinbar.h"
#include <string.h>

// Descripteur HID Mode 4 : Rapports d'entrée/sortie bruts Wiimote (tailles officielles)
static const uint8_t desc_hid_mode4[] = {
    0x06, 0x00, 0xFF, // Usage Page (Vendor Defined)
    0x09, 0x01,       // Usage (1)
    0xA1, 0x01,       // Collection (Application)
    // Output Reports (Host -> Wiimote : LEDs, Rumble, Mode, Read/Write Mem)
    0x85, 0x11, 0x09, 0x01, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, 0x01, 0x91, 0x02,
    0x85, 0x12, 0x09, 0x01, 0x95, 0x02, 0x91, 0x02,
    0x85, 0x13, 0x09, 0x01, 0x95, 0x01, 0x91, 0x02,
    0x85, 0x15, 0x09, 0x01, 0x95, 0x01, 0x91, 0x02,
    0x85, 0x16, 0x09, 0x01, 0x95, 0x15, 0x91, 0x02,
    0x85, 0x17, 0x09, 0x01, 0x95, 0x06, 0x91, 0x02,
    0x85, 0x1A, 0x09, 0x01, 0x95, 0x01, 0x91, 0x02,
    // Input Reports (Wiimote -> Host : Status, ReadData, Ack, Data 0x30..0x37)
    0x85, 0x20, 0x09, 0x01, 0x95, 0x06, 0x81, 0x02,
    0x85, 0x21, 0x09, 0x01, 0x95, 0x15, 0x81, 0x02,
    0x85, 0x22, 0x09, 0x01, 0x95, 0x04, 0x81, 0x02,
    0x85, 0x30, 0x09, 0x01, 0x95, 0x02, 0x81, 0x02,
    0x85, 0x31, 0x09, 0x01, 0x95, 0x05, 0x81, 0x02,
    0x85, 0x32, 0x09, 0x01, 0x95, 0x0A, 0x81, 0x02,
    0x85, 0x34, 0x09, 0x01, 0x95, 0x15, 0x81, 0x02,
    0x85, 0x35, 0x09, 0x01, 0x95, 0x15, 0x81, 0x02,
    0x85, 0x37, 0x09, 0x01, 0x95, 0x15, 0x81, 0x02,
    0xC0
};

// Descripteur HID Générique Modes 1..3 (Souris + Clavier + Gamepad)
static const uint8_t desc_hid_generic[] = {
    TUD_HID_REPORT_DESC_KEYBOARD(HID_REPORT_ID(1)),
    TUD_HID_REPORT_DESC_MOUSE   (HID_REPORT_ID(2)),
    TUD_HID_REPORT_DESC_GAMEPAD (HID_REPORT_ID(3))
};

static tusb_desc_device_t desc_device = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = 0x0200,
    .bDeviceClass       = 0x00,
    .bDeviceSubClass    = 0x00,
    .bDeviceProtocol    = 0x00,
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor           = 0x057E, // Nintendo / Mayflash DolphinBar Mode 4
    .idProduct          = 0x0306,
    .bcdDevice          = 0x0100,
    .iManufacturer      = 0x01,
    .iProduct           = 0x02,
    .iSerialNumber      = 0x03,
    .bNumConfigurations = 0x01
};

const uint8_t *tud_descriptor_device_cb(void) {
    if (g_cfg.mode == DBAR_MODE_4) {
        desc_device.idVendor  = 0x057E;
        desc_device.idProduct = 0x0306;
    } else {
        desc_device.idVendor  = 0x0079; // Identifiant générique Mayflash Modes 1-3
        desc_device.idProduct = 0x1800 + (uint16_t)g_cfg.mode;
    }
    return (const uint8_t *)&desc_device;
}

const uint8_t *tud_hid_descriptor_report_cb(uint8_t instance) {
    (void)instance;
    return (g_cfg.mode == DBAR_MODE_4) ? desc_hid_mode4 : desc_hid_generic;
}

#define CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + 4 * TUD_HID_INOUT_DESC_LEN)
static uint8_t desc_configuration[CONFIG_TOTAL_LEN];

const uint8_t *tud_descriptor_configuration_cb(uint8_t index) {
    (void)index;
    uint16_t rlen = (g_cfg.mode == DBAR_MODE_4) ? sizeof(desc_hid_mode4) : sizeof(desc_hid_generic);
    uint8_t tmp[CONFIG_TOTAL_LEN] = {
        TUD_CONFIG_DESCRIPTOR(1, 4, 0, CONFIG_TOTAL_LEN, TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 500),
        TUD_HID_INOUT_DESCRIPTOR(0, 0, HID_ITF_PROTOCOL_NONE, rlen, 0x01, 0x81, 32, 4),
        TUD_HID_INOUT_DESCRIPTOR(1, 0, HID_ITF_PROTOCOL_NONE, rlen, 0x02, 0x82, 32, 4),
        TUD_HID_INOUT_DESCRIPTOR(2, 0, HID_ITF_PROTOCOL_NONE, rlen, 0x03, 0x83, 32, 4),
        TUD_HID_INOUT_DESCRIPTOR(3, 0, HID_ITF_PROTOCOL_NONE, rlen, 0x04, 0x84, 32, 4)
    };
    memcpy(desc_configuration, tmp, sizeof(tmp));
    return desc_configuration;
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id,
                               hid_report_type_t report_type, uint8_t *buffer, uint16_t reqlen) {
    (void)instance; (void)report_id; (void)report_type; (void)buffer; (void)reqlen;
    return 0;
}

// Réception des commandes de Dolphin (Android / PC) -> Renvoi vers la Wiimote en Bluetooth
void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id,
                           hid_report_type_t report_type, uint8_t const *buffer, uint16_t bufsize) {
    (void)report_type;
    if (g_cfg.mode != DBAR_MODE_4 || instance >= MAX_SLOTS) return;

    uint8_t pkt[32];
    if (report_id != 0 && buffer[0] != report_id) {
        pkt[0] = report_id;
        uint16_t copy_len = (bufsize > 30) ? 30 : bufsize;
        memcpy(&pkt, buffer, copy_len);
        bt_wiimote_send_output(instance, pkt, copy_len + 1);
    } else {
        uint16_t copy_len = (bufsize > 31) ? 31 : bufsize;
        memcpy(pkt, buffer, copy_len);
        bt_wiimote_send_output(instance, pkt, copy_len);
    }
}

static const char *string_desc_arr[] = {
    (const char[]){0x09, 0x04},
    "Mayflash Limited",
    "Mayflash Wiimote PC Adapter",
    "DBAR-PICO2W-01"
};

const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t langid) {
    (void)langid;
    static uint16_t _desc_str[32];
    if (index == 0) {
        memcpy(&_desc_str, string_desc_arr[0], 2);
        _desc_str[0] = (TUSB_DESC_STRING << 8) | (2 + 2);
        return _desc_str;
    }
    if (index >= sizeof(string_desc_arr) / sizeof(string_desc_arr[0])) return NULL;
    const char *str = string_desc_arr[index];
    uint8_t chr_count = (uint8_t)strlen(str);
    if (chr_count > 31) chr_count = 31;
    for (uint8_t i = 0; i < chr_count; i++) _desc_str[1 + i] = str[i];
    _desc_str[0] = (TUSB_DESC_STRING << 8) | (2 * chr_count + 2);
    return _desc_str;
}
