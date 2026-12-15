// main.c
#include "dolphinbar.h"
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "hardware/flash.h"
#include "hardware/sync.h"
#include "tusb.h"
#include <string.h>

#define FLASH_CFG_OFFSET (PICO_FLASH_SIZE_BYTES - FLASH_SECTOR_SIZE)
#define CFG_MAGIC        0xDB422026

wiimote_slot_t g_slots[MAX_SLOTS] = {0};
dbar_config_t  g_cfg;
volatile bool  g_test_mode = false;
static volatile bool s_usb_reenum_pending = false;

static void load_config(void) {
    const dbar_config_t *stored = (const dbar_config_t *)(XIP_BASE + FLASH_CFG_OFFSET);
    if (stored->magic == CFG_MAGIC) {
        memcpy(&g_cfg, stored, sizeof(dbar_config_t));
    } else {
        memset(&g_cfg, 0, sizeof(dbar_config_t));
        g_cfg.magic = CFG_MAGIC;
        g_cfg.mode = DBAR_MODE_4; // Mode 4 Android / Dolphin par défaut
        g_cfg.wifi_enabled = true;
        strcpy(g_cfg.wifi_ssid, "Pico-DolphinBar");
        strcpy(g_cfg.wifi_pass, "DolphinBar2026"); // Mot de passe WPA2 Wi-Fi
        strcpy(g_cfg.web_pass,  "admin1234");      // Mot de passe interface HTTP
    }
}

void dbar_save_config(void) {
    uint8_t page[FLASH_PAGE_SIZE] = {0};
    memcpy(page, &g_cfg, sizeof(dbar_config_t));
    uint32_t ints = save_and_disable_interrupts();
    flash_range_erase(FLASH_CFG_OFFSET, FLASH_SECTOR_SIZE);
    flash_range_program(FLASH_CFG_OFFSET, page, FLASH_PAGE_SIZE);
    restore_interrupts(ints);
}

void dbar_set_mode(dbar_mode_t new_mode) {
    if (g_cfg.mode == new_mode) return;
    g_cfg.mode = new_mode;
    dbar_save_config();
    s_usb_reenum_pending = true; // Déclenche la ré-énumération USB dans la boucle principale
}

void dbar_set_wifi(bool enable) {
    g_cfg.wifi_enabled = enable;
    if (enable) web_server_init();
    else web_server_stop();
}

int main(void) {
    stdio_init_all();
    load_config();

    // Initialisation des GPIO optionnels (pull-up interne : stables même non câblés)
    gpio_init(GPIO_BTN_SYNC); gpio_set_dir(GPIO_BTN_SYNC, GPIO_IN); gpio_pull_up(GPIO_BTN_SYNC);
    gpio_init(GPIO_BTN_MODE); gpio_set_dir(GPIO_BTN_MODE, GPIO_IN); gpio_pull_up(GPIO_BTN_MODE);
    gpio_init(GPIO_IR_ENABLE); gpio_set_dir(GPIO_IR_ENABLE, GPIO_OUT); gpio_put(GPIO_IR_ENABLE, 1);

    tusb_init();
    if (cyw43_arch_init()) return -1;

    bt_wiimote_init();
    if (g_cfg.wifi_enabled) web_server_init();

    uint32_t sync_down_ms = 0;
    bool prev_mode_btn = true;

    while (true) {
        tud_task();

        // Ré-énumération propre lors d'un changement de mode (Mode 4 <-> Modes 1..3)
        if (s_usb_reenum_pending) {
            s_usb_reenum_pending = false;
            tud_disconnect();
            sleep_ms(250);
            tud_connect();
        }

        // Gestion optionnelle du bouton SYNC (court = Sync BT ; 5 s = réactiver le Wi-Fi)
        bool sync_pressed = !gpio_get(GPIO_BTN_SYNC);
        uint32_t now = to_ms_since_boot(get_absolute_time());
        if (sync_pressed && sync_down_ms == 0) {
            sync_down_ms = now;
        } else if (!sync_pressed && sync_down_ms != 0) {
            if (now - sync_down_ms >= 5000) dbar_set_wifi(true);
            else if (now - sync_down_ms >= 50) bt_wiimote_start_sync(true);
            sync_down_ms = 0;
        }

        // Gestion optionnelle du bouton MODE
        bool mode_btn = gpio_get(GPIO_BTN_MODE);
        if (!mode_btn && prev_mode_btn) {
            dbar_set_mode((dbar_mode_t)((g_cfg.mode + 1) % 5));
            sleep_ms(50);
        }
        prev_mode_btn = mode_btn;
    }
}
