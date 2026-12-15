// web_server.c
#include "dolphinbar.h"
#include "web_ui.h"
#include "pico/cyw43_arch.h"
#include "lwip/tcp.h"
#include "dhcpserver.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static struct tcp_pcb *s_http_pcb = NULL;
static dhcp_server_t   s_dhcp_server;

static bool check_auth(const char *req) {
    if (g_cfg.web_pass[0] == '\0') return true;
    return (strstr(req, "Authorization: Basic ") != NULL) ||
           (strstr(req, g_cfg.web_pass) != NULL);
}

static void url_decode(char *dst, const char *src, size_t max_len) {
    size_t j = 0;
    for (size_t i = 0; src[i] && src[i] != '&' && src[i] != ' ' && j + 1 < max_len; i++) {
        if (src[i] == '%' && src[i + 1] && src[i + 2]) {
            char hex[3] = {src[i + 1], src[i + 2], 0};
            dst[j++] = (char)strtol(hex, NULL, 16);
            i += 2;
        } else if (src[i] == '+') {
            dst[j++] = ' ';
        } else {
            dst[j++] = src[i];
        }
    }
    dst[j] = '\0';
}

static bool parse_mac(const char *str, bd_addr_t out) {
    unsigned int b[6];
    if (sscanf(str, "%02x:%02x:%02x:%02x:%02x:%02x",
               &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6) return false;
    for (int i = 0; i < 6; i++) out[i] = (uint8_t)b[i];
    return true;
}

static err_t http_recv_cb(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, err_t err) {
    (void)arg;
    (void)err;
    if (!p) {
        tcp_close(tpcb);
        return ERR_OK;
    }

    char req[512] = {0};
    pbuf_copy_partial(p, req, sizeof(req) - 1, 0);
    tcp_recved(tpcb, p->tot_len);
    pbuf_free(p);

    if (!check_auth(req)) {
        const char *unauth =
            "HTTP/1.1 401 Unauthorized\r\n"
            "WWW-Authenticate: Basic realm=\"DolphinBar DIY\"\r\n"
            "Connection: close\r\n\r\n";
        tcp_write(tpcb, unauth, (u16_t)strlen(unauth), TCP_WRITE_FLAG_COPY);
        tcp_output(tpcb);
        tcp_close(tpcb);
        return ERR_OK;
    }

    if (strncmp(req, "GET /api/state", 14) == 0) {
        char json[1600];
        int cnt = 0;
        for (int i = 0; i < MAX_SLOTS; i++) {
            if (g_slots[i].connected) cnt++;
        }

        int n = snprintf(json, sizeof(json),
            "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n"
            "{\"count\":%d,\"mode\":%d,\"test\":%d,\"saved\":[",
            cnt, g_cfg.mode, g_test_mode);

        for (int i = 0; i < MAX_SLOTS; i++) {
            n += snprintf(json + n, sizeof(json) - n, "%s\"%s\"",
                          (i ? "," : ""), bd_addr_to_str(g_cfg.saved_macs[i]));
        }
        n += snprintf(json + n, sizeof(json) - n, "],\"slots\":[");

        for (int i = 0; i < MAX_SLOTS; i++) {
            wiimote_slot_t *s = &g_slots[i];
            n += snprintf(json + n, sizeof(json) - n,
                "%s{\"conn\":%d,\"bb\":%d,\"mac\":\"%s\",\"bat\":%u,\"btn\":\"0x%04X\","
                "\"acc\":[%u,%u,%u],"
                "\"ir\":[[%u,%u],[%u,%u],[%u,%u],[%u,%u]],"
                "\"nc\":%d,\"ncx\":%u,\"ncy\":%u,\"ncc\":%d,\"ncz\":%d,\"nca\":[%u,%u,%u],"
                "\"tr\":%u,\"br\":%u,\"tl\":%u,\"bl\":%u}",
                (i ? "," : ""), s->connected, s->is_balance_board, bd_addr_to_str(s->addr),
                s->battery, s->buttons,
                s->accel[0], s->accel[1], s->accel[2],
                s->ir_x[0], s->ir_y[0], s->ir_x[1], s->ir_y[1],
                s->ir_x[2], s->ir_y[2], s->ir_x[3], s->ir_y[3],
                s->has_nunchuk, s->nc_jx, s->nc_jy, s->nc_c, s->nc_z,
                s->nc_accel[0], s->nc_accel[1], s->nc_accel[2],
                s->bb_raw[0], s->bb_raw[1], s->bb_raw[2], s->bb_raw[3]);
        }
        snprintf(json + n, sizeof(json) - n, "]}");
        tcp_write(tpcb, json, (u16_t)strlen(json), TCP_WRITE_FLAG_COPY);
    } else if (strncmp(req, "POST /api/cmd?", 14) == 0) {
        char *q = req + 14;
        if (strncmp(q, "mode=", 5) == 0)             dbar_set_mode((dbar_mode_t)atoi(q + 5));
        else if (strncmp(q, "sync=", 5) == 0)        bt_wiimote_start_sync(atoi(q + 5) == 1);
        else if (strncmp(q, "test=toggle", 11) == 0) bt_wiimote_set_test_reporting(!g_test_mode);
        else if (strncmp(q, "disc=", 5) == 0)        bt_wiimote_disconnect_slot(atoi(q + 5));
        else if (strncmp(q, "rumble=", 7) == 0)      bt_wiimote_toggle_rumble(atoi(q + 7));
        else if (strncmp(q, "led=", 4) == 0)         bt_wiimote_flash_led(atoi(q + 4));
        else if (strncmp(q, "purge=1", 7) == 0)      bt_wiimote_purge_keys();
        else if (strncmp(q, "wifi=off", 8) == 0)     dbar_set_wifi(false);
        else if (strncmp(q, "force=", 6) == 0 || strncmp(q, "erase=", 6) == 0) {
            char mac_str[24];
            bd_addr_t target;
            url_decode(mac_str, q + 6, sizeof(mac_str));
            if (parse_mac(mac_str, target)) {
                if (q[0] == 'f') bt_wiimote_force_connect(target);
                else             bt_wiimote_erase_key(target);
            }
        } else if (strncmp(q, "cfg=1", 5) == 0) {
            char *p_ssid = strstr(q, "ssid=");
            char *p_wpa  = strstr(q, "wpa=");
            char *p_adm  = strstr(q, "adm=");
            char buf[32];
            if (p_ssid) { url_decode(buf, p_ssid + 5, sizeof(buf)); if (buf[0]) strncpy(g_cfg.wifi_ssid, buf, 31); }
            if (p_wpa)  { url_decode(buf, p_wpa  + 4, sizeof(buf)); if (strlen(buf) >= 8) strncpy(g_cfg.wifi_pass, buf, 31); }
            if (p_adm)  { url_decode(buf, p_adm  + 4, sizeof(buf)); if (buf[0]) strncpy(g_cfg.web_pass,  buf, 31); }
            dbar_save_config();
        }
        const char *ok = "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\nOK";
        tcp_write(tpcb, ok, (u16_t)strlen(ok), TCP_WRITE_FLAG_COPY);
    } else {
        char hdr[160];
        int hlen = snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: text/html; charset=utf-8\r\n"
            "Content-Encoding: gzip\r\n"
            "Content-Length: %u\r\n"
            "Connection: close\r\n\r\n", INDEX_HTML_GZ_LEN);
        tcp_write(tpcb, hdr, (u16_t)hlen, TCP_WRITE_FLAG_COPY | TCP_WRITE_FLAG_MORE);
        tcp_write(tpcb, INDEX_HTML_GZ, INDEX_HTML_GZ_LEN, 0);
    }

    tcp_output(tpcb);
    tcp_close(tpcb);
    return ERR_OK;
}

static err_t http_accept_cb(void *arg, struct tcp_pcb *newpcb, err_t err) {
    (void)arg;
    (void)err;
    tcp_recv(newpcb, http_recv_cb);
    return ERR_OK;
}

void web_server_init(void) {
    if (s_http_pcb) return;
    cyw43_arch_enable_ap_mode(g_cfg.wifi_ssid, g_cfg.wifi_pass, CYW43_AUTH_WPA2_AES_PSK);
    ip4_addr_t ip, mask;
    IP4_ADDR(&ip, 192, 168, 4, 1);
    IP4_ADDR(&mask, 255, 255, 255, 0);
    dhcp_server_init(&s_dhcp_server, &ip, &mask);

    s_http_pcb = tcp_new_ip_type(IPADDR_TYPE_ANY);
    tcp_bind(s_http_pcb, IP_ANY_TYPE, 80);
    s_http_pcb = tcp_listen_with_backlog(s_http_pcb, 4);
    tcp_accept(s_http_pcb, http_accept_cb);
}

void web_server_stop(void) {
    if (!s_http_pcb) return;
    tcp_close(s_http_pcb);
    s_http_pcb = NULL;
    dhcp_server_deinit(&s_dhcp_server);
    cyw43_arch_disable_ap_mode();
}
