//
//  webUi.cpp
//  Uses ESP32 built-in WebServer (avoids ESPAsyncWebServer/mbedtls link issues on core 2.0.x)
//  Live metrics: HTTP /refresh on :80, WebSocket push on :81 (Links2004 WebSockets).
//

#include "webUi.h"

#include <WiFi.h>
#include <esp_wifi.h>
#include <WebServer.h>
#include <WebSocketsServer.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <ArduinoOTA.h>

#include "carDataVariables.h"

static WebServer server(80);
static WebSocketsServer metricsWs(WEB_WS_PORT);
static unsigned long lastMetricsPushMs = 0;
static const unsigned long METRICS_WS_PUSH_MS = 100;
static Preferences wifiPrefs;
static String staSsid;
static String staPass;
static String staError;
static unsigned long lastStaAttempt = 0;
static unsigned long staJoinStarted = 0;
static bool staJoinPending = false;
static bool otaStarted = false;

static String jsonEscape(const String &in) {
    String out;
    out.reserve(in.length() + 4);
    for (size_t i = 0; i < in.length(); i++) {
        char c = in[i];
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        if (c == '\n' || c == '\r') {
            continue;
        }
        out += c;
    }
    return out;
}

static void loadHomeWifi() {
    wifiPrefs.begin("canserver", true);
    staSsid = wifiPrefs.getString("sta_ssid", "");
    staPass = wifiPrefs.getString("sta_pass", "");
    wifiPrefs.end();
}

static void saveHomeWifi(const String &ssid, const String &pass) {
    wifiPrefs.begin("canserver", false);
    wifiPrefs.putString("sta_ssid", ssid);
    wifiPrefs.putString("sta_pass", pass);
    wifiPrefs.end();
    staSsid = ssid;
    staPass = pass;
}

static void clearHomeWifi() {
    wifiPrefs.begin("canserver", false);
    wifiPrefs.remove("sta_ssid");
    wifiPrefs.remove("sta_pass");
    wifiPrefs.end();
    staSsid = "";
    staPass = "";
}

static const char *wifiStatusText(wl_status_t st) {
    switch (st) {
        case WL_CONNECTED:
            return "Connected";
        case WL_NO_SSID_AVAIL:
            return "Home network not found. ESP32 needs a 2.4 GHz SSID.";
        case WL_CONNECT_FAILED:
            return "Join failed. Check the password.";
        case WL_CONNECTION_LOST:
            return "Connection lost";
        default:
            return "Connecting";
    }
}

static void startHomeWifi() {
    if (staSsid.length() == 0) {
        return;
    }
    staError = "";
    staJoinStarted = millis();
    Serial.print("webUi: joining home WiFi ");
    Serial.println(staSsid);
    WiFi.begin(staSsid.c_str(), staPass.c_str());
    lastStaAttempt = millis();
}

static void serviceHomeWifi() {
    if (staJoinPending) {
        staJoinPending = false;
        startHomeWifi();
    }
    if (staSsid.length() == 0) {
        return;
    }

    wl_status_t st = WiFi.status();
    if (st == WL_CONNECTED) {
        static bool loggedHomeIp = false;
        if (!loggedHomeIp) {
            Serial.print("webUi: home WiFi IP ");
            Serial.println(WiFi.localIP());
            loggedHomeIp = true;
        }
        staError = "";
        return;
    }

    if (staJoinStarted != 0 && millis() - staJoinStarted > 15000) {
        staError = wifiStatusText(st);
        if (st == WL_DISCONNECTED || st == WL_IDLE_STATUS) {
            staError = "Still trying. ESP32 can only join 2.4 GHz Wi-Fi.";
        }
    }

    if (millis() - lastStaAttempt > 20000) {
        startHomeWifi();
    }
}

static void startOta() {
    if (otaStarted) {
        return;
    }
    ArduinoOTA.setHostname("canserver");
    ArduinoOTA.setPassword(WEB_AP_PASS);
    ArduinoOTA.onStart([]() {
        Serial.println("OTA: start");
    });
    ArduinoOTA.onEnd([]() {
        Serial.println("OTA: end");
    });
    ArduinoOTA.onError([](ota_error_t err) {
        Serial.print("OTA: error ");
        Serial.println((int)err);
    });
    ArduinoOTA.begin();
    otaStarted = true;
    Serial.println("OTA: ready on port 3232, password matches SoftAP");
}

static const char HOME_PAGE[] PROGMEM = R"HTML(
<!DOCTYPE html>
<html lang="en" data-theme="dark" data-tile-size="l" data-tile-secondary-size="l">
<head>
  <meta charset="utf-8"/>
  <meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover"/>
  <title>CANserver</title>
  <style>
    :root, [data-theme="light"] {
      --bg:#E4E4E7; --card:#F4F4F5; --card2:#E4E4E7; --ink:#1C1C1E; --muted:#6E6E73;
      --card-rgb:244,244,245; --card2-rgb:228,228,231;
      --line:rgba(28,28,30,.12); --amber:#E0B03A; --green:#3A3A3C; --red:#C4372C;
      --on:#1C1C1E; --on-ink:#F5F5F7; --bar:#1C1C1E; --bar-ink:#F5F5F7;
      --fill:rgba(28,28,30,.14); --fill-low:rgba(196,55,44,.42); --fill-water:rgba(46,122,184,.4);
      --tile-alpha:.72; --tile-text:1; --tile-secondary:2;
    }
    [data-theme="dark"] {
      --bg:#1C1C1E; --card:#2C2C2E; --card2:#3A3A3C; --ink:#F5F5F7; --muted:#A1A1A6;
      --card-rgb:44,44,46; --card2-rgb:58,58,60;
      --line:rgba(255,255,255,.08); --amber:#E0B03A; --green:#D1D1D6; --red:#E26A5C;
      --on:#F5F5F7; --on-ink:#1C1C1E; --bar:#111113; --bar-ink:#F5F5F7;
      --fill:rgba(255,255,255,.12); --fill-low:rgba(226,106,92,.4); --fill-water:rgba(86,168,214,.46);
      --tile-alpha:.72; --tile-text:1; --tile-secondary:2;
    }
    html[data-tile-size="s"] { --tile-text:.78; }
    html[data-tile-size="m"] { --tile-text:.9; }
    html[data-tile-size="l"] { --tile-text:1; }
    html[data-tile-size="xl"] { --tile-text:1.22; }
    html[data-tile-secondary-size="s"] { --tile-secondary:1.56; }
    html[data-tile-secondary-size="m"] { --tile-secondary:1.8; }
    html[data-tile-secondary-size="l"] { --tile-secondary:2; }
    html[data-tile-secondary-size="xl"] { --tile-secondary:2.44; }
    * { box-sizing:border-box; }
    html, body { height:100%; height:100dvh; overflow:hidden; }
    body {
      margin:0; color:var(--ink);
      font-family:-apple-system,"SF Pro Display","Segoe UI",Roboto,system-ui,sans-serif;
      font-variant-numeric:tabular-nums;
      display:flex; flex-direction:column; min-height:0;
      background-color:var(--bg);
      background-image:url("data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='360' height='280' viewBox='0 0 360 280'%3E%3Cg fill='none' stroke='rgba(142,142,147,.28)' stroke-width='1.15'%3E%3Cellipse cx='92' cy='78' rx='78' ry='52'/%3E%3Cellipse cx='92' cy='78' rx='58' ry='38'/%3E%3Cellipse cx='92' cy='78' rx='38' ry='24'/%3E%3Cellipse cx='92' cy='78' rx='18' ry='11'/%3E%3Cellipse cx='248' cy='168' rx='92' ry='64'/%3E%3Cellipse cx='248' cy='168' rx='70' ry='48'/%3E%3Cellipse cx='248' cy='168' rx='48' ry='32'/%3E%3Cellipse cx='248' cy='168' rx='26' ry='16'/%3E%3Cpath d='M18 214 C62 188 108 236 156 208 S246 176 292 206 S348 246 372 228'/%3E%3Cpath d='M-8 248 C48 222 102 268 158 240 S250 214 312 246'/%3E%3Cpath d='M168 28 C214 8 268 42 312 22'/%3E%3Cpath d='M176 48 C222 30 270 62 318 44'/%3E%3C/g%3E%3C/svg%3E");
      background-size:360px 280px;
      padding-top:env(safe-area-inset-top);
      padding-bottom:env(safe-area-inset-bottom);
    }
    body[data-bg="solid"] { background-image:none; }
    .shell { flex:1; display:flex; min-height:0; overflow:hidden; padding:12px 12px 8px; gap:12px; position:relative; }
    .rail {
      position:absolute; left:50%; bottom:calc(10px + env(safe-area-inset-bottom));
      transform:translateX(-50%);
      display:flex; flex-direction:row; align-items:stretch; gap:2px;
      padding:6px; border-radius:28px; z-index:12; max-width:calc(100% - 16px);
      overflow-x:auto; overflow-y:hidden; -webkit-overflow-scrolling:touch;
      background:rgba(44,44,46,.46);
      border:1px solid rgba(255,255,255,.2);
      box-shadow:0 12px 32px rgba(0,0,0,.34), inset 0 1px 0 rgba(255,255,255,.24);
      backdrop-filter:blur(22px) saturate(1.7);
      -webkit-backdrop-filter:blur(22px) saturate(1.7);
      transition:transform .22s ease, opacity .22s ease;
    }
    .rail.nav-away {
      transform:translateX(-50%) translateY(calc(100% + 28px));
      opacity:0; pointer-events:none;
    }
    .nav-handle {
      position:absolute; left:50%; bottom:calc(6px + env(safe-area-inset-bottom));
      transform:translateX(-50%); z-index:13;
      width:72px; height:28px; padding:0; border:0; border-radius:999px;
      background:rgba(44,44,46,.62); color:var(--ink); cursor:pointer;
      display:grid; place-items:center;
      border:1px solid rgba(255,255,255,.2);
      box-shadow:0 8px 20px rgba(0,0,0,.28);
      backdrop-filter:blur(18px) saturate(1.6);
      -webkit-backdrop-filter:blur(18px) saturate(1.6);
      -webkit-tap-highlight-color:transparent;
    }
    [data-theme="light"] .nav-handle {
      background:rgba(244,244,245,.72); border-color:rgba(255,255,255,.78);
    }
    .nav-handle svg { width:22px; height:22px; stroke:currentColor; fill:none; stroke-width:2; stroke-linecap:round; stroke-linejoin:round; }
    body.nav-open .nav-handle { bottom:calc(86px + env(safe-area-inset-bottom)); }
    body.nav-open .nav-handle svg { transform:rotate(180deg); }
    [data-theme="light"] .rail {
      background:rgba(244,244,245,.58);
      border-color:rgba(255,255,255,.78);
      box-shadow:0 12px 28px rgba(28,28,30,.14), inset 0 1px 0 rgba(255,255,255,.9);
    }
    .rail button {
      position:relative; border:0; border-radius:22px; background:transparent; color:var(--muted);
      min-width:68px; min-height:54px; padding:6px 8px 5px; cursor:pointer;
      display:flex; flex-direction:column; align-items:center; justify-content:center; gap:3px;
      font-size:10px; font-weight:700; letter-spacing:.01em; flex:0 0 auto;
      -webkit-tap-highlight-color:transparent; touch-action:manipulation;
    }
    .rail button span:not(.page-delete) {
      max-width:72px; overflow:hidden; text-overflow:ellipsis; white-space:nowrap;
    }
    .rail .page-delete {
      display:none; position:absolute; top:-3px; right:-1px; z-index:2;
      width:18px; height:18px; padding:0; border:0; border-radius:50%;
      align-items:center; justify-content:center; cursor:pointer;
      background:rgba(28,28,30,.92); color:#F5F5F7;
      box-shadow:0 1px 3px rgba(0,0,0,.35);
    }
    .rail .page-delete svg { width:10px; height:10px; stroke:currentColor; fill:none; stroke-width:2.4; stroke-linecap:round; }
    [data-theme="light"] .rail .page-delete { background:rgba(244,244,245,.96); color:#1C1C1E; }
    body.tile-edit .rail button[data-page] { animation:tile-jiggle .3s ease-in-out infinite alternate; }
    body.tile-edit .rail button[data-page] .page-delete { display:flex; }
    .rail .page-add { display:none; }
    body.tile-edit .rail .page-add { display:flex; }
    .rail button svg { width:22px; height:22px; stroke:currentColor; fill:none; stroke-width:1.7; stroke-linecap:round; stroke-linejoin:round; flex-shrink:0; }
    .rail button.on {
      color:var(--ink);
      background:rgba(255,255,255,.16);
      box-shadow:inset 0 1px 0 rgba(255,255,255,.28);
    }
    [data-theme="light"] .rail button.on {
      background:rgba(255,255,255,.72);
      box-shadow:inset 0 1px 0 rgba(255,255,255,.95), 0 1px 2px rgba(28,28,30,.08);
    }
    .content { flex:1; min-width:0; min-height:0; display:flex; flex-direction:column; position:relative; overflow:hidden; }
    .pane:not(#pane-settings) { -webkit-user-select:none; user-select:none; -webkit-touch-callout:none; }
    .pane { display:none; }
    .pane.on { display:flex; flex-direction:column; flex:1; min-height:0; padding-bottom:78px; }
    .pane.slide { display:flex; flex-direction:column; position:absolute; inset:0; padding-bottom:78px; }
    body:not(.nav-open) .pane.on, body:not(.nav-open) .pane.slide { padding-bottom:36px; }
    .pane.snap { transition:transform .32s cubic-bezier(.22,.8,.28,1); }
    .page-dots {
      position:absolute; right:8px; top:50%; transform:translateY(-50%);
      display:flex; flex-direction:column; align-items:center; gap:7px; padding:10px 7px;
      border-radius:999px; background:rgba(17,17,19,.62);
      opacity:0; pointer-events:none; z-index:8;
      transition:opacity .4s ease;
    }
    .page-dots.on { opacity:1; transition-duration:.12s; }
    .page-dots i {
      width:7px; height:7px; border-radius:50%;
      background:rgba(245,245,247,.38);
    }
    .page-dots i.on { background:#F5F5F7; transform:scale(1.2); }
    .pane.on:not(.util):not(#pane-settings), .pane.slide:not(.util):not(#pane-settings) { touch-action:none; }
    .pane.util, .settings-body { touch-action:pan-y; }
    .pane.util.on, #pane-settings.on { overflow:hidden; }
    .pane.util.on { overflow:auto; }
    .pane.util > * { flex-shrink:0; }
    #pane-settings.on, #pane-settings.slide { display:flex; flex-direction:row; gap:10px; }
    .stage { flex:1; min-height:0; display:grid; grid-template-columns:minmax(0,1.15fr) minmax(240px,.85fr); gap:12px; }
    .driveboard {
      flex:1; min-height:0; display:grid;
      grid-template-columns:repeat(4, minmax(0,1fr));
      grid-template-rows:1.15fr 1fr 1fr 1fr;
      gap:10px;
    }
    .driveboard .tile { min-height:0; padding:12px 14px; justify-content:flex-start; }
    .driveboard .num { font-size:calc(clamp(48px, 10vh, 96px) * var(--tile-text)); }
    .drive-speed { grid-column:span 2; }
    .driveboard .batt-temp, .driveboard .fluid { grid-column:span 2; }
    .drive-speed .hero { text-align:left; margin-top:2px; }
    .drive-speed .hero .num { font-size:calc(clamp(48px, 10vh, 96px) * var(--tile-text)); }
    .tile.fluid > .fill { background:var(--fill-water); }
    .subline { margin-top:6px; color:var(--muted); font-size:calc(14px * var(--tile-secondary)); font-weight:650; line-height:1.25; }
    .viz, .tile, .half {
      background:rgba(var(--card-rgb), var(--tile-alpha)); border-radius:22px; min-height:0;
    }
    [data-metric] { position:relative; overflow:hidden; cursor:pointer; }
    [data-metric] > .fill {
      position:absolute; left:0; right:0; bottom:0; height:0;
      background:var(--fill); pointer-events:none; z-index:0;
      transition:height .18s ease-out, background-color .18s ease-out;
    }
    [data-metric].low > .fill { background:var(--fill-low); min-height:6px; }
    [data-metric].tile-info > .fill,
    [data-metric].tile-info > .meter,
    [data-metric].tile-info > .zero { display:none; }
    [data-metric].signal-overridden > .subline:not(.tile-secondary),
    [data-metric].signal-overridden > .temp-edge,
    [data-metric].signal-overridden > .num.temp,
    [data-metric].signal-overridden > .charge-pack { display:none; }
    .tile.fluid > .fill::before, .tile.fluid > .fill::after {
      content:""; position:absolute; left:0; top:-9px; width:calc(100% + 60px); height:18px;
      background:inherit; pointer-events:none;
      -webkit-mask-image:url("data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='60' height='18' viewBox='0 0 60 18'%3E%3Cpath d='M0 9 C10 1 20 1 30 9 S50 17 60 9 V18 H0 Z' fill='black'/%3E%3C/svg%3E");
      mask-image:url("data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='60' height='18' viewBox='0 0 60 18'%3E%3Cpath d='M0 9 C10 1 20 1 30 9 S50 17 60 9 V18 H0 Z' fill='black'/%3E%3C/svg%3E");
      -webkit-mask-size:60px 18px; mask-size:60px 18px;
      -webkit-mask-repeat:repeat-x; mask-repeat:repeat-x;
      animation:fluid-wave 2.6s linear infinite;
    }
    .tile.fluid > .fill::after {
      top:-6px; opacity:.5; animation-duration:3.8s; animation-direction:reverse;
    }
    .tile.fluid:not(.wet) > .fill::before, .tile.fluid:not(.wet) > .fill::after { display:none; }
    @keyframes fluid-wave {
      from { transform:translateX(0); }
      to { transform:translateX(-60px); }
    }
    .batt-temp { justify-content:space-between; }
    .driveboard .batt-temp { justify-content:space-between; }
    .batt-temp .temp-edge {
      display:flex; justify-content:center; align-items:baseline; gap:6px;
      color:var(--muted); font-size:calc(14px * var(--tile-text)); font-weight:700;
    }
    .batt-temp .num { text-align:center; }
    .pack-tile .num { margin-top:2px; }
    .pack-power { justify-content:space-between; }
    .driveboard .pack-power { justify-content:space-between; }
    .pack-power .temp-edge {
      display:flex; justify-content:center; align-items:baseline; gap:6px;
      color:var(--muted); font-size:calc(14px * var(--tile-text)); font-weight:700;
    }
    .pack-power .num, .pack-power .subline { text-align:center; }
    .pack-power > .fill {
      left:auto; right:10px; width:12px; top:50%; bottom:auto; height:0;
      border-radius:8px; background:rgba(28,28,30,.34);
      transition:height .18s ease-out, top .18s ease-out, bottom .18s ease-out, background-color .18s ease-out;
    }
    [data-theme="dark"] .pack-power > .fill { background:rgba(245,245,247,.42); }
    .pack-power > .fill.up { top:auto; bottom:50%; }
    .pack-power > .fill.down { top:50%; bottom:auto; }
    .pack-power > .zero {
      position:absolute; left:auto; right:8px; width:16px; top:50%; height:2px;
      background:var(--muted); opacity:.8; pointer-events:none; z-index:1;
    }
    .pack-power > .meter {
      position:absolute; right:10px; top:0; bottom:0; width:12px;
      border-radius:8px; background:var(--card2); pointer-events:none; z-index:0;
    }
    [data-metric] > :not(.fill) { position:relative; z-index:1; }
    .pack-power > .zero, .pack-power > .meter { position:absolute; }
    .pack-power > .zero { z-index:1; }
    .pack-power > .meter { z-index:0; }
    .tile.pairs, .viz.pairs { display:flex; flex-direction:row; padding:0; gap:0; background:transparent; }
    .tile.pairs.named { flex-wrap:wrap; }
    .tile.pairs.named > .tile-name { flex:1 0 100%; padding:10px 14px 0; }
    .half { flex:1; min-width:0; padding:12px 14px; display:flex; flex-direction:column; justify-content:flex-start; }
    [data-tile] { cursor:pointer; position:relative; }
    .half + .half { margin-left:8px; }
    .range-pop {
      display:none; position:fixed; inset:0; z-index:20;
      background:rgba(0,0,0,.42); align-items:center; justify-content:center; padding:16px;
    }
    .range-pop.on { display:flex; }
    .range-pop .card { width:min(100%, 360px); max-height:min(86vh, 640px); overflow:auto; }
    .pop-head {
      display:flex; align-items:center; justify-content:space-between; gap:12px;
      position:sticky; top:-14px; z-index:2; margin:-14px -14px 10px; padding:14px 14px 10px;
      background:var(--card);
    }
    .pop-head h3 { margin:0; flex:1; min-width:0; }
    .pop-close {
      flex:0 0 auto; width:36px; height:36px; padding:0; border:0; border-radius:50%;
      display:grid; place-items:center; cursor:pointer;
      background:var(--card2); color:var(--muted);
      -webkit-tap-highlight-color:transparent;
    }
    .pop-close svg { width:18px; height:18px; stroke:currentColor; fill:none; stroke-width:2.2; stroke-linecap:round; }
    .pop-close:active { color:var(--ink); }
    #rangePop .card, #widgetPop .card { background:var(--card); }
    #rangePop .field input, #rangePop .field textarea, #rangePop .field select, #widgetPop .field input { background:var(--card2); }
    #rangePop .log-row button.ghost { background:var(--card2); }
    #rangePop .seg { background:var(--card2); margin-top:0; }
    #rangePop .seg button { padding:10px; font-size:14px; }
    #rangeMinMode button, #rangeMaxMode button { padding:10px 4px; font-size:13px; line-height:1.2; }
    .calc-fields[hidden], #tileSignalSignalFields[hidden], #tileSecondarySignalFields[hidden], #tileCalcInsertFields[hidden], #tileCalcSuggest[hidden], .signal-fields[hidden] { display:none; }
    .calc-ops { display:grid; grid-template-columns:repeat(4, minmax(0,1fr)); gap:6px; margin:8px 0; }
    .calc-ops button {
      border:0; border-radius:12px; background:var(--card2); color:var(--ink);
      min-height:42px; font-size:20px; font-weight:700; cursor:pointer;
    }
    .calc-ops button.on { background:var(--on); color:var(--on-ink); }
    .calc-formula { margin:8px 0 0; color:var(--muted); font-size:13px; font-weight:650; line-height:1.35; }
    #tileCalcInsert { width:100%; margin-top:8px; border:0; border-radius:12px; background:var(--card2); color:var(--ink); padding:10px 12px; font-size:14px; font-weight:700; cursor:pointer; }
    #tileCalcEq {
      width:100%; min-height:7.5em; max-height:34vh; resize:none;
      line-height:1.4; font-family:inherit; font-size:16px; overflow:auto;
      white-space:pre-wrap; overflow-wrap:anywhere;
    }
    @media (max-width:820px) {
      .range-pop { padding:4px; padding-bottom:calc(4px + env(safe-area-inset-bottom)); align-items:flex-end; }
      #rangePop .card {
        width:100%; max-height:calc(100dvh - env(safe-area-inset-top) - env(safe-area-inset-bottom) - 8px);
        padding:18px; border-radius:22px 22px 0 0;
      }
      #rangePop .pop-head { top:-18px; margin:-18px -18px 14px; padding:18px 18px 12px; }
      #rangePop .pop-head h3 { font-size:18px; }
      #rangePop .pop-close { width:44px; height:44px; }
      #rangePop .pop-close svg { width:22px; height:22px; }
      #rangePop .field { gap:8px; margin-top:14px; }
      #rangePop .field label { font-size:16px; }
      #rangePop .field input, #rangePop .field textarea, #rangePop .field select {
        min-height:52px; padding:14px; font-size:17px;
      }
      #rangePop .seg button { min-height:50px; padding:12px 8px; font-size:16px; }
      #rangeMinMode button, #rangeMaxMode button { min-height:54px; padding:10px 5px; font-size:14px; }
      #rangePop .signal-pick button { min-height:48px; padding:12px 14px; font-size:16px; }
      #rangePop .log-row button { min-height:48px; padding:13px 16px; font-size:16px; }
      #rangePop .log-status { font-size:16px; }
      #tileCalcEq { min-height:10em; font-size:18px; }
      #tileCalcInsert { min-height:48px; font-size:16px; }
    }
    .signal-pick {
      display:flex; flex-direction:column; gap:6px; margin-top:8px;
      max-height:min(28vh, 180px); overflow:auto;
    }
    .signal-pick[hidden], .signal-fields[hidden] { display:none; }
    .signal-pick button {
      border:0; border-radius:12px; background:var(--card2); color:var(--ink);
      padding:10px 12px; text-align:center; font-size:14px; font-weight:700; cursor:pointer;
    }
    .signal-pick button.on { background:var(--on); color:var(--on-ink); }
    .signal-pick .sig-note { margin:4px 2px; }
    .range-pop .log-row { margin-top:12px; margin-bottom:0; }
    .sig-list { margin:8px 0 4px; }
    .sig-row { padding:8px 0; border-bottom:1px solid var(--line); }
    .sig-row:last-child { border-bottom:0; }
    .sig-name { font-size:15px; font-weight:700; }
    .sig-meta { margin-top:2px; color:var(--muted); font-size:13px; font-weight:650; }
    .sig-note { margin:8px 0 0; color:var(--muted); font-size:13px; font-weight:650; line-height:1.35; }
    .range-fields[hidden] { display:none; }
    .widget-pick { display:flex; flex-direction:column; gap:6px; margin:8px 0 4px; max-height:min(46vh, 360px); overflow:auto; }
    .widget-pick button {
      flex:0 0 auto; min-height:48px; border:0; border-radius:12px;
      background:rgba(var(--card2-rgb), var(--tile-alpha)); color:var(--ink);
      padding:10px 12px; display:flex; flex-direction:column; align-items:center; justify-content:center;
      text-align:center; font-size:14px; font-weight:700; line-height:1.25; cursor:pointer;
      overflow:visible; white-space:normal; word-break:break-word;
    }
    .widget-pick button span { display:block; margin-top:2px; color:var(--muted); font-size:12px; font-weight:650; }
    .tile-edit-bar {
      display:none; position:fixed; left:8px; right:8px; top:calc(8px + env(safe-area-inset-top));
      z-index:18; align-items:center; justify-content:space-between; gap:8px; padding:5px;
      border-radius:14px; background:var(--bar); color:var(--bar-ink);
    }
    body.tile-edit .tile-edit-bar { display:flex; }
    .tile-edit-bar button {
      border:0; border-radius:10px; background:var(--on); color:var(--on-ink);
      padding:8px 14px; font-size:14px; font-weight:700; cursor:pointer;
    }
    .tile-edit-bar button.ghost { background:var(--card2); color:var(--ink); }
    .tile-edit-msg { font-size:12px; font-weight:700; text-align:center; }
    [data-widget], [data-widget] * { -webkit-user-select:none; user-select:none; -webkit-touch-callout:none; }
    .driveboard .tile.pairs, .stage .tile.pairs { padding:0; }

    .pane .board-custom { position:relative; overflow:hidden; }
    .pane .board-custom .metrics { display:contents; }
    .pane .board-custom [data-widget] { position:absolute; margin:0; min-width:0; min-height:0; box-sizing:border-box; }
    body.tile-edit .pane .board-custom [data-widget] {
      animation:tile-jiggle .3s ease-in-out infinite alternate; touch-action:none; cursor:grab;
      transition:left .24s cubic-bezier(.22,.8,.28,1), top .24s cubic-bezier(.22,.8,.28,1),
        width .24s cubic-bezier(.22,.8,.28,1), height .24s cubic-bezier(.22,.8,.28,1),
        transform .16s ease-out, box-shadow .16s ease-out;
    }
    body.tile-edit .pane .board-custom [data-widget].dragging,
    body.tile-edit [data-widget].dragging {
      animation:none; transform:scale(1.07); z-index:16; cursor:grabbing;
      position:fixed !important; margin:0;
      box-shadow:0 18px 40px rgba(0,0,0,.6);
      transition:transform .16s ease-out, box-shadow .16s ease-out, width .2s, height .2s;
    }
    body.tile-edit .rail button.drop-target { background:rgba(255,255,255,.22); color:var(--ink); }
    .drag-page-drop {
      display:none; position:fixed; left:50%; transform:translateX(-50%);
      z-index:17; min-width:min(280px, calc(100% - 32px)); max-width:calc(100% - 32px);
      padding:12px 18px; border-radius:18px; pointer-events:none;
      align-items:center; justify-content:center; gap:8px;
      background:rgba(44,44,46,.72); color:var(--ink);
      border:1px solid rgba(255,255,255,.22);
      box-shadow:0 12px 32px rgba(0,0,0,.34), inset 0 1px 0 rgba(255,255,255,.24);
      backdrop-filter:blur(22px) saturate(1.7);
      -webkit-backdrop-filter:blur(22px) saturate(1.7);
      font-size:14px; font-weight:700; letter-spacing:.01em;
    }
    [data-theme="light"] .drag-page-drop {
      background:rgba(244,244,245,.78);
      border-color:rgba(255,255,255,.78);
      box-shadow:0 12px 28px rgba(28,28,30,.14), inset 0 1px 0 rgba(255,255,255,.9);
    }
    .drag-page-drop.on { display:flex; }
    .drag-page-drop.hot { background:rgba(255,255,255,.28); box-shadow:0 0 0 2px var(--ink), 0 12px 32px rgba(0,0,0,.34); }
    .drag-page-drop.top { top:calc(58px + env(safe-area-inset-top)); }
    .drag-page-drop.bottom { bottom:calc(86px + env(safe-area-inset-bottom)); }
    .drag-page-drop small { display:block; color:var(--muted); font-size:11px; font-weight:700; letter-spacing:.04em; text-transform:uppercase; }
    .drag-page-drop span { display:flex; flex-direction:column; align-items:center; gap:2px; }
    body.tile-edit .pane .board-custom [data-widget].dropping { animation:none; z-index:10; }
    body.tile-edit .pane .board-custom [data-widget].resizing { animation:none; z-index:9; box-shadow:0 0 0 2px var(--ink); }
    body.tile-edit .motor-swap, body.tile-edit .trip-reset { display:none; }
    .trip-reset {
      align-self:flex-end; margin:0 0 8px;
      border:0; border-radius:14px; background:var(--card2); color:var(--ink);
      min-height:40px; padding:8px 14px; font-size:13px; font-weight:700; cursor:pointer;
      -webkit-tap-highlight-color:transparent; touch-action:manipulation;
    }
    body.tile-edit .pane .board-custom [data-widget].pairs { background:rgba(var(--card2-rgb), var(--tile-alpha)); }
    @keyframes tile-jiggle {
      from { transform:rotate(-.6deg); }
      to { transform:rotate(.6deg); }
    }

    [data-widget] > .tile-delete { display:none; }
    body.tile-edit .board-custom [data-widget] > .tile-delete {
      display:flex; position:absolute; top:6px; right:6px; z-index:6;
      width:22px; height:22px; padding:0; border:0; border-radius:50%;
      align-items:center; justify-content:center; cursor:pointer;
      background:rgba(28,28,30,.88); color:#F5F5F7;
      box-shadow:0 1px 3px rgba(0,0,0,.35);
      -webkit-tap-highlight-color:transparent; touch-action:manipulation;
    }
    [data-theme="light"] body.tile-edit .board-custom [data-widget] > .tile-delete {
      background:rgba(244,244,245,.94); color:#1C1C1E;
      box-shadow:0 1px 3px rgba(28,28,30,.18);
    }
    [data-widget] > .tile-delete svg { width:12px; height:12px; stroke:currentColor; fill:none; stroke-width:2.2; stroke-linecap:round; }
    [data-widget].widget-gone { display:none !important; }
    [data-widget] > .tile-grip { display:none; }
    body.tile-edit .board-custom [data-widget] > .tile-grip { display:block; position:absolute; z-index:4; touch-action:none; }
    [data-widget] > .tile-grip::before {
      content:""; position:absolute; background:var(--ink); border-radius:999px; opacity:.85;
    }
    body.tile-edit .board-custom [data-widget] > .tile-grip.top { top:0; left:50%; width:64px; height:26px; margin-left:-32px; cursor:ns-resize; }
    [data-widget] > .tile-grip.top::before { top:4px; left:14px; width:36px; height:5px; }
    body.tile-edit .board-custom [data-widget] > .tile-grip.side { right:0; top:50%; width:26px; height:64px; margin-top:-32px; cursor:ew-resize; }
    [data-widget] > .tile-grip.side::before { right:3px; top:14px; width:5px; height:36px; }
    body.tile-edit .board-custom [data-widget] > .tile-grip.corner { right:0; bottom:0; width:36px; height:36px; cursor:nwse-resize; }
    [data-widget] > .tile-grip.corner::before {
      right:6px; bottom:6px; width:14px; height:14px; background:none;
      border-right:4px solid var(--ink); border-bottom:4px solid var(--ink); border-radius:0 0 12px 0;
    }

    .pane .board-custom [data-widget].compact .num { font-size:calc(clamp(48px, 10vh, 96px) * var(--tile-text)); }
    .pane .board-custom [data-widget].narrow .hero .num { font-size:calc(clamp(48px, 10vh, 96px) * var(--tile-text)); }
    .pane .board-custom [data-widget].compact .temp-edge { font-size:calc(11px * var(--tile-text)); }
    .pane .board-custom [data-widget].compact .subline { margin-top:1px; font-size:calc(11px * var(--tile-secondary)); }
    .pane .board-custom [data-widget].motor.narrow .num { font-size:calc(clamp(48px, 10vh, 96px) * var(--tile-text)); }
    .pane .board-custom [data-widget].motor .num.temp,
    .pane .board-custom [data-widget].motor.narrow .num.temp,
    .pane .board-custom [data-widget].compact.motor .num.temp,
    .pane .board-custom [data-widget].big.motor .num.temp { font-size:calc(14px * var(--tile-secondary)); font-weight:650; letter-spacing:0; color:var(--muted); line-height:1.25; }
    .pane .board-custom [data-widget].compact.motor .num.temp { margin-top:1px; font-size:calc(11px * var(--tile-secondary)); }
    .pane .board-custom [data-widget].big .num { font-size:calc(clamp(48px, 10vh, 96px) * var(--tile-text)); }
    .pane .board-custom [data-widget].tiny:not(.pairs), .pane .board-custom [data-widget].tiny .half { padding:4px 10px; justify-content:center; }
    .pane .board-custom [data-widget].tiny .subline,
    .pane .board-custom [data-widget].tiny .temp-edge,
    .pane .board-custom [data-widget].tiny .temp,
    .pane .board-custom [data-widget].tiny svg,
    .pane .board-custom [data-widget].tiny .hero ~ .lbl { display:none; }
    .pane .board-custom [data-widget].tiny .lbl { font-size:calc(11px * var(--tile-text)); line-height:1.1; }
    .pane .board-custom [data-widget].tiny .num { font-size:calc(clamp(48px, 10vh, 96px) * var(--tile-text)); margin-top:1px; }
    .pane .board-custom [data-widget].tiny.pairs.tall > .half + .half { margin-top:3px; }
    .pane .board-custom [data-widget].tall.pairs { flex-direction:column; }
    .pane .board-custom [data-widget].tall.pairs > .half + .half { margin-left:0; margin-top:8px; }
    .viz {
      display:flex; flex-direction:column; align-items:center; justify-content:center;
      padding:12px; position:relative; overflow:hidden;
    }
    .viz svg { width:min(78%, 280px); height:auto; }
    .viz .hero { text-align:center; margin-top:4px; }
    .metrics { display:grid; grid-template-columns:1fr 1fr; gap:10px; min-height:0; align-content:stretch; grid-auto-rows:minmax(96px, 1fr); }
    #pane-charge .metrics { grid-template-columns:1fr; grid-template-rows:1fr 1fr 1fr 1fr; grid-auto-rows:unset; }
    .tile { padding:14px 16px; display:flex; flex-direction:column; justify-content:center; min-width:0; min-height:108px; }
    .tile.wide { grid-column:1 / -1; }
    .lbl { font-size:calc(13px * var(--tile-text)); font-weight:650; color:var(--muted); }
    .num { font-weight:700; letter-spacing:-.04em; line-height:.92; font-variant-numeric:tabular-nums; }
    .num .u { font-size:.46em; font-weight:700; color:var(--muted); margin-left:.15em; letter-spacing:0; }
    .hero .num { font-size:calc(clamp(48px, 10vh, 96px) * var(--tile-text)); }
    .tile .num { font-size:calc(clamp(48px, 10vh, 96px) * var(--tile-text)); margin-top:4px; }
    .ring-wrap { display:flex; align-items:center; gap:12px; }
    .ring {
      width:72px; height:72px; border-radius:50%; flex-shrink:0;
      background:conic-gradient(var(--ink) calc(var(--soc,0) * 1%), var(--card2) 0);
      display:grid; place-items:center;
    }
    .ring span {
      width:52px; height:52px; border-radius:50%; background:var(--card);
      display:grid; place-items:center; font-size:calc(16px * var(--tile-text)); font-weight:700;
    }
    .meter { margin-top:8px; }
    .track { height:8px; border-radius:999px; background:var(--card2); overflow:hidden; }
    .track > i { display:block; height:100%; width:0; background:var(--amber); border-radius:999px; }
    .track.soc > i { background:var(--ink); }
    .pairline { display:flex; justify-content:space-between; gap:10px; margin-top:6px; }
    .neg { color:var(--green); }
    .pos { color:var(--amber); }
    #pane-motors.on { position:relative; }
    #pane-motors.slide { position:absolute; }
    .motors { flex:1; display:grid; grid-template-columns:1fr; grid-template-rows:1fr 1fr; gap:12px; min-height:0; }
    .motors.side { grid-template-columns:1fr 1fr; grid-template-rows:1fr; }
    .motors.side .motor .num { font-size:calc(clamp(48px, 10vh, 96px) * var(--tile-text)); }
    .motors.side .motor .num.temp { font-size:calc(14px * var(--tile-secondary)); }
    .motor-swap {
      position:absolute; top:10px; right:10px; z-index:4;
      border:0; border-radius:14px; background:var(--card2); color:var(--ink);
      min-height:40px; padding:8px 12px; font-size:13px; font-weight:700; cursor:pointer;
      -webkit-tap-highlight-color:transparent; touch-action:manipulation;
    }
    .motor-swap[aria-pressed="true"] { background:var(--on); color:var(--on-ink); }
    .pairvals { display:flex; gap:18px; margin-top:4px; }
    .pairvals .sub { display:flex; flex-direction:column; gap:2px; min-width:0; }
    .pairvals .lbl { font-size:calc(12px * var(--tile-text)); }
    .pairvals .num { font-size:calc(clamp(48px, 10vh, 96px) * var(--tile-text)); margin-top:0; }
    .motor .num { font-size:calc(clamp(48px, 10vh, 96px) * var(--tile-text)); }
    .motor .num.temp { font-size:calc(14px * var(--tile-secondary)); font-weight:650; letter-spacing:0; color:var(--muted); margin-top:6px; line-height:1.25; }
    .motor .num.temp .u { font-size:1em; margin-left:0; color:inherit; letter-spacing:0; }
    .service {
      flex-shrink:0; margin:10px 12px 0; background:var(--bar); color:var(--bar-ink);
      border-radius:14px; padding:10px 14px; display:flex; justify-content:space-between; gap:10px;
      font-size:13px; font-weight:700; letter-spacing:.04em; text-transform:uppercase;
    }
    .service[hidden] { display:none; }
    .settings-rail {
      width:64px; flex-shrink:0; display:flex; flex-direction:column; gap:8px;
    }
    .settings-rail button {
      height:52px; border:0; border-radius:16px; background:rgba(var(--card-rgb), var(--tile-alpha)); color:var(--muted);
      display:grid; place-items:center; cursor:pointer;
    }
    .settings-rail button svg { width:22px; height:22px; stroke:currentColor; fill:none; stroke-width:1.7; }
    .settings-rail button.on { background:var(--on); color:var(--on-ink); }
    .settings-rail button.settings-close { color:var(--red); }
    .settings-rail button.settings-close svg { stroke:var(--red); stroke-width:2.2; }
    .settings-body { flex:1; min-width:0; min-height:0; overflow:auto; }
    .pane-title { font-size:22px; font-weight:700; margin:0 0 12px; display:flex; justify-content:space-between; }
    .pane-title .hint { font-size:13px; color:var(--muted); font-weight:650; }
    .cards { display:grid; gap:10px; }
    .card { background:rgba(var(--card-rgb), var(--tile-alpha)); border-radius:18px; padding:14px; }
    .card h3 { margin:0 0 10px; font-size:13px; color:var(--muted); font-weight:700; }
    .kv .row { display:flex; justify-content:space-between; gap:10px; padding:10px 0; border-bottom:1px solid var(--line); font-size:16px; }
    .kv .row:last-child { border-bottom:0; }
    .kv .k { color:var(--muted); font-weight:650; }
    .kv .v { font-weight:700; text-align:right; }
    .seg { display:flex; background:rgba(var(--card2-rgb), var(--tile-alpha)); border-radius:14px; overflow:hidden; margin-top:10px; }
    .seg button { flex:1; border:0; background:transparent; color:var(--muted); padding:14px; font-size:16px; font-weight:700; cursor:pointer; }
    .seg button.on { background:var(--on); color:var(--on-ink); }
    .log-row { display:flex; gap:8px; flex-wrap:wrap; align-items:center; margin-bottom:10px; }
    .log-row button {
      background:var(--on); color:var(--on-ink); border:0; border-radius:12px;
      padding:12px 14px; font-size:15px; font-weight:700; cursor:pointer;
    }
    .log-row button.ghost { background:rgba(var(--card2-rgb), var(--tile-alpha)); color:var(--ink); }
    .log-row button.stop { background:var(--red); color:#fff; }
    .log-row button:disabled { opacity:.45; }
    .log-status { font-size:15px; color:var(--muted); line-height:1.45; }
    .log-status b { color:var(--ink); }
    .pill { display:inline-block; padding:2px 8px; border-radius:999px; background:rgba(142,142,147,.18); color:var(--green); font-size:12px; font-weight:700; }
    .field { display:flex; flex-direction:column; gap:6px; margin-top:10px; }
    .field label { font-size:14px; color:var(--muted); font-weight:700; }
    .field input, .field textarea, .field select { border:0; background:rgba(var(--card2-rgb), var(--tile-alpha)); color:var(--ink); border-radius:12px; padding:12px; font-size:16px; width:100%; }
    .field input[type="color"] { padding:6px; height:48px; cursor:pointer; background:var(--card2); }
    .field input[type="range"] { padding:0; height:28px; accent-color:var(--ink); }
    .bg-color-field[hidden] { display:none; }
    .settings-pane { display:none; }
    .settings-pane.on { display:block; }
    .rssi { display:inline-flex; align-items:flex-end; gap:8px; }
    .rssi-bars { display:inline-flex; align-items:flex-end; gap:2px; height:16px; }
    .rssi-bars b { display:block; width:4px; border-radius:1px; background:var(--line); }
    .rssi-bars b:nth-child(1) { height:5px; }
    .rssi-bars b:nth-child(2) { height:8px; }
    .rssi-bars b:nth-child(3) { height:12px; }
    .rssi-bars b:nth-child(4) { height:16px; }
    .rssi.excellent .rssi-bars b.on, .rssi.good .rssi-bars b.on { background:var(--green); }
    .rssi.fair .rssi-bars b.on { background:var(--amber); }
    .rssi.weak .rssi-bars b.on { background:var(--red); }
    .rssi-label { font-size:15px; font-weight:700; }
    @media (max-width:820px) {
      .shell { flex-direction:row; padding:8px; gap:8px; position:relative; }
      .rail { width:min(calc(100% - 16px), 420px); bottom:calc(8px + env(safe-area-inset-bottom)); }
      .rail button { flex:1 1 0; min-width:56px; min-height:52px; padding:6px 2px 5px; }
      body.nav-open .nav-handle { bottom:calc(80px + env(safe-area-inset-bottom)); }
      .pane.on, .pane.slide { overflow:hidden; padding-bottom:74px; }
      body:not(.nav-open) .pane.on, body:not(.nav-open) .pane.slide { padding-bottom:36px; }
      .pane.util.on, .pane.util.slide { overflow:auto; }
      #pane-settings.on, #pane-settings.slide { overflow:hidden; }
      .stage { grid-template-columns:1fr; grid-template-rows:minmax(108px,.7fr) minmax(0,1.3fr); }
      .viz { min-height:0; }
      .viz svg { width:72px; }
      .viz .hero .num { font-size:calc(clamp(36px, 7vh, 64px) * var(--tile-text)); }
      .metrics { grid-template-columns:1fr 1fr; grid-auto-rows:minmax(0,1fr); }
      .metrics .tile, .stage .tile { min-height:0; padding:8px 10px; }
      .metrics .num, .stage .tile .num { font-size:calc(clamp(36px, 7vh, 64px) * var(--tile-text)); }
      .driveboard { grid-template-columns:1fr 1fr; grid-template-rows:1.1fr 1fr 1fr 1fr 1fr 1fr; height:100%; gap:6px; }
      .driveboard .batt-temp { grid-column:span 2; }
      .driveboard .fluid { grid-column:auto; }
      .batt-temp .temp-edge, .pack-power .temp-edge { font-size:calc(12px * var(--tile-text)); }
      .drive-speed { grid-column:span 2; }
      .drive-speed .hero { text-align:left; }
      .driveboard .drive-speed { min-height:0; }
      .driveboard .tile, .driveboard .half { padding:8px 10px; }
      .driveboard .num { font-size:calc(clamp(36px, 7vh, 64px) * var(--tile-text)); }
      .drive-speed .hero .num { font-size:calc(clamp(36px, 7vh, 64px) * var(--tile-text)); }
      .tile .num, .hero .num, .motor .num,
      .pane .board-custom [data-widget].compact .num,
      .pane .board-custom [data-widget].narrow .hero .num,
      .pane .board-custom [data-widget].motor.narrow .num,
      .pane .board-custom [data-widget].big .num,
      .pane .board-custom [data-widget].tiny .num { font-size:calc(clamp(36px, 7vh, 64px) * var(--tile-text)); }
      .motor .num.temp,
      .motors.side .motor .num.temp,
      .pane .board-custom [data-widget].motor .num.temp,
      .pane .board-custom [data-widget].motor.narrow .num.temp,
      .pane .board-custom [data-widget].big.motor .num.temp { font-size:calc(12px * var(--tile-secondary)); margin-top:3px; }
      .pane .board-custom [data-widget].compact.motor .num.temp { font-size:calc(11px * var(--tile-secondary)); margin-top:1px; }
      .subline { font-size:calc(12px * var(--tile-secondary)); margin-top:3px; }
      .pane .board-custom [data-widget].compact:has(> .subline:not([hidden])) { padding:4px 8px; }
      .pane .board-custom [data-widget].compact:has(> .subline:not([hidden])) > .lbl { font-size:calc(11px * var(--tile-text)); }
      .pane .board-custom [data-widget].compact:has(> .subline:not([hidden])) > .num,
      .pane .board-custom [data-widget].compact:has(> .subline:not([hidden])) .hero .num { font-size:calc(clamp(26px, 4.4vh, 40px) * var(--tile-text)); margin-top:1px; }
      .pane .board-custom [data-widget].compact:has(> .subline:not([hidden])) > .subline { margin-top:1px; line-height:1.1; }
      .pane .board-custom [data-widget].compact.narrow:has(> .subline:not([hidden])) { padding:2px 8px; }
      .pane .board-custom [data-widget].compact.narrow:has(> .subline:not([hidden])) > .lbl { font-size:calc(10px * var(--tile-text)); }
      .pane .board-custom [data-widget].compact.narrow:has(> .subline:not([hidden])) > .num { font-size:calc(clamp(16px, 2.1vh, 22px) * var(--tile-text)); }
      .pane .board-custom [data-widget].compact.narrow:has(> .subline:not([hidden])) > .subline { line-height:1; }
      .service { margin:8px 8px 0; }
      .motor-swap { top:8px; right:8px; min-height:36px; padding:6px 10px; }
      .motors.side { gap:8px; }
      .motors.side .motor { padding:10px 12px; }
    }
    @media (max-height:720px) {
      .rail button { min-height:46px; }
    }
  </style>
</head>
<body class="nav-open">
  <div class="service" id="svcBanner">
    <span>CANserver</span>
    <span id="svcLine">NOT CONNECTED TO CAR</span>
  </div>
  <div class="shell">
    <button type="button" class="nav-handle" id="navHandle" title="Show pages" aria-label="Show pages" aria-expanded="true">
      <svg viewBox="0 0 24 24"><path d="M6 14l6-6 6 6"/></svg>
    </button>
    <nav class="rail" id="rail">
      <button type="button" class="on" data-tab="drive" title="Drive" aria-label="Drive">
        <svg viewBox="0 0 24 24"><circle cx="12" cy="13" r="8"/><path d="M12 13l4-4"/></svg><span>Drive</span>
      </button>
      <button type="button" data-tab="trip" title="Trip" aria-label="Trip">
        <svg viewBox="0 0 24 24"><path d="M5 21V4"/><path d="M5 5h10l-2 4 2 4H5"/></svg><span>Trip</span>
      </button>
      <button type="button" data-tab="batt" title="Battery" aria-label="Battery">
        <svg viewBox="0 0 24 24"><rect x="3" y="7" width="16" height="10" rx="2"/><path d="M19 10h2v4h-2"/></svg><span>Battery</span>
      </button>
      <button type="button" data-tab="motors" title="Motors" aria-label="Motors">
        <svg viewBox="0 0 24 24"><circle cx="12" cy="12" r="3"/><path d="M12 4v3M12 17v3M4 12h3M17 12h3"/></svg><span>Motors</span>
      </button>
      <button type="button" data-tab="charge" title="Charger" aria-label="Charger">
        <svg viewBox="0 0 24 24"><path d="M13 2L6 13h5l-1 9 8-12h-5l1-8z"/></svg><span>Charger</span>
      </button>
      <button type="button" data-tab="settings" title="Settings" aria-label="Settings">
        <svg viewBox="0 0 24 24"><circle cx="12" cy="12" r="3"/><path d="M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 1 1-2.83 2.83l-.06-.06a1.65 1.65 0 0 0-1.82-.33 1.65 1.65 0 0 0-1 1.51V21a2 2 0 1 1-4 0v-.09A1.65 1.65 0 0 0 9 19.4a1.65 1.65 0 0 0-1.82.33l-.06.06a2 2 0 1 1-2.83-2.83l.06-.06A1.65 1.65 0 0 0 4.68 15a1.65 1.65 0 0 0-1.51-1H3a2 2 0 1 1 0-4h.09A1.65 1.65 0 0 0 4.6 9a1.65 1.65 0 0 0-.33-1.82l-.06-.06a2 2 0 1 1 2.83-2.83l.06.06A1.65 1.65 0 0 0 9 4.68a1.65 1.65 0 0 0 1-1.51V3a2 2 0 1 1 4 0v.09a1.65 1.65 0 0 0 1 1.51 1.65 1.65 0 0 0 1.82-.33l.06-.06a2 2 0 1 1 2.83 2.83l-.06.06A1.65 1.65 0 0 0 19.4 9a1.65 1.65 0 0 0 1.51 1H21a2 2 0 1 1 0 4h-.09a1.65 1.65 0 0 0-1.51 1z"/></svg><span>Settings</span>
      </button>
    </nav>
    <div class="content">
      <div class="pane on" id="pane-drive">
        <div class="driveboard">
          <div class="tile drive-speed" data-metric="efficiency" data-widget="efficiency">
            <div class="lbl">Efficiency</div>
            <div class="hero"><div class="num"><span id="effWhMi">—</span><span class="u">Wh/mi</span></div></div>
          </div>
          <div class="tile" data-metric="soc" data-widget="soc">
            <div class="lbl">Battery</div>
            <div class="num"><span id="socPct">—</span><span class="u">%</span></div>
            <div class="subline"><span id="drvRemain">—</span> / <span id="drvFull">—</span> kWh</div>
          </div>
          <div class="tile pack-tile pack-power" data-metric="packKw" data-widget="pack">
            <div class="lbl">Pack</div>
            <div class="temp-edge"><span class="lbl">Max</span><span><span id="packDischLim">—</span> kW</span></div>
            <div class="num"><span id="packKw">—</span><span class="u">kW</span></div>
            <div class="subline"><span id="drvVolts">—</span> V · <span id="drvAmps">—</span> A</div>
            <div class="temp-edge"><span class="lbl">Min</span><span><span id="packRegenLim">—</span> kW</span></div>
          </div>
          <div class="tile" data-metric="frontKw" data-widget="front">
            <div class="lbl">Front Motor</div>
            <div class="num"><span id="drvFrontKw">—</span><span class="u">kW</span></div>
            <div class="subline tile-secondary"><span id="drvFrontTemp">—</span>°F</div>
          </div>
          <div class="tile" data-metric="rearKw" data-widget="rear">
            <div class="lbl">Rear Motor</div>
            <div class="num"><span id="drvRearKw">—</span><span class="u">kW</span></div>
            <div class="subline tile-secondary"><span id="drvRearTemp">—</span>°F</div>
          </div>
          <div class="tile batt-temp" data-metric="battAvg" data-widget="battTemp">
            <div class="lbl">Battery</div>
            <div class="temp-edge"><span class="lbl">Max</span><span><span id="maxBattF">—</span>°F</span></div>
            <div class="num"><span id="avgBattF">—</span><span class="u">°F</span></div>
            <div class="temp-edge"><span class="lbl">Min</span><span><span id="minBattF">—</span>°F</span></div>
          </div>
          <div class="tile fluid" data-metric="batFlow" data-widget="batFlow">
            <div class="lbl">Batt Flow</div>
            <div class="num"><span id="batFlow">—</span><span class="u">LPM</span></div>
            <div class="subline tile-secondary"><span id="batInletF">—</span>°F</div>
          </div>
          <div class="tile fluid" data-metric="ptFlow" data-widget="ptFlow">
            <div class="lbl">PT Flow</div>
            <div class="num"><span id="ptFlow">—</span><span class="u">LPM</span></div>
            <div class="subline tile-secondary"><span id="ptInletF">—</span>°F</div>
          </div>
        </div>
      </div>

      <div class="pane" id="pane-trip">
        <button type="button" class="trip-reset" id="tripReset">Reset trip</button>
        <div class="driveboard">
          <div class="tile" data-metric="tripMiles" data-widget="tripMiles">
            <div class="lbl tile-name">Trip distance</div>
            <div class="num"><span id="tripMiles">—</span><span class="u">Miles</span></div>
          </div>
          <div class="tile" data-metric="tripKwh" data-widget="tripKwh">
            <div class="lbl tile-name">Energy</div>
            <div class="num"><span id="tripKwh">—</span><span class="u">kWh</span></div>
          </div>
          <div class="tile" data-metric="tripEff" data-widget="tripEff">
            <div class="lbl tile-name">Efficiency</div>
            <div class="num"><span id="tripEff">—</span><span class="u">Wh/mi</span></div>
          </div>
          <div class="tile" data-metric="odometer" data-widget="odometer">
            <div class="lbl tile-name">Odometer</div>
            <div class="num"><span id="tripOdo">—</span><span class="u">mi</span></div>
          </div>
        </div>
      </div>

      <div class="pane" id="pane-batt">
        <div class="stage">
          <div class="viz" data-metric="soc" data-widget="soc">
            <div class="lbl">State of charge</div>
            <div class="hero"><div class="num"><span id="battSoc">—</span><span class="u">%</span></div></div>
          </div>
          <div class="metrics">
            <div class="tile" data-metric="remain" data-widget="remain"><div class="lbl">Remaining</div><div class="num"><span id="remainKwh">—</span><span class="u">kWh</span></div></div>
            <div class="tile" data-metric="full" data-widget="full"><div class="lbl">Full pack</div><div class="num"><span id="fullKwh">—</span><span class="u">kWh</span></div></div>
            <div class="tile" data-metric="volts" data-widget="volts"><div class="lbl">Voltage</div><div class="num"><span id="battVolts">—</span><span class="u">V</span></div></div>
            <div class="tile" data-metric="amps" data-widget="amps"><div class="lbl">Current</div><div class="num"><span id="battAmps">—</span><span class="u">A</span></div></div>
            <div class="tile" data-metric="packKw" data-widget="pack"><div class="lbl">Pack</div><div class="num"><span id="battPackKw">—</span><span class="u">kW</span></div></div>
            <div class="tile" data-metric="minBatt" data-widget="battMin"><div class="lbl">Min</div><div class="num"><span id="battMinF">—</span><span class="u">°F</span></div></div>
            <div class="tile" data-metric="maxBatt" data-widget="battMax"><div class="lbl">Max</div><div class="num"><span id="battMaxF">—</span><span class="u">°F</span></div></div>
          </div>
        </div>
      </div>

      <div class="pane" id="pane-motors">
        <button type="button" class="motor-swap" id="motorSwap" aria-pressed="false" aria-label="Place front and rear motors side by side">Swap</button>
        <div class="motors" id="motorBoard">
          <div class="tile motor" data-metric="frontKw" data-widget="front">
            <div class="lbl">Front</div>
            <div class="num"><span id="frontKw">—</span><span class="u">kW</span></div>
            <div class="num temp"><span id="frontTempF">—</span><span class="u">°F</span></div>
          </div>
          <div class="tile motor" data-metric="rearKw" data-widget="rear">
            <div class="lbl">Rear</div>
            <div class="num"><span id="rearKw">—</span><span class="u">kW</span></div>
            <div class="num temp"><span id="rearTempF">—</span><span class="u">°F</span></div>
          </div>
        </div>
      </div>

      <div class="pane" id="pane-charge">
        <div class="stage">
          <div class="viz" data-metric="chargeKw" data-widget="charge">
            <div class="lbl">Charge line</div>
            <div class="hero"><div class="num"><span id="chgKw">—</span><span class="u">kW</span></div></div>
            <div class="subline tile-secondary"><span id="chgPackKw">—</span> kW</div>
          </div>
          <div class="metrics">
            <div class="tile" data-metric="chargeV" data-widget="chargeV"><div class="lbl">Voltage</div><div class="num"><span id="chgV">—</span><span class="u">V</span></div></div>
            <div class="tile" data-metric="chargeA" data-widget="chargeA"><div class="lbl">Current</div><div class="num"><span id="chgA">—</span><span class="u">A</span></div></div>
            <div class="tile" data-metric="battAvg" data-widget="chargeTemp"><div class="lbl">Temp</div><div class="num" id="chgTempF">—</div></div>
            <div class="tile" data-metric="soc" data-widget="chargeSoc"><div class="lbl">SOC</div><div class="num" id="chgSoc">—</div></div>
          </div>
        </div>
      </div>

      <div class="pane" id="pane-settings">
        <div class="settings-body">
          <div class="pane-title">Settings <span class="hint" id="settingsHint">Display</span></div>
          <div class="settings-pane on" id="settings-display">
            <div class="cards">
              <div class="card">
                <h3>Connection</h3>
                <div class="kv">
                  <div class="row"><span class="k">Server</span><span class="v" id="connServer">Not connected</span></div>
                  <div class="row"><span class="k">Car</span><span class="v" id="connStatus">Not connected</span></div>
                </div>
              </div>
              <div class="card">
                <h3>Theme</h3>
                <div class="kv"><div class="row"><span class="k">Appearance</span><span class="v" id="themeLabel">Dark</span></div></div>
                <div class="seg" id="themeSeg">
                  <button type="button" data-theme-opt="light">Light</button>
                  <button type="button" data-theme-opt="dark" class="on">Dark</button>
                </div>
              </div>
              <div class="card">
                <h3>Text size</h3>
                <div class="kv"><div class="row"><span class="k">Tiles</span><span class="v" id="tileSizeLabel">L</span></div></div>
                <div class="seg" id="tileSizeSeg">
                  <button type="button" data-tile-size="s">S</button>
                  <button type="button" data-tile-size="m">M</button>
                  <button type="button" data-tile-size="l" class="on">L</button>
                  <button type="button" data-tile-size="xl">XL</button>
                </div>
                <div class="kv" style="margin-top:10px"><div class="row"><span class="k">Secondary</span><span class="v" id="tileSecondarySizeLabel">L</span></div></div>
                <div class="seg" id="tileSecondarySizeSeg">
                  <button type="button" data-tile-secondary-size="s">S</button>
                  <button type="button" data-tile-secondary-size="m">M</button>
                  <button type="button" data-tile-secondary-size="l" class="on">L</button>
                  <button type="button" data-tile-secondary-size="xl">XL</button>
                </div>
              </div>
              <div class="card">
                <h3>Background</h3>
                <div class="kv"><div class="row"><span class="k">Style</span><span class="v" id="bgStyleLabel">Topography</span></div></div>
                <div class="seg" id="bgSeg">
                  <button type="button" data-bg-opt="topo" class="on">Topography</button>
                  <button type="button" data-bg-opt="solid">Solid color</button>
                </div>
                <div class="field bg-color-field" id="bgColorField" hidden>
                  <label for="bgColor">Color</label>
                  <input id="bgColor" type="color" value="#1C1C1E"/>
                </div>
              </div>
              <div class="card">
                <h3>Tiles</h3>
                <div class="kv"><div class="row"><span class="k">Translucency</span><span class="v" id="tileAlphaLabel">28%</span></div></div>
                <div class="field">
                  <label for="tileAlpha">See-through amount</label>
                  <input id="tileAlpha" type="range" min="0" max="80" step="1" value="28"/>
                </div>
              </div>
              <div class="card">
                <h3>Value test</h3>
                <div class="log-status" id="testStatus">Starts moving sample values so the dashboard can be checked without the car.</div>
                <div class="log-row" style="margin-top:12px;margin-bottom:0">
                  <button type="button" id="testBtn" onclick="toggleTest()">Start test</button>
                </div>
              </div>
            </div>
          </div>
          <div class="settings-pane" id="settings-network">
            <div class="cards">
              <div class="card">
                <h3>Car hotspot</h3>
                <div class="kv">
                  <div class="row"><span class="k">Network</span><span class="v">CANserver</span></div>
                  <div class="row"><span class="k">Address</span><span class="v">192.168.44.1</span></div>
                  <div class="row"><span class="k">Password</span><span class="v">canserver</span></div>
                </div>
              </div>
              <div class="card">
                <h3>Home Wi-Fi</h3>
                <div class="kv">
                  <div class="row"><span class="k">Status</span><span class="v" id="staStatus">—</span></div>
                  <div class="row"><span class="k">Detail</span><span class="v" id="staDetail">—</span></div>
                  <div class="row"><span class="k">SSID</span><span class="v" id="staSsidLabel">—</span></div>
                  <div class="row"><span class="k">Signal</span><span class="v"><span class="rssi" id="rssiBox"><span class="rssi-bars" id="rssiBars"><b></b><b></b><b></b><b></b></span><span class="rssi-label" id="rssiText">—</span></span></span></div>
                  <div class="row"><span class="k">Address</span><span class="v" id="staIp">—</span></div>
                  <div class="row"><span class="k">MAC</span><span class="v" id="staMac">—</span></div>
                </div>
                <div class="field"><label for="homeSsid">Home SSID (2.4 GHz)</label><input id="homeSsid" maxlength="32" autocomplete="off" spellcheck="false"/></div>
                <div class="field"><label for="homePass">Home password</label><input id="homePass" type="password" maxlength="64" autocomplete="off"/></div>
                <div class="log-row" style="margin-top:12px;margin-bottom:0">
                  <button type="button" id="joinBtn" onclick="joinHomeWifi()">Join home Wi-Fi</button>
                  <button type="button" class="ghost" onclick="forgetHomeWifi()">Forget</button>
                </div>
                <div class="log-status" id="wifiHint" style="margin-top:10px">Use the 2.4 GHz home network. The ESP32 cannot join 5 GHz. The CANserver hotspot stays up at http://192.168.44.1.</div>
                <div class="log-status" style="margin-top:10px">tesLAX, ScanMyTesla and SavvyCAN can connect with the Panda protocol on UDP port 1338. In tesLAX, open the car icon, then Accessories, then Panda, and set the host to this board's IP address.</div>
              </div>
            </div>
          </div>
          <div class="settings-pane" id="settings-system">
            <div class="cards">
              <div class="card">
                <h3>Wireless update</h3>
                <div class="kv">
                  <div class="row"><span class="k">OTA host</span><span class="v">canserver</span></div>
                  <div class="row"><span class="k">OTA password</span><span class="v">canserver</span></div>
                  <div class="row"><span class="k">Uptime</span><span class="v"><span id="masterUpTimeSys">—</span><span class="u">s</span></span></div>
                </div>
                <div class="log-status" style="margin-top:10px">In Arduino IDE choose the network port for this board, then Upload. Stay on the same Wi-Fi as the CANserver for the whole transfer.</div>
              </div>
            </div>
          </div>
        </div>
        <nav class="settings-rail" id="settingsSeg">
          <button type="button" data-settings-tab="display" class="on" title="Display" aria-label="Display">
            <svg viewBox="0 0 24 24"><rect x="3" y="4" width="18" height="13" rx="2"/><path d="M8 20h8M12 17v3"/></svg>
          </button>
          <button type="button" data-settings-tab="network" title="Network" aria-label="Network">
            <svg viewBox="0 0 24 24"><path d="M5 12.5a9.5 9.5 0 0 1 14 0"/><path d="M8.2 15.4a5.5 5.5 0 0 1 7.6 0"/><circle cx="12" cy="19" r="1.2"/></svg>
          </button>
          <button type="button" data-settings-tab="system" title="System" aria-label="System">
            <svg viewBox="0 0 24 24"><circle cx="12" cy="12" r="8"/><path d="M12 11v5"/><path d="M12 8h.01"/></svg>
          </button>
          <button type="button" class="settings-close" id="settingsClose" title="Close" aria-label="Close settings">
            <svg viewBox="0 0 24 24"><path d="M6 6l12 12M18 6L6 18"/></svg>
          </button>
        </nav>
      </div>
    </div>
    <div class="page-dots" id="pageDots" aria-hidden="true"></div>
  </div>
  <div class="range-pop" id="rangePop">
    <div class="card">
      <div class="pop-head">
        <h3 id="rangeTitle">Tile</h3>
        <button type="button" class="pop-close" id="rangeCloseX" title="Close" aria-label="Close">
          <svg viewBox="0 0 24 24"><path d="M6 6l12 12M18 6L6 18"/></svg>
        </button>
      </div>
      <div class="field"><label for="tileName">Name</label><input id="tileName" type="text" maxlength="24" autocomplete="off"/></div>
      <div class="field" id="tileStyleField">
        <label>Tile style</label>
        <div class="seg" id="tileStyleMode">
          <button type="button" data-tile-style="fill" class="on">Fill</button>
          <button type="button" data-tile-style="info">Informational</button>
        </div>
      </div>
      <div class="field" id="tileSignalField">
        <label>Main signal</label>
        <div class="seg" id="tileSignalMode">
          <button type="button" data-tile-signal-mode="signal" class="on">Signal</button>
          <button type="button" data-tile-signal-mode="calc">Calculation</button>
        </div>
        <div id="tileSignalSignalFields">
          <input id="tileSignal" type="hidden"/>
          <input id="tileSignalSearch" type="search" placeholder="Search signals" autocomplete="off"/>
          <div class="signal-pick" id="tileSignalPick"></div>
        </div>
        <div class="calc-fields" id="tileCalcFields" hidden>
          <div class="field">
            <label for="tileCalcEq">Equation</label>
            <textarea id="tileCalcEq" rows="4" autocomplete="off" spellcheck="false" placeholder="BattVoltage132 * SmoothBattCurrent132 / 1000"></textarea>
            <div class="signal-pick" id="tileCalcSuggest" hidden></div>
          </div>
          <button type="button" class="ghost" id="tileCalcInsert">Insert signal</button>
          <div id="tileCalcInsertFields" hidden>
            <input id="tileCalcInsertSearch" type="search" placeholder="Search signals" autocomplete="off"/>
            <div class="signal-pick" id="tileCalcInsertPick"></div>
          </div>
          <div class="field">
            <label for="tileCalcUnit">Unit</label>
            <select id="tileCalcUnit">
              <option value="">None</option>
              <option value="V">V</option>
              <option value="A">A</option>
              <option value="W">W</option>
              <option value="kW">kW</option>
              <option value="Wh">Wh</option>
              <option value="kWh">kWh</option>
              <option value="Hz">Hz</option>
              <option value="Ω">Ω</option>
              <option value="°F">°F</option>
              <option value="%">%</option>
              <option value="mph">mph</option>
              <option value="mi">mi</option>
              <option value="Miles">Miles</option>
              <option value="LPM">LPM</option>
              <option value="Nm">Nm</option>
              <option value="Wh/mi">Wh/mi</option>
            </select>
          </div>
          <div class="calc-formula" id="tileCalcFormula"></div>
        </div>
      </div>
      <div class="field" id="tileSecondaryField">
        <label>Secondary signal</label>
        <div class="seg" id="tileSecondaryMode">
          <button type="button" data-tile-secondary-mode="none" class="on">None</button>
          <button type="button" data-tile-secondary-mode="signal">Signal</button>
        </div>
        <div id="tileSecondarySignalFields" hidden>
          <input id="tileSecondary" type="hidden"/>
          <input id="tileSecondarySearch" type="search" placeholder="Search signals" autocomplete="off"/>
          <div class="signal-pick" id="tileSecondaryPick"></div>
        </div>
      </div>
      <div class="sig-list" id="signalList"></div>
      <div class="sig-note" id="signalNote"></div>
      <div class="range-fields" id="rangeFields">
        <div class="log-status" id="rangeHint">Set the minimum and maximum used to fill this tile.</div>
        <div class="field">
          <label>Minimum</label>
          <div class="seg" id="rangeMinMode">
            <button type="button" data-range-mode="min" data-mode="fixed" class="on">Fixed number</button>
            <button type="button" data-range-mode="min" data-mode="signal">Signal</button>
            <button type="button" data-range-mode="min" data-mode="seen">Min value seen</button>
          </div>
          <input id="rangeMinSignal" type="hidden"/>
          <div class="signal-fields" id="rangeMinSignalFields" hidden>
            <input id="rangeMinSearch" type="search" placeholder="Search signals" autocomplete="off"/>
            <div class="signal-pick" id="rangeMinPick"></div>
          </div>
          <input id="rangeMin" type="number" inputmode="decimal" step="any"/>
        </div>
        <div class="field">
          <label>Maximum</label>
          <div class="seg" id="rangeMaxMode">
            <button type="button" data-range-mode="max" data-mode="fixed" class="on">Fixed number</button>
            <button type="button" data-range-mode="max" data-mode="signal">Signal</button>
            <button type="button" data-range-mode="max" data-mode="seen">Max value seen</button>
          </div>
          <input id="rangeMaxSignal" type="hidden"/>
          <div class="signal-fields" id="rangeMaxSignalFields" hidden>
            <input id="rangeMaxSearch" type="search" placeholder="Search signals" autocomplete="off"/>
            <div class="signal-pick" id="rangeMaxPick"></div>
          </div>
          <input id="rangeMax" type="number" inputmode="decimal" step="any"/>
        </div>
      </div>
      <div class="log-row">
        <button type="button" id="rangeSave">Save</button>
        <button type="button" class="ghost" id="rangeReset">Use default</button>
        <button type="button" class="ghost" id="rangeClose">Close</button>
      </div>
    </div>
  </div>
  <div class="drag-page-drop top" id="dragPageTop" hidden></div>
  <div class="drag-page-drop bottom" id="dragPageBottom" hidden></div>
  <div class="tile-edit-bar" id="tileEditBar">
    <button type="button" class="ghost" id="tileEditReset">Reset layout</button>
    <button type="button" class="ghost" id="tileEditAdd">Add widget</button>
    <span class="tile-edit-msg" id="tileEditMsg" role="status"></span>
    <button type="button" id="tileEditDone">Done</button>
  </div>
  <div class="range-pop" id="pagePop">
    <div class="card">
      <h3>New page</h3>
      <div class="field"><label for="pageName">Name</label><input id="pageName" type="text" maxlength="16" autocomplete="off"/></div>
      <div class="log-row">
        <button type="button" id="pageSave">Create</button>
        <button type="button" class="ghost" id="pageClose">Close</button>
      </div>
    </div>
  </div>
  <div class="range-pop" id="widgetPop">
    <div class="card">
      <h3>New widget</h3>
      <div class="field"><label for="widgetName">Name</label><input id="widgetName" type="text" maxlength="24" autocomplete="off"/></div>
      <div class="field">
        <label for="widgetSignalSearch">Signal</label>
        <input id="widgetSignalSearch" type="search" placeholder="Search signals" autocomplete="off"/>
      </div>
      <div class="widget-pick" id="widgetPick"></div>
      <div class="log-row">
        <button type="button" class="ghost" id="widgetClose">Close</button>
      </div>
    </div>
  </div>

<script>
const n=(v,d=1)=>(v==null||Number.isNaN(+v))?'—':(+v).toFixed(d);
const i=(v)=>(v==null||Number.isNaN(+v))?'—':String(Math.round(+v));
var shownNums={};
var numTweens={};
function set(id,t){
  var el=document.getElementById(id);
  if(!el) return;
  var next=Number(t);
  var numeric=t!=='—' && t!=='' && isFinite(next) && String(t).trim()===String(next) || /^-?\d+(\.\d+)?$/.test(String(t));
  if(!numeric){
    if(numTweens[id]){ cancelAnimationFrame(numTweens[id]); numTweens[id]=0; }
    shownNums[id]=null;
    el.textContent=t;
    return;
  }
  var prev=shownNums[id];
  if(prev==null || !isFinite(prev) || prev===next){
    if(numTweens[id]){ cancelAnimationFrame(numTweens[id]); numTweens[id]=0; }
    shownNums[id]=next;
    el.textContent=t;
    return;
  }
  var decimals=0;
  var dot=String(t).indexOf('.');
  if(dot>=0) decimals=String(t).length-dot-1;
  if(numTweens[id]) cancelAnimationFrame(numTweens[id]);
  var start=performance.now();
  var from=prev;
  function frame(now){
    var p=Math.min(1, (now-start)/180);
    var eased=1-Math.pow(1-p, 3);
    var v=from+(next-from)*eased;
    shownNums[id]=v;
    el.textContent=v.toFixed(decimals);
    if(p<1) numTweens[id]=requestAnimationFrame(frame);
    else { shownNums[id]=next; el.textContent=t; numTweens[id]=0; }
  }
  numTweens[id]=requestAnimationFrame(frame);
}
function clamp(x,a,b){return Math.max(a,Math.min(b,x));}
function fdeg(c){return (c==null||Number.isNaN(+c))?'—':String(Math.round(+c*9/5+32));}
function applyTheme(theme, remember){
  document.documentElement.setAttribute('data-theme', theme);
  if(remember){
    try{ localStorage.setItem('canserver-theme-choice', theme); }catch(e){}
  }
  var label=document.getElementById('themeLabel');
  if(label) label.textContent = theme==='dark' ? 'Dark' : 'Light';
  var opts=document.querySelectorAll('#themeSeg [data-theme-opt]');
  for(var t=0;t<opts.length;t++){
    opts[t].classList.toggle('on', opts[t].getAttribute('data-theme-opt')===theme);
  }
  if(typeof applyBackground==='function') applyBackground(false);
}
function applyTileSize(size, remember){
  if(size!=='s' && size!=='m' && size!=='l' && size!=='xl') size='l';
  document.documentElement.setAttribute('data-tile-size', size);
  if(remember){
    try{ localStorage.setItem('canserver-tile-size', size); }catch(e){}
  }
  var names={s:'S', m:'M', l:'L', xl:'XL'};
  var label=document.getElementById('tileSizeLabel');
  if(label) label.textContent=names[size];
  var opts=document.querySelectorAll('#tileSizeSeg [data-tile-size]');
  for(var i=0;i<opts.length;i++){
    opts[i].classList.toggle('on', opts[i].getAttribute('data-tile-size')===size);
  }
}
function applyTileSecondarySize(size, remember){
  if(size!=='s' && size!=='m' && size!=='l' && size!=='xl') size='l';
  document.documentElement.setAttribute('data-tile-secondary-size', size);
  if(remember){
    try{ localStorage.setItem('canserver-tile-secondary-size', size); }catch(e){}
  }
  var names={s:'S', m:'M', l:'L', xl:'XL'};
  var label=document.getElementById('tileSecondarySizeLabel');
  if(label) label.textContent=names[size];
  var opts=document.querySelectorAll('#tileSecondarySizeSeg [data-tile-secondary-size]');
  for(var i=0;i<opts.length;i++){
    opts[i].classList.toggle('on', opts[i].getAttribute('data-tile-secondary-size')===size);
  }
}
function homeTab(){
  if(PAGES.indexOf('drive')>=0) return 'drive';
  return PAGES[0]||'settings';
}
function showTab(tab){
  var dragging=typeof widgetDrag!=='undefined' && widgetDrag;
  var editing=document.body.classList.contains('tile-edit');
  if(!dragging && typeof exitTileEdit==='function') exitTileEdit();
  if(tab==='odo') tab='batt';
  if(tab!=='settings' && PAGES.indexOf(tab)<0) tab=homeTab();
  if(!document.getElementById('pane-'+tab)) tab=homeTab();
  var railBtns=document.querySelectorAll('.rail button[data-tab]');
  for(var b=0;b<railBtns.length;b++){
    railBtns[b].classList.toggle('on', railBtns[b].getAttribute('data-tab')===tab);
  }
  var panes=document.querySelectorAll('.pane');
  for(var j=0;j<panes.length;j++){
    panes[j].classList.toggle('on', panes[j].id==='pane-'+tab);
  }
  if(uiBooted && pageIndexOf(tab)>=0){
    showPageDots(pageIndexOf(tab));
    hidePageDotsSoon();
  }
  if(uiBooted && typeof revealNav==='function') revealNav();
  if(tab==='settings'){
    showSettingsTab('display');
    var body=document.querySelector('.settings-body');
    if(body) body.scrollTop=0;
    refreshWifi();
  }else if(typeof renderTiles==='function' && widgetBoard(tab)) renderTiles(tab);
  if(dragging && tab!=='settings' && typeof widgetBoard==='function' && widgetBoard(tab)){
    setCustomClass(tab, true);
    if(!liveTiles[tab]) liveTiles[tab]=loadTiles(tab);
    renderTiles(tab);
  }else if(uiBooted && editing && tab!=='settings' && PAGES.indexOf(tab)>=0 && typeof enterTileEdit==='function') enterTileEdit();
}
var BUILTIN_PAGES=['drive','trip','batt','motors','charge'];
var PAGE_META={
  drive:{name:'Drive', svg:'<svg viewBox="0 0 24 24"><circle cx="12" cy="13" r="8"/><path d="M12 13l4-4"/></svg>'},
  trip:{name:'Trip', svg:'<svg viewBox="0 0 24 24"><path d="M5 21V4"/><path d="M5 5h10l-2 4 2 4H5"/></svg>'},
  batt:{name:'Battery', svg:'<svg viewBox="0 0 24 24"><rect x="3" y="7" width="16" height="10" rx="2"/><path d="M19 10h2v4h-2"/></svg>'},
  motors:{name:'Motors', svg:'<svg viewBox="0 0 24 24"><circle cx="12" cy="12" r="3"/><path d="M12 4v3M12 17v3M4 12h3M17 12h3"/></svg>'},
  charge:{name:'Charger', svg:'<svg viewBox="0 0 24 24"><path d="M13 2L6 13h5l-1 9 8-12h-5l1-8z"/></svg>'}
};
var SETTINGS_NAV='<button type="button" data-tab="settings" title="Settings" aria-label="Settings"><svg viewBox="0 0 24 24"><circle cx="12" cy="12" r="3"/><path d="M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 1 1-2.83 2.83l-.06-.06a1.65 1.65 0 0 0-1.82-.33 1.65 1.65 0 0 0-1 1.51V21a2 2 0 1 1-4 0v-.09A1.65 1.65 0 0 0 9 19.4a1.65 1.65 0 0 0-1.82.33l-.06.06a2 2 0 1 1-2.83-2.83l.06-.06A1.65 1.65 0 0 0 4.68 15a1.65 1.65 0 0 0-1.51-1H3a2 2 0 1 1 0-4h.09A1.65 1.65 0 0 0 4.6 9a1.65 1.65 0 0 0-.33-1.82l-.06-.06a2 2 0 1 1 2.83-2.83l.06.06A1.65 1.65 0 0 0 9 4.68a1.65 1.65 0 0 0 1-1.51V3a2 2 0 1 1 4 0v.09a1.65 1.65 0 0 0 1 1.51 1.65 1.65 0 0 0 1.82-.33l.06-.06a2 2 0 1 1 2.83 2.83l-.06.06A1.65 1.65 0 0 0 19.4 9a1.65 1.65 0 0 0 1.51 1H21a2 2 0 1 1 0 4h-.09a1.65 1.65 0 0 0-1.51 1z"/></svg><span>Settings</span></button>';
var CUSTOM_PAGE_SVG='<svg viewBox="0 0 24 24"><rect x="4" y="4" width="7" height="7" rx="1.5"/><rect x="13" y="4" width="7" height="7" rx="1.5"/><rect x="4" y="13" width="7" height="7" rx="1.5"/><rect x="13" y="13" width="7" height="7" rx="1.5"/></svg>';
var PAGE_DELETE_SVG='<svg viewBox="0 0 24 24"><path d="M6 6l12 12M18 6L6 18"/></svg>';
var pageState={order:BUILTIN_PAGES.slice(), hidden:[], custom:[]};
try{
  var savedPages=JSON.parse(localStorage.getItem('canserver-pages')||'null');
  if(savedPages){
    if(savedPages.order && savedPages.order.length) pageState.order=savedPages.order;
    pageState.hidden=savedPages.hidden||[];
    pageState.custom=savedPages.custom||[];
  }
}catch(e){}
var PAGES=BUILTIN_PAGES.slice();
var dotsTimer=0;
var uiBooted=false;
function escapeHtml(text){
  return String(text||'').replace(/[&<>"']/g, function(ch){
    return ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'})[ch];
  });
}
function customPage(id){
  for(var i=0;i<pageState.custom.length;i++) if(pageState.custom[i].id===id) return pageState.custom[i];
  return null;
}
function pageLabel(id){
  if(PAGE_META[id]) return PAGE_META[id].name;
  var custom=customPage(id);
  return custom && custom.name ? custom.name : 'Page';
}
function savePages(){
  try{ localStorage.setItem('canserver-pages', JSON.stringify(pageState)); }catch(e){}
}
function visiblePages(){
  var hidden={}, order=(pageState.order && pageState.order.length)?pageState.order.slice():BUILTIN_PAGES.slice();
  (pageState.hidden||[]).forEach(function(id){ hidden[id]=true; });
  pageState.custom.forEach(function(page){ if(order.indexOf(page.id)<0) order.push(page.id); });
  BUILTIN_PAGES.forEach(function(id){ if(order.indexOf(id)<0) order.push(id); });
  if(!hidden.trip && (pageState.order||[]).indexOf('trip')<0){
    var tripAt=order.indexOf('trip');
    if(tripAt>=0) order.splice(tripAt, 1);
    var driveAt=order.indexOf('drive');
    order.splice(driveAt>=0?driveAt+1:0, 0, 'trip');
  }
  return order.filter(function(id){
    if(hidden[id]) return false;
    return !!PAGE_META[id] || !!customPage(id);
  });
}
function ensurePages(){
  PAGES=visiblePages();
  if(PAGES.length) return;
  pageState.hidden=(pageState.hidden||[]).filter(function(id){ return id!=='drive'; });
  if(pageState.order.indexOf('drive')<0) pageState.order.unshift('drive');
  PAGES=visiblePages();
  if(!PAGES.length) PAGES=['drive'];
}
function ensureCustomPane(id){
  if(document.getElementById('pane-'+id)) return;
  var pane=document.createElement('div');
  pane.className='pane';
  pane.id='pane-'+id;
  pane.innerHTML='<div class="driveboard"></div>';
  var settings=document.getElementById('pane-settings');
  settings.parentNode.insertBefore(pane, settings);
}
function renderNav(){
  var rail=document.getElementById('rail');
  if(!rail) return;
  var html='';
  PAGES.forEach(function(id){
    var name=pageLabel(id);
    var svg=(PAGE_META[id]&&PAGE_META[id].svg)||CUSTOM_PAGE_SVG;
    html+='<button type="button" data-tab="'+id+'" data-page="'+id+'" title="'+escapeHtml(name)+'" aria-label="'+escapeHtml(name)+'">'+svg+'<span>'+escapeHtml(name)+'</span><span class="page-delete" data-page="'+id+'" aria-label="Delete '+escapeHtml(name)+'">'+PAGE_DELETE_SVG+'</span></button>';
  });
  html+='<button type="button" class="page-add" aria-label="Add page"><svg viewBox="0 0 24 24"><path d="M12 5v14M5 12h14"/></svg><span>Page</span></button>';
  html+=SETTINGS_NAV;
  rail.innerHTML=html;
  var on=currentTab();
  var railBtns=rail.querySelectorAll('button[data-tab]');
  for(var b=0;b<railBtns.length;b++) railBtns[b].classList.toggle('on', railBtns[b].getAttribute('data-tab')===on);
}
function rebuildDots(){
  var host=document.getElementById('pageDots');
  if(!host) return;
  host.innerHTML='';
  for(var i=0;i<PAGES.length;i++){
    var dot=document.createElement('i');
    if(i===0) dot.className='on';
    host.appendChild(dot);
  }
}
function restorePages(){
  pageState.custom.forEach(function(page){ ensureCustomPane(page.id); });
  ensurePages();
  renderNav();
  rebuildDots();
}
function pageIndexOf(tab){
  return PAGES.indexOf(tab);
}
function showPageDots(index){
  var host=document.getElementById('pageDots');
  if(!host) return;
  var dots=host.querySelectorAll('i');
  for(var i=0;i<dots.length;i++) dots[i].classList.toggle('on', i===index);
  host.classList.add('on');
  if(dotsTimer){ clearTimeout(dotsTimer); dotsTimer=0; }
}
function hidePageDotsSoon(){
  if(dotsTimer) clearTimeout(dotsTimer);
  dotsTimer=setTimeout(function(){
    var host=document.getElementById('pageDots');
    if(host) host.classList.remove('on');
    dotsTimer=0;
  }, 700);
}
function currentTab(){
  var on=document.querySelector('.pane.on');
  return on ? on.id.replace('pane-','') : homeTab();
}
function stepTab(dir){
  var i=PAGES.indexOf(currentTab());
  if(i<0) return;
  showTab(PAGES[(i+dir+PAGES.length)%PAGES.length]);
}
function navTabs(){
  return PAGES.concat(['settings']);
}
function stepNav(dir){
  var tabs=navTabs();
  var i=tabs.indexOf(currentTab());
  if(i<0) i=0;
  showTab(tabs[(i+dir+tabs.length)%tabs.length]);
}
document.addEventListener('keydown', function(e){
  if(e.key==='Escape'){
    if(document.getElementById('pagePop').classList.contains('on')){ e.preventDefault(); closePagePop(); return; }
    if(document.getElementById('widgetPop').classList.contains('on')){ e.preventDefault(); closeWidgetPop(); return; }
    if(document.getElementById('rangePop').classList.contains('on')){
      var suggest=document.getElementById('tileCalcSuggest');
      if(suggest && !suggest.hidden){ e.preventDefault(); hideCalcSuggest(); return; }
      e.preventDefault(); closeRange(); return;
    }
    if(document.body.classList.contains('tile-edit')){
      e.preventDefault();
      exitTileEdit();
      return;
    }
  }
  if(document.querySelector('.range-pop.on')) return;
  var tag=(e.target && e.target.tagName) ? e.target.tagName : '';
  if(tag==='INPUT' || tag==='TEXTAREA' || tag==='SELECT') return;
  if(e.key==='ArrowLeft' || e.key==='ArrowRight'){
    e.preventDefault();
    stepNav(e.key==='ArrowRight'?1:-1);
    return;
  }
  if(e.key!=='ArrowDown' && e.key!=='ArrowUp') return;
  e.preventDefault();
  if(window.pageBy) window.pageBy(e.key==='ArrowDown'?1:-1);
});
var motorsSide=false;
try{ motorsSide=localStorage.getItem('canserver-motors-layout')==='side'; }catch(e){}
function applyMotorLayout(){
  var board=document.getElementById('motorBoard');
  var btn=document.getElementById('motorSwap');
  if(board) board.classList.toggle('side', motorsSide);
  if(btn){
    btn.setAttribute('aria-pressed', motorsSide?'true':'false');
    btn.setAttribute('aria-label', motorsSide?'Stack front and rear motors':'Place front and rear motors side by side');
  }
}
function toggleMotorLayout(){
  motorsSide=!motorsSide;
  try{ localStorage.setItem('canserver-motors-layout', motorsSide?'side':'stack'); }catch(e){}
  applyMotorLayout();
  if(typeof applyTileSignals==='function') applyTileSignals(lastDash, lastLive);
  if(typeof renderTiles==='function' && widgetBoard('motors') && widgetBoard('motors').classList.contains('board-custom')){
    liveTiles.motors=placed(defaultTiles('motors'), 2);
    renderTiles('motors');
  }
}
document.getElementById('motorSwap').addEventListener('click', function(ev){
  ev.stopPropagation();
  toggleMotorLayout();
});
applyMotorLayout();
var testOn=false;
var testStarted=0;
var testDriveTimer=0;
function setTestUi(){
  var btn=document.getElementById('testBtn');
  var status=document.getElementById('testStatus');
  if(btn) btn.textContent=testOn?'Stop test':'Start test';
  if(status) status.textContent=testOn?'Test is running. Values on the dashboard are sample data.':'Starts moving sample values so the dashboard can be checked without the car.';
}
var lastServerOk=false;
function setConnectionStatus(serverOn, carState){
  var banner=document.getElementById('svcBanner');
  var line=document.getElementById('svcLine');
  var serverEl=document.getElementById('connServer');
  var settings=document.getElementById('connStatus');
  var labels={offline:'Not connected', live:'Connected', charging:'Charging', test:'Test'};
  if(!labels[carState]) carState='offline';
  lastServerOk=!!serverOn;
  if(serverEl) serverEl.textContent=serverOn?'Connected':'Not connected';
  if(settings) settings.textContent=labels[carState];
  if(line) line.textContent=carState==='test'?'TEST':(serverOn?'CONNECTED TO CANSERVER':'NOT CONNECTED TO CANSERVER');
  var hideBanner=!!serverOn && carState!=='test';
  var bannerChanged=banner && banner.hidden!==hideBanner;
  if(banner) banner.hidden=hideBanner;
  if(bannerChanged && typeof renderTiles==='function'){
    var tab=currentTab();
    if(widgetBoard(tab)) renderTiles(tab);
  }
}
var navHideTimer=0;
function navLockedOpen(){
  return document.body.classList.contains('tile-edit') || (typeof widgetDrag!=='undefined' && !!widgetDrag);
}
function setNavOpen(open){
  var rail=document.getElementById('rail');
  var handle=document.getElementById('navHandle');
  if(navLockedOpen()) open=true;
  var changed=document.body.classList.contains('nav-open')!==!!open;
  document.body.classList.toggle('nav-open', !!open);
  if(rail) rail.classList.toggle('nav-away', !open);
  if(handle){
    handle.setAttribute('aria-expanded', open?'true':'false');
    handle.setAttribute('aria-label', open?'Hide pages':'Show pages');
    handle.title=open?'Hide pages':'Show pages';
  }
  if(changed && typeof renderTiles==='function' && !(typeof widgetDrag!=='undefined' && widgetDrag)){
    var tab=currentTab();
    if(widgetBoard(tab)) renderTiles(tab);
  }
}
function scheduleNavHide(){
  if(navHideTimer) clearTimeout(navHideTimer);
  navHideTimer=0;
  if(navLockedOpen()) return;
  navHideTimer=setTimeout(function(){
    navHideTimer=0;
    if(!navLockedOpen()) setNavOpen(false);
  }, 3500);
}
function revealNav(){
  setNavOpen(true);
  scheduleNavHide();
}
function toggleNav(){
  if(document.body.classList.contains('nav-open') && !navLockedOpen()) setNavOpen(false);
  else revealNav();
}
(function bindNavHandle(){
  var handle=document.getElementById('navHandle');
  var rail=document.getElementById('rail');
  if(handle) handle.addEventListener('click', function(ev){
    ev.preventDefault();
    ev.stopPropagation();
    toggleNav();
  });
  if(rail){
    rail.addEventListener('pointerenter', function(){
      if(document.body.classList.contains('nav-open')) revealNav();
    });
    rail.addEventListener('pointerleave', function(){ scheduleNavHide(); });
    rail.addEventListener('pointerdown', function(){
      if(document.body.classList.contains('nav-open')) revealNav();
    });
  }
})();
function clearLiveValues(){
  ['minBattF','maxBattF','avgBattF','socBig','socPct','effWhMi','packKw','packDischLim','packRegenLim','auxKw','batFlow','ptFlow','batInletF','ptInletF','battSoc','remainKwh','fullKwh','battVolts','battAmps','battPackKw','battMinF','battMaxF','frontKw','rearKw','frontTempF','rearTempF','chgKw','chgV','chgA','chgPackKw','chgTempF','chgSoc','drvOdo','drvRemain','drvFull','drvVolts','drvAmps','drvBuffer','drvFrontKw','drvRearKw','drvFrontTemp','drvRearTemp','drvFrontLim','drvRearLim','drvTorque','drvCool','drvHeat','drvChgKw','drvChgV','drvChgA','drvCabinF','drvHum','tripMiles','tripKwh','tripEff','tripOdo'].forEach(function(id){ set(id,'—'); });
  if(typeof customWidgets!=='undefined') customWidgets.forEach(function(w){ set('cw-'+w.id, '—'); });
  if(typeof applyTileSignals==='function') applyTileSignals(null, false);
  paintFills(null, false);
}
function toggleTest(){
  testOn=!testOn;
  tickGen++;
  if(testOn) setConnectionStatus(lastServerOk, 'test');
  else setConnectionStatus(lastServerOk, lastLive?'live':'offline');
  if(testDriveTimer){ clearTimeout(testDriveTimer); testDriveTimer=0; }
  if(testOn){
    tripBeforeTest={startOdo:tripState.startOdo, energyKwh:tripState.energyKwh};
    tripState.startOdo=null;
    tripState.energyKwh=0;
    tripState.lastMs=0;
    testStarted=Date.now();
    testDriveTimer=setTimeout(function(){
      testDriveTimer=0;
      if(testOn) showTab(homeTab());
    }, 500);
  }else{
    if(tripBeforeTest){
      tripState.startOdo=tripBeforeTest.startOdo;
      tripState.energyKwh=tripBeforeTest.energyKwh;
      tripBeforeTest=null;
    }
    tripState.lastMs=0;
    clearLiveValues();
  }
  setTestUi();
  tick();
}
function testSample(){
  var t=(Date.now()-testStarted)/1000;
  var speed=48+22*Math.sin(t/2.4);
  var soc=64+6*Math.sin(t/7);
  var front=18+16*Math.sin(t/1.7);
  var rear=24+18*Math.sin(t/1.9+0.6);
  var pack=-(front+rear)+4*Math.sin(t/3);
  return {
    canAlive:true,
    UIspeed:speed/0.621371,
    socAVE:soc,
    battPower:pack*1000,
    frontPower:front,
    rearPower:rear,
    frontPowerLimit:120+10*Math.sin(t/6),
    rearPowerLimit:160+12*Math.sin(t/5.4),
    rearTorque:180+40*Math.sin(t/2.2),
    minBattTemp:22+2*Math.sin(t/5),
    maxBattTemp:28+2*Math.sin(t/4.2),
    batteryCoolTarget:30,
    batteryHeatTarget:15,
    cabin_temp:21+1.5*Math.sin(t/8),
    cabin_humidity:42+4*Math.sin(t/9),
    energyBuffer:4.2+0.4*Math.sin(t/7),
    expectedEnergyRemaining:44+3*Math.sin(t/10),
    odometer:48210+t*0.01,
    coolantFlowBatActual:7+2*Math.sin(t/3.3),
    coolantFlowPTActual:5+2*Math.sin(t/2.8),
    tempCoolandBatInlet:26+3*Math.sin(t/6),
    tempCoolandBatPTlet:30+3*Math.sin(t/5.5),
    maxRegen:70+10*Math.sin(t/8),
    maxDischarge:190+20*Math.sin(t/9),
    nominalEnergyRemaining:46+3*Math.sin(t/10),
    nominalFullPackEnergy:74.5,
    battVolts:352+6*Math.sin(t/6),
    battAmps:pack*1000/(352+6*Math.sin(t/6)),
    frontInverterTemp:38+6*Math.sin(t/4),
    rearInverterTemp:42+6*Math.sin(t/4.4),
    chargeLinePower:0,
    chargeLineVoltage:2,
    chargeLineCurrent:0,
    battTempPct:40+8*Math.sin(t/6),
    masterUpTime:Math.round(t)
  };
}
var bgState={mode:'topo', color:'#1C1C1E', translucency:28};
try{
  var savedBg=JSON.parse(localStorage.getItem('canserver-background')||'null');
  if(savedBg){
    if(savedBg.mode==='solid' || savedBg.mode==='topo') bgState.mode=savedBg.mode;
    if(typeof savedBg.color==='string' && /^#[0-9A-Fa-f]{6}$/.test(savedBg.color)) bgState.color=savedBg.color;
    if(isFinite(+savedBg.translucency)) bgState.translucency=Math.max(0, Math.min(80, Math.round(+savedBg.translucency)));
  }
}catch(e){}
function saveBackground(){
  try{ localStorage.setItem('canserver-background', JSON.stringify(bgState)); }catch(e){}
}
function applyBackground(remember){
  var mode=bgState.mode==='solid'?'solid':'topo';
  document.body.setAttribute('data-bg', mode);
  if(mode==='solid') document.body.style.backgroundColor=bgState.color;
  else document.body.style.backgroundColor='';
  var alpha=1-(bgState.translucency/100);
  document.documentElement.style.setProperty('--tile-alpha', String(alpha));
  var styleLabel=document.getElementById('bgStyleLabel');
  if(styleLabel) styleLabel.textContent=mode==='solid'?'Solid color':'Topography';
  var opts=document.querySelectorAll('#bgSeg [data-bg-opt]');
  for(var i=0;i<opts.length;i++) opts[i].classList.toggle('on', opts[i].getAttribute('data-bg-opt')===mode);
  var colorField=document.getElementById('bgColorField');
  if(colorField) colorField.hidden=mode!=='solid';
  var colorInput=document.getElementById('bgColor');
  if(colorInput) colorInput.value=bgState.color;
  var slider=document.getElementById('tileAlpha');
  if(slider) slider.value=String(bgState.translucency);
  var alphaLabel=document.getElementById('tileAlphaLabel');
  if(alphaLabel) alphaLabel.textContent=bgState.translucency+'%';
  if(remember) saveBackground();
}
function showSettingsTab(name){
  var allowed={display:1,network:1,system:1};
  if(!allowed[name]) name='display';
  var btns=document.querySelectorAll('#settingsSeg [data-settings-tab]');
  for(var s=0;s<btns.length;s++){
    btns[s].classList.toggle('on', btns[s].getAttribute('data-settings-tab')===name);
  }
  var panes=document.querySelectorAll('.settings-pane');
  for(var j=0;j<panes.length;j++){
    panes[j].classList.toggle('on', panes[j].id==='settings-'+name);
  }
  var hint=document.getElementById('settingsHint');
  if(hint) hint.textContent=name==='network'?'Network':(name==='system'?'System':'Display');
  try{ sessionStorage.setItem('canserver-settings-tab', name); }catch(e){}
  if(name==='network') refreshWifi();
}
function setRssi(rssi, connected){
  var box=document.getElementById('rssiBox');
  var text=document.getElementById('rssiText');
  var bars=document.querySelectorAll('#rssiBars b');
  if(!box || !text) return;
  box.classList.remove('excellent','good','fair','weak');
  for(var r=0;r<bars.length;r++) bars[r].classList.remove('on');
  if(!connected || rssi==null || Number.isNaN(+rssi)){ text.textContent='—'; return; }
  var dbm=+rssi;
  var level='weak', lit=1, label='Weak';
  if(dbm>=-55){ level='excellent'; lit=4; label='Excellent'; }
  else if(dbm>=-67){ level='good'; lit=3; label='Good'; }
  else if(dbm>=-75){ level='fair'; lit=2; label='Fair'; }
  box.classList.add(level);
  for(var b=0;b<lit && b<bars.length;b++) bars[b].classList.add('on');
  text.textContent=label+' · '+dbm+' dBm';
}
async function refreshWifi(){
  try{
    var st=await fetch('/api/wifi').then(function(r){return r.json();});
    document.getElementById('staStatus').textContent=st.staConnected?'Connected':(st.state|| (st.staConfigured?'Connecting':'Not joined'));
    document.getElementById('staDetail').textContent=st.error||'—';
    document.getElementById('staSsidLabel').textContent=st.staSsid||'—';
    setRssi(st.rssi, !!st.staConnected);
    document.getElementById('staIp').textContent=st.staConnected?st.staIp:'—';
    document.getElementById('staMac').textContent=st.staMac||'—';
    var ssid=document.getElementById('homeSsid');
    if(ssid && !ssid.value && st.staSsid) ssid.value=st.staSsid;
  }catch(e){
    document.getElementById('staStatus').textContent='Unavailable';
    document.getElementById('staDetail').textContent='Wi-Fi API missing. Flash the latest firmware.';
    setRssi(null, false);
  }
}
async function joinHomeWifi(){
  var ssid=(document.getElementById('homeSsid').value||'').trim();
  var pass=document.getElementById('homePass').value||'';
  if(!ssid){ alert('Enter the home Wi-Fi name'); return; }
  var joinBtn=document.getElementById('joinBtn');
  if(joinBtn) joinBtn.disabled=true;
  document.getElementById('staStatus').textContent='Connecting';
  document.getElementById('staDetail').textContent='Saving '+ssid+'…';
  var q='ssid='+encodeURIComponent(ssid)+'&pass='+encodeURIComponent(pass);
  try{
    var res=await fetch('/api/wifi/join?'+q,{method:'POST'});
    var j=await res.json();
    if(!res.ok || !j.ok){
      document.getElementById('staStatus').textContent='Join failed';
      document.getElementById('staDetail').textContent=(j && j.error) ? j.error : 'Could not save Wi-Fi';
    }else{
      document.getElementById('staDetail').textContent='Joining '+ssid+'…';
    }
  }catch(e){
    document.getElementById('staStatus').textContent='Join failed';
    document.getElementById('staDetail').textContent='Could not reach the CANserver Wi-Fi API';
  }
  if(joinBtn) joinBtn.disabled=false;
  refreshWifi();
}
async function forgetHomeWifi(){
  if(!confirm('Forget the home Wi-Fi network? The car hotspot stays available.')) return;
  try{ await fetch('/api/wifi/forget',{method:'POST'}); }catch(e){}
  document.getElementById('homePass').value='';
  refreshWifi();
}
(function initTheme(){
  var t='dark';
  try{
    var saved=localStorage.getItem('canserver-theme-choice');
    if(saved==='light' || saved==='dark') t=saved;
  }catch(e){}
  applyTheme(t, false);
})();
(function initTileSize(){
  var size='l';
  try{
    var saved=localStorage.getItem('canserver-tile-size');
    if(saved==='s' || saved==='m' || saved==='l' || saved==='xl') size=saved;
  }catch(e){}
  applyTileSize(size, false);
})();
(function initTileSecondarySize(){
  var size='l';
  try{
    var saved=localStorage.getItem('canserver-tile-secondary-size');
    if(saved==='s' || saved==='m' || saved==='l' || saved==='xl') size=saved;
  }catch(e){}
  applyTileSecondarySize(size, false);
})();
restorePages();
(function initTabs(){
  var rail=document.getElementById('rail');
  var navHold=null, navHeld=false;
  function clearNavHold(){
    if(navHold) clearTimeout(navHold.timer);
    navHold=null;
  }
  function startNavJiggle(){
    var hold=navHold;
    navHold=null;
    if(!hold) return;
    navHeld=true;
    if(currentTab()!==hold.page) showTab(hold.page);
    if(typeof enterTileEdit==='function') enterTileEdit();
    if(navigator.vibrate) navigator.vibrate(12);
  }
  rail.addEventListener('pointerdown', function(ev){
    if(ev.button>0) return;
    if(ev.target.closest && ev.target.closest('.page-delete, .page-add')) return;
    var btn=ev.target.closest && ev.target.closest('[data-page]');
    if(!btn) return;
    navHeld=false;
    clearNavHold();
    navHold={page:btn.getAttribute('data-page'), x:ev.clientX, y:ev.clientY, timer:setTimeout(startNavJiggle, 400)};
  });
  rail.addEventListener('pointermove', function(ev){
    if(!navHold) return;
    if(Math.abs(ev.clientX-navHold.x)>10 || Math.abs(ev.clientY-navHold.y)>10) clearNavHold();
  });
  rail.addEventListener('pointerup', clearNavHold);
  rail.addEventListener('pointercancel', clearNavHold);
  rail.addEventListener('contextmenu', function(ev){
    if(ev.target.closest && ev.target.closest('[data-page]')) ev.preventDefault();
  });
  rail.addEventListener('click', function(ev){
    if(navHeld){
      navHeld=false;
      ev.preventDefault();
      ev.stopPropagation();
      return;
    }
    var del=ev.target.closest && ev.target.closest('.page-delete');
    if(del){
      ev.preventDefault();
      ev.stopPropagation();
      if(document.body.classList.contains('tile-edit')) deletePage(del.getAttribute('data-page'));
      return;
    }
    if(ev.target.closest && ev.target.closest('.page-add')){
      ev.preventDefault();
      if(document.body.classList.contains('tile-edit')) openPagePop();
      return;
    }
    var btn=ev.target.closest && ev.target.closest('[data-tab]');
    if(!btn) return;
    ev.preventDefault();
    if(typeof widgetDrag!=='undefined' && widgetDrag) return;
    if(window.scrollToTab) window.scrollToTab(btn.getAttribute('data-tab'));
    else showTab(btn.getAttribute('data-tab'));
  });
  showTab(homeTab());
  uiBooted=true;
  setConnectionStatus(false, 'offline');
  revealNav();
})();
document.getElementById('themeSeg').addEventListener('click', function(e){
  var t=e.target;
  while(t && t!==this && !(t.getAttribute && t.getAttribute('data-theme-opt'))) t=t.parentNode;
  if(!t || t===this) return;
  applyTheme(t.getAttribute('data-theme-opt'), true);
});
document.getElementById('tileSizeSeg').addEventListener('click', function(e){
  var t=e.target;
  while(t && t!==this && !(t.getAttribute && t.getAttribute('data-tile-size'))) t=t.parentNode;
  if(!t || t===this) return;
  applyTileSize(t.getAttribute('data-tile-size'), true);
});
document.getElementById('tileSecondarySizeSeg').addEventListener('click', function(e){
  var t=e.target;
  while(t && t!==this && !(t.getAttribute && t.getAttribute('data-tile-secondary-size'))) t=t.parentNode;
  if(!t || t===this) return;
  applyTileSecondarySize(t.getAttribute('data-tile-secondary-size'), true);
});
document.getElementById('settingsSeg').addEventListener('click', function(e){
  var t=e.target;
  while(t && t!==this && !(t.getAttribute && t.getAttribute('data-settings-tab'))) t=t.parentNode;
  if(!t || t===this) return;
  showSettingsTab(t.getAttribute('data-settings-tab'));
});
document.getElementById('bgSeg').addEventListener('click', function(e){
  var t=e.target;
  while(t && t!==this && !(t.getAttribute && t.getAttribute('data-bg-opt'))) t=t.parentNode;
  if(!t || t===this) return;
  bgState.mode=t.getAttribute('data-bg-opt')==='solid'?'solid':'topo';
  applyBackground(true);
});
document.getElementById('bgColor').addEventListener('input', function(){
  bgState.color=this.value;
  bgState.mode='solid';
  applyBackground(true);
});
document.getElementById('tileAlpha').addEventListener('input', function(){
  bgState.translucency=Math.max(0, Math.min(80, Math.round(+this.value||0)));
  applyBackground(true);
});
applyBackground(false);
document.getElementById('settingsClose').addEventListener('click', function(){
  showTab(homeTab());
});
showSettingsTab('display');
function paintPower(id, kw){
  var el=document.getElementById(id);
  if(!el) return;
  set(id, n(kw,1));
  el.className=kw<-0.2?'neg':(kw>0.2?'pos':'');
}
var tickGen=0;
var tickBusy=false;
var refreshFails=0;
async function tick(){
  if(tickBusy) return;
  tickBusy=true;
  try{
  var gen=tickGen;
  var testing=testOn;
  var d;
  if(testing){
    d=testSample();
  }else{
    var ctrl=new AbortController();
    var timer=setTimeout(function(){ ctrl.abort(); }, 2000);
    try{
      var res=await fetch('/refresh',{signal:ctrl.signal, cache:'no-store'});
      if(!res.ok) throw new Error('refresh');
      d=await res.json();
      refreshFails=0;
    }catch(e){
      if(gen!==tickGen || testOn) return;
      refreshFails++;
      if(refreshFails>=4){
        clearLiveValues();
        setConnectionStatus(false, 'offline');
      }
      return;
    }finally{
      clearTimeout(timer);
    }
  }
  if(gen!==tickGen || testing!==testOn) return;
  var live=!!d.canAlive;
  var soc=clamp(+d.socAVE||0,0,100);
  var packKw=(+d.battPower||0)/1000;
  var front=+d.frontPower||0;
  var rear=+d.rearPower||0;
  var auxKw=packKw-(front+rear);
  var charging=(+d.chargeLinePower||0)>0.3;
  if(testOn) setConnectionStatus(lastServerOk, 'test');
  else setConnectionStatus(true, !live?'offline':(charging?'charging':'live'));
  updateTrip(d, live);
  set('tripMiles', live?n(METRICS.tripMiles.read(d),2):'—');
  set('tripKwh', live?n(tripState.energyKwh,2):'—');
  var tripEffNow=live?METRICS.tripEff.read(d):null;
  set('tripEff', tripEffNow==null?'—':n(tripEffNow,0));
  set('tripOdo', live?n(odometerMiles(d),2):'—');

  set('minBattF', live?fdeg(d.minBattTemp):'—');
  set('maxBattF', live?fdeg(d.maxBattTemp):'—');
  set('avgBattF', live?fdeg(((+d.minBattTemp||0)+(+d.maxBattTemp||0))/2):'—');
  set('socBig', live?n(soc,0):'—');
  set('socPct', live?n(soc,0):'—');
  var ring=document.getElementById('socRing');
  if(ring) ring.style.setProperty('--soc', live?soc:0);
  var eff=live?whPerMi(d):null;
  if(eff!=null) noteEfficiency(eff);
  set('effWhMi', eff==null?'—':n(eff,0));
  set('drvRemain', live?n(d.nominalEnergyRemaining,1):'—');
  set('drvFull', live?n(d.nominalFullPackEnergy,1):'—');
  set('drvVolts', live?n(d.battVolts,0):'—');
  set('drvAmps', live?n(d.battAmps,0):'—');
  set('drvBuffer', live?n(d.energyBuffer,1):'—');
  set('drvFrontKw', live?n(front,0):'—');
  set('drvRearKw', live?n(rear,0):'—');
  set('drvFrontTemp', live?fdeg(d.frontInverterTemp):'—');
  set('drvRearTemp', live?fdeg(d.rearInverterTemp):'—');
  set('drvFrontLim', live?n(d.frontPowerLimit,0):'—');
  set('drvRearLim', live?n(d.rearPowerLimit,0):'—');
  set('drvTorque', live?i(d.rearTorque):'—');
  set('drvCool', live?fdeg(d.batteryCoolTarget):'—');
  set('drvHeat', live?fdeg(d.batteryHeatTarget):'—');
  set('drvChgKw', live?n(d.chargeLinePower,1):'—');
  set('drvChgV', live?n(d.chargeLineVoltage,0):'—');
  set('drvChgA', live?n(d.chargeLineCurrent,0):'—');
  set('drvCabinF', live?fdeg(d.cabin_temp):'—');
  set('drvHum', live?i(d.cabin_humidity):'—');
  if(live) paintPower('packKw', packKw);
  else set('packKw','—');
  set('batFlow', live?n(d.coolantFlowBatActual,0):'—');
  set('ptFlow', live?n(d.coolantFlowPTActual,0):'—');
  set('batInletF', live?fdeg(d.tempCoolandBatInlet):'—');
  set('ptInletF', live?fdeg(d.tempCoolandBatPTlet):'—');
  set('packDischLim', live?n(d.maxDischarge,0):'—');
  set('packRegenLim', live?n(d.maxRegen,0):'—');

  set('battSoc', live?n(soc,0):'—');
  set('remainKwh', live?n(d.nominalEnergyRemaining,1):'—');
  set('fullKwh', live?n(d.nominalFullPackEnergy,1):'—');
  set('battVolts', live?n(d.battVolts,0):'—');
  set('battAmps', live?n(d.battAmps,0):'—');
  if(live) paintPower('battPackKw', packKw); else set('battPackKw','—');
  set('battMinF', live?fdeg(d.minBattTemp):'—');
  set('battMaxF', live?fdeg(d.maxBattTemp):'—');

  set('frontKw', live?n(front,0):'—');
  set('rearKw', live?n(rear,0):'—');
  set('frontTempF', live?fdeg(d.frontInverterTemp):'—');
  set('rearTempF', live?fdeg(d.rearInverterTemp):'—');

  set('chgKw', live?n(d.chargeLinePower,1):'—');
  set('chgV', live?n(d.chargeLineVoltage,0):'—');
  set('chgA', live?n(d.chargeLineCurrent,0):'—');
  if(live) paintPower('chgPackKw', packKw); else set('chgPackKw','—');
  var battF = live ? fdeg(((+d.minBattTemp||0)+(+d.maxBattTemp||0))/2) : '—';
  set('chgTempF', battF==='—'?'—':battF+'°F');
  set('chgSoc', live?n(soc,0)+'%':'—');
  lastDash=d;
  lastLive=live;
  paintCustomWidgets(d, live);
  applyTileSignals(d, live);
  applyTileSecondary(d, live);
  paintFills(d, live);
  set('masterUpTimeSys', i(d.masterUpTime));
  }finally{
    tickBusy=false;
  }
}
(function bindGestures(){
  var x0=0, y0=0, tracking=false, paging=false, settling=false, slideDir=1, startTarget=null, settleTimer=0;
  var navScrolling=false, navScrollTimer=0, navScrollFinish=null;
  var content=document.querySelector('.content');
  var PAGE_GAP=18;
  function pageIndex(tab){
    var i=PAGES.indexOf(tab);
    return i<0?0:i;
  }
  function paneFor(tab){ return document.getElementById('pane-'+tab); }
  function pageSpan(){
    var pane=document.querySelector('.pane.on') || content;
    return (pane.clientHeight||content.clientHeight||1)+PAGE_GAP;
  }
  function scrollParent(node){
    while(node && node!==document.body){
      if(node.classList && (node.classList.contains('util') || node.classList.contains('settings-body'))) return node;
      node=node.parentNode;
    }
    return null;
  }
  function canScroll(node, dy){
    var el=scrollParent(node);
    if(!el) return false;
    if(dy<0) return el.scrollTop+el.clientHeight<el.scrollHeight-2;
    if(dy>0) return el.scrollTop>2;
    return false;
  }
  function clearSlide(){
    var panes=document.querySelectorAll('.pane');
    for(var i=0;i<panes.length;i++){
      panes[i].classList.remove('slide');
      panes[i].classList.remove('snap');
      panes[i].style.transform='';
      panes[i].style.transitionDuration='';
    }
  }
  function cancelNavScroll(){
    if(!navScrolling) return;
    if(navScrollTimer){ clearTimeout(navScrollTimer); navScrollTimer=0; }
    navScrollFinish=null;
    navScrolling=false;
    settling=false;
    clearSlide();
  }
  function markNav(tab){
    var railBtns=document.querySelectorAll('.rail button[data-tab]');
    for(var b=0;b<railBtns.length;b++){
      railBtns[b].classList.toggle('on', railBtns[b].getAttribute('data-tab')===tab);
    }
  }
  function scrollToTab(tab){
    if(tab==='odo') tab='batt';
    if(tab!=='settings' && PAGES.indexOf(tab)<0) tab=homeTab();
    if(!document.getElementById('pane-'+tab)) tab=homeTab();
    var from=currentTab();
    if(from===tab){
      cancelNavScroll();
      showTab(tab);
      return;
    }
    if(settling && !navScrolling){
      showTab(tab);
      return;
    }
    cancelNavScroll();
    from=currentTab();
    var order=PAGES.concat(['settings']);
    var iFrom=order.indexOf(from), iTo=order.indexOf(tab);
    if(iFrom<0 || iTo<0){
      showTab(tab);
      return;
    }
    var dir=iTo>iFrom?1:-1, steps=Math.abs(iTo-iFrom), panes=[], i, id, pane;
    for(i=0;i<=steps;i++){
      id=order[iFrom+dir*i];
      pane=paneFor(id);
      if(!pane){
        showTab(tab);
        return;
      }
      if(id!=='settings' && typeof renderTiles==='function' && widgetBoard(id)) renderTiles(id);
      panes.push(pane);
    }
    navScrolling=true;
    settling=true;
    tracking=false;
    paging=false;
    markNav(tab);
    var span=pageSpan();
    var all=document.querySelectorAll('.pane');
    for(i=0;i<all.length;i++){
      if(panes.indexOf(all[i])<0){
        all[i].classList.remove('slide');
        all[i].classList.remove('snap');
        all[i].style.transform='';
        all[i].style.transitionDuration='';
      }
    }
    for(i=0;i<panes.length;i++){
      panes[i].classList.add('slide');
      panes[i].classList.remove('snap');
      panes[i].style.transitionDuration='';
      panes[i].style.transform='translateY('+(dir*i*span)+'px)';
    }
    if(from!=='settings') showPageDots(pageIndex(from));
    var duration=Math.min(340, 180+steps*40);
    for(i=0;i<panes.length;i++){
      panes[i].classList.add('snap');
      panes[i].style.transitionDuration=duration+'ms';
    }
    void panes[0].offsetHeight;
    for(i=0;i<panes.length;i++){
      panes[i].style.transform='translateY('+(dir*(i-steps)*span)+'px)';
    }
    var target=panes[panes.length-1];
    var finished=false;
    function finish(ev){
      if(finished) return;
      if(ev && (ev.target!==target || ev.propertyName!=='transform')) return;
      finished=true;
      target.removeEventListener('transitionend', finish);
      if(navScrollTimer){ clearTimeout(navScrollTimer); navScrollTimer=0; }
      navScrollFinish=null;
      showTab(tab);
      clearSlide();
      settling=false;
      navScrolling=false;
    }
    navScrollFinish=finish;
    target.addEventListener('transitionend', finish);
    navScrollTimer=setTimeout(finish, duration+80);
  }
  window.scrollToTab=scrollToTab;
  function showSlide(dir, dy){
    var cur=currentTab();
    var next=PAGES[(pageIndex(cur)+dir+PAGES.length)%PAGES.length];
    var a=paneFor(cur), b=paneFor(next);
    if(!a || !b) return;
    slideDir=dir;
    var panes=document.querySelectorAll('.pane');
    for(var i=0;i<panes.length;i++){
      if(panes[i]!==a && panes[i]!==b){
        panes[i].classList.remove('slide');
        panes[i].classList.remove('snap');
        panes[i].style.transform='';
      }
    }
    a.classList.add('slide');
    b.classList.add('slide');
    a.classList.remove('snap');
    b.classList.remove('snap');
    var span=pageSpan();
    a.style.transform='translateY('+dy+'px)';
    b.style.transform='translateY('+(dy+(dir>0?span:-span))+'px)';
    var idx=pageIndex(cur);
    if(Math.abs(dy)>(content.clientHeight||1)*0.45) idx=pageIndex(next);
    showPageDots(idx);
  }
  function settle(go, dir){
    var cur=currentTab();
    var next=PAGES[(pageIndex(cur)+dir+PAGES.length)%PAGES.length];
    var a=paneFor(cur), b=paneFor(next);
    if(!a || !b){ clearSlide(); settling=false; return; }
    settling=true;
    showPageDots(go?pageIndex(next):pageIndex(cur));
    var span=pageSpan();
    a.classList.add('slide');
    b.classList.add('slide');
    a.classList.add('snap');
    b.classList.add('snap');
    void a.offsetHeight;
    if(go){
      a.style.transform='translateY('+(dir>0?-span:span)+'px)';
      b.style.transform='translateY(0px)';
    }else{
      a.style.transform='translateY(0px)';
      b.style.transform='translateY('+(dir>0?span:-span)+'px)';
    }
    var finished=false;
    function finish(ev){
      if(finished) return;
      if(ev && (ev.target!==b || ev.propertyName!=='transform')) return;
      finished=true;
      b.removeEventListener('transitionend', finish);
      if(settleTimer){ clearTimeout(settleTimer); settleTimer=0; }
      if(go) stepTab(dir);
      clearSlide();
      settling=false;
      showPageDots(pageIndex(currentTab()));
      hidePageDotsSoon();
    }
    b.addEventListener('transitionend', finish);
    settleTimer=setTimeout(finish, 420);
  }
  function pageBy(dir){
    if(settling || paging || tracking) return;
    if(PAGES.indexOf(currentTab())<0) return;
    showSlide(dir, 0);
    settle(true, dir);
  }
  window.pageBy=pageBy;
  function rangeOpen(){
    return !!document.querySelector('.range-pop.on');
  }
  function start(x,y,target){
    if(rangeOpen() || settling || document.body.classList.contains('tile-edit') || PAGES.indexOf(currentTab())<0){ tracking=false; return; }
    x0=x; y0=y; tracking=true; paging=false; startTarget=target;
  }
  function move(x,y){
    if(!tracking || settling) return;
    if(document.body.classList.contains('tile-edit')){ tracking=false; return; }
    var dx=x-x0, dy=y-y0;
    if(!paging && Math.abs(dy)>12 && Math.abs(dy)>Math.abs(dx)*1.2){
      if(canScroll(startTarget, dy)) return;
      paging=true;
    }
    if(paging) showSlide(dy<0?1:-1, dy);
  }
  function end(x,y,target){
    if(!tracking) return;
    tracking=false;
    if(document.body.classList.contains('tile-edit')) return;
    var dx=x-x0, dy=y-y0;
    if(paging || Math.abs(dx)>=12 || Math.abs(dy)>=12) window.tileClickBlocked=true;
    if(paging){
      var dir=dy===0?slideDir:(dy<0?1:-1);
      var go=Math.abs(dy)>56;
      paging=false;
      settle(go, dir);
    }
  }
  var lastTouch=0;
  document.addEventListener('touchstart', function(e){
    if(!e.changedTouches[0]) return;
    lastTouch=Date.now();
    start(e.changedTouches[0].clientX, e.changedTouches[0].clientY, e.target);
  }, {passive:true});
  document.addEventListener('touchmove', function(e){
    if(!e.changedTouches[0]) return;
    move(e.changedTouches[0].clientX, e.changedTouches[0].clientY);
    if(paging) e.preventDefault();
  }, {passive:false});
  document.addEventListener('touchend', function(e){
    if(!e.changedTouches[0]) return;
    lastTouch=Date.now();
    end(e.changedTouches[0].clientX, e.changedTouches[0].clientY, e.target);
  });
  document.addEventListener('mousedown', function(e){
    if(Date.now()-lastTouch<700) return;
    start(e.clientX, e.clientY, e.target);
  });
  document.addEventListener('mousemove', function(e){
    if(Date.now()-lastTouch<700) return;
    move(e.clientX, e.clientY);
  });
  document.addEventListener('mouseup', function(e){
    if(Date.now()-lastTouch<700) return;
    end(e.clientX, e.clientY, e.target);
  });
  var wheelAcc=0, wheelLock=0, wheelTimer=0;
  document.addEventListener('wheel', function(e){
    if(rangeOpen() || document.body.classList.contains('tile-edit')) return;
    if(currentTab()==='settings' || PAGES.indexOf(currentTab())<0) return;
    if(Math.abs(e.deltaX)>Math.abs(e.deltaY)) return;
    e.preventDefault();
    if(settling || paging || tracking || Date.now()<wheelLock) return;
    var dy=e.deltaY;
    if(e.deltaMode===1) dy*=16;
    else if(e.deltaMode===2) dy*=content.clientHeight||1;
    wheelAcc+=dy;
    if(wheelTimer) clearTimeout(wheelTimer);
    wheelTimer=setTimeout(function(){ wheelAcc=0; wheelTimer=0; }, 180);
    if(Math.abs(wheelAcc)<40) return;
    var dir=wheelAcc>0?1:-1;
    wheelAcc=0;
    wheelLock=Date.now()+480;
    pageBy(dir);
  }, {passive:false});
})();
var lastDash=null;
var lastLive=false;
var customRanges={};
try{ customRanges=JSON.parse(localStorage.getItem('canserver-ranges')||'{}')||{}; }catch(e){ customRanges={}; }
var METRICS={
  efficiency:{label:'Efficiency', unit:'Wh/mi', min:0, max:500, read:function(d){ var v=whPerMi(d); return v==null?0:v; }},
  soc:{label:'Battery', unit:'%', min:0, max:100, read:function(d){ return +d.socAVE||0; }},
  packKw:{label:'Pack', unit:'kW', min:-80, max:250, signed:true, read:function(d){ return (+d.battPower||0)/1000; }, given:function(d){
    var regen=+d.maxRegen||0, discharge=+d.maxDischarge||0;
    if(!(regen>0) && !(discharge>0)) return null;
    return {min:regen>0?-regen:-80, max:discharge>0?discharge:250};
  }},
  auxKw:{label:'Aux', unit:'kW', min:-40, max:40, read:function(d){
    return ((+d.battPower||0)/1000)-((+d.frontPower||0)+(+d.rearPower||0));
  }},
  frontKw:{label:'Front Motor', unit:'kW', min:0, max:160, signed:true, read:function(d){ return +d.frontPower||0; }, given:function(d){
    var lim=+d.frontPowerLimit||0;
    return lim>0?{min:0, max:lim}:null;
  }},
  rearKw:{label:'Rear Motor', unit:'kW', min:0, max:200, signed:true, read:function(d){ return +d.rearPower||0; }, given:function(d){
    var lim=+d.rearPowerLimit||0;
    return lim>0?{min:0, max:lim}:null;
  }},
  minBatt:{label:'Battery min', unit:'°F', min:20, max:140, read:function(d){ return (+d.minBattTemp||0)*9/5+32; }, given:tempTargets},
  maxBatt:{label:'Battery max', unit:'°F', min:20, max:140, read:function(d){ return (+d.maxBattTemp||0)*9/5+32; }, given:tempTargets},
  batFlow:{label:'Battery coolant flow', unit:'LPM', min:0, max:20, read:function(d){ return +d.coolantFlowBatActual||0; }},
  ptFlow:{label:'Powertrain coolant flow', unit:'LPM', min:0, max:20, read:function(d){ return +d.coolantFlowPTActual||0; }},
  chargeKw:{label:'Charge line', unit:'kW', min:0, max:250, read:function(d){ return +d.chargeLinePower||0; }},
  cabin:{label:'Cabin', unit:'°F', min:40, max:100, read:function(d){ return (+d.cabin_temp||0)*9/5+32; }},
  remain:{label:'Remaining', unit:'kWh', min:0, max:100, read:function(d){ return +d.nominalEnergyRemaining||0; }, given:function(d){
    var full=+d.nominalFullPackEnergy||0;
    return full>0?{min:0, max:full}:null;
  }},
  full:{label:'Full pack', unit:'kWh', min:0, max:120, read:function(d){ return +d.nominalFullPackEnergy||0; }},
  volts:{label:'Voltage', unit:'V', min:280, max:420, read:function(d){ return +d.battVolts||0; }},
  amps:{label:'Current', unit:'A', min:-400, max:400, read:function(d){ return +d.battAmps||0; }},
  chargeV:{label:'Charge voltage', unit:'V', min:0, max:500, read:function(d){ return +d.chargeLineVoltage||0; }},
  chargeA:{label:'Charge current', unit:'A', min:0, max:500, read:function(d){ return +d.chargeLineCurrent||0; }},
  battAvg:{label:'Battery temp', unit:'°F', min:20, max:140, read:function(d){ return (((+d.minBattTemp||0)+(+d.maxBattTemp||0))/2)*9/5+32; }, given:tempTargets},
  speed:{label:'Speed', unit:'mph', min:0, max:120, read:function(d){ return (+d.UIspeed||0)*0.621371; }},
  humidity:{label:'Cabin humidity', unit:'%', min:0, max:100, read:function(d){ return +d.cabin_humidity||0; }},
  odometer:{label:'Odometer', unit:'mi', min:0, max:200000, read:function(d){ return odometerMiles(d)||0; }},
  tripStartOdo:{label:'Trip start', unit:'mi', min:0, max:200000, read:function(d){ return tripStartMiles(d)||0; }},
  tripEnergy:{label:'Trip energy', unit:'kWh', min:-20, max:100, read:function(){ return tripState.energyKwh||0; }},
  tripMiles:{label:'Trip distance', unit:'Miles', min:0, max:500, read:function(d){
    var miles=odometerMiles(d), start=tripStartMiles(d);
    if(miles==null || start==null) return 0;
    return miles-start;
  }},
  tripKwh:{label:'Trip energy', unit:'kWh', min:-20, max:100, read:function(){ return tripState.energyKwh||0; }},
  tripEff:{label:'Trip efficiency', unit:'Wh/mi', min:0, max:600, read:function(d){
    var miles=METRICS.tripMiles.read(d);
    if(!(miles>0.01)) return null;
    return tripState.energyKwh*1000/miles;
  }},
  buffer:{label:'Energy buffer', unit:'kWh', min:0, max:20, read:function(d){ return +d.energyBuffer||0; }},
  expected:{label:'Expected remaining', unit:'kWh', min:0, max:100, read:function(d){ return +d.expectedEnergyRemaining||0; }, given:function(d){
    var full=+d.nominalFullPackEnergy||0;
    return full>0?{min:0, max:full}:null;
  }},
  frontTemp:{label:'Front inverter', unit:'°F', min:20, max:200, read:function(d){ return (+d.frontInverterTemp||0)*9/5+32; }},
  rearTemp:{label:'Rear inverter', unit:'°F', min:20, max:200, read:function(d){ return (+d.rearInverterTemp||0)*9/5+32; }},
  torque:{label:'Rear torque', unit:'Nm', min:-400, max:400, read:function(d){ return +d.rearTorque||0; }},
  frontLimit:{label:'Front limit', unit:'kW', min:0, max:200, read:function(d){ return +d.frontPowerLimit||0; }},
  rearLimit:{label:'Rear limit', unit:'kW', min:0, max:250, read:function(d){ return +d.rearPowerLimit||0; }},
  batInlet:{label:'Battery inlet', unit:'°F', min:20, max:140, read:function(d){ return (+d.tempCoolandBatInlet||0)*9/5+32; }},
  ptInlet:{label:'Powertrain inlet', unit:'°F', min:20, max:160, read:function(d){ return (+d.tempCoolandBatPTlet||0)*9/5+32; }},
  coolTarget:{label:'Cool target', unit:'°F', min:20, max:140, read:function(d){ return (+d.batteryCoolTarget||0)*9/5+32; }},
  heatTarget:{label:'Heat target', unit:'°F', min:20, max:140, read:function(d){ return (+d.batteryHeatTarget||0)*9/5+32; }},
  battTempPct:{label:'Battery temp percent', unit:'%', min:0, max:100, read:function(d){ return +d.battTempPct||0; }},
  maxRegen:{label:'Regen limit', unit:'kW', min:0, max:200, read:function(d){ return +d.maxRegen||0; }},
  maxDischarge:{label:'Discharge limit', unit:'kW', min:0, max:300, read:function(d){ return +d.maxDischarge||0; }},
  calc:{label:'Calculation', unit:'', min:0, max:100, read:function(){ return 0; }}
};
var RANGE_SIGNALS=[
  {id:'speed', dbc:'DI_vehicleSpeed'},
  {id:'soc', dbc:'SOCave292'},
  {id:'remain', dbc:'BMS_nominalEnergyRemaining'},
  {id:'full', dbc:'BMS_nominalFullPackEnergy'},
  {id:'expected', dbc:'BMS_expectedEnergyRemaining'},
  {id:'buffer', dbc:'BMS_energyBuffer'},
  {id:'volts', dbc:'BattVoltage132'},
  {id:'amps', dbc:'SmoothBattCurrent132'},
  {id:'packKw', dbc:'Pack power'},
  {id:'maxRegen', dbc:'BMS_maxRegenPower'},
  {id:'maxDischarge', dbc:'BMS_maxDischargePower'},
  {id:'frontKw', dbc:'FrontPower2E5'},
  {id:'rearKw', dbc:'RearPower266'},
  {id:'frontLimit', dbc:'FrontPowerLimit2E5'},
  {id:'rearLimit', dbc:'RearPowerLimit266'},
  {id:'torque', dbc:'DIS_torqueActual'},
  {id:'frontTemp', dbc:'TempInverter376'},
  {id:'rearTemp', dbc:'RearTempInverter315'},
  {id:'minBatt', dbc:'BMSminPackTemperature'},
  {id:'maxBatt', dbc:'BMSmaxPackTemperature'},
  {id:'battAvg', dbc:'Battery pack average'},
  {id:'battTempPct', dbc:'Battery temp percent'},
  {id:'heatTarget', dbc:'BMSinletActiveHeatTarget312'},
  {id:'coolTarget', dbc:'BMSinletActiveCoolTarget312'},
  {id:'batFlow', dbc:'VCFRONT_coolantFlowBatActual'},
  {id:'ptFlow', dbc:'VCFRONT_coolantFlowPTActual'},
  {id:'batInlet', dbc:'VCFRONT_tempCoolantBatInlet'},
  {id:'ptInlet', dbc:'VCFRONT_tempCoolantPTInlet'},
  {id:'chargeKw', dbc:'ChargeLinePower264'},
  {id:'chargeV', dbc:'ChargeLineVoltage264'},
  {id:'chargeA', dbc:'ChargeLineCurrent264'},
  {id:'cabin', dbc:'VCRIGHT_hvacCabinTempEst'},
  {id:'humidity', dbc:'VCRIGHT_thsHumidity'},
  {id:'odometer', dbc:'DI_odometer'},
  {id:'tripStartOdo', dbc:'TripStartOdometer'},
  {id:'tripEnergy', dbc:'TripEnergyKwh'},
  {id:'efficiency', dbc:'Efficiency'},
  {id:'auxKw', dbc:'Aux power'}
];
function rangeSignalLabel(id){
  for(var i=0;i<RANGE_SIGNALS.length;i++) if(RANGE_SIGNALS[i].id===id) return RANGE_SIGNALS[i].dbc;
  var metric=METRICS[id];
  return metric ? metric.label : id;
}
function rangeSignalText(id){
  if(!id) return 'Fixed number';
  var metric=METRICS[id];
  return rangeSignalLabel(id)+(metric&&metric.unit?' · '+metric.unit:'');
}
function rangePickIds(kind){
  if(kind==='main') return {hidden:'tileSignal', search:'tileSignalSearch', host:'tileSignalPick', fields:''};
  if(kind==='secondary') return {hidden:'tileSecondary', search:'tileSecondarySearch', host:'tileSecondaryPick', fields:'tileSecondarySignalFields'};
  if(kind==='calcInsert') return {hidden:'', search:'tileCalcInsertSearch', host:'tileCalcInsertPick', fields:'tileCalcInsertFields'};
  if(kind==='min') return {hidden:'rangeMinSignal', search:'rangeMinSearch', host:'rangeMinPick', fields:'rangeMinSignalFields'};
  return {hidden:'rangeMaxSignal', search:'rangeMaxSearch', host:'rangeMaxPick', fields:'rangeMaxSignalFields'};
}
function renderRangeSignalPick(kind, query){
  var ids=rangePickIds(kind);
  var hidden=ids.hidden?document.getElementById(ids.hidden):null;
  var host=document.getElementById(ids.host);
  if(!host) return;
  var chosen=hidden?(hidden.value||''):'';
  var q=String(query||'').trim().toLowerCase();
  var html='';
  RANGE_SIGNALS.forEach(function(sig){
    var metric=METRICS[sig.id];
    if(!metric) return;
    var label=rangeSignalText(sig.id);
    var hay=(label+' '+metric.label+' '+(sig.dbc||'')).toLowerCase();
    if(q && hay.indexOf(q)<0) return;
    html+='<button type="button" data-range-pick="'+kind+'" data-signal="'+sig.id+'"'+(sig.id===chosen?' class="on"':'')+'>'+escapeHtml(label)+'</button>';
  });
  host.innerHTML=html||'<div class="sig-note">No matching signals</div>';
}
var sessionSeen={};
function noteSessionSeen(id, value){
  if(!id || value==null || !isFinite(value)) return;
  var seen=sessionSeen[id];
  if(!seen) sessionSeen[id]={min:value, max:value};
  else{
    if(value<seen.min) seen.min=value;
    if(value>seen.max) seen.max=value;
  }
}
function rangeModeOn(kind){
  var btn=document.querySelector((kind==='min'?'#rangeMinMode':'#rangeMaxMode')+' [data-mode].on');
  return btn?btn.getAttribute('data-mode'):'fixed';
}
function setRangeMode(kind, mode){
  if(mode!=='signal' && mode!=='seen') mode='fixed';
  var signal=mode==='signal';
  var ids=rangePickIds(kind);
  var fields=document.getElementById(ids.fields);
  var input=document.getElementById(kind==='min'?'rangeMin':'rangeMax');
  var modeHost=document.getElementById(kind==='min'?'rangeMinMode':'rangeMaxMode');
  if(fields) fields.hidden=!signal;
  if(input) input.readOnly=signal || mode==='seen';
  if(modeHost){
    var btns=modeHost.querySelectorAll('[data-range-mode]');
    for(var i=0;i<btns.length;i++) btns[i].classList.toggle('on', btns[i].getAttribute('data-mode')===mode);
  }
  if(!signal){
    var hidden=document.getElementById(ids.hidden);
    if(hidden) hidden.value='';
  }else{
    renderRangeSignalPick(kind, (document.getElementById(ids.search)||{}).value||'');
  }
}
function fillRangeSignalSelect(kind, chosen, seen){
  var ids=rangePickIds(kind);
  var hidden=document.getElementById(ids.hidden);
  var search=document.getElementById(ids.search);
  if(hidden) hidden.value=chosen||'';
  if(search) search.value='';
  if(kind==='main' || kind==='secondary' || kind==='calcInsert') renderRangeSignalPick(kind, '');
  else setRangeMode(kind, seen?'seen':(chosen?'signal':'fixed'));
}
function readRangeSignal(id, d, live){
  var metric=METRICS[id];
  if(!metric || !live || !d) return null;
  var value=metric.read(d);
  return isFinite(value)?value:null;
}
function whPerMi(d){
  var mph=(+d.UIspeed||0)*0.621371;
  if(!(mph>=1)) return null;
  return -(+d.battPower||0)/mph;
}
var tripState={startOdo:null, energyKwh:0, lastMs:0};
var tripBeforeTest=null;
try{
  var savedTrip=JSON.parse(localStorage.getItem('canserver-trip')||'null');
  if(savedTrip){
    if(savedTrip.startOdo!=null && isFinite(+savedTrip.startOdo)) tripState.startOdo=+savedTrip.startOdo;
    if(isFinite(+savedTrip.energyKwh)) tripState.energyKwh=+savedTrip.energyKwh;
  }
}catch(e){}
function saveTrip(){
  if(testOn) return;
  try{ localStorage.setItem('canserver-trip', JSON.stringify({startOdo:tripState.startOdo, energyKwh:tripState.energyKwh})); }catch(e){}
}
function odometerMiles(d){
  var miles=(+d.odometer||0)*0.621371;
  return isFinite(miles)?miles:null;
}
function tripStartMiles(d){
  if(tripState.startOdo!=null && isFinite(tripState.startOdo)) return tripState.startOdo;
  return odometerMiles(d);
}
function updateTrip(d, live){
  if(!live || !d){
    tripState.lastMs=0;
    return;
  }
  var now=Date.now();
  var miles=odometerMiles(d);
  if(tripState.startOdo==null && miles!=null && miles>0){
    tripState.startOdo=miles;
    saveTrip();
  }
  var powerW=(+d.battVolts||0)*(+d.battAmps||0);
  if(testOn) powerW=-powerW;
  if(tripState.lastMs){
    var hours=(now-tripState.lastMs)/3600000;
    if(hours>0 && hours<0.02 && isFinite(powerW)) tripState.energyKwh+=powerW/1000*hours;
  }
  tripState.lastMs=now;
  if(!testOn && now-(tripState.savedAt||0)>2000){
    tripState.savedAt=now;
    saveTrip();
  }
}
function resetTrip(d){
  var miles=d?odometerMiles(d):null;
  tripState.startOdo=(miles!=null && miles>0)?miles:null;
  tripState.energyKwh=0;
  tripState.lastMs=Date.now();
  saveTrip();
}
function tempTargets(d){
  if(d.batteryHeatTarget==null || d.batteryCoolTarget==null) return null;
  var lo=(+d.batteryHeatTarget)*9/5+32;
  var hi=(+d.batteryCoolTarget)*9/5+32;
  if(!(hi>lo)) return null;
  return {min:lo, max:hi};
}
var efficiencyPeak=0;
try{
  var savedPeak=+localStorage.getItem('canserver-efficiency-peak');
  if(isFinite(savedPeak) && savedPeak>0) efficiencyPeak=savedPeak;
}catch(e){}
var efficiencySeen=efficiencyPeak;
function noteEfficiency(value){
  if(!isFinite(value) || value<=0) return;
  if(value>efficiencySeen) efficiencySeen=value;
  if(!testOn && value>efficiencyPeak){
    efficiencyPeak=value;
    try{ localStorage.setItem('canserver-efficiency-peak', String(Math.round(efficiencyPeak))); }catch(e){}
  }
}
function isCalcSpec(value){
  if(!value || typeof value!=='object') return false;
  if(typeof value.eq==='string' && value.eq.trim()) return true;
  return !!(value.op && value.a && value.b);
}
function calcOperandId(opnd){
  if(!opnd) return '';
  if(typeof opnd==='string') return opnd;
  return opnd.signal||'';
}
function calcOpSymbol(op){
  if(op==='-') return '−';
  if(op==='*') return '×';
  if(op==='/') return '÷';
  return '+';
}
function readMetricValue(id, d, live){
  var metric=METRICS[id];
  if(!metric || !live || !d) return null;
  var value=id==='efficiency'?whPerMi(d):metric.read(d);
  return value!=null && isFinite(value)?value:null;
}
function calcOperandValue(opnd, d, live){
  if(opnd && opnd.n!=null && isFinite(+opnd.n)) return +opnd.n;
  return readMetricValue(calcOperandId(opnd), d, live);
}
function applyCalcOp(op, a, b){
  if(a==null || b==null || !isFinite(a) || !isFinite(b)) return null;
  if(op==='+') return a+b;
  if(op==='-') return a-b;
  if(op==='*') return a*b;
  if(op==='/') return b===0?null:a/b;
  return null;
}
function calcEqToken(id){
  var label=rangeSignalLabel(id);
  if(!label) return '';
  return /[^A-Za-z0-9_]/.test(label) ? '['+label+']' : label;
}
function calcSignalIdFromName(name){
  var key=String(name||'').trim().toLowerCase();
  if(!key) return '';
  for(var i=0;i<RANGE_SIGNALS.length;i++){
    if(String(RANGE_SIGNALS[i].dbc||'').toLowerCase()===key || String(RANGE_SIGNALS[i].id||'').toLowerCase()===key) return RANGE_SIGNALS[i].id;
  }
  return METRICS[name]?name:'';
}
function calcKnownNames(){
  var names=[];
  RANGE_SIGNALS.forEach(function(sig){
    if(sig.dbc) names.push({name:sig.dbc, id:sig.id});
    if(sig.id && sig.id!==sig.dbc) names.push({name:sig.id, id:sig.id});
  });
  names.sort(function(a,b){ return b.name.length-a.name.length; });
  return names;
}
function parseCalcEq(eq){
  var text=String(eq||'');
  var names=calcKnownNames();
  var tokens=[];
  var i=0;
  function fail(msg){ return {ok:false, error:msg||'Write a valid equation'}; }
  while(i<text.length){
    var ch=text.charAt(i);
    if(/\s/.test(ch)){ i++; continue; }
    if(ch==='['){
      var end=text.indexOf(']', i+1);
      if(end<0) return fail('Close the signal name with ]');
      var id=calcSignalIdFromName(text.slice(i+1, end));
      if(!id) return fail('Unknown signal '+text.slice(i+1, end));
      tokens.push({t:'s', id:id});
      i=end+1;
      continue;
    }
    if(/[0-9.]/.test(ch)){
      var num=text.slice(i).match(/^(?:\d+\.?\d*|\.\d+)/);
      if(!num) return fail('Write a valid number');
      tokens.push({t:'n', v:+num[0]});
      i+=num[0].length;
      continue;
    }
    if(ch==='+' || ch==='-' || ch==='*' || ch==='/' || ch==='(' || ch===')' || ch==='×' || ch==='÷' || ch==='−'){
      var op=ch==='×'?'*':(ch==='÷'?'/':(ch==='−'?'-':ch));
      tokens.push({t:op});
      i++;
      continue;
    }
    var matched=null;
    var rest=text.slice(i).toLowerCase();
    for(var n=0;n<names.length;n++){
      var name=names[n].name;
      if(rest.indexOf(name.toLowerCase())!==0) continue;
      var next=text.charAt(i+name.length);
      if(next && /[A-Za-z0-9_]/.test(next) && !/\s/.test(name)) continue;
      matched=names[n];
      break;
    }
    if(!matched) return fail('Unknown signal near '+text.slice(i, i+18));
    tokens.push({t:'s', id:matched.id});
    i+=matched.name.length;
  }
  if(!tokens.length) return fail('Write an equation');
  var p=0;
  function peek(){ return tokens[p]; }
  function take(){ return tokens[p++]; }
  function parseExpr(){
    var left=parseTerm();
    if(!left) return null;
    while(peek() && (peek().t==='+' || peek().t==='-')){
      var op=take().t;
      var right=parseTerm();
      if(!right) return null;
      left={t:'b', op:op, l:left, r:right};
    }
    return left;
  }
  function parseTerm(){
    var left=parseFactor();
    if(!left) return null;
    while(peek() && (peek().t==='*' || peek().t==='/')){
      var op=take().t;
      var right=parseFactor();
      if(!right) return null;
      left={t:'b', op:op, l:left, r:right};
    }
    return left;
  }
  function parseFactor(){
    var tok=peek();
    if(!tok) return null;
    if(tok.t==='+' || tok.t==='-'){
      take();
      var inner=parseFactor();
      return inner?{t:'u', op:tok.t, a:inner}:null;
    }
    if(tok.t==='('){
      take();
      var expr=parseExpr();
      if(!expr || !peek() || peek().t!==')') return null;
      take();
      return expr;
    }
    if(tok.t==='n' || tok.t==='s') return take();
    return null;
  }
  var ast=parseExpr();
  if(!ast || p!==tokens.length) return fail('Write a valid equation');
  return {ok:true, ast:ast};
}
function evalCalcAst(node, d, live){
  if(!node) return null;
  if(node.t==='n') return node.v;
  if(node.t==='s') return readMetricValue(node.id, d, live);
  if(node.t==='u'){
    var value=evalCalcAst(node.a, d, live);
    if(value==null || !isFinite(value)) return null;
    return node.op==='-'?-value:value;
  }
  return applyCalcOp(node.op, evalCalcAst(node.l, d, live), evalCalcAst(node.r, d, live));
}
function calcAstUnit(node){
  if(!node) return {unit:'', number:false};
  if(node.t==='n') return {unit:'', number:true};
  if(node.t==='s') return {unit:(METRICS[node.id]&&METRICS[node.id].unit)||'', number:false};
  if(node.t==='u') return calcAstUnit(node.a);
  var left=calcAstUnit(node.l), right=calcAstUnit(node.r);
  return {unit:combineCalcUnit(node.op, left.unit, right.unit, left.number, right.number), number:false};
}
function calcAstBounds(node){
  if(!node) return {min:0, max:1};
  if(node.t==='n') return {min:node.v, max:node.v};
  if(node.t==='s'){
    var metric=METRICS[node.id];
    return metric?{min:metric.min, max:metric.max}:{min:0, max:1};
  }
  if(node.t==='u'){
    var inner=calcAstBounds(node.a);
    if(node.op==='-') return {min:-inner.max, max:-inner.min};
    return inner;
  }
  return rangeFromOp(node.op, calcAstBounds(node.l), calcAstBounds(node.r));
}
function calcEqFromSpec(spec){
  if(!spec) return '';
  if(spec.eq) return spec.eq;
  function tok(opnd){
    if(opnd && opnd.n!=null && isFinite(+opnd.n)) return String(+opnd.n);
    var id=calcOperandId(opnd);
    return id?calcEqToken(id):'';
  }
  var text=tok(spec.a)+' '+(spec.op||'+')+' '+tok(spec.b);
  if(spec.c) text='('+text+') '+(spec.op2||'+')+' '+tok(spec.c);
  return text;
}
function evalCalc(spec, d, live){
  if(!isCalcSpec(spec)) return null;
  if(spec.eq){
    var parsed=parseCalcEq(spec.eq);
    return parsed.ok?evalCalcAst(parsed.ast, d, live):null;
  }
  var value=applyCalcOp(spec.op, calcOperandValue(spec.a, d, live), calcOperandValue(spec.b, d, live));
  if(spec.c) value=applyCalcOp(spec.op2||'+', value, calcOperandValue(spec.c, d, live));
  return value;
}
function calcOperandLabel(opnd){
  if(opnd && opnd.n!=null && isFinite(+opnd.n)) return String(+opnd.n);
  var id=calcOperandId(opnd);
  return id?rangeSignalLabel(id):'—';
}
function calcFormulaText(spec){
  if(!isCalcSpec(spec)) return '';
  if(spec.eq) return spec.eq;
  return calcEqFromSpec(spec);
}
function combineCalcUnit(op, ua, ub, aNumber, bNumber){
  if((op==='+' || op==='-') && ua && ua===ub) return ua;
  if((op==='+' || op==='-') && ua && bNumber) return ua;
  if((op==='+' || op==='-') && ub && aNumber) return ub;
  if(op==='*' && ((ua==='V' && ub==='A') || (ua==='A' && ub==='V'))) return 'W';
  if(op==='/' && ua && bNumber) return ua;
  if(op==='*' && ua && bNumber) return ua;
  if(op==='*' && ub && aNumber) return ub;
  return '';
}
function calcUnit(spec){
  if(!isCalcSpec(spec)) return '';
  if(spec.unit) return spec.unit;
  if(spec.eq){
    var parsed=parseCalcEq(spec.eq);
    return parsed.ok?calcAstUnit(parsed.ast).unit:'';
  }
  var aId=calcOperandId(spec.a), bId=calcOperandId(spec.b);
  var ua=aId && METRICS[aId] ? METRICS[aId].unit : '';
  var ub=bId && METRICS[bId] ? METRICS[bId].unit : '';
  var unit=combineCalcUnit(spec.op, ua, ub, !!(spec.a&&spec.a.n!=null), !!(spec.b&&spec.b.n!=null));
  if(!spec.c) return unit;
  var cId=calcOperandId(spec.c);
  var uc=cId && METRICS[cId] ? METRICS[cId].unit : '';
  return combineCalcUnit(spec.op2||'+', unit, uc, false, !!(spec.c&&spec.c.n!=null));
}
function formatCalcValue(value){
  if(value==null || !isFinite(value)) return '—';
  var abs=Math.abs(value);
  if(abs>=100) return n(value,0);
  if(abs>=10) return n(value,1);
  return n(value,2);
}
var CALC_SI={
  V:{base:'V', toBase:1},
  A:{base:'A', toBase:1},
  W:{base:'W', toBase:1},
  kW:{base:'W', toBase:1000},
  Wh:{base:'Wh', toBase:1},
  kWh:{base:'Wh', toBase:1000},
  Hz:{base:'Hz', toBase:1},
  'Ω':{base:'Ω', toBase:1}
};
function formatSiNumber(value){
  var abs=Math.abs(value);
  var digits=abs>=100?0:(abs>=10?1:2);
  var text=n(value, digits);
  if(text.indexOf('.')>=0) text=text.replace(/\.?0+$/,'');
  return text;
}
function formatCalcDisplay(value, unit){
  if(value==null || !isFinite(value)) return {text:'—', unit:unit||''};
  if(unit==='mi' || unit==='Miles') return {text:n(value,2), unit:unit};
  if(unit==='Wh/mi') return {text:n(value,0), unit:unit};
  var family=CALC_SI[unit];
  if(!family) return {text:formatCalcValue(value), unit:unit||''};
  var base=value*family.toBase;
  var abs=Math.abs(base);
  var scale=1, prefix='';
  if(abs>=1e6){ scale=1e6; prefix='M'; }
  else if(abs>=1000){ scale=1000; prefix='k'; }
  else if(abs>0 && abs<1){ scale=0.001; prefix='m'; }
  return {text:formatSiNumber(base/scale), unit:prefix+family.base};
}
function calcDisplay(spec, value){
  return formatCalcDisplay(value, calcUnit(spec));
}
function operandBounds(opnd){
  if(opnd && opnd.n!=null && isFinite(+opnd.n)) return {min:+opnd.n, max:+opnd.n};
  var metric=METRICS[calcOperandId(opnd)];
  if(!metric) return {min:0, max:1};
  return {min:metric.min, max:metric.max};
}
function rangeFromOp(op, A, B){
  var vals;
  if(op==='+') vals=[A.min+B.min, A.min+B.max, A.max+B.min, A.max+B.max];
  else if(op==='-') vals=[A.min-B.min, A.min-B.max, A.max-B.min, A.max-B.max];
  else if(op==='*') vals=[A.min*B.min, A.min*B.max, A.max*B.min, A.max*B.max];
  else {
    if(B.min<=0 && B.max>=0) return {min:-100, max:100};
    vals=[A.min/B.min, A.min/B.max, A.max/B.min, A.max/B.max];
  }
  var min=Math.min.apply(null, vals), max=Math.max.apply(null, vals);
  if(!(max>min)) max=min+1;
  return {min:min, max:max};
}
function calcDefaultRange(spec){
  if(!isCalcSpec(spec)) return {min:0, max:100};
  if(spec.eq){
    var parsed=parseCalcEq(spec.eq);
    return parsed.ok?calcAstBounds(parsed.ast):{min:0, max:100};
  }
  var range=rangeFromOp(spec.op, operandBounds(spec.a), operandBounds(spec.b));
  if(spec.c) range=rangeFromOp(spec.op2||'+', range, operandBounds(spec.c));
  return range;
}
function rangeFor(id, d, live, spec){
  var calc=String(id).indexOf('calc:')===0;
  var metric=calc?METRICS.calc:METRICS[id];
  if(!metric) return {min:0, max:1, source:'default'};
  var custom=customRanges[id]||null;
  var hasSignal=!!(custom && (custom.minSignal || custom.maxSignal));
  if(id==='efficiency' && !hasSignal && !(custom && isFinite(+custom.min) && isFinite(+custom.max) && +custom.max>+custom.min)){
    return {min:0, max:efficiencySeen>0?efficiencySeen:0, source:'seen'};
  }
  var min=metric.min, max=metric.max, source='default';
  if(calc){
    var fallback=calcDefaultRange(spec);
    min=fallback.min; max=fallback.max;
  }
  var given=live && d && metric.given ? metric.given(d) : null;
  if(given){ min=given.min; max=given.max; source='given'; }
  if(custom && isFinite(+custom.min) && isFinite(+custom.max) && +custom.max>+custom.min){
    min=+custom.min; max=+custom.max; source='custom';
  }
  if(custom && custom.minSignal){
    var minLive=readRangeSignal(custom.minSignal, d, live);
    if(minLive!=null){
      min=(id==='packKw' && minLive>0) ? -minLive : minLive;
      source='signal';
    }
  }
  if(custom && custom.maxSignal){
    var maxLive=readRangeSignal(custom.maxSignal, d, live);
    if(maxLive!=null){
      max=maxLive;
      source='signal';
    }
  }
  var seen=sessionSeen[id];
  if(custom && custom.minSeen && seen){
    min=seen.min;
    source='seen';
  }
  if(custom && custom.maxSeen && seen){
    max=seen.max;
    source='seen';
  }
  if(!(max>min)){
    if(given){ min=given.min; max=given.max; source='given'; }
    else if(calc){ var reset=calcDefaultRange(spec); min=reset.min; max=reset.max; source='default'; }
    else { min=metric.min; max=metric.max; source='default'; }
  }
  return {min:min, max:max, source:source, minSignal:custom&&custom.minSignal||'', maxSignal:custom&&custom.maxSignal||'', minSeen:!!(custom&&custom.minSeen), maxSeen:!!(custom&&custom.maxSeen)};
}
function saveRanges(){
  try{ localStorage.setItem('canserver-ranges', JSON.stringify(customRanges)); }catch(e){}
}
function paintFills(d, live){
  if(typeof applyTileInfo==='function') applyTileInfo();
  if(typeof applyTileSecondary==='function') applyTileSecondary(d, live);
  var nodes=document.querySelectorAll('[data-metric]');
  for(var n=0;n<nodes.length;n++){
    var host=nodes[n];
    var id=host.getAttribute('data-metric');
    var spec=id==='calc' && typeof activeTileSpec==='function' ? activeTileSpec(host) : null;
    var metric=METRICS[id];
    var fill=host.querySelector(':scope > .fill');
    if(!fill){
      fill=document.createElement('i');
      fill.className='fill';
      host.insertBefore(fill, host.firstChild);
    }
    if(!metric || !live || !d || (id==='calc' && !isCalcSpec(spec)) || host.classList.contains('tile-info')){
      fill.style.height='0';
      fill.classList.remove('up', 'down');
      host.classList.remove('low', 'wet');
      continue;
    }
    var rangeId=id==='calc'?calcRangeId(host):id;
    var value=id==='calc'?evalCalc(spec, d, live):metric.read(d);
    if(value==null || !isFinite(value)){
      fill.style.height='0';
      fill.classList.remove('up', 'down');
      host.classList.remove('low', 'wet');
      continue;
    }
    noteSessionSeen(rangeId, value);
    var range=rangeFor(rangeId, d, live, spec);
    if(host.classList.contains('pack-power') && id==='packKw'){
      var meter=host.querySelector(':scope > .meter');
      if(!meter){
        meter=document.createElement('b');
        meter.className='meter';
        host.insertBefore(meter, fill);
      }
      var zero=host.querySelector(':scope > .zero');
      if(!zero){
        zero=document.createElement('b');
        zero.className='zero';
        host.insertBefore(zero, fill.nextSibling);
      }
      var discharge=Math.max(0, -value);
      var regen=Math.max(0, value);
      var dischargeMax=range.max>0?range.max:0;
      var regenMax=range.min<0?-range.min:0;
      fill.classList.toggle('up', discharge>0);
      fill.classList.toggle('down', regen>0 && discharge<=0);
      var pct=0;
      if(discharge>0) pct=dischargeMax?clamp(discharge/dischargeMax*50, 0, 50):0;
      else if(regen>0) pct=regenMax?clamp(regen/regenMax*50, 0, 50):0;
      host.classList.remove('low', 'wet');
      fill.style.height=pct+'%';
      continue;
    }
    var pct;
    if(metric.signed){
      var limit=Math.max(Math.abs(range.min), Math.abs(range.max));
      pct=limit?clamp(Math.abs(value)/limit*100, 0, 100):0;
    }else{
      pct=range.max===range.min?0:clamp((value-range.min)/(range.max-range.min)*100, 0, 100);
    }
    host.classList.toggle('low', (id==='soc' || id==='remain') && pct<=15);
    host.classList.toggle('wet', pct>0);
    fill.style.height=pct+'%';
  }
  if(document.getElementById('rangePop').classList.contains('on')) previewRangeSignals();
}
var editingMetric='';
var TILE_INFO={
  efficiency:{label:'Efficiency', unit:'Wh/mi', note:'Wh/mi is pack power divided by speed. Positive means consumption.', signals:[
    {id:'0x257', name:'DI_vehicleSpeed', detail:'12|12, 0.08 kph, offset -40'},
    {id:'0x132', name:'BattVoltage132', detail:'0|16, 0.01 V'},
    {id:'0x132', name:'SmoothBattCurrent132', detail:'16|16 signed, -0.1 A'}
  ]},
  soc:{label:'Battery', unit:'%', note:'The Drive battery tile also shows remaining and full-pack energy.', signals:[
    {id:'0x292', name:'SOCave292', detail:'30|10, 0.1 %'},
    {id:'0x352', name:'BMS_nominalEnergyRemaining', detail:'mux 0, 32|16, 0.02 kWh'},
    {id:'0x352', name:'BMS_nominalFullPackEnergy', detail:'mux 0, 16|16, 0.02 kWh'}
  ]},
  packKw:{label:'Pack', unit:'kW', note:'Pack power is BattVoltage132 times SmoothBattCurrent132. Zero sits in the middle. The top is the discharge limit and the bottom is the regen limit. Discharge fills upward and regen fills downward.', signals:[
    {id:'0x132', name:'BattVoltage132', detail:'0|16, 0.01 V'},
    {id:'0x132', name:'SmoothBattCurrent132', detail:'16|16 signed, -0.1 A'},
    {id:'0x252', name:'BMS_maxRegenPower', detail:'0|16, 0.01 kW'},
    {id:'0x252', name:'BMS_maxDischargePower', detail:'16|16, 0.01 kW'}
  ]},
  frontKw:{label:'Front Motor', unit:'kW', signals:[
    {id:'0x2E5', name:'FrontPower2E5', detail:'0|11 signed, 0.5 kW'},
    {id:'0x376', name:'TempInverter376', detail:'8|8, 1 C, offset -40'},
    {id:'0x2E5', name:'FrontPowerLimit2E5', detail:'48|9, 1 kW'}
  ]},
  rearKw:{label:'Rear Motor', unit:'kW', note:'The Drive rear tile also shows rear torque.', signals:[
    {id:'0x266', name:'RearPower266', detail:'0|11 signed, 0.5 kW'},
    {id:'0x315', name:'RearTempInverter315', detail:'8|8, 1 C, offset -40'},
    {id:'0x266', name:'RearPowerLimit266', detail:'48|9, 1 kW'},
    {id:'0x1D8', name:'DIS_torqueActual', detail:'24|13 signed, 2 Nm'}
  ]},
  battAvg:{label:'Battery temp', unit:'°F', note:'The tile value and fill use the average of min and max. The fill range uses the heat and cool targets.', signals:[
    {id:'0x312', name:'BMSmaxPackTemperature', detail:'53|9, 0.25 C, offset -25'},
    {id:'0x312', name:'BMSminPackTemperature', detail:'44|9, 0.25 C, offset -25'},
    {id:'0x312', name:'BMSinletActiveHeatTarget312', detail:'35|9, 0.25 C, offset -25'},
    {id:'0x312', name:'BMSinletActiveCoolTarget312', detail:'17|9, 0.25 C, offset -25'}
  ]},
  batFlow:{label:'Battery coolant flow', unit:'LPM', signals:[
    {id:'0x241', name:'VCFRONT_coolantFlowBatActual', detail:'0|9, 0.1 LPM'},
    {id:'0x321', name:'VCFRONT_tempCoolantBatInlet', detail:'0|10, 0.125 C, offset -40'}
  ]},
  ptFlow:{label:'Powertrain coolant flow', unit:'LPM', signals:[
    {id:'0x241', name:'VCFRONT_coolantFlowPTActual', detail:'22|9, 0.1 LPM'},
    {id:'0x321', name:'VCFRONT_tempCoolantPTInlet', detail:'10|11, 0.125 C, offset -40'}
  ]},
  remain:{label:'Remaining', unit:'kWh', signals:[
    {id:'0x352', name:'BMS_nominalEnergyRemaining', detail:'mux 0, 32|16, 0.02 kWh'},
    {id:'0x352', name:'BMS_nominalFullPackEnergy', detail:'mux 0, 16|16, 0.02 kWh'}
  ]},
  full:{label:'Full pack', unit:'kWh', signals:[
    {id:'0x352', name:'BMS_nominalFullPackEnergy', detail:'mux 0, 16|16, 0.02 kWh'}
  ]},
  volts:{label:'Voltage', unit:'V', signals:[
    {id:'0x132', name:'BattVoltage132', detail:'0|16, 0.01 V'}
  ]},
  amps:{label:'Current', unit:'A', signals:[
    {id:'0x132', name:'SmoothBattCurrent132', detail:'16|16 signed, -0.1 A'}
  ]},
  minBatt:{label:'Battery min', unit:'°F', signals:[
    {id:'0x312', name:'BMSminPackTemperature', detail:'44|9, 0.25 C, offset -25'},
    {id:'0x312', name:'BMSinletActiveHeatTarget312', detail:'35|9, 0.25 C, offset -25'},
    {id:'0x312', name:'BMSinletActiveCoolTarget312', detail:'17|9, 0.25 C, offset -25'}
  ]},
  maxBatt:{label:'Battery max', unit:'°F', signals:[
    {id:'0x312', name:'BMSmaxPackTemperature', detail:'53|9, 0.25 C, offset -25'},
    {id:'0x312', name:'BMSinletActiveHeatTarget312', detail:'35|9, 0.25 C, offset -25'},
    {id:'0x312', name:'BMSinletActiveCoolTarget312', detail:'17|9, 0.25 C, offset -25'}
  ]},
  chargeKw:{label:'Charge line', unit:'kW', note:'The charge tile also shows pack power from battery voltage and current.', signals:[
    {id:'0x264', name:'ChargeLinePower264', detail:'24|8, 0.1 kW'},
    {id:'0x132', name:'BattVoltage132', detail:'0|16, 0.01 V'},
    {id:'0x132', name:'SmoothBattCurrent132', detail:'16|16 signed, -0.1 A'}
  ]},
  chargeV:{label:'Charge voltage', unit:'V', signals:[
    {id:'0x264', name:'ChargeLineVoltage264', detail:'0|14, 0.0333 V'}
  ]},
  chargeA:{label:'Charge current', unit:'A', signals:[
    {id:'0x264', name:'ChargeLineCurrent264', detail:'14|9, 0.1 A'}
  ]},
  tripMiles:{label:'Trip distance', unit:'Miles', note:'Miles this trip are DI_odometer minus the odometer saved at the last reset.', signals:[
    {id:'0x3B6', name:'DI_odometer', detail:'0|32, 0.001 km'},
    {id:'trip', name:'TripStartOdometer', detail:'odometer miles saved by Reset trip'}
  ]},
  tripKwh:{label:'Energy', unit:'kWh', note:'Energy this trip integrates BattVoltage132 times SmoothBattCurrent132, the same way the OLED trip page did.', signals:[
    {id:'0x132', name:'BattVoltage132', detail:'0|16, 0.01 V'},
    {id:'0x132', name:'SmoothBattCurrent132', detail:'16|16 signed, -0.1 A'},
    {id:'trip', name:'TripEnergyKwh', detail:'kWh added from pack power since Reset trip'}
  ]},
  tripEff:{label:'Efficiency', unit:'Wh/mi', note:'Average Wh/mi this trip is trip energy divided by trip miles.', signals:[
    {id:'trip', name:'TripEnergyKwh', detail:'kWh added from pack power since Reset trip'},
    {id:'0x3B6', name:'DI_odometer', detail:'0|32, 0.001 km'},
    {id:'trip', name:'TripStartOdometer', detail:'odometer miles saved by Reset trip'}
  ]},
  odometer:{label:'Odometer', unit:'mi', signals:[
    {id:'0x3B6', name:'DI_odometer', detail:'0|32, 0.001 km'}
  ]}
};
function tileCanRange(id){
  return !!METRICS[id];
}
function rangeHintText(id, range){
  if(range.source==='seen' && (range.minSeen || range.maxSeen)){
    var seenBits=[];
    if(range.minSeen) seenBits.push('minimum is the lowest value seen this session');
    if(range.maxSeen) seenBits.push('maximum is the highest value seen this session');
    return 'Fill '+seenBits.join(', and ')+'.';
  }
  if(range.source==='seen') return 'Fill runs from 0 to the highest Wh/mi this tile has seen.';
  if(range.source==='signal'){
    var bits=[];
    if(range.minSignal) bits.push('minimum follows '+rangeSignalLabel(range.minSignal));
    if(range.maxSignal) bits.push('maximum follows '+rangeSignalLabel(range.maxSignal));
    return 'Fill '+bits.join(' and ')+'.';
  }
  if(id==='packKw'&&range.source==='given') return 'Zero is the middle. Minimum is the regen limit and maximum is the discharge limit.';
  if(range.source==='given') return 'Using the limit from the car. Save to keep your own range.';
  if(range.source==='custom') return 'Using your saved range.';
  return 'Using the default range. Choose a DBC signal to follow a live minimum or maximum.';
}
function renderSignals(id){
  var info=TILE_INFO[id]||{};
  var list=document.getElementById('signalList');
  var note=document.getElementById('signalNote');
  var rows=info.signals||[];
  list.innerHTML=rows.map(function(sig){
    return '<div class="sig-row"><div class="sig-name">'+sig.name+'</div><div class="sig-meta">'+sig.id+' · '+sig.detail+'</div></div>';
  }).join('');
  note.textContent=info.note||'';
  note.style.display=info.note?'block':'none';
}
var tileNames={};
try{ tileNames=JSON.parse(localStorage.getItem('canserver-tile-names')||'{}')||{}; }catch(e){ tileNames={}; }
var tileSignals={};
try{ tileSignals=JSON.parse(localStorage.getItem('canserver-tile-signals')||'{}')||{}; }catch(e){ tileSignals={}; }
var tileInfo={};
try{ tileInfo=JSON.parse(localStorage.getItem('canserver-tile-info')||'{}')||{}; }catch(e){ tileInfo={}; }
var tileSecondary={};
try{ tileSecondary=JSON.parse(localStorage.getItem('canserver-tile-secondary')||'{}')||{}; }catch(e){ tileSecondary={}; }
var NATIVE_SECONDARY={batFlow:'batInlet', ptFlow:'ptInlet', front:'frontTemp', rear:'rearTemp', charge:'packKw'};
var editingTile=null;
var rangeEditBaseline=null;
function seedTripTiles(){
  var specs={
    'trip:tripMiles':{eq:'DI_odometer - TripStartOdometer', unit:'Miles'},
    'trip:tripKwh':{eq:'TripEnergyKwh', unit:'kWh'},
    'trip:tripEff':{eq:'(TripEnergyKwh * 1000) / (DI_odometer - TripStartOdometer)', unit:'Wh/mi'}
  };
  var signalsChanged=false, infoChanged=false;
  Object.keys(specs).forEach(function(key){
    if(!tileSignals[key]){ tileSignals[key]=specs[key]; signalsChanged=true; }
    if(!Object.prototype.hasOwnProperty.call(tileInfo, key)){ tileInfo[key]=true; infoChanged=true; }
  });
  var tripMilesSpec=tileSignals['trip:tripMiles'];
  if(tripMilesSpec && tripMilesSpec.eq==='DI_odometer - TripStartOdometer' && tripMilesSpec.unit==='mi'){
    tripMilesSpec.unit='Miles';
    signalsChanged=true;
  }
  if(!Object.prototype.hasOwnProperty.call(tileInfo, 'trip:odometer')){ tileInfo['trip:odometer']=true; infoChanged=true; }
  if(signalsChanged) saveTileSignals();
  if(infoChanged) saveTileInfo();
}
function saveTileSignals(){
  try{ localStorage.setItem('canserver-tile-signals', JSON.stringify(tileSignals)); }catch(e){}
}
function saveTileInfo(){
  try{ localStorage.setItem('canserver-tile-info', JSON.stringify(tileInfo)); }catch(e){}
}
function saveTileSecondary(){
  try{ localStorage.setItem('canserver-tile-secondary', JSON.stringify(tileSecondary)); }catch(e){}
}
function tileSecondaryKey(widget){
  return widget ? tilePage(widget)+':'+widget.getAttribute('data-widget') : '';
}
function nativeSecondaryId(widget){
  if(!widget) return '';
  var native=widget.getAttribute('data-native')||widget.getAttribute('data-widget')||'';
  return NATIVE_SECONDARY[native]||'';
}
function activeSecondaryId(widget){
  var key=tileSecondaryKey(widget);
  if(key && Object.prototype.hasOwnProperty.call(tileSecondary, key)) return tileSecondary[key]||'';
  return nativeSecondaryId(widget);
}
function secondaryText(id, d, live){
  var metric=METRICS[id];
  if(!metric) return '—';
  var unit=metric.unit||'';
  var suffix=unit?(unit==='°F'||unit==='%'?unit:' '+unit):'';
  if(!live || !d) return '—'+suffix;
  var value=id==='efficiency'?whPerMi(d):metric.read(d);
  if(value==null || !isFinite(value)) return '—'+suffix;
  return formatMetricValue(id, value)+suffix;
}
function applyTileSecondary(d, live){
  document.querySelectorAll('[data-widget]').forEach(function(widget){
    var id=activeSecondaryId(widget);
    var nativeId=nativeSecondaryId(widget);
    var motorTemp=widget.querySelector(':scope > .num.temp');
    var useMotorTemp=!!(motorTemp && id && id===nativeId && (id==='frontTemp' || id==='rearTemp'));
    var extras=widget.querySelectorAll(':scope > .subline:not(.tile-secondary), :scope > .charge-pack, :scope > .temp-edge');
    for(var i=0;i<extras.length;i++) extras[i].hidden=!!id && !widget.classList.contains('pack-power') && !widget.classList.contains('batt-temp') && widget.getAttribute('data-widget')!=='soc';
    if(motorTemp) motorTemp.hidden=!useMotorTemp;
    var sub=widget.querySelector(':scope > .subline.tile-secondary');
    if(!id || useMotorTemp){
      if(sub) sub.hidden=true;
      return;
    }
    if(!sub){
      sub=document.createElement('div');
      sub.className='subline tile-secondary';
      widget.appendChild(sub);
    }
    sub.hidden=false;
    sub.textContent=secondaryText(id, d, live);
  });
}
function setTileSecondaryMode(mode){
  var signal=mode==='signal';
  var host=document.getElementById('tileSecondaryMode');
  if(host){
    var btns=host.querySelectorAll('[data-tile-secondary-mode]');
    for(var i=0;i<btns.length;i++) btns[i].classList.toggle('on', btns[i].getAttribute('data-tile-secondary-mode')===(signal?'signal':'none'));
  }
  var fields=document.getElementById('tileSecondarySignalFields');
  if(fields) fields.hidden=!signal;
  if(signal) renderRangeSignalPick('secondary', (document.getElementById('tileSecondarySearch')||{}).value||'');
}
function fillTileSecondary(widget){
  var id=activeSecondaryId(widget);
  var hidden=document.getElementById('tileSecondary');
  var search=document.getElementById('tileSecondarySearch');
  if(hidden) hidden.value=id||'';
  if(search) search.value='';
  setTileSecondaryMode(id?'signal':'none');
}
function saveTileSecondaryChoice(){
  if(!editingTile) return;
  var widget=tileEl(editingTile.page, editingTile.id);
  if(!widget) return;
  var key=tileSecondaryKey(widget);
  var none=document.querySelector('#tileSecondaryMode [data-tile-secondary-mode="none"].on');
  var chosen=none?'':(document.getElementById('tileSecondary').value||'');
  if(!none && (!chosen || !METRICS[chosen])){ alert('Choose a secondary signal'); return false; }
  if(chosen && !METRICS[chosen]) chosen='';
  if(chosen===nativeSecondaryId(widget)) delete tileSecondary[key];
  else tileSecondary[key]=chosen;
  saveTileSecondary();
  applyTileSecondary(lastDash, lastLive);
  return true;
}
function tileInfoKey(host){
  if(!host) return '';
  var widget=host.closest('[data-widget]')||host;
  return tileSignalKey(tilePage(widget), widget.getAttribute('data-widget'), host);
}
function hostIsInfo(host){
  var key=tileInfoKey(host);
  return !!(key && tileInfo[key]);
}
function applyTileInfo(){
  document.querySelectorAll('[data-widget]').forEach(function(widget){
    var hosts=[widget].concat([].slice.call(widget.querySelectorAll('.half[data-metric], .half[data-native-metric]')));
    hosts.forEach(function(host){
      if(!host.getAttribute('data-metric') && host===widget) return;
      host.classList.toggle('tile-info', hostIsInfo(host));
    });
  });
}
function setTileStyleMode(mode){
  var info=mode==='info';
  var host=document.getElementById('tileStyleMode');
  if(host){
    var btns=host.querySelectorAll('[data-tile-style]');
    for(var i=0;i<btns.length;i++) btns[i].classList.toggle('on', btns[i].getAttribute('data-tile-style')===(info?'info':'fill'));
  }
  var fields=document.getElementById('rangeFields');
  if(fields) fields.hidden=info || !tileCanRange(editingMetric);
}
function saveTileStyle(){
  if(!editingTile) return;
  var host=editingTile.host||tileEl(editingTile.page, editingTile.id);
  var key=tileInfoKey(host);
  if(!key) return;
  if(document.querySelector('#tileStyleMode [data-tile-style="info"].on')) tileInfo[key]=true;
  else delete tileInfo[key];
  saveTileInfo();
  applyTileInfo();
}
function stampNativeMetric(node){
  if(!node) return;
  if(!node.getAttribute('data-native-metric') && node.getAttribute('data-metric')){
    node.setAttribute('data-native-metric', node.getAttribute('data-metric'));
  }
  var halves=node.querySelectorAll('[data-metric]');
  for(var i=0;i<halves.length;i++){
    if(halves[i]!==node) stampNativeMetric(halves[i]);
  }
}
function tileSignalKey(page, widgetId, host){
  var native=host && host.getAttribute('data-native-metric');
  var widgetNative=host && host.closest('[data-widget]') && host.closest('[data-widget]').getAttribute('data-native-metric');
  if(host && host!==host.closest('[data-widget]') && native && native!==widgetNative) return page+':'+widgetId+':'+native;
  return page+':'+widgetId;
}
function activeTileSpec(host){
  if(!host) return '';
  var widget=host.closest('[data-widget]')||host;
  var page=tilePage(widget);
  var key=tileSignalKey(page, widget.getAttribute('data-widget'), host);
  return tileSignals[key] || host.getAttribute('data-native-metric') || host.getAttribute('data-metric') || '';
}
function activeTileMetric(host){
  var spec=activeTileSpec(host);
  return isCalcSpec(spec)?'calc':spec;
}
function calcRangeId(host){
  if(!host) return 'calc';
  var widget=host.closest('[data-widget]')||host;
  return 'calc:'+tileSignalKey(tilePage(widget), widget.getAttribute('data-widget'), host);
}
function editingRangeId(){
  if(editingMetric==='calc' && editingTile) return calcRangeId(editingTile.host||tileEl(editingTile.page, editingTile.id));
  return editingMetric;
}
function paintHostValue(host, text, unit){
  if(!host) return;
  var num=host.querySelector(':scope > .hero .num') || host.querySelector(':scope > .num:not(.temp)');
  if(!num && host.classList.contains('half')) num=host.querySelector('.num');
  if(!num) return;
  var valueEl=num.querySelector('span:not(.u)');
  var unitEl=num.querySelector('.u');
  if(valueEl) valueEl.textContent=text;
  else if(unit) num.textContent=text+(unit==='°F'||unit==='%'?unit:' '+unit);
  else num.textContent=text;
  if(unitEl) unitEl.textContent=unit||'';
  else if(unit && valueEl){
    unitEl=document.createElement('span');
    unitEl.className='u';
    unitEl.textContent=unit;
    num.appendChild(unitEl);
  }
}
function applyTileSignals(d, live){
  document.querySelectorAll('[data-widget]').forEach(function(widget){
    stampNativeMetric(widget);
    var hosts=[widget].concat([].slice.call(widget.querySelectorAll('.half[data-metric], .half[data-native-metric]')));
    hosts.forEach(function(host){
      var native=host.getAttribute('data-native-metric')||host.getAttribute('data-metric');
      if(!native && host===widget) return;
      var spec=activeTileSpec(host);
      var metricId=isCalcSpec(spec)?'calc':spec;
      var metric=METRICS[metricId];
      if(!metric) return;
      if(host.getAttribute('data-metric')) host.setAttribute('data-metric', metricId);
      host.classList.toggle('signal-overridden', metricId!==native);
      if(metricId===native){
        var nativeUnit=host.querySelector(':scope > .hero .num .u') || host.querySelector(':scope > .num:not(.temp) .u');
        if(nativeUnit) nativeUnit.textContent=metric.unit||'';
        return;
      }
      var value=null;
      if(live && d){
        value=isCalcSpec(spec)?evalCalc(spec, d, live):metric.read(d);
        if(metricId==='efficiency') value=whPerMi(d);
      }
      var shown=isCalcSpec(spec)?calcDisplay(spec, value):null;
      var text=(live && d && value!=null && isFinite(value))?(isCalcSpec(spec)?shown.text:formatMetricValue(metricId, value)):'—';
      paintHostValue(host, text, isCalcSpec(spec)?shown.unit:(metric.unit||''));
    });
  });
}
function tilePage(widget){
  var pane=widget && widget.closest('.pane');
  return pane ? pane.id.replace('pane-','') : currentTab();
}
function tileNameEl(widget){
  if(!widget) return null;
  var named=widget.querySelector(':scope > .tile-name');
  if(named) return named;
  var lbl=widget.querySelector(':scope > .lbl');
  if(lbl){ lbl.classList.add('tile-name'); return lbl; }
  return null;
}
function defaultTileName(widget){
  var el=tileNameEl(widget);
  if(el){
    if(!el.getAttribute('data-default-name')) el.setAttribute('data-default-name', el.textContent);
    return el.getAttribute('data-default-name');
  }
  return widget.getAttribute('data-widget')||'Tile';
}
function applyTileNames(){
  document.querySelectorAll('[data-widget]').forEach(function(widget){
    var page=tilePage(widget), id=widget.getAttribute('data-widget');
    var custom=tileNames[page+':'+id];
    var el=tileNameEl(widget);
    if(!el && custom){
      el=document.createElement('div');
      el.className='lbl tile-name';
      widget.insertBefore(el, widget.firstChild);
      widget.classList.add('named');
    }
    if(!el) return;
    if(!el.getAttribute('data-default-name')) el.setAttribute('data-default-name', el.textContent);
    el.textContent=custom || el.getAttribute('data-default-name');
  });
}
function saveTileName(name){
  if(!editingTile) return;
  var key=editingTile.page+':'+editingTile.id;
  var widget=tileEl(editingTile.page, editingTile.id);
  var fallback=widget ? defaultTileName(widget) : '';
  name=(name||'').trim();
  if(!name || name===fallback) delete tileNames[key];
  else tileNames[key]=name;
  try{ localStorage.setItem('canserver-tile-names', JSON.stringify(tileNames)); }catch(e){}
  applyTileNames();
}
function setTileSignalMode(mode){
  var calc=mode==='calc';
  var host=document.getElementById('tileSignalMode');
  if(host){
    var btns=host.querySelectorAll('[data-tile-signal-mode]');
    for(var i=0;i<btns.length;i++) btns[i].classList.toggle('on', btns[i].getAttribute('data-tile-signal-mode')===(calc?'calc':'signal'));
  }
  var signalFields=document.getElementById('tileSignalSignalFields');
  var calcFields=document.getElementById('tileCalcFields');
  if(signalFields) signalFields.hidden=calc;
  if(calcFields) calcFields.hidden=!calc;
  if(calc) sizeCalcEq();
  if(!calc){
    setCalcInsert(false);
    hideCalcSuggest();
  }
}
function setCalcInsert(on){
  var fields=document.getElementById('tileCalcInsertFields');
  var btn=document.getElementById('tileCalcInsert');
  if(fields) fields.hidden=!on;
  if(btn) btn.textContent=on?'Hide signals':'Insert signal';
  if(on){
    var search=document.getElementById('tileCalcInsertSearch');
    if(search) search.value='';
    renderRangeSignalPick('calcInsert', '');
  }
}
function insertCalcSignal(id){
  var input=document.getElementById('tileCalcEq');
  if(!input || !id) return;
  var token=calcEqToken(id);
  var start=input.selectionStart==null?input.value.length:input.selectionStart;
  var end=input.selectionEnd==null?start:input.selectionEnd;
  var before=input.value.slice(0, start);
  var after=input.value.slice(end);
  var padBefore=before && !/\s$/.test(before) && !/[(\[]$/.test(before) ? ' ' : '';
  var padAfter=after && !/^\s/.test(after) && !/^[)+\-*/×÷−]/.test(after) ? ' ' : '';
  input.value=before+padBefore+token+padAfter+after;
  var pos=(before+padBefore+token+padAfter).length;
  input.focus();
  if(input.setSelectionRange) input.setSelectionRange(pos, pos);
  setCalcInsert(false);
  hideCalcSuggest();
  updateCalcFormula();
}
var calcSuggestIndex=0;
function sizeCalcEq(){
  var input=document.getElementById('tileCalcEq');
  if(!input) return;
  input.style.height='auto';
  var floor=window.matchMedia('(max-width:820px)').matches?168:132;
  var cap=Math.max(floor, Math.round(window.innerHeight*0.34));
  input.style.height=Math.min(Math.max(input.scrollHeight, floor), cap)+'px';
}
function hideCalcSuggest(){
  var host=document.getElementById('tileCalcSuggest');
  if(host){
    host.hidden=true;
    host.innerHTML='';
  }
  calcSuggestIndex=0;
}
function calcSuggestSpan(input){
  if(!input) return null;
  var value=input.value||'';
  var pos=input.selectionStart==null?value.length:input.selectionStart;
  var open=value.lastIndexOf('[', pos-1);
  var close=value.lastIndexOf(']', pos-1);
  if(open>close){
    return {start:open, end:pos, query:value.slice(open+1, pos)};
  }
  var start=pos;
  while(start>0 && /[A-Za-z0-9_ ]/.test(value.charAt(start-1))) start--;
  while(start<pos && value.charAt(start)===' ') start++;
  var query=value.slice(start, pos);
  if(!query || !/[A-Za-z_]/.test(query) || /^[0-9.]+$/.test(query)) return null;
  return {start:start, end:pos, query:query};
}
function calcSuggestMatches(query){
  var q=String(query||'').trim().toLowerCase();
  if(!q) return [];
  var prefix=[], rest=[];
  RANGE_SIGNALS.forEach(function(sig){
    var metric=METRICS[sig.id];
    if(!metric) return;
    var dbc=String(sig.dbc||'').toLowerCase();
    var id=String(sig.id||'').toLowerCase();
    var hay=(rangeSignalText(sig.id)+' '+metric.label+' '+dbc).toLowerCase();
    if(dbc===q || id===q) return;
    if(dbc.indexOf(q)===0 || id.indexOf(q)===0) prefix.push(sig.id);
    else if(hay.indexOf(q)>=0) rest.push(sig.id);
  });
  return prefix.concat(rest);
}
function renderCalcSuggest(){
  var input=document.getElementById('tileCalcEq');
  var host=document.getElementById('tileCalcSuggest');
  if(!input || !host) return;
  var span=calcSuggestSpan(input);
  var matches=span?calcSuggestMatches(span.query):[];
  if(!matches.length){
    hideCalcSuggest();
    return;
  }
  if(calcSuggestIndex>=matches.length) calcSuggestIndex=0;
  var html='';
  matches.forEach(function(id, i){
    html+='<button type="button" data-calc-suggest="'+id+'"'+(i===calcSuggestIndex?' class="on"':'')+'>'+escapeHtml(rangeSignalText(id))+'</button>';
  });
  host.innerHTML=html;
  host.hidden=false;
  var on=host.querySelector('button.on');
  if(on && on.scrollIntoView) on.scrollIntoView({block:'nearest'});
}
function moveCalcSuggest(step){
  var host=document.getElementById('tileCalcSuggest');
  if(!host || host.hidden) return false;
  var btns=host.querySelectorAll('[data-calc-suggest]');
  if(!btns.length) return false;
  calcSuggestIndex=(calcSuggestIndex+step+btns.length)%btns.length;
  for(var i=0;i<btns.length;i++) btns[i].classList.toggle('on', i===calcSuggestIndex);
  if(btns[calcSuggestIndex].scrollIntoView) btns[calcSuggestIndex].scrollIntoView({block:'nearest'});
  return true;
}
function acceptCalcSuggest(id){
  var input=document.getElementById('tileCalcEq');
  var host=document.getElementById('tileCalcSuggest');
  if(!input) return false;
  if(!id && host && !host.hidden){
    var on=host.querySelector('[data-calc-suggest].on') || host.querySelector('[data-calc-suggest]');
    id=on?on.getAttribute('data-calc-suggest'):'';
  }
  if(!id) return false;
  var span=calcSuggestSpan(input);
  var token=calcEqToken(id);
  if(span){
    var before=input.value.slice(0, span.start);
    var after=input.value.slice(span.end);
    var padAfter=after && !/^\s/.test(after) && !/^[)+\-*/×÷−\]]/.test(after) ? ' ' : '';
    input.value=before+token+padAfter+after;
    var pos=(before+token+padAfter).length;
    input.focus();
    if(input.setSelectionRange) input.setSelectionRange(pos, pos);
  }else{
    insertCalcSignal(id);
    return true;
  }
  hideCalcSuggest();
  updateCalcFormula();
  if(document.querySelector('#tileSignalMode [data-tile-signal-mode="calc"].on')) refreshCalcRangeFields();
  return true;
}
function fillCalcForm(spec, fallbackSignal){
  var input=document.getElementById('tileCalcEq');
  var eq='';
  if(spec && spec.eq) eq=spec.eq;
  else if(isCalcSpec(spec)) eq=calcEqFromSpec(spec);
  else if(fallbackSignal) eq=calcEqToken(fallbackSignal);
  if(input) input.value=eq;
  var unitEl=document.getElementById('tileCalcUnit');
  var unit=spec && spec.unit!=null ? spec.unit : calcUnit(isCalcSpec(spec)?spec:{eq:eq});
  if(unitEl){
    unitEl.value=unit||'';
    if(unitEl.value!==(unit||'')) unitEl.value='';
  }
  setCalcInsert(false);
  hideCalcSuggest();
  sizeCalcEq();
  updateCalcFormula();
}
function readCalcForm(){
  var input=document.getElementById('tileCalcEq');
  var eq=input?String(input.value||'').trim():'';
  var parsed=parseCalcEq(eq);
  if(!parsed.ok) return null;
  var spec={eq:eq};
  var unitEl=document.getElementById('tileCalcUnit');
  var unit=unitEl?unitEl.value:'';
  if(unit) spec.unit=unit;
  return spec;
}
function updateCalcFormula(){
  var el=document.getElementById('tileCalcFormula');
  if(!el) return;
  var input=document.getElementById('tileCalcEq');
  var eq=input?String(input.value||'').trim():'';
  var parsed=parseCalcEq(eq);
  if(!parsed.ok){
    el.textContent=eq?parsed.error:'Write an equation with DBC IDs, numbers, and +, −, ×, ÷.';
    return;
  }
  var live=evalCalc({eq:eq}, lastDash, lastLive);
  var shown=calcDisplay(readCalcForm(), live);
  el.textContent=live!=null && isFinite(live) ? ('Equals '+shown.text+(shown.unit?' '+shown.unit:'')) : 'Equation is ready.';
}
function fillTileMainSignal(host){
  var spec=activeTileSpec(host);
  var native=(host&&host.getAttribute('data-native-metric')) || '';
  if(isCalcSpec(spec)){
    setTileSignalMode('calc');
    fillRangeSignalSelect('main', native);
    fillCalcForm(spec, native);
  }else{
    setTileSignalMode('signal');
    fillRangeSignalSelect('main', spec||native);
    fillCalcForm(null, spec||native);
  }
}
function refreshCalcRangeFields(){
  var spec=readCalcForm();
  editingMetric='calc';
  document.getElementById('rangeFields').hidden=!!document.querySelector('#tileStyleMode [data-tile-style="info"].on');
  var rangeId=editingRangeId();
  var range=rangeFor(rangeId, lastDash, lastLive, spec);
  var custom=customRanges[rangeId]||{};
  fillRangeSignalSelect('min', custom.minSignal||'', custom.minSeen);
  fillRangeSignalSelect('max', custom.maxSignal||'', custom.maxSeen);
  document.getElementById('rangeHint').textContent=rangeHintText('calc', range);
  document.getElementById('rangeMin').value=String(Math.round(range.min*10)/10);
  document.getElementById('rangeMax').value=String(Math.round(range.max*10)/10);
  captureRangeBaseline();
  var unit=calcUnit(spec);
  var shown=document.getElementById('tileName').value||'Tile';
  document.getElementById('rangeTitle').textContent=shown+(unit?' · '+unit:'');
  var note=document.getElementById('signalNote');
  if(note){
    note.textContent=spec?('Main value is '+calcFormulaText(spec)+'.'):'Write an equation with DBC IDs, numbers, and +, −, ×, ÷.';
    note.style.display='block';
  }
}
function openRange(id, host){
  var widget=host && host.closest('[data-widget]');
  if(host) stampNativeMetric(widget||host);
  var spec=activeTileSpec(host);
  id=activeTileMetric(host)||id;
  var metric=METRICS[id];
  var info=TILE_INFO[id];
  if(!metric && !info) return;
  editingMetric=id;
  editingTile=widget ? {page:tilePage(widget), id:widget.getAttribute('data-widget'), host:host} : null;
  var label=(metric&&metric.label)||(info&&info.label)||id;
  var unit=isCalcSpec(spec)?calcUnit(spec):((metric&&metric.unit)||(info&&info.unit)||'');
  var shown=widget ? (tileNames[editingTile.page+':'+editingTile.id] || defaultTileName(widget)) : label;
  document.getElementById('rangeTitle').textContent=shown+(unit?' · '+unit:'');
  document.getElementById('tileName').value=shown;
  document.getElementById('tileName').disabled=!widget;
  var signalField=document.getElementById('tileSignalField');
  if(signalField) signalField.hidden=!widget;
  var styleField=document.getElementById('tileStyleField');
  if(styleField) styleField.hidden=!widget;
  if(widget) setTileStyleMode(hostIsInfo(host)?'info':'fill');
  if(widget) fillTileMainSignal(host);
  var secondaryField=document.getElementById('tileSecondaryField');
  if(secondaryField) secondaryField.hidden=!widget;
  if(widget) fillTileSecondary(widget);
  if(isCalcSpec(spec)){
    var note=document.getElementById('signalNote');
    document.getElementById('signalList').innerHTML='';
    if(note){ note.textContent='Main value is '+calcFormulaText(spec)+'.'; note.style.display='block'; }
  }else renderSignals(id);
  var fields=document.getElementById('rangeFields');
  var canRange=tileCanRange(id);
  fields.hidden=!canRange || hostIsInfo(host);
  document.getElementById('rangeSave').style.display='';
  document.getElementById('rangeReset').style.display='';
  if(canRange){
    var rangeId=id==='calc'?calcRangeId(host):id;
    var range=rangeFor(rangeId, lastDash, lastLive, spec);
    var custom=customRanges[rangeId]||{};
    fillRangeSignalSelect('min', custom.minSignal||'', custom.minSeen);
    fillRangeSignalSelect('max', custom.maxSignal||'', custom.maxSeen);
    document.getElementById('rangeHint').textContent=rangeHintText(id, range);
    document.getElementById('rangeMin').value=String(Math.round(range.min*10)/10);
    document.getElementById('rangeMax').value=String(Math.round(range.max*10)/10);
    captureRangeBaseline();
  }
  document.getElementById('rangePop').classList.add('on');
}
function captureRangeBaseline(){
  rangeEditBaseline={
    min:document.getElementById('rangeMin').value,
    max:document.getElementById('rangeMax').value,
    minSignal:document.getElementById('rangeMinSignal').value||'',
    maxSignal:document.getElementById('rangeMaxSignal').value||'',
    minSeen:rangeModeOn('min')==='seen',
    maxSeen:rangeModeOn('max')==='seen'
  };
}
function closeRange(){
  document.getElementById('rangePop').classList.remove('on');
  editingMetric='';
  editingTile=null;
}
function bindTileOpen(host){
  if(!host || host.getAttribute('data-bound')) return;
  host.setAttribute('data-bound', '1');
  host.addEventListener('click', function(ev){
    ev.stopPropagation();
    if(document.body.classList.contains('tile-edit') || window.tileClickBlocked){ window.tileClickBlocked=false; return; }
    openRange(activeTileMetric(host) || host.getAttribute('data-metric') || host.getAttribute('data-tile'), host);
  });
}
document.querySelectorAll('[data-metric], [data-tile]').forEach(bindTileOpen);
document.getElementById('rangePop').addEventListener('click', function(ev){
  if(ev.target===this) closeRange();
});
document.getElementById('rangeClose').addEventListener('click', closeRange);
document.getElementById('rangeCloseX').addEventListener('click', closeRange);
function previewRangeSignals(){
  if(!editingMetric || !tileCanRange(editingMetric)) return;
  var rangeId=editingRangeId();
  var minSignal=rangeModeOn('min')==='signal' ? document.getElementById('rangeMinSignal').value : '';
  var maxSignal=rangeModeOn('max')==='signal' ? document.getElementById('rangeMaxSignal').value : '';
  var minSeen=rangeModeOn('min')==='seen';
  var maxSeen=rangeModeOn('max')==='seen';
  var seen=sessionSeen[rangeId];
  if(minSignal){
    var minLive=readRangeSignal(minSignal, lastDash, lastLive);
    if(minLive!=null) document.getElementById('rangeMin').value=String(Math.round(((editingMetric==='packKw'&&minLive>0)?-minLive:minLive)*10)/10);
  }else if(minSeen && seen){
    document.getElementById('rangeMin').value=String(Math.round(seen.min*10)/10);
  }
  if(maxSignal){
    var maxLive=readRangeSignal(maxSignal, lastDash, lastLive);
    if(maxLive!=null) document.getElementById('rangeMax').value=String(Math.round(maxLive*10)/10);
  }else if(maxSeen && seen){
    document.getElementById('rangeMax').value=String(Math.round(seen.max*10)/10);
  }
  document.getElementById('rangeHint').textContent=rangeHintText(editingMetric, {
    source:(minSeen||maxSeen)?'seen':((minSignal||maxSignal)?'signal':'custom'),
    minSignal:minSignal,
    maxSignal:maxSignal,
    minSeen:minSeen,
    maxSeen:maxSeen
  });
}
document.getElementById('tileSignalSearch').addEventListener('input', function(){
  renderRangeSignalPick('main', this.value);
});
document.getElementById('tileSecondarySearch').addEventListener('input', function(){
  renderRangeSignalPick('secondary', this.value);
});
document.getElementById('tileCalcUnit').addEventListener('change', function(){
  updateCalcFormula();
  if(document.querySelector('#tileSignalMode [data-tile-signal-mode="calc"].on')) refreshCalcRangeFields();
});
document.getElementById('tileCalcEq').addEventListener('input', function(){
  calcSuggestIndex=0;
  sizeCalcEq();
  updateCalcFormula();
  renderCalcSuggest();
  if(document.querySelector('#tileSignalMode [data-tile-signal-mode="calc"].on')) refreshCalcRangeFields();
});
document.getElementById('tileCalcEq').addEventListener('keydown', function(ev){
  var host=document.getElementById('tileCalcSuggest');
  var open=host && !host.hidden;
  if(ev.key==='ArrowDown' && open){ ev.preventDefault(); moveCalcSuggest(1); return; }
  if(ev.key==='ArrowUp' && open){ ev.preventDefault(); moveCalcSuggest(-1); return; }
  if(ev.key==='Enter' && open){ ev.preventDefault(); ev.stopPropagation(); acceptCalcSuggest(); return; }
  if(ev.key==='Escape' && open){ ev.preventDefault(); hideCalcSuggest(); return; }
});
document.getElementById('tileCalcSuggest').addEventListener('mousedown', function(ev){
  if(ev.target.closest && ev.target.closest('[data-calc-suggest]')) ev.preventDefault();
});
document.getElementById('tileCalcInsert').addEventListener('click', function(){
  var fields=document.getElementById('tileCalcInsertFields');
  setCalcInsert(!(fields && !fields.hidden));
});
document.getElementById('tileCalcInsertSearch').addEventListener('input', function(){
  renderRangeSignalPick('calcInsert', this.value);
});
document.getElementById('rangeMinSearch').addEventListener('input', function(){
  renderRangeSignalPick('min', this.value);
});
document.getElementById('rangeMaxSearch').addEventListener('input', function(){
  renderRangeSignalPick('max', this.value);
});
document.getElementById('rangePop').addEventListener('click', function(ev){
  var styleBtn=ev.target.closest && ev.target.closest('[data-tile-style]');
  if(styleBtn){
    setTileStyleMode(styleBtn.getAttribute('data-tile-style'));
    return;
  }
  var secondaryModeBtn=ev.target.closest && ev.target.closest('[data-tile-secondary-mode]');
  if(secondaryModeBtn){
    setTileSecondaryMode(secondaryModeBtn.getAttribute('data-tile-secondary-mode'));
    return;
  }
  var signalModeBtn=ev.target.closest && ev.target.closest('[data-tile-signal-mode]');
  if(signalModeBtn){
    var nextMode=signalModeBtn.getAttribute('data-tile-signal-mode');
    setTileSignalMode(nextMode);
    if(nextMode==='calc') refreshCalcRangeFields();
    else {
      var chosen=document.getElementById('tileSignal').value;
      if(chosen && METRICS[chosen]){
        editingMetric=chosen;
        renderSignals(chosen);
        setTileStyleMode(document.querySelector('#tileStyleMode [data-tile-style="info"].on')?'info':'fill');
      }
    }
    return;
  }
  var modeBtn=ev.target.closest && ev.target.closest('[data-range-mode]');
  if(modeBtn){
    var modeKind=modeBtn.getAttribute('data-range-mode');
    setRangeMode(modeKind, modeBtn.getAttribute('data-mode'));
    previewRangeSignals();
    return;
  }
  var suggestBtn=ev.target.closest && ev.target.closest('[data-calc-suggest]');
  if(suggestBtn){
    acceptCalcSuggest(suggestBtn.getAttribute('data-calc-suggest')||'');
    return;
  }
  var btn=ev.target.closest && ev.target.closest('[data-range-pick]');
  if(!btn) return;
  var kind=btn.getAttribute('data-range-pick');
  if(kind==='calcInsert'){
    insertCalcSignal(btn.getAttribute('data-signal')||'');
    refreshCalcRangeFields();
    return;
  }
  var ids=rangePickIds(kind);
  var hidden=document.getElementById(ids.hidden);
  if(hidden) hidden.value=btn.getAttribute('data-signal')||'';
  renderRangeSignalPick(kind, document.getElementById(ids.search).value);
  if(kind==='main'){
    editingMetric=hidden.value||editingMetric;
    renderSignals(editingMetric);
    var metric=METRICS[editingMetric];
    if(metric && tileCanRange(editingMetric)){
      document.getElementById('rangeFields').hidden=!!document.querySelector('#tileStyleMode [data-tile-style="info"].on');
      var range=rangeFor(editingMetric, lastDash, lastLive);
      var custom=customRanges[editingMetric]||{};
      fillRangeSignalSelect('min', custom.minSignal||'', custom.minSeen);
      fillRangeSignalSelect('max', custom.maxSignal||'', custom.maxSeen);
      document.getElementById('rangeHint').textContent=rangeHintText(editingMetric, range);
      document.getElementById('rangeMin').value=String(Math.round(range.min*10)/10);
      document.getElementById('rangeMax').value=String(Math.round(range.max*10)/10);
      captureRangeBaseline();
    }
    return;
  }
  previewRangeSignals();
});
function saveTileMainSignal(){
  if(!editingTile) return true;
  var host=editingTile.host;
  var widget=tileEl(editingTile.page, editingTile.id);
  var key=tileSignalKey(editingTile.page, editingTile.id, host||widget);
  var native=(host&&host.getAttribute('data-native-metric')) || (widget&&widget.getAttribute('data-native-metric')) || '';
  var custom=customWidgets.filter(function(w){ return w.id===editingTile.id || w.id===(widget&&widget.getAttribute('data-native')); })[0];
  if(document.querySelector('#tileSignalMode [data-tile-signal-mode="calc"].on')){
    var spec=readCalcForm();
    if(!spec){ alert('Write a valid equation'); return false; }
    tileSignals[key]=spec;
    saveTileSignals();
    applyTileSignals(lastDash, lastLive);
    return true;
  }
  var chosen=document.getElementById('tileSignal').value;
  if(!chosen || !METRICS[chosen]) return true;
  if(!chosen || chosen===native) delete tileSignals[key];
  else tileSignals[key]=chosen;
  saveTileSignals();
  if(custom){ custom.metric=chosen; saveCustomWidgets(); }
  applyTileSignals(lastDash, lastLive);
  return true;
}
function saveTileOptions(){
  saveTileName(document.getElementById('tileName').value);
  if(saveTileMainSignal()===false) return;
  if(saveTileSecondaryChoice()===false) return;
  saveTileStyle();
  paintFills(lastDash, lastLive);
  if(tileCanRange(editingMetric) && !document.querySelector('#tileStyleMode [data-tile-style="info"].on')){
    var min=+document.getElementById('rangeMin').value;
    var max=+document.getElementById('rangeMax').value;
    var minSignal=rangeModeOn('min')==='signal' ? document.getElementById('rangeMinSignal').value : '';
    var maxSignal=rangeModeOn('max')==='signal' ? document.getElementById('rangeMaxSignal').value : '';
    var minSeen=rangeModeOn('min')==='seen';
    var maxSeen=rangeModeOn('max')==='seen';
    var rangeId=editingRangeId();
    if(rangeModeOn('min')==='signal' && !minSignal){ alert('Choose a minimum signal'); return; }
    if(rangeModeOn('max')==='signal' && !maxSignal){ alert('Choose a maximum signal'); return; }
    if(!editingMetric){ alert('Maximum must be above minimum'); return; }
    if((!minSignal && !maxSignal && !minSeen && !maxSeen) && (!isFinite(min) || !isFinite(max) || max<=min)){ alert('Maximum must be above minimum'); return; }
    if(!isFinite(min) || !isFinite(max) || max<=min){
      var fallback=rangeFor(rangeId, lastDash, lastLive, readCalcForm());
      if(!isFinite(min)) min=fallback.min;
      if(!isFinite(max) || max<=min) max=fallback.max>min?fallback.max:min+1;
    }
    var rangeChanged=!rangeEditBaseline || rangeEditBaseline.min!==String(document.getElementById('rangeMin').value) || rangeEditBaseline.max!==String(document.getElementById('rangeMax').value) || rangeEditBaseline.minSignal!==minSignal || rangeEditBaseline.maxSignal!==maxSignal || !!rangeEditBaseline.minSeen!==minSeen || !!rangeEditBaseline.maxSeen!==maxSeen;
    if(rangeChanged || customRanges[rangeId]){
      customRanges[rangeId]={min:min, max:max};
      if(minSignal) customRanges[rangeId].minSignal=minSignal;
      if(maxSignal) customRanges[rangeId].maxSignal=maxSignal;
      if(minSeen) customRanges[rangeId].minSeen=true;
      if(maxSeen) customRanges[rangeId].maxSeen=true;
      saveRanges();
      paintFills(lastDash, lastLive);
    }
  }
  closeRange();
}
document.getElementById('rangeSave').addEventListener('click', saveTileOptions);
document.getElementById('rangePop').addEventListener('keydown', function(ev){
  if(ev.key!=='Enter' || ev.shiftKey || ev.isComposing) return;
  var tag=(ev.target && ev.target.tagName) ? ev.target.tagName : '';
  if(tag==='BUTTON' || tag==='SELECT') return;
  ev.preventDefault();
  saveTileOptions();
});
document.getElementById('rangeReset').addEventListener('click', function(){
  if(editingTile){
    var widget=tileEl(editingTile.page, editingTile.id);
    saveTileName(widget ? defaultTileName(widget) : '');
    var key=tileSignalKey(editingTile.page, editingTile.id, editingTile.host||widget);
    delete tileSignals[key];
    saveTileSignals();
    delete tileInfo[tileInfoKey(editingTile.host||widget)];
    saveTileInfo();
    applyTileInfo();
    if(widget) delete tileSecondary[tileSecondaryKey(widget)];
    saveTileSecondary();
    applyTileSecondary(lastDash, lastLive);
    var custom=customWidgets.filter(function(w){ return w.id===editingTile.id; })[0];
    if(custom && widget){ custom.metric=widget.getAttribute('data-native-metric')||custom.metric; saveCustomWidgets(); }
    applyTileSignals(lastDash, lastLive);
  }
  if(editingMetric) delete customRanges[editingRangeId()];
  saveRanges();
  paintFills(lastDash, lastLive);
  closeRange();
});
var WIDGET_BOARDS={drive:'#pane-drive .driveboard', trip:'#pane-trip .driveboard', batt:'#pane-batt .stage', motors:'#pane-motors .motors', charge:'#pane-charge .stage'};
// Default arrangement per page as [id, width, height] in grid cells, keyed by column count.
var DRIVE_TILES_2=[['efficiency',2,2],['soc'],['pack'],['front'],['rear'],['battTemp',2,1],['batFlow'],['ptFlow']];
var DRIVE_TILES_4=[['efficiency',2,2],['soc'],['pack'],['front'],['rear'],['battTemp',2,2],['batFlow',2,1],['ptFlow',2,1]];
var CHARGE_TILES_2=[['charge',2,4],['chargeV'],['chargeA'],['chargeTemp'],['chargeSoc']];
var CHARGE_TILES_4=[['charge',2,4],['chargeV',2,1],['chargeA',2,1],['chargeTemp',1,2],['chargeSoc',1,2]];
var TRIP_TILES_2=[['tripMiles',2,2],['tripKwh',1,2],['tripEff',1,2],['odometer',2,2]];
var TRIP_TILES_4=[['tripMiles',2,2],['tripKwh',2,2],['tripEff',2,2],['odometer',2,2]];
var WIDGET_DEFAULTS={
  drive:{2:DRIVE_TILES_2, 4:DRIVE_TILES_4},
  trip:{2:TRIP_TILES_2, 4:TRIP_TILES_4},
  batt:{2:[['soc',2,2],['remain'],['full'],['volts'],['amps'],['battMin'],['battMax'],['pack',2,1]],
        4:[['soc',2,2],['remain'],['full'],['volts'],['amps'],['pack',2,2],['battMin',1,2],['battMax',1,2]]},
  charge:{2:CHARGE_TILES_2, 4:CHARGE_TILES_4}
};
var widgetState={};
try{ widgetState=JSON.parse(localStorage.getItem('canserver-widgets')||'{}')||{}; }catch(e){ widgetState={}; }
var customWidgets=[];
try{ customWidgets=JSON.parse(localStorage.getItem('canserver-custom-widgets')||'[]')||[]; }catch(e){ customWidgets=[]; }
var liveTiles={}, liveCols={}, liveRows={};
var WIDGET_CHOICES=['speed','efficiency','soc','remain','full','expected','buffer','volts','amps','packKw','auxKw','frontKw','rearKw','frontTemp','rearTemp','torque','frontLimit','rearLimit','minBatt','maxBatt','battAvg','battTempPct','batFlow','ptFlow','batInlet','ptInlet','coolTarget','heatTarget','chargeKw','chargeV','chargeA','cabin','humidity','odometer','tripMiles','tripKwh','tripEff'];
function saveCustomWidgets(){
  try{ localStorage.setItem('canserver-custom-widgets', JSON.stringify(customWidgets)); }catch(e){}
}
function customWidgetsFor(page){
  return customWidgets.filter(function(w){ return w.page===page; });
}
function formatMetricValue(id, value){
  var metric=METRICS[id];
  if(!metric || value==null || Number.isNaN(+value)) return '—';
  if(id==='odometer' || id==='tripMiles' || metric.unit==='mi' || metric.unit==='Miles') return n(value,2);
  if(id==='tripEff' || metric.unit==='Wh/mi') return n(value,0);
  if(metric.unit==='kW' || metric.unit==='kWh') return n(value,1);
  if(metric.unit==='LPM') return n(value,0);
  return n(value,0);
}
function paintCustomWidgets(d, live){
  customWidgets.forEach(function(w){
    var metric=METRICS[w.metric];
    if(!metric){ set('cw-'+w.id, '—'); return; }
    set('cw-'+w.id, live && d ? formatMetricValue(w.metric, metric.read(d)) : '—');
  });
}
function makeCustomTile(widget){
  var metric=METRICS[widget.metric]||{label:widget.name||'Widget', unit:''};
  var tile=document.createElement('div');
  tile.className='tile'+(widget.metric==='batFlow'||widget.metric==='ptFlow'?' fluid':'');
  tile.setAttribute('data-metric', widget.metric);
  tile.setAttribute('data-widget', widget.id);
  tile.innerHTML='<div class="lbl tile-name">'+escapeHtml(widget.name||metric.label)+'</div><div class="num"><span id="cw-'+widget.id+'">—</span>'+(metric.unit?'<span class="u">'+escapeHtml(metric.unit)+'</span>':'')+'</div>';
  stampWidgetHome(tile, widget.page);
  stampNativeMetric(tile);
  return tile;
}
function mountCustomWidgets(){
  customWidgets.forEach(function(widget){
    var board=widgetBoard(widget.page);
    if(!board || board.querySelector('[data-widget="'+widget.id+'"]')) return;
    var tile=makeCustomTile(widget);
    board.appendChild(tile);
    bindTileOpen(tile);
  });
}
function registerCustomBoards(){
  pageState.custom.forEach(function(page){
    WIDGET_BOARDS[page.id]='#pane-'+page.id+' .driveboard';
    WIDGET_DEFAULTS[page.id]={2:[], 4:[]};
  });
}
function closePagePop(){
  document.getElementById('pagePop').classList.remove('on');
}
function openPagePop(){
  document.getElementById('pageName').value='';
  document.getElementById('pagePop').classList.add('on');
  document.getElementById('pageName').focus();
}
function closeWidgetPop(){
  document.getElementById('widgetPop').classList.remove('on');
}
function renderWidgetPick(query){
  var pick=document.getElementById('widgetPick');
  if(!pick) return;
  var q=String(query||'').trim().toLowerCase();
  var html='';
  WIDGET_CHOICES.forEach(function(id){
    var metric=METRICS[id];
    if(!metric) return;
    var label=rangeSignalLabel(id);
    var hay=(label+' '+metric.label+' '+(metric.unit||'')+' '+id).toLowerCase();
    if(q && hay.indexOf(q)<0) return;
    html+='<button type="button" data-pick="'+id+'">'+escapeHtml(label)+(metric.unit?'<span>'+escapeHtml(metric.unit)+'</span>':'')+'</button>';
  });
  pick.innerHTML=html||'<div class="sig-note">No matching signals</div>';
}
function openWidgetPop(){
  var page=currentTab();
  if(!widgetBoard(page)) return;
  document.getElementById('widgetName').value='';
  var search=document.getElementById('widgetSignalSearch');
  if(search) search.value='';
  renderWidgetPick('');
  document.getElementById('widgetPop').classList.add('on');
}
function createPage(){
  var name=(document.getElementById('pageName').value||'').trim() || 'Page';
  var id='page-'+Date.now();
  pageState.custom.push({id:id, name:name});
  if(pageState.order.indexOf(id)<0) pageState.order.push(id);
  savePages();
  ensureCustomPane(id);
  WIDGET_BOARDS[id]='#pane-'+id+' .driveboard';
  WIDGET_DEFAULTS[id]={2:[], 4:[]};
  if(typeof setupBoard==='function') setupBoard(id);
  ensurePages();
  renderNav();
  rebuildDots();
  closePagePop();
  showTab(id);
  if(typeof enterTileEdit==='function') enterTileEdit();
}
function deletePage(id){
  if(!id || PAGES.indexOf(id)<0) return;
  if(PAGES.length<=1){
    if(typeof editMessage==='function') editMessage('Keep at least one data page');
    return;
  }
  if(PAGE_META[id]){
    if(pageState.hidden.indexOf(id)<0) pageState.hidden.push(id);
    var built=document.getElementById('pane-'+id);
    if(built) built.classList.remove('on','slide');
  }else{
    pageState.custom=pageState.custom.filter(function(page){ return page.id!==id; });
    pageState.order=pageState.order.filter(function(pageId){ return pageId!==id; });
    customWidgets=customWidgets.filter(function(widget){ return widget.page!==id; });
    saveCustomWidgets();
    var pane=document.getElementById('pane-'+id);
    if(pane) pane.parentNode.removeChild(pane);
    delete WIDGET_BOARDS[id];
    delete WIDGET_DEFAULTS[id];
    delete liveTiles[id];
    delete widgetState[id];
    try{ localStorage.setItem('canserver-widgets', JSON.stringify(widgetState)); }catch(e){}
  }
  savePages();
  ensurePages();
  renderNav();
  rebuildDots();
  if(currentTab()===id || PAGES.indexOf(currentTab())<0) showTab(homeTab());
  if(typeof enterTileEdit==='function') enterTileEdit();
}
function addCustomWidget(metricId){
  var page=currentTab();
  var metric=METRICS[metricId];
  if(!metric || !widgetBoard(page)) return;
  var name=(document.getElementById('widgetName').value||'').trim() || metric.label;
  var widget={id:'cw-'+Date.now(), page:page, metric:metricId, name:name};
  customWidgets.push(widget);
  saveCustomWidgets();
  var tile=makeCustomTile(widget);
  widgetBoard(page).appendChild(tile);
  bindTileOpen(tile);
  if(typeof armWidget==='function') armWidget(tile);
  applyTileNames();
  liveTiles[page]=loadTiles(page);
  saveTiles(page);
  setCustomClass(page, true);
  syncWidgetVisibility(page);
  renderTiles(page);
  paintCustomWidgets(lastDash, lastLive);
  paintFills(lastDash, lastLive);
  closeWidgetPop();
  openRange(metricId, tile);
}
var widgetDrag=null, widgetResize=null;
var widgetMsgTimer=0;
function widgetBoard(page){
  return typeof WIDGET_BOARDS!=='undefined' && WIDGET_BOARDS[page]?document.querySelector(WIDGET_BOARDS[page]):null;
}
function tileEl(page, id){
  return widgetBoard(page).querySelector('[data-widget="'+id+'"]');
}
function phoneLayout(){
  return window.matchMedia('(max-width:820px)').matches;
}
function boardColumns(page){
  if(page==='motors') return 2;
  return phoneLayout()?2:4;
}
// Every data page uses an even row count so a page can split into equal vertical halves.
function boardRows(){
  return phoneLayout()?6:4;
}
function defaultTiles(page){
  var list, rows=boardRows();
  if(page==='motors') list=motorsSide?[['front',1,rows],['rear',1,rows]]:[['front',2,rows/2],['rear',2,rows/2]];
  else if(WIDGET_DEFAULTS[page]) list=WIDGET_DEFAULTS[page][boardColumns(page)]||[];
  else list=[];
  var tiles=list.map(function(t){ return {id:t[0], w:t[1]||1, h:t[2]||1}; });
  customWidgetsFor(page).forEach(function(widget){ tiles.push({id:widget.id, w:1, h:1}); });
  return tiles;
}
function hiddenTiles(page){
  var saved=widgetState[page];
  return (saved && saved.hidden) || [];
}
function savedTiles(page){
  var saved=widgetState[page];
  if(!saved || !saved.custom) return null;
  if((!saved.items || !saved.items.length) && !(saved.hidden && saved.hidden.length)) return null;
  if(!saved.items) saved.items=[];
  var base=defaultTiles(page), known={}, seen={}, out=[];
  var spots=(saved.pos && saved.pos[boardColumns(page)])||{};
  var items=saved.items, flowSpot=spots.flow, flowItem=null;
  saved.items.forEach(function(item){ if(item && item.id==='flow') flowItem=item; });
  if(flowItem){
    items=[];
    saved.items.forEach(function(item){
      if(item && item.id==='flow'){
        items.push({id:'batFlow', w:1, h:item.h||1});
        items.push({id:'ptFlow', w:1, h:item.h||1});
      }else items.push(item);
    });
    spots=Object.assign({}, spots);
    if(flowSpot && !spots.batFlow) spots.batFlow=flowSpot;
    if(flowSpot && !spots.ptFlow){
      var flowW=(flowItem.w||flowItem.cols||(flowItem.size==='m'||flowItem.size==='l'?2:1))>1?2:1;
      spots.ptFlow=flowW>1 && flowSpot[0]+1<boardColumns(page) ? [flowSpot[0]+1, flowSpot[1]] : [flowSpot[0], flowSpot[1]+(flowItem.h||1)];
    }
  }
  var tempsItem=null;
  items.forEach(function(item){ if(item && (item.id==='temps' || item.native==='temps')) tempsItem=item; });
  if(tempsItem || (saved.hidden||[]).indexOf('temps')>=0 || (saved.pos && Object.keys(saved.pos).some(function(cols){ return saved.pos[cols] && saved.pos[cols].temps; }))){
    var tempSplit=[], tempCols=boardColumns(page);
    var tempSize=savedSize(saved, tempsItem||{w:2,h:1}, tempCols);
    items.forEach(function(item){
      if(item && (item.id==='temps' || item.native==='temps')){
        tempSplit.push({id:'battMin', w:tempSize.w>1?1:tempSize.w, h:tempSize.h, home:item.home||'batt', native:'battMin'});
        tempSplit.push({id:'battMax', w:tempSize.w>1?1:tempSize.w, h:tempSize.h, home:item.home||'batt', native:'battMax'});
      }else tempSplit.push(item);
    });
    items=tempSplit;
    spots=Object.assign({}, spots);
    if(saved.pos){
      Object.keys(saved.pos).forEach(function(cols){
        var map=saved.pos[cols];
        if(!map || !map.temps) return;
        var at=map.temps, wide=(saved.size && saved.size[cols] && saved.size[cols].temps && saved.size[cols].temps[0]>1) || (!saved.size && tempSize.w>1);
        if(!map.battMin) map.battMin=at;
        if(!map.battMax) map.battMax=wide && at[0]+1<+cols ? [at[0]+1, at[1]] : [at[0], at[1]+((saved.size && saved.size[cols] && saved.size[cols].temps && saved.size[cols].temps[1])||tempSize.h)];
        delete map.temps;
      });
    }
    if(saved.size){
      Object.keys(saved.size).forEach(function(cols){
        var map=saved.size[cols];
        if(!map || !map.temps) return;
        var dim=map.temps, half=dim[0]>1?1:dim[0];
        if(!map.battMin) map.battMin=[half, dim[1]];
        if(!map.battMax) map.battMax=[half, dim[1]];
        delete map.temps;
      });
    }
    var tempSpot=spots.temps || (saved.pos && saved.pos[tempCols] && (saved.pos[tempCols].battMin));
    if(tempSpot && !spots.battMin) spots.battMin=tempSpot;
    if(!spots.battMax){
      var side=tempSize.w>1 && tempSpot && tempSpot[0]+1<tempCols;
      spots.battMax=side ? [tempSpot[0]+1, tempSpot[1]] : [(tempSpot&&tempSpot[0])||0, ((tempSpot&&tempSpot[1])||0)+tempSize.h];
    }
    delete spots.temps;
    if((saved.hidden||[]).indexOf('temps')>=0){
      saved.hidden=saved.hidden.filter(function(id){ return id!=='temps'; });
      if(saved.hidden.indexOf('battMin')<0) saved.hidden.push('battMin');
      if(saved.hidden.indexOf('battMax')<0) saved.hidden.push('battMax');
    }
    saved.items=items;
  }
  var metaItem=null, metaSpot=spots.chargeMeta;
  items.forEach(function(item){ if(item && item.id==='chargeMeta') metaItem=item; });
  if(metaItem || (saved.hidden||[]).indexOf('chargeMeta')>=0){
    var split=[];
    items.forEach(function(item){
      if(item && item.id==='chargeMeta'){
        split.push({id:'chargeTemp', w:1, h:item.h||1});
        split.push({id:'chargeSoc', w:1, h:item.h||1});
      }else split.push(item);
    });
    items=split;
    spots=Object.assign({}, spots);
    if(metaSpot && !spots.chargeTemp) spots.chargeTemp=metaSpot;
    if(metaSpot && !spots.chargeSoc){
      spots.chargeSoc=metaSpot[0]+1<boardColumns(page) ? [metaSpot[0]+1, metaSpot[1]] : [metaSpot[0], metaSpot[1]+(metaItem&&metaItem.h||1)];
    }
    if((saved.hidden||[]).indexOf('chargeMeta')>=0){
      saved.hidden=saved.hidden.filter(function(id){ return id!=='chargeMeta'; });
      if(saved.hidden.indexOf('chargeTemp')<0) saved.hidden.push('chargeTemp');
      if(saved.hidden.indexOf('chargeSoc')<0) saved.hidden.push('chargeSoc');
    }
  }
  base.forEach(function(t){ known[t.id]=t; });
  items.forEach(function(item){
    if(!item || seen[item.id]) return;
    if(!known[item.id] && !item.home && String(item.id||'').indexOf('cw-')!==0) return;
    seen[item.id]=true;
    var dim=savedSize(saved, item, boardColumns(page));
    var t={id:item.id, w:dim.w, h:dim.h, home:item.home||'', native:item.native||item.id}, spot=spots[item.id];
    if(spot){ t.x=spot[0]; t.y=spot[1]; }
    out.push(t);
  });
  var hidden={};
  hiddenTiles(page).forEach(function(id){ hidden[id]=true; });
  base.forEach(function(t){ if(!seen[t.id] && !hidden[t.id]) out.push(t); });
  return out;
}
function syncWidgetVisibility(page){
  var board=widgetBoard(page);
  if(!board) return;
  var live={}, nodes=board.querySelectorAll('[data-widget]'), i;
  (liveTiles[page]||[]).forEach(function(t){ live[t.id]=true; });
  for(i=0;i<nodes.length;i++) nodes[i].classList.toggle('widget-gone', !live[nodes[i].getAttribute('data-widget')]);
}
function savedSize(saved, item, cols){
  var sizes=saved && saved.size && saved.size[cols];
  var dim=sizes && item && sizes[item.id];
  var w=dim ? +dim[0] : +(item && (item.w||item.cols||(item.size==='m'||item.size==='l'?2:1)) || 1);
  var h=dim ? +dim[1] : +(item && (item.h||item.rows) || 1);
  if(!isFinite(w) || w<1) w=1;
  if(!isFinite(h) || h<1) h=1;
  return {w:Math.max(1, Math.min(cols, Math.round(w))), h:Math.max(1, Math.min(boardRows(), Math.round(h)))};
}
function loadTiles(page){
  var cols=boardColumns(page);
  liveCols[page]=cols;
  liveRows[page]=boardRows();
  return placed(savedTiles(page)||defaultTiles(page), cols);
}
// Positions and sizes are kept per column count, so portrait and landscape each remember their own.
function saveTiles(page){
  if(!liveTiles[page]) return;
  var items=liveTiles[page].slice().sort(readingOrder);
  var prev=widgetState[page]||{};
  var pos=prev.pos||{};
  var size=prev.size||{};
  var spots=pos[liveCols[page]]={};
  var dims=size[liveCols[page]]={};
  items.forEach(function(t){
    spots[t.id]=[t.x, t.y];
    dims[t.id]=[t.w, t.h];
  });
  widgetState[page]={custom:true, items:items.map(function(t){
    var el=tileEl(page, t.id);
    return {id:t.id, w:t.w, h:t.h, home:(el&&el.getAttribute('data-home'))||t.home||page, native:(el&&el.getAttribute('data-native'))||t.native||t.id};
  }), pos:pos, size:size, hidden:hiddenTiles(page).slice()};
  try{ localStorage.setItem('canserver-widgets', JSON.stringify(widgetState)); }catch(e){}
}
function persistLayouts(){
  saveTrip();
  Object.keys(liveTiles).forEach(function(page){
    if(!liveTiles[page]) return;
    if(widgetState[page] && widgetState[page].custom) saveTiles(page);
  });
}
function readingOrder(a,b){ return (a.y-b.y)||(a.x-b.x); }
function tileGrid(){
  var used={};
  return {
    free:function(x,y,w,h){
      for(var j=0;j<h;j++) for(var i=0;i<w;i++) if(used[(y+j)*8+x+i]) return false;
      return true;
    },
    fill:function(x,y,w,h){
      for(var j=0;j<h;j++) for(var i=0;i<w;i++) used[(y+j)*8+x+i]=true;
    }
  };
}
// A tile keeps its own x,y when that space is free. Otherwise it takes the first free spot.
function packTiles(items, cols){
  var grid=tileGrid(), pos={}, rows=0, waiting=[];
  function put(t,x,y,w){
    grid.fill(x,y,w,t.h);
    pos[t.id]={x:x, y:y, w:w, h:t.h};
    rows=Math.max(rows, y+t.h);
  }
  items.forEach(function(t){
    var w=Math.min(t.w, cols);
    if(t.x!==undefined && t.x+w<=cols && grid.free(t.x,t.y,w,t.h)) put(t,t.x,t.y,w);
    else waiting.push(t);
  });
  waiting.forEach(function(t){
    var w=Math.min(t.w, cols);
    for(var y=0;;y++){
      for(var x=0;x+w<=cols;x++){
        if(grid.free(x,y,w,t.h)){ put(t,x,y,w); return; }
      }
    }
  });
  return {pos:pos, rows:rows};
}
function placed(items, cols){
  var pos=packTiles(items, cols).pos;
  return items.map(function(t){ return {id:t.id, w:t.w, h:t.h, x:pos[t.id].x, y:pos[t.id].y}; });
}
function boardMetrics(page){
  var board=widgetBoard(page);
  var cols=boardColumns(page);
  var gap=phoneLayout()?8:10;
  var width=board.clientWidth, height=board.clientHeight;
  var baseRows=boardRows();
  var rows=Math.max(baseRows, packTiles(liveTiles[page]||defaultTiles(page), cols).rows);
  return {
    cols:cols, gap:gap, width:width, height:height, rows:rows,
    maxRows:Math.max(baseRows+1, Math.floor((height+gap)/(100+gap))),
    cw:(width-gap*(cols-1))/cols,
    ch:(height-gap*(rows-1))/rows
  };
}
function renderTiles(page){
  var board=widgetBoard(page);
  if(!board || !board.classList.contains('board-custom') || !board.clientWidth) return;
  if((liveCols[page]!==boardColumns(page) || liveRows[page]!==boardRows()) && !widgetDrag && !widgetResize) liveTiles[page]=loadTiles(page);
  var m=boardMetrics(page);
  var packed=packTiles(liveTiles[page], m.cols);
  syncWidgetVisibility(page);
  liveTiles[page].forEach(function(t){
    var el=tileEl(page, t.id), p=packed.pos[t.id];
    if(!el || !p) return;
    var width=p.w*m.cw+(p.w-1)*m.gap, height=p.h*m.ch+(p.h-1)*m.gap;
    el.style.width=width+'px';
    el.style.height=height+'px';
    if(!widgetDrag || widgetDrag.el!==el){
      el.style.left=(p.x*(m.cw+m.gap))+'px';
      el.style.top=(p.y*(m.ch+m.gap))+'px';
    }
    el.classList.toggle('compact', height<140);
    el.classList.toggle('tiny', height<(el.classList.contains('pack-tile')?110:92));
    el.classList.toggle('narrow', width<230);
    el.classList.toggle('big', t.w>1 && t.h>1 && height>=180);
    el.classList.toggle('tall', t.h>t.w);
  });
}
function setCustomClass(page, on){
  widgetBoard(page).classList.toggle('board-custom', on);
  if(page==='motors') document.getElementById('pane-motors').classList.toggle('custom-board', on);
}
function restoreNativeLayout(page){
  setCustomClass(page, false);
  var nodes=widgetBoard(page).querySelectorAll('[data-widget]');
  for(var i=0;i<nodes.length;i++){
    var s=nodes[i].style;
    s.left=s.top=s.width=s.height=s.animationDelay='';
    nodes[i].classList.remove('compact','tiny','narrow','big','tall','dragging','dropping','resizing','widget-gone');
  }
}
function enterTileEdit(){
  var page=currentTab();
  var board=widgetBoard(page);
  if(!board) return false;
  if(typeof setNavOpen==='function') setNavOpen(true);
  liveTiles[page]=loadTiles(page);
  syncWidgetVisibility(page);
  var nodes=board.querySelectorAll('[data-widget]:not(.widget-gone)');
  var from=[], i;
  var box=board.getBoundingClientRect();
  for(i=0;i<nodes.length;i++) from.push(nodes[i].getBoundingClientRect());
  if(!board.classList.contains('board-custom')){
    setCustomClass(page, true);
    for(i=0;i<nodes.length;i++){
      nodes[i].style.left=(from[i].left-box.left)+'px';
      nodes[i].style.top=(from[i].top-box.top)+'px';
      nodes[i].style.width=from[i].width+'px';
      nodes[i].style.height=from[i].height+'px';
    }
    void board.offsetHeight;
  }
  for(i=0;i<nodes.length;i++) nodes[i].style.animationDelay=(-0.11*i)+'s';
  document.body.classList.add('tile-edit');
  void board.offsetHeight;
  renderTiles(page);
  return true;
}
function exitTileEdit(){
  if(!document.body.classList.contains('tile-edit')) return;
  var page=currentTab();
  widgetDrag=null;
  widgetResize=null;
  hideDragPageDrops();
  document.body.classList.remove('tile-edit');
  if(!widgetBoard(page)) return;
  var nodes=widgetBoard(page).querySelectorAll('[data-widget]');
  for(var i=0;i<nodes.length;i++) nodes[i].classList.remove('dragging','dropping','resizing');
  setCustomClass(page, true);
  if(widgetState[page] && widgetState[page].custom) saveTiles(page);
  renderTiles(page);
  if(typeof scheduleNavHide==='function') scheduleNavHide();
}
window.addEventListener('pagehide', persistLayouts);
document.addEventListener('visibilitychange', function(){
  if(document.visibilityState==='hidden') persistLayouts();
});
function stampWidgetHome(node, page){
  if(!node) return;
  if(!node.getAttribute('data-home')) node.setAttribute('data-home', page);
  if(!node.getAttribute('data-native')) node.setAttribute('data-native', node.getAttribute('data-widget'));
}
function findNativeWidget(home, nativeId){
  return document.querySelector('[data-home="'+home+'"][data-native="'+nativeId+'"]');
}
function pageOwnsWidgetId(page, id, except){
  var board=widgetBoard(page);
  if(!board) return false;
  var node=board.querySelector('[data-widget="'+id+'"]');
  return !!(node && node!==except);
}
function instanceIdFor(page, node){
  var native=node.getAttribute('data-native')||node.getAttribute('data-widget');
  var home=node.getAttribute('data-home')||page;
  if(page===home && !pageOwnsWidgetId(page, native, node)) return native;
  var next=home+':'+native;
  if(!pageOwnsWidgetId(page, next, node)) return next;
  return next+'-'+Date.now();
}
function hostBoardFor(node){
  var board=node && node.closest('.board-custom, .driveboard, .stage, .motors');
  return board;
}
function moveWidgetNode(node, page){
  var board=widgetBoard(page);
  if(!board || !node) return;
  if(node.parentNode!==board) board.appendChild(node);
  stampWidgetHome(node, node.getAttribute('data-home')||page);
  armWidget(node);
  bindTileOpen(node);
}
function adoptSavedWidgets(){
  PAGES.forEach(function(page){
    var saved=widgetState[page];
    if(!saved || !saved.items) return;
    saved.items.forEach(function(item){
      if(!item) return;
      var node=null;
      if(item.home && item.native) node=findNativeWidget(item.home, item.native);
      if(!node) node=document.querySelector('#pane-'+page+' [data-widget="'+item.id+'"]');
      if(!node && String(item.id||'').indexOf('cw-')===0) node=document.querySelector('[data-widget="'+item.id+'"]');
      if(!node) return;
      stampWidgetHome(node, item.home||page);
      node.setAttribute('data-widget', item.id);
      moveWidgetNode(node, page);
    });
  });
}
function hideNativeOnHome(node){
  var home=node.getAttribute('data-home');
  var native=node.getAttribute('data-native');
  if(!home || !native || home===currentTab()) return;
  var hidden=hiddenTiles(home).slice();
  if(hidden.indexOf(native)<0) hidden.push(native);
  if(!widgetState[home]) widgetState[home]={custom:true, items:[], pos:{}, hidden:hidden};
  else widgetState[home].hidden=hidden;
}
function resetTileLayout(){
  var page=currentTab();
  if(!widgetBoard(page)) return;
  var board=widgetBoard(page);
  [].slice.call(board.querySelectorAll('[data-widget]')).forEach(function(node){
    var home=node.getAttribute('data-home')||page;
    if(home===page) return;
    var native=node.getAttribute('data-native')||node.getAttribute('data-widget');
    node.setAttribute('data-widget', native);
    moveWidgetNode(node, home);
    if(liveTiles[home]) liveTiles[home]=liveTiles[home].filter(function(t){ return t.id!==native && t.native!==native; });
    var hidden=hiddenTiles(home).filter(function(id){ return id!==native; });
    if(widgetState[home]) widgetState[home].hidden=hidden;
    if(!liveTiles[home]) liveTiles[home]=loadTiles(home);
    if(!liveTiles[home].some(function(t){ return t.id===native; })) liveTiles[home].push({id:native, w:1, h:1});
    saveTiles(home);
  });
  document.querySelectorAll('[data-home="'+page+'"]').forEach(function(node){
    if(board.contains(node)) return;
    var native=node.getAttribute('data-native')||node.getAttribute('data-widget');
    var from=tilePage(node);
    node.setAttribute('data-widget', native);
    moveWidgetNode(node, page);
    if(from && liveTiles[from]) liveTiles[from]=liveTiles[from].filter(function(t){ return t.native!==native && t.id!==native; });
    if(from) saveTiles(from);
  });
  customWidgets.forEach(function(widget){
    if(widget.page!==page) return;
    var node=document.querySelector('[data-widget="'+widget.id+'"]');
    if(node) moveWidgetNode(node, page);
  });
  delete widgetState[page];
  try{ localStorage.setItem('canserver-widgets', JSON.stringify(widgetState)); }catch(e){}
  liveTiles[page]=loadTiles(page);
  setCustomClass(page, true);
  syncWidgetVisibility(page);
  renderTiles(page);
}
function deleteTile(page, id){
  if(!liveTiles[page]) liveTiles[page]=loadTiles(page);
  liveTiles[page]=liveTiles[page].filter(function(t){ return t.id!==id; });
  var hidden=hiddenTiles(page).slice();
  if(hidden.indexOf(id)<0) hidden.push(id);
  if(!widgetState[page]) widgetState[page]={custom:true, items:[], pos:{}, hidden:hidden};
  else widgetState[page].hidden=hidden;
  saveTiles(page);
  syncWidgetVisibility(page);
  renderTiles(page);
}
function editMessage(text){
  var el=document.getElementById('tileEditMsg');
  el.textContent=text;
  if(widgetMsgTimer) clearTimeout(widgetMsgTimer);
  widgetMsgTimer=setTimeout(function(){ el.textContent=''; }, 1600);
}
// Hold one tile at (x, y) and move the tiles it covers to the nearest open spots.
// Returns null when everything cannot fit within rowLimit rows.
function makeRoom(items, me, cols, rows, rowLimit){
  var from=items.filter(function(t){ return t.id===me.id; })[0];
  var others=items.filter(function(t){ return t.id!==me.id; });
  function covered(t){
    return t.x<me.x+me.w && me.x<t.x+t.w && t.y<me.y+me.h && me.y<t.y+t.h;
  }
  function nearest(limit){
    var grid=tileGrid(), out=[me], moved=[];
    grid.fill(me.x, me.y, me.w, me.h);
    others.forEach(function(t){
      if(covered(t)) moved.push(t);
      else { grid.fill(t.x, t.y, t.w, t.h); out.push(t); }
    });
    moved.sort(function(a,b){ return b.w*b.h-a.w*a.h || readingOrder(a,b); });
    for(var n=0;n<moved.length;n++){
      var t=moved[n], best=null;
      for(var y=0;y+t.h<=limit;y++) for(var x=0;x+t.w<=cols;x++){
        if(!grid.free(x,y,t.w,t.h)) continue;
        var score=Math.abs(x-t.x)+Math.abs(y-t.y)+0.01*(Math.abs(x-from.x)+Math.abs(y-from.y));
        if(!best || score<best.score) best={x:x, y:y, score:score};
      }
      if(!best) return null;
      grid.fill(best.x, best.y, t.w, t.h);
      out.push({id:t.id, w:t.w, h:t.h, x:best.x, y:best.y});
    }
    return out;
  }
  function repack(limit){
    var list=others.slice().sort(readingOrder).map(function(t){ return {id:t.id, w:t.w, h:t.h}; });
    var out=placed([me].concat(list), cols);
    return out.every(function(t){ return t.y+t.h<=limit; })?out:null;
  }
  return nearest(rows) || repack(rows) || (rowLimit>rows ? nearest(rowLimit) || repack(rowLimit) : null);
}
// Drop empty rows left over after the page had to grow.
function trimRows(items, baseRows){
  if(!items.length) return;
  for(var row=0;;){
    var rows=Math.max.apply(null, items.map(function(t){ return t.y+t.h; }));
    if(rows<=baseRows || row>=rows) return;
    if(items.some(function(t){ return t.y<=row && row<t.y+t.h; })){ row++; continue; }
    items.forEach(function(t){ if(t.y>row) t.y--; });
  }
}
function commitTiles(page, before){
  var cols=liveCols[page];
  trimRows(liveTiles[page], boardRows());
  if(orderKey(liveTiles[page])!==before) saveTiles(page);
}
function copyTiles(items){
  return items.map(function(t){ return {id:t.id, w:t.w, h:t.h, x:t.x, y:t.y}; });
}
function orderKey(items){
  return items.map(function(t){ return t.id+':'+t.w+'x'+t.h+'@'+t.x+','+t.y; }).sort().join(';');
}
function startDrag(page, el, offX, offY){
  var id=el.getAttribute('data-widget');
  var items=copyTiles(liveTiles[page]);
  var me=items.filter(function(t){ return t.id===id; })[0];
  stampWidgetHome(el, page);
  widgetDrag={page:page, origin:page, el:el, id:id, offX:offX, offY:offY, items:items, originItems:copyTiles(items),
    m:boardMetrics(page), x:me.x, y:me.y, tx:me.x, ty:me.y, w:me.w, h:me.h, before:orderKey(items),
    hoverPage:'', hoverTimer:0, lastX:0, lastY:0};
  el.classList.remove('dropping');
  el.classList.add('dragging');
}
function clearDragHover(){
  if(!widgetDrag) return;
  if(widgetDrag.hoverTimer){ clearTimeout(widgetDrag.hoverTimer); widgetDrag.hoverTimer=0; }
  widgetDrag.hoverPage='';
  var btns=document.querySelectorAll('.rail button.drop-target');
  for(var i=0;i<btns.length;i++) btns[i].classList.remove('drop-target');
}
function navPageAt(x, y){
  var stack=document.elementsFromPoint ? document.elementsFromPoint(x, y) : [document.elementFromPoint(x, y)];
  for(var i=0;i<stack.length;i++){
    var el=stack[i];
    if(!el) continue;
    if(widgetDrag && widgetDrag.el && widgetDrag.el.contains(el)) continue;
    var btn=el.closest && el.closest('.rail button[data-page]');
    if(btn) return btn.getAttribute('data-page');
  }
  return '';
}
function neighborPage(page, dir){
  var i=PAGES.indexOf(page);
  if(i<0) return '';
  var next=i+dir;
  return next>=0 && next<PAGES.length ? PAGES[next] : '';
}
function hideDragPageDrops(){
  ['dragPageTop','dragPageBottom'].forEach(function(id){
    var el=document.getElementById(id);
    if(!el) return;
    el.hidden=true;
    el.classList.remove('on','hot');
    el.removeAttribute('data-page');
  });
}
function paintDragPageDrop(id, page, edge){
  var el=document.getElementById(id);
  if(!el) return;
  if(!page){
    el.hidden=true;
    el.classList.remove('on','hot');
    el.removeAttribute('data-page');
    return;
  }
  el.hidden=false;
  el.classList.add('on');
  el.setAttribute('data-page', page);
  el.innerHTML='<span><small>'+(edge==='top'?'Previous page':'Next page')+'</small>'+escapeHtml(pageLabel(page))+'</span>';
}
function updateDragPageDrops(y){
  var d=widgetDrag;
  if(!d){ hideDragPageDrops(); return; }
  var topBand=Math.max(92, window.innerHeight*0.16);
  var bottomBand=Math.max(118, window.innerHeight*0.18);
  var showTop=y<=topBand;
  var showBottom=y>=window.innerHeight-bottomBand;
  paintDragPageDrop('dragPageTop', showTop?neighborPage(d.page, -1):'', 'top');
  paintDragPageDrop('dragPageBottom', showBottom?neighborPage(d.page, 1):'', 'bottom');
  var hot=dragPageDropAt(d.lastX, y);
  ['dragPageTop','dragPageBottom'].forEach(function(id){
    var el=document.getElementById(id);
    if(el) el.classList.toggle('hot', !!hot && el.getAttribute('data-page')===hot);
  });
}
function dragPageDropAt(x, y){
  var ids=['dragPageTop','dragPageBottom'], i, el, box;
  for(i=0;i<ids.length;i++){
    el=document.getElementById(ids[i]);
    if(!el || el.hidden || !el.classList.contains('on')) continue;
    box=el.getBoundingClientRect();
    if(x>=box.left-12 && x<=box.right+12 && y>=box.top-12 && y<=box.bottom+12) return el.getAttribute('data-page')||'';
  }
  if(widgetDrag){
    if(y<=Math.max(92, window.innerHeight*0.16)) return neighborPage(widgetDrag.page, -1);
    if(y>=window.innerHeight-Math.max(118, window.innerHeight*0.18)){
      var nav=navPageAt(x, y);
      if(nav) return '';
      return neighborPage(widgetDrag.page, 1);
    }
  }
  return '';
}
function carryDragToPage(page){
  var d=widgetDrag;
  if(!d || !page || page===d.page || PAGES.indexOf(page)<0) return;
  var from=d.page;
  liveTiles[from]=(liveTiles[from]||[]).filter(function(t){ return t.id!==d.id; });
  saveTiles(from);
  showTab(page);
  if(!liveTiles[page]) liveTiles[page]=loadTiles(page);
  liveTiles[page]=liveTiles[page].filter(function(t){ return t.id!==d.id; });
  var nextId=instanceIdFor(page, d.el);
  if(d.id!==nextId){
    var oldKey=from+':'+d.id, newKey=page+':'+nextId;
    if(tileNames[oldKey]){ tileNames[newKey]=tileNames[oldKey]; delete tileNames[oldKey]; try{ localStorage.setItem('canserver-tile-names', JSON.stringify(tileNames)); }catch(e){} }
    if(tileSignals[oldKey]){ tileSignals[newKey]=tileSignals[oldKey]; delete tileSignals[oldKey]; saveTileSignals(); }
    if(tileInfo[oldKey]){ tileInfo[newKey]=tileInfo[oldKey]; delete tileInfo[oldKey]; saveTileInfo(); }
    if(Object.prototype.hasOwnProperty.call(tileSecondary, oldKey)){ tileSecondary[newKey]=tileSecondary[oldKey]; delete tileSecondary[oldKey]; saveTileSecondary(); }
    d.el.setAttribute('data-widget', nextId);
    d.id=nextId;
  }
  moveWidgetNode(d.el, page);
  d.el.classList.add('dragging');
  var cols=boardColumns(page);
  d.w=Math.min(d.w, cols);
  d.h=Math.min(d.h, boardRows());
  liveTiles[page].push({id:d.id, w:d.w, h:d.h, x:0, y:0, home:d.el.getAttribute('data-home'), native:d.el.getAttribute('data-native')});
  d.page=page;
  d.items=copyTiles(liveTiles[page]);
  d.m=boardMetrics(page);
  d.x=0; d.y=0; d.tx=-1; d.ty=-1;
  d.before=orderKey(d.items);
  setCustomClass(page, true);
  renderTiles(from);
  renderTiles(page);
  applyTileNames();
}
function placeDraggedWidget(page, x, y){
  var d=widgetDrag;
  if(!d) return;
  var board=widgetBoard(page);
  if(!board) return;
  if(d.el.parentNode!==board) moveWidgetNode(d.el, page);
  var m=boardMetrics(page);
  d.m=m;
  var box=board.getBoundingClientRect();
  var left=x-box.left-d.offX, top=y-box.top-d.offY;
  var tx=Math.max(0, Math.min(m.cols-d.w, Math.round(left/(m.cw+m.gap))));
  var ty=Math.max(0, Math.min(m.rows-d.h, Math.round(top/(m.ch+m.gap))));
  var items=copyTiles(liveTiles[page]||[]);
  if(!items.some(function(t){ return t.id===d.id; })) items.push({id:d.id, w:d.w, h:d.h, x:tx, y:ty});
  var next=makeRoom(items, {id:d.id, w:d.w, h:d.h, x:tx, y:ty}, m.cols, m.rows, Math.max(m.maxRows, m.rows));
  liveTiles[page]=next||placed(items, m.cols);
}
function moveDrag(x, y){
  var d=widgetDrag;
  if(!d) return;
  d.lastX=x; d.lastY=y;
  d.el.style.left=(x-d.offX)+'px';
  d.el.style.top=(y-d.offY)+'px';
  updateDragPageDrops(y);
  if(dragPageDropAt(x, y)){
    if(d.hoverPage) clearDragHover();
    return;
  }
  var hover=navPageAt(x, y);
  if(hover && hover!==d.page){
    if(d.hoverPage!==hover){
      clearDragHover();
      d.hoverPage=hover;
      var btn=document.querySelector('.rail button[data-page="'+hover+'"]');
      if(btn) btn.classList.add('drop-target');
      d.hoverTimer=setTimeout(function(){
        if(!widgetDrag || widgetDrag.hoverPage!==hover) return;
        carryDragToPage(hover);
        clearDragHover();
        moveDrag(widgetDrag.lastX, widgetDrag.lastY);
      }, 380);
    }
    return;
  }
  if(d.hoverPage) clearDragHover();
  var page=d.page, m=d.m;
  var box=widgetBoard(page).getBoundingClientRect();
  var left=x-box.left-d.offX, top=y-box.top-d.offY;
  var fx=left/(m.cw+m.gap), fy=top/(m.ch+m.gap);
  if(Math.abs(fx-d.tx)<=0.6 && Math.abs(fy-d.ty)<=0.6) return;
  var tx=Math.max(0, Math.min(m.cols-d.w, Math.round(fx)));
  var ty=Math.max(0, Math.min(m.rows-d.h, Math.round(fy)));
  if(tx===d.tx && ty===d.ty) return;
  d.tx=tx;
  d.ty=ty;
  var next=(tx===d.x && ty===d.y) ? copyTiles(d.items)
    : makeRoom(d.items, {id:d.id, w:d.w, h:d.h, x:tx, y:ty}, m.cols, m.rows, Math.max(m.maxRows, m.rows));
  if(!next) return;
  liveTiles[page]=next;
  renderTiles(page);
}
function endDrag(x, y){
  var d=widgetDrag;
  if(!d) return;
  if(x!=null){ d.lastX=x; d.lastY=y; }
  updateDragPageDrops(d.lastY);
  var dropPage=dragPageDropAt(d.lastX, d.lastY) || navPageAt(d.lastX, d.lastY);
  hideDragPageDrops();
  clearDragHover();
  if(dropPage && dropPage!==d.page) carryDragToPage(dropPage);
  if(d.page!==d.origin){
    placeDraggedWidget(d.page, d.lastX, d.lastY);
    var home=d.el.getAttribute('data-home');
    var native=d.el.getAttribute('data-native');
    if(home && native && d.page!==home){
      var hidden=hiddenTiles(home).slice();
      if(hidden.indexOf(native)<0) hidden.push(native);
      if(!widgetState[home]) widgetState[home]={custom:true, items:[], pos:{}, hidden:hidden};
      else widgetState[home].hidden=hidden;
      if(liveTiles[home]) liveTiles[home]=liveTiles[home].filter(function(t){ return t.id!==native && t.native!==native; });
      saveTiles(home);
    }
    if(home && d.page===home){
      var back=hiddenTiles(home).filter(function(id){ return id!==native; });
      if(widgetState[home]) widgetState[home].hidden=back;
      d.el.setAttribute('data-widget', native);
      liveTiles[home]=(liveTiles[home]||[]).map(function(t){ if(t.id===d.id) t.id=native; return t; });
      d.id=native;
    }
    var custom=customWidgets.filter(function(w){ return w.id===native || w.id===d.id; })[0];
    if(custom){ custom.page=d.page; saveCustomWidgets(); }
  }
  widgetDrag=null;
  d.el.classList.remove('dragging');
  d.el.classList.add('dropping');
  d.el.style.left=d.el.style.top='';
  void d.el.offsetWidth;
  commitTiles(d.page, d.before);
  saveTiles(d.page);
  if(d.origin!==d.page) saveTiles(d.origin);
  renderTiles(d.page);
  setTimeout(function(){ d.el.classList.remove('dropping'); }, 260);
}
function startResize(page, el, axis, x, y){
  var m=boardMetrics(page);
  var id=el.getAttribute('data-widget');
  var items=copyTiles(liveTiles[page]);
  var me=items.filter(function(t){ return t.id===id; })[0];
  widgetResize={page:page, el:el, id:id, axis:axis, x:x, y:y, w:me.w, h:me.h,
    items:items, at:{x:me.x, y:me.y}, m:m, cellW:m.cw+m.gap, cellH:m.ch+m.gap,
    before:orderKey(items), blocked:''};
  el.classList.add('resizing');
}
function cellSteps(v){
  return (v<0?-1:1)*Math.floor(Math.abs(v)+0.65);
}
function moveResize(x, y){
  var r=widgetResize, page=r.page, m=r.m;
  var dx=(x-r.x)/r.cellW, dy=(y-r.y)/r.cellH;
  var w=r.w, h=r.h;
  if(r.axis==='side' || r.axis==='corner') w=Math.max(1, Math.min(boardColumns(page), r.w+cellSteps(dx)));
  if(r.axis==='top') h=Math.max(1, Math.min(boardRows(), r.h+cellSteps(-dy)));
  if(r.axis==='corner') h=Math.max(1, Math.min(boardRows(), r.h+cellSteps(dy)));
  var me=liveTiles[page].filter(function(t){ return t.id===r.id; })[0];
  if(me.w===w && me.h===h) return;
  if(w===r.w && h===r.h){
    liveTiles[page]=copyTiles(r.items);
    renderTiles(page);
    return;
  }
  // The top handle keeps the bottom edge still; the others keep the top-left corner still.
  var tx=Math.max(0, Math.min(r.at.x, m.cols-w));
  var ty=r.axis==='top' ? r.at.y+r.h-h : r.at.y;
  ty=Math.max(0, Math.min(ty, m.rows-h));
  var next=makeRoom(r.items, {id:r.id, w:w, h:h, x:tx, y:ty}, m.cols, Math.max(m.rows, ty+h), Math.max(m.maxRows, m.rows));
  if(!next){
    if(r.blocked!==w+'x'+h) editMessage('No room on this page');
    r.blocked=w+'x'+h;
    return;
  }
  liveTiles[page]=next;
  renderTiles(page);
}
function endResize(){
  var r=widgetResize;
  widgetResize=null;
  r.el.classList.remove('resizing');
  commitTiles(r.page, r.before);
  renderTiles(r.page);
}
function armWidget(node){
  if(!node || node.getAttribute('data-armed')) return;
  node.setAttribute('data-armed', '1');
  ['top','side','corner'].forEach(function(axis){
    var grip=document.createElement('div');
    grip.className='tile-grip '+axis;
    grip.setAttribute('data-axis', axis);
    grip.setAttribute('aria-hidden', 'true');
    node.appendChild(grip);
  });
  var del=document.createElement('button');
  del.type='button';
  del.className='tile-delete';
  del.setAttribute('aria-label', 'Remove widget');
  del.innerHTML='<svg viewBox="0 0 24 24"><path d="M6 6l12 12M18 6L6 18"/></svg>';
  del.addEventListener('click', function(ev){
    ev.preventDefault();
    ev.stopPropagation();
    if(!document.body.classList.contains('tile-edit')) return;
    var host=ev.currentTarget.closest('[data-widget]');
    if(host) deleteTile(currentTab(), host.getAttribute('data-widget'));
  });
  node.appendChild(del);
}
function setupBoard(page){
  var board=widgetBoard(page);
  if(!board || board.getAttribute('data-ready')) return;
  board.setAttribute('data-ready', '1');
  var nodes=board.querySelectorAll('[data-widget]');
  for(var i=0;i<nodes.length;i++){ stampWidgetHome(nodes[i], page); stampNativeMetric(nodes[i]); armWidget(nodes[i]); }
  liveTiles[page]=loadTiles(page);
  setCustomClass(page, true);
  syncWidgetVisibility(page);
  renderTiles(page);
  if(window.ResizeObserver) new ResizeObserver(function(){
    if(liveTiles[page]) renderTiles(page);
  }).observe(board);
}
registerCustomBoards();
mountCustomWidgets();
(function initWidgets(){
  var press=null, emptyTap=null, activeId=null;
  Object.keys(WIDGET_BOARDS).forEach(setupBoard);
  adoptSavedWidgets();
  Object.keys(WIDGET_BOARDS).forEach(function(page){
    if(!widgetBoard(page)) return;
    liveTiles[page]=loadTiles(page);
    syncWidgetVisibility(page);
    renderTiles(page);
  });
  function clearPress(){
    if(press) clearTimeout(press.timer);
    press=null;
  }
  function pickUp(){
    var p=press;
    press=null;
    window.tileClickBlocked=true;
    if(!enterTileEdit()) return;
    if(navigator.vibrate) navigator.vibrate(12);
    if(!p.el) return;
    var from=p.el.getBoundingClientRect();
    var fx=(p.lastX-from.left)/from.width, fy=(p.lastY-from.top)/from.height;
    var m=boardMetrics(p.page);
    var t=packTiles(liveTiles[p.page], m.cols).pos[p.el.getAttribute('data-widget')];
    if(!t) return;
    startDrag(p.page, p.el, fx*(t.w*m.cw+(t.w-1)*m.gap), fy*(t.h*m.ch+(t.h-1)*m.gap));
    moveDrag(p.lastX, p.lastY);
  }
  document.addEventListener('pointerdown', function(e){
    if(e.button>0 || widgetDrag || widgetResize || press) return;
    if(!e.target.closest || e.target.closest('.tile-edit-bar, .range-pop, button, input, select')) return;
    var editing=document.body.classList.contains('tile-edit');
    if(!editing) window.tileClickBlocked=false;
    var page=currentTab(), board=widgetBoard(page);
    if(!board || !e.target.closest('.content')) return;
    var el=e.target.closest('[data-widget]');
    if(!el || !board.contains(el)) el=null;
    activeId=e.pointerId;
    if(!el){
      if(editing) emptyTap={x:e.clientX, y:e.clientY};
      else press={page:page, el:null, x:e.clientX, y:e.clientY, lastX:e.clientX, lastY:e.clientY, timer:setTimeout(pickUp, 400)};
      return;
    }
    if(!editing){
      press={page:page, el:el, x:e.clientX, y:e.clientY, lastX:e.clientX, lastY:e.clientY, timer:setTimeout(pickUp, 400)};
      return;
    }
    e.preventDefault();
    var grip=e.target.closest('.tile-grip');
    if(grip){
      startResize(page, el, grip.getAttribute('data-axis'), e.clientX, e.clientY);
      return;
    }
    var box=board.getBoundingClientRect();
    startDrag(page, el, e.clientX-box.left-el.offsetLeft, e.clientY-box.top-el.offsetTop);
  });
  document.addEventListener('pointermove', function(e){
    if(e.pointerId!==activeId) return;
    if(press){
      press.lastX=e.clientX; press.lastY=e.clientY;
      if(Math.abs(e.clientX-press.x)>10 || Math.abs(e.clientY-press.y)>10) clearPress();
    }
    if(widgetDrag) moveDrag(e.clientX, e.clientY);
    else if(widgetResize) moveResize(e.clientX, e.clientY);
  });
  function release(e){
    if(e.pointerId!==activeId) return;
    clearPress();
    if(widgetDrag) endDrag(e.clientX, e.clientY);
    if(widgetResize) endResize();
    if(emptyTap && e.type==='pointerup' && Math.abs(e.clientX-emptyTap.x)<10 && Math.abs(e.clientY-emptyTap.y)<10) exitTileEdit();
    emptyTap=null;
    activeId=null;
  }
  document.addEventListener('pointerup', release);
  document.addEventListener('pointercancel', release);
  document.addEventListener('touchmove', function(e){
    if(widgetDrag || widgetResize) e.preventDefault();
  }, {passive:false});
  document.addEventListener('contextmenu', function(e){
    if(e.target.closest && e.target.closest('.content') && PAGES.indexOf(currentTab())>=0) e.preventDefault();
  });
  document.getElementById('tileEditDone').addEventListener('click', exitTileEdit);
  document.getElementById('tileEditReset').addEventListener('click', resetTileLayout);
  document.getElementById('tileEditAdd').addEventListener('click', openWidgetPop);
})();
document.getElementById('pagePop').addEventListener('click', function(ev){
  if(ev.target===this) closePagePop();
});
document.getElementById('pageClose').addEventListener('click', closePagePop);
document.getElementById('pageSave').addEventListener('click', createPage);
document.getElementById('pageName').addEventListener('keydown', function(ev){
  if(ev.key==='Enter'){ ev.preventDefault(); createPage(); }
});
document.getElementById('widgetPop').addEventListener('click', function(ev){
  if(ev.target===this) closeWidgetPop();
  var btn=ev.target.closest && ev.target.closest('[data-pick]');
  if(btn) addCustomWidget(btn.getAttribute('data-pick'));
});
document.getElementById('widgetClose').addEventListener('click', closeWidgetPop);
document.getElementById('widgetSignalSearch').addEventListener('input', function(){
  renderWidgetPick(this.value);
});
seedTripTiles();
applyTileNames();
applyTileInfo();
document.getElementById('tripReset').addEventListener('click', function(){
  resetTrip(lastLive?lastDash:null);
  if(lastLive) tick();
  else applyTileSignals(null, false);
});
paintFills(null, false);
setTestUi();
tick();
setInterval(tick, 250);
</script>
</body>
</html>

)HTML";

static void handleRoot() {
    server.sendHeader("Cache-Control", "no-store");
    server.send_P(200, "text/html", HOME_PAGE);
}

static String buildRefreshJson() {
    StaticJsonDocument<1536> doc;
    doc["UIspeed"] = UIspeed;
    doc["socAVE"] = socAVE;
    doc["battPower"] = battPower;
    doc["battAmps"] = battAmps;
    doc["battVolts"] = battVolts;
    doc["battTempPct"] = battTempPct;
    doc["nominalEnergyRemaining"] = nominalEnergyRemaining;
    doc["nominalFullPackEnergy"] = nominalFullPackEnergy;
    doc["expectedEnergyRemaining"] = expectedEnergyRemaining;
    doc["energyBuffer"] = energyBuffer;
    doc["minBattTemp"] = minBattTemp;
    doc["maxBattTemp"] = maxBattTemp;
    doc["batteryCoolTarget"] = batteryCoolTarget;
    doc["batteryHeatTarget"] = batteryHeatTarget;
    doc["maxRegen"] = maxRegen;
    doc["maxDischarge"] = maxDischarge;
    doc["rearTorque"] = rearTorque;
    doc["frontPower"] = frontPower;
    doc["rearPower"] = rearPower;
    doc["frontPowerLimit"] = frontPowerLimit;
    doc["rearPowerLimit"] = rearPowerLimit;
    doc["chargeLineCurrent"] = chargeLineCurrent;
    doc["chargeLinePower"] = chargeLinePower;
    doc["chargeLineVoltage"] = chargeLineVoltage;
    doc["frontInverterTemp"] = frontInverterTemp;
    doc["rearInverterTemp"] = rearInverterTemp;
    doc["tempCoolandBatInlet"] = tempCoolandBatInlet;
    doc["tempCoolandBatPTlet"] = tempCoolandBatPTlet;
    doc["coolantFlowBatActual"] = coolantFlowBatActual;
    doc["coolantFlowPTActual"] = coolantFlowPTActual;
    doc["cabin_temp"] = cabin_temp;
    doc["cabin_humidity"] = cabin_humidity;
    doc["displayOn"] = displayOn;
    doc["odometer"] = odometer;
    doc["masterUpTime"] = masterUpTime;
    doc["canAlive"] = canSeen && (millis() - lastCanMillis < 2000);
    String out;
    serializeJson(doc, out);
    return out;
}

static void handleRefresh() {
    server.send(200, "application/json", buildRefreshJson());
}

static void onMetricsWsEvent(uint8_t num, WStype_t type, uint8_t *payload, size_t length) {
    (void)payload;
    (void)length;
    if (type == WStype_CONNECTED) {
        String json = buildRefreshJson();
        metricsWs.sendTXT(num, json);
        lastMetricsPushMs = millis();
        Serial.print("webUi: WS client ");
        Serial.print(num);
        Serial.print(" from ");
        Serial.println(metricsWs.remoteIP(num));
    } else if (type == WStype_DISCONNECTED) {
        Serial.print("webUi: WS client ");
        Serial.print(num);
        Serial.println(" disconnected");
    }
}

static void pushMetricsWs() {
    if (metricsWs.connectedClients() <= 0) {
        return;
    }

    unsigned long now = millis();
    if ((now - lastMetricsPushMs) < METRICS_WS_PUSH_MS) {
        return;
    }

    // Push every ~100 ms while a client is connected so canAlive can drop
    // even when the other metric fields have not changed.
    String json = buildRefreshJson();
    metricsWs.broadcastTXT(json);
    lastMetricsPushMs = now;
}

static void handleWifiStatus() {
    bool connected = WiFi.status() == WL_CONNECTED;
    String json = "{";
    json += "\"apSsid\":\"" + String(WEB_AP_SSID) + "\",";
    json += "\"apIp\":\"" + WiFi.softAPIP().toString() + "\",";
    json += "\"staSsid\":\"" + jsonEscape(staSsid) + "\",";
    json += "\"staConfigured\":";
    json += staSsid.length() ? "true" : "false";
    json += ",\"staConnected\":";
    json += connected ? "true" : "false";
    json += ",\"staIp\":\"" + (connected ? WiFi.localIP().toString() : String("")) + "\",";
    json += "\"staMac\":\"" + WiFi.macAddress() + "\",";
    json += "\"rssi\":";
    json += connected ? String(WiFi.RSSI()) : "0";
    json += ",\"channel\":";
    json += String(WiFi.channel());
    json += ",\"hostname\":\"canserver\"";
    json += ",\"state\":\"";
    json += jsonEscape(staSsid.length() == 0 ? String("Not joined") : String(wifiStatusText(WiFi.status())));
    json += "\",\"error\":\"";
    json += jsonEscape(staError);
    json += "\"}";
    server.send(200, "application/json", json);
}

static void handleWifiJoin() {
    String ssid = server.hasArg("ssid") ? server.arg("ssid") : "";
    String pass = server.hasArg("pass") ? server.arg("pass") : "";
    ssid.trim();
    if (ssid.length() == 0) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"missing ssid\"}");
        return;
    }
    if (ssid.length() > 32 || pass.length() > 64) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"invalid ssid or password\"}");
        return;
    }
    saveHomeWifi(ssid, pass);
    staError = "";
    staJoinPending = true;
    Serial.print("webUi: saved home WiFi ");
    Serial.println(ssid);
    server.send(200, "application/json", "{\"ok\":true}");
}

static void handleWifiForget() {
    clearHomeWifi();
    staError = "";
    staJoinPending = false;
    staJoinStarted = 0;
    WiFi.disconnect(false);
    server.send(200, "application/json", "{\"ok\":true}");
}

bool webUiBegin() {
    Serial.println("webUi: starting SoftAP...");

    WiFi.persistent(false);
    WiFi.mode(WIFI_AP_STA);
    delay(100);

    // Disable modem sleep so the SSID stays visible to phones/iPads
    esp_err_t psErr = esp_wifi_set_ps(WIFI_PS_NONE);
    Serial.print("webUi: esp_wifi_set_ps => ");
    Serial.println((int)psErr);

    IPAddress apIP(WEB_AP_IP_A, WEB_AP_IP_B, WEB_AP_IP_C, WEB_AP_IP_D);
    IPAddress gateway(WEB_AP_IP_A, WEB_AP_IP_B, WEB_AP_IP_C, WEB_AP_IP_D);
    IPAddress subnet(255, 255, 255, 0);
    WiFi.softAPConfig(apIP, gateway, subnet);

    // channel 1, visible, max 4 clients
    bool apOk = WiFi.softAP(WEB_AP_SSID, WEB_AP_PASS, 1, 0, 4);
    delay(200);

    Serial.println("---------- WiFi SoftAP ----------");
    Serial.print("SSID: ");
    Serial.println(WEB_AP_SSID);
    Serial.print("PASS: ");
    Serial.println(WEB_AP_PASS);
    Serial.print("softAP() returned: ");
    Serial.println(apOk ? "OK" : "FAILED");
    Serial.print("AP IP: ");
    Serial.println(WiFi.softAPIP());
    Serial.print("AP MAC: ");
    Serial.println(WiFi.softAPmacAddress());
    Serial.println("--------------------------------");

    WiFi.setAutoReconnect(true);
    loadHomeWifi();
    startHomeWifi();
    startOta();

    server.on("/", HTTP_GET, handleRoot);
    server.on("/refresh", HTTP_GET, handleRefresh);
    server.on("/api/wifi", HTTP_GET, handleWifiStatus);
    server.on("/api/wifi", HTTP_POST, handleWifiJoin);
    server.on("/api/wifi/join", HTTP_GET, handleWifiJoin);
    server.on("/api/wifi/join", HTTP_POST, handleWifiJoin);
    server.on("/api/wifi/forget", HTTP_POST, handleWifiForget);

    server.enableDelay(false);
    server.begin();
    Serial.println("webUi: HTTP server on :80");

    metricsWs.begin();
    metricsWs.onEvent(onMetricsWsEvent);
    Serial.print("webUi: WebSocket server on :");
    Serial.println(WEB_WS_PORT);
    return apOk;
}

void webUiLoop() {
    // One client at a time. Poll a few times so a request that is still
    // arriving, or a refresh waiting behind tesLAX traffic, gets finished.
    for (int i = 0; i < 4; i++) {
        server.handleClient();
        metricsWs.loop();
    }
    if (otaStarted) {
        ArduinoOTA.handle();
    }
    serviceHomeWifi();
    pushMetricsWs();
}
