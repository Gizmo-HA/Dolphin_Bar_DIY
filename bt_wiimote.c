// bt_wiimote.c
#include "dolphinbar.h"
#include "tusb.h"
#include "pico/time.h"
#include <string.h>

#define PSM_HID_CONTROL   0x0011
#define PSM_HID_INTERRUPT 0x0013

// Masques de boutons Wiimote (2 octets big-endian dans les rapports 0x30..0x37)
#define WM_BTN_LEFT   0x0100
#define WM_BTN_RIGHT  0x0200
#define WM_BTN_DOWN   0x0400
#define WM_BTN_UP     0x0800
#define WM_BTN_PLUS   0x1000
#define WM_BTN_HOME   0x0080
#define WM_BTN_MINUS  0x0010
#define WM_BTN_A      0x0008
#define WM_BTN_B      0x0004

static btstack_packet_callback_registration_t hci_event_cb_reg;
static bool s_permanent_sync = false;
static uint32_t s_combo_timer[MAX_SLOTS] = {0};

static int find_or_alloc_slot(const bd_addr_t addr) {
    for (int i = 0; i < MAX_SLOTS; i++) {
        if (g_slots[i].connected && bd_addr_cmp(g_slots[i].addr, addr) == 0) return i;
    }
    for (int i = 0; i < MAX_SLOTS; i++) {
        if (!g_slots[i].connected && g_slots[i].ctrl_cid == 0) {
            memset(&g_slots[i], 0, sizeof(wiimote_slot_t));
            bd_addr_copy(g_slots[i].addr, addr);
            return i;
        }
    }
    return -1;
}

static int slot_by_cid(uint16_t cid) {
    for (int i = 0; i < MAX_SLOTS; i++) {
        if (g_slots[i].ctrl_cid == cid || g_slots[i].intr_cid == cid) return i;
    }
    return -1;
}

// Envoi sur canal Interrupt 0x13 avec en-tête 0xA2 (obligatoire pour les Wiimotes -TR)
void bt_wiimote_send_output(int slot, const uint8_t *report, uint16_t len) {
    if (slot < 0 || slot >= MAX_SLOTS || !g_slots[slot].connected || len > 30) return;
    g_slots[slot].tx_buf[0] = 0xA2; // HID DATA | OUTPUT
    memcpy(&g_slots[slot].tx_buf, report, len);
    g_slots[slot].tx_len = (uint8_t)(len + 1);
    g_slots[slot].tx_pending = true;
    l2cap_request_can_send_now_event(g_slots[slot].intr_cid);
}

void bt_wiimote_set_test_reporting(bool enable) {
    g_test_mode = enable;
    for (int i = 0; i < MAX_SLOTS; i++) {
        if (!g_slots[i].connected) continue;
        if (enable) {
            // 0x32 (Boutons + 8 octets Extension) pour Balance Board, 0x37 (Boutons+Accel+IR+Ext) pour Wiimote
            uint8_t rpt_mode = {0x12, 0x00, g_slots[i].is_balance_board ? 0x32 : 0x37};
            bt_wiimote_send_output(i, rpt_mode, sizeof(rpt_mode));
        } else {
            uint8_t rpt_mode = {0x12, 0x00, 0x30};
            bt_wiimote_send_output(i, rpt_mode, sizeof(rpt_mode));
        }
    }
}

// Détection des raccourcis Wiimote (maintien ~800 ms) et décodage télémétrie Web / Modes 1-3
static void parse_wiimote_report(int slot, const uint8_t *rpt, uint16_t len) {
    if (len < 3) return;
    uint8_t id = rpt[0];

    if (id == 0x20 && len >= 7) {
        g_slots[slot].battery = rpt;
        // Assigne la LED du numéro de joueur (1..4)
        uint8_t led_cmd = {0x11, (uint8_t)(0x10 << slot)};
        bt_wiimote_send_output(slot, led_cmd, 2);
        return;
    }

    if (id >= 0x30 && id <= 0x37) {
        uint16_t btns = ((uint16_t)rpt << 8) | rpt;
        g_slots[slot].buttons = btns;

        // Combinaisons HOME + Croix directionnelle / HOME + Plus + Moins
        if (btns & WM_BTN_HOME) {
            uint32_t now = to_ms_since_boot(get_absolute_time());
            if (s_combo_timer[slot] == 0) s_combo_timer[slot] = now;
            else if (now - s_combo_timer[slot] > 800) {
                s_combo_timer[slot] = now + 2000; // Anti-rebond
                if ((btns & WM_BTN_PLUS) && (btns & WM_BTN_MINUS)) {
                    dbar_set_wifi(!g_cfg.wifi_enabled);
                } else if (btns & WM_BTN_DOWN) {
                    dbar_set_mode(g_cfg.mode == DBAR_MODE_1A ? DBAR_MODE_1B : DBAR_MODE_1A);
                } else if (btns & WM_BTN_LEFT) {
                    dbar_set_mode(DBAR_MODE_2);
                } else if (btns & WM_BTN_UP) {
                    dbar_set_mode(DBAR_MODE_3);
                } else if (btns & WM_BTN_RIGHT) {
                    dbar_set_mode(DBAR_MODE_4);
                }
            }
        } else {
            s_combo_timer[slot] = 0;
        }

        // Accéléromètre (0x31, 0x33, 0x35, 0x37)
        if ((id == 0x31 || id == 0x33 || id == 0x35 || id == 0x37) && len >= 6) {
            g_slots[slot].accel[0] = rpt;
            g_slots[slot].accel = rpt;
            g_slots[slot].accel = rpt;
        }
        // Caméra IR basique en 0x37 (octets 6..15)
        if (id == 0x37 && len >= 16) {
            g_slots[slot].ir_x[0] = rpt | (((rpt >> 4) & 0x03) << 8);
            g_slots[slot].ir_y[0] = rpt | (((rpt >> 6) & 0x03) << 8);
            g_slots[slot].ir_x = rpt | ((rpt & 0x03) << 8);
            g_slots[slot].ir_y = rpt | (((rpt >> 2) & 0x03) << 8);
        }
        // Balance Board : 4 capteurs 16 bits dans l'extension du rapport 0x32 / 0x34 (octets 3..10)
        if (g_slots[slot].is_balance_board && (id == 0x32 || id == 0x34) && len >= 11) {
            g_slots[slot].bb_raw[0] = ((uint16_t)rpt << 8) | rpt; // Haut-Droite
            g_slots[slot].bb_raw = ((uint16_t)rpt << 8) | rpt; // Bas-Droite
            g_slots[slot].bb_raw = ((uint16_t)rpt << 8) | rpt; // Haut-Gauche
            g_slots[slot].bb_raw = ((uint16_t)rpt << 8) | rpt; // Bas-Gauche
        }
    }

    // Relais USB : Mode 4 (Passthrough brut) ou Mode 3 (Gamepad HID)
    if (tud_mounted()) {
        if (g_cfg.mode == DBAR_MODE_4 && tud_hid_n_ready(slot)) {
            tud_hid_n_report(slot, id, &rpt, len - 1);
        } else if (g_cfg.mode == DBAR_MODE_3 && tud_hid_n_ready(slot)) {
            hid_gamepad_report_t gp = {0};
            gp.buttons = g_slots[slot].buttons;
            tud_hid_n_report(slot, 3, &gp, sizeof(gp));
        } else if ((g_cfg.mode == DBAR_MODE_1A || g_cfg.mode == DBAR_MODE_2) && slot == 0 && tud_hid_n_ready(0)) {
            uint8_t mouse_btn = ((g_slots[0].buttons & WM_BTN_A) ? MOUSE_BUTTON_LEFT : 0) |
                                ((g_slots[0].buttons & WM_BTN_B) ? MOUSE_BUTTON_RIGHT : 0);
            int8_t dx = (g_slots[0].buttons & WM_BTN_RIGHT) ? 4 : ((g_slots[0].buttons & WM_BTN_LEFT) ? -4 : 0);
            int8_t dy = (g_slots[0].buttons & WM_BTN_DOWN)  ? 4 : ((g_slots[0].buttons & WM_BTN_UP)   ? -4 : 0);
            tud_hid_n_mouse_report(0, 2, mouse_btn, dx, dy, 0, 0);
        }
    }
}

static void l2cap_packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    if (packet_type == L2CAP_DATA_PACKET) {
        int slot = slot_by_cid(channel);
        if (slot >= 0 && size >= 2 && packet[0] == 0xA1) { // 0xA1 = HID DATA | INPUT
            parse_wiimote_report(slot, &packet, size - 1);
        }
        return;
    }
    if (packet_type != HCI_EVENT_PACKET) return;

    switch (hci_event_packet_get_type(packet)) {
        case L2CAP_EVENT_INCOMING_CONNECTION: {
            uint16_t psm = l2cap_event_incoming_connection_get_psm(packet);
            uint16_t cid = l2cap_event_incoming_connection_get_local_cid(packet);
            bd_addr_t addr;
            l2cap_event_incoming_connection_get_address(packet, addr);
            int slot = find_or_alloc_slot(addr);
            if (slot < 0) { l2cap_decline_connection(cid); break; }
            if (psm == PSM_HID_CONTROL) g_slots[slot].ctrl_cid = cid;
            else if (psm == PSM_HID_INTERRUPT) g_slots[slot].intr_cid = cid;
            l2cap_accept_connection(cid);
            break;
        }
        case L2CAP_EVENT_CHANNEL_OPENED: {
            if (l2cap_event_channel_opened_get_status(packet) != 0) break;
            uint16_t psm = l2cap_event_channel_opened_get_psm(packet);
            uint16_t cid = l2cap_event_channel_opened_get_local_cid(packet);
            bd_addr_t addr;
            l2cap_event_channel_opened_get_address(packet, addr);
            int slot = find_or_alloc_slot(addr);
            if (slot < 0) break;
            g_slots[slot].acl_handle = l2cap_event_channel_opened_get_handle(packet);
            if (psm == PSM_HID_CONTROL) {
                g_slots[slot].ctrl_cid = cid;
                if (g_slots[slot].intr_cid == 0) {
                    l2cap_create_channel(l2cap_packet_handler, addr, PSM_HID_INTERRUPT, 48, &g_slots[slot].intr_cid);
                }
            } else if (psm == PSM_HID_INTERRUPT) {
                g_slots[slot].intr_cid = cid;
                g_slots[slot].connected = true;
                bd_addr_copy(g_cfg.saved_macs[slot], addr);
                uint8_t status_req = {0x15, 0x00}; // Demande le rapport d'état 0x20
                bt_wiimote_send_output(slot, status_req, 2);
                if (g_test_mode) bt_wiimote_set_test_reporting(true);
            }
            break;
        }
        case L2CAP_EVENT_CAN_SEND_NOW: {
            int slot = slot_by_cid(channel);
            if (slot >= 0 && g_slots[slot].tx_pending) {
                g_slots[slot].tx_pending = false;
                l2cap_send(g_slots[slot].intr_cid, g_slots[slot].tx_buf, g_slots[slot].tx_len);
            }
            break;
        }
        case L2CAP_EVENT_CHANNEL_CLOSED: {
            int slot = slot_by_cid(l2cap_event_channel_closed_get_local_cid(packet));
            if (slot >= 0) memset(&g_slots[slot], 0, sizeof(wiimote_slot_t));
            break;
        }
        default: break;
    }
}

static void hci_packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    (void)channel; (void)size;
    if (packet_type != HCI_EVENT_PACKET) return;

    switch (hci_event_packet_get_type(packet)) {
        case GAP_EVENT_INQUIRY_RESULT: {
            bd_addr_t addr;
            gap_event_inquiry_result_get_bd_addr(packet, addr);
            uint32_t cod = gap_event_inquiry_result_get_class_of_device(packet);
            // Filtre périphérique HID / Joystick Nintendo (CoD 0x002504 / 0x000508)
            if ((cod & 0x1F00) == 0x0500) {
                gap_inquiry_stop();
                int slot = find_or_alloc_slot(addr);
                if (slot >= 0 && gap_event_inquiry_result_get_name_available(packet)) {
                    const uint8_t *name = gap_event_inquiry_result_get_name(packet);
                    if (strstr((const char *)name, "WBC")) g_slots[slot].is_balance_board = true;
                }
                bt_wiimote_force_connect(addr);
            }
            break;
        }
        case HCI_EVENT_PIN_CODE_REQUEST: {
            bd_addr_t remote, pin_src;
            hci_event_pin_code_request_get_bd_addr(packet, remote);
            // Bouton SYNC = MAC locale inversée (permanent) ; 1+2 = MAC Wiimote inversée
            if (s_permanent_sync) gap_local_bd_addr(pin_src);
            else bd_addr_copy(pin_src, remote);
            uint8_t pin = {pin_src, pin_src, pin_src, pin_src, pin_src, pin_src[0]};
            hci_send_cmd(&hci_pin_code_request_reply, remote, 6, pin);
            break;
        }
        default: break;
    }
}

void bt_wiimote_start_sync(bool permanent_sync) {
    s_permanent_sync = permanent_sync;
    gap_inquiry_start(10);
}

void bt_wiimote_force_connect(const bd_addr_t addr) {
    int slot = find_or_alloc_slot(addr);
    if (slot < 0 || g_slots[slot].connected) return;
    l2cap_create_channel(l2cap_packet_handler, (uint8_t *)addr, PSM_HID_CONTROL, 48, &g_slots[slot].ctrl_cid);
}

void bt_wiimote_disconnect_slot(int slot) {
    if (slot < 0 || slot >= MAX_SLOTS || !g_slots[slot].connected) return;
    gap_disconnect(g_slots[slot].acl_handle);
}

void bt_wiimote_purge_keys(void) {
    bd_addr_t addr; link_key_t key; link_key_type_t type;
    btstack_link_key_iterator_t it;
    if (gap_link_key_iterator_init(&it)) {
        while (gap_link_key_iterator_get_next(&it, addr, key, &type)) {
            gap_drop_link_key_for_bd_addr(addr);
        }
        gap_link_key_iterator_done(&it);
    }
}

void bt_wiimote_init(void) {
    l2cap_init();
    gap_set_bondable_mode(1);
    gap_discoverable_control(1);
    gap_connectable_control(1);
    l2cap_register_service(l2cap_packet_handler, PSM_HID_CONTROL,   48, LEVEL_0);
    l2cap_register_service(l2cap_packet_handler, PSM_HID_INTERRUPT, 48, LEVEL_0);
    hci_event_cb_reg.callback = &hci_packet_handler;
    hci_add_event_handler(&hci_event_cb_reg);
    hci_power_control(HCI_POWER_ON);
}
