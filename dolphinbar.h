// dolphinbar.h
#ifndef DOLPHINBAR_H
#define DOLPHINBAR_H

#include <stdint.h>
#include <stdbool.h>
#include "btstack.h"

#define MAX_SLOTS      4
#define TX_QUEUE_DEPTH 6
#define GPIO_BTN_SYNC  14
#define GPIO_BTN_MODE  15
#define GPIO_IR_ENABLE 16

typedef enum {
    DBAR_MODE_1A = 0,
    DBAR_MODE_1B = 1,
    DBAR_MODE_2  = 2,
    DBAR_MODE_3  = 3,
    DBAR_MODE_4  = 4
} dbar_mode_t;

typedef struct {
    bool              connected;
    bool              is_balance_board;
    bd_addr_t         addr;
    hci_con_handle_t  acl_handle;
    uint16_t          ctrl_cid;
    uint16_t          intr_cid;
    uint8_t           battery;
    uint16_t          buttons;
    uint8_t           accel[3];
    uint16_t          ir_x[4];
    uint16_t          ir_y[4];
    // Nunchuk state
    bool              has_nunchuk;
    uint8_t           nc_jx, nc_jy;
    uint8_t           nc_accel[3];
    bool              nc_c, nc_z;
    // Balance Board 4 corners (TR, BR, TL, BL)
    uint16_t          bb_raw[4];
    bool              rumble_on;
    // Output ring buffer for multi-step init & USB passthrough
    uint8_t           tx_q[TX_QUEUE_DEPTH][32];
    uint8_t           tx_q_len[TX_QUEUE_DEPTH];
    uint8_t           tx_head, tx_tail;
} wiimote_slot_t;

typedef struct {
    uint32_t    magic;
    dbar_mode_t mode;
    bool        wifi_enabled;
    char        wifi_ssid[32];
    char        wifi_pass[32];
    char        web_pass[32];
    bd_addr_t   saved_macs[MAX_SLOTS];
} dbar_config_t;

extern wiimote_slot_t g_slots[MAX_SLOTS];
extern dbar_config_t  g_cfg;
extern volatile bool  g_test_mode;

void dbar_set_mode(dbar_mode_t new_mode);
void dbar_save_config(void);
void dbar_set_wifi(bool enable);

void bt_wiimote_init(void);
void bt_wiimote_start_sync(bool permanent_sync);
void bt_wiimote_force_connect(const bd_addr_t addr);
void bt_wiimote_disconnect_slot(int slot);
void bt_wiimote_erase_key(const bd_addr_t addr);
void bt_wiimote_purge_keys(void);
void bt_wiimote_toggle_rumble(int slot);
void bt_wiimote_flash_led(int slot);
void bt_wiimote_send_output(int slot, const uint8_t *report, uint16_t len);
void bt_wiimote_set_test_reporting(bool enable);

void web_server_init(void);
void web_server_stop(void);

#endif
