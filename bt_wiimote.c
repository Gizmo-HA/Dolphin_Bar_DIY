// bt_wiimote.c
#include "dolphinbar.h"
#include "tusb.h"
#include "pico/time.h"
#include <string.h>

#define PSM_HID_CONTROL   0x0011
#define PSM_HID_INTERRUPT 0x0013

// Wiimote 16-bit big-endian button masks ((rpt[1] << 8) | rpt[2])
#define WM_BTN_LEFT   0x0100
#define WM_BTN_RIGHT  0x0200
#define WM_BTN_DOWN   0x0400
#define WM_BTN_UP     0x0800
#define WM_BTN_PLUS   0x1000
#define WM_BTN_TWO    0x0001
#define WM_BTN_ONE    0x0002
#define WM_BTN_B      0x0004
#define WM_BTN_A      0x0008
#define WM_BTN_MINUS  0x0010
#define WM_BTN_HOME   0x0080

static btstack_packet_callback_registration_t hci_event_cb_reg;
static bool     s_permanent_sync = false;
static uint32_t s_combo_timer[MAX_SLOTS] = {0};

static void l2cap_packet_handler(uint8_t packet_type, uint16_t channel,
                                 uint8_t *packet, uint16_t size);

static void reset_slot_defaults(wiimote_slot_t *s) {
    memset(s, 0, sizeof(wiimote_slot_t));
    s->accel[0] = 128;
    s->accel[1] = 128;
    s->accel[2] = 128;
    s->nc_jx    = 128;
    s->nc_jy    = 128;
    s->nc_accel[0] = 128;
    s->nc_accel[1] = 128;
    s->nc_accel[2] = 128;
    for (int i = 0; i < 4; i++) {
        s->ir_x[i] = 1023;
        s->ir_y[i] = 1023;
    }
}

static int find_or_alloc_slot(const bd_addr_t addr) {
    for (int i = 0; i < MAX_SLOTS; i++) {
        bool in_use = g_slots[i].connected ||
                      g_slots[i].ctrl_cid != 0 ||
                      g_slots[i].intr_cid != 0;
        if (in_use && bd_addr_cmp(g_slots[i].addr, addr) == 0) {
            return i;
        }
    }
    for (int i = 0; i < MAX_SLOTS; i++) {
        if (!g_slots[i].connected &&
            g_slots[i].ctrl_cid == 0 &&
            g_slots[i].intr_cid == 0) {
            reset_slot_defaults(&g_slots[i]);
            bd_addr_copy(g_slots[i].addr, addr);
            return i;
        }
    }
    return -1;
}

static int slot_by_cid(uint16_t cid) {
    if (cid == 0) return -1;
    for (int i = 0; i < MAX_SLOTS; i++) {
        if (g_slots[i].ctrl_cid == cid || g_slots[i].intr_cid == cid) {
            return i;
        }
    }
    return -1;
}

static int slot_by_handle(hci_con_handle_t handle) {
    for (int i = 0; i < MAX_SLOTS; i++) {
        if ((g_slots[i].connected || g_slots[i].ctrl_cid != 0) &&
            g_slots[i].acl_handle == handle) {
            return i;
        }
    }
    return -1;
}

static void remember_mac_in_flash(const bd_addr_t addr) {
    static const bd_addr_t zero_addr = {0, 0, 0, 0, 0, 0};
    for (int i = 0; i < MAX_SLOTS; i++) {
        if (bd_addr_cmp(g_cfg.saved_macs[i], addr) == 0) {
            return; // Already stored
        }
    }
    for (int i = 0; i < MAX_SLOTS; i++) {
        if (bd_addr_cmp(g_cfg.saved_macs[i], zero_addr) == 0) {
            bd_addr_copy(g_cfg.saved_macs[i], addr);
            dbar_save_config();
            return;
        }
    }
    // Overwrite oldest entry (slot 0) if all 4 slots are occupied
    bd_addr_copy(g_cfg.saved_macs[0], addr);
    dbar_save_config();
}

// Queue an output report on L2CAP Interrupt channel (0x13) with 0xA2 header
void bt_wiimote_send_output(int slot, const uint8_t *report, uint16_t len) {
    if (slot < 0 || slot >= MAX_SLOTS || !g_slots[slot].connected) return;
    if (g_slots[slot].intr_cid == 0 || len == 0 || len > 30) return;

    wiimote_slot_t *s = &g_slots[slot];
    uint8_t next = (uint8_t)((s->tx_head + 1) % TX_QUEUE_DEPTH);
    if (next == s->tx_tail) {
        return; // Ring buffer full
    }

    s->tx_q[s->tx_head][0] = 0xA2; // HID DATA | OUTPUT (required for -TR Wiimotes)
    memcpy(&s->tx_q[s->tx_head][1], report, len);
    s->tx_q_len[s->tx_head] = (uint8_t)(len + 1);
    s->tx_head = next;

    l2cap_request_can_send_now_event(s->intr_cid);
}

static void write_wiimote_reg(int slot, uint32_t addr, const uint8_t *data, uint8_t size) {
    if (size == 0 || size > 16) return;
    uint8_t cmd[22] = {0};
    cmd[0] = 0x16; // Write Memory / Register report ID
    cmd[1] = 0x04; // 0x04 = Control register address space
    cmd[2] = (uint8_t)((addr >> 16) & 0xFF);
    cmd[3] = (uint8_t)((addr >> 8)  & 0xFF);
    cmd[4] = (uint8_t)(addr & 0xFF);
    cmd[5] = size;
    memcpy(&cmd[6], data, size);
    bt_wiimote_send_output(slot, cmd, sizeof(cmd));
}

static void write_wiimote_reg8(int slot, uint32_t addr, uint8_t val) {
    write_wiimote_reg(slot, addr, &val, 1);
}

static void configure_slot_for_test_mode(int slot) {
    if (slot < 0 || slot >= MAX_SLOTS || !g_slots[slot].connected) return;

    if (g_slots[slot].is_balance_board) {
        // Continuous report 0x32: 2B Buttons + 8B Extension (4x 16-bit load sensors)
        uint8_t rpt_mode[3] = {0x12, 0x04, 0x32};
        bt_wiimote_send_output(slot, rpt_mode, sizeof(rpt_mode));
    } else {
        // 1. Enable IR Camera Pixel Clock (0x13) and Logic (0x1A)
        uint8_t ir_clk[2]   = {0x13, 0x04};
        uint8_t ir_logic[2] = {0x1A, 0x04};
        bt_wiimote_send_output(slot, ir_clk, sizeof(ir_clk));
        bt_wiimote_send_output(slot, ir_logic, sizeof(ir_logic));

        // Sensitivity block (Nintendo Level 3) + Basic 10-byte IR mode (0x01)
        static const uint8_t sens_blk1[9] = {0x02, 0x00, 0x00, 0x71, 0x01, 0x00, 0xAA, 0x00, 0x64};
        static const uint8_t sens_blk2[2] = {0x63, 0x03};
        write_wiimote_reg8(slot, 0xB00030, 0x01);
        write_wiimote_reg(slot,  0xB00000, sens_blk1, sizeof(sens_blk1));
        write_wiimote_reg(slot,  0xB0001A, sens_blk2, sizeof(sens_blk2));
        write_wiimote_reg8(slot, 0xB00033, 0x01); // Basic Mode (10 bytes -> 4 dots)
        write_wiimote_reg8(slot, 0xB00030, 0x08); // Start IR tracking

        // 2. Initialize Extension Port (Nunchuk) in unencrypted mode
        write_wiimote_reg8(slot, 0xA400F0, 0x55);
        write_wiimote_reg8(slot, 0xA400FB, 0x00);

        // 3. Request Report 0x37: Buttons (2B) + Accel (3B) + IR (10B) + Extension (6B)
        uint8_t rpt_mode[3] = {0x12, 0x00, 0x37};
        bt_wiimote_send_output(slot, rpt_mode, sizeof(rpt_mode));
    }
}

void bt_wiimote_set_test_reporting(bool enable) {
    g_test_mode = enable;
    for (int i = 0; i < MAX_SLOTS; i++) {
        if (!g_slots[i].connected) continue;
        if (enable) {
            configure_slot_for_test_mode(i);
        } else {
            uint8_t idle_mode[3] = {0x12, 0x00, 0x30};
            bt_wiimote_send_output(i, idle_mode, sizeof(idle_mode));
        }
    }
}

void bt_wiimote_toggle_rumble(int slot) {
    if (slot < 0 || slot >= MAX_SLOTS || !g_slots[slot].connected) return;
    g_slots[slot].rumble_on = !g_slots[slot].rumble_on;
    uint8_t led_bit = (uint8_t)(0x10 << slot);
    uint8_t cmd[2]  = {0x11, (uint8_t)(led_bit | (g_slots[slot].rumble_on ? 0x01 : 0x00))};
    bt_wiimote_send_output(slot, cmd, sizeof(cmd));
}

void bt_wiimote_flash_led(int slot) {
    if (slot < 0 || slot >= MAX_SLOTS || !g_slots[slot].connected) return;
    static uint8_t led_cycle[MAX_SLOTS] = {0x10, 0x20, 0x40, 0x80};
    led_cycle[slot] = (led_cycle[slot] >= 0x80) ? 0x10 : (uint8_t)(led_cycle[slot] << 1);
    uint8_t cmd[2] = {0x11, (uint8_t)(led_cycle[slot] | (g_slots[slot].rumble_on ? 0x01 : 0x00))};
    bt_wiimote_send_output(slot, cmd, sizeof(cmd));
}

static void forward_report_to_usb(int slot, uint8_t id, const uint8_t *rpt, uint16_t len) {
    if (!tud_mounted()) return;

    if (g_cfg.mode == DBAR_MODE_4) {
        // Native Dolphin Mode 4: forward raw Wiimote report payload to USB HID interface [0..3]
        if (tud_hid_n_ready((uint8_t)slot) && len >= 2) {
            tud_hid_n_report((uint8_t)slot, id, &rpt[1], (uint16_t)(len - 1));
        }
    } else if (g_cfg.mode == DBAR_MODE_3 && id >= 0x30 && id <= 0x37) {
        // Mode 3: 4x Generic USB HID Gamepads
        if (tud_hid_n_ready((uint8_t)slot)) {
            hid_gamepad_report_t gp = {0};
            gp.buttons = g_slots[slot].buttons;
            if (g_slots[slot].has_nunchuk) {
                gp.x = (int8_t)((int)g_slots[slot].nc_jx - 128);
                gp.y = (int8_t)(127 - (int)g_slots[slot].nc_jy);
            }
            tud_hid_n_report((uint8_t)slot, 3, &gp, sizeof(gp));
        }
    } else if ((g_cfg.mode == DBAR_MODE_1A || g_cfg.mode == DBAR_MODE_1B || g_cfg.mode == DBAR_MODE_2) &&
               slot == 0 && id >= 0x30 && id <= 0x37) {
        // Modes 1A / 1B / 2: Mouse emulation on Slot 0
        if (tud_hid_n_ready(0)) {
            uint16_t b = g_slots[0].buttons;
            uint8_t mouse_btn = ((b & WM_BTN_A) ? MOUSE_BUTTON_LEFT  : 0) |
                                ((b & WM_BTN_B) ? MOUSE_BUTTON_RIGHT : 0);
            int8_t dx = (b & WM_BTN_RIGHT) ? 4 : ((b & WM_BTN_LEFT) ? -4 : 0);
            int8_t dy = (b & WM_BTN_DOWN)  ? 4 : ((b & WM_BTN_UP)   ? -4 : 0);
            tud_hid_n_mouse_report(0, 2, mouse_btn, dx, dy, 0, 0);
        }
    }
}

static void decode_nunchuk_bytes(wiimote_slot_t *s, const uint8_t *e) {
    bool invalid = (e[0] == 0xFF && e[1] == 0xFF && e[5] == 0xFF) ||
                   (e[0] == 0x00 && e[1] == 0x00 && e[2] == 0x00 && e[5] == 0x00);
    s->has_nunchuk = !invalid;
    if (!invalid) {
        s->nc_jx       = e[0];
        s->nc_jy       = e[1];
        s->nc_accel[0] = e[2];
        s->nc_accel[1] = e[3];
        s->nc_accel[2] = e[4];
        s->nc_z        = !(e[5] & 0x01);
        s->nc_c        = !(e[5] & 0x02);
    }
}

static void parse_wiimote_report(int slot, const uint8_t *rpt, uint16_t len) {
    if (len < 2) return;
    uint8_t id = rpt[0];
    wiimote_slot_t *s = &g_slots[slot];

    // 0x20: Status Information Report (Battery + Extension hot-plug flags)
    if (id == 0x20 && len >= 7) {
        s->battery = rpt[6];
        bool ext_plugged = (rpt[3] & 0x02) != 0;
        if (!ext_plugged) {
            s->has_nunchuk = false;
        }
        // Assign player LED (1..4) if Dolphin hasn't overridden it
        uint8_t led_cmd[2] = {0x11, (uint8_t)((0x10 << slot) | (s->rumble_on ? 0x01 : 0x00))};
        bt_wiimote_send_output(slot, led_cmd, sizeof(led_cmd));

        // If standalone Web Test Mode is active, re-apply 0x37 / Nunchuk init after hot-plug
        if (g_test_mode) {
            configure_slot_for_test_mode(slot);
        }
    }

    // 0x30..0x37: Core Buttons + Sensor / Extension Data Reports
    if (id >= 0x30 && id <= 0x37 && len >= 3) {
        uint16_t btns = (uint16_t)(((uint16_t)rpt[1] << 8) | rpt[2]);
        s->buttons = btns;

        // Check DolphinBar button combos (hold HOME + key for ~800 ms)
        if (!s->is_balance_board && (btns & WM_BTN_HOME)) {
            uint32_t now = to_ms_since_boot(get_absolute_time());
            if (s_combo_timer[slot] == 0) {
                s_combo_timer[slot] = now;
            } else if (now > s_combo_timer[slot] && (now - s_combo_timer[slot]) >= 800) {
                s_combo_timer[slot] = now + 2000; // 2s cooldown before next combo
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

        // Accelerometer (present in 0x31, 0x33, 0x35, 0x37 at bytes 3..5)
        if ((id == 0x31 || id == 0x33 || id == 0x35 || id == 0x37) && len >= 6) {
            s->accel[0] = rpt[3];
            s->accel[1] = rpt[4];
            s->accel[2] = rpt[5];
        }

        // IR Camera Basic Mode (present in 0x37: two 5-byte blocks at bytes 6..15)
        if (id == 0x37 && len >= 16) {
            for (int b = 0; b < 2; b++) {
                const uint8_t *p = &rpt[6 + b * 5];
                s->ir_x[b * 2]     = (uint16_t)(p[0] | (((p[2] >> 4) & 0x03) << 8));
                s->ir_y[b * 2]     = (uint16_t)(p[1] | (((p[2] >> 6) & 0x03) << 8));
                s->ir_x[b * 2 + 1] = (uint16_t)(p[3] | ((p[2] & 0x03) << 8));
                s->ir_y[b * 2 + 1] = (uint16_t)(p[4] | (((p[2] >> 2) & 0x03) << 8));
            }
        } else if (id == 0x33 && len >= 18) {
            // IR Camera Extended Mode (used by Dolphin: four 3-byte dots at bytes 6..17)
            for (int d = 0; d < 4; d++) {
                const uint8_t *p = &rpt[6 + d * 3];
                s->ir_x[d] = (uint16_t)(p[0] | (((p[2] >> 4) & 0x03) << 8));
                s->ir_y[d] = (uint16_t)(p[1] | (((p[2] >> 6) & 0x03) << 8));
            }
        }

        // Balance Board 4x 16-bit sensors in 0x32 / 0x34 (bytes 3..10: TR, BR, TL, BL)
        if (s->is_balance_board && (id == 0x32 || id == 0x34) && len >= 11) {
            s->bb_raw[0] = (uint16_t)(((uint16_t)rpt[3] << 8) | rpt[4]); // Top-Right
            s->bb_raw[1] = (uint16_t)(((uint16_t)rpt[5] << 8) | rpt[6]); // Bottom-Right
            s->bb_raw[2] = (uint16_t)(((uint16_t)rpt[7] << 8) | rpt[8]); // Top-Left
            s->bb_raw[3] = (uint16_t)(((uint16_t)rpt[9] << 8) | rpt[10]); // Bottom-Left
        }

        // Nunchuk 6-byte extension decoding (0x37 offset 16, 0x35 offset 6, 0x32/0x34 offset 3)
        if (!s->is_balance_board) {
            if (id == 0x37 && len >= 22) {
                decode_nunchuk_bytes(s, &rpt[16]);
            } else if (id == 0x35 && len >= 12) {
                decode_nunchuk_bytes(s, &rpt[6]);
            } else if ((id == 0x32 || id == 0x34) && len >= 9) {
                decode_nunchuk_bytes(s, &rpt[3]);
            }
        }
    }

    // Forward input report (0x20, 0x21, 0x22, 0x30..0x37) to TinyUSB
    forward_report_to_usb(slot, id, rpt, len);
}

static void l2cap_packet_handler(uint8_t packet_type, uint16_t channel,
                                 uint8_t *packet, uint16_t size) {
    if (packet_type == L2CAP_DATA_PACKET) {
        int slot = slot_by_cid(channel);
        if (slot >= 0 && size >= 2 && packet[0] == 0xA1) { // 0xA1 = HID DATA | INPUT
            parse_wiimote_report(slot, &packet[1], (uint16_t)(size - 1));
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
            if (slot < 0) {
                l2cap_decline_connection(cid);
                break;
            }
            if (psm == PSM_HID_CONTROL)        g_slots[slot].ctrl_cid = cid;
            else if (psm == PSM_HID_INTERRUPT) g_slots[slot].intr_cid = cid;
            l2cap_accept_connection(cid);
            break;
        }

        case L2CAP_EVENT_CHANNEL_OPENED: {
            uint8_t status = l2cap_event_channel_opened_get_status(packet);
            uint16_t cid   = l2cap_event_channel_opened_get_local_cid(packet);
            if (status != ERROR_CODE_SUCCESS) {
                int failed_slot = slot_by_cid(cid);
                if (failed_slot >= 0 && !g_slots[failed_slot].connected) {
                    reset_slot_defaults(&g_slots[failed_slot]);
                }
                break;
            }

            uint16_t psm = l2cap_event_channel_opened_get_psm(packet);
            bd_addr_t addr;
            l2cap_event_channel_opened_get_address(packet, addr);
            int slot = find_or_alloc_slot(addr);
            if (slot < 0) break;

            g_slots[slot].acl_handle = l2cap_event_channel_opened_get_handle(packet);

            if (psm == PSM_HID_CONTROL) {
                g_slots[slot].ctrl_cid = cid;
                if (g_slots[slot].intr_cid == 0) {
                    l2cap_create_channel(l2cap_packet_handler, addr,
                                         PSM_HID_INTERRUPT, 48, &g_slots[slot].intr_cid);
                }
            } else if (psm == PSM_HID_INTERRUPT) {
                g_slots[slot].intr_cid  = cid;
                g_slots[slot].connected = true;
                remember_mac_in_flash(addr);

                // Query remote Bluetooth name to distinguish Balance Board ("RVL-WBC-01")
                gap_remote_name_request(addr, PAGE_SCAN_MODE_STANDARD, 0);

                // Request initial status report 0x20 (battery + extension flag)
                uint8_t status_req[2] = {0x15, 0x00};
                bt_wiimote_send_output(slot, status_req, sizeof(status_req));

                if (g_test_mode) {
                    configure_slot_for_test_mode(slot);
                }
            }
            break;
        }

        case L2CAP_EVENT_CAN_SEND_NOW: {
            int slot = slot_by_cid(channel);
            if (slot >= 0) {
                wiimote_slot_t *s = &g_slots[slot];
                if (s->tx_tail != s->tx_head) {
                    l2cap_send(s->intr_cid,
                               s->tx_q[s->tx_tail],
                               s->tx_q_len[s->tx_tail]);
                    s->tx_tail = (uint8_t)((s->tx_tail + 1) % TX_QUEUE_DEPTH);
                    if (s->tx_tail != s->tx_head) {
                        l2cap_request_can_send_now_event(s->intr_cid);
                    }
                }
            }
            break;
        }

        case L2CAP_EVENT_CHANNEL_CLOSED: {
            uint16_t cid = l2cap_event_channel_closed_get_local_cid(packet);
            int slot = slot_by_cid(cid);
            if (slot >= 0) {
                if (g_slots[slot].ctrl_cid == cid) g_slots[slot].ctrl_cid = 0;
                if (g_slots[slot].intr_cid == cid) g_slots[slot].intr_cid = 0;
                if (g_slots[slot].ctrl_cid == 0 && g_slots[slot].intr_cid == 0) {
                    reset_slot_defaults(&g_slots[slot]);
                }
            }
            break;
        }

        default:
            break;
    }
}

static void hci_packet_handler(uint8_t packet_type, uint16_t channel,
                               uint8_t *packet, uint16_t size) {
    (void)channel;
    (void)size;
    if (packet_type != HCI_EVENT_PACKET) return;

    switch (hci_event_packet_get_type(packet)) {
        case GAP_EVENT_INQUIRY_RESULT: {
            bd_addr_t addr;
            gap_event_inquiry_result_get_bd_addr(packet, addr);
            uint32_t cod = gap_event_inquiry_result_get_class_of_device(packet);

            // Match Peripheral / HID Gamepad & Joystick Class of Device (0x002504 / 0x000508)
            if ((cod & 0x1F00) == 0x0500) {
                gap_inquiry_stop();
                int slot = find_or_alloc_slot(addr);
                if (slot >= 0 && gap_event_inquiry_result_get_name_available(packet)) {
                    const char *name = (const char *)gap_event_inquiry_result_get_name(packet);
                    if (strstr(name, "WBC") != NULL) {
                        g_slots[slot].is_balance_board = true;
                    }
                }
                bt_wiimote_force_connect(addr);
            }
            break;
        }

        case HCI_EVENT_REMOTE_NAME_REQUEST_COMPLETE: {
            if (hci_event_remote_name_request_complete_get_status(packet) == ERROR_CODE_SUCCESS) {
                bd_addr_t addr;
                hci_event_remote_name_request_complete_get_bd_addr(packet, addr);
                const char *name = hci_event_remote_name_request_complete_get_remote_name(packet);
                int slot = find_or_alloc_slot(addr);
                if (slot >= 0 && strstr(name, "WBC") != NULL) {
                    g_slots[slot].is_balance_board = true;
                    if (g_test_mode && g_slots[slot].connected) {
                        configure_slot_for_test_mode(slot);
                    }
                }
            }
            break;
        }

        case HCI_EVENT_PIN_CODE_REQUEST: {
            bd_addr_t remote, pin_src;
            hci_event_pin_code_request_get_bd_addr(packet, remote);

            // Red SYNC button -> reversed Pico 2 W MAC (permanent pairing)
            // 1+2 buttons     -> reversed Wiimote MAC (temporary guest pairing)
            if (s_permanent_sync) {
                gap_local_bd_addr(pin_src);
            } else {
                bd_addr_copy(pin_src, remote);
            }

            uint8_t pin[6] = {
                pin_src[5], pin_src[4], pin_src[3],
                pin_src[2], pin_src[1], pin_src[0]
            };
            hci_send_cmd(&hci_pin_code_request_reply, remote, 6, pin);
            break;
        }

        case HCI_EVENT_DISCONNECTION_COMPLETE: {
            hci_con_handle_t handle = hci_event_disconnection_complete_get_connection_handle(packet);
            int slot = slot_by_handle(handle);
            if (slot >= 0) {
                reset_slot_defaults(&g_slots[slot]);
            }
            break;
        }

        default:
            break;
    }
}

void bt_wiimote_start_sync(bool permanent_sync) {
    s_permanent_sync = permanent_sync;
    gap_inquiry_start(10); // 12.8s inquiry window
}

void bt_wiimote_force_connect(const bd_addr_t addr) {
    int slot = find_or_alloc_slot(addr);
    if (slot < 0 || g_slots[slot].connected || g_slots[slot].ctrl_cid != 0) return;
    l2cap_create_channel(l2cap_packet_handler, (uint8_t *)addr,
                         PSM_HID_CONTROL, 48, &g_slots[slot].ctrl_cid);
}

void bt_wiimote_disconnect_slot(int slot) {
    if (slot < 0 || slot >= MAX_SLOTS || !g_slots[slot].connected) return;
    gap_disconnect(g_slots[slot].acl_handle);
}

void bt_wiimote_erase_key(const bd_addr_t addr) {
    gap_drop_link_key_for_bd_addr((uint8_t *)addr);
    for (int i = 0; i < MAX_SLOTS; i++) {
        if (bd_addr_cmp(g_cfg.saved_macs[i], addr) == 0) {
            memset(g_cfg.saved_macs[i], 0, sizeof(bd_addr_t));
        }
        if (g_slots[i].connected && bd_addr_cmp(g_slots[i].addr, addr) == 0) {
            gap_disconnect(g_slots[i].acl_handle);
        }
    }
    dbar_save_config();
}

void bt_wiimote_purge_keys(void) {
    bd_addr_t addr;
    link_key_t key;
    link_key_type_t type;
    btstack_link_key_iterator_t it;

    if (gap_link_key_iterator_init(&it)) {
        while (gap_link_key_iterator_get_next(&it, addr, key, &type)) {
            gap_drop_link_key_for_bd_addr(addr);
        }
        gap_link_key_iterator_done(&it);
    }

    for (int i = 0; i < MAX_SLOTS; i++) {
        if (g_slots[i].connected) {
            gap_disconnect(g_slots[i].acl_handle);
        }
        memset(g_cfg.saved_macs[i], 0, sizeof(bd_addr_t));
    }
    dbar_save_config();
}

void bt_wiimote_init(void) {
    for (int i = 0; i < MAX_SLOTS; i++) {
        reset_slot_defaults(&g_slots[i]);
    }

    l2cap_init();
    gap_set_bondable_mode(1);
    gap_discoverable_control(1);
    gap_connectable_control(1);

    // Register L2CAP HID Host services so paired Wiimotes can reconnect with 1 button press
    l2cap_register_service(l2cap_packet_handler, PSM_HID_CONTROL,   48, LEVEL_0);
    l2cap_register_service(l2cap_packet_handler, PSM_HID_INTERRUPT, 48, LEVEL_0);

    hci_event_cb_reg.callback = &hci_packet_handler;
    hci_add_event_handler(&hci_event_cb_reg);

    hci_power_control(HCI_POWER_ON);
}
