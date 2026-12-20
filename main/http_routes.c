#include <string.h>
#include <stdlib.h>
#include <inttypes.h>
#include "lwip/sockets.h"
#include "esp_http_server.h"
#include "esp_heap_caps.h"

#include "http_routes.h"
#include "proxy_relay.h"
#include "config.h"
#include "app_state.h"
#include "wifi_manager.h"
#include "bt_pan.h"
#include "http_utils.h"
#include "task_utils.h"
#include "uptime.h"
#include "nvs_storage.h"
#include "proxy_gateway.h"
#include "device_name.h"
#include "battery.h"

#define PROJECT_VERSION "v0.0.16"
#define TELEGRAM_CHAT   "https://t.me/nnmidletschat"
#define PAGE_FOOTER \
    "<hr><p>" \
    "Community: <a href='" TELEGRAM_CHAT "'>t.me/nnmidletschat</a>" \
    "<br>Author: @sigdev" \
    " | " PROJECT_VERSION \
    "</p>"

static bool captive_check(httpd_req_t *req) {
    app_state_t st = app_state_get();
    if (st == APP_BRIDGE) return true;
    char host[64] = {0};
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) == ESP_OK) {
        char host_no_port[64];
        strncpy(host_no_port, host, sizeof(host_no_port) - 1);
        host_no_port[sizeof(host_no_port)-1] = '\0';
        char *colon = strchr(host_no_port, ':');
        if (colon) *colon = '\0';

        if (!host_matches_bridge(host_no_port)) {
            struct in_addr tmp;
            if (inet_pton(AF_INET, host_no_port, &tmp) == 0) {
                httpd_resp_set_status(req, "302 Found");
                httpd_resp_set_hdr(req, "Location", "http://" GW_IP_STR "/");
                httpd_resp_send(req, NULL, 0);
                return false;
            }
        }
    }
    return true;
}

/* ---- Static page templates ---- */

static const char PAGE_SETUP[] =
    "<html><head><title>Satura Bridge Setup</title>"
    "<meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<meta name='format-detection' content='telephone=no'>"
    "</head>"
    "<body style='font-family:sans-serif;padding:20px;text-align:center;'>"
    "<h2>Satura Bridge Setup</h2><hr>"
    "<p><a href='/networks'>Scan for networks</a></p>"
    "<p>...or enter manually:</p>"
    "<form action='/setup' method='post'>"
    "<p>SSID:<br>"
    "<input type='text' name='ssid' size='20' maxlength='32'></p>"
    "<p>Password: (optional)<br>"
    "<input type='password' name='pass' size='20' maxlength='63'></p>"
    "<p><label><input type='checkbox' name='hidden' value='1'> "
    "This network is hidden (not broadcasting its name)</label></p>"
    "<p><input type='submit' value='Connect' style='font-size:110%;'></p>"
    "</form><hr>"
    "<a href='/'>Reload</a><br>"
    "<a href='/reboot' style='color:#e74c3c;'>Reboot</a>"
    "<br><br><small>" PAGE_FOOTER "</small>"
    "</body></html>";

static const char PAGE_STATUS_FMT[] =
    "<html><head><title>Satura Bridge Status</title>"
    "<meta charset='utf-8'>"
    "<meta http-equiv='refresh' content='30'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<meta name='format-detection' content='telephone=no'>"
    "</head>"
    "<body style='font-family:sans-serif;padding:20px;text-align:center;'>"
    "<h2>Satura Bridge</h2><hr>"
    "<div style='text-align:left;background:#ecf0f1;padding:15px;'>"
    "<b>WiFi:</b> %s<br>"
    "<b>IP:</b> %s<br>"
    "<b>WiFi RSSI:</b> %d dBm<br>"
    "<b>BT RSSI:</b> %d dBm<br>"
    "<b>Uptime:</b> %" PRIu32 "d %02" PRIu32 ":%02" PRIu32 ":%02" PRIu32 "<br>"
    "<b>Free heap:</b> %d KB<br>"
    "<b>Proxy:</b> %s"
    "%s"
    "</div><hr>"
    "<a href='/'>Reload</a><br>"
    "<a href='/reset'>Forget WiFi</a><br>"
    "<a href='/networks'>Manage Networks</a><br>"
    "<a href='/proxy'>Proxy Gateway</a><br>"
    "<a href='/clip'>Clipboard</a><br>"
    "<a href='/name'>Device Name</a><br>"
    "<a href='/reboot' style='color:#e74c3c;'>Reboot</a>"
    "<br><br><small>" PAGE_FOOTER "</small>"
    "</body></html>";

static const char PAGE_NO_WIFI_FMT[] =
    "<html><head><title>WiFi Lost</title>"
    "<meta charset='utf-8'>"
    "<meta http-equiv='refresh' content='5'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<meta name='format-detection' content='telephone=no'>"
    "</head>"
    "<body style='font-family:sans-serif;padding:20px;text-align:center;'>"
    "<h2>WiFi Lost</h2><hr>"
    "<p>Reconnecting...</p>"
    "<p>Attempt %d</p>"
    "<small>This page refreshes automatically.</small><hr>"
    "<a href='/'>Reload</a><br>"
    "<a href='/reset'>Forget WiFi</a>"
    "<br><small>" PAGE_FOOTER "</small>"
    "</body></html>";

static const char PAGE_SETUP_FAILED[] =
    "<html><head><title>Connection Failed</title>"
    "<meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<meta name='format-detection' content='telephone=no'>"
    "</head>"
    "<body style='font-family:sans-serif;padding:20px;text-align:center;'>"
    "<h2>Connection Failed</h2><hr>"
    "<p style='color:#e74c3c;'>Could not connect.<br>Check SSID and password.</p>"
    "<p><a href='/networks'>Manage networks</a></p>"
    "<form action='/setup' method='post'>";

static const char PAGE_NETWORKS_HEADER[] =
    "<html><head><title>Wi-Fi Networks</title>"
    "<meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<meta name='format-detection' content='telephone=no'>"
    "</head>"
    "<body style='font-family:sans-serif;padding:20px;text-align:center;'>"
    "<h2>Wi-Fi Networks</h2><hr>";

static const char PAGE_NETWORKS_FOOTER[] =
    "<a href='/'>Back</a>"
    "<br><br><small>" PAGE_FOOTER "</small>"
    "</body></html>";

static const char PAGE_NAME_FMT[] =
    "<html><head><title>Device Name</title>"
    "<meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<meta name='format-detection' content='telephone=no'>"
    "</head>"
    "<body style='font-family:sans-serif;padding:20px;text-align:center;'>"
    "<h2>Device Name</h2><hr>"
    "<p style='text-align:left;'>This is the name your phone sees when "
    "pairing or scanning for Bluetooth devices. Takes effect on the next "
    "reboot.</p>"
    "<form action='/name' method='post'>"
    "<p><input type='text' name='name' size='24' maxlength='32' value='%s'></p>"
    "<p><input type='submit' value='Save &amp; Reboot' style='font-size:110%%;'></p>"
    "</form><hr>"
    "<a href='/'>Back</a>"
    "<br><br><small>" PAGE_FOOTER "</small>"
    "</body></html>";

/* Ready-made HTTP gateways for the /proxy page. Only HTTP proxies are listed:
 * this bridge relays plain HTTP (port 80) and does not tunnel HTTPS, so the
 * HTTPS gateways of the same services would not work here. */
typedef struct {
    const char *name;
    const char *host;
    uint16_t    port;
    const char *note;
} proxy_preset_t;

static const proxy_preset_t PROXY_PRESETS[] = {
    { "HTTP Pass",       "176.103.221.33",     3130, "suggested for most vintage phones" },
    { "HTTP Lite",       "176.103.221.33",     3129, "low-memory phones, text output" },
    { "HTTP Extra Lite", "176.103.221.33",     3131, "very memory-limited phones, text output" },
    { "HTTP WML",        "176.103.221.33",     3132, "phones without HTML support" },
    { "RetroWEB",        "retroweb.bjrno.com", 8081, "simplified HTML tuned to the phone browser" },
};
#define PROXY_PRESET_COUNT ((int)(sizeof(PROXY_PRESETS) / sizeof(PROXY_PRESETS[0])))

static const char PAGE_PROXY_FMT[] =
    "<html><head><title>Proxy Gateway</title>"
    "<meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<meta name='format-detection' content='telephone=no'>"
    "</head>"
    "<body style='font-family:sans-serif;padding:20px;text-align:center;'>"
    "<h2>HTTP Proxy Gateway</h2><hr>"
    "<p style='text-align:left;'>Redirects outgoing HTTP (port 80) connections "
    "to an external gateway or domain (e.g. a WAP compression gateway like 15pmm01.com). "
    "HTTPS traffic is not affected. The presets are HTTP proxies from "
    "15pmm01.com/wap/en and retroweb.bjrno.com.</p>"
    "<form action='/proxy' method='post'>"
    "<p><label><input type='checkbox' name='en' value='1' %s> Enabled</label></p>"
    "%s"
    "<p>Custom gateway/domain host:<br>"
    "<input type='text' name='host' size='24' maxlength='63' value='%s'></p>"
    "<p>Custom gateway/domain port:<br>"
    "<input type='number' inputmode='numeric' pattern='[0-9]*' name='port' size='10' maxlength='5' value='%d'></p>"
    "<p><input type='submit' value='Save' style='font-size:110%%;'></p>"
    "</form><hr>"
    "<a href='/'>Back</a>"
    "<br><br><small>" PAGE_FOOTER "</small>"
    "</body></html>";

static const char PAGE_CONNECT_PROMPT_FMT[] =
    "<html><head><title>Connect</title>"
    "<meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<meta name='format-detection' content='telephone=no'>"
    "</head>"
    "<body style='font-family:sans-serif;padding:20px;text-align:center;'>"
    "<h2>Connect to network</h2><hr>"
    "<p><b>%s</b></p>"
    "<form action='/networks/add' method='post'>"
    "<input type='hidden' name='ssid' value=\"%s\">"
    "<p>Password: (leave empty if open)<br>"
    "<input type='password' name='pass' size='20' maxlength='63' autofocus></p>"
    "<p><input type='submit' value='Add &amp; Connect' style='font-size:110%%;'></p>"
    "</form><hr>"
    "<a href='/networks'>Cancel</a>"
    "<br><br><small>" PAGE_FOOTER "</small>"
    "</body></html>";

esp_err_t handler_root(httpd_req_t *req) {
    if (proxy_gateway_is_enabled() && is_foreign_host(req)) {
        return handler_proxy_relay(req);
    }
    if (!captive_check(req)) return ESP_OK;
    set_no_cache(req, "text/html");

    app_state_t st    = app_state_get();
    bool w_conn       = get_wifi_connected();
    int8_t rw         = get_wifi_rssi();
    int8_t rb         = get_bt_rssi();

    int retries, max_retries;
    wifi_manager_get_progress(&retries, &max_retries);

    bool show_status = (st == APP_BRIDGE) ||
                       (st == APP_WAIT_BT && w_conn);

    if (!show_status) {
        char esc[64] = {0};
        switch (st) {
            case APP_WAIT_BT:
            case APP_NO_WIFI:
                return httpd_resp_sendstr(req, PAGE_SETUP);
            case APP_WIFI_FAILED:
                return httpd_resp_sendstr(req, PAGE_SETUP_FAILED);
            case APP_WIFI_CONNECTING: {
                char ssid_buf[64];
                wifi_manager_get_ssid(ssid_buf, sizeof(ssid_buf));
                html_escape(ssid_buf, esc, sizeof(esc));
                char *page = malloc(2048);
                if (!page) return ESP_ERR_NO_MEM;
                snprintf(page, 2048,
                    "<html><head><title>Connecting...</title>"
                    "<meta charset='utf-8'>"
                    "<meta http-equiv='refresh' content='5'>"
                    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                    "<meta name='format-detection' content='telephone=no'>"
                    "</head>"
                    "<body style='font-family:sans-serif;padding:20px;text-align:center;'>"
                    "<h2>Connecting</h2><hr>"
                    "<p>Network:</p><div style='word-wrap:break-word;'><b>%s</b></div>"
                    "<p>Trying network %d of %d</p>"
                    "<small>This page refreshes automatically.</small><hr>"
                    "<a href='/'>Reload</a><br>"
                    "<a href='/reset'>Forget WiFi</a>"
                    "<br><small>" PAGE_FOOTER "</small>"
                    "</body></html>",
                    esc, retries + 1, max_retries);
                esp_err_t r = httpd_resp_sendstr(req, page);
                free(page);
                return r;
            }
            case APP_BRIDGE_NO_WIFI: {
                char *page = malloc(1024);
                if (!page) return ESP_ERR_NO_MEM;
                snprintf(page, 1024, PAGE_NO_WIFI_FMT, retries + 1);
                esp_err_t r = httpd_resp_sendstr(req, page);
                free(page);
                return r;
            }
            default: break;
        }
    }

    char esc[64] = {0};
    char ssid_buf2[64];
    wifi_manager_get_ssid(ssid_buf2, sizeof(ssid_buf2));
    html_escape(ssid_buf2, esc, sizeof(esc));
    uint32_t up = uptime_seconds();
    char *page = malloc(3072);
    if (!page) return ESP_ERR_NO_MEM;
    char ip_buf[16];
    wifi_manager_get_ip(ip_buf, sizeof(ip_buf));

    char battery_line[48] = {0};

    int batt_pct = battery_get_percent();

    if (batt_pct >= 0) {
        if (battery_charging_status_available()) {
            snprintf(battery_line, sizeof(battery_line),
                     "<br><b>Battery:</b> %d%%%s",
                     batt_pct,
                     battery_is_charging() ? " (charging)" : "");
        } else {
            snprintf(battery_line, sizeof(battery_line),
                     "<br><b>Battery:</b> %d%%",
                     batt_pct);
        }
    }

    snprintf(page, 3072, PAGE_STATUS_FMT,
                 esc, ip_buf, (int)rw, (int)rb,
                 up / 86400, (up % 86400) / 3600, (up % 3600) / 60, up % 60,
                 (int)(heap_caps_get_free_size(MALLOC_CAP_DEFAULT) / 1024),
                 proxy_gateway_is_enabled() ? "Enabled" : "Disabled",
                 battery_line);
    esp_err_t r = httpd_resp_sendstr(req, page);
    free(page);
    return r;
}

esp_err_t handler_setup_get(httpd_req_t *req) {
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "/");
    return httpd_resp_send(req, NULL, 0);
}

esp_err_t handler_setup_post(httpd_req_t *req) {
    char buf[256] = {0};

    int rec = httpd_req_recv(
        req,
        buf,
        sizeof(buf) - 1
    );

    if (rec <= 0) {
        return ESP_FAIL;
    }

    buf[rec] = '\0';

    char ssid_enc[128] = {0};
    char pass_enc[128] = {0};

    char ssid[64] = {0};
    char pass[64] = {0};

    char hid_s[8] = {0};

    if (httpd_query_key_value(
            buf,
            "ssid",
            ssid_enc,
            sizeof(ssid_enc)
        ) == ESP_OK) {

        httpd_query_key_value(
            buf,
            "pass",
            pass_enc,
            sizeof(pass_enc)
        );

        url_decode(
            ssid_enc,
            ssid,
            sizeof(ssid)
        );

        url_decode(
            pass_enc,
            pass,
            sizeof(pass)
        );

        bool hidden =
            (httpd_query_key_value(
                buf,
                "hidden",
                hid_s,
                sizeof(hid_s)
            ) == ESP_OK);

        wifi_manager_set_credentials(
            ssid,
            pass,
            hidden
        );

        app_state_set(APP_WIFI_CONNECTING);

        wifi_manager_start_connect();

        httpd_resp_set_status(req, "302 Found");

        httpd_resp_set_hdr(
            req,
            "Location",
            "/"
        );

        return httpd_resp_send(req, NULL, 0);
    }

    return ESP_OK;
}

esp_err_t handler_reset(httpd_req_t *req) {
    wifi_manager_clear_credentials();
    app_state_set(APP_NO_WIFI);
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "/");
    return httpd_resp_send(req, NULL, 0);
}

esp_err_t handler_name_get(httpd_req_t *req) {
    set_no_cache(req, "text/html");

    char esc[DEVICE_NAME_MAX * 2] = {0};
    html_escape(device_name_get(), esc, sizeof(esc));

    char *page = malloc(1024);
    if (!page) return ESP_ERR_NO_MEM;
    snprintf(page, 1024, PAGE_NAME_FMT, esc);
    esp_err_t r = httpd_resp_sendstr(req, page);
    free(page);
    return r;
}

esp_err_t handler_proxy_get(httpd_req_t *req) {
    set_no_cache(req, "text/html");

    proxy_gateway_config_t cfg;
    proxy_gateway_load(&cfg);

    /* Radio list: one entry per preset, then "Custom". The entry that
     * matches the saved host and port is checked. */
    int match = -1;
    for (int i = 0; i < PROXY_PRESET_COUNT; i++) {
        if (cfg.port == PROXY_PRESETS[i].port &&
            strcmp(cfg.host, PROXY_PRESETS[i].host) == 0) {
            match = i;
            break;
        }
    }
    char presets_html[1280];
    size_t pl = 0;
    for (int i = 0; i < PROXY_PRESET_COUNT && pl < sizeof(presets_html); i++) {
        const proxy_preset_t *p = &PROXY_PRESETS[i];
        pl += snprintf(presets_html + pl, sizeof(presets_html) - pl,
            "<p style='text-align:left;'><label><input type='radio' name='px' value='%d'%s> "
            "<b>%s</b></label> (%s:%u)<br><small>%s</small></p>",
            i, i == match ? " checked" : "", p->name, p->host,
            (unsigned)p->port, p->note);
    }
    if (pl < sizeof(presets_html)) {
        snprintf(presets_html + pl, sizeof(presets_html) - pl,
            "<p style='text-align:left;'><label><input type='radio' name='px' value='c'%s> "
            "<b>Custom</b></label><br><small>use the host and port below</small></p>",
            match < 0 ? " checked" : "");
    }

    char *page = malloc(3072);
    if (!page) return ESP_ERR_NO_MEM;
    snprintf(page, 3072, PAGE_PROXY_FMT,
             cfg.enabled ? "checked" : "",
             presets_html,
             cfg.host, (int)cfg.port);
    esp_err_t r = httpd_resp_sendstr(req, page);
    free(page);
    return r;
}

static bool is_digits_only(const char *s) {
    if (!s[0]) return true; /* empty is fine — falls back to the default port */
    for (const char *p = s; *p; p++) {
        if (*p < '0' || *p > '9') return false;
    }
    return true;
}

esp_err_t handler_proxy_post(httpd_req_t *req) {
    char buf[256] = {0};
    int rec = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (rec <= 0) return ESP_FAIL;
    buf[rec] = '\0';

    char host_s[64] = {0}, port_s[16] = {0}, en_s[8] = {0};
    bool has_en = (httpd_query_key_value(buf, "en", en_s, sizeof(en_s)) == ESP_OK);
    httpd_query_key_value(buf, "host", host_s, sizeof(host_s));
    httpd_query_key_value(buf, "port", port_s, sizeof(port_s));

    /* px = preset index, or "c" for the custom host and port fields. */
    char px_s[8] = {0};
    if (httpd_query_key_value(buf, "px", px_s, sizeof(px_s)) == ESP_OK &&
        px_s[0] >= '0' && px_s[0] <= '9' && is_digits_only(px_s)) {
        int idx = atoi(px_s);
        if (idx >= 0 && idx < PROXY_PRESET_COUNT) {
            strncpy(host_s, PROXY_PRESETS[idx].host, sizeof(host_s) - 1);
            host_s[sizeof(host_s) - 1] = '\0';
            snprintf(port_s, sizeof(port_s), "%u", (unsigned)PROXY_PRESETS[idx].port);
        }
    }

    if (!is_digits_only(port_s)) {
        /* Reject the whole submission rather than silently truncating
         * "80abc" to 80 (what atoi() alone would do) — a typo in the
         * port shouldn't apply a value the user never intended, and
         * shouldn't silently drop a host change bundled in the same
         * form either. */
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", "/proxy");
        return httpd_resp_send(req, NULL, 0);
    }

    proxy_gateway_config_t cfg = {0};
    cfg.enabled = has_en;
    strncpy(cfg.host, host_s, sizeof(cfg.host) - 1);
    int port = atoi(port_s);
    cfg.port = (port > 0 && port < 65536) ? (uint16_t)port : 0;

    proxy_gateway_save(&cfg);
    proxy_gateway_invalidate_cache();

    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "/proxy");
    return httpd_resp_send(req, NULL, 0);
}

esp_err_t handler_networks_get(httpd_req_t *req) {
    set_no_cache(req, "text/html");

    char *page = malloc(4096);
    if (!page) return ESP_ERR_NO_MEM;
    size_t len = 0;

    len = http_page_append(page, len, 4096, "%s", PAGE_NETWORKS_HEADER);

    /* Scan results — kept at the top since this is the page's main
     * purpose most of the time; the saved-networks list and add-form
     * below can get long, and "Scan again" shouldn't require
     * scrolling past all of that to reach. */
    bool scanning = wifi_manager_scan_in_progress();
    if (scanning) {
        len = http_page_append(page, len, 4096,
            "<p>Scanning...</p>"
            "<meta http-equiv='refresh' content='2'>");
    } else {
        wifi_scan_result_t results[WIFI_MAX_SCAN_RESULTS];
        int n = wifi_manager_get_scan_results(results, WIFI_MAX_SCAN_RESULTS);

        len = http_page_append(page, len, 4096,
            "<div style='text-align:left;background:#ecf0f1;padding:10px;'>"
            "<b>Found nearby:</b> &nbsp; <a href='/networks/scan'>[scan again]</a><br>");
        if (n == 0) {
            len = http_page_append(page, len, 4096, "<i>No scan results yet</i><br>");
        }
        for (int i = 0; i < n && len < 3600; i++) {
            char esc[64] = {0};
            html_escape(results[i].ssid, esc, sizeof(esc));
            char enc[100] = {0};
            url_encode(results[i].ssid, enc, sizeof(enc));
            len = http_page_append(page, len, 4096,
                "<a href='/networks/connect?ssid=%s'>%s (%d dBm)</a>%s<br>",
                enc, esc, (int)results[i].rssi,
                results[i].saved ? " &nbsp;<i>saved</i>" : "");
        }
        len = http_page_append(page, len, 4096,
            "</div>"
            "<p><a href='/networks/scan'>Scan again</a></p><hr>");
    }

    /* Saved networks */
    wifi_network_t saved[WIFI_MAX_SAVED_NETWORKS];
    int saved_count = wifi_manager_get_saved_networks(saved, WIFI_MAX_SAVED_NETWORKS);

    len = http_page_append(page, len, 4096,
        "<div style='text-align:left;background:#ecf0f1;padding:10px;'>"
        "<b>Saved (%d/%d):</b><br>", saved_count, WIFI_MAX_SAVED_NETWORKS);

    if (saved_count == 0) {
        len = http_page_append(page, len, 4096, "<i>None yet</i><br>");
    }
    for (int i = 0; i < saved_count; i++) {
        char esc[64] = {0};
        html_escape(saved[i].ssid, esc, sizeof(esc));
        len = http_page_append(page, len, 4096,
            "%s%s &nbsp; <a href='/networks/delete?idx=%d' style='color:#e74c3c;'>[remove]</a><br>",
            esc, saved[i].hidden ? " <i>(hidden)</i>" : "", i);
    }
    len = http_page_append(page, len, 4096, "</div><br>");

    /* Add network form */
    len = http_page_append(page, len, 4096,
        "<form action='/networks/add' method='post'>"
        "<p>SSID:<br><input type='text' name='ssid' size='20' maxlength='32'></p>"
        "<p>Password: (optional)<br><input type='password' name='pass' size='20' maxlength='63'></p>"
        "<p><label><input type='checkbox' name='hidden' value='1'> "
        "This network is hidden (not broadcasting its name)</label></p>"
        "<p><input type='submit' value='Add Network' style='font-size:110%%;'></p>"
        "</form>");

    len = http_page_append(page, len, 4096, "%s", PAGE_NETWORKS_FOOTER);

    esp_err_t r = httpd_resp_sendstr(req, page);
    free(page);
    return r;
}

esp_err_t handler_networks_add_post(httpd_req_t *req) {
    char buf[256] = {0};

    int rec = httpd_req_recv(req, buf, sizeof(buf) - 1);

    if (rec <= 0) {
        return ESP_FAIL;
    }

    buf[rec] = '\0';

    char ssid_enc[128] = {0};
    char pass_enc[128] = {0};
    char hid_s[8] = {0};

    char ssid[64] = {0};
    char pass[64] = {0};

    if (httpd_query_key_value(
            buf,
            "ssid",
            ssid_enc,
            sizeof(ssid_enc)
        ) == ESP_OK) {

        httpd_query_key_value(
            buf,
            "pass",
            pass_enc,
            sizeof(pass_enc)
        );

        url_decode(
            ssid_enc,
            ssid,
            sizeof(ssid)
        );

        url_decode(
            pass_enc,
            pass,
            sizeof(pass)
        );

        bool hidden =
            (httpd_query_key_value(
                buf,
                "hidden",
                hid_s,
                sizeof(hid_s)
            ) == ESP_OK);

        wifi_manager_add_network(
            ssid,
            pass,
            hidden
        );

        app_state_set(APP_WIFI_CONNECTING);

        wifi_manager_start_connect();
    }

    httpd_resp_set_status(req, "302 Found");

    httpd_resp_set_hdr(
        req,
        "Location",
        "/"
    );

    return httpd_resp_send(req, NULL, 0);
}

esp_err_t handler_networks_delete(httpd_req_t *req) {
    char query[64] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char idx_s[8] = {0};
        if (httpd_query_key_value(query, "idx", idx_s, sizeof(idx_s)) == ESP_OK) {
            int idx = atoi(idx_s);
            wifi_manager_remove_network(idx);
        }
    }
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "/networks");
    return httpd_resp_send(req, NULL, 0);
}

esp_err_t handler_networks_scan(httpd_req_t *req) {
    wifi_manager_scan_start();
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "/networks");
    return httpd_resp_send(req, NULL, 0);
}

esp_err_t handler_networks_connect_get(httpd_req_t *req) {
    set_no_cache(req, "text/html");

    char query[128] = {0};
    char ssid_raw[100] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char ssid_enc[100] = {0};
        if (httpd_query_key_value(query, "ssid", ssid_enc, sizeof(ssid_enc)) == ESP_OK) {
            url_decode(ssid_enc, ssid_raw, sizeof(ssid_raw));
        }
    }

    if (strlen(ssid_raw) == 0) {
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", "/networks");
        return httpd_resp_send(req, NULL, 0);
    }

    char esc[64] = {0};
    html_escape(ssid_raw, esc, sizeof(esc));

    char *page = malloc(1536);
    if (!page) return ESP_ERR_NO_MEM;
    snprintf(page, 1536, PAGE_CONNECT_PROMPT_FMT, esc, esc);
    esp_err_t r = httpd_resp_sendstr(req, page);
    free(page);
    return r;
}

static void reboot_task(void *arg) {
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
}

esp_err_t handler_reboot(httpd_req_t *req) {
    httpd_resp_sendstr(req,
        "<html><body><p>Rebooting...</p></body></html>");
    safe_task_create(reboot_task, "reboot", 2048, NULL, 3, NULL);
    return ESP_OK;
}

esp_err_t handler_name_post(httpd_req_t *req) {
    char buf[128] = {0};
    int rec = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (rec <= 0) return ESP_FAIL;
    buf[rec] = '\0';

    char raw[128] = {0};
    if (httpd_query_key_value(buf, "name", raw, sizeof(raw)) == ESP_OK) {
        char name[DEVICE_NAME_MAX + 1] = {0};
        url_decode(raw, name, sizeof(name));
        if (device_name_set(name)) {
            httpd_resp_sendstr(req,
                "<html><body><p>Saved. Rebooting...</p></body></html>");
            safe_task_create(reboot_task, "reboot", 2048, NULL, 3, NULL);
            return ESP_OK;
        }
    }

    /* Empty or too-long name — reject without saving or rebooting. */
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "/name");
    return httpd_resp_send(req, NULL, 0);
}

esp_err_t handler_favicon(httpd_req_t *req) {
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, NULL, 0);
}

esp_err_t handler_404(httpd_req_t *req, httpd_err_code_t err) {
    (void)err;
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://" GW_IP_STR "/");
    return httpd_resp_send(req, NULL, 0);
}
