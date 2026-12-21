/*
 * SoftAP transfer — docs §6 M6 device side.
 * SSID EReader-DBG, http://192.168.7.1/, static page (web/index.html, gzipped and embedded at build) + /api/ routes.
 */
#include "transfer.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cJSON.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/ip4_addr.h"
#include "lwip/sockets.h"
#include "dhcpserver/dhcpserver.h"
#include "storage.h"

#include "captive.h"

static const char *TAG = "transfer";

/* web/index.html, gzipped at build time (see CMakeLists.txt). */
extern const uint8_t index_gz_start[] asm("_binary_index_html_gz_start");
extern const uint8_t index_gz_end[] asm("_binary_index_html_gz_end");

static httpd_handle_t s_httpd;
static transfer_config_t s_cfg;
static bool s_wifi_ready;
/* Per SoftAP session: create in wifi_softap_start(), destroy in transfer_stop()
 * *before* esp_wifi_deinit(). Destroying after deinit leaves if_driver/handlers
 * inconsistent so the next "传书" entry in the same boot fails. */
static esp_netif_t *s_ap_netif;
static bool s_wifi_inited;
static char s_ssid[32];
static char s_password[17];
static SemaphoreHandle_t s_lock;
static int s_sta_count;
static int64_t s_last_activity_ms;
static bool s_wifi_events_registered;

/* Captive portal (see captive.h): DNS task answering every name with the AP address,
 * and the phones that pressed "去浏览器传书" (their probes then read "online"). */
static TaskHandle_t s_dns_task;
static int s_dns_sock = -1;
static volatile bool s_dns_run;
static SemaphoreHandle_t s_dns_exited;
static captive_clients_t s_portal_released;
static portMUX_TYPE s_portal_mux = portMUX_INITIALIZER_UNLOCKED;

static int64_t transfer_now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void transfer_touch_activity(void)
{
    s_last_activity_ms = transfer_now_ms();
}

static void notify_sta_change(void)
{
    if (s_cfg.on_sta_change) {
        s_cfg.on_sta_change(s_sta_count, s_cfg.user);
    }
}

/* Drop half-open sockets after phone leaves SoftAP so httpd does not wedge. */
static void close_httpd_client_sessions(void)
{
    if (!s_httpd) {
        return;
    }
    int fds[8];
    size_t fd_count = sizeof(fds) / sizeof(fds[0]);
    if (httpd_get_client_list(s_httpd, &fd_count, fds) != ESP_OK) {
        return;
    }
    for (size_t i = 0; i < fd_count; i++) {
        (void)httpd_sess_trigger_close(s_httpd, fds[i]);
    }
    if (fd_count > 0) {
        ESP_LOGI(TAG, "closed %u httpd session(s) after STA leave", (unsigned)fd_count);
    }
}

static void on_wifi_event(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    (void)arg;
    (void)event_base;
    if (event_id == WIFI_EVENT_AP_STACONNECTED) {
        wifi_event_ap_staconnected_t *e = event_data;
        s_sta_count++;
        transfer_touch_activity();
        ESP_LOGI(TAG, "STA join aid=%u count=%d", (unsigned)e->aid, s_sta_count);
        notify_sta_change();
    } else if (event_id == WIFI_EVENT_AP_STADISCONNECTED) {
        wifi_event_ap_stadisconnected_t *e = event_data;
        if (s_sta_count > 0) {
            s_sta_count--;
        }
        transfer_touch_activity();
        ESP_LOGI(TAG, "STA leave aid=%u count=%d", (unsigned)e->aid, s_sta_count);
        if (s_sta_count == 0) {
            /* Nobody left: a phone that joins again gets the sign-in window again. */
            portENTER_CRITICAL(&s_portal_mux);
            captive_clients_clear(&s_portal_released);
            portEXIT_CRITICAL(&s_portal_mux);
        }
        /* Phone gone → TCP sessions are dead; purge so new joins can open :80. */
        close_httpd_client_sessions();
        notify_sta_change();
    }
}

/* ---- SoftAP ---- */

static esp_err_t softap_set_ip(esp_netif_t *ap_netif)
{
    ESP_RETURN_ON_ERROR(esp_netif_dhcps_stop(ap_netif), TAG, "dhcps stop");

    esp_netif_ip_info_t ip_info;
    memset(&ip_info, 0, sizeof(ip_info));
    IP4_ADDR(&ip_info.ip, 192, 168, 7, 1);
    IP4_ADDR(&ip_info.gw, 192, 168, 7, 1);
    IP4_ADDR(&ip_info.netmask, 255, 255, 255, 0);
    ESP_RETURN_ON_ERROR(esp_netif_set_ip_info(ap_netif, &ip_info), TAG, "set ip");

    /* Force DHCP lease pool onto 192.168.7.x (default SoftAP pool is 192.168.4.x). */
    dhcps_lease_t lease = {
        .enable = true,
    };
    IP4_ADDR(&lease.start_ip, 192, 168, 7, 2);
    IP4_ADDR(&lease.end_ip, 192, 168, 7, 20);
    ESP_RETURN_ON_ERROR(esp_netif_dhcps_option(ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_REQUESTED_IP_ADDRESS,
                                               &lease, sizeof(lease)),
                        TAG, "dhcp lease pool");

    /* Advertise AP IP as DNS (answered by dns_task, every name -> 192.168.7.1) and the
     * captive-portal URI (DHCP option 114). Option 114 is meant to name an HTTPS
     * JSON API (RFC 8910 / 8908), which a reader without a certificate cannot serve,
     * so iOS and recent Android ignore it and find the portal with their HTTP probes
     * (see handle_captive); a client that does open it as a page lands on /portal. */
    uint8_t offer_dns = 1;
    ESP_RETURN_ON_ERROR(esp_netif_dhcps_option(ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER,
                                               &offer_dns, sizeof(offer_dns)),
                        TAG, "dhcp dns offer");
    esp_netif_dns_info_t dns = {0};
    dns.ip.u_addr.ip4.addr = ip_info.ip.addr;
    dns.ip.type = ESP_IPADDR_TYPE_V4;
    ESP_RETURN_ON_ERROR(esp_netif_set_dns_info(ap_netif, ESP_NETIF_DNS_MAIN, &dns), TAG, "ap dns");

    static char captive_uri[] = "http://" TRANSFER_AP_IP "/portal";
    esp_err_t cap_err = esp_netif_dhcps_option(ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI,
                                               captive_uri, strlen(captive_uri));
    if (cap_err != ESP_OK) {
        ESP_LOGW(TAG, "captiveportal URI opt skipped: %s", esp_err_to_name(cap_err));
    }

    ESP_RETURN_ON_ERROR(esp_netif_dhcps_start(ap_netif), TAG, "dhcps start");
    ESP_LOGI(TAG, "DHCP pool 192.168.7.2-20 gw/dns=192.168.7.1 captive=%s", captive_uri);
    return ESP_OK;
}

static esp_err_t wifi_softap_start(void)
{
    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "esp_netif_init: %s", esp_err_to_name(err));
        return err;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "esp_event_loop_create_default: %s", esp_err_to_name(err));
        return err;
    }
    if (!s_ap_netif) {
        s_ap_netif = esp_netif_create_default_wifi_ap();
    }
    esp_netif_t *ap_netif = s_ap_netif;
    if (!ap_netif) {
        ESP_LOGE(TAG, "esp_netif_create_default_wifi_ap failed");
        return ESP_FAIL;
    }

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init: %s", esp_err_to_name(err));
        return err;
    }
    s_wifi_inited = true;
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "wifi storage");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_AP), TAG, "wifi mode");

    strncpy(s_ssid, TRANSFER_AP_SSID, sizeof(s_ssid) - 1);
    s_ssid[sizeof(s_ssid) - 1] = '\0';
    strncpy(s_password, TRANSFER_AP_PASSWORD, sizeof(s_password) - 1);
    s_password[sizeof(s_password) - 1] = '\0';

    wifi_config_t ap = {0};
    strncpy((char *)ap.ap.ssid, s_ssid, sizeof(ap.ap.ssid));
    ap.ap.ssid_len = (uint8_t)strlen(s_ssid);
    strncpy((char *)ap.ap.password, s_password, sizeof(ap.ap.password));
    ap.ap.channel = 6;
    ap.ap.max_connection = 4;
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap.ap.pmf_cfg.required = false;

    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &ap), TAG, "ap config");

    if (!s_wifi_events_registered) {
        ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_AP_STACONNECTED,
                                                       &on_wifi_event, NULL),
                            TAG, "sta conn");
        ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_AP_STADISCONNECTED,
                                                       &on_wifi_event, NULL),
                            TAG, "sta disc");
        s_wifi_events_registered = true;
    }

    err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_start: %s", esp_err_to_name(err));
        return err;
    }
    err = softap_set_ip(ap_netif);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "softap_set_ip: %s", esp_err_to_name(err));
        return err;
    }
    s_wifi_ready = true;
    s_sta_count = 0;
    transfer_touch_activity();
    ESP_LOGI(TAG, "SoftAP SSID=%s password=%s URL=http://%s/", s_ssid, s_password, TRANSFER_AP_IP);
    return ESP_OK;
}

/* ---- Captive portal DNS ---- */

/* Answers every DNS question with the AP address (captive_dns_reply), so the
 * phones' connectivity probes reach handle_captive. One task, one UDP socket; it
 * polls s_dns_run every 250 ms so dns_stop() can end it without closing the
 * socket under it. */
static void dns_task(void *arg)
{
    const int sock = (int)(intptr_t)arg;
    uint8_t req[CAPTIVE_DNS_MAX];
    uint8_t resp[CAPTIVE_DNS_MAX];
    static const uint8_t ip[4] = {192, 168, 7, 1}; /* TRANSFER_AP_IP, as softap_set_ip */
    unsigned answered = 0;
    while (s_dns_run && s_dns_sock == sock) {
        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);
        int n = recvfrom(sock, req, sizeof(req), 0, (struct sockaddr *)&from, &from_len);
        if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
            vTaskDelay(pdMS_TO_TICKS(100)); /* real error: do not spin */
        }
        if (n <= 0) {
            continue; /* timeout: check s_dns_run */
        }
        size_t len = captive_dns_reply(req, (size_t)n, resp, sizeof(resp), ip);
        if (len > 0) {
            (void)sendto(sock, resp, len, 0, (struct sockaddr *)&from, from_len);
            answered++;
        }
    }
    ESP_LOGI(TAG, "DNS stopped after %u answers", answered);
    xSemaphoreGive(s_dns_exited);
    vTaskDelete(NULL);
}

/* Failure is logged and ignored: 传书 still works by typing the address. */
static void dns_start(void)
{
    if (s_dns_task) {
        return;
    }
    if (!s_dns_exited) {
        s_dns_exited = xSemaphoreCreateBinary();
        if (!s_dns_exited) {
            ESP_LOGW(TAG, "DNS: no memory for semaphore");
            return;
        }
    }
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGW(TAG, "DNS: socket failed (%d)", errno);
        return;
    }
    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port = htons(53),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    struct timeval tv = {.tv_sec = 0, .tv_usec = 250 * 1000};
    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) != 0) {
        ESP_LOGW(TAG, "DNS: bind :53 failed (%d)", errno);
        close(sock);
        return;
    }
    s_dns_sock = sock;
    s_dns_run = true;
    (void)xSemaphoreTake(s_dns_exited, 0); /* clear a stale give */
    if (xTaskCreate(dns_task, "captive_dns", 4096, (void *)(intptr_t)sock, 5, &s_dns_task) != pdPASS) {
        ESP_LOGW(TAG, "DNS: task create failed");
        s_dns_run = false;
        s_dns_task = NULL;
        close(sock);
        s_dns_sock = -1;
        return;
    }
    ESP_LOGI(TAG, "DNS :53 answers every name with %s (captive portal)", TRANSFER_AP_IP);
}

static void dns_stop(void)
{
    if (!s_dns_task) {
        return;
    }
    s_dns_run = false;
    /* recvfrom wakes within 250 ms; allow for a busy CPU. */
    if (xSemaphoreTake(s_dns_exited, pdMS_TO_TICKS(2000)) != pdTRUE) {
        /* Should not happen. Leave the socket open rather than close it under a task
         * that may still be in recvfrom (not safe in lwIP); with s_dns_sock changed the
         * task exits on its next wake-up, even if DNS is started again meanwhile. */
        ESP_LOGW(TAG, "DNS task did not stop in time");
        s_dns_task = NULL;
        s_dns_sock = -1;
        return;
    }
    s_dns_task = NULL;
    close(s_dns_sock);
    s_dns_sock = -1;
}

/* ---- JSON helpers ---- */

static esp_err_t send_json(httpd_req_t *req, int status, cJSON *obj)
{
    char *printed = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    if (!printed) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "json");
        return ESP_FAIL;
    }
    char status_str[8];
    snprintf(status_str, sizeof(status_str), "%d", status);
    httpd_resp_set_status(req, status_str);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_send(req, printed, HTTPD_RESP_USE_STRLEN);
    free(printed);
    return err;
}

static esp_err_t send_err(httpd_req_t *req, int status, const char *code, const char *message)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "error", code);
    if (message) {
        cJSON_AddStringToObject(o, "message", message);
    }
    return send_json(req, status, o);
}

/* Cap recv timeouts so a stalled SoftAP client cannot hang the httpd task forever. */
#define TRANSFER_RECV_TIMEOUT_MAX 3

static esp_err_t read_body_json(httpd_req_t *req, cJSON **out)
{
    *out = NULL;
    if (req->content_len <= 0 || req->content_len > 4096) {
        return ESP_ERR_INVALID_SIZE;
    }
    char *buf = calloc(1, (size_t)req->content_len + 1);
    if (!buf) {
        return ESP_ERR_NO_MEM;
    }
    size_t got = 0;
    int timeouts = 0;
    while (got < (size_t)req->content_len) {
        int r = httpd_req_recv(req, buf + got, (size_t)req->content_len - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++timeouts > TRANSFER_RECV_TIMEOUT_MAX) {
                ESP_LOGW(TAG, "body json recv timeout got=%u want=%d", (unsigned)got,
                         (int)req->content_len);
                free(buf);
                return ESP_ERR_TIMEOUT;
            }
            continue;
        }
        if (r <= 0) {
            free(buf);
            return ESP_FAIL;
        }
        timeouts = 0;
        got += (size_t)r;
    }
    *out = cJSON_Parse(buf);
    free(buf);
    return *out ? ESP_OK : ESP_ERR_INVALID_ARG;
}

static esp_err_t read_body_raw(httpd_req_t *req, uint8_t **out, size_t *len)
{
    *out = NULL;
    *len = 0;
    if (req->content_len <= 0 || req->content_len > 64 * 1024) {
        return ESP_ERR_INVALID_SIZE;
    }
    uint8_t *buf = malloc((size_t)req->content_len);
    if (!buf) {
        return ESP_ERR_NO_MEM;
    }
    size_t got = 0;
    int timeouts = 0;
    while (got < (size_t)req->content_len) {
        int r = httpd_req_recv(req, (char *)buf + got, (size_t)req->content_len - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++timeouts > TRANSFER_RECV_TIMEOUT_MAX) {
                ESP_LOGW(TAG, "body raw recv timeout got=%u want=%d", (unsigned)got,
                         (int)req->content_len);
                free(buf);
                return ESP_ERR_TIMEOUT;
            }
            continue;
        }
        if (r <= 0) {
            free(buf);
            return ESP_FAIL;
        }
        timeouts = 0;
        got += (size_t)r;
    }
    *out = buf;
    *len = got;
    return ESP_OK;
}

/*
 * Parse /api/books/<id>[/<action>]
 * Returns false if shape wrong. action may be empty for DELETE /api/books/<id>.
 */
static bool parse_book_path(const char *uri, char *id, size_t id_len, char *action, size_t action_len)
{
    id[0] = '\0';
    action[0] = '\0';
    const char *prefix = "/api/books/";
    if (strncmp(uri, prefix, strlen(prefix)) != 0) {
        return false;
    }
    const char *p = uri + strlen(prefix);
    size_t i = 0;
    while (*p && *p != '/' && *p != '?' && i + 1 < id_len) {
        id[i++] = *p++;
    }
    id[i] = '\0';
    if (!storage_valid_id(id)) {
        return false;
    }
    if (*p == '/') {
        p++;
        size_t j = 0;
        while (*p && *p != '?' && j + 1 < action_len) {
            action[j++] = *p++;
        }
        action[j] = '\0';
    }
    return true;
}

static uint32_t parse_hex_u32(const char *s, bool *ok)
{
    if (!s || !s[0]) {
        *ok = false;
        return 0;
    }
    char *end = NULL;
    unsigned long v = strtoul(s, &end, 16);
    *ok = (end && *end == '\0');
    return (uint32_t)v;
}

/* ---- Static page (embedded, gzip) ---- */

/* Older firmware seeded an uncompressed copy of the page into LittleFS /www. The page
 * is always served from the firmware embed now, so drop those copies. */
static void remove_stale_index_copies(void)
{
    static const char *const names[] = {"index.html", "index.html.gz"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        char path[72];
        snprintf(path, sizeof(path), "%s/%s", storage_web_dir(), names[i]);
        struct stat st;
        if (stat(path, &st) == 0) {
            ESP_LOGI(TAG, "removing stale %s (%ld bytes); page is served from firmware",
                     path, (long)st.st_size);
            unlink(path);
        }
    }
}

/* Quoted ETag for the embedded page (FNV-1a of the gzip bytes, computed once), so a
 * phone that opened the page before gets a 304 and a firmware update gets a new tag. */
static const char *index_etag(void)
{
    static char etag[16];
    if (!etag[0]) {
        uint32_t h = 2166136261u;
        for (const uint8_t *p = index_gz_start; p < index_gz_end; p++) {
            h ^= *p;
            h *= 16777619u;
        }
        snprintf(etag, sizeof(etag), "\"%08lx\"", (unsigned long)h);
    }
    return etag;
}

static esp_err_t send_embedded_index(httpd_req_t *req)
{
    const size_t len = (size_t)(index_gz_end - index_gz_start);
    const char *etag = index_etag();
    /* no-cache = the browser may keep it but must revalidate, which costs one 304. */
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    httpd_resp_set_hdr(req, "ETag", etag);

    char inm[64] = {0};
    if (httpd_req_get_hdr_value_str(req, "If-None-Match", inm, sizeof(inm)) == ESP_OK &&
        strstr(inm, etag)) {
        ESP_LOGI(TAG, "GET %s -> 304 (etag %s)", req->uri, etag);
        httpd_resp_set_status(req, "304 Not Modified");
        return httpd_resp_send(req, NULL, 0);
    }

    char accept[64] = {0};
    if (httpd_req_get_hdr_value_str(req, "Accept-Encoding", accept, sizeof(accept)) != ESP_OK ||
        !strstr(accept, "gzip")) {
        /* Every phone browser sends gzip; the page only exists compressed. */
        ESP_LOGW(TAG, "GET %s without Accept-Encoding: gzip; sending gzip anyway", req->uri);
    }
    ESP_LOGI(TAG, "GET %s -> embed index.html.gz (%u bytes)", req->uri, (unsigned)len);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    return httpd_resp_send(req, (const char *)index_gz_start, len);
}

static const char *mime_for(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot) {
        return "application/octet-stream";
    }
    if (!strcmp(dot, ".html") || !strcmp(dot, ".htm")) {
        return "text/html; charset=utf-8";
    }
    if (!strcmp(dot, ".js")) {
        return "application/javascript; charset=utf-8";
    }
    if (!strcmp(dot, ".css")) {
        return "text/css; charset=utf-8";
    }
    if (!strcmp(dot, ".json")) {
        return "application/json";
    }
    if (!strcmp(dot, ".png")) {
        return "image/png";
    }
    if (!strcmp(dot, ".svg")) {
        return "image/svg+xml";
    }
    if (!strcmp(dot, ".gz")) {
        return "application/gzip";
    }
    return "application/octet-stream";
}

/* ---- Captive portal (HTTP side) ----
 *
 * The DNS task sends every name to the reader, so the phone's "am I online?" probe
 * arrives here with a foreign Host header. Answering it with a redirect makes the
 * system open its sign-in window on /portal. That window cannot pick files on
 * Android (CaptivePortalLogin has no file chooser) and is a cut-down browser on
 * iOS / macOS, so /portal explains how to continue in the real browser. Its button
 * (/portal/done) marks the phone as released: its probes then read "online", so
 * iOS shows 完成 and keeps the Wi-Fi instead of dropping it when the window is
 * closed, and Android closes the window by itself. Windows and Firefox open their
 * probe redirect in the real browser, so they go straight to the 传书 page.
 */

static const char k_portal_html[] =
    "<!doctype html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>EReader 传书</title><style>"
    "body{font:17px/1.6 -apple-system,system-ui,sans-serif;margin:0 auto;padding:20px;"
    "max-width:460px;color:#111;background:#fff}"
    "h1{font-size:22px;margin:4px 0 10px}"
    ".url{font-size:30px;font-weight:700;text-align:center;padding:10px;margin:14px 0;"
    "border:2px solid #111;border-radius:10px;-webkit-user-select:all;user-select:all}"
    "ol{padding-left:22px;margin:8px 0}"
    ".btn{display:block;text-align:center;background:#111;color:#fff;padding:14px;"
    "border-radius:10px;text-decoration:none;font-size:18px;margin:18px 0 14px}"
    ".small{font-size:14px;color:#555}.small a{color:#555}"
    "</style></head><body>"
    "<h1>已连上阅读器</h1>"
    "<p>这个自动弹出的小窗口通常选不了文件，传书请到浏览器（Safari、Chrome 等）里打开：</p>"
    "<div class=\"url\">" TRANSFER_AP_IP "</div>"
    "<ol><li>点下面的按钮</li>"
    "<li>小窗口自己关掉，或右上角变成「完成」时点「完成」</li>"
    "<li>打开浏览器，在地址栏输入上面的地址</li></ol>"
    "<a class=\"btn\" href=\"/portal/done\">好，去浏览器传书</a>"
    "<p class=\"small\">传书期间请一直连着 " TRANSFER_AP_SSID "。"
    "也可以<a href=\"/\">在这个小窗口里打开传书页</a>试试，选不了文件就按上面的步骤来。</p>"
    "</body></html>";

static const char k_portal_done_html[] =
    "<!doctype html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>EReader 传书</title><style>"
    "body{font:17px/1.6 -apple-system,system-ui,sans-serif;margin:0 auto;padding:20px;"
    "max-width:460px;color:#111;background:#fff}"
    "h1{font-size:22px;margin:4px 0 10px}"
    ".url{font-size:30px;font-weight:700;text-align:center;padding:10px;margin:14px 0;"
    "border:2px solid #111;border-radius:10px;-webkit-user-select:all;user-select:all}"
    ".small{font-size:14px;color:#555}"
    "</style></head><body>"
    "<h1>好了</h1>"
    "<p>关掉这个小窗口（iPhone 点右上角「完成」），然后打开浏览器，输入：</p>"
    "<div class=\"url\">" TRANSFER_AP_IP "</div>"
    "<p class=\"small\">连着阅读器时手机上不了网，退出传书后就恢复。</p>"
    "</body></html>";

/* What Apple's probe expects from captive.apple.com/hotspot-detect.html online. */
static const char k_apple_success[] =
    "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>";

/* Path part of the URI (before '?') equals @p path. */
static bool uri_path_is(const char *uri, const char *path)
{
    size_t n = strcspn(uri, "?#");
    return n == strlen(path) && strncmp(uri, path, n) == 0;
}

/* Client IPv4 in network byte order, 0 if unknown. httpd listens on an IPv6 socket
 * when lwIP has IPv6, so an IPv4 phone shows up as ::ffff:a.b.c.d. */
static uint32_t req_client_ipv4(httpd_req_t *req)
{
    int fd = httpd_req_to_sockfd(req);
    struct sockaddr_storage ss;
    socklen_t len = sizeof(ss);
    if (fd < 0 || getpeername(fd, (struct sockaddr *)&ss, &len) != 0) {
        return 0;
    }
    if (ss.ss_family == AF_INET) {
        return ((struct sockaddr_in *)&ss)->sin_addr.s_addr;
    }
#if CONFIG_LWIP_IPV6
    if (ss.ss_family == AF_INET6) {
        const uint8_t *b = ((struct sockaddr_in6 *)&ss)->sin6_addr.s6_addr;
        static const uint8_t mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
        if (memcmp(b, mapped, sizeof(mapped)) == 0) {
            uint32_t v4;
            memcpy(&v4, b + 12, 4);
            return v4;
        }
    }
#endif
    return 0;
}

static bool portal_is_released(uint32_t ip)
{
    portENTER_CRITICAL(&s_portal_mux);
    bool r = captive_clients_has(&s_portal_released, ip);
    portEXIT_CRITICAL(&s_portal_mux);
    return r;
}

static esp_err_t send_html_nostore(httpd_req_t *req, const char *html)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, html, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t send_redirect(httpd_req_t *req, const char *location)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", location);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_sendstr(req, "<a href=\"http://" TRANSFER_AP_IP "/\">EReader 传书</a>");
}

/* A request for a name other than the reader's address (only possible through the
 * captive DNS). Returns true and sets *out when it was answered here. Does not count
 * as activity: phones keep probing, which must not hold off the idle auto-close. */
static bool handle_captive(httpd_req_t *req, esp_err_t *out)
{
    char host[96];
    const char *h = NULL;
    size_t host_len = httpd_req_get_hdr_value_len(req, "Host");
    if (host_len >= sizeof(host)) {
        h = "too-long.invalid";
    } else if (host_len > 0 &&
               httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) == ESP_OK) {
        h = host;
    }
    const captive_kind_t kind = captive_classify(h, req->uri, TRANSFER_AP_IP);
    if (kind == CAPTIVE_OURS) {
        return false;
    }
    const bool released = portal_is_released(req_client_ipv4(req));
    if (kind == CAPTIVE_PROBE_APPLE && released) {
        ESP_LOGD(TAG, "captive: %s%s -> Success", h, req->uri);
        *out = send_html_nostore(req, k_apple_success);
    } else if (kind == CAPTIVE_PROBE_ANDROID && released) {
        ESP_LOGD(TAG, "captive: %s%s -> 204", h, req->uri);
        httpd_resp_set_status(req, "204 No Content");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        *out = httpd_resp_send(req, NULL, 0);
    } else if (kind == CAPTIVE_PROBE_APPLE || kind == CAPTIVE_PROBE_ANDROID) {
        ESP_LOGI(TAG, "captive: %s%s -> /portal", h, req->uri);
        *out = send_redirect(req, "http://" TRANSFER_AP_IP "/portal");
    } else {
        /* Windows / Firefox open this in the real browser; any other name was typed
         * or clicked in one. */
        ESP_LOGI(TAG, "captive: %s%s -> /", h, req->uri);
        *out = send_redirect(req, "http://" TRANSFER_AP_IP "/");
    }
    return true;
}

static esp_err_t handle_static(httpd_req_t *req)
{
    esp_err_t captive_err;
    if (handle_captive(req, &captive_err)) {
        return captive_err;
    }
    transfer_touch_activity();
    const char *uri = req->uri;
    ESP_LOGI(TAG, "HTTP method=%d %s", (int)req->method, uri);
    if (uri_path_is(uri, "/portal")) {
        return send_html_nostore(req, k_portal_html);
    }
    if (uri_path_is(uri, "/portal/done")) {
        uint32_t ip = req_client_ipv4(req);
        portENTER_CRITICAL(&s_portal_mux);
        captive_clients_add(&s_portal_released, ip);
        portEXIT_CRITICAL(&s_portal_mux);
        ESP_LOGI(TAG, "captive: released " IPSTR, IP2STR((esp_ip4_addr_t *)&ip));
        return send_html_nostore(req, k_portal_done_html);
    }
    const bool want_index = (!strcmp(uri, "/") || !strcmp(uri, "/index.html"));
    char rel[96];
    if (want_index) {
        strncpy(rel, "index.html", sizeof(rel) - 1);
    } else if (uri[0] == '/') {
        strncpy(rel, uri + 1, sizeof(rel) - 1);
    } else {
        return send_err(req, 404, "not_found", uri);
    }
    rel[sizeof(rel) - 1] = '\0';
    /* no path escape */
    if (strstr(rel, "..")) {
        return send_err(req, 400, "bad_path", NULL);
    }

    /* Always serve the firmware embed for the 传书 SPA, so an app-only flash
     * updates the page together with the API it talks to. */
    if (want_index) {
        return send_embedded_index(req);
    }

    char path[128];
    snprintf(path, sizeof(path), "%s/%s", storage_web_dir(), rel);

    /* Prefer .gz if present and client accepts */
    char gzpath[136];
    snprintf(gzpath, sizeof(gzpath), "%s.gz", path);
    bool use_gz = false;
    char accept[64] = {0};
    httpd_req_get_hdr_value_str(req, "Accept-Encoding", accept, sizeof(accept));
    struct stat st;
    if (strstr(accept, "gzip") && stat(gzpath, &st) == 0) {
        use_gz = true;
        strncpy(path, gzpath, sizeof(path) - 1);
    } else if (stat(path, &st) != 0) {
        if (want_index) {
            return send_embedded_index(req);
        }
        ESP_LOGW(TAG, "static miss %s", path);
        return send_err(req, 404, "not_found", rel);
    }

    FILE *f = fopen(path, "rb");
    if (!f) {
        if (want_index) {
            return send_embedded_index(req);
        }
        return send_err(req, 404, "not_found", rel);
    }
    ESP_LOGI(TAG, "GET %s -> %s (%ld bytes%s)", uri, path, (long)st.st_size, use_gz ? ", gzip" : "");
    httpd_resp_set_type(req, mime_for(rel));
    if (use_gz) {
        httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    }
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");

    char buf[1024];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (httpd_resp_send_chunk(req, buf, n) != ESP_OK) {
            fclose(f);
            httpd_resp_sendstr_chunk(req, NULL);
            ESP_LOGW(TAG, "chunk send failed for %s", uri);
            return ESP_FAIL;
        }
    }
    fclose(f);
    return httpd_resp_send_chunk(req, NULL, 0);
}

/* ---- /api/ routes ---- */

static esp_err_t handle_info(httpd_req_t *req)
{
    transfer_touch_activity();
    storage_status_t st;
    storage_get_status(&st);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "protocol_version", TRANSFER_PROTOCOL_VERSION);
    cJSON_AddStringToObject(o, "firmware_version", TRANSFER_FIRMWARE_VERSION);
    cJSON_AddStringToObject(o, "device", "ereader");
    cJSON_AddStringToObject(o, "ssid", s_ssid);
    cJSON_AddStringToObject(o, "ip", TRANSFER_AP_IP);
    cJSON_AddStringToObject(o, "storage", st.backend);
    cJSON_AddBoolToObject(o, "sd_mounted", st.sd_mounted);
    cJSON_AddNumberToObject(o, "free_bytes", (double)st.free_bytes);
    cJSON_AddNumberToObject(o, "total_bytes", (double)st.total_bytes);
    cJSON_AddStringToObject(o, "books_dir", st.books_dir);
    cJSON_AddStringToObject(o, "web_source", "web/index.html");
    return send_json(req, 200, o);
}

static esp_err_t handle_books_list(httpd_req_t *req)
{
    transfer_touch_activity();
    /* Every book, in shelf order (most recently read first). The id list is on the
     * heap; details are read one book at a time, so the httpd stack stays small. */
    storage_shelf_entry_t *shelf = NULL;
    size_t count = 0;
    esp_err_t serr = storage_scan_shelf(&shelf, &count);
    if (serr == ESP_ERR_NO_MEM && !shelf) {
        return send_err(req, 500, "no_mem", NULL);
    }
    cJSON *arr = cJSON_CreateArray();
    if (!arr) {
        free(shelf);
        return send_err(req, 500, "no_mem", NULL);
    }
    storage_book_info_t info;
    for (size_t i = 0; i < count; i++) {
        if (storage_book_info(shelf[i].id, &info) != ESP_OK) {
            continue;
        }
        cJSON *b = cJSON_CreateObject();
        if (!b) {
            continue;
        }
        cJSON_AddStringToObject(b, "id", info.id);
        cJSON_AddStringToObject(b, "title", info.title);
        cJSON_AddNumberToObject(b, "size", (double)info.size);
        cJSON_AddNumberToObject(b, "progress", (double)info.progress_pct);
        cJSON_AddNumberToObject(b, "progress_offset", (double)info.progress_offset);
        cJSON_AddItemToArray(arr, b);
    }
    free(shelf);
    ESP_LOGI(TAG, "GET /api/books count=%u", (unsigned)count);
    return send_json(req, 200, arr);
}

/* Upper bound on TOC entries served by /meta (matches UI_CHAPTERS_MAX and web CHAPTERS_MAX). */
#define TRANSFER_META_CHAPTERS_MAX 10000

/**
 * EBK1 TOC offsets + progress for replace remapping (chapter# + % within chapter).
 *
 * Streams the chapter list instead of building it with cJSON: a long web novel can
 * have thousands of chapters, and one cJSON node per entry would need hundreds of KB
 * of heap. Titles are omitted — the page only needs offsets to remap progress.
 * Shape: {"id","title","size","text_len","progress_offset","chapter_count",
 *         "chapters":[{"offset":N},...]}
 */
static esp_err_t handle_book_meta(httpd_req_t *req, const char *id)
{
    char path[160];
    if (storage_book_path(id, path, sizeof(path)) != ESP_OK) {
        return send_err(req, 400, "bad_id", id);
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        return send_err(req, 404, "not_found", id);
    }
    char magic[4];
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "EBK1", 4) != 0) {
        fclose(f);
        return send_err(req, 400, "not_ebk", id);
    }
    uint16_t version = 0, flags = 0, title_len = 0, author_len = 0;
    if (fread(&version, 2, 1, f) != 1 || fread(&flags, 2, 1, f) != 1 ||
        fread(&title_len, 2, 1, f) != 1) {
        fclose(f);
        return send_err(req, 400, "bad_ebk", id);
    }
    (void)version;
    (void)flags;
    char title[STORAGE_TITLE_MAX];
    memset(title, 0, sizeof(title));
    size_t tn = title_len;
    if (tn >= sizeof(title)) {
        tn = sizeof(title) - 1;
    }
    if (tn && fread(title, 1, tn, f) != tn) {
        fclose(f);
        return send_err(req, 400, "bad_ebk", id);
    }
    if (title_len > tn) {
        title[storage_utf8_fit(title, tn)] = '\0'; /* no half character at the cut */
        fseek(f, (long)(title_len - tn), SEEK_CUR);
    }
    if (fread(&author_len, 2, 1, f) != 1) {
        fclose(f);
        return send_err(req, 400, "bad_ebk", id);
    }
    fseek(f, author_len, SEEK_CUR);
    uint32_t chapter_cnt = 0, toc_offset = 0, text_offset = 0, text_len = 0, text_crc = 0;
    if (fread(&chapter_cnt, 4, 1, f) != 1 || fread(&toc_offset, 4, 1, f) != 1 ||
        fread(&text_offset, 4, 1, f) != 1 || fread(&text_len, 4, 1, f) != 1 ||
        fread(&text_crc, 4, 1, f) != 1) {
        fclose(f);
        return send_err(req, 400, "bad_ebk", id);
    }
    (void)text_crc;
    (void)text_offset;
    if (chapter_cnt > TRANSFER_META_CHAPTERS_MAX) {
        chapter_cnt = TRANSFER_META_CHAPTERS_MAX;
    }

    uint32_t prog = 0;
    (void)storage_load_progress(id, &prog);
    struct stat st;
    size_t size = 0;
    if (stat(path, &st) == 0) {
        size = (size_t)st.st_size;
    }

    /* Scalar head via cJSON (handles title escaping); chapters streamed after it. */
    cJSON *o = cJSON_CreateObject();
    if (!o) {
        fclose(f);
        return send_err(req, 500, "no_mem", NULL);
    }
    cJSON_AddStringToObject(o, "id", id);
    cJSON_AddStringToObject(o, "title", title[0] ? title : id);
    cJSON_AddNumberToObject(o, "size", (double)size);
    cJSON_AddNumberToObject(o, "text_len", (double)text_len);
    cJSON_AddNumberToObject(o, "progress_offset", (double)prog);
    char *head = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (!head) {
        fclose(f);
        return send_err(req, 500, "no_mem", NULL);
    }
    size_t head_len = strlen(head);
    if (head_len > 0 && head[head_len - 1] == '}') {
        head[--head_len] = '\0'; /* reopen the object to append chapters */
    }

    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_send_chunk(req, head, (ssize_t)head_len);
    free(head);

    /* Read TOC entries; count only those actually readable so chapter_count stays honest. */
    char buf[512];
    size_t used = 0;
    uint32_t sent = 0;
    if (err == ESP_OK) {
        used = (size_t)snprintf(buf, sizeof(buf), ",\"chapters\":[");
    }
    if (err == ESP_OK && fseek(f, (long)toc_offset, SEEK_SET) == 0) {
        for (uint32_t i = 0; i < chapter_cnt; i++) {
            uint32_t pos = 0;
            uint16_t tlen = 0;
            if (fread(&pos, 4, 1, f) != 1 || fread(&tlen, 2, 1, f) != 1) {
                break;
            }
            if (tlen && fseek(f, (long)tlen, SEEK_CUR) != 0) {
                break;
            }
            if (used + 32 > sizeof(buf)) {
                err = httpd_resp_send_chunk(req, buf, (ssize_t)used);
                used = 0;
                if (err != ESP_OK) {
                    break;
                }
            }
            used += (size_t)snprintf(buf + used, sizeof(buf) - used, "%s{\"offset\":%lu}",
                                     sent ? "," : "", (unsigned long)pos);
            sent++;
        }
    }
    fclose(f);
    if (err == ESP_OK && used + 40 > sizeof(buf)) {
        err = httpd_resp_send_chunk(req, buf, (ssize_t)used);
        used = 0;
    }
    if (err == ESP_OK) {
        used += (size_t)snprintf(buf + used, sizeof(buf) - used, "],\"chapter_count\":%lu}",
                                 (unsigned long)sent);
        err = httpd_resp_send_chunk(req, buf, (ssize_t)used);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "meta stream aborted id=%s after %lu chapters", id, (unsigned long)sent);
        httpd_resp_send_chunk(req, NULL, 0);
        return ESP_FAIL;
    }
    return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t handle_book_progress(httpd_req_t *req, const char *id)
{
    cJSON *body = NULL;
    esp_err_t err = read_body_json(req, &body);
    if (err != ESP_OK) {
        return send_err(req, 400, "bad_json", esp_err_to_name(err));
    }
    cJSON *off_j = cJSON_GetObjectItem(body, "offset");
    if (!cJSON_IsNumber(off_j)) {
        cJSON_Delete(body);
        return send_err(req, 400, "missing_offset", NULL);
    }
    uint32_t offset = (uint32_t)off_j->valuedouble;
    cJSON_Delete(body);
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(5000)) != pdTRUE) {
        return send_err(req, 503, "busy", NULL);
    }
    err = storage_save_progress(id, offset);
    xSemaphoreGive(s_lock);
    if (err == ESP_ERR_NOT_FOUND) {
        return send_err(req, 404, "not_found", id);
    }
    if (err != ESP_OK) {
        return send_err(req, 500, "progress_failed", esp_err_to_name(err));
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", true);
    cJSON_AddStringToObject(o, "id", id);
    cJSON_AddNumberToObject(o, "offset", (double)offset);
    return send_json(req, 200, o);
}

static esp_err_t handle_begin(httpd_req_t *req, const char *id)
{
    ESP_LOGI(TAG, "begin id=%s content_len=%d", id, (int)req->content_len);
    cJSON *body = NULL;
    esp_err_t err = read_body_json(req, &body);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "begin bad_json id=%s err=%s", id, esp_err_to_name(err));
        return send_err(req, 400, "bad_json", esp_err_to_name(err));
    }
    cJSON *size_j = cJSON_GetObjectItem(body, "size");
    cJSON *crc_j = cJSON_GetObjectItem(body, "crc32");
    cJSON *title_j = cJSON_GetObjectItem(body, "title");
    if (!cJSON_IsNumber(size_j) || !crc_j) {
        cJSON_Delete(body);
        return send_err(req, 400, "missing_fields", "need size and crc32");
    }
    uint32_t crc = 0;
    if (cJSON_IsString(crc_j)) {
        bool ok = false;
        crc = parse_hex_u32(crc_j->valuestring, &ok);
        if (!ok) {
            cJSON_Delete(body);
            return send_err(req, 400, "bad_crc32", NULL);
        }
    } else if (cJSON_IsNumber(crc_j)) {
        crc = (uint32_t)crc_j->valuedouble;
    } else {
        cJSON_Delete(body);
        return send_err(req, 400, "bad_crc32", NULL);
    }
    size_t size = (size_t)size_j->valuedouble;
    const char *title = cJSON_IsString(title_j) ? title_j->valuestring : id;

    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(5000)) != pdTRUE) {
        cJSON_Delete(body);
        return send_err(req, 503, "busy", NULL);
    }
    err = storage_upload_begin(id, size, crc, title);
    xSemaphoreGive(s_lock);
    cJSON_Delete(body);

    if (err == ESP_ERR_NO_MEM) {
        ESP_LOGW(TAG, "begin insufficient_space id=%s size=%u", id, (unsigned)size);
        return send_err(req, 507, "insufficient_space", NULL);
    }
    if (err == ESP_ERR_INVALID_STATE) {
        return send_err(req, 409, "id_exists", "a book with this id is already on the reader");
    }
    if (err == ESP_ERR_INVALID_SIZE) {
        return send_err(req, 413, "too_large", "books up to 16 MB");
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "begin_failed id=%s err=%s", id, esp_err_to_name(err));
        return send_err(req, 400, "begin_failed", esp_err_to_name(err));
    }
    ESP_LOGI(TAG, "begin ok id=%s size=%u", id, (unsigned)size);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", true);
    cJSON_AddStringToObject(o, "id", id);
    cJSON_AddNumberToObject(o, "size", (double)size);
    return send_json(req, 200, o);
}

static esp_err_t handle_chunk(httpd_req_t *req, const char *id)
{
    ESP_LOGI(TAG, "chunk id=%s content_len=%d", id, (int)req->content_len);
    char offset_s[16] = {0};
    char crc_s[16] = {0};
    char query[96] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) {
        return send_err(req, 400, "missing_query", "need ?offset=N");
    }
    if (httpd_query_key_value(query, "offset", offset_s, sizeof(offset_s)) != ESP_OK) {
        return send_err(req, 400, "missing_offset", NULL);
    }
    size_t offset = (size_t)strtoul(offset_s, NULL, 10);

    bool crc_ok = false;
    uint32_t chunk_crc = 0;
    if (httpd_req_get_hdr_value_str(req, "X-CRC32", crc_s, sizeof(crc_s)) == ESP_OK) {
        chunk_crc = parse_hex_u32(crc_s, &crc_ok);
    } else if (httpd_query_key_value(query, "crc32", crc_s, sizeof(crc_s)) == ESP_OK) {
        chunk_crc = parse_hex_u32(crc_s, &crc_ok);
    }
    if (!crc_ok) {
        return send_err(req, 400, "missing_chunk_crc32", "set X-CRC32 or ?crc32=");
    }

    uint8_t *data = NULL;
    size_t len = 0;
    esp_err_t err = read_body_raw(req, &data, &len);
    if (err != ESP_OK) {
        return send_err(req, 400, "bad_body", esp_err_to_name(err));
    }

    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(15000)) != pdTRUE) {
        free(data);
        return send_err(req, 503, "busy", NULL);
    }
    err = storage_upload_chunk(id, offset, data, len, chunk_crc);
    xSemaphoreGive(s_lock);
    free(data);

    if (err == ESP_ERR_INVALID_CRC) {
        ESP_LOGW(TAG, "chunk crc mismatch id=%s offset=%u len=%u", id, (unsigned)offset,
                 (unsigned)len);
        return send_err(req, 400, "chunk_crc_mismatch", NULL);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "chunk_failed id=%s offset=%u err=%s", id, (unsigned)offset,
                 esp_err_to_name(err));
        return send_err(req, 400, "chunk_failed", esp_err_to_name(err));
    }
    ESP_LOGI(TAG, "chunk ok id=%s offset=%u bytes=%u", id, (unsigned)offset, (unsigned)len);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", true);
    cJSON_AddStringToObject(o, "id", id);
    cJSON_AddNumberToObject(o, "offset", (double)offset);
    cJSON_AddNumberToObject(o, "bytes", (double)len);
    return send_json(req, 200, o);
}

static esp_err_t handle_commit(httpd_req_t *req, const char *id)
{
    ESP_LOGI(TAG, "commit id=%s", id);
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(15000)) != pdTRUE) {
        return send_err(req, 503, "busy", NULL);
    }
    esp_err_t err = storage_upload_commit(id);
    size_t received = 0, total = 0;
    bool exists = false;
    storage_upload_status(id, &received, &total, &exists);
    xSemaphoreGive(s_lock);

    if (err == ESP_ERR_INVALID_CRC) {
        return send_err(req, 400, "file_crc_mismatch", NULL);
    }
    if (err == ESP_ERR_INVALID_SIZE) {
        return send_err(req, 400, "size_mismatch", NULL);
    }
    if (err == ESP_ERR_INVALID_ARG) {
        return send_err(req, 400, "not_ebk", "file must start with EBK1 (M7 converter in web/)");
    }
    if (err == ESP_ERR_INVALID_STATE) {
        return send_err(req, 409, "id_exists", "a book with this id is already on the reader");
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "commit_failed id=%s err=%s", id, esp_err_to_name(err));
        return send_err(req, 400, "commit_failed", esp_err_to_name(err));
    }

    ESP_LOGI(TAG, "commit ok id=%s bytes=%u", id, (unsigned)received);
    if (s_cfg.on_committed) {
        /* Title comes from EBK header on shelf; pass id here (callback only logs/reloads). */
        s_cfg.on_committed(id, id, received, s_cfg.user);
    }

    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", true);
    cJSON_AddStringToObject(o, "id", id);
    cJSON_AddNumberToObject(o, "bytes", (double)received);
    return send_json(req, 200, o);
}

static esp_err_t handle_status(httpd_req_t *req, const char *id)
{
    size_t received = 0, total = 0;
    bool exists = false;
    esp_err_t err = storage_upload_status(id, &received, &total, &exists);
    if (err == ESP_ERR_NOT_FOUND) {
        return send_err(req, 404, "not_found", id);
    }
    if (err != ESP_OK) {
        return send_err(req, 500, "status_failed", esp_err_to_name(err));
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "id", id);
    cJSON_AddNumberToObject(o, "received", (double)received);
    cJSON_AddNumberToObject(o, "size", (double)total);
    cJSON_AddBoolToObject(o, "complete", exists);
    return send_json(req, 200, o);
}

static esp_err_t handle_delete(httpd_req_t *req, const char *id)
{
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(5000)) != pdTRUE) {
        return send_err(req, 503, "busy", NULL);
    }
    esp_err_t err = storage_delete_book(id);
    xSemaphoreGive(s_lock);
    if (err == ESP_ERR_NOT_FOUND) {
        return send_err(req, 404, "not_found", id);
    }
    if (err != ESP_OK) {
        return send_err(req, 500, "delete_failed", esp_err_to_name(err));
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", true);
    cJSON_AddStringToObject(o, "id", id);
    return send_json(req, 200, o);
}

static esp_err_t handle_books_dispatch(httpd_req_t *req)
{
    transfer_touch_activity();
    ESP_LOGI(TAG, "HTTP method=%d %s", (int)req->method, req->uri);
    char id[STORAGE_BOOK_ID_MAX];
    char action[16];
    if (!parse_book_path(req->uri, id, sizeof(id), action, sizeof(action))) {
        ESP_LOGW(TAG, "bad_book_path %s", req->uri);
        return send_err(req, 400, "bad_book_path", req->uri);
    }

    if (req->method == HTTP_DELETE && action[0] == '\0') {
        return handle_delete(req, id);
    }
    if (req->method == HTTP_GET && !strcmp(action, "status")) {
        return handle_status(req, id);
    }
    if (req->method == HTTP_GET && !strcmp(action, "meta")) {
        return handle_book_meta(req, id);
    }
    if (req->method == HTTP_POST && !strcmp(action, "begin")) {
        return handle_begin(req, id);
    }
    if (req->method == HTTP_POST && !strcmp(action, "progress")) {
        return handle_book_progress(req, id);
    }
    if (req->method == HTTP_PUT && !strcmp(action, "chunk")) {
        return handle_chunk(req, id);
    }
    if (req->method == HTTP_POST && !strcmp(action, "commit")) {
        return handle_commit(req, id);
    }
    return send_err(req, 404, "not_found", req->uri);
}

/* ---- Native fonts: GET /api/fonts, /api/fonts/<px>/begin|chunk|commit|status ---- */

static esp_err_t handle_fonts_list(httpd_req_t *req)
{
    transfer_touch_activity();
    storage_font_info_t fonts[STORAGE_FONTS_MAX];
    size_t n = storage_list_fonts(fonts, STORAGE_FONTS_MAX);
    size_t free_b = 0, total = 0;
    (void)storage_fonts_space(&free_b, &total);
    cJSON *o = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(o, "fonts");
    for (size_t i = 0; i < n && arr; i++) {
        cJSON *f = cJSON_CreateObject();
        if (!f) {
            break;
        }
        cJSON_AddNumberToObject(f, "px", fonts[i].px);
        cJSON_AddNumberToObject(f, "glyphs", fonts[i].glyphs);
        cJSON_AddNumberToObject(f, "size", (double)fonts[i].bytes);
        cJSON_AddBoolToObject(f, "pending", fonts[i].pending);
        cJSON_AddItemToArray(arr, f);
    }
    cJSON_AddNumberToObject(o, "free_bytes", (double)free_b);
    cJSON_AddNumberToObject(o, "total_bytes", (double)total);
    return send_json(req, 200, o);
}

/* /api/fonts/<px>/<action> → px (8..64) and action; false if the shape is wrong. */
static bool parse_font_path(const char *uri, int *px, char *action, size_t action_len)
{
    const char *prefix = "/api/fonts/";
    if (strncmp(uri, prefix, strlen(prefix)) != 0) {
        return false;
    }
    const char *p = uri + strlen(prefix);
    int v = 0;
    int digits = 0;
    while (*p >= '0' && *p <= '9' && digits < 3) {
        v = v * 10 + (*p - '0');
        p++;
        digits++;
    }
    if (digits == 0 || *p != '/') {
        return false;
    }
    p++;
    size_t n = strcspn(p, "?");
    if (n == 0 || n >= action_len) {
        return false;
    }
    memcpy(action, p, n);
    action[n] = '\0';
    *px = v;
    return true;
}

static esp_err_t font_begin(httpd_req_t *req, int px)
{
    cJSON *body = NULL;
    esp_err_t err = read_body_json(req, &body);
    if (err != ESP_OK) {
        return send_err(req, 400, "bad_json", esp_err_to_name(err));
    }
    cJSON *size_j = cJSON_GetObjectItem(body, "size");
    cJSON *crc_j = cJSON_GetObjectItem(body, "crc32");
    bool ok = cJSON_IsNumber(size_j);
    uint32_t crc = 0;
    if (cJSON_IsString(crc_j)) {
        crc = parse_hex_u32(crc_j->valuestring, &ok);
        ok = ok && cJSON_IsNumber(size_j);
    } else if (cJSON_IsNumber(crc_j)) {
        crc = (uint32_t)crc_j->valuedouble;
    } else {
        ok = false;
    }
    size_t size = ok ? (size_t)size_j->valuedouble : 0;
    cJSON_Delete(body);
    if (!ok) {
        return send_err(req, 400, "missing_fields", "need size and crc32");
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(5000)) != pdTRUE) {
        return send_err(req, 503, "busy", NULL);
    }
    err = storage_font_upload_begin(px, size, crc);
    xSemaphoreGive(s_lock);
    if (err == ESP_ERR_NO_MEM) {
        return send_err(req, 507, "insufficient_space", NULL);
    }
    if (err != ESP_OK) {
        return send_err(req, 400, "begin_failed", esp_err_to_name(err));
    }
    ESP_LOGI(TAG, "font begin f%d size=%u", px, (unsigned)size);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", true);
    cJSON_AddNumberToObject(o, "px", px);
    cJSON_AddNumberToObject(o, "size", (double)size);
    return send_json(req, 200, o);
}

static esp_err_t font_chunk(httpd_req_t *req, int px)
{
    char query[96] = {0};
    char offset_s[16] = {0};
    char crc_s[16] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "offset", offset_s, sizeof(offset_s)) != ESP_OK) {
        return send_err(req, 400, "missing_offset", NULL);
    }
    size_t offset = (size_t)strtoul(offset_s, NULL, 10);
    bool crc_ok = false;
    uint32_t chunk_crc = 0;
    if (httpd_req_get_hdr_value_str(req, "X-CRC32", crc_s, sizeof(crc_s)) == ESP_OK ||
        httpd_query_key_value(query, "crc32", crc_s, sizeof(crc_s)) == ESP_OK) {
        chunk_crc = parse_hex_u32(crc_s, &crc_ok);
    }
    if (!crc_ok) {
        return send_err(req, 400, "missing_chunk_crc32", "set X-CRC32 or ?crc32=");
    }
    uint8_t *data = NULL;
    size_t len = 0;
    esp_err_t err = read_body_raw(req, &data, &len);
    if (err != ESP_OK) {
        return send_err(req, 400, "bad_body", esp_err_to_name(err));
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(15000)) != pdTRUE) {
        free(data);
        return send_err(req, 503, "busy", NULL);
    }
    err = storage_font_upload_chunk(px, offset, data, len, chunk_crc);
    xSemaphoreGive(s_lock);
    free(data);
    if (err == ESP_ERR_INVALID_CRC) {
        return send_err(req, 400, "chunk_crc_mismatch", NULL);
    }
    if (err != ESP_OK) {
        return send_err(req, 400, "chunk_failed", esp_err_to_name(err));
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", true);
    cJSON_AddNumberToObject(o, "offset", (double)offset);
    cJSON_AddNumberToObject(o, "bytes", (double)len);
    return send_json(req, 200, o);
}

static esp_err_t font_commit(httpd_req_t *req, int px)
{
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(15000)) != pdTRUE) {
        return send_err(req, 503, "busy", NULL);
    }
    uint32_t glyphs = 0;
    esp_err_t err = storage_font_upload_commit(px, &glyphs);
    xSemaphoreGive(s_lock);
    if (err == ESP_ERR_INVALID_CRC) {
        return send_err(req, 400, "file_crc_mismatch", NULL);
    }
    if (err == ESP_ERR_INVALID_SIZE) {
        return send_err(req, 400, "size_mismatch", NULL);
    }
    if (err == ESP_ERR_INVALID_ARG) {
        return send_err(req, 400, "not_font", "not an EFN1 font file of this pixel size");
    }
    if (err != ESP_OK) {
        return send_err(req, 400, "commit_failed", esp_err_to_name(err));
    }
    if (s_cfg.on_font_committed) {
        s_cfg.on_font_committed(px, s_cfg.user);
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", true);
    cJSON_AddNumberToObject(o, "px", px);
    cJSON_AddNumberToObject(o, "glyphs", glyphs);
    return send_json(req, 200, o);
}

static esp_err_t font_status(httpd_req_t *req, int px)
{
    size_t received = 0, total = 0;
    bool exists = false;
    esp_err_t err = storage_font_upload_status(px, &received, &total, &exists);
    if (err == ESP_ERR_NOT_FOUND) {
        return send_err(req, 404, "not_found", NULL);
    }
    if (err != ESP_OK) {
        return send_err(req, 400, "status_failed", esp_err_to_name(err));
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "px", px);
    cJSON_AddNumberToObject(o, "received", (double)received);
    cJSON_AddNumberToObject(o, "size", (double)total);
    cJSON_AddBoolToObject(o, "complete", exists);
    return send_json(req, 200, o);
}

static esp_err_t handle_fonts_dispatch(httpd_req_t *req)
{
    transfer_touch_activity();
    ESP_LOGI(TAG, "HTTP method=%d %s", (int)req->method, req->uri);
    int px = 0;
    char action[16];
    if (!parse_font_path(req->uri, &px, action, sizeof(action))) {
        return send_err(req, 400, "bad_font_path", req->uri);
    }
    if (req->method == HTTP_GET && !strcmp(action, "status")) {
        return font_status(req, px);
    }
    if (req->method == HTTP_POST && !strcmp(action, "begin")) {
        return font_begin(req, px);
    }
    if (req->method == HTTP_PUT && !strcmp(action, "chunk")) {
        return font_chunk(req, px);
    }
    if (req->method == HTTP_POST && !strcmp(action, "commit")) {
        return font_commit(req, px);
    }
    return send_err(req, 404, "not_found", req->uri);
}

/* ---- Lock-screen image: GET status / PUT raw packed frame / DELETE → default poster ---- */

static esp_err_t send_lockscreen_state(httpd_req_t *req)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", true);
    cJSON_AddBoolToObject(o, "custom", storage_lockscreen_exists());
    cJSON_AddNumberToObject(o, "bytes", STORAGE_LOCKSCREEN_BYTES);
    cJSON_AddNumberToObject(o, "width", 552);
    cJSON_AddNumberToObject(o, "height", 768);
    return send_json(req, 200, o);
}

static esp_err_t handle_lockscreen(httpd_req_t *req)
{
    transfer_touch_activity();
    ESP_LOGI(TAG, "HTTP method=%d %s len=%d", (int)req->method, req->uri,
             (int)req->content_len);
    if (req->method == HTTP_GET) {
        return send_lockscreen_state(req);
    }
    if (req->method == HTTP_DELETE) {
        if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(5000)) != pdTRUE) {
            return send_err(req, 503, "busy", NULL);
        }
        esp_err_t err = storage_lockscreen_delete();
        xSemaphoreGive(s_lock);
        if (err != ESP_OK) {
            return send_err(req, 500, "delete_failed", esp_err_to_name(err));
        }
        return send_lockscreen_state(req);
    }

    if (req->content_len != STORAGE_LOCKSCREEN_BYTES) {
        return send_err(req, 400, "size_mismatch", "expect 552x768 packed 2bpp (105984 bytes)");
    }
    uint8_t *buf = malloc(STORAGE_LOCKSCREEN_BYTES); /* > SPIRAM_MALLOC_ALWAYSINTERNAL → PSRAM */
    if (!buf) {
        return send_err(req, 500, "no_mem", NULL);
    }
    size_t got = 0;
    int timeouts = 0;
    while (got < STORAGE_LOCKSCREEN_BYTES) {
        int r = httpd_req_recv(req, (char *)buf + got, STORAGE_LOCKSCREEN_BYTES - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts <= TRANSFER_RECV_TIMEOUT_MAX) {
            continue;
        }
        if (r <= 0) {
            ESP_LOGW(TAG, "lockscreen recv failed got=%u", (unsigned)got);
            free(buf);
            return send_err(req, 400, "recv_failed", NULL);
        }
        timeouts = 0;
        got += (size_t)r;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(15000)) != pdTRUE) {
        free(buf);
        return send_err(req, 503, "busy", NULL);
    }
    esp_err_t err = storage_lockscreen_save(buf, got);
    xSemaphoreGive(s_lock);
    free(buf);
    if (err == ESP_ERR_NO_MEM) {
        return send_err(req, 507, "insufficient_space", NULL);
    }
    if (err != ESP_OK) {
        return send_err(req, 500, "save_failed", esp_err_to_name(err));
    }
    return send_lockscreen_state(req);
}

static httpd_handle_t start_httpd(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.lru_purge_enable = true;
    /* Shorter than default so stalled SoftAP POSTs fail fast (see TRANSFER_RECV_TIMEOUT_MAX). */
    config.recv_wait_timeout = 5;
    config.send_wait_timeout = 10;
    config.max_uri_handlers = 20;
    /* Phones open several sockets; keep low + LRU purge so SoftAP stays responsive. */
    config.max_open_sockets = 4;
    /* Heap books[] alone is not enough — handlers + cJSON still need headroom. */
    config.stack_size = 16384;
    config.uri_match_fn = httpd_uri_match_wildcard;

    if (httpd_start(&s_httpd, &config) != ESP_OK) {
        return NULL;
    }

    const httpd_uri_t info = {.uri = "/api/info", .method = HTTP_GET, .handler = handle_info};
    const httpd_uri_t books = {.uri = "/api/books", .method = HTTP_GET, .handler = handle_books_list};
    const httpd_uri_t book_wild_get = {
        .uri = "/api/books/*", .method = HTTP_GET, .handler = handle_books_dispatch};
    const httpd_uri_t book_wild_post = {
        .uri = "/api/books/*", .method = HTTP_POST, .handler = handle_books_dispatch};
    const httpd_uri_t book_wild_put = {
        .uri = "/api/books/*", .method = HTTP_PUT, .handler = handle_books_dispatch};
    const httpd_uri_t book_wild_del = {
        .uri = "/api/books/*", .method = HTTP_DELETE, .handler = handle_books_dispatch};
    const httpd_uri_t lock_get = {
        .uri = "/api/lockscreen", .method = HTTP_GET, .handler = handle_lockscreen};
    const httpd_uri_t lock_put = {
        .uri = "/api/lockscreen", .method = HTTP_PUT, .handler = handle_lockscreen};
    const httpd_uri_t lock_del = {
        .uri = "/api/lockscreen", .method = HTTP_DELETE, .handler = handle_lockscreen};
    const httpd_uri_t fonts = {.uri = "/api/fonts", .method = HTTP_GET, .handler = handle_fonts_list};
    const httpd_uri_t font_wild_get = {
        .uri = "/api/fonts/*", .method = HTTP_GET, .handler = handle_fonts_dispatch};
    const httpd_uri_t font_wild_post = {
        .uri = "/api/fonts/*", .method = HTTP_POST, .handler = handle_fonts_dispatch};
    const httpd_uri_t font_wild_put = {
        .uri = "/api/fonts/*", .method = HTTP_PUT, .handler = handle_fonts_dispatch};
    const httpd_uri_t root = {.uri = "/", .method = HTTP_GET, .handler = handle_static};
    const httpd_uri_t static_wild = {.uri = "/*", .method = HTTP_GET, .handler = handle_static};

    httpd_register_uri_handler(s_httpd, &info);
    httpd_register_uri_handler(s_httpd, &books);
    httpd_register_uri_handler(s_httpd, &book_wild_get);
    httpd_register_uri_handler(s_httpd, &book_wild_post);
    httpd_register_uri_handler(s_httpd, &book_wild_put);
    httpd_register_uri_handler(s_httpd, &book_wild_del);
    httpd_register_uri_handler(s_httpd, &lock_get);
    httpd_register_uri_handler(s_httpd, &lock_put);
    httpd_register_uri_handler(s_httpd, &lock_del);
    httpd_register_uri_handler(s_httpd, &fonts);
    httpd_register_uri_handler(s_httpd, &font_wild_get);
    httpd_register_uri_handler(s_httpd, &font_wild_post);
    httpd_register_uri_handler(s_httpd, &font_wild_put);
    httpd_register_uri_handler(s_httpd, &root);
    httpd_register_uri_handler(s_httpd, &static_wild);

    ESP_LOGI(TAG, "HTTP :80 — GET /  GET /api/info|/api/books  "
                  "POST/PUT begin|chunk|commit|status  DELETE /api/books/{id}  "
                  "GET/PUT/DELETE /api/lockscreen  GET /api/fonts  "
                  "POST/PUT /api/fonts/{px}/begin|chunk|commit|status");
    return s_httpd;
}

esp_err_t transfer_start(const transfer_config_t *cfg)
{
    if (cfg) {
        s_cfg = *cfg;
    } else {
        memset(&s_cfg, 0, sizeof(s_cfg));
    }
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) {
            return ESP_ERR_NO_MEM;
        }
    }

    ESP_RETURN_ON_ERROR(storage_init(), TAG, "storage");
    /* Drop partials left by cancelled / abandoned uploads from earlier sessions. A new
     * session's page starts fresh uploads anyway (a job's resume state lives in the page). */
    (void)storage_cleanup_uploads();
    remove_stale_index_copies();
    esp_err_t err = wifi_softap_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "softap start failed: %s", esp_err_to_name(err));
        transfer_stop(); /* unwind half-started Wi-Fi so the next attempt can succeed */
        return err;
    }
    portENTER_CRITICAL(&s_portal_mux);
    captive_clients_clear(&s_portal_released);
    portEXIT_CRITICAL(&s_portal_mux);
    dns_start();
    if (!start_httpd()) {
        ESP_LOGE(TAG, "httpd_start failed");
        transfer_stop();
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "transfer_start OK SoftAP+HTTP ready");
    return ESP_OK;
}

esp_err_t transfer_stop(void)
{
    ESP_LOGI(TAG, "transfer_stop wifi_inited=%d netif=%p", (int)s_wifi_inited,
             (void *)s_ap_netif);
    dns_stop();
    if (s_httpd) {
        httpd_stop(s_httpd);
        s_httpd = NULL;
    }
    if (s_wifi_inited) {
        esp_err_t stop_err = esp_wifi_stop();
        if (stop_err != ESP_OK && stop_err != ESP_ERR_WIFI_NOT_STARTED) {
            ESP_LOGW(TAG, "esp_wifi_stop: %s", esp_err_to_name(stop_err));
        }
        /* Must destroy default AP netif while Wi-Fi is still initialized. */
        if (s_ap_netif) {
            esp_netif_destroy_default_wifi(s_ap_netif);
            s_ap_netif = NULL;
        }
        esp_err_t deinit_err = esp_wifi_deinit();
        if (deinit_err != ESP_OK) {
            ESP_LOGW(TAG, "esp_wifi_deinit: %s", esp_err_to_name(deinit_err));
        }
        s_wifi_inited = false;
    } else if (s_ap_netif) {
        esp_netif_destroy_default_wifi(s_ap_netif);
        s_ap_netif = NULL;
    }
    s_wifi_ready = false;
    s_sta_count = 0;
    return ESP_OK;
}

esp_err_t transfer_get_ap_info(transfer_ap_info_t *out)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    strncpy(out->ssid, s_ssid, sizeof(out->ssid) - 1);
    strncpy(out->password, s_password, sizeof(out->password) - 1);
    strncpy(out->ip, TRANSFER_AP_IP, sizeof(out->ip) - 1);
    return ESP_OK;
}

int transfer_get_sta_count(void)
{
    return s_sta_count;
}

int64_t transfer_last_activity_ms(void)
{
    return s_last_activity_ms;
}
