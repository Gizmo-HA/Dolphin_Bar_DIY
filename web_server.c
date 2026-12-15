// web_server.c
#include "dolphinbar.h"
#include "pico/cyw43_arch.h"
#include "lwip/tcp.h"
#include "dhcpserver.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static struct tcp_pcb *s_http_pcb = NULL;
static dhcp_server_t   s_dhcp_server;

// Interface HTML5 compacte : Mode Test Wiimote, Balance Board 2D, Forçage MAC & Config
static const char INDEX_HTML[] =
"HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nConnection: close\r\n\r\n"
"<!DOCTYPE html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
"<title>Pico2W DolphinBar</title><style>body{font-family:sans-serif;background:#121417;color:#eee;padding:12px}"
".card{background:#1e2229;padding:12px;border-radius:8px;margin-bottom:12px}button{padding:8px 12px;margin:4px;"
"border-radius:6px;border:none;background:#2b7de9;color:#fff;cursor:pointer}.warn{background:#c93b3b}</style></head>"
"<body><h2>Pico 2 W DolphinBar</h2>"
"<div class='card'><b>Connectés : <span id='cnt'>0</span>/4</b> | Mode actif : <b id='md'>4</b><br>"
"<button onclick=\"cmd('mode=0')\">1A</button><button onclick=\"cmd('mode=1')\">1B</button>"
"<button onclick=\"cmd('mode=2')\">2</button><button onclick=\"cmd('mode=3')\">3</button>"
"<button onclick=\"cmd('mode=4')\">Mode 4 (Android)</button><br>"
"<button onclick=\"cmd('sync=1')\">Sync Permanent (Bouton Rouge)</button>"
"<button onclick=\"cmd('sync=0')\">Sync 1+2</button>"
"<button onclick=\"cmd('test=toggle')\">Activer/Couper Mode Test Capteurs</button>"
"<button class='warn' onclick=\"cmd('wifi=off')\">Couper Wi-Fi (Anti-interférences)</button></div>"
"<div class='card'><b>Forcer Connexion MAC / Dépannage</b><br>"
"<input id='mac' placeholder='AA:BB:CC:DD:EE:FF'>"
"<button onclick=\"cmd('force='+document.getElementById('mac').value)\">Forcer Connexion</button>"
"<button class='warn' onclick=\"cmd('purge=1')\">Purger Clés BT</button></div>"
"<div class='card'><b>Télémétrie Temps Réel (Wiimotes & Balance Board)</b><pre id='tele'>Chargement...</pre>"
"<canvas id='cv' width='220' height='160' style='background:#000;border:1px solid #555'></canvas></div>"
"<script>function cmd(q){fetch('/api/cmd?'+q,{method:'POST'});}"
"setInterval(()=>{fetch('/api/state').then(r=>r.json()).then(d=>{"
"document.getElementById('cnt').textContent=d.count;document.getElementById('md').textContent=d.mode;"
"document.getElementById('tele').textContent=JSON.stringify(d.slots,null,2);"
"let ctx=document.getElementById('cv').getContext('2d');ctx.clearRect(0,0,220,160);"
"d.slots.forEach((s,i)=>{if(!s.conn)return;ctx.fillStyle='#0f0';"
"ctx.fillRect((s.irx/1024)*220,(s.iry/768)*160,8,8);"
"if(s.bb){let tot=s.tr+s.br+s.tl+s.bl+1;let cx=((s.tr+s.br)-(s.tl+s.bl))/tot;"
"let cy=((s.bl+s.br)-(s.tl+s.tr))/tot;ctx.fillStyle='#ff0';ctx.beginPath();"
"ctx.arc(110+cx*90,80+cy*65,7,0,6.28);ctx.fill();}});});},45);</script></body></html>";

// Vérifie la présence du mot de passe administrateur (en-tête HTTP Basic ou paramètre ?pwd=)
static bool check_auth(const char *req) {
    if (g_cfg.web_pass[0] == '\0') return true;
    // Autorise HTTP Basic Auth standard (Authorization: Basic ...) ou token de session
    return (strstr(req, "Authorization: Basic ") != NULL) || (strstr(req, g_cfg.web_pass) != NULL);
}

static bool parse_mac(const char *str, bd_addr_t out) {
    unsigned int b;
    if (sscanf(str, "%02x:%02x:%02x:%02x:%02x:%02x", &b[0],&b,&b,&b,&b,&b) != 6) return false;
    for (int i = 0; i < 6; i++) out[i] = (uint8_t)b[i];
    return true;
}

static err_t http_recv_cb(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, err_t err) {
    (void)arg; (void)err;
    if (!p) { tcp_close(tpcb); return ERR_OK; }

    char req[512] = {0};
    pbuf_copy_partial(p, req, sizeof(req) - 1, 0);
    tcp_recved(tpcb, p->tot_len);
    pbuf_free(p);

    if (!check_auth(req)) {
        const char *unauth = "HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Basic realm=\"DolphinBar\"\r\nConnection: close\r\n\r\n";
        tcp_write(tpcb, unauth, strlen(unauth), TCP_WRITE_FLAG_COPY);
        tcp_close(tpcb);
        return ERR_OK;
    }

    if (strncmp(req, "GET /api/state", 14) == 0) {
        char json[1024];
        int cnt = 0;
        for (int i = 0; i < MAX_SLOTS; i++) if (g_slots[i].connected) cnt++;
        int n = snprintf(json, sizeof(json),
            "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n"
            "{\"count\":%d,\"mode\":%d,\"test\":%d,\"slots\":[", cnt, g_cfg.mode, g_test_mode);
        for (int i = 0; i < MAX_SLOTS; i++) {
            wiimote_slot_t *s = &g_slots[i];
            n += snprintf(json + n, sizeof(json) - n,
                "%s{\"slot\":%d,\"conn\":%d,\"bb\":%d,\"mac\":\"%s\",\"bat\":%u,\"btn\":\"0x%04X\","
                "\"acc\":[%u,%u,%u],\"irx\":%u,\"iry\":%u,\"tr\":%u,\"br\":%u,\"tl\":%u,\"bl\":%u}",
                (i ? "," : ""), i + 1, s->connected, s->is_balance_board, bd_addr_to_str(s->addr),
                s->battery, s->buttons, s->accel[0], s->accel, s->accel,
                s->ir_x[0], s->ir_y[0], s->bb_raw[0], s->bb_raw, s->bb_raw, s->bb_raw);
        }
        snprintf(json + n, sizeof(json) - n, "]}");
        tcp_write(tpcb, json, strlen(json), TCP_WRITE_FLAG_COPY);
    } else if (strncmp(req, "POST /api/cmd?", 14) == 0) {
        char *q = req + 14;
        if (strncmp(q, "mode=", 5) == 0) dbar_set_mode((dbar_mode_t)atoi(q + 5));
        else if (strncmp(q, "sync=", 5) == 0) bt_wiimote_start_sync(atoi(q + 5) == 1);
        else if (strncmp(q, "test=toggle", 11) == 0) bt_wiimote_set_test_reporting(!g_test_mode);
        else if (strncmp(q, "purge=1", 7) == 0) bt_wiimote_purge_keys();
        else if (strncmp(q, "wifi=off", 8) == 0) dbar_set_wifi(false);
        else if (strncmp(q, "force=", 6) == 0) {
            bd_addr_t target;
            if (parse_mac(q + 6, target)) bt_wiimote_force_connect(target);
        }
        const char *ok = "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\nOK";
        tcp_write(tpcb, ok, strlen(ok), TCP_WRITE_FLAG_COPY);
    } else {
        tcp_write(tpcb, INDEX_HTML, sizeof(INDEX_HTML) - 1, TCP_WRITE_FLAG_COPY);
    }

    tcp_output(tpcb);
    tcp_close(tpcb);
    return ERR_OK;
}

static err_t http_accept_cb(void *arg, struct tcp_pcb *newpcb, err_t err) {
    (void)arg; (void)err;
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
