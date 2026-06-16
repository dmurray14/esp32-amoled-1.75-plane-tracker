/*
 * Plane Tracker — Waveshare ESP32-S3-Touch-AMOLED-1.75
 *
 * Round 466x466 radar scope of all aircraft in range (adsb.lol ADS-B feed).
 * Features:
 *   - AP mode with DHCP + captive portal for initial WiFi setup
 *   - Web interface for settings (works in both AP and STA mode)
 *   - Persistent config via NVS (Preferences)
 *   - LVGL radar UI: in-range aircraft as blips, closest in a tap-toggle hero
 *     card, pinch to zoom the range
 */

#include <Arduino.h>
#include "pin_config.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <math.h>

#include "lvgl.h"
#include "display.h"
#include "touch.h"
#include "adsb.h"
#include "radar.h"

// ============================================
// Constants
// ============================================
#define AP_SSID_PREFIX   "PlaneTracker-"
#define AP_IP            IPAddress(192,168,4,1)
#define AP_GATEWAY       IPAddress(192,168,4,1)
#define AP_SUBNET        IPAddress(255,255,255,0)
#define DNS_PORT         53
#define WEB_PORT         80
#define WIFI_TIMEOUT_MS      15000
#define TOUCH_RESET_HOLD_MS  3000
#define POLL_RADIUS_NM       20    // always fetch the widest scope range

// ============================================
// State machine
// ============================================
enum AppState {
    STATE_AP_MODE,
    STATE_CONNECTING,
    STATE_TRACKING,
};

static AppState app_state = STATE_AP_MODE;

// ============================================
// Config (persisted via NVS)
// ============================================
static Preferences prefs;
static String cfg_ssid;
static String cfg_pass;
static float  cfg_lat       = 39.8729f;   // default: Philadelphia Intl (PHL)
static float  cfg_lon       = -75.2437f;
static int    cfg_range_default = 10;   // default on-scope range (nm): 2/5/10/20
static int    cfg_refresh_s = 5;   // adsb.lol poll interval (s); be kind to a free API
static int    cfg_heading   = 0;   // device "up" direction in degrees (0=N, 90=E, etc.)
static int    cfg_rotation  = 0;   // display rotation 0/90/180/270 (physical mount)
static bool   cfg_suppress_ground = true;   // hide aircraft on the ground
static bool   cfg_trails = true;            // draw position-history trails

// ============================================
// Networking
// ============================================
static WebServer server(WEB_PORT);
static DNSServer dnsServer;
static bool     ap_active = false;

// ============================================
// Aircraft data (see adsb.{h,cpp})
// ============================================
static AircraftSet g_ac;
static unsigned long last_fetch_ms = 0;
static String sta_ip_str = "";

// LVGL widgets
static lv_obj_t *scr_ap     = NULL;
static lv_obj_t *scr_conn   = NULL;
// AP screen
static lv_obj_t *ap_ssid_label = NULL;
static lv_obj_t *ap_ip_label   = NULL;

// Connecting screen
static lv_obj_t *conn_label = NULL;

// ============================================
// Helper: style a label
// ============================================
static void style_label(lv_obj_t *lbl, uint32_t color, const lv_font_t *font)
{
    lv_obj_set_style_text_color(lbl, lv_color_hex(color), 0);
    lv_obj_set_style_text_font(lbl, font, 0);
}

// ============================================
// UI: AP Mode screen
// ============================================
static void build_screen_ap(void)
{
    scr_ap = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_ap, lv_color_hex(0x000000), 0);

    lv_obj_t *icon = lv_label_create(scr_ap);
    lv_label_set_text(icon, LV_SYMBOL_WIFI);
    style_label(icon, 0xFF6B35, &lv_font_montserrat_36);
    lv_obj_align(icon, LV_ALIGN_TOP_MID, 0, 52);

    lv_obj_t *title = lv_label_create(scr_ap);
    lv_label_set_text(title, "Plane Tracker");
    style_label(title, 0x00E5FF, &lv_font_montserrat_36);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 98);

    lv_obj_t *sub = lv_label_create(scr_ap);
    lv_label_set_text(sub, "Setup Mode");
    style_label(sub, 0x888899, &lv_font_montserrat_24);
    lv_obj_align(sub, LV_ALIGN_TOP_MID, 0, 144);

    // Divider
    lv_obj_t *sep = lv_obj_create(scr_ap);
    lv_obj_set_size(sep, 300, 1);
    lv_obj_align(sep, LV_ALIGN_TOP_MID, 0, 186);
    lv_obj_set_style_bg_color(sep, lv_color_hex(0x333355), 0);
    lv_obj_set_style_border_width(sep, 0, 0);

    lv_obj_t *step1 = lv_label_create(scr_ap);
    lv_label_set_text(step1, "1. Connect to WiFi");
    style_label(step1, 0xAAAAAA, &lv_font_montserrat_20);
    lv_obj_align(step1, LV_ALIGN_TOP_MID, 0, 206);

    ap_ssid_label = lv_label_create(scr_ap);
    lv_label_set_text(ap_ssid_label, "PlaneTracker-XXXX");
    style_label(ap_ssid_label, 0xFF6B35, &lv_font_montserrat_24);
    lv_obj_align(ap_ssid_label, LV_ALIGN_TOP_MID, 0, 232);

    lv_obj_t *step2 = lv_label_create(scr_ap);
    lv_label_set_text(step2, "2. Open browser to");
    style_label(step2, 0xAAAAAA, &lv_font_montserrat_20);
    lv_obj_align(step2, LV_ALIGN_TOP_MID, 0, 278);

    ap_ip_label = lv_label_create(scr_ap);
    lv_label_set_text(ap_ip_label, "http://192.168.4.1");
    style_label(ap_ip_label, 0x51CF66, &lv_font_montserrat_24);
    lv_obj_align(ap_ip_label, LV_ALIGN_TOP_MID, 0, 304);

    lv_obj_t *step3 = lv_label_create(scr_ap);
    lv_label_set_text(step3, "3. Enter WiFi info & location");
    style_label(step3, 0xAAAAAA, &lv_font_montserrat_20);
    lv_obj_set_style_text_align(step3, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(step3, LV_ALIGN_TOP_MID, 0, 350);

    lv_obj_t *hint = lv_label_create(scr_ap);
    lv_label_set_text(hint, "Any URL redirects to setup");
    style_label(hint, 0x555577, &lv_font_montserrat_18);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -44);
}

// ============================================
// UI: Connecting screen
// ============================================
static void build_screen_connecting(void)
{
    scr_conn = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_conn, lv_color_hex(0x000000), 0);

    lv_obj_t *spinner = lv_spinner_create(scr_conn, 1000, 60);
    lv_obj_set_size(spinner, 120, 120);
    lv_obj_align(spinner, LV_ALIGN_CENTER, 0, -50);
    lv_obj_set_style_arc_color(spinner, lv_color_hex(0x00E5FF), LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(spinner, lv_color_hex(0x1A1A2E), LV_PART_MAIN);

    conn_label = lv_label_create(scr_conn);
    lv_label_set_text(conn_label, "Connecting\nto WiFi...");
    style_label(conn_label, 0xAAAAAA, &lv_font_montserrat_28);
    lv_obj_set_style_text_align(conn_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(conn_label, LV_ALIGN_CENTER, 0, 60);

    lv_obj_t *hint = lv_label_create(scr_conn);
    lv_label_set_text(hint, "Hold screen 3s to reset WiFi");
    style_label(hint, 0x555577, &lv_font_montserrat_18);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -44);
}

// ============================================
// Config load/save
// ============================================
static void config_load(void)
{
    prefs.begin("ptcfg", true);
    cfg_ssid      = prefs.getString("ssid", "");
    cfg_pass      = prefs.getString("pass", "");
    cfg_lat       = prefs.getFloat("lat", 39.8729f);
    cfg_lon       = prefs.getFloat("lon", -75.2437f);
    cfg_range_default = prefs.getInt("rng", 10);
    cfg_refresh_s = prefs.getInt("refresh", 5);
    cfg_heading   = prefs.getInt("heading", 0);
    cfg_rotation  = prefs.getInt("rot", 0);
    cfg_suppress_ground = prefs.getBool("noground", true);
    cfg_trails = prefs.getBool("trails", true);
    prefs.end();
    Serial.printf("Config: ssid=%s lat=%.3f lon=%.3f rng=%dnm t=%ds hdg=%d\n",
                  cfg_ssid.c_str(), cfg_lat, cfg_lon, cfg_range_default, cfg_refresh_s, cfg_heading);
}

static void config_save(void)
{
    prefs.begin("ptcfg", false);
    prefs.putString("ssid", cfg_ssid);
    prefs.putString("pass", cfg_pass);
    prefs.putFloat("lat", cfg_lat);
    prefs.putFloat("lon", cfg_lon);
    prefs.putInt("rng", cfg_range_default);
    prefs.putInt("refresh", cfg_refresh_s);
    prefs.putInt("heading", cfg_heading);
    prefs.putInt("rot", cfg_rotation);
    prefs.putBool("noground", cfg_suppress_ground);
    prefs.putBool("trails", cfg_trails);
    prefs.end();
    Serial.println("Config saved");
}

// ============================================
// Web server: HTML page
// ============================================
static String html_page(void)
{
    bool is_tracking = (app_state == STATE_TRACKING);

    String html = R"rawhtml(<!DOCTYPE html>
<html><head><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Plane Tracker</title>
<style>
*{box-sizing:border-box;margin:0;padding:0}
body{font-family:-apple-system,sans-serif;background:#0a0a14;color:#ccc;padding:20px;max-width:480px;margin:0 auto}
h1{color:#00e5ff;margin-bottom:4px;font-size:22px}
.sub{color:#666;margin-bottom:20px;font-size:13px}
.card{background:#12122a;border:1px solid #222244;border-radius:12px;padding:16px;margin-bottom:16px}
.card h2{color:#ff6b35;font-size:16px;margin-bottom:12px}
label{display:block;color:#888;font-size:13px;margin-bottom:4px;margin-top:10px}
input,select{width:100%;padding:10px;background:#1a1a2e;border:1px solid #333;border-radius:8px;color:#fff;font-size:15px}
input:focus{border-color:#00e5ff;outline:none}
.row{display:flex;gap:10px}
.row>*{flex:1}
button{width:100%;padding:12px;border:none;border-radius:8px;font-size:16px;font-weight:600;cursor:pointer;margin-top:12px}
.btn-save{background:#00e5ff;color:#000}
.btn-reset{background:#333;color:#ff6b6b;margin-top:8px}
.status{padding:10px;border-radius:8px;text-align:center;margin-bottom:16px;font-size:14px}
.status.ok{background:#1a3a2a;color:#51cf66;border:1px solid #2a4a3a}
.status.ap{background:#2a2a1a;color:#ff6b35;border:1px solid #4a3a1a}
</style></head><body>
<h1>)rawhtml";
    html += String(LV_SYMBOL_GPS) + " Plane Tracker</h1>";
    html += "<p class=\"sub\">Waveshare ESP32-S3-AMOLED-1.75</p>";

    if (is_tracking) {
        html += "<div class=\"status ok\">Connected to <b>" + cfg_ssid + "</b> &mdash; " + sta_ip_str + "</div>";
    } else {
        html += "<div class=\"status ap\">Setup Mode &mdash; Not connected to WiFi</div>";
    }

    html += R"rawhtml(
<form method="POST" action="/save">
<div class="card">
<h2>WiFi Settings</h2>
<label>SSID</label>
<input name="ssid" value=")rawhtml";
    html += cfg_ssid;
    html += R"rawhtml(" placeholder="Your WiFi network" required>
<label>Password</label>
<input name="pass" type="password" value=")rawhtml";
    html += cfg_pass;
    html += R"rawhtml(" placeholder="WiFi password">
</div>

<div class="card">
<h2>Location</h2>
<div class="row">
<div><label>Latitude</label>
<input name="lat" type="number" step="0.001" value=")rawhtml";
    html += String(cfg_lat, 4);
    html += R"rawhtml(" required></div>
<div><label>Longitude</label>
<input name="lon" type="number" step="0.001" value=")rawhtml";
    html += String(cfg_lon, 4);
    html += R"rawhtml(" required></div>
</div>
<p style="color:#555;font-size:12px;margin-top:8px">Tip: find your coords at maps.google.com</p>
</div>

<div class="card">
<h2>Tracking</h2>
<div class="row">
<div><label>Refresh (sec)</label>
<input name="refresh" type="number" min="1" max="60" value=")rawhtml";
    html += String(cfg_refresh_s);
    html += R"rawhtml("></div>
</div>
<label>Device Facing (&deg;)</label>
<input name="heading" type="number" min="0" max="359" value=")rawhtml";
    html += String(cfg_heading);
    html += R"rawhtml(" placeholder="0 = North, 90 = East">
</div>

<button type="submit" class="btn-save">Save &amp; Reboot</button>
</form>

<div class="card">
<h2>Display Rotation</h2>
<p style="color:#777;font-size:12px;margin-bottom:10px">Rotate the whole screen to match how the device is mounted. Updates live, no save needed.</p>
<input id="rot" type="range" min="0" max="270" step="90" style="width:100%" value=")rawhtml";
    html += String(cfg_rotation);
    html += R"rawhtml(">
<div style="text-align:center;color:#00e5ff;font-size:20px;font-weight:600;margin-top:8px"><span id="rotv"></span>&deg;</div>
</div>
<script>
var R=document.getElementById('rot');
function setRot(v){document.getElementById('rotv').textContent=v;fetch('/rotate?deg='+v);}
document.getElementById('rotv').textContent=R.value;
R.oninput=function(){setRot(this.value);};
</script>

<div class="card">
<h2>Default Range</h2>
<input id="rng" type="range" min="0" max="3" step="1" style="width:100%" value=")rawhtml";
    html += String(cfg_range_default == 2 ? 0 : cfg_range_default == 5 ? 1 : cfg_range_default == 20 ? 3 : 2);
    html += R"rawhtml(">
<div style="text-align:center;color:#00e5ff;font-size:20px;font-weight:600;margin-top:8px"><span id="rngv"></span> nm</div>
</div>
<script>
var RGV=[2,5,10,20];var RG=document.getElementById('rng');
document.getElementById('rngv').textContent=RGV[RG.value];
RG.oninput=function(){var nm=RGV[this.value];document.getElementById('rngv').textContent=nm;fetch('/range?nm='+nm);};
</script>

<div class="card">
<h2>Filters</h2>
<label style="display:flex;align-items:center;gap:10px;cursor:pointer"><input id="grd" type="checkbox" style="width:auto" )rawhtml";
    html += cfg_suppress_ground ? "checked" : "";
    html += R"rawhtml(> Suppress ground traffic</label>
<label style="display:flex;align-items:center;gap:10px;cursor:pointer;margin-top:8px"><input id="trl" type="checkbox" style="width:auto" )rawhtml";
    html += cfg_trails ? "checked" : "";
    html += R"rawhtml(> Position trails</label>
</div>
<script>
document.getElementById('grd').onchange=function(){fetch('/ground?on='+(this.checked?1:0));};
document.getElementById('trl').onchange=function(){fetch('/trails?on='+(this.checked?1:0));};
</script>

<button class="btn-save" onclick="fetch('/displaytest');return false;">Display Test (5s)</button>

<form method="POST" action="/reset">
<button type="submit" class="btn-reset">Reset WiFi &amp; Enter Setup Mode</button>
</form>
</body></html>)rawhtml";
    return html;
}

static void handle_root(void)
{
    server.send(200, "text/html", html_page());
}

static void handle_save(void)
{
    cfg_ssid      = server.arg("ssid");
    cfg_pass      = server.arg("pass");
    cfg_lat       = server.arg("lat").toFloat();
    cfg_lon       = server.arg("lon").toFloat();
    cfg_refresh_s = server.arg("refresh").toInt();
    cfg_heading   = server.arg("heading").toInt();
    if (cfg_refresh_s < 1) cfg_refresh_s = 1;
    if (cfg_refresh_s > 60) cfg_refresh_s = 60;
    cfg_heading = ((cfg_heading % 360) + 360) % 360;
    config_save();
    server.send(200, "text/html",
        "<html><body style='background:#0a0a14;color:#51cf66;font-family:sans-serif;text-align:center;padding:60px'>"
        "<h1>Saved!</h1><p>Rebooting...</p></body></html>");
    delay(1000);
    ESP.restart();
}

static void handle_reset(void)
{
    prefs.begin("ptcfg", false);
    prefs.putString("ssid", "");
    prefs.putString("pass", "");
    prefs.end();
    server.send(200, "text/html",
        "<html><body style='background:#0a0a14;color:#ff6b35;font-family:sans-serif;text-align:center;padding:60px'>"
        "<h1>WiFi Reset</h1><p>Entering setup mode...</p></body></html>");
    delay(1000);
    ESP.restart();
}

static void handle_not_found(void)
{
    // Captive portal: redirect everything to root
    server.sendHeader("Location", "http://192.168.4.1/", true);
    server.send(302, "text/plain", "");
}

// Live display-rotation update (no reboot). GET /rotate?deg=0|90|180|270
static void handle_rotate(void)
{
    int deg = server.arg("deg").toInt();
    if (deg != 0 && deg != 90 && deg != 180 && deg != 270) {
        server.send(400, "text/plain", "bad deg");
        return;
    }
    cfg_rotation = deg;
    display_set_rotation(deg);
    prefs.begin("ptcfg", false);
    prefs.putInt("rot", cfg_rotation);
    prefs.end();
    server.send(200, "text/plain", "ok");
}

// Live ground-traffic filter toggle. GET /ground?on=0|1
static void handle_ground(void)
{
    cfg_suppress_ground = (server.arg("on").toInt() != 0);
    prefs.begin("ptcfg", false);
    prefs.putBool("noground", cfg_suppress_ground);
    prefs.end();
    server.send(200, "text/plain", "ok");
}

// Live position-trail toggle. GET /trails?on=0|1
static void handle_trails(void)
{
    cfg_trails = (server.arg("on").toInt() != 0);
    radar_set_trails(cfg_trails);
    prefs.begin("ptcfg", false);
    prefs.putBool("trails", cfg_trails);
    prefs.end();
    server.send(200, "text/plain", "ok");
}

// Live default-range slider. GET /range?nm=2|5|10|20
static void handle_range(void)
{
    int nm = server.arg("nm").toInt();
    if (nm != 2 && nm != 5 && nm != 10 && nm != 20) { server.send(400, "text/plain", "bad nm"); return; }
    cfg_range_default = nm;
    radar_set_range(nm);
    prefs.begin("ptcfg", false);
    prefs.putInt("rng", cfg_range_default);
    prefs.end();
    server.send(200, "text/plain", "ok");
}

// One-shot 5s display test pattern. GET /displaytest
static void handle_displaytest(void)
{
    if (lvgl_lock(-1)) { radar_display_test(); lvgl_unlock(); }
    server.send(200, "text/plain", "ok");
}

// ============================================
// Start AP mode
// ============================================
static void start_ap_mode(void)
{
    WiFi.mode(WIFI_AP);

    // Generate unique SSID from MAC
    uint8_t mac[6];
    WiFi.macAddress(mac);
    char ssid[32];
    snprintf(ssid, sizeof(ssid), "%s%02X%02X", AP_SSID_PREFIX, mac[4], mac[5]);

    WiFi.softAPConfig(AP_IP, AP_GATEWAY, AP_SUBNET);
    WiFi.softAP(ssid);

    // Start DNS server for captive portal (redirect all domains to us)
    dnsServer.setErrorReplyCode(DNSReplyCode::NoError);
    dnsServer.start(DNS_PORT, "*", AP_IP);

    server.on("/", HTTP_GET, handle_root);
    server.on("/save", HTTP_POST, handle_save);
    server.on("/reset", HTTP_POST, handle_reset);
    server.on("/rotate", HTTP_GET, handle_rotate);
    server.on("/ground", HTTP_GET, handle_ground);
    server.on("/trails", HTTP_GET, handle_trails);
    server.on("/range", HTTP_GET, handle_range);
    server.on("/displaytest", HTTP_GET, handle_displaytest);
    server.on("/generate_204", handle_root);   // Android captive portal
    server.on("/fwlink", handle_root);          // Windows captive portal
    server.onNotFound(handle_not_found);
    server.begin();
    ap_active = true;

    app_state = STATE_AP_MODE;
    Serial.printf("AP mode: SSID=%s IP=%s\n", ssid, WiFi.softAPIP().toString().c_str());

    if (lvgl_lock(-1)) {
        lv_label_set_text(ap_ssid_label, ssid);
        lv_scr_load(scr_ap);
        lvgl_unlock();
    }
}

// ============================================
// Connect to WiFi
// ============================================
static bool connect_wifi(void)
{
    if (cfg_ssid.isEmpty()) return false;

    app_state = STATE_CONNECTING;
    if (lvgl_lock(-1)) {
        char buf[64];
        snprintf(buf, sizeof(buf), "Connecting to\n%s...", cfg_ssid.c_str());
        lv_label_set_text(conn_label, buf);
        lv_scr_load(scr_conn);
        lvgl_unlock();
    }

    WiFi.mode(WIFI_STA);
    WiFi.begin(cfg_ssid.c_str(), cfg_pass.c_str());

    unsigned long start = millis();
    unsigned long touch_start = 0;
    bool touch_held = false;

    while (WiFi.status() != WL_CONNECTED && (millis() - start) < WIFI_TIMEOUT_MS) {
        // Poll touch for long-press WiFi reset
        int16_t tx[2], ty[2];
        if (touch_read_raw(tx, ty) >= 1) {
            if (!touch_held) {
                touch_held = true;
                touch_start = millis();
            } else if ((millis() - touch_start) >= TOUCH_RESET_HOLD_MS) {
                Serial.println("Touch reset triggered!");
                WiFi.disconnect();
                prefs.begin("ptcfg", false);
                prefs.putString("ssid", "");
                prefs.putString("pass", "");
                prefs.end();
                if (lvgl_lock(100)) {
                    lv_label_set_text(conn_label, "WiFi Reset!\nRebooting...");
                    lvgl_unlock();
                }
                delay(1000);
                ESP.restart();
            }

            // Show countdown feedback
            if (touch_held && lvgl_lock(50)) {
                unsigned long held = millis() - touch_start;
                int secs_left = (TOUCH_RESET_HOLD_MS - held + 999) / 1000;
                char buf[64];
                snprintf(buf, sizeof(buf), "Resetting in %d...", secs_left);
                lv_label_set_text(conn_label, buf);
                lvgl_unlock();
            }
        } else {
            if (touch_held) {
                // Released early — restore original text
                touch_held = false;
                if (lvgl_lock(50)) {
                    char buf[64];
                    snprintf(buf, sizeof(buf), "Connecting to\n%s...", cfg_ssid.c_str());
                    lv_label_set_text(conn_label, buf);
                    lvgl_unlock();
                }
            }
        }

        delay(50);
        Serial.print(".");
    }
    Serial.println();

    if (WiFi.status() == WL_CONNECTED) {
        sta_ip_str = WiFi.localIP().toString();
        Serial.printf("Connected! IP=%s\n", sta_ip_str.c_str());

        // Start web server on STA interface
        server.on("/", HTTP_GET, handle_root);
        server.on("/save", HTTP_POST, handle_save);
        server.on("/reset", HTTP_POST, handle_reset);
        server.on("/rotate", HTTP_GET, handle_rotate);
        server.on("/ground", HTTP_GET, handle_ground);
        server.on("/trails", HTTP_GET, handle_trails);
        server.on("/range", HTTP_GET, handle_range);
        server.on("/displaytest", HTTP_GET, handle_displaytest);
        server.begin();

        app_state = STATE_TRACKING;
        if (lvgl_lock(-1)) {
            lv_scr_load(radar_screen());
            lvgl_unlock();
        }
        return true;
    }

    Serial.println("WiFi connection failed");
    return false;
}

// ============================================
// Background task: fetch + update UI
// ============================================
static void tracker_task(void *arg)
{
    for (;;) {
        if (app_state == STATE_TRACKING) {
            unsigned long now = millis();

            if (now - last_fetch_ms >= (unsigned long)(cfg_refresh_s * 1000)) {
                last_fetch_ms = now;
                fetch_aircraft(cfg_lat, cfg_lon, POLL_RADIUS_NM, cfg_suppress_ground, &g_ac);

                if (lvgl_lock(500)) {
                    radar_update(&g_ac, g_ac.ok);
                    lvgl_unlock();
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(250));
    }
}

// ============================================
// LVGL touch input callback
// ============================================
static void touch_read_cb(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    static bool pinching = false;
    static float start_dist = 0;
    int16_t x[2], y[2];
    uint8_t n = touch_read_raw(x, y);

    if (n >= 2) {
        // Two fingers: drive radar zoom, suppress LVGL input (no stray taps)
        float dx = x[1] - x[0], dy = y[1] - y[0];
        float dist = sqrtf(dx * dx + dy * dy);
        if (!pinching) {
            pinching = true;
            start_dist = dist;
        } else {
            float ratio = start_dist > 1 ? dist / start_dist : 1.0f;
            if (ratio > 1.35f) { radar_zoom_step(-1); start_dist = dist; }       // spread -> zoom in
            else if (ratio < 0.74f) { radar_zoom_step(+1); start_dist = dist; }  // pinch -> zoom out
        }
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }

    pinching = false;
    if (n == 1) {
        data->point.x = x[0];
        data->point.y = y[0];
        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

// ============================================
// Arduino setup / loop
// ============================================
void setup()
{
    Serial.begin(115200);
    Serial.println("\n=== Plane Tracker ===");

    // Touch init (sets up shared I2C bus)
    touch_init();

    // Display + LVGL (registers touch_read_cb as the LVGL input device)
    display_init(touch_read_cb);

    // Load config (before building screens so heading is available for the radar)
    config_load();

    // Build all screens
    if (lvgl_lock(-1)) {
        build_screen_ap();
        build_screen_connecting();
        radar_create(cfg_heading);
        lv_scr_load(scr_conn); // temporary
        lvgl_unlock();
    }

    // Restore saved display rotation (physical mount compensation)
    display_set_rotation(cfg_rotation);
    radar_set_trails(cfg_trails);
    radar_set_range(cfg_range_default);

    // Decide: AP mode or connect
    if (cfg_ssid.isEmpty()) {
        start_ap_mode();
    } else {
        if (!connect_wifi()) {
            Serial.println("Falling back to AP mode");
            start_ap_mode();
        }
    }

    // Start tracker background task
    xTaskCreate(tracker_task, "Tracker", 8192, NULL, 1, NULL);
}

void loop()
{
    // Handle web server + DNS (captive portal)
    if (ap_active) {
        dnsServer.processNextRequest();
    }
    server.handleClient();
    delay(2);
}
