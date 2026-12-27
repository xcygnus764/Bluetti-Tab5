#include <sys/time.h>
// BLUETTI controller — M5Stack Tab5 (ESP32-P4), cyber dashboard.
//
// Landscape 1280x720 via LVGL software rotation of the native-portrait panel.
// Stage: TOUCH interaction on mock data (unit switch, panel cycle, AC/DC/LED
// toggle, long-press -> 4-up overview, STATS/SETUP/LIGHT screens).
// Live BLE data replaces the mock state in the next stage.
#include <cctype>
#include <cerrno>
#include <cstddef>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <algorithm>
#include <strings.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "bluetti_dpc.h"
#include "bluetti_mic.h"
#include "bluetti_wake.h"
#include "say_logic.h"
#include "bluetti_ble.h"
#include "bluetti_relay.h"
#include "bluetti_subfw.h"
#include "bluetti_c6.h"
#include "bluetti_crypto.h"
#include "bluetti_light.h"
#include "bluetti_modbus.h"
#include "bluetti_stats.h"
#include "bluetti_trend.h"
#include "bluetti_wifi.h"
#include "bluetti_web.h"
#include "bluetti_sound.h"
#include "bluetti_backup.h"
#include "bluetti_ota.h"
#include "bluetti_power.h"
#include "bluetti_speed.h"
#include "bluetti_obd.h"
#include "task_view.h"
#include "bluetti_weather.h"
#include "bluetti_remote.h"
#include "bluetti_tether.h"
#include "bluetti_dongle.h"
#include "bluetti_logsend.h"
#include "bluetti_camhold.h"
#include "bluetti_sdpath.h"
#include "bluetti_voice.h"
#include "bluetti_pcapp.h"
#include "qrcode.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_cpu.h"
#include "esp_memory_utils.h"
#include "esp_system.h"  // esp_restart() for the manual restore button
#include "esp_heap_caps.h"  // heap diagnostics (reboot-on-AC-off investigation)
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_pm.h"  // raise the DFS idle floor so the first touch after idle isn't slow

// DFS idle floor (MHz). The CPU still peaks at 360 under load; this is only how
// low it drops when idle. 40 = max power saving but the first touch after a long
// idle lags; 360 = always full speed (no saving). P4 accepts only certain steps,
// so the boot log prints whether this value took (160 is a good middle try).
#define CPU_MIN_MHZ 360
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "driver/i2c_master.h"
#include "lvgl.h"
#include "m5stack-tab5.hpp"

static const char *TAG = "bluetti_tab5";
using bluetti::Bytes;

// ---- colors ----
// Screen colours (SETUP > SCREEN COLOURS): 0 standard (cyber, dark), 1 bright
// text (for daylight; 1 is kept from the first two-step version), 2 light:
// white background with dark text, made by turning the dark palette over. Screens are
// rebuilt each time they are shown, so a change shows on the next screen.
static int g_hiCon = 0;      // the look on screen now
static int g_hiConUser = 0;  // the look chosen in SETUP (saved); the light sensor may show standard in the dark
// The camera light sensor is switched off for now: starting / stopping the
// camera froze the unit (INT_WDT) and, while it ran, the SD card and updates
// suffered. 1 turns it back on (SETUP > LIGHT SWITCH reappears).
#define ALS_FEATURE 1
static int g_alsEnable = ALS_FEATURE;  // camera light sensor (off for one boot after a freeze)
static int g_alsTh = 17;     // colour: reading at or below = dark look (0 = never; saved as alsth)
static int g_alsBriTh = 62;  // level: the reading at which the screen is at its normal level; below it the level
                             // goes down in a straight line to the dark level at 0 (0 = off: fixed level; alsfull)
// level 2 (light) uses the standard palette and turns it over in TC() below
#define HC3(a, b, c) (g_hiCon == 1 ? (c) : (a))  // normal / light, bright
#define C_BG 0x0A0E16
#define C_STATUS 0x17304A
#define C_SIDE 0x0D1824
#define C_TILE 0x0C1620
#define C_TILE_BD HC3(0x1D3A4A, 0, 0x2A5266)
#define C_PANEL 0x09131C
#define C_PANEL_BD HC3(0x24505F, 0, 0x33707F)
#define C_CYAN 0x2FE6D6
#define C_GREEN 0x3EF0A8
#define C_AMBER 0xF5B53A
#define C_GRAY 0x2B3B47
#define C_GRAYTX HC3(0x4A6675, 0x6C8896, 0x8FAAB8)
#define C_DIM HC3(0x5B7A8C, 0x82A0B0, 0xA9C5D3)
#define C_LABEL HC3(0x3B5A6B, 0x608090, 0x86A6B6)
#define C_LIGHT HC3(0xD6F3F0, 0xE6FAF8, 0xF4FFFE)
#define C_SKY HC3(0x9FD4DF, 0xB3E1EA, 0xC6EEF4)
// Every colour on the screens goes through TC(). In the light look (2) its
// lightness is turned over (dark backgrounds become near-white, light text
// becomes near-black, hue kept) and mid colours (accents, grey text) are
// pulled darker so they read on white.
static uint32_t lightOf(uint32_t c) {
  float r = ((c >> 16) & 255) / 255.f, g = ((c >> 8) & 255) / 255.f, b = (c & 255) / 255.f;
  float mx = fmaxf(r, fmaxf(g, b)), mn = fminf(r, fminf(g, b)), l = (mx + mn) / 2, h = 0, s = 0, d = mx - mn;
  if (d > 1e-4f) {
    s = l > 0.5f ? d / (2 - mx - mn) : d / (mx + mn);
    if (mx == r) h = (g - b) / d + (g < b ? 6 : 0);
    else if (mx == g) h = (b - r) / d + 2;
    else h = (r - g) / d + 4;
    h /= 6;
  }
  float L = 1 - l;
  if (L > 0.30f && L < 0.74f) L = 0.30f + (L - 0.30f) * 0.25f;  // accents and grey text: darker
  if (L >= 0.74f) s *= 0.6f;                                      // backgrounds: calmer tint
  auto hue = [](float p, float q, float t) {
    if (t < 0) t += 1;
    if (t > 1) t -= 1;
    if (t < 1.f / 6) return p + (q - p) * 6 * t;
    if (t < 0.5f) return q;
    if (t < 2.f / 3) return p + (q - p) * (2.f / 3 - t) * 6;
    return p;
  };
  float R = L, G = L, B = L;
  if (s > 1e-4f) {
    float q = L < 0.5f ? L * (1 + s) : L + s - L * s, p = 2 * L - q;
    R = hue(p, q, h + 1.f / 3);
    G = hue(p, q, h);
    B = hue(p, q, h - 1.f / 3);
  }
  return ((uint32_t)(R * 255 + 0.5f) << 16) | ((uint32_t)(G * 255 + 0.5f) << 8) | (uint32_t)(B * 255 + 0.5f);
}
// RAW(x): a colour used as written, not turned over (for colours picked for
// the light look itself)
#define RAW(x) (0x1000000u | (uint32_t)(x))
static inline lv_color_t TC(uint32_t c) {
  if (c & 0x1000000u) return lv_color_hex(c & 0xFFFFFF);
  return lv_color_hex(g_hiCon == 2 ? lightOf(c) : c);
}

// ---- mock unit state (replaced by live BLE data later) ----
struct Unit {
  char model[24];
  int soc;
  bool charging;
  float remainKWh;
  int tempC;
  int acInW, acOutW, dcInW, dcOutW;
  bool acOn, dcOn, ledOn;
  int leftMin, fullMin;
  int hourInWh, hourOutWh;
  int totalInWh, totalOutWh;
  int battCycles;
  int battHealth;  // percent
  int ledMode;     // 0 off, 1 cool, 2 warm, 3 SOS
  int packV;       // battery voltage, 0.01 V units
  int packI;       // battery current, 0.1 A units (signed)
  float calcPct;   // finer % from the energy estimate
};

// Empty until the registered units load (no sample figures on the boot screen:
// a screen that froze during start-up showed them as if they were real).
static Unit units[BLUETTI_MAX_UNITS] = {{"..."}};
static int numUnits = 1;  // highest registered slot + 1 (slots in between may be empty)
static int cur = 0;
// g_remote: -1 = a Tab5 unit (cur) is on screen, else CoreS3 k and its unit st as k * 100 + st.
static int g_remote = -1;
static unsigned g_remoteSig = 0;
static int remoteList(int *codes, int max);
static void showDpc();
static void showPeer();
static int panelMode = 0;  // 0=HOUR 1=TOTAL 2=BATT 3=CELL

// snapshot of what the dashboard last drew, so live updates only trigger a
// redraw when the *displayed* unit's visible values actually change.
static Unit g_dashShown;
static int g_dashShownCur = -1;
static int g_dashShownPanel = -1;

// units[i] mirror BLE link slot i.
static bool g_live_connected = false;  // is the *current* unit connected
static int g_screen = 0;               // 0 dashboard, 1 overview, 2 sub-screen
static const char *const WDAY_JA[7] = {"\xE6\x97\xA5", "\xE6\x9C\x88", "\xE7\x81\xAB", "\xE6\xB0\xB4", "\xE6\x9C\xA8", "\xE9\x87\x91", "\xE5\x9C\x9F"};  // 日月火水木金土
static int g_lang = 1;  // UI language: 1 Japanese (default), 0 English (SETUP > LANGUAGE)
static volatile bool g_fwNew = false;  // a newer firmware is published (set by the background OTA check)
static bool g_settingsActive = false;  // true while the SETTINGS screen is shown (SETUP again -> FIRMWARE)
// an auto-refreshing sub-screen (DEVICE/slot): rebuilt when link status changes
static void (*g_liveSub)() = nullptr;
// The screen now open, for a redraw when the light sensor changes the look
// (nullptr on screens with typing in progress or that show once).
static void (*g_lastShow)() = nullptr;
static void (*g_pendingShow)() = nullptr;  // set by a show function just before resetScreen()
static int g_subSig = -1;
// lightweight per-screen tick: runs every loop pass WITHOUT rebuilding the
// screen, so a screen with a live text field (the Wi-Fi password) can refresh
// status text in place. Cleared by resetScreen on every screen change.
static void (*g_screenTick)() = nullptr;
static bool liveUnit(int u) {
  bluetti_live_t L;
  bluetti_ble_get_live(u, &L);
  return L.connected;
}
// Normalise a model name to a lookup key. The name comes either from the
// model register (R110-115, e.g. "AC60") or, before the first poll, from the
// BLE advertised name, which is the model followed directly by a 13-digit
// serial ("AC602317000770463", "AORA 1002449001079965", "Elite 200 V2244...").
// So: drop a trailing 13-digit serial, drop spaces, upper-case.
//   "AORA 1002449001079965" -> "AORA100", "AORA30mini2639..." -> "AORA30MINI"
static void modelKey(const char *model, char *out, size_t n) {
  out[0] = 0;
  if (!model || n == 0) return;
  size_t len = strlen(model);
  size_t digits = 0;
  while (digits < len && isdigit((unsigned char)model[len - 1 - digits])) digits++;
  if (digits >= 13 && len > 13) len -= 13;  // strip the serial number
  size_t o = 0;
  for (size_t i = 0; i < len && o + 1 < n; i++) {
    unsigned char c = (unsigned char)model[i];
    if (c == ' ' || c == '_' || c == '-') continue;
    out[o++] = (char)toupper(c);
  }
  out[o] = 0;
}

static int capFor(const char *model);
// Model default capacity of a slot: the model read from the unit itself first.
// Names saved before the scan kept whole names can hold part of the serial
// ("AORA100mini2639..."), which the table does not know.
static int slotCapDef(int slot, const char *nm) {
  bluetti_live_t L;
  bluetti_ble_get_live(slot, &L);
  int c = L.model[0] ? capFor(L.model) : 0;
  return c ? c : capFor(nm);
}
static int capFor(const char *model) {
  // Rated capacities (Wh) by exact model key (see modelKey). Exact match, so
  // "AORA10" never catches "AORA100" and "AC60" never catches "AC600".
  // Per-unit override available on the DEVICE screen. 0 = unknown (AUTO).
  static const struct { const char *key; int wh; } T[] = {
    // --- AORA / Elite / Apex (V2) ---
    {"AORA300", 3014},     // 3014.4 Wh
    {"ELITE300", 3014},    // same unit as AORA 300 (CoreS3 table)
    {"ELITE200V2", 2074},  // Elite 200 V2 = AORA 200 V2: 2073.6 Wh (54 Ah)
    {"AORA200V2", 2074},
    {"AP300", 2765},       // Apex 300: 2764.8 Wh (51.2 V / 54 Ah)
    {"APEX300", 2765},
    {"AORA100", 1152},
    {"AORA100V2", 1024},   // 20 Ah
    {"AORA100MINI", 1005}, // 1004.8 Wh (3.2 V / 314 Ah)
    {"AORA80", 768},       // 24 Ah
    {"AORA30MINI", 288},
    {"AORA30V2", 288},     // 18 Ah
    {"AORA30", 288},       // in case the register omits "mini"
    {"AORA10", 128},
    {"PINA", 900},         // Pioneer Na: 900 Wh (30 Ah)
    {"HANDSFREE1", 269},   // 268.8 Wh (22.4 V / 12 Ah)
    {"HANDSFREE2", 512},   // 25.6 V / 20 Ah
    // --- AC / EB (V1 plaintext) ---
    {"AC60", 403},         // 403.2 Wh
    {"AC60P", 504},
    {"AC70", 768},         // 24 Ah
    {"AC2A", 205},         // 204.8 Wh (8 Ah)
    {"AC50B", 448},        // 20 Ah
    {"EB3A", 269},         // 268.8 Wh (12 Ah)
    {"AC180", 1152},
    {"AC240", 1536},       // 30 Ah
    {"AC200L", 2048},      // 40 Ah
    {"AC200MAX", 2048},    // 51.2 V / 40 Ah (name string not yet seen)
    {"AC500", 5120},
  };
  char k[32];
  modelKey(model, k, sizeof(k));
  for (const auto &e : T)
    if (strcmp(k, e.key) == 0) return e.wh;
  return 0;
}

// Effective capacity used for all remaining-Wh / time estimates:
// main (manual override, else model default) + expansion battery (0 = none).
// Expansion battery: 0 stored = AUTO (the default): the unit's own 21000
// report when it gives one, else the pack scan that runs by itself once per start.
static int g_expAuto[BLUETTI_MAX_UNITS];  // Wh found by the automatic pack scan (this start)
static int expAutoWh(int slot) {
  int w = bluetti_ble_exp21000_wh(slot);
  return w > 0 ? w : g_expAuto[slot];
}
static int effCap(int slot, const char *model) {
  int c = bluetti_ble_slot_cap_wh(slot);
  if (c == 0) c = capFor(model);  // 0 = AUTO
  int ex = bluetti_ble_slot_exp_wh(slot);
  if (ex == 0) ex = expAutoWh(slot);  // 0 = AUTO
  if (ex > 0) c += ex;
  return c;
}

// ---- per-unit energy integration (real hourly Wh, session total, remaining) ----
struct UEnergy {
  bool init;
  int64_t last;               // us of last integration step
  double totIn, totOut;       // cumulative Wh since the last full charge (persisted; reset at 100%)
  double hrIn[60], hrOut[60];  // one-minute buckets -> rolling last hour
  int bucket;
  int64_t bucketStart;
  double remWh;               // remaining-energy estimate (finer than integer SOC)
  double lastIn, lastOut;     // previous sample for the trapezoid (-1 = none yet)
  bool remValid;              // remWh has been seeded (from a full charge or the %)
  bool remEst;                // remWh is an estimate (seeded from %, or after a gap)
  int lastSoc;                // to detect the 0->100% transition (full-charge reset)
  int64_t initAt;             // us when integration started (for the hour-average fallback)
};
static UEnergy *en = nullptr;  // [BLUETTI_MAX_UNITS], in PSRAM (allocated first thing in app_main)
static int64_t en_lastSave[BLUETTI_MAX_UNITS];

// ---- lifetime TOTAL persistence (survives reboot; keyed by the slot's MAC) ----
// Stored per slot with the device MAC, so the running total follows that
// physical station and resets to 0 if a different device is registered there.
struct TotNv { char mac[20]; double in; double out; };
static void totalLoad(int i, double *in, double *out) {
  *in = 0; *out = 0;
  char mac[20];
  if (!bluetti_ble_get_mac(i, mac, sizeof(mac))) return;
  nvs_handle_t h;
  if (nvs_open("benergy", NVS_READONLY, &h) != ESP_OK) return;
  char key[8];
  snprintf(key, sizeof(key), "u%d", i);
  TotNv t;
  size_t sz = sizeof(t);
  if (nvs_get_blob(h, key, &t, &sz) == ESP_OK && sz == sizeof(t) && strcmp(t.mac, mac) == 0) {
    *in = t.in;
    *out = t.out;
  }
  nvs_close(h);
}
static void totalSave(int i) {
  char mac[20];
  if (!bluetti_ble_get_mac(i, mac, sizeof(mac))) return;
  nvs_handle_t h;
  if (nvs_open("benergy", NVS_READWRITE, &h) != ESP_OK) return;
  char key[8];
  snprintf(key, sizeof(key), "u%d", i);
  TotNv t;
  memset(&t, 0, sizeof(t));
  snprintf(t.mac, sizeof(t.mac), "%s", mac);
  t.in = en[i].totIn;
  t.out = en[i].totOut;
  nvs_set_blob(h, key, &t, sizeof(t));
  nvs_commit(h);
  nvs_close(h);
  en_lastSave[i] = esp_timer_get_time();
}

static void energyReset(UEnergy &e, int /*cap*/, int soc, int64_t now) {
  e.last = now;
  e.bucketStart = now;
  e.bucket = 0;
  for (int k = 0; k < 60; k++) { e.hrIn[k] = 0; e.hrOut[k] = 0; }
  e.lastIn = e.lastOut = -1;  // no previous sample for the trapezoid yet
  e.remValid = false;         // remWh re-seeds from the % on the next step
  e.remEst = false;
  e.lastSoc = soc;
  e.initAt = now;
  e.init = true;
}
// Energy model ported from CoreS3: count what actually goes in/out of the
// battery (reg100xV x reg101xA, direction from reg103 chgState); fall back to
// port watts + the standby setting when the pack values are unavailable;
// trapezoid integration; remaining seeds from the % until a full charge, resets
// to the rated capacity at 100%, and is NOT pulled back to the integer % after.
static void energyStep(int i, const bluetti_live_t &L, int cap) {
  UEnergy &e = en[i];
  int64_t now = esp_timer_get_time();
  if (!e.init) {
    totalLoad(i, &e.totIn, &e.totOut);  // resume lifetime totals for this device
    energyReset(e, cap, L.soc, now);
    en_lastSave[i] = now;
  }

  // full-charge handling (CoreS3): at each 0->100% transition the IN/OUT totals
  // restart and the remaining meter resets to the rated capacity.
  bool justFull = (L.soc >= 100 && e.lastSoc >= 0 && e.lastSoc < 100);
  if (justFull) {
    e.totIn = 0;
    e.totOut = 0;
    totalSave(i);  // persist the reset so it survives a reboot
  }
  if (cap > 0) {
    if (justFull) {
      e.remWh = cap;
      e.remValid = true;
      e.remEst = false;
    } else if (!e.remValid && L.soc > 0) {  // first REAL reading (skip the pre-poll soc=0)
      int s = L.soc > 100 ? 100 : L.soc;
      e.remWh = cap * s / 100.0f;
      e.remValid = true;
      e.remEst = (L.soc < 100);
    }
  }
  e.lastSoc = L.soc;

  // choose what to count: battery-side watts when the pack reports them,
  // otherwise the port watts plus the configured standby draw
  int win, wout;
  bool cellMode = L.packV > 0 && L.packI >= 0 && L.chgState >= 0 && L.chgState <= 2;
  if (cellMode) {
    int bw = (int)(L.packV / 100.0f * L.packI / 10.0f + 0.5f);
    if (L.chgState == 1) { win = bw; wout = 0; }  // charging
    else { win = 0; wout = bw; }                  // discharging / idle draw
  } else {
    int sb = (L.acOn ? bluetti_ble_slot_sb_ac(i) : 0) + (L.dcOn ? bluetti_ble_slot_sb_dc(i) : 0);
    win = L.acIn + L.dcIn;
    wout = L.acOut + L.dcOut + sb;
  }

  float dt_h = (now - e.last) / 3.6e9f;  // microseconds -> hours
  e.last = now;
  const float GAP_INTEG_H = 30.0f / 3600.0f;   // CoreS3 ENERGY_MAX_GAP_MS: integrate only across <=30 s
  const float GAP_EST_H = 300.0f / 3600.0f;    // >5 min missed -> mark the remaining an estimate
  if (dt_h > 0 && dt_h <= GAP_INTEG_H && e.lastIn >= 0) {
    float ei = (e.lastIn + win) * 0.5f * dt_h;   // trapezoid
    float eo = (e.lastOut + wout) * 0.5f * dt_h;
    int rolls = 0;
    while (now - e.bucketStart >= 60000000LL && rolls < 60) {
      e.bucketStart += 60000000LL;
      e.bucket = (e.bucket + 1) % 60;
      e.hrIn[e.bucket] = 0;
      e.hrOut[e.bucket] = 0;
      rolls++;
    }
    e.hrIn[e.bucket] += ei;
    e.hrOut[e.bucket] += eo;
    e.totIn += ei;
    e.totOut += eo;
    if (e.remValid) {
      e.remWh += ei - eo;
      if (cap > 0) {
        if (e.remWh < 0) e.remWh = 0;
        if (e.remWh > cap) e.remWh = cap;
      }
    }
  } else if (dt_h > GAP_EST_H) {
    if (e.remValid) e.remEst = true;  // missed a stretch: mark estimate, don't reset
  }
  e.lastIn = win;
  e.lastOut = wout;

  if (now - en_lastSave[i] >= 300000000LL) totalSave(i);  // persist lifetime totals every 5 min
}
static void energyClear(int i) {
  if (en[i].init) totalSave(i);  // flush lifetime totals on disconnect
  en[i].init = false;
}
// Recompute the remaining-energy meter from the current effective capacity and
// live SOC. Called after the user edits (or clears to AUTO) a unit's capacity,
// so the change shows immediately instead of waiting for the next SOC tick.
static void energyResyncCap(int i) {
  if (i < 0 || i >= BLUETTI_MAX_UNITS || !en[i].init) return;
  bluetti_live_t L;
  bluetti_ble_get_live(i, &L);
  int cap = effCap(i, L.model);  // main + expansion battery
  if (cap > 0) {  // restart the remaining meter from the station's % (like CoreS3 on a cap edit)
    int s = L.soc < 0 ? 0 : (L.soc > 100 ? 100 : L.soc);
    en[i].remWh = cap * s / 100.0f;
    en[i].remValid = true;
    en[i].remEst = (L.soc < 100);
    en[i].lastSoc = L.soc;
  }
}

// ---- time to full / empty (ported from CoreS3) ----
// Prefer the station's own estimate (reg104/105, chosen by reg103); when that
// is absent/out of range, compute from the last hour's average net power.
struct TimeEst {
  bool ok, station, charging, idle;
  float hours;
};
static TimeEst timeEstimate(int i, const bluetti_live_t &L, int cap) {
  TimeEst t = {false, false, false, false, 0};
  int stMin = L.chgState == 1 ? L.minFull : L.minEmpty;  // station's own figure
  if (L.chgState >= 0 && L.chgState <= 2 && stMin > 0 && stMin < 65535) {
    t.ok = t.station = true;
    t.charging = (L.chgState == 1);
    t.idle = (L.chgState == 0);
    t.hours = stMin / 60.0f;
    return t;
  }
  if (i < 0 || i >= BLUETTI_MAX_UNITS || !en[i].init || cap <= 0) return t;
  int64_t now = esp_timer_get_time();
  int mins = (int)((now - en[i].initAt) / 60000000LL);  // minutes of data gathered
  if (mins > 60) mins = 60;
  if (mins < 5) return t;  // just connected: wait for a few minutes of data
  float rem = en[i].remValid ? (float)en[i].remWh : (L.soc >= 0 ? L.soc * cap / 100.0f : -1);
  if (rem < 0) return t;
  if (rem > cap) rem = cap;
  // Average over the last 10 minutes, not the hour: with a whole hour, a load
  // switched on 20 min ago still showed less than half its weight (EB3A:
  // station 0.9 h, Tab5 2:32). The current minute counts by how far it has run.
  int n = mins < 10 ? mins : 10;
  double eOut = 0, eIn = 0;
  for (int k = 0; k <= n; k++) {
    int b = (en[i].bucket - k + 60) % 60;
    eOut += en[i].hrOut[b];
    eIn += en[i].hrIn[b];
  }
  float spanMin = n + (float)((now - en[i].bucketStart) % 60000000LL) / 60000000.0f;
  float netW = (float)(eOut - eIn) * 60.0f / spanMin;  // +ve = discharging
  t.ok = true;
  if (netW > 1.0f) {
    t.hours = rem / netW;  // discharging: time to empty
  } else if (netW < -1.0f) {
    t.charging = true;
    t.hours = (cap - rem) / (-netW);  // charging: time to full
  } else {
    t.idle = true;
  }
  return t;
}
// /api/unit for another Tab5: all that its single-unit screen shows
int ui_unit_json(int st, char *b, int n) {
  const int i = st - 1;
  EXT_RAM_BSS_ATTR static bluetti_live_t L;  // the link's task only
  if (i < 0 || i >= BLUETTI_MAX_UNITS) return snprintf(b, n, "{\"ok\":false}");
  bluetti_ble_get_live(i, &L);
  const Unit u = units[i];
  const int cap = effCap(i, L.model);
  const TimeEst te = L.isCharger ? TimeEst{} : timeEstimate(i, L, cap);
  const bool cg = L.isCharger;
  return snprintf(b, n,
                  "{\"ok\":true,\"st\":%d,\"model\":\"%s\",\"connected\":%s,\"soc\":%d,\"temp\":%d,\"acIn\":%d,\"acOut\":%d,\"dcIn\":%d,\"dcOut\":%d,"
                  "\"ac\":%d,\"dc\":%d,\"hasLed\":%d,\"led\":%d,\"remWh\":%d,\"calcPct10\":%d,\"hourIn\":%d,\"hourOut\":%d,\"totIn\":%d,\"totOut\":%d,"
                  "\"packV\":%d,\"packI\":%d,\"chg\":%d,\"capWh\":%d,\"tlOk\":%d,\"tlSt\":%d,\"tlChg\":%d,\"tlIdle\":%d,\"tlMin\":%d}",
                  st, L.model, L.connected ? "true" : "false", L.soc, L.tempC, cg ? 0 : L.acIn, cg ? 0 : L.acOut,
                  cg ? (L.cgAltW > 0 ? L.cgAltW : 0) + L.cgSolarW : L.dcIn, cg ? (L.cgOutW > 0 ? L.cgOutW : 0) : L.dcOut, cg ? -1 : (int)L.acOn, cg ? -1 : (int)L.dcOn,
                  cg ? 0 : 1, L.ledMode, cg ? -1 : (int)(u.remainKWh * 1000), cg ? -1 : (int)(u.calcPct * 10), u.hourInWh, u.hourOutWh, u.totalInWh, u.totalOutWh,
                  L.packV, L.packI, L.chgState, cap, (int)te.ok, (int)te.station, (int)te.charging, (int)te.idle, (int)(te.hours * 60));
}
static void hmText(float h, char *b, size_t n) {  // 6.33 -> "6:20", 41.5 -> "1d 18", huge -> ">99d"
  if (h >= 24.0f) {
    int hh = (int)(h + 0.5f);
    if (hh >= 100 * 24) { snprintf(b, n, ">99d"); return; }
    snprintf(b, n, "%dd %d", hh / 24, hh % 24);
    return;
  }
  int m = (int)(h * 60 + 0.5f);
  snprintf(b, n, "%d:%02d", m / 60, m % 60);
}

// ---- accessors for the web / Siri module (bluetti_web.cpp) ----
// Called from the httpd task; these only touch plain globals, never LVGL.
static volatile bool g_uiDirty = false;  // request a dashboard rebuild from the UI loop
static volatile long g_pendingEpoch = 0;  // clock to apply (UTC epoch) from the UI loop
// After an AC/DC tap, hold the optimistic button state until this time so a fast
// read-back (focus polling is now ~0.6s) doesn't flip the button back before the
// station has actually switched (it takes ~1-2s). Released early once the station
// agrees, or when the grace expires (so a failed command still shows reality).
static int64_t g_acHold[BLUETTI_MAX_UNITS] = {0};
static int64_t g_dcHold[BLUETTI_MAX_UNITS] = {0};
static int g_statsPeriod = 0;  // stats screen: 0 day, 1 month, 2 year
static int g_statsDetail = 0;  // stats screen: 0 three graphs, 1 SOC, 2 power, 3 energy alone
static int g_statsOffset = 0;  // stats screen: 0 = current period, -1 = previous day/month/year
static bool g_webStarted = false;         // web / Siri server started once Wi-Fi is up
// ---- heap diagnostics (reboot-on-AC-off investigation) ----
// Internal RAM is the tight pool on the P4 (BLE x2 + LVGL + esp-hosted). If a
// slow leak/fragmentation is behind the AC-off reboot, free/largest-block will
// trend down over hours and be low on the line just before a crash.
static void heapInfo(unsigned &freeKB, unsigned &maxKB) {
  freeKB = (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
  maxKB  = (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024);
}

// ---- operation history -> /sdcard/EVENTS.TXT ----
// Who switched what, and when: requests from the screen / browser / Siri, and
// changes seen on the station itself (its own buttons or the official app).
// Events are queued from any task and written by the UI loop (eventsFlush).
struct UiEvent {
  int8_t unit;  // 0-based, -1 = not about one unit
  char text[200];  // a black box line is long
  char src[12];
};
static QueueHandle_t g_evQ = nullptr;
static volatile TickType_t g_cmdAt[BLUETTI_MAX_UNITS][3] = {};  // tick of our last AC / DC / LIGHT request
static volatile bool g_cmdSet[BLUETTI_MAX_UNITS][3] = {};
extern "C" void ui_event(int unit, const char *text, const char *src) {
  if (!g_evQ) return;
  UiEvent e;
  e.unit = (int8_t)unit;
  snprintf(e.text, sizeof(e.text), "%s", text ? text : "");
  snprintf(e.src, sizeof(e.src), "%s", src ? src : "");
  xQueueSend(g_evQ, &e, 0);
}
// Light mode names: EB3A has low / high instead of cool / warm.
static const char *ledName(int unit, int mode) {
  static const char *const std4[4] = {"OFF", "COOL", "WARM", "SOS"};
  static const char *const eb3a[4] = {"OFF", "LOW", "HIGH", "SOS"};
  bool lh = false;
  if (unit >= 0 && unit < BLUETTI_MAX_UNITS) {
    char nm[24] = {0};
    bluetti_ble_slot_name(unit, nm, sizeof(nm));
    lh = strncmp(nm, "EB3A", 4) == 0;
  }
  return (lh ? eb3a : std4)[mode & 3];
}
// which: 0 AC, 1 DC, 2 built-in light (value = mode 0-3)
extern "C" void ui_event_output(int unit, int which, int value, const char *src) {
  if (unit < 0 || unit >= BLUETTI_MAX_UNITS || which < 0 || which > 2) return;
  g_cmdAt[unit][which] = xTaskGetTickCount();
  g_cmdSet[unit][which] = true;
  char t[40];
  if (which == 2) snprintf(t, sizeof(t), "LIGHT %s request", ledName(unit, value));
  else snprintf(t, sizeof(t), "%s %s request", which == 0 ? "AC" : "DC", value ? "ON" : "OFF");
  ui_event(unit, t, src);
}
// Was the change we just saw on the station asked for by us a moment ago?
static bool evOurs(int unit, int which) {
  if (!g_cmdSet[unit][which]) return false;
  return xTaskGetTickCount() - g_cmdAt[unit][which] < pdMS_TO_TICKS(15000);
}
// Compare the station's reported state with the last one and log what changed.
static void eventsObserve(int i, const bluetti_live_t &L) {
  static int8_t pConn[BLUETTI_MAX_UNITS] = {0};
  static int8_t pAc[BLUETTI_MAX_UNITS], pDc[BLUETTI_MAX_UNITS], pLed[BLUETTI_MAX_UNITS];
  bool have = L.connected && L.model[0];  // first poll done, so the states are real
  char t[40];
  if (!have) {
    if (pConn[i]) ui_event(i, "disconnected", "");
    pConn[i] = 0;
    return;
  }
  if (!pConn[i]) {  // just connected: note the starting state, nothing "changed"
    pConn[i] = 1;
    pAc[i] = L.acOn;
    pDc[i] = L.dcOn;
    pLed[i] = (int8_t)L.ledMode;
    snprintf(t, sizeof(t), "connected %.10s AC %s DC %s", L.model, L.acOn ? "ON" : "OFF", L.dcOn ? "ON" : "OFF");
    ui_event(i, t, "");
    return;
  }
  if (pAc[i] != (int8_t)L.acOn) {
    pAc[i] = L.acOn;
    snprintf(t, sizeof(t), "AC is %s", L.acOn ? "ON" : "OFF");
    ui_event(i, t, evOurs(i, 0) ? "" : "station");
  }
  if (pDc[i] != (int8_t)L.dcOn) {
    pDc[i] = L.dcOn;
    snprintf(t, sizeof(t), "DC is %s", L.dcOn ? "ON" : "OFF");
    ui_event(i, t, evOurs(i, 1) ? "" : "station");
  }
  if (pLed[i] != (int8_t)L.ledMode) {
    pLed[i] = (int8_t)L.ledMode;
    snprintf(t, sizeof(t), "LIGHT is %s", ledName(i, L.ledMode));
    ui_event(i, t, evOurs(i, 2) ? "" : "station");
  }
}

extern "C" int ui_active_unit(void) { return cur; }
extern "C" void ui_set_active_unit(int i) {
  if (i >= 0 && i < BLUETTI_MAX_UNITS && bluetti_ble_slot_valid(i)) {
    cur = i;
    g_remote = -1;
    g_dashShownCur = -1;  // redraw, even when cur stays (a child's unit was on screen)
    g_uiDirty = true;
  }
}
// a CoreS3 child's unit on screen (code = k * 100 + st), -1 = a Tab5 unit
extern "C" int ui_active_remote(void) { return g_remote; }
extern "C" void ui_set_active_remote(int code) {
  g_remote = code;
  g_remoteSig = 0;  // redraw the single-unit screen with it
  g_uiDirty = true;
}
// the next unit, as the station button: the Tab5's units, then the children's.
// Returns the Tab5 unit index, or 1000 + code for a child's unit, -1 if none.
extern "C" int ui_next_unit(void) {
  int order[BLUETTI_MAX_UNITS + DPC_MAX * DPC_UNITS];
  int n = 0;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++)
    if (bluetti_ble_slot_valid(i)) order[n++] = i;
  int rc[DPC_MAX * DPC_UNITS];
  int nr = remoteList(rc, DPC_MAX * DPC_UNITS);
  for (int j = 0; j < nr; j++) order[n++] = 1000 + rc[j];
  if (n == 0) return -1;
  int here = g_remote >= 0 ? 1000 + g_remote : cur, pos = -1;
  for (int j = 0; j < n; j++)
    if (order[j] == here) pos = j;
  int nx = order[(pos + 1) % n];
  if (nx >= 1000) ui_set_active_remote(nx - 1000);
  else ui_set_active_unit(nx);
  return nx;
}
extern "C" float ui_remwh(int i) {
  if (i < 0 || i >= BLUETTI_MAX_UNITS || !en[i].init) return -1.0f;
  return (float)en[i].remWh;
}
extern "C" void ui_set_clock_epoch(long epoch) { g_pendingEpoch = epoch; }

// Pull every slot's BLE snapshot into units[]. Returns true if anything changed.
static bool applyLive() {
  bool changed = false;
  int count = 0, first = -1, totalIn = 0, totalOut = 0;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    bool d = bluetti_ble_dirty_take(i);
    if (d) changed = true;
    bluetti_live_t L;
    bluetti_ble_get_live(i, &L);
    if (L.present) {
      count = i + 1;
      if (first < 0) first = i;
    }
    eventsObserve(i, L);
    if (L.connected) {
      // standby power (per slot) is counted in the totals while AC / DC is on
      int sb = (L.acOn ? bluetti_ble_slot_sb_ac(i) : 0) + (L.dcOn ? bluetti_ble_slot_sb_dc(i) : 0);
      totalIn += L.acIn + L.dcIn;
      totalOut += L.acOut + L.dcOut + sb;
      // soc>0 skips the pre-first-poll 0 reading that would dent the SOC chart
      // and min-SOC; a real station reports a nonzero SOC.
      if (d && L.soc > 0) bluetti_trend_sample(i, L.soc, L.acIn + L.dcIn, L.acOut + L.dcOut + sb);
    } else {
      energyClear(i);  // integrator restarts fresh on reconnect
    }
    if (!L.present) continue;
    Unit &u = units[i];
    // present-but-not-yet-polled slots clear the boot mock and show "..."
    if (L.model[0]) snprintf(u.model, sizeof(u.model), "%s", L.model);
    else { char nm[24]; bluetti_ble_slot_name(i, nm, sizeof(nm)); snprintf(u.model, sizeof(u.model), "%s", nm[0] ? nm : "..."); }  // fall back to the registered (device_id-resolved) name, e.g. AC240
    u.soc = L.soc;
    u.charging = (L.chgState == 1);
    u.tempC = (L.tempC > -100) ? L.tempC : 0;
    u.acInW = L.acIn;
    u.acOutW = L.acOut;
    u.dcInW = L.dcIn;
    u.dcOutW = L.dcOut;
    // Keep the optimistic AC/DC state during the post-tap grace window, unless the
    // station already agrees — so the button doesn't blink while it switches.
    int64_t nowh = esp_timer_get_time();
    if (g_acHold[i] && nowh < g_acHold[i] && L.acOn != u.acOn) { /* hold optimistic */ }
    else { g_acHold[i] = 0; u.acOn = L.acOn; }
    if (g_dcHold[i] && nowh < g_dcHold[i] && L.dcOn != u.dcOn) { /* hold optimistic */ }
    else { g_dcHold[i] = 0; u.dcOn = L.dcOn; }
    u.ledOn = L.ledOn;
    u.ledMode = L.ledMode;
    u.packV = L.packV;
    u.packI = L.packI;
    u.leftMin = L.minEmpty;
    u.fullMin = L.minFull;
    int cap = effCap(i, L.model);  // main (override/default) + expansion battery
    if (L.connected) {
      energyStep(i, L, cap);
      double hi = 0, ho = 0;
      for (int k = 0; k < 60; k++) { hi += en[i].hrIn[k]; ho += en[i].hrOut[k]; }
      u.hourInWh = (int)(hi + 0.5);
      u.hourOutWh = (int)(ho + 0.5);
      u.totalInWh = (int)(en[i].totIn + 0.5f);
      u.totalOutWh = (int)(en[i].totOut + 0.5f);
      // until the integrator is seeded (remValid), show the %-based estimate so
      // REMAIN never flashes 0 Wh on connect / before the model/capacity is known
      if (en[i].remValid) {
        u.remainKWh = en[i].remWh / 1000.0f;
        u.calcPct = cap > 0 ? en[i].remWh / cap * 100.0f : L.soc;
      } else {
        u.remainKWh = cap ? cap * (L.soc / 100.0f) / 1000.0f : 0;
        u.calcPct = L.soc;
      }
    } else {
      u.remainKWh = cap ? cap * (L.soc / 100.0f) / 1000.0f : 0;
      u.calcPct = L.soc;
    }
  }
  numUnits = count > 0 ? count : 1;
  if (first >= 0 && !bluetti_ble_slot_valid(cur)) cur = first;
  if (cur >= numUnits) cur = 0;
  bluetti_live_t cl;
  bluetti_ble_get_live(cur, &cl);
  g_live_connected = cl.connected;
  if (changed) bluetti_stats_sample(totalIn, totalOut);
  return changed;
}

// ---- formatting (auto kW / kWh over 1000) ----
static void fmtW(char *b, size_t n, int w) {
  if (w >= 1000 || w <= -1000)
    snprintf(b, n, "%.2f kW", w / 1000.0);
  else
    snprintf(b, n, "%d W", w);
}
static void fmtWh(char *b, size_t n, int wh) {
  snprintf(b, n, "%d Wh", wh);  // main screen: always Wh (no kWh)
}

// ---- tiny widget helpers ----
static lv_obj_t *panel(lv_obj_t *parent, int x, int y, int w, int h, uint32_t bg, uint32_t bd) {
  lv_obj_t *p = lv_obj_create(parent);
  lv_obj_set_pos(p, x, y);
  lv_obj_set_size(p, w, h);
  lv_obj_set_style_bg_color(p, TC(bg), 0);
  lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(p, TC(bd), 0);
  lv_obj_set_style_border_width(p, 1, 0);
  lv_obj_set_style_radius(p, 8, 0);
  lv_obj_set_style_pad_all(p, 0, 0);
  lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
  return p;
}
// ---- UI language ----
// The screens are written in English; with Japanese chosen (the default) each
// label's text is looked up in ui_lang.h: exact texts, then the formats with
// %d / %s (the English output is matched against the format and the pieces
// go into the Japanese one). Text with Japanese characters is drawn with the
// M PLUS fonts (only the glyphs used), which fall back to Montserrat for the rest.
#include "ui_lang.h"
LV_FONT_DECLARE(font_jp14);
LV_FONT_DECLARE(font_jp20);
LV_FONT_DECLARE(font_jp28);
LV_FONT_DECLARE(font_jp48);
static int trCmp(const void *a, const void *b) { return strcmp((const char *)a, *(const char *const *)b); }
// does s fit the format f? pieces go to cs / cl (at most 8)
static bool trMatch(const char *f, const char *s, const char **cs, int *cl, int k) {
  while (*f) {
    if (*f == '%') {
      if (f[1] == '%') {
        if (*s != '%') return false;
        f += 2;
        s++;
        continue;
      }
      const char *e = f + 1;
      while (*e && !strchr("diouxXfeEgGcsp", *e)) e++;
      if (!*e || k >= 8) return false;
      char conv = *e++;
      bool num = conv != 's' && conv != 'c' && conv != 'p';
      for (const char *q = s + (num ? 1 : 0);; q++) {
        if (q > s && num) {
          char c = q[-1];
          if (!((c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+' || c == ' ')) return false;
        }
        cs[k] = s;
        cl[k] = (int)(q - s);
        if (trMatch(e, q, cs, cl, k + 1)) return true;
        if (!*q) return false;
      }
    }
    if (*f != *s) return false;
    f++;
    s++;
  }
  return *s == 0;
}
static const char *tr(const char *t, char *buf, size_t n) {
  if (!g_lang || !t || !t[0]) return t;
  const char *const *hit = (const char *const *)bsearch(t, TR_EN, sizeof(TR_EN) / sizeof(TR_EN[0]), sizeof(TR_EN[0]), trCmp);
  if (hit) return TR_JA[hit - TR_EN];
  if (!strchr(t, ' ') && !strchr(t, ':') && strlen(t) < 3) return t;
  for (size_t i = 0; i < sizeof(TRF_EN) / sizeof(TRF_EN[0]); i++) {
    const char *cs[8];
    int cl[8];
    if (!trMatch(TRF_EN[i], t, cs, cl, 0)) continue;
    size_t o = 0;
    int k = 0;
    for (const char *f = TRF_JA[i]; *f && o + 1 < n; f++) {
      if (*f == '%') {
        if (f[1] == '%') { buf[o++] = '%'; f++; continue; }
        while (f[1] && !strchr("diouxXfeEgGcsp", *f)) f++;
        const char *pc = cs[k];
        int pl = cl[k];
        if (*f == 's' && pl > 0 && pl < 64) {  // a word put into the text ("password is set"): translate it too
          char w[64];
          memcpy(w, pc, pl);
          w[pl] = 0;
          const char *const *h2 = (const char *const *)bsearch(w, TR_EN, sizeof(TR_EN) / sizeof(TR_EN[0]), sizeof(TR_EN[0]), trCmp);
          if (h2) { pc = TR_JA[h2 - TR_EN]; pl = (int)strlen(pc); }
        }
        for (int j = 0; j < pl && o + 1 < n; j++) buf[o++] = pc[j];
        k++;
        continue;
      }
      buf[o++] = *f;
    }
    buf[o] = 0;
    return buf;
  }
  return t;
}
// the Japanese font of the same size, for text that has Japanese in it
static const lv_font_t *trFont(const lv_font_t *f, const char *t) {
  bool jp = false;
  for (const char *c = t; *c; c++)
    if ((unsigned char)*c >= 0x80) { jp = true; break; }
  if (!jp) return f;
  if (f == &lv_font_montserrat_14) return &font_jp14;
  if (f == &lv_font_montserrat_20) return &font_jp20;
  if (f == &lv_font_montserrat_28) return &font_jp28;
  if (f == &lv_font_montserrat_48) return &font_jp48;
  return f;
}
// set a label's text (translated) and the font that can draw it
static void setTxt(lv_obj_t *l, const char *t, const lv_font_t *base) {
  char b[256];
  const char *s = tr(t, b, sizeof(b));
  lv_label_set_text(l, s);
  lv_obj_set_style_text_font(l, trFont(base, s), 0);
}
static lv_obj_t *lbl(lv_obj_t *parent, const char *t, uint32_t color, const lv_font_t *font, int x, int y) {
  lv_obj_t *l = lv_label_create(parent);
  char b[256];
  t = tr(t, b, sizeof(b));
  lv_label_set_text(l, t);
  font = trFont(font, t);
  lv_obj_set_style_text_color(l, TC(color), 0);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_align(l, LV_ALIGN_TOP_LEFT, x, y);
  return l;
}
// make an object tappable and attach a handler
// Screen speed, shown on the FIRMWARE screen: from touching a button until its
// screen starts to build (the finger has to lift first), then until it is drawn.
static struct {
  int64_t press, build, refr;          // us; 0 = none pending. refr = drawing started
  int wait, draw, waitMax, drawMax;    // ms
  int otherMax;                        // longest pass of the main loop outside LVGL
  int rebuilds;
  int64_t since;
} g_perf;
static void perfBuild() {  // a screen is being rebuilt
  g_perf.rebuilds++;
  if (g_perf.press) g_perf.build = esp_timer_get_time();
}
static void perfStart(lv_event_t *) { g_perf.refr = esp_timer_get_time(); }
static void perfDrawn(lv_event_t *) {  // LVGL finished drawing
  if (!g_perf.build) return;
  g_perf.wait = (int)((g_perf.build - g_perf.press) / 1000);
  g_perf.draw = (int)((esp_timer_get_time() - g_perf.build) / 1000);
  ESP_LOGI(TAG, "speed: touch %d + build %d + draw %d ms, other max %d, CoreS3 %s", g_perf.wait,
           (int)((g_perf.refr - g_perf.build) / 1000), (int)((esp_timer_get_time() - g_perf.refr) / 1000), g_perf.otherMax,
           bluetti_relay_up() ? "on" : "off");
  g_perf.press = g_perf.build = 0;
  if (g_perf.wait < 3000 && g_perf.wait > g_perf.waitMax) g_perf.waitMax = g_perf.wait;
  if (g_perf.draw > g_perf.drawMax) g_perf.drawMax = g_perf.draw;
}
static void onTapSound(lv_event_t *) {
  g_perf.press = esp_timer_get_time();
  g_perf.build = 0;
  bluetti_sound_tap();
}
// clk: clickable + handler, PLUS a press-down tap beep (general button feedback)
static void clk(lv_obj_t *o, lv_event_cb_t cb, lv_event_code_t code, void *data) {
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(o, cb, code, data);
  lv_obj_add_event_cb(o, onTapSound, LV_EVENT_PRESSED, nullptr);
}
// Menu and BACK buttons: change the screen at the touch itself, without waiting
// for the finger to lift. What appears under the finger is not pressed.
static void onFastHold(lv_event_t *) {
  if (lv_indev_t *in = lv_indev_active()) lv_indev_wait_release(in);
}
static void clkFast(lv_obj_t *o, lv_event_cb_t cb, void *data) {
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(o, onTapSound, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(o, onFastHold, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(o, cb, LV_EVENT_PRESSED, data);  // last: it deletes the button
}
// clkq: clickable + handler only, no tap (for buttons that play their own sound)
static void clkq(lv_obj_t *o, lv_event_cb_t cb, lv_event_code_t code, void *data) {
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(o, cb, code, data);
}

static void tile(lv_obj_t *parent, int x, int y, int w, int h, const char *label, const char *value,
                 uint32_t valColor) {
  lv_obj_t *t = panel(parent, x, y, w, h, C_TILE, C_TILE_BD);
  lbl(t, label, C_LABEL, &lv_font_montserrat_28, 14, 12);
  // value: one size larger (48) and right-aligned
  lv_obj_t *v = lbl(t, value, valColor, &lv_font_montserrat_48, 0, 0);
  lv_obj_align(v, LV_ALIGN_TOP_RIGHT, -14, 44);
}
// A PRIUS tile with this drive's highest / lowest in small print at the top right.
static void tilePk(lv_obj_t *parent, int x, int y, int w, int h, const char *label, const char *value,
                   uint32_t valColor, const char *hi, const char *lo) {
  tile(parent, x, y, w, h, label, value, valColor);
  if (!hi || !hi[0]) return;
  char t[24];
  snprintf(t, sizeof(t), "H %s", hi);
  lv_obj_t *a = lbl(parent, t, C_DIM, &lv_font_montserrat_14, 0, 0);
  lv_obj_align(a, LV_ALIGN_TOP_RIGHT, -(1280 - x - w) - 12, y + 8);
  snprintf(t, sizeof(t), "L %s", lo);
  lv_obj_t *b = lbl(parent, t, C_DIM, &lv_font_montserrat_14, 0, 0);
  lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -(1280 - x - w) - 12, y + 26);
}

// ---- screens ----
// Failed connect attempts in a row before a unit is shown as "BUSY?" (another device holds it).
static const int CONNFAIL_HINT = 4;
static void showDashboard();
static void showOverview();
static void showLight();
static void showPrius();
static void showTasks();
static void onCellOpen(lv_event_t *);
static void showSettings();
static int shareSig();
static int g_setPage = 0;  // SETTINGS: which list is open (SP_...)
static void setHome();
static void showBetaWord();
static void pwButton(lv_obj_t *scr, int x, int y, int w, const char *t, uint32_t col, lv_event_cb_t cb);
static char g_betaBuf[24] = "";
static char g_betaMsg[48] = "";
static void showDiag();
static void showNick(bool forced);
static char g_nickBuf[21] = "";   // nickname being typed
static char g_nickMsg[64] = "";
static void showLogQr();
static void showSdFiles();
static void onSubFwOpen(lv_event_t *);
static void showCommonPw();
static char g_cpwBuf[12] = "";
static char g_cpwMsg[64] = "";
static uint32_t g_cpwCol = 0;
static void showUpdate();
static void showStats();
static void showWifi();
static void showWeb();
static void showZip();
static void onMic(lv_event_t *);
static void showMicSetup();
static lv_obj_t *makeQr(lv_obj_t *parent, const char *data, int scale);

// event handlers
static void remoteSwitch(int code, bool ac);
static void remoteLed(int code);
static void onStationTap(lv_event_t *) {
  // On the dashboard the station button cycles to the next unit. From a
  // sub-screen it is "back to this unit", so return without advancing.
  if (g_screen == 0) {
    // order: the Tab5's units, then the CoreS3s' units
    int order[BLUETTI_MAX_UNITS + DPC_MAX * DPC_UNITS];
    int n = 0;
    for (int i = 0; i < numUnits; i++)
      if (bluetti_ble_slot_valid(i)) order[n++] = i;
    int rc[DPC_MAX * DPC_UNITS];
    int nr = remoteList(rc, DPC_MAX * DPC_UNITS);
    for (int j = 0; j < nr; j++) order[n++] = 1000 + rc[j];
    int here = g_remote >= 0 ? 1000 + g_remote : cur, pos = -1;
    for (int j = 0; j < n; j++)
      if (order[j] == here) pos = j;
    if (n > 0) {
      int nx = order[(pos + 1) % n];
      if (nx >= 1000) g_remote = nx - 1000;
      else { g_remote = -1; cur = nx; }
    }
  }
  showDashboard();
}
static void onStationLong(lv_event_t *) { showOverview(); }
static void onPanelTap(lv_event_t *) {
  panelMode = (panelMode + 1) % 4;
  showDashboard();
}
static bool liveUnit(int u);  // unit u is the live BLE-connected station
// Control handlers update local state immediately (optimistic) so the UI flips
// at once, then send to the station; the next poll read-back confirms/corrects.
static void onAC(lv_event_t *) {
  if (g_remote >= 0) {
    remoteSwitch(g_remote, true);
    return;
  }
  bool live = liveUnit(cur);
  bool nv = !units[cur].acOn;
  units[cur].acOn = nv;
  if (live) {
    bluetti_ble_set_output(cur, 0, nv);
    g_acHold[cur] = esp_timer_get_time() + 10000000;  // hold the tapped state up to 10 s (8 units: the read-back can lag)
    ui_event_output(cur, 0, nv, "screen");
    bluetti_sound_ac();
  } else {
    bluetti_sound_error();
  }
  showDashboard();
}
static void onDC(lv_event_t *) {
  if (g_remote >= 0) {
    remoteSwitch(g_remote, false);
    return;
  }
  bool live = liveUnit(cur);
  bool nv = !units[cur].dcOn;
  units[cur].dcOn = nv;
  if (live) {
    bluetti_ble_set_output(cur, 1, nv);
    g_dcHold[cur] = esp_timer_get_time() + 10000000;  // hold the tapped state up to 10 s (8 units: the read-back can lag)
    ui_event_output(cur, 1, nv, "screen");
    bluetti_sound_dc();
  } else {
    bluetti_sound_error();
  }
  showDashboard();
}
static void onLED(lv_event_t *) {
  if (g_remote >= 0) {
    remoteLed(g_remote);
    return;
  }
  int m = (units[cur].ledMode + 1) & 3;  // off -> cool -> warm -> SOS -> off
  units[cur].ledMode = m;
  units[cur].ledOn = (m != 0);
  if (liveUnit(cur)) {
    bluetti_ble_set_led_mode(cur, m);
    ui_event_output(cur, 2, m, "screen");
    bluetti_sound_led();
  } else {
    bluetti_sound_error();
  }
  showDashboard();
}
// per-unit toggles used by the 4-up overview cards
static void showOverview();
static void onAcUnit(lv_event_t *e) {
  int i = (int)(intptr_t)lv_event_get_user_data(e);
  bool live = liveUnit(i);
  bool nv = !units[i].acOn;
  units[i].acOn = nv;
  if (live) {
    bluetti_ble_set_output(i, 0, nv);
    g_acHold[i] = esp_timer_get_time() + 10000000;  // hold the tapped state up to 10 s (8 units: the read-back can lag)
    ui_event_output(i, 0, nv, "screen");
    bluetti_sound_ac();
  } else {
    bluetti_sound_error();
  }
  showOverview();
}
static void onDcUnit(lv_event_t *e) {
  int i = (int)(intptr_t)lv_event_get_user_data(e);
  bool live = liveUnit(i);
  bool nv = !units[i].dcOn;
  units[i].dcOn = nv;
  if (live) {
    bluetti_ble_set_output(i, 1, nv);
    g_dcHold[i] = esp_timer_get_time() + 10000000;  // hold the tapped state up to 10 s (8 units: the read-back can lag)
    ui_event_output(i, 1, nv, "screen");
    bluetti_sound_dc();
  } else {
    bluetti_sound_error();
  }
  showOverview();
}
static void showDevice();
static void onNav(lv_event_t *e) {
  int i = (int)(intptr_t)lv_event_get_user_data(e);
  if (i == 3) showDevice();
  else if (i == 2) showLight();
  else if (i == 1) { if (g_settingsActive) showUpdate(); else setHome(); }  // SETUP again -> FIRMWARE
  else { g_statsOffset = 0; g_statsPeriod = 0; g_statsDetail = 0; showStats(); }  // STATS button = back to default view
}
static void onBack(lv_event_t *) { showDashboard(); }
static void onPickUnit(lv_event_t *e) {
  cur = (int)(intptr_t)lv_event_get_user_data(e);
  g_remote = -1;
  showDashboard();
}

// True while a finger is down or a list is still gliding: rebuilding the screen
// then would break the scroll (or swallow the tap).
static uint32_t g_scrollAt = 0;
static bool uiBusy() {
  if (g_scrollAt && lv_tick_elaps(g_scrollAt) < 250) return true;
  for (lv_indev_t *in = lv_indev_get_next(nullptr); in; in = lv_indev_get_next(in))
    if (lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED) return true;
  return false;
}

// A finger always slides a little. LVGL's default takes 10 px (under 1 mm here)
// for a scroll and drops the tap on everything inside a scrollable area.
// Touch sensitivity: a touch only counts once it has stayed down this long, so
// a brush of a finger or a cable lying on the glass is not taken as a tap.
static int g_touchHold = 0;  // 0 normal, 1 lower, 2 lowest
static const int TOUCH_HOLD_MS[3] = {0, 60, 120};
static lv_indev_read_cb_t s_touchRead = nullptr;
static void touchReadFiltered(lv_indev_t *in, lv_indev_data_t *d) {
  s_touchRead(in, d);
  if (d->state == LV_INDEV_STATE_PRESSED) bluetti_power_touch();  // full speed before the touch is handled
  static uint32_t downAt = 0;
  static bool passed = false;
  if (d->state == LV_INDEV_STATE_PRESSED) {
    if (!downAt) downAt = lv_tick_get() | 1;
    if (!passed && (int)lv_tick_elaps(downAt) < TOUCH_HOLD_MS[g_touchHold]) d->state = LV_INDEV_STATE_RELEASED;
    else passed = true;
  } else {
    downAt = 0;
    passed = false;
  }
}
static void touchTune() {
  for (lv_indev_t *in = lv_indev_get_next(nullptr); in; in = lv_indev_get_next(in)) {
    lv_indev_set_scroll_limit(in, 30);
    if (lv_indev_get_type(in) == LV_INDEV_TYPE_POINTER && !s_touchRead) {
      s_touchRead = lv_indev_get_read_cb(in);
      if (s_touchRead) lv_indev_set_read_cb(in, touchReadFiltered);
    }
  }
}

static uint8_t *g_qrBuf = nullptr;  // QR image pixels (freed on screen change)
static void barForget();  // the status bar's labels die with their screen
static lv_obj_t *resetScreen() {
  perfBuild();
  g_lastShow = g_pendingShow;  // screens built without a show function: no redraw
  g_pendingShow = nullptr;
  g_liveSub = nullptr;  // screens that want live refresh re-arm it after this
  g_screenTick = nullptr;
  g_settingsActive = false;
  bluetti_obd_view(false);  // only the PRIUS screen uses the OBD adapter (it turns this back on)
  lv_obj_t *scr = lv_screen_active();
  barForget();
  lv_obj_clean(scr);
  if (g_qrBuf) {  // free the QR image buffer once its canvas is gone
    free(g_qrBuf);
    g_qrBuf = nullptr;
  }
  lv_obj_set_style_bg_color(scr, TC(C_BG), 0);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_all(scr, 0, 0);
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  return scr;
}

// ---- opening screen = the donation notice: a Japanese image shown once at boot
// (the LVGL UI has no CJK font, so the message is baked into an image; there is no
// separate splash picture, to save flash). Auto-dismisses after a few seconds, or tap to skip. ----
extern const uint8_t donate_bin_start[] asm("_binary_donate_bin_start");
static lv_image_dsc_t g_donateDsc;
static lv_obj_t *g_donate = nullptr;
static uint32_t g_donateUntil = 0;
static void onDonateTap(lv_event_t *) { if (g_donate) { lv_obj_delete(g_donate); g_donate = nullptr; } }
static lv_obj_t *overlayCard(const lv_image_dsc_t *dsc, lv_event_cb_t onTap) {
  // full-screen dark backdrop + the (small, native-res) image centered on it, so
  // the embedded images stay small (flash budget) while the QR/text stay crisp.
  lv_obj_t *bg = lv_obj_create(lv_layer_top());
  lv_obj_set_size(bg, 1280, 720);
  lv_obj_set_pos(bg, 0, 0);
  lv_obj_set_style_bg_color(bg, lv_color_hex(0x0A0F16), 0);  // RAWCOLOR
  lv_obj_set_style_bg_opa(bg, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(bg, 0, 0);
  lv_obj_set_style_radius(bg, 0, 0);
  lv_obj_set_style_pad_all(bg, 0, 0);
  lv_obj_remove_flag(bg, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *img = lv_image_create(bg);
  lv_image_set_src(img, dsc);
  lv_obj_center(img);
  lv_obj_add_flag(bg, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(bg, onTap, LV_EVENT_CLICKED, nullptr);  // tap anywhere to close
  return bg;
}
static void showDonate() {
  g_pendingShow = nullptr;
  if (g_donate) { lv_obj_delete(g_donate); g_donate = nullptr; }
  if (!g_donateDsc.data) {
    g_donateDsc.header.cf = LV_COLOR_FORMAT_RGB565;
    g_donateDsc.header.w = 800;  // drawn by scripts/make_opening.py
    g_donateDsc.header.h = 384;
    g_donateDsc.header.stride = 800 * 2;
    g_donateDsc.data = donate_bin_start;
    g_donateDsc.data_size = (uint32_t)800 * 384 * 2;
  }
  g_donate = overlayCard(&g_donateDsc, onDonateTap);
  lv_obj_align(lv_obj_get_child(g_donate, 0), LV_ALIGN_TOP_MID, 0, 250);
  // the name, in place of the former splash picture
  auto mid = [](const char *t, uint32_t c, const lv_font_t *f, int y) {
    lv_obj_align(lbl(g_donate, t, c, f, 0, 0), LV_ALIGN_TOP_MID, 0, y);
  };
  mid("Display Plus", C_CYAN, &lv_font_montserrat_48, 62);
  mid("for M5Stack Tab5", C_LIGHT, &lv_font_montserrat_28, 126);
  mid("Produced by Nonchan", C_SKY, &lv_font_montserrat_28, 166);
  mid("tap to close", C_DIM, &lv_font_montserrat_14, 680);
  lv_obj_t *ln = panel(g_donate, 440, 222, 400, 2, C_CYAN, C_CYAN);
  lv_obj_set_style_border_width(ln, 0, 0);
  for (int k = 0; k < 4; k++) {  // corner marks: one horizontal and one vertical bar each
    int x = k & 1 ? 1280 - 24 : 24, y = k & 2 ? 720 - 24 : 24;
    lv_obj_set_style_radius(panel(g_donate, k & 1 ? x - 90 : x, k & 2 ? y - 3 : y, 90, 3, C_CYAN, C_CYAN), 0, 0);
    lv_obj_set_style_radius(panel(g_donate, k & 1 ? x - 3 : x, k & 2 ? y - 60 : y, 3, 60, C_CYAN, C_CYAN), 0, 0);
  }
  g_donateUntil = lv_tick_get() + 6000;  // ~6 s
}
static void donateTick() {
  if (g_donate && (int32_t)(lv_tick_get() - g_donateUntil) >= 0) {
    lv_obj_delete(g_donate);
    g_donate = nullptr;
  }
}

// ---- support-chat QR: full-screen LINE Open Chat image, shown on the SETTINGS
// screen by tapping the title 3x. Tap to dismiss; auto-clears after ~60s. ----
extern const uint8_t support_bin_start[] asm("_binary_support_bin_start");
static lv_image_dsc_t g_supDsc;
static lv_obj_t *g_support = nullptr;
static uint32_t g_supportUntil = 0;
static void onSupportTap(lv_event_t *) { if (g_support) { lv_obj_delete(g_support); g_support = nullptr; } }
static void showSupport() {
  g_pendingShow = nullptr;
  if (g_support) { lv_obj_delete(g_support); g_support = nullptr; }
  if (!g_supDsc.data) {
    g_supDsc.header.cf = LV_COLOR_FORMAT_RGB565;
    g_supDsc.header.w = 640;
    g_supDsc.header.h = 480;
    g_supDsc.header.stride = 640 * 2;
    g_supDsc.data = support_bin_start;
    g_supDsc.data_size = (uint32_t)640 * 480 * 2;
  }
  g_support = overlayCard(&g_supDsc, onSupportTap);
  g_supportUntil = lv_tick_get() + 60000;  // safety auto-dismiss
}
static void supportTick() {
  if (g_support && (int32_t)(lv_tick_get() - g_supportUntil) >= 0) {
    lv_obj_delete(g_support);
    g_support = nullptr;
  }
}

static bool g_rtcReady = false;  // RTC (RX8130CE) initialized
static bool g_sdOk = false;      // microSD mounted
// current local time from the RTC; false if the clock isn't set to a sane value
static bool nowTm(struct tm *out) {
  if (!g_rtcReady) return false;
  if (!espp::M5StackTab5::get().get_rtc_time(*out)) return false;
  return (out->tm_year + 1900) >= 2023;
}

// Copy the RTC (Japan time) into the system clock when it isn't set yet (before
// SNTP), so files written right after boot get the right date, not 1980.
static void syncSysFromRtc(bool force) {
  if (!force && time(nullptr) > 1700000000L) return;  // SNTP already set it
  struct tm t;
  if (!nowTm(&t)) return;
  t.tm_isdst = -1;
  time_t e = mktime(&t);  // local (TZ=JST-9) -> epoch
  if (e < 1700000000L) return;
  struct timeval tv = {e, 0};
  settimeofday(&tv, nullptr);
}

static void ui_settings_save();              // defined later
static void onStatusBright(lv_event_t *e);   // slide on the status bar = brightness
static void onStatusPress(lv_event_t *e);
static void onStatusLong(lv_event_t *e);
// Double tap on the status bar: screen off now (the Tab5's power button restarts it,
// it cannot be read). The next touch after a second wakes it.
static volatile bool g_sleepNow = false;
static uint32_t g_sleepWakeAfter = 0;  // lv_tick: touches before this do not wake
static bool statusSlid();
static void onStatusTap(lv_event_t *) {
  static uint32_t last = 0;
  if (statusSlid()) { last = 0; return; }  // that was a brightness slide
  uint32_t now = lv_tick_get();
  if (last && lv_tick_elaps(last) < 400) {
    last = 0;
    g_sleepNow = true;
    g_sleepWakeAfter = now + 1000;
    return;
  }
  last = now;
}

// Cached pointer to the status-bar battery label so it can be refreshed on a
// timer (loop) independently of BLE/Wi-Fi redraws. Reassigned every statusBar().
static lv_obj_t *g_battLbl = nullptr;
static bool g_battPresent = false;  // NP-F550 in the bay (debounced); gates the charger
static void qc_apply();             // defined later
static void qc_on();
// An empty pack looks like an empty bay: its protection has cut it off, it reads
// far below 5.5 V, so the charger stayed off for good and no battery was shown.
// So try once - after the start, when a pack disappears, when charging is switched
// on: charger on for up to 25 s. Current flowing = there is a pack (an empty bay
// takes none). Then charge it until it reads like a normal one.
static int g_qcEnable = 1;     // Tab5 charge switch: 1 = on (1000mA), 0 = off (CHG_EN low). Default on.
static int g_packWake = 0;        // 0 no, 1 trying, 2 charging an empty pack
static bool g_packTry = true;     // a try is due
static bool battWake(const espp::M5StackTab5::BatteryStatus &bs) {  // true: it handles the charger now
  static uint32_t t0 = 0, last = 0, flowAt = 0;
  static int hits = 0, good = 0;
  static float vmax = 0;
  const uint32_t now = lv_tick_get();
  char b[120];
  if (!g_packWake) {
    if (!g_packTry || !g_qcEnable || g_battPresent || bs.is_present) { t0 = now; return false; }
    if (now < 15000 || now - t0 < 8000) return false;
    g_packTry = false;
    g_packWake = 1;
    t0 = last = now;
    hits = good = 0;
    vmax = 0;
    snprintf(b, sizeof(b), "Tab5 battery: none seen (%.2f V) - charger on for a moment, in case it is empty", bs.voltage_v);
    ui_event(-1, b, "");
    qc_on();
    return true;
  }
  if (now - last < 900) return true;
  last = now;
  const bool flow = bs.current_ma < -15.0f;
  if (bs.voltage_v > vmax) vmax = bs.voltage_v;
  const char *end = nullptr;
  if (g_packWake == 1) {
    hits = flow ? hits + 1 : 0;
    if (hits >= 4) {
      g_packWake = 2;
      t0 = flowAt = now;
      snprintf(b, sizeof(b), "Tab5 battery: it is empty and takes charge (%.2f V, %.0f mA)", bs.voltage_v, -bs.current_ma);
      ui_event(-1, b, "");
    } else if (now - t0 > 25000) end = "no charge current, so no battery";
  } else {
    if (flow) flowAt = now;
    good = flow && bs.voltage_v >= 6.0f ? good + 1 : 0;
    if (good >= 10) {  // from here on like any pack; the charger stays on
      g_packWake = 0;
      g_battPresent = true;
      snprintf(b, sizeof(b), "Tab5 battery: back to normal (%.2f V)", bs.voltage_v);
      ui_event(-1, b, "");
      return false;
    }
    if (now - flowAt > 15000) end = "the charge current stopped";
    else if (now - t0 > 1800000) end = "still below 6 V after 30 min - charging stopped, the pack may be worn out";
  }
  if (end) {
    g_packWake = 0;
    qc_apply();  // off
    snprintf(b, sizeof(b), "Tab5 battery: %s (%.2f V now, %.2f V at most)", end, bs.voltage_v, vmax);
    ui_event(-1, b, "");
  }
  return true;
}
// The 5 V of the USB-A jack. On again after every restart (the board switches it on).
static bool g_usbA = true;       // on now
static bool g_usbLow = false;    // off because the Tab5's battery is low: on again by itself
static bool g_usbSave = true;    // the owner's choice: off below 20 % (saved)
static uint32_t g_usbBack = 0;   // "plug in again": when to switch it on
static bool g_usbKeep = false;   // switched on by hand with a low battery: left alone until it charges
static void usbA(bool on, const char *why) {
  if (on == g_usbA) return;
  g_usbA = on;
  if (on) { g_usbLow = false; g_usbBack = 0; }
  espp::M5StackTab5::get().set_usb_a_power(on);
  char b[80];
  snprintf(b, sizeof(b), "USB-A 5V %s: %s", on ? "on" : "off", why);
  ui_event(-1, b, "");
}
static bool usbABusy() { return bluetti_subfw_busy(); }  // a CoreS3 is being written over it
static void usbAAgain() {
  if (usbABusy()) { bluetti_sound_error(); return; }
  usbA(false, "for 2 s, as if plugged in again");
  g_usbBack = lv_tick_get() + 2000;
  if (!g_usbBack) g_usbBack = 1;
}
static void usbSaveLoad() {
  nvs_handle_t h;
  uint8_t v = 1;
  if (nvs_open("power", NVS_READONLY, &h) == ESP_OK) { nvs_get_u8(h, "usbsave", &v); nvs_close(h); }
  g_usbSave = v != 0;
}
static void usbSaveSet(bool on) {
  g_usbSave = on;
  if (!on && g_usbLow) usbA(true, "the saving was switched off");
  nvs_handle_t h;
  if (nvs_open("power", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_u8(h, "usbsave", on ? 1 : 0);
  nvs_commit(h);
  nvs_close(h);
}
static void usbABattery(const espp::M5StackTab5::BatteryStatus &bs) {  // every second
  static int low = 0, fine = 0;
  static bool loaded = false;
  if (!loaded) { loaded = true; usbSaveLoad(); }
  const bool power = !bs.is_present || bs.is_charging || bs.current_ma < 15.0f;  // on a supply: nothing is drawn from the pack
  if (power) g_usbKeep = false;
  low = g_usbSave && !bluetti_dongle_hfree() && g_usbA && !g_usbKeep && !power && bs.charge_percent < 20.0f && !usbABusy() ? low + 1 : 0;
  if (low >= 60) { low = 0; usbA(false, "the Tab5's battery is below 20 %"); g_usbLow = !g_usbA; }
  fine = g_usbLow && (power || bluetti_dongle_hfree() || bs.charge_percent >= 25.0f) ? fine + 1 : 0;
  if (fine >= 5) { fine = 0; usbA(true, "the Tab5 has power again"); }
}
static void battRefresh() {
  auto &t = espp::M5StackTab5::get();
  auto bs = t.read_battery_status();
  if (battWake(bs)) {
    if (g_battLbl) {
      char w[40] = "";
      if (g_packWake == 2) snprintf(w, sizeof(w), "BAT LOW +%dmA", (int)(-bs.current_ma + 0.5f));
      lv_label_set_text(g_battLbl, w);
      lv_obj_set_style_text_color(g_battLbl, TC(C_AMBER), 0);
    }
    return;
  }
  // Follow the pack being inserted / removed, whatever screen is shown: the charger
  // must be off with an empty bay. Two readings in a row, so one bad I2C read
  // doesn't interrupt a charge.
  static int s_diff = 0;
  if (bs.is_present == g_battPresent) {
    s_diff = 0;
  } else if (++s_diff >= 2) {
    s_diff = 0;
    g_battPresent = bs.is_present;
    if (!g_battPresent) g_packTry = true;  // taken out, or cut off because it is empty
    qc_apply();
  }
  usbABattery(bs);
  if (!g_battLbl) return;
  if (!bs.is_present) { lv_label_set_text(g_battLbl, ""); return; }
  int pct = (int)(bs.charge_percent + 0.5f);
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  // Show CHG only while actually charging. (get_charging_status() reflects the
  // charge-enable flag, which stays set after unplugging, so it is not used.)
  bool charging = bs.is_charging;
  float cma = bs.current_ma; if (cma < 0) cma = -cma;  // INA226 sign undocumented; use is_charging for direction
  int ma = (int)(cma + 0.5f);
  char bt[40];
  snprintf(bt, sizeof(bt), "BAT %d%% %s%dmA", pct, charging ? "+" : "-", ma);  // measured charge/discharge current
  uint32_t col = charging ? C_GREEN : (pct <= 20 ? C_AMBER : C_LIGHT);
  lv_label_set_text(g_battLbl, bt);
  lv_obj_set_style_text_color(g_battLbl, TC(col), 0);
}

// Bluetooth links in the status bar, as numbers: "B 2/8" = the Tab5's own C6
// (3 with the factory firmware, 8 with ours), "S 3/5" = the CoreS3 sub unit
// (shown only while it is there). Green = all connected, amber = one is
// connecting or waiting for its password, grey = none.
static lv_obj_t *g_bleTag[2];  // [0] Tab5, [1] CoreS3
static void bleDotsRefresh() {  // ~2x a second, whatever screen is shown
  if (!g_bleTag[0]) return;
  int on[2] = {0, 0}, busy[2] = {0, 0};
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    int via = bluetti_ble_slot_via(i);
    if (!via) continue;
    bluetti_live_t L;
    bluetti_ble_get_live(i, &L);
    (L.connected ? on : busy)[via - 1]++;
  }
  on[0] += bluetti_dpc_links();  // each linked CoreS3 child holds one of the Tab5's links too
  for (int s = 0; s < 2; s++) {
    bool show = s == 0 || bluetti_relay_up();
    if (lv_obj_has_flag(g_bleTag[s], LV_OBJ_FLAG_HIDDEN) == show) {
      if (show) lv_obj_remove_flag(g_bleTag[s], LV_OBJ_FLAG_HIDDEN);
      else lv_obj_add_flag(g_bleTag[s], LV_OBJ_FLAG_HIDDEN);
    }
    if (!show) continue;
    char t[64];
    if (s == 0 && !bluetti_relay_up()) {  // no CoreS3: room for one dot per link, filled = connected
      int max = bluetti_c6_links();
      if (max > 8) max = 8;
      int o = snprintf(t, sizeof(t), "B ");
      for (int k = 0; k < max && o < (int)sizeof(t) - 4; k++)
        o += snprintf(t + o, sizeof(t) - o, "%s", k < on[0] ? "\xE2\x97\x8F" : "\xE2\x97\x8B");  // ● / ○
    } else {
      snprintf(t, sizeof(t), "%s %d/%d", s == 0 ? "B" : bluetti_relay_is_dongle() ? "U" : "S", on[s], s == 0 ? bluetti_c6_links() : bluetti_relay_max_links());
    }
    bool dots = s == 0 && !bluetti_relay_up();  // the dots in the smaller font: clear of the battery text
    if (strcmp(lv_label_get_text(g_bleTag[s]), t) != 0) setTxt(g_bleTag[s], t, dots ? &lv_font_montserrat_20 : &lv_font_montserrat_28);
    lv_color_t c = TC(busy[s] ? C_AMBER : on[s] ? C_GREEN : 0x7FA6BA);
    if (!lv_color_eq(lv_obj_get_style_text_color(g_bleTag[s], LV_PART_MAIN), c)) lv_obj_set_style_text_color(g_bleTag[s], c, 0);
  }
}
static void bleDotsCreate(lv_obj_t *status) {
  // right to left: B, then S; each label is right-aligned in a fixed slot
  for (int s = 0; s < 2; s++) {
    g_bleTag[s] = lbl(status, s == 0 ? "B 0/3" : "S 0/5", C_LIGHT, &lv_font_montserrat_28, 0, 0);
    lv_obj_align(g_bleTag[s], LV_ALIGN_RIGHT_MID, s == 0 ? -24 : -150, 0);
  }
  bleDotsRefresh();
}

// Outside temperature in the place of the date: from the weather at home
// (/weather page). Back to the date with nothing to show.
static lv_obj_t *g_dateLbl = nullptr, *g_carLbl = nullptr;
static void carTempRefresh() {  // ~1 s, whatever screen is shown
  if (!g_carLbl || !g_dateLbl) return;
  char t[48] = "";
  bool live = true;
  int wt10 = 0, wage = -1;
  // the weather at home (/weather page), the date (short) beside it: "20 Dec  12C"
  if (bluetti_weather_temp(&wt10, &wage) && wage < 30 * 60) {
    struct tm tmv;
    char dd[24] = "";
    if (nowTm(&tmv)) {
      if (g_lang) snprintf(dd, sizeof(dd), "%d\xE6\x9C\x88%d\xE6\x97\xA5(%s)  ", tmv.tm_mon + 1, tmv.tm_mday, WDAY_JA[tmv.tm_wday % 7]);  // 12月20日(日)
      else strftime(dd, sizeof(dd), "%a %d %b  ", &tmv);
    }
    snprintf(t, sizeof(t), g_lang ? "%s%d\xE2\x84\x83" : "%s%dC", dd, (wt10 + (wt10 >= 0 ? 5 : -5)) / 10);
  }
  bool car = t[0] != 0;
  if (car) {
    if (strcmp(lv_label_get_text(g_carLbl), t) != 0) setTxt(g_carLbl, t, &lv_font_montserrat_28);
    lv_color_t col = TC(live ? C_LIGHT : 0x7FA6BA);  // dim = car off (weather / last reading)
    if (!lv_color_eq(lv_obj_get_style_text_color(g_carLbl, LV_PART_MAIN), col)) lv_obj_set_style_text_color(g_carLbl, col, 0);
  }
  if (lv_obj_has_flag(g_carLbl, LV_OBJ_FLAG_HIDDEN) == car) {
    if (car) { lv_obj_remove_flag(g_carLbl, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(g_dateLbl, LV_OBJ_FLAG_HIDDEN); }
    else { lv_obj_add_flag(g_carLbl, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(g_dateLbl, LV_OBJ_FLAG_HIDDEN); }
  }
}

// Clock, date and Wi-Fi of the status bar: written anew once a second on whatever screen,
// they used to stand still until the screen was opened again.
static lv_obj_t *g_clockLbl = nullptr, *g_netLbl = nullptr;
static void barRefresh() {
  if (!g_clockLbl || !g_dateLbl || !g_netLbl) return;
  char hm[8] = "--:--", dt[40] = "SET CLOCK", wf[40] = "";
  struct tm t;
  if (nowTm(&t)) {
    snprintf(hm, sizeof(hm), "%02d:%02d", t.tm_hour, t.tm_min);
    if (g_lang) snprintf(dt, sizeof(dt), "%d\xE5\xB9\xB4%d\xE6\x9C\x88%d\xE6\x97\xA5(%s)", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
                         WDAY_JA[t.tm_wday % 7]);  // 2026年12月20日(日)
    else strftime(dt, sizeof(dt), "%a %d %b %Y", &t);
  }
  if (bluetti_wifi_state() == BW_CONNECTED) {  // the IP when connected
    const bool relay = bluetti_share_running();  // +R: the net is passed on to other devices
    snprintf(wf, sizeof(wf), "%s%s %s", bluetti_net_usb_main() ? "U+W" : bluetti_net_is_bt() ? bluetti_dongle_usb() ? "USB" : "BT" : bluetti_bt_net_up() ? bluetti_dongle_usb() ? "W+U" : "W+B" : relay ? "W" : "WiFi", relay ? "+R" : "", bluetti_wifi_ip());
  }
  static char hm0[8], dt0[40], wf0[40];  // what stands there (the labels hold the translation)
  static lv_obj_t *of = nullptr;
  const bool fresh = of != g_clockLbl || !lv_label_get_text(g_clockLbl)[0];  // a new screen
  of = g_clockLbl;
  if (fresh || strcmp(hm, hm0)) { strcpy(hm0, hm); setTxt(g_clockLbl, hm, &lv_font_montserrat_28); }
  if (fresh || strcmp(dt, dt0)) { strcpy(dt0, dt); setTxt(g_dateLbl, dt, &lv_font_montserrat_28); }
  if (fresh || strcmp(wf, wf0)) {
    strcpy(wf0, wf);
    lv_point_t sz;
    lv_text_get_size(&sz, wf, &lv_font_montserrat_28, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const bool wide = sz.x > 288;  // would touch the battery text at 740
    setTxt(g_netLbl, wf, wide ? &lv_font_montserrat_20 : &lv_font_montserrat_28);
    lv_obj_set_y(g_netLbl, wide ? 17 : 12);
  }
}

static void barForget() { g_clockLbl = g_netLbl = g_dateLbl = g_carLbl = g_battLbl = nullptr; }
static void statusBar(lv_obj_t *scr) {
  lv_obj_t *status = panel(scr, 0, 0, 1280, 56, C_STATUS, 0x2A4A5F);
  lv_obj_set_style_radius(status, 0, 0);
  // drag anywhere on the top bar to set screen brightness
  lv_obj_add_flag(status, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(status, onStatusPress, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(status, onStatusBright, LV_EVENT_PRESSING, nullptr);
  lv_obj_add_event_cb(status, onStatusLong, LV_EVENT_LONG_PRESSED, nullptr);  // hold still = screenshot
  lv_obj_add_event_cb(status, onStatusTap, LV_EVENT_SHORT_CLICKED, nullptr);  // double tap = screen off
  lv_obj_add_event_cb(status, [](lv_event_t *) { ui_settings_save(); }, LV_EVENT_RELEASED, nullptr);
  g_clockLbl = lbl(status, "", 0x39F0DF, &lv_font_montserrat_28, 16, 12);
  g_dateLbl = lbl(status, "", 0x7FA6BA, &lv_font_montserrat_28, 150, 12);
  g_carLbl = lbl(status, "", C_LIGHT, &lv_font_montserrat_28, 150, 12);
  lv_obj_add_flag(g_carLbl, LV_OBJ_FLAG_HIDDEN);
  carTempRefresh();
  g_netLbl = lbl(status, "", C_GREEN, &lv_font_montserrat_28, 440, 12);  // clear of the date + weekday + temperature
  barRefresh();
  // Tab5's own battery level + charge/discharge state.
  // Create the label here; battRefresh() fills text/color and keeps it live
  // from the loop so the green CHG state no longer waits for a BLE/Wi-Fi redraw.
  {
    // Always created (empty without a battery) so a pack inserted later shows up.
    g_battLbl = lbl(status, "", C_LIGHT, &lv_font_montserrat_28, 740, 12);
    battRefresh();
  }
  bleDotsCreate(status);
}

// left sidebar with station button (tap=cycle, long=overview) + nav
static void sidebar(lv_obj_t *scr, bool navActive) {
  lv_obj_t *side = panel(scr, 0, 52, 210, 668, C_SIDE, 0x223A49);
  lv_obj_set_style_radius(side, 0, 0);

  lv_obj_t *stbtn = panel(side, 16, 18, 178, 112, 0x082630, C_CYAN);
  lv_obj_set_style_border_width(stbtn, 2, 0);
  char num[12];
  if (g_remote >= 0) {  // a CoreS3's unit: "C1-2"
    snprintf(num, sizeof(num), "%s-%d", bluetti_dpc_tag(g_remote / 100), g_remote % 100);
    lbl(stbtn, num, C_CYAN, &lv_font_montserrat_48, 18, 12);
  } else {
    snprintf(num, sizeof(num), "%d", cur + 1);
    lbl(stbtn, num, C_CYAN, &lv_font_montserrat_48, 18, 12);
    lbl(stbtn, "UNIT", C_CYAN, &lv_font_montserrat_28, 58, 34);  // bigger, like the nav tabs
  }
  lbl(stbtn, ">", C_CYAN, &lv_font_montserrat_28, 138, 34);
  // count dots (tighter spacing when more than 4 units so 8 fit the tile)
  int dstep = numUnits > 4 ? 20 : 22;
  for (int i = 0; i < numUnits; i++) {
    lv_obj_t *d = panel(stbtn, 16 + i * dstep, 84, 14, 14, i == cur ? C_CYAN : 0x1C3A44, 0x1C3A44);
    lv_obj_set_style_radius(d, 7, 0);
    lv_obj_set_style_border_width(d, 0, 0);
  }
  clk(stbtn, onStationTap, LV_EVENT_SHORT_CLICKED, nullptr);
  clk(stbtn, onStationLong, LV_EVENT_LONG_PRESSED, nullptr);

  // with a key for the speech service: MIC below the four, which move together a little
  const bool mic = bluetti_mic_ready();
  const int nvStep = mic ? 100 : 124, nvH = mic ? 88 : 104;
  if (mic) {
    const bool rec = bluetti_mic_state() == MIC_LISTEN;
    lv_obj_t *mb = panel(side, 16, 164 + 4 * nvStep, 178, nvH, rec ? 0x3A0F14 : 0x0A3A2A, rec ? 0xFF6A6A : C_GREEN);
    lv_obj_set_style_border_width(mb, 2, 0);
    lv_obj_center(lbl(mb, "SPEAK", rec ? 0xFF6A6A : C_GREEN, &lv_font_montserrat_28, 0, 0));
    clkFast(mb, onMic, nullptr);
  }
  // 4 nav buttons spread down the full sidebar height
  const char *navs[] = {"STATS", "SETUP", "LIGHT", "DEVICE"};
  for (int i = 0; i < 4; i++) {
    bool on = navActive && (i == 0);  // highlight handled by caller via showScreen
    // light look: the tabs stay blue, a bright blue with white letters
    bool lt = g_hiCon == 2;
    lv_obj_t *nv = panel(side, 16, 164 + i * nvStep, 178, nvH, lt ? RAW(0x5E8FE8) : 0x091320, lt ? RAW(0x3F6FCB) : 0x2B4150);
    bool fwBadge = (i == 1 && g_fwNew);  // new firmware published -> flag SETUP (leads to FIRMWARE)
    lv_obj_t *nl = lbl(nv, navs[i], fwBadge ? (lt ? RAW(0xFFE08A) : 0xF5B53A) : (lt ? RAW(0xFFFFFF) : 0x7FA0B2),
                       &lv_font_montserrat_28, 0, 0);
    lv_obj_center(nl);
    if (fwBadge) {  // amber dot + hint so it reads across the room
      lv_obj_t *d = panel(nv, 150, 10, 16, 16, lt ? RAW(0xFFE08A) : 0xF5B53A, lt ? RAW(0xFFE08A) : 0xF5B53A);
      lv_obj_set_style_radius(d, 8, 0);
      lv_obj_set_style_border_width(d, 0, 0);
      lv_obj_t *h = lbl(nv, "NEW FW", lt ? RAW(0xFFE08A) : 0xF5B53A, &lv_font_montserrat_14, 0, 0);
      lv_obj_align(h, LV_ALIGN_BOTTOM_MID, 0, -8);
    }
    if (i == 3) {  // DEVICE: tap = DEVICE, hold = PRIUS (so the tap waits for the finger to lift)
      clk(nv, onNav, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)i);
      lv_obj_add_event_cb(nv, [](lv_event_t *) {
        bluetti_obd_enable(true);  // the hidden PRIUS mode: on from the first hold
        showPrius();
      }, LV_EVENT_LONG_PRESSED, nullptr);
    } else if (i == 1) {  // SETUP: tap = SETUP, hold = what runs in the Tab5
      clk(nv, onNav, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)i);
      lv_obj_add_event_cb(nv, [](lv_event_t *) { showTasks(); }, LV_EVENT_LONG_PRESSED, nullptr);
    } else {
      clkFast(nv, onNav, (void *)(intptr_t)i);
    }
    (void)on;
  }
}

// True if the displayed unit (or panel mode) differs from what the dashboard
// last drew — i.e. a redraw is actually warranted.
static int cgSig(const bluetti_live_t &L);
static int g_cgShownSig = 0;  // Charger 2 screen: what it shows now (cgSig)
static bool dashChanged() {
  if (cur != g_dashShownCur || panelMode != g_dashShownPanel) return true;
  {
    bluetti_live_t Lg;
    bluetti_ble_get_live(cur, &Lg);
    if (Lg.isCharger) return cgSig(Lg) != g_cgShownSig;
  }
  const Unit &a = units[cur], &b = g_dashShown;
  // compare the continuously-integrated values at the precision they're shown,
  // so the constant tiny drift doesn't trigger constant full-screen rebuilds
  return a.soc != b.soc || a.charging != b.charging || a.tempC != b.tempC ||
         a.acInW != b.acInW || a.dcInW != b.dcInW || a.acOutW != b.acOutW || a.dcOutW != b.dcOutW ||
         a.acOn != b.acOn || a.dcOn != b.dcOn || a.ledMode != b.ledMode ||
         a.packV != b.packV || a.packI != b.packI ||
         a.leftMin != b.leftMin || a.fullMin != b.fullMin ||
         (int)(a.remainKWh * 100) != (int)(b.remainKWh * 100) ||
         (int)(a.calcPct * 10) != (int)(b.calcPct * 10) ||
         a.hourInWh != b.hourInWh || a.hourOutWh != b.hourOutWh ||
         a.totalInWh != b.totalInWh || a.totalOutWh != b.totalOutWh ||
         strncmp(a.model, b.model, sizeof(a.model)) != 0;
}

#if LV_FONT_MONTSERRAT_20
#define CG_SMALL (&lv_font_montserrat_20)
#else
#define CG_SMALL (&lv_font_montserrat_14)
#endif
// ---- BLUETTI Charger 2 main screen ----
// Flow picture: solar and the car battery on the left, the charger in the
// middle, the power station and the battery port on the right. Signs from the
// BLE side: + = into the charger's battery side (charging), - = out of it.
static int64_t g_cgHold[BLUETTI_MAX_UNITS][2];  // tapped POWER / SILENT shown until read back or 10 s
static int g_cgWant[BLUETTI_MAX_UNITS][2];
static int cgState(const bluetti_live_t &L, int which) {
  int v = which ? L.cgSilent : L.cgOn;
  if (g_cgHold[cur][which] > esp_timer_get_time()) {
    if (v == g_cgWant[cur][which]) g_cgHold[cur][which] = 0;  // read back: done
    else return g_cgWant[cur][which];
  }
  return v;
}
static int cgBlkSig(const bluetti_live_t &L) {
  int h = 0;
  for (int k = 0; k < 21; k++) h = h * 31 + L.cgBlk[k];
  return h;
}
static int cgSig(const bluetti_live_t &L) {
  int h = 17;
  const int f[] = {L.cgSolarDV, L.cgSolarW, L.cgOutDV, L.cgOutW, L.cgBatDV, L.cgBatW, L.cgAltDV, L.cgAltW,
                   L.cgSetDV, L.cgSetW, cgState(L, 0), cgState(L, 1), L.cgRev, L.cgRevMode, L.cgTopUpW, L.soc,
                   (int)L.connected, L.cgKind, L.cgCarDV, L.cgFlow, L.cgState, L.cgFault, L.cgBatType,
                   L.cgEnIn, L.cgEnOut, bluetti_ble_cg1_type_get(), L.cgPortW[4], L.cgPortW[5], L.cgPortDV[4], L.cgPortDV[5],
                   L.cgDplus, L.cgAltCA};
  for (int v : f) h = h * 31 + v;
  return h;
}
static void onCgSwitch(lv_event_t *e) {
  int which = (int)(intptr_t)lv_event_get_user_data(e);
  bluetti_live_t L;
  bluetti_ble_get_live(cur, &L);
  int now = cgState(L, which);
  if (!liveUnit(cur) || now < 0) { bluetti_sound_error(); return; }  // state unknown: do not guess
  int nv = !now;
  bluetti_ble_charger_set(cur, which, nv);
  g_cgWant[cur][which] = nv;
  g_cgHold[cur][which] = esp_timer_get_time() + 10000000;
  which ? bluetti_sound_dc() : bluetti_sound_ac();
  showDashboard();
}
static void onCsOpen(lv_event_t *);
static void onCrOpen(lv_event_t *);
static void cgBox(lv_obj_t *scr, int x, int y, int w, int h, uint32_t col, const char *title, const char *big,
                  const char *sub) {
  lv_obj_t *b = panel(scr, x, y, w, h, C_TILE, col);
  lv_obj_set_style_border_width(b, 2, 0);
  lbl(b, title, col, &lv_font_montserrat_28, 16, 10);
  lv_obj_t *v = lbl(b, big, C_LIGHT, &lv_font_montserrat_48, 0, 0);
  lv_obj_align(v, LV_ALIGN_TOP_RIGHT, -16, 46);
  lv_obj_t *t = lbl(b, sub, C_DIM, CG_SMALL, 0, 0);
  lv_obj_align(t, LV_ALIGN_BOTTOM_RIGHT, -16, -8);
}
static void cgArrow(lv_obj_t *scr, int x, int y, int dir, uint32_t col) {  // dir: 1 right, -1 left, 0 none
  if (!dir) return;
  char a[16];
  snprintf(a, sizeof(a), dir > 0 ? LV_SYMBOL_RIGHT LV_SYMBOL_RIGHT : LV_SYMBOL_LEFT LV_SYMBOL_LEFT);
  lbl(scr, a, col, &lv_font_montserrat_28, x, y);
}
static void showChargerDash(lv_obj_t *scr, const bluetti_live_t &L) {
  const int mx = 228;
  bool live = liveUnit(cur);
  char t[48], big[24], sub[48];
  g_cgShownSig = cgSig(L);
  snprintf(t, sizeof(t), "Unit %d  Charger 2", cur + 1);
  lbl(scr, t, C_LIGHT, &lv_font_montserrat_48, mx, 71);
  lv_obj_t *st = lbl(scr, live ? "CONNECTED" : "CONN", live ? C_GREEN : C_AMBER, &lv_font_montserrat_28, 0, 0);
  lv_obj_align(st, LV_ALIGN_TOP_RIGHT, -12, 84);
  // left: inputs
  snprintf(big, sizeof(big), "%d W", L.cgSolarW);
  snprintf(sub, sizeof(sub), "%.1f V  %.2f A", L.cgSolarDV / 10.0f, L.cgSolarCA / 100.0f);
  cgBox(scr, mx, 134, 320, 150, C_AMBER, "SOLAR", big, sub);
  // the car side: its voltage large (the D+ / alternator level the owners watch),
  // watts below, and whether the charger sees D+ (engine running)
  snprintf(big, sizeof(big), "%.1f V", L.cgAltDV / 10.0f);
  snprintf(sub, sizeof(sub), "%d W  %.2f A", abs(L.cgAltW), fabsf(L.cgAltCA / 100.0f));  // the arrow shows the direction
  cgBox(scr, mx, 300, 320, 150, C_AMBER, "CAR BATTERY", big, sub);
  if (L.cgDplus >= 0) {
    // The bit is also on while a pack feeds the station with the engine off (masapp 2026-12-26): with
    // no charging voltage and nothing from the car it says nothing about the engine.
    const bool dpq = L.cgDplus && L.cgAltW <= 5 && L.cgAltDV < 126;
    lv_obj_t *dp = lbl(scr, dpq ? "D+ ?" : L.cgDplus ? "D+ ON" : "D+ OFF", L.cgDplus && !dpq ? C_GREEN : C_GRAYTX, CG_SMALL, 0, 0);
    lv_obj_set_pos(dp, mx + 320 - 16 - 90, 300 + 16);
    lv_obj_set_width(dp, 90);
    lv_obj_set_style_text_align(dp, LV_TEXT_ALIGN_RIGHT, 0);
  }
  // middle: the charger and its settings (set in the BLUETTI app)
  lv_obj_t *c = panel(scr, 618, 200, 250, 184, 0x082630, C_CYAN);
  lv_obj_set_style_border_width(c, 3, 0);
  lv_obj_t *cn = lbl(c, "CHARGER", C_CYAN, &lv_font_montserrat_28, 0, 0);
  lv_obj_align(cn, LV_ALIGN_TOP_MID, 0, 40);
  snprintf(sub, sizeof(sub), "set %.1f V", L.cgSetDV / 10.0f);
  lv_obj_t *c1 = lbl(c, sub, C_DIM, CG_SMALL, 0, 0);
  lv_obj_align(c1, LV_ALIGN_TOP_MID, 0, 96);
  snprintf(sub, sizeof(sub), "max %d W", L.cgSetW);
  lv_obj_t *c2 = lbl(c, sub, C_DIM, CG_SMALL, 0, 0);
  lv_obj_align(c2, LV_ALIGN_TOP_MID, 0, 126);
  clk(c, onCsOpen, LV_EVENT_CLICKED, nullptr);  // tap: the charge settings screen
  // right: outputs
  snprintf(big, sizeof(big), "%d W", abs(L.cgOutW));  // reverse charging takes it from the station: the arrow turns
  snprintf(sub, sizeof(sub), "%.1f V  %.2f A", L.cgOutDV / 10.0f, fabsf(L.cgOutCA / 100.0f));
  cgBox(scr, 940, 134, 337, 150, C_GREEN, "PPS (CHG)", big, sub);
  snprintf(big, sizeof(big), "%+d W", L.cgBatW);
  char stw[40];
  snprintf(sub, sizeof(sub), "%.1f V  %s", L.cgBatDV / 10.0f, tr(L.cgBatW > 5 ? "charging" : L.cgBatW < -5 ? "discharging" : "idle", stw, sizeof(stw)));
  if (L.soc < 0) snprintf(sub, sizeof(sub), "NO BATTERY");
  cgBox(scr, 940, 300, 337, 150, 0xC58CFF, "BATTERY PORT", big, sub);
  if (live && L.soc >= 0) {  // the % is the expansion battery's on this port (masapp 2026-12-25)
    snprintf(t, sizeof(t), "%d%%", L.soc);
    lbl(scr, t, C_GREEN, &lv_font_montserrat_28, 940 + 18, 300 + 62);
  }
  // arrows: which way the power flows now
  cgArrow(scr, 562, 214, L.cgSolarW > 5 ? 1 : 0, C_AMBER);
  cgArrow(scr, 562, 356, L.cgAltW > 5 ? 1 : L.cgAltW < -5 ? -1 : 0, C_AMBER);
  cgArrow(scr, 882, 214, L.cgOutW > 5 ? 1 : L.cgOutW < -5 ? -1 : 0, C_GREEN);
  cgArrow(scr, 882, 356, L.cgBatW > 5 ? 1 : L.cgBatW < -5 ? -1 : 0, 0xC58CFF);
  // DC5 / DC6 raw (where the DC HUB is expected; not decoded yet)
  char hub[96];  // room for any int16 values (-Werror=format-truncation)
  snprintf(hub, sizeof(hub), "DC5  %d.%d V  %d W      DC6  %d.%d V  %d W", L.cgPortDV[4] / 10, abs(L.cgPortDV[4] % 10),
           L.cgPortW[4], L.cgPortDV[5] / 10, abs(L.cgPortDV[5] % 10), L.cgPortW[5]);
  lbl(scr, hub, C_DIM, CG_SMALL, mx, 466);
  // buttons: POWER and SILENT share register 15600; REVERSE is shown only
  int by = 504, bh = 202, bw = 335, gx = 22;
  const char *names[2] = {"SYSTEM", "SILENT"};
  for (int i = 0; i < 2; i++) {
    int v = cgState(L, i);
    bool on = v == 1;
    uint32_t bd = on ? C_GREEN : C_GRAY, tx = on ? C_GREEN : C_GRAYTX;
    lv_obj_t *bt = panel(scr, mx + i * (bw + gx), by, bw, bh, on ? 0x06261B : 0x0C141B, bd);
    lv_obj_set_style_border_width(bt, 2, 0);
    lv_obj_t *n = lbl(bt, names[i], tx, &lv_font_montserrat_28, 0, 0);
    lv_obj_align(n, LV_ALIGN_TOP_MID, 0, 58);
    lv_obj_t *sv = lbl(bt, v < 0 ? "--" : on ? "ON" : "OFF", tx, &lv_font_montserrat_28, 0, 0);
    lv_obj_align(sv, LV_ALIGN_TOP_MID, 0, 118);
    clkq(bt, onCgSwitch, LV_EVENT_CLICKED, (void *)(intptr_t)i);
  }
  lv_obj_t *rb = panel(scr, mx + 2 * (bw + gx), by, bw, bh, 0x0C141B, C_GRAY);
  lv_obj_t *rn = lbl(rb, L.cgRev == 1 ? "REVERSE ON" : L.cgRev == 0 ? "REVERSE OFF" : "REVERSE --", C_GRAYTX,
                     &lv_font_montserrat_28, 0, 0);
  lv_obj_align(rn, LV_ALIGN_TOP_MID, 0, 46);
  const char *mode = L.cgRevMode == 1 ? "TRICKLE" : L.cgRevMode == 2 ? "PULSE" : L.cgRevMode == 4 ? "TOP-UP" : "";
  if (L.cgRevMode == 4) snprintf(sub, sizeof(sub), "%s %d W", mode, L.cgTopUpW);
  else snprintf(sub, sizeof(sub), "%s", mode);
  lv_obj_t *rm = lbl(rb, sub, C_AMBER, &lv_font_montserrat_28, 0, 0);
  lv_obj_align(rm, LV_ALIGN_TOP_MID, 0, 96);
  lv_obj_t *rh = lbl(rb, "tap to change", C_GRAYTX, CG_SMALL, 0, 0);
  lv_obj_align(rh, LV_ALIGN_TOP_MID, 0, 146);
  clk(rb, onCrOpen, LV_EVENT_CLICKED, nullptr);
}


// ---- Charger 2: charge settings (R15603 voltage, R15620 power) ----
// Same ranges and steps as the BLUETTI app. One change is sent at a time and
// the next waits 10 s, as the app asks; each is read back by the BLE task.
static int g_csV = -1, g_csW = -1;     // being edited (0.1 V, W)
static int g_csPendW = -1;             // power waiting for the 10 s gap
static int64_t g_csSentAt = 0;
static int g_csShownSig = 0;
static const char *g_csMsg = "";
static void showCgSet();
static int g_csWantV = -1, g_csWantW = -1;  // last values sent, until read back
static int csLeft() {  // whole seconds still to wait, rounded up (0 = may send)
  if (!g_csSentAt) return 0;
  int64_t us = g_csSentAt + 10000000 - esp_timer_get_time();
  return us > 0 ? (int)((us + 999999) / 1000000) : 0;
}
static int csSig() {
  bluetti_live_t L;
  bluetti_ble_get_live(cur, &L);
  if (g_csWantV >= 0 && L.cgSetDV == g_csWantV) g_csWantV = -1;
  if (g_csWantW >= 0 && L.cgSetW == g_csWantW) g_csWantW = -1;
  if (g_csWantV < 0 && g_csWantW < 0 && g_csPendW < 0 && !strcmp(g_csMsg, "sent - reading back")) g_csMsg = "set - read back OK";
  return L.cgSetDV * 7 + L.cgSetW * 13 + (int)L.connected * 3 + csLeft() * 31 + g_csPendW + (int)(intptr_t)g_csMsg;
}
static void csTick() {
  if (g_csPendW >= 0 && esp_timer_get_time() - g_csSentAt > 10500000 && liveUnit(cur)) {
    bluetti_ble_charger_setting(cur, 1, g_csPendW);
    g_csSentAt = esp_timer_get_time();
    g_csWantW = g_csPendW;
    g_csPendW = -1;
    g_csMsg = "sent - reading back";
  }
  if (csSig() != g_csShownSig && !uiBusy()) showCgSet();
}
static void onCsStep(lv_event_t *e) {
  int k = (int)(intptr_t)lv_event_get_user_data(e);
  static const int dv[4] = {-10, -1, 1, 10};
  static const int dw[6] = {-100, -10, -1, 1, 10, 100};
  if (k < 4) g_csV = LV_CLAMP(CG2_V_MIN_DV, g_csV + dv[k], CG2_V_MAX_DV);
  else g_csW = LV_CLAMP(CG2_W_MIN, g_csW + dw[k - 4], CG2_W_MAX);
  g_csMsg = "";
  showCgSet();
}
static void onCsSend(lv_event_t *) {
  bluetti_live_t L;
  bluetti_ble_get_live(cur, &L);
  if (!liveUnit(cur) || L.cgSetDV <= 0) { bluetti_sound_error(); g_csMsg = "not connected"; showCgSet(); return; }
  if (csLeft() > 0) { bluetti_sound_error(); g_csMsg = "wait 10 s"; showCgSet(); return; }
  bool chV = g_csV != L.cgSetDV, chW = g_csW != L.cgSetW;
  if (!chV && !chW) { g_csMsg = "nothing changed"; showCgSet(); return; }
  if (chV) {
    bluetti_ble_charger_setting(cur, 0, g_csV);
    g_csSentAt = esp_timer_get_time();
    g_csWantV = g_csV;
    g_csPendW = chW ? g_csW : -1;  // power follows after 10 s
  } else {
    bluetti_ble_charger_setting(cur, 1, g_csW);
    g_csSentAt = esp_timer_get_time();
    g_csWantW = g_csW;
  }
  g_csMsg = "sent - reading back";
  bluetti_sound_dc();
  showCgSet();
}
static void onCsOpen(lv_event_t *) {
  bluetti_live_t L;
  bluetti_ble_get_live(cur, &L);
  if (!liveUnit(cur) || L.cgSetDV <= 0) { bluetti_sound_error(); return; }
  g_csV = LV_CLAMP(CG2_V_MIN_DV, L.cgSetDV, CG2_V_MAX_DV);
  g_csW = LV_CLAMP(CG2_W_MIN, L.cgSetW, CG2_W_MAX);
  g_csMsg = "";
  showCgSet();
}
static void showCgSet() {
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, false);
  bluetti_live_t L;
  bluetti_ble_get_live(cur, &L);
  g_csShownSig = csSig();
  const int mx = 228;
  char t[112];
  snprintf(t, sizeof(t), "Unit %d  Charger 2  settings", cur + 1);
  lbl(scr, t, C_LIGHT, &lv_font_montserrat_48, mx, 66);
  for (int row = 0; row < 2; row++) {
    int y = 140 + row * 200;
    lv_obj_t *p = panel(scr, mx, y, 1049, 184, C_TILE, C_CYAN);
    lbl(p, row ? "CHARGING POWER (max W)" : "CHARGING VOLTAGE", C_CYAN, &lv_font_montserrat_28, 16, 8);
    if (row == 0) snprintf(t, sizeof(t), "now %.1f V  (%.1f - %.1f V)", L.cgSetDV / 10.0f, CG2_V_MIN_DV / 10.0f, CG2_V_MAX_DV / 10.0f);
    else snprintf(t, sizeof(t), "now %d W  (%d - %d W)", L.cgSetW, CG2_W_MIN, CG2_W_MAX);
    lv_obj_t *nw = lbl(p, t, C_DIM, CG_SMALL, 0, 14);
    lv_obj_align(nw, LV_ALIGN_TOP_RIGHT, -16, 14);
    if (row == 0) snprintf(t, sizeof(t), "%.1f V", g_csV / 10.0f);
    else snprintf(t, sizeof(t), "%d W", g_csW);
    lv_obj_t *v = lbl(p, t, C_LIGHT, &lv_font_montserrat_48, 0, 0);
    lv_obj_align(v, LV_ALIGN_TOP_MID, 0, 80);
    static const char *sv[4] = {"-1", "-0.1", "+0.1", "+1"};
    static const char *sw[6] = {"-100", "-10", "-1", "+1", "+10", "+100"};
    int n = row ? 6 : 4, half = n / 2;
    for (int i = 0; i < n; i++) {
      int bx = i < half ? 16 + i * 128 : 1049 - 16 - (n - i) * 128;
      lv_obj_t *b = panel(p, bx, 64, 116, 96, 0x0C141B, C_GRAY);
      lv_obj_t *bl = lbl(b, row ? sw[i] : sv[i], C_LIGHT, &lv_font_montserrat_28, 0, 0);
      lv_obj_center(bl);
      clk(b, onCsStep, LV_EVENT_CLICKED, (void *)(intptr_t)(row ? 4 + i : i));
    }
  }
  int left = csLeft();
  lv_obj_t *bk = panel(scr, mx, 556, 300, 120, 0x0C141B, C_SKY);
  lv_obj_t *bl = lbl(bk, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(bl);
  clk(bk, onBack, LV_EVENT_CLICKED, nullptr);
  bool wait = left > 0;
  lv_obj_t *sd = panel(scr, mx + 320, 556, 729, 120, wait ? 0x0C141B : 0x06261B, wait ? C_GRAY : C_GREEN);
  lv_obj_set_style_border_width(sd, 2, 0);
  if (wait) snprintf(t, sizeof(t), "WAIT %d s", left);
  else snprintf(t, sizeof(t), "SEND");
  lv_obj_t *sl = lbl(sd, t, wait ? C_GRAYTX : C_GREEN, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(sl);
  clkq(sd, onCsSend, LV_EVENT_CLICKED, nullptr);
  if (g_csPendW >= 0) snprintf(t, sizeof(t), "voltage sent; power %d W follows after 10 s", g_csPendW);
  else snprintf(t, sizeof(t), "%s", *g_csMsg ? g_csMsg : "only the changed item is sent; 10 s between changes (BLUETTI app rule)");
  lbl(scr, t, C_AMBER, CG_SMALL, mx, 524);
  g_screenTick = csTick;
}


// ---- Charger 2: reverse charging (station -> car battery) ----
// On/off and the mode go at the tap, like the app; top-up power needs SEND.
// Shares the 10 s gap with the charge settings.
static int g_crTop = -1;
static int g_crShownSig = 0;
static void showCgRev();
static int crSig() {
  bluetti_live_t L;
  bluetti_ble_get_live(cur, &L);
  return L.cgRev * 7 + L.cgRevMode * 13 + L.cgTopUpW * 17 + (int)L.connected * 3 + csLeft() * 31 + (int)(intptr_t)g_csMsg;
}
static void crTick() {
  if (crSig() != g_crShownSig && !uiBusy()) showCgRev();
}
static bool crCanSend(const bluetti_live_t &L) {
  if (!liveUnit(cur) || L.cgRev < 0) { bluetti_sound_error(); g_csMsg = "not connected"; return false; }
  if (csLeft() > 0) { bluetti_sound_error(); g_csMsg = "wait 10 s"; return false; }
  return true;
}
static void onCrSwitch(lv_event_t *e) {
  int on = (int)(intptr_t)lv_event_get_user_data(e);
  bluetti_live_t L;
  bluetti_ble_get_live(cur, &L);
  if (crCanSend(L) && L.cgRev != on) {
    bluetti_ble_charger_setting(cur, 2, on);
    g_csSentAt = esp_timer_get_time();
    g_csMsg = "sent - reading back";
    bluetti_sound_dc();
  }
  showCgRev();
}
static void onCrMode(lv_event_t *e) {
  int m = (int)(intptr_t)lv_event_get_user_data(e);
  bluetti_live_t L;
  bluetti_ble_get_live(cur, &L);
  if (crCanSend(L) && L.cgRevMode != m) {
    bluetti_ble_charger_setting(cur, 3, m);
    g_csSentAt = esp_timer_get_time();
    g_csMsg = "sent - reading back";
    bluetti_sound_dc();
  }
  showCgRev();
}
static void onCrStep(lv_event_t *e) {
  static const int d[4] = {-100, -10, 10, 100};
  g_crTop = LV_CLAMP(CG2_TOP_MIN, g_crTop + d[(int)(intptr_t)lv_event_get_user_data(e)], CG2_TOP_MAX);
  g_csMsg = "";
  showCgRev();
}
static void onCrSend(lv_event_t *) {
  bluetti_live_t L;
  bluetti_ble_get_live(cur, &L);
  if (crCanSend(L)) {
    if (g_crTop == L.cgTopUpW) g_csMsg = "nothing changed";
    else {
      bluetti_ble_charger_setting(cur, 4, g_crTop);
      g_csSentAt = esp_timer_get_time();
      g_csMsg = "sent - reading back";
      bluetti_sound_dc();
    }
  }
  showCgRev();
}
static void onCrOpen(lv_event_t *) {
  bluetti_live_t L;
  bluetti_ble_get_live(cur, &L);
  if (!liveUnit(cur) || L.cgRev < 0) { bluetti_sound_error(); return; }
  g_crTop = LV_CLAMP(CG2_TOP_MIN, L.cgTopUpW, CG2_TOP_MAX);
  g_csMsg = "";
  showCgRev();
}
static void showCgRev() {
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, false);
  bluetti_live_t L;
  bluetti_ble_get_live(cur, &L);
  if (!strcmp(g_csMsg, "sent - reading back") && csLeft() == 0) g_csMsg = "";
  g_crShownSig = crSig();
  const int mx = 228;
  char t[112];
  snprintf(t, sizeof(t), "Unit %d  Charger 2  reverse charging", cur + 1);
  lbl(scr, t, C_LIGHT, &lv_font_montserrat_48, mx, 66);
  lbl(scr, "station -> car battery. Stops by itself when the car battery reaches 12.6 V.", C_DIM, CG_SMALL, mx, 124);
  auto btn = [&](int x, int y, int w, int h, const char *txt, bool sel, lv_event_cb_t cb, int arg) {
    lv_obj_t *b = panel(scr, x, y, w, h, sel ? 0x06261B : 0x0C141B, sel ? C_GREEN : C_GRAY);
    lv_obj_set_style_border_width(b, 2, 0);
    lv_obj_t *l = lbl(b, txt, sel ? C_GREEN : C_LIGHT, &lv_font_montserrat_28, 0, 0);
    lv_obj_center(l);
    clkq(b, cb, LV_EVENT_CLICKED, (void *)(intptr_t)arg);
  };
  // on / off
  btn(mx, 162, 516, 96, "ON", L.cgRev == 1, onCrSwitch, 1);
  btn(mx + 533, 162, 516, 96, "OFF", L.cgRev == 0, onCrSwitch, 0);
  // mode
  lbl(scr, "MODE", C_CYAN, &lv_font_montserrat_28, mx, 272);
  btn(mx, 310, 338, 96, "TRICKLE", L.cgRevMode == 1, onCrMode, 1);
  btn(mx + 355, 310, 338, 96, "PULSE", L.cgRevMode == 2, onCrMode, 2);
  btn(mx + 710, 310, 339, 96, "TOP-UP", L.cgRevMode == 4, onCrMode, 4);
  // top-up power
  lv_obj_t *p = panel(scr, mx, 420, 1049, 110, C_TILE, C_CYAN);
  lbl(p, "TOP-UP POWER", C_CYAN, CG_SMALL, 16, 6);
  snprintf(t, sizeof(t), "now %d W  (%d - %d W)", L.cgTopUpW, CG2_TOP_MIN, CG2_TOP_MAX);
  lv_obj_t *nw = lbl(p, t, C_DIM, CG_SMALL, 0, 6);
  lv_obj_align(nw, LV_ALIGN_TOP_RIGHT, -16, 6);
  snprintf(t, sizeof(t), "%d W", g_crTop);
  lv_obj_t *v = lbl(p, t, C_LIGHT, &lv_font_montserrat_48, 0, 0);
  lv_obj_align(v, LV_ALIGN_TOP_MID, 0, 44);
  static const char *st[4] = {"-100", "-10", "+10", "+100"};
  for (int i = 0; i < 4; i++) {
    int bx = i < 2 ? 16 + i * 128 : 1049 - 16 - (4 - i) * 128;
    lv_obj_t *b = panel(p, bx, 36, 116, 64, 0x0C141B, C_GRAY);
    lv_obj_t *bl = lbl(b, st[i], C_LIGHT, &lv_font_montserrat_28, 0, 0);
    lv_obj_center(bl);
    clk(b, onCrStep, LV_EVENT_CLICKED, (void *)(intptr_t)i);
  }
  int left = csLeft();
  snprintf(t, sizeof(t), "%s", *g_csMsg ? g_csMsg : "ON / OFF and MODE are sent at the tap; 10 s between changes");
  lbl(scr, t, C_AMBER, CG_SMALL, mx, 538);
  lv_obj_t *bk = panel(scr, mx, 572, 300, 104, 0x0C141B, C_SKY);
  lv_obj_t *bl = lbl(bk, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(bl);
  clk(bk, onBack, LV_EVENT_CLICKED, nullptr);
  bool wait = left > 0;
  lv_obj_t *sd = panel(scr, mx + 320, 572, 729, 104, wait ? 0x0C141B : 0x06261B, wait ? C_GRAY : C_GREEN);
  lv_obj_set_style_border_width(sd, 2, 0);
  if (wait) snprintf(t, sizeof(t), "WAIT %d s", left);
  else snprintf(t, sizeof(t), "SEND TOP-UP POWER");
  lv_obj_t *sl = lbl(sd, t, wait ? C_GRAYTX : C_GREEN, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(sl);
  clkq(sd, onCrSend, LV_EVENT_CLICKED, nullptr);
  g_screenTick = crTick;
}

// ---- BLUETTI Charger 1 ----
#ifndef C_RED
#define C_RED 0xFF6B6B
#endif
// Read from BLUETTI's own firmware notes, not yet seen on a unit. Where those
// notes disagree, the TYPE screen shows both readings next to each other so an
// owner can pick the one that matches the BLUETTI app (A / B per item).
static void showCg1Type();
static void showCharger1Dash(lv_obj_t *scr, const bluetti_live_t &L) {
  const int mx = 228;
  bool live = liveUnit(cur);
  char t[48], big[24], sub[48];
  g_cgShownSig = cgSig(L);
  snprintf(t, sizeof(t), "Unit %d  Charger 1", cur + 1);
  {
    // long press on the heading: the raw-value screen (for looking into a
    // unit that reads oddly); the readings themselves are fixed to A
    lv_obj_t *hd = lbl(scr, t, C_LIGHT, &lv_font_montserrat_48, mx, 71);
    lv_obj_add_flag(hd, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(hd, 12);
    lv_obj_add_event_cb(hd, [](lv_event_t *) { showCg1Type(); }, LV_EVENT_LONG_PRESSED, nullptr);
  }
  bool fault = live && L.cgState && !(L.cgState & 2);
  bool working = (L.cgState & 1) || L.cgOutW > 5;  // some units keep the state bit at 0 while charging
  snprintf(t, sizeof(t), "%s", !live ? "CONN" : fault ? "FAULT" : working ? "WORKING" : "STANDBY");
  lv_obj_t *st = lbl(scr, t, !live ? C_AMBER : fault ? C_RED : working ? C_GREEN : C_DIM, &lv_font_montserrat_28, 0, 0);
  lv_obj_align(st, LV_ALIGN_TOP_RIGHT, -12, 84);
  // car battery
  // The Charger 1 gives no car-side current or power (masapp, SCR0020/21:
  // R15510 volts only), so the car battery shows its voltage, not watts.
  snprintf(big, sizeof(big), "%.1f V", L.cgCarDV / 10.0f);
  snprintf(sub, sizeof(sub), "%s", L.cgBatType == 1 ? "12V lead" : L.cgBatType == 2 ? "24V lead" : "");
  cgBox(scr, mx, 200, 320, 184, C_AMBER, "CAR BATTERY", big, sub);
  // charger
  lv_obj_t *c = panel(scr, 618, 200, 250, 184, 0x082630, C_CYAN);
  lv_obj_set_style_border_width(c, 3, 0);
  lv_obj_t *cn = lbl(c, "CHARGER", C_CYAN, &lv_font_montserrat_28, 0, 0);
  lv_obj_align(cn, LV_ALIGN_TOP_MID, 0, 40);
  int mode = (L.cgState >> 3) & 15;
  const char *mn = mode == 1 ? "mode: CUSTOM" : mode >= 3 && mode <= 5 ? "mode: AUTO" : "";
  lv_obj_t *c1 = lbl(c, mn, C_DIM, CG_SMALL, 0, 0);
  lv_obj_align(c1, LV_ALIGN_TOP_MID, 0, 96);
  if (L.cgFault) {
    snprintf(sub, sizeof(sub), "fault %d", L.cgFault);
    lv_obj_t *c2 = lbl(c, sub, C_RED, CG_SMALL, 0, 0);
    lv_obj_align(c2, LV_ALIGN_TOP_MID, 0, 126);
  }
  // station
  // The voltage the charger puts out matters as much as the watts (masapp:
  // a wrong charge voltage can harm the station), so both are shown large.
  {
    lv_obj_t *b = panel(scr, 940, 200, 337, 184, C_TILE, C_GREEN);
    lv_obj_set_style_border_width(b, 2, 0);
    lbl(b, "TO STATION", C_GREEN, &lv_font_montserrat_28, 16, 10);
    snprintf(sub, sizeof(sub), "%.1f A", L.cgOutCA / 100.0f);
    lv_obj_t *a = lbl(b, sub, C_DIM, CG_SMALL, 0, 0);
    lv_obj_align(a, LV_ALIGN_TOP_RIGHT, -16, 16);
    snprintf(big, sizeof(big), "%d W", L.cgOutW);
    lv_obj_t *w = lbl(b, big, C_LIGHT, &lv_font_montserrat_48, 0, 0);
    lv_obj_align(w, LV_ALIGN_TOP_RIGHT, -16, 50);
    snprintf(big, sizeof(big), "%.1f V", L.cgOutDV / 10.0f);
    lv_obj_t *v = lbl(b, big, C_LIGHT, &lv_font_montserrat_48, 0, 0);
    lv_obj_align(v, LV_ALIGN_TOP_RIGHT, -16, 112);
  }
  cgArrow(scr, 562, 280, (L.cgFlow & 1) || L.cgAltW > 5 || L.cgOutW > 5 ? 1 : 0, C_AMBER);
  cgArrow(scr, 882, 280, (L.cgFlow & 2) || L.cgOutW > 5 ? 1 : 0, C_GREEN);
  // no TOTAL row: the Charger 1 doesn't count energy (stays 0.0), and the
  // tester didn't want the Tab5 to count it either (masapp)
  // buttons: OUTPUT and SILENT across the width (no TYPE button: the A
  // readings were confirmed on masapp's unit)
  int by = 504, bh = 202, gx = 22, bw = (1049 - gx) / 2;
  const char *names[2] = {"OUTPUT", "SILENT"};
  for (int i = 0; i < 2; i++) {
    int v = cgState(L, i);
    bool on = v == 1;
    uint32_t bd = on ? C_GREEN : C_GRAY, tx = on ? C_GREEN : C_GRAYTX;
    lv_obj_t *bt = panel(scr, mx + i * (bw + gx), by, bw, bh, on ? 0x06261B : 0x0C141B, bd);
    lv_obj_set_style_border_width(bt, 2, 0);
    lv_obj_t *n = lbl(bt, names[i], tx, &lv_font_montserrat_28, 0, 0);
    lv_obj_align(n, LV_ALIGN_TOP_MID, 0, 58);
    lv_obj_t *sv = lbl(bt, v < 0 ? "--" : on ? "ON" : "OFF", tx, &lv_font_montserrat_28, 0, 0);
    lv_obj_align(sv, LV_ALIGN_TOP_MID, 0, 118);
    clkq(bt, onCgSwitch, LV_EVENT_CLICKED, (void *)(intptr_t)i);
  }
}
// TYPE screen: each disputed item with both readings, live, and an A / B switch.
static int g_cg1TypeSig = 0;
static void cg1TypeTick() {
  static int n = 0;
  if (++n % 5) return;  // ~2 s
  bluetti_live_t L;
  bluetti_ble_get_live(cur, &L);
  int sg = cgBlkSig(L) ^ cgSig(L) ^ (L.cgPortW[0] * 7 + L.cgPortW[1] * 13 + L.cgPortW[2] * 17 + L.cgR513 * 19 + L.cgTot[0] + L.cgTot[1] * 3);
  if (sg != g_cg1TypeSig && !uiBusy()) showCg1Type();
}
static void onCg1Pick(lv_event_t *e) {
  int bit = (int)(intptr_t)lv_event_get_user_data(e);
  bluetti_ble_cg1_type(bluetti_ble_cg1_type_get() ^ bit);
  ui_settings_save();
  bluetti_sound_tap();
  showCg1Type();
}
static void showCg1Type() {
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, false);
  bluetti_live_t L;
  bluetti_ble_get_live(cur, &L);
  const int mx = 228;
  int ty = bluetti_ble_cg1_type_get();
  g_cg1TypeSig = cgBlkSig(L) ^ cgSig(L) ^ (L.cgPortW[0] * 7 + L.cgPortW[1] * 13 + L.cgPortW[2] * 17 + L.cgR513 * 19 + L.cgTot[0] + L.cgTot[1] * 3);
  lbl(scr, "CHARGER 1  TYPE", C_CYAN, &lv_font_montserrat_48, mx, 66);
  lbl(scr, "Pick the reading that matches the BLUETTI app. Tap a row to switch A / B.", C_DIM, CG_SMALL, mx, 130);
  auto u32 = [](uint16_t lo, uint16_t hi, bool hiFirst) {
    return hiFirst ? (int)(((uint32_t)lo << 16) | hi) : (int)(((uint32_t)hi << 16) | lo);
  };
  char a[64], b[64];
  struct Row { const char *title; int bit; };
  const Row rows[3] = {{"STATION POWER", 1}, {"32-BIT ORDER", 2}, {"PORTS", 4}};
  for (int i = 0; i < 3; i++) {
    int y = 170 + i * 112;
    bool isB = ty & rows[i].bit;
    lv_obj_t *p = panel(scr, mx, y, 1049, 100, C_TILE, C_TILE_BD);
    clk(p, onCg1Pick, LV_EVENT_CLICKED, (void *)(intptr_t)rows[i].bit);
    lbl(p, rows[i].title, C_SKY, &lv_font_montserrat_28, 16, 8);
    if (i == 0) {
      snprintf(a, sizeof(a), "A: R15513 = %d W", L.cgR513);
      snprintf(b, sizeof(b), "B: port = %d W", abs(L.cgPortW[(ty & 4) ? 1 : 2]));
    } else if (i == 1) {
      snprintf(a, sizeof(a), "A: in %d / out %d W", u32(L.cgTot[0], L.cgTot[1], false), u32(L.cgTot[2], L.cgTot[3], false));
      snprintf(b, sizeof(b), "B: in %d / out %d W", u32(L.cgTot[0], L.cgTot[1], true), u32(L.cgTot[2], L.cgTot[3], true));
    } else {
      snprintf(a, sizeof(a), "A: car DC1 %d W, stn DC3 %d W", abs(L.cgPortW[0]), abs(L.cgPortW[2]));
      snprintf(b, sizeof(b), "B: car DC3 %d W, stn DC2 %d W", abs(L.cgPortW[2]), abs(L.cgPortW[1]));
    }
    lbl(p, a, isB ? C_DIM : C_GREEN, CG_SMALL, 16, 56);
    lbl(p, b, isB ? C_GREEN : C_DIM, CG_SMALL, 540, 56);
    lv_obj_t *tag = lbl(p, isB ? "B" : "A", C_GREEN, &lv_font_montserrat_48, 0, 0);
    lv_obj_align(tag, LV_ALIGN_TOP_RIGHT, -20, 6);
  }
  char raw[192];
  snprintf(raw, sizeof(raw), "raw  DC1 %d.%dV %dW   DC2 %d.%dV %dW   DC3 %d.%dV %dW   R15511 %d  R15512 %d",
           L.cgPortDV[0] / 10, abs(L.cgPortDV[0] % 10), L.cgPortW[0], L.cgPortDV[1] / 10, abs(L.cgPortDV[1] % 10), L.cgPortW[1],
           L.cgPortDV[2] / 10, abs(L.cgPortDV[2] % 10), L.cgPortW[2], L.cgR511, L.cgR512);
  lbl(scr, raw, C_DIM, CG_SMALL, mx, 506);
  // the whole 15510-15530 block: some Charger 1 units leave the port registers at 0
  for (int row = 0; row < 2; row++) {
    int n = 0, k0 = row ? 11 : 0, k1 = row ? 21 : 11;
    n += snprintf(raw + n, sizeof(raw) - n, "%d:", 15510 + k0);
    for (int k = k0; k < k1 && n < (int)sizeof(raw) - 8; k++) n += snprintf(raw + n, sizeof(raw) - n, " %u", L.cgBlk[k]);
    lbl(scr, raw, C_DIM, CG_SMALL, mx, 540 + row * 30);
  }
  lv_obj_t *bk = panel(scr, mx, 616, 240, 64, 0x0C141B, C_SKY);
  lv_obj_t *bl = lbl(bk, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(bl);
  clk(bk, onBack, LV_EVENT_CLICKED, nullptr);
  g_screenTick = cg1TypeTick;
}


// ---- units on registered standalone CoreS3s, shown after the Tab5's own ----
static bool remoteUnit(int code, dpc_unit_t *out) {  // the unit's last values, false if not reachable now
  int k = code / 100, st = code % 100;
  dpc_net_t n = bluetti_dpc_net(k);
  if (n != DPC_NET_BLE && n != DPC_NET_WIFI) return false;
  dpc_unit_t u[DPC_UNITS];
  int nu = bluetti_dpc_units(k, u, DPC_UNITS);
  for (int j = 0; j < nu; j++)
    if (u[j].st == st) {
      *out = u[j];
      return true;
    }
  return false;
}
// all reachable CoreS3 units, in order (k * 100 + st)
static int remoteList(int *codes, int max) {
  int n = 0;
  for (int k = 0; k < bluetti_dpc_count(); k++) {
    dpc_net_t net = bluetti_dpc_net(k);
    if (net != DPC_NET_BLE && net != DPC_NET_WIFI) continue;
    dpc_unit_t u[DPC_UNITS];
    int nu = bluetti_dpc_units(k, u, DPC_UNITS);
    for (int j = 0; j < nu && n < max; j++) codes[n++] = k * 100 + u[j].st;
  }
  return n;
}
static void remoteSwitch(int code, bool ac) {
  dpc_unit_t u;
  if (!remoteUnit(code, &u) || !u.connected) {
    bluetti_sound_error();
    return;
  }
  bool nv = ac ? !(u.ac > 0) : !(u.dc > 0);
  if (!bluetti_dpc_switch(code / 100, code % 100, ac, nv)) {
    bluetti_sound_error();
    return;
  }
  if (ac) bluetti_sound_ac();
  else bluetti_sound_dc();
  char t[48];
  snprintf(t, sizeof(t), "%s unit %d %s %s", bluetti_dpc_tag(code / 100), code % 100, ac ? "AC" : "DC", nv ? "ON" : "OFF");
  ui_event(-1, t, "screen");
}
static void remoteLed(int code) {  // off -> cool -> warm -> SOS -> off, as on the Tab5's units
  dpc_detail_t d;
  if (!bluetti_dpc_detail(code, &d) || !d.connected || !d.hasLed) {
    bluetti_sound_error();
    return;
  }
  int m = ((d.led > 0 ? d.led : 0) + 1) & 3;
  if (!bluetti_dpc_led(code / 100, code % 100, m)) {
    bluetti_sound_error();
    return;
  }
  bluetti_sound_led();
  char t[48];
  snprintf(t, sizeof(t), "%s unit %d LED %d", bluetti_dpc_tag(code / 100), code % 100, m);
  ui_event(-1, t, "screen");
}
static void onRemoteAc(lv_event_t *e) { remoteSwitch((int)(intptr_t)lv_event_get_user_data(e), true); }
static void onRemoteDc(lv_event_t *e) { remoteSwitch((int)(intptr_t)lv_event_get_user_data(e), false); }
static void showDashboard();
static void onPickRemote(lv_event_t *e) {
  g_remote = (int)(intptr_t)lv_event_get_user_data(e);
  showDashboard();
}
static void showRemoteCharger(lv_obj_t *scr, const dpc_unit_t &u) {
  // A linked unit's Charger: the link carries only the basics (no solar/car/PPS split),
  // so show a simple charger view instead of the normal power-station screen.
  char t[48];
  snprintf(t, sizeof(t), "%s-%d  %.14s", bluetti_dpc_tag(g_remote / 100), g_remote % 100, u.model);
  lbl(scr, t, C_LIGHT, &lv_font_montserrat_48, 228, 71);
  char big[24];
  snprintf(big, sizeof(big), "%d%%", u.soc);
  cgBox(scr, 228, 180, 337, 150, C_SKY, "SOC", big, "");
  snprintf(big, sizeof(big), "%d W", u.dcIn);
  cgBox(scr, 585, 180, 337, 150, C_AMBER, "IN", big, "solar + car");
  snprintf(big, sizeof(big), "%d W", u.dcOut);
  cgBox(scr, 942, 180, 337, 150, C_GREEN, "OUT", big, "to station");
  lbl(scr, "Charger: open it on the Tab5 it is linked to for full detail", C_DIM, &lv_font_montserrat_20, 228, 360);
}
static void showDashboard() {
  g_pendingShow = showDashboard;
  g_screen = 0;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, false);
  // A CoreS3's unit: the same screen, from what the CoreS3 reports (/api/unit)
  static Unit s_ru;
  dpc_detail_t rd = {};
  const bool remote = g_remote >= 0;
  if (remote) {
    g_remoteSig = bluetti_dpc_sig();
    bool okd = bluetti_dpc_detail(g_remote, &rd);
    dpc_unit_t ru = {};
    bool oku = remoteUnit(g_remote, &ru);
    if (oku && ru.ac < 0) { showRemoteCharger(scr, ru); return; }
    memset(&s_ru, 0, sizeof(s_ru));
    if (okd) {
      snprintf(s_ru.model, sizeof(s_ru.model), "%s", rd.model);
      s_ru.soc = rd.soc;
      s_ru.tempC = rd.temp > -100 ? rd.temp : 0;  // unknown: shown as for the Tab5's own units
      s_ru.acInW = rd.acIn;
      s_ru.acOutW = rd.acOut;
      s_ru.dcInW = rd.dcIn;
      s_ru.dcOutW = rd.dcOut;
      s_ru.acOn = rd.ac > 0;
      s_ru.dcOn = rd.dc > 0;
      s_ru.ledMode = rd.led > 0 ? rd.led : 0;
      s_ru.ledOn = rd.led > 0;
      s_ru.remainKWh = rd.remWh >= 0 ? rd.remWh / 1000.0f : 0;
      s_ru.calcPct = rd.calcPct10 >= 0 ? rd.calcPct10 / 10.0f : (float)rd.soc;
      s_ru.hourInWh = rd.hourIn;
      s_ru.hourOutWh = rd.hourOut;
      s_ru.totalInWh = rd.totIn;
      s_ru.totalOutWh = rd.totOut;
      s_ru.packV = rd.packV > 0 ? rd.packV : 0;
      s_ru.packI = rd.packI;
      s_ru.charging = rd.chg == 1 || (rd.chg < 0 && rd.acIn + rd.dcIn > rd.acOut + rd.dcOut);
    } else if (oku) {  // the first moment: the list's values
      snprintf(s_ru.model, sizeof(s_ru.model), "%s", ru.model);
      s_ru.soc = ru.soc;
      s_ru.tempC = 0;
      s_ru.acInW = ru.acIn;
      s_ru.acOutW = ru.acOut;
      s_ru.dcInW = ru.dcIn;
      s_ru.dcOutW = ru.dcOut;
      s_ru.acOn = ru.ac > 0;
      s_ru.dcOn = ru.dc > 0;
      s_ru.charging = ru.acIn + ru.dcIn > ru.acOut + ru.dcOut;
      rd.connected = ru.connected;
    } else {
      snprintf(s_ru.model, sizeof(s_ru.model), "---");
      s_ru.soc = 0;
      s_ru.tempC = 0;
    }
  }
  if (!remote) {
    bluetti_live_t Lg;
    bluetti_ble_get_live(cur, &Lg);
    if (Lg.isCharger) {
      g_dashShown = units[cur];
      g_dashShownCur = cur;
      g_dashShownPanel = panelMode;
      if (Lg.cgKind == 1) showCharger1Dash(scr, Lg);
      else showChargerDash(scr, Lg);
      return;
    }
  }
  Unit &u = remote ? s_ru : units[cur];
  if (!remote) {
    g_dashShown = u;  // sync snapshot so the live loop won't redraw until data moves
    g_dashShownCur = cur;
    g_dashShownPanel = panelMode;
  }

  const int mx = 228, gx = 22, tw = 335, th = 104, bw = 335;
  char buf[24];

  const int hy = 71;  // single header row, all at 48 pt; centred between the status bar (56) and the first tile row (142)
  bool curLive = remote ? rd.connected : liveUnit(cur);
  bool discharging = (u.acOutW + u.dcOutW) > 0;
  uint32_t socCol = u.soc <= 15 ? C_AMBER : (u.soc <= 40 ? C_SKY : C_GREEN);
  // abbreviated state so the whole row fits on one line even for long models
  const char *dstate = !curLive ? "CONN" : (u.charging ? "CHG" : discharging ? "DISCHG" : "IDLE");
  uint32_t dcol = !curLive ? C_AMBER : (u.charging ? C_GREEN : discharging ? C_SKY : C_DIM);
  int hx = mx;
  char um[48];
  if (remote) snprintf(um, sizeof(um), "%s-%d  %.14s", bluetti_dpc_tag(g_remote / 100), g_remote % 100, u.model);
  else snprintf(um, sizeof(um), "Unit %d  %.14s", cur + 1, u.model);
  lv_obj_t *uml = lbl(scr, um, C_LIGHT, &lv_font_montserrat_48, hx, hy);
  lv_obj_update_layout(uml);
  hx += lv_obj_get_width(uml) + 28;
  snprintf(buf, sizeof(buf), "%d%%", u.soc);
  lv_obj_t *socl = lbl(scr, buf, socCol, &lv_font_montserrat_48, hx, hy);
  lv_obj_update_layout(socl);
  hx += lv_obj_get_width(socl) + 24;
  lv_obj_t *dstl = lbl(scr, dstate, dcol, &lv_font_montserrat_48, hx, hy);
  if (remote && !rd.valid && bluetti_dpc_detail_old())  // REMAIN, HOUR / TOTAL, temperature need the newer CoreS3 program
    lbl(scr, "Update the CoreS3 to 2026-12-22g or later for all values", C_AMBER, &lv_font_montserrat_20, mx, 118);

  // time to full / empty — CoreS3 style: one figure, station estimate or our own
  TimeEst te;
  if (remote) {  // the CoreS3's own figure (the station's, or its last-hour average)
    te.ok = rd.valid && rd.tlOk;
    te.station = rd.tlSt;
    te.charging = rd.tlChg;
    te.idle = rd.tlIdle;
    te.hours = rd.tlMin / 60.0f;
  } else {
    bluetti_live_t Lc;
    bluetti_ble_get_live(cur, &Lc);
    int capc = effCap(cur, Lc.model);  // main + expansion battery
    te = timeEstimate(cur, Lc, capc);
  }
  char lf[40];
  const char *lword = nullptr;  // LEFT / FULL, drawn smaller in front of the time
  uint32_t tcol = 0xEAFFF8;
  if (!te.ok) {
    snprintf(lf, sizeof(lf), "---");
  } else if (te.idle) {
    snprintf(lf, sizeof(lf), "IDLE");
    tcol = C_DIM;
  } else {
    char hb[16];
    hmText(te.hours, hb, sizeof(hb));
    // "~" marks our own estimate (no station figure); FULL when charging, else LEFT
    snprintf(lf, sizeof(lf), "%s%s", te.station ? "" : "~", hb);
    lword = te.charging ? "FULL" : "LEFT";
    tcol = te.charging ? C_GREEN : 0xEAFFF8;
  }
  lv_obj_t *lft = lbl(scr, lf, tcol, &lv_font_montserrat_48, 0, 0);
  lv_obj_align(lft, LV_ALIGN_TOP_RIGHT, -24, hy);
  if (lword) {  // the word in the 28 pt font, on the same baseline, left of the time
    lv_obj_update_layout(lft);
    lv_obj_t *lw = lbl(scr, lword, tcol, &lv_font_montserrat_28, 0, 0);
    lv_obj_update_layout(lw);
    lv_obj_set_pos(lw, lv_obj_get_x(lft) - lv_obj_get_width(lw) - 12, hy + 14);
    lft = lw;  // the left end of the whole figure, for the overlap check below
  }
  // long model names: the state ran into LEFT / FULL. Then the model goes to
  // 28 pt (same baseline) and the percent and state move left with it.
  lv_obj_update_layout(scr);
  if (lv_obj_get_x(dstl) + lv_obj_get_width(dstl) + 16 > lv_obj_get_x(lft)) {
    int w0 = lv_obj_get_width(uml);
    lv_obj_set_style_text_font(uml, &lv_font_montserrat_28, 0);
    lv_obj_set_y(uml, hy + 14);
    lv_obj_update_layout(uml);
    int dx = w0 - lv_obj_get_width(uml);
    lv_obj_set_x(socl, lv_obj_get_x(socl) - dx);
    lv_obj_set_x(dstl, lv_obj_get_x(dstl) - dx);
  }

  // tiles: col1 battery, col2 AC, col3 DC / row1 in-side, row2 out-side
  int ty1 = 142, ty2 = ty1 + th + 14;  // compacted up; header is one line now
  char acin[16], dcin[16], acout[16], dcout[16], rem[16], tmp[16];
  snprintf(rem, sizeof(rem), "%d Wh", (int)(u.remainKWh * 1000.0f + 0.5f));
  snprintf(tmp, sizeof(tmp), "%d C", u.tempC);
  fmtW(acin, sizeof(acin), u.acInW);
  fmtW(dcin, sizeof(dcin), u.dcInW);
  fmtW(acout, sizeof(acout), u.acOutW);
  fmtW(dcout, sizeof(dcout), u.dcOutW);
  tile(scr, mx + 0 * (tw + gx), ty1, tw, th, "REMAIN", rem, C_LIGHT);
  tile(scr, mx + 1 * (tw + gx), ty1, tw, th, "AC IN", acin, C_GREEN);
  tile(scr, mx + 2 * (tw + gx), ty1, tw, th, "DC IN", dcin, C_GREEN);
  tile(scr, mx + 0 * (tw + gx), ty2, tw, th, "TEMP", tmp, C_LIGHT);
  tile(scr, mx + 1 * (tw + gx), ty2, tw, th, "AC OUT", acout, C_SKY);
  tile(scr, mx + 2 * (tw + gx), ty2, tw, th, "DC OUT", dcout, C_SKY);

  // switch panel: tap cycles HOUR -> TOTAL -> REMAIN -> CELL (all real values)
  const int swH = 110;  // taller mode panel, text at 48 pt
  lv_obj_t *sw = panel(scr, mx, 380, 3 * tw + 2 * gx, swH, C_PANEL, C_PANEL_BD);
  clk(sw, onPanelTap, LV_EVENT_SHORT_CLICKED, nullptr);  // tap: next mode
  lv_obj_add_event_cb(sw, onCellOpen, LV_EVENT_LONG_PRESSED, nullptr);  // hold: CELL screen (also a button in CELL mode)
  const char *modeName = panelMode == 0 ? "HOUR" : panelMode == 1 ? "TOTAL" : panelMode == 2 ? "REMAIN" : "CELL";
  const int swY = 28;  // vertical offset to center the 48 pt text in the panel
  lbl(sw, modeName, C_CYAN, &lv_font_montserrat_48, 18, swY);
  char a[28], b[28];
  if (panelMode == 2) {
    // remaining energy + a finer % derived from the energy estimate
    snprintf(a, sizeof(a), "%d Wh", (int)(u.remainKWh * 1000.0f + 0.5f));
    snprintf(b, sizeof(b), "%.1f %%", u.calcPct);
  } else if (panelMode == 3) {
    // CoreS3's battery view: pack voltage and cell-side power (V x A)
    float v = u.packV / 100.0f, amp = u.packI / 10.0f;
    int cellW = (int)(v * amp + 0.5f);
    if (cellW < 0) cellW = -cellW;
    snprintf(a, sizeof(a), "%.2f V", v);
    snprintf(b, sizeof(b), "%s %d W", u.charging ? "IN" : "OUT", cellW);  // panel already says CELL
  } else {
    char in[16], out[16];
    if (panelMode == 0) {
      fmtWh(in, sizeof(in), u.hourInWh);
      fmtWh(out, sizeof(out), u.hourOutWh);
    } else {
      fmtWh(in, sizeof(in), u.totalInWh);
      fmtWh(out, sizeof(out), u.totalOutWh);
    }
    snprintf(a, sizeof(a), "IN %s", in);
    snprintf(b, sizeof(b), "OUT %s", out);
  }
  lbl(sw, a, C_GREEN, &lv_font_montserrat_48, 300, swY);
  lbl(sw, b, C_LIGHT, &lv_font_montserrat_48, 600, swY);
  if (panelMode == 3) {  // CELL mode: a tap button opens the per-cell screen
    // (a child object takes the tap itself, so it does not also cycle the mode)
    lv_obj_t *cb = panel(sw, 0, 0, 170, 52, 0x0A1A14, C_CYAN);
    lv_obj_set_style_border_width(cb, 2, 0);
    lv_obj_set_style_radius(cb, 26, 0);
    lv_obj_align(cb, LV_ALIGN_RIGHT_MID, -10, 0);
    lv_obj_t *cl = lbl(cb, "CELL >", C_CYAN, &lv_font_montserrat_28, 0, 0);
    lv_obj_center(cl);
    clk(cb, onCellOpen, LV_EVENT_CLICKED, nullptr);
  }

  // big buttons
  int by = 504, bh = 202;  // fills the space down to the bottom margin
  struct {
    const char *name, *on, *off;
    bool state;
    uint32_t onBg, onBd, onTx;
    lv_event_cb_t cb;
  } btns[3] = {
      {"AC", "ON", "OFF", u.acOn, 0x06261B, C_GREEN, C_GREEN, onAC},
      {"DC", "ON", "OFF", u.dcOn, 0x06261B, C_GREEN, C_GREEN, onDC},
      {"LED", ledName(remote ? -1 : cur, 1), "OFF", u.ledOn, 0x231A06, C_AMBER, C_AMBER, onLED},
  };
  for (int i = 0; i < 3; i++) {
    uint32_t bg = btns[i].state ? btns[i].onBg : 0x0C141B;
    uint32_t bd = btns[i].state ? btns[i].onBd : C_GRAY;
    uint32_t tx = btns[i].state ? btns[i].onTx : C_GRAYTX;
    if (g_hiCon == 2) {  // light look: solid buttons with white letters (off = the blue of the tabs)
      bool led = i == 2;
      bg = btns[i].state ? (led ? RAW(0xE39A1E) : RAW(0x26A86B)) : RAW(0x5E8FE8);
      bd = btns[i].state ? (led ? RAW(0xB87610) : RAW(0x16804F)) : RAW(0x3F6FCB);
      tx = RAW(0xFFFFFF);
    }
    lv_obj_t *bt = panel(scr, mx + i * (bw + gx), by, bw, bh, bg, bd);
    lv_obj_set_style_border_width(bt, 2, 0);
    lv_obj_t *n = lbl(bt, btns[i].name, tx, &lv_font_montserrat_28, 0, 0);
    lv_obj_align(n, LV_ALIGN_TOP_MID, 0, 58);
    const char *sub = (i == 2) ? ledName(remote ? -1 : cur, u.ledMode) : (btns[i].state ? btns[i].on : btns[i].off);
    if (remote && i == 2 && !rd.hasLed) sub = "---";  // this model has no built-in light
    lv_obj_t *s = lbl(bt, sub, tx, &lv_font_montserrat_28, 0, 0);
    lv_obj_align(s, LV_ALIGN_TOP_MID, 0, 118);
    clkq(bt, btns[i].cb, LV_EVENT_CLICKED, nullptr);  // AC/DC/LED play their own sound
  }
}

// 4-up overview: tap a card to select that unit (no LED here)
// "320 W" / "1.2 kW"
static void wattStr(int w, char *buf, size_t n) {
  if (w >= 1000) snprintf(buf, n, "%.1fkW", w / 1000.0f);
  else snprintf(buf, n, "%dW", w);
}
// AC/DC toggle button inside an overview card
static void ovBtn(lv_obj_t *card, int x, int y, int w, int h, const char *txt, bool on, lv_event_cb_t cb, int unit) {
  bool lt = g_hiCon == 2;  // light look: same solid buttons as the big ones
  lv_obj_t *b = panel(card, x, y, w, h, lt ? (on ? RAW(0x26A86B) : RAW(0x5E8FE8)) : (on ? 0x0E2A1C : C_TILE),
                      lt ? (on ? RAW(0x16804F) : RAW(0x3F6FCB)) : (on ? C_GREEN : C_TILE_BD));
  lv_obj_set_style_border_width(b, 2, 0);
  lv_obj_t *t = lbl(b, txt, lt ? RAW(0xFFFFFF) : (on ? C_GREEN : C_GRAYTX), &lv_font_montserrat_28, 0, 0);
  lv_obj_center(t);
  clkq(b, cb, LV_EVENT_CLICKED, (void *)(intptr_t)unit);  // overview AC/DC play their own sound
}
// Overview: 2 pages of 4 units, side by side in one box that scrolls sideways.
static const int OV_W = 1050;
static int OV_PAGES = (BLUETTI_MAX_UNITS + 3) / 4;  // grows with the CoreS3s' units
static int g_ovPage = 0, g_ovBuilt = -1;  // page on screen / page whose cards exist
static lv_obj_t *g_ovBox = nullptr, *g_ovPageLbl = nullptr;
static void ovPageText() {
  char t[24];
  snprintf(t, sizeof(t), "%d/%d", g_ovPage + 1, OV_PAGES);
  lv_label_set_text(g_ovPageLbl, t);
}
static void onOvScroll(lv_event_t *) {
  g_scrollAt = lv_tick_get();
  int pg = (lv_obj_get_scroll_x(g_ovBox) + OV_W / 2) / OV_W;
  if (pg < 0) pg = 0;
  if (pg >= OV_PAGES) pg = OV_PAGES - 1;
  if (pg != g_ovPage) { g_ovPage = pg; ovPageText(); }
}
static void onOvPrev(lv_event_t *) { lv_obj_scroll_to_x(g_ovBox, (g_ovPage > 0 ? g_ovPage - 1 : 0) * OV_W, LV_ANIM_ON); }
static void onOvNext(lv_event_t *) { lv_obj_scroll_to_x(g_ovBox, (g_ovPage < OV_PAGES - 1 ? g_ovPage + 1 : g_ovPage) * OV_W, LV_ANIM_ON); }
static void onOvAdd(lv_event_t *) { showDevice(); }
// Why no more units can be added (shown on empty slots).
static const char *fullWhy() {
  if (bluetti_c6_links() < 5) return "needs the CoreS3 sub unit or the C6 update";
  if (!bluetti_relay_up()) return "more units need the CoreS3 sub unit";
  return "all slots in use";
}
// Can one more unit be registered? The Tab5's own C6 takes 3 (factory firmware)
// or 8 (our C6 build, read from its version); the rest need the CoreS3.
static bool roomForUnit() { return bluetti_ble_unit_count() < bluetti_c6_links() + bluetti_relay_max_links(); }
// ---- CELL: per-cell voltages + battery figures of the current unit ----
// Opened from the "CELL >" button on the dashboard panel (CELL mode), or by
// holding that panel.
// Rebuilt from the loop whenever live data moves (g_screen == 3).
#ifndef C_RED
#define C_RED 0xFF6B6B
#endif
// bar labels: Montserrat 20 when it is enabled in the LVGL config (sdkconfig),
// otherwise fall back to 14 so the build never breaks.
#if LV_FONT_MONTSERRAT_20
#define CELL_FONT (&lv_font_montserrat_20)
#define CELL_FONT_H 24
#else
#define CELL_FONT (&lv_font_montserrat_14)
#define CELL_FONT_H 18
#endif
static void onCellBack(lv_event_t *) { showDashboard(); }
static void showCell();
static void onCellPack(lv_event_t *e) {  // multi-pack: switch which pack's cells show
  int p = (int)(intptr_t)lv_event_get_user_data(e);
  bluetti_ble_select_pack(cur, p);  // V1: asserts R3006 each poll; R105-120 updates next poll
  showCell();
}
// Rated Wh for a battery pack model name (expansion batteries). 0 = unknown.
static int packCapWh(const char *name) {
  if (!name || !name[0]) return 0;
  struct { const char *n; int wh; } T[] = {
    {"B500K", 5120}, {"B500", 4960}, {"B300K", 2765}, {"B300S", 3072}, {"B300", 3072},
    {"B230", 2048}, {"B210", 2150}, {"B80P", 806}, {"B80", 806},
  };
  for (auto &e : T) if (strcmp(name, e.n) == 0) return e.wh;
  return 0;
}
static void showCell() {
  g_pendingShow = showCell;
  g_screen = 3;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  bluetti_live_t L;
  bluetti_ble_get_live(cur, &L);
  char b[64];
  if (g_remote >= 0) {  // a CoreS3's unit: the cells it reads for us
    g_remoteSig = bluetti_dpc_sig();
    memset(&L, 0, sizeof(L));
    L.tempC = -100;
    L.packSoc = -1;
    dpc_unit_t ru;
    if (remoteUnit(g_remote, &ru)) {
      L.connected = ru.connected;
      L.soc = ru.soc;
      L.acOut = ru.acOut;
      snprintf(L.model, sizeof(L.model), "%s", ru.model);
    }
    dpc_cells_t c;
    if (bluetti_dpc_cells(g_remote, &c)) {
      L.cellCount = L.cellSeries = c.n;
      for (int i = 0; i < c.n; i++) {
        L.cellMv[i] = c.mv[i];
        if (!L.cellMaxNo || c.mv[i] > L.cellMaxMv) { L.cellMaxMv = c.mv[i]; L.cellMaxNo = i + 1; }
        if (!L.cellMinNo || c.mv[i] < L.cellMinMv) { L.cellMinMv = c.mv[i]; L.cellMinNo = i + 1; }
      }
      L.packV = c.packV > 0 ? c.packV : 0;
      L.packI = c.packI;
      L.tempC = c.temp;
      L.chgState = c.chg;
    }
  }

  // title row
  lv_obj_t *back = panel(scr, 24, 70, 170, 56, 0x0C141B, C_PANEL_BD);
  lv_obj_t *bl = lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(bl);
  clkFast(back, onCellBack, nullptr);
  lbl(scr, "CELL", C_CYAN, &lv_font_montserrat_28, 214, 82);
  if (g_remote >= 0) snprintf(b, sizeof(b), "%s-%d  %s", bluetti_dpc_tag(g_remote / 100), g_remote % 100, L.model[0] ? L.model : "---");
  else snprintf(b, sizeof(b), "No.%d  %s", cur + 1, L.model[0] ? L.model : "---");
  lbl(scr, b, C_LIGHT, &lv_font_montserrat_28, 310, 82);
  if (L.cellSeries > 0) {
    // Pack 1 is the internal battery: AC240 leaves its name (R206) empty, so use
    // the unit's own model and rated capacity there.
    bool internal = L.packCur == 1;
    const char *pn = L.packName[0] ? L.packName : internal ? L.model : "";
    if (L.packCount > 1 && pn[0]) {
      int wh = internal ? capFor(L.model) : packCapWh(pn);
      if (wh) snprintf(b, sizeof(b), "%s  %dWh  %dS", pn, wh, L.cellSeries);
      else snprintf(b, sizeof(b), "%s  %dS", pn, L.cellSeries);
    } else {
      snprintf(b, sizeof(b), "%dS%s", L.cellSeries, L.connected ? "" : "  (offline)");
    }
    lv_obj_t *sr = lbl(scr, b, C_DIM, &lv_font_montserrat_28, 0, 0);
    lv_obj_align(sr, LV_ALIGN_TOP_RIGHT, -24, 82);
  } else if (!L.connected) {
    lv_obj_t *sr = lbl(scr, "offline", C_DIM, &lv_font_montserrat_28, 0, 0);
    lv_obj_align(sr, LV_ALIGN_TOP_RIGHT, -24, 82);
  }

  // pack selector (V1 multi-pack: internal battery + B300/B300K expansion).
  // Tapping a pack writes R3006; the cells below refresh on the next poll.
  if (L.packCount > 1) {
    bool five = L.packCount > 4;  // AC240: internal + 4, tighter so the title still fits
    lbl(scr, "PACK", C_DIM, &lv_font_montserrat_14, five ? 566 : 600, 92);
    for (int p = 1; p <= L.packCount && p <= 5; p++) {
      int bx = five ? 616 + (p - 1) * 70 : 672 + (p - 1) * 76;
      bool curp = (p == L.packCur);
      lv_obj_t *pb = panel(scr, bx, 76, five ? 62 : 68, 50, curp ? 0x06261B : 0x0C141B, curp ? C_GREEN : C_PANEL_BD);
      lv_obj_set_style_border_width(pb, 2, 0);
      char pl[4];
      snprintf(pl, sizeof(pl), "%d", p);
      lv_obj_center(lbl(pb, pl, curp ? C_GREEN : C_SKY, &lv_font_montserrat_28, 0, 0));
      clk(pb, onCellPack, LV_EVENT_CLICKED, (void *)(intptr_t)p);
    }
  }

  // ---- left: bar chart ----
  const int px = 24, py = 140, pw = 816, ph = 560;
  lv_obj_t *lp = panel(scr, px, py, pw, ph, C_PANEL, C_PANEL_BD);
  lbl(lp, "CELL VOLTAGE (V)", C_LABEL, &lv_font_montserrat_14, 20, 16);
  int n = L.cellCount;
  if (n > 0) {
    long sum = 0;
    for (int i = 0; i < n; i++) sum += L.cellMv[i];
    int avg = (int)(sum / n);
    // auto-zoom: min - 10 mV .. max + 10 mV, rounded out to 5 mV
    int lo = (L.cellMinMv - 10) / 5 * 5, hi = (L.cellMaxMv + 14) / 5 * 5;
    if (hi - lo < 20) hi = lo + 20;
    snprintf(b, sizeof(b), "AVG %d.%03d V  -  auto-zoom", avg / 1000, avg % 1000);
    lv_obj_t *ah = lbl(lp, b, C_GRAYTX, &lv_font_montserrat_14, 0, 0);
    lv_obj_align(ah, LV_ALIGN_TOP_RIGHT, -20, 16);
    const int gx0 = 92, gx1 = pw - 20, gy0 = 470, gy1 = 130;  // inside the panel (2 label rows above)
    auto ymap = [&](int mv) { return gy0 - (mv - lo) * (gy0 - gy1) / (hi - lo); };
    // grid: 4 lines
    for (int k = 0; k <= 3; k++) {
      int mv = lo + (hi - lo) * k / 3;
      int y = ymap(mv);
      lv_obj_t *ln = panel(lp, gx0, y, gx1 - gx0, 1, C_TILE_BD, C_TILE_BD);
      lv_obj_set_style_border_width(ln, 0, 0);
      lv_obj_set_style_radius(ln, 0, 0);
      snprintf(b, sizeof(b), "%d.%03d", mv / 1000, mv % 1000);
      lbl(lp, b, C_DIM, &lv_font_montserrat_14, 30, y - 8);
    }
    // average line
    {
      int y = ymap(avg);
      lv_obj_t *ln = panel(lp, gx0, y, gx1 - gx0, 2, C_SKY, C_SKY);
      lv_obj_set_style_border_width(ln, 0, 0);
      lv_obj_set_style_radius(ln, 0, 0);
      lv_obj_set_style_bg_opa(ln, LV_OPA_50, 0);
    }
    int slot = (gx1 - gx0) / n, bw = slot * 62 / 100;
    // value labels sit on two fixed rows at the top of the chart (even / odd
    // cells), joined to their bar by a thin line, so neighbours never overlap
    // whatever the bar heights are.
    for (int i = 0; i < n; i++) {
      int mv = L.cellMv[i];
      bool isMax = (i + 1 == L.cellMaxNo), isMin = (i + 1 == L.cellMinNo);
      uint32_t col = isMax ? C_GREEN : isMin ? C_AMBER : C_CYAN;
      // a normal spread (under 30 mV): all bars alike, only the figures are marked
      uint32_t bcol = L.cellMaxMv - L.cellMinMv < 30 ? C_CYAN : col;
      int cx = gx0 + slot * i + slot / 2;
      int top = ymap(mv);
      if (top > gy0 - 4) top = gy0 - 4;
      if (top < gy1) top = gy1;
      lv_obj_t *bar = panel(lp, cx - bw / 2, top, bw, gy0 - top, bcol, bcol);
      lv_obj_set_style_radius(bar, 4, 0);
      snprintf(b, sizeof(b), "%d.%03d", mv / 1000, mv % 1000);
      int ly = 52 + ((i & 1) ? CELL_FONT_H + 2 : 0);
      {  // thin line from the label down to its bar
        int ty = ly + CELL_FONT_H + 2, th = top - 3 - ty;
        if (th > 0) {
          lv_obj_t *tk = panel(lp, cx, ty, 1, th, C_GRAYTX, C_GRAYTX);
          lv_obj_set_style_border_width(tk, 0, 0);
          lv_obj_set_style_radius(tk, 0, 0);
          lv_obj_set_style_bg_opa(tk, LV_OPA_60, 0);
        }
      }
      lv_obj_t *vl = lbl(lp, b, isMax || isMin ? col : C_LIGHT, CELL_FONT, 0, 0);
      lv_obj_set_width(vl, 80);
      lv_obj_set_style_text_align(vl, LV_TEXT_ALIGN_CENTER, 0);
      lv_obj_align(vl, LV_ALIGN_TOP_LEFT, cx - 40, ly);
      snprintf(b, sizeof(b), "%d", i + 1);
      lv_obj_t *nl = lbl(lp, b, isMax || isMin ? col : C_DIM, CELL_FONT, 0, 0);
      lv_obj_set_width(nl, 40);
      lv_obj_set_style_text_align(nl, LV_TEXT_ALIGN_CENTER, 0);
      lv_obj_align(nl, LV_ALIGN_TOP_LEFT, cx - 20, gy0 + 10);
    }
    lbl(lp, "MAX = green   MIN = amber   AVG = line", C_GRAYTX, &lv_font_montserrat_14, 20, ph - 34);
  } else if (L.cellMaxMv > 0) {
    lbl(lp, "This model reports only the highest and lowest cell.", C_DIM, &lv_font_montserrat_28, 30, 120);
    snprintf(b, sizeof(b), "HIGHEST  %d.%03d V", L.cellMaxMv / 1000, L.cellMaxMv % 1000);
    lbl(lp, b, C_GREEN, &lv_font_montserrat_48, 30, 220);
    snprintf(b, sizeof(b), "LOWEST   %d.%03d V", L.cellMinMv / 1000, L.cellMinMv % 1000);
    lbl(lp, b, C_AMBER, &lv_font_montserrat_48, 30, 310);
  } else {
    lbl(lp, "No cell data for this model yet.", C_DIM, &lv_font_montserrat_28, 30, 120);
    lbl(lp, "Pack figures are shown on the right.", C_GRAYTX, &lv_font_montserrat_28, 30, 170);
  }

  // ---- right: spread + battery figures ----
  const int rx = 860, rw = 396, hw = (rw - 12) / 2;
  lv_obj_t *st = panel(scr, rx, 140, rw, 130, C_TILE, C_TILE_BD);
  lbl(st, "SPREAD  (MAX - MIN)", C_LABEL, &lv_font_montserrat_14, 16, 14);
  if (L.cellMaxMv > 0 && L.cellMinMv > 0) {
    int sp = L.cellMaxMv - L.cellMinMv;
    // under 30 mV fine, 30-50 worth watching, over 50 high
    uint32_t sc = sp < 30 ? C_GREEN : sp <= 50 ? C_AMBER : C_RED;
    const char *tag = sp < 30 ? "OK" : sp <= 50 ? "CHECK" : "WIDE";
    snprintf(b, sizeof(b), "%d mV", sp);
    lbl(st, b, sc, &lv_font_montserrat_48, 16, 50);
    lv_obj_t *bd = panel(st, rw - 140, 56, 120, 48, 0x0A1A14, sc);
    lv_obj_set_style_radius(bd, 24, 0);
    lv_obj_set_style_border_width(bd, 2, 0);
    lv_obj_t *tl = lbl(bd, tag, sc, &lv_font_montserrat_28, 0, 0);
    lv_obj_center(tl);
  } else {
    lbl(st, "---", C_DIM, &lv_font_montserrat_48, 16, 50);
  }
  auto small = [&](int x, int y, int h, const char *label, const char *value, uint32_t col, const char *sub) {
    lv_obj_t *t = panel(scr, x, y, hw, h, C_TILE, C_TILE_BD);
    lbl(t, label, C_LABEL, &lv_font_montserrat_14, 16, 12);
    lbl(t, value, col, &lv_font_montserrat_28, 16, sub ? 36 : h - 44);
    if (sub) lbl(t, sub, C_DIM, &lv_font_montserrat_14, 16, h - 26);
  };
  char v1[24], v2[24], s1[16], s2[16];
  if (L.cellMaxMv > 0) snprintf(v1, sizeof(v1), "%d.%03d V", L.cellMaxMv / 1000, L.cellMaxMv % 1000);
  else snprintf(v1, sizeof(v1), "---");
  if (L.cellMinMv > 0) snprintf(v2, sizeof(v2), "%d.%03d V", L.cellMinMv / 1000, L.cellMinMv % 1000);
  else snprintf(v2, sizeof(v2), "---");
  snprintf(s1, sizeof(s1), "cell %d", L.cellMaxNo);
  snprintf(s2, sizeof(s2), "cell %d", L.cellMinNo);
  small(rx, 282, 100, "MAX", v1, C_GREEN, L.cellMaxNo ? s1 : nullptr);
  small(rx + hw + 12, 282, 100, "MIN", v2, C_AMBER, L.cellMinNo ? s2 : nullptr);
  // Pack voltage: prefer the sum of the cells when they are known. R100's scale
  // differs between models (0.01 V multi-cell vs 0.001 V on a 1S pack), so the
  // cell sum is the reliable figure; fall back to R100 (0.01 V) otherwise.
  long packMv = 0;
  for (int i = 0; i < L.cellCount; i++) packMv += L.cellMv[i];
  if (packMv == 0 && L.packV > 0) packMv = (long)L.packV * 10;
  if (packMv > 0) snprintf(v1, sizeof(v1), "%.2f V", packMv / 1000.0f);
  else snprintf(v1, sizeof(v1), "---");
  if (L.packV > 0) snprintf(v2, sizeof(v2), "%.1f A", (L.packI < 0 ? -L.packI : L.packI) / 10.0f);
  else snprintf(v2, sizeof(v2), "---");
  small(rx, 394, 100, "PACK", v1, C_LIGHT, nullptr);
  small(rx + hw + 12, 394, 100, "CURRENT", v2, C_LIGHT, nullptr);
  int cw = (int)(packMv / 1000.0f * (L.packI < 0 ? -L.packI : L.packI) / 10.0f + 0.5f);
  if (L.packV > 0) snprintf(v1, sizeof(v1), "%d W", cw);
  else snprintf(v1, sizeof(v1), "---");
  if (L.tempC > -100) snprintf(v2, sizeof(v2), "%d C", L.tempC);
  else snprintf(v2, sizeof(v2), "---");
  small(rx, 506, 100, L.chgState == 1 ? "CELL IN" : "CELL OUT", v1, C_SKY, nullptr);
  small(rx + hw + 12, 506, 100, "TEMP", v2, C_LIGHT, nullptr);
  fmtW(v2, sizeof(v2), L.acOut);
  if (L.packCount > 1 && L.packSoc >= 0) {  // selected pack's own SOC (R99), not the whole unit
    snprintf(v1, sizeof(v1), "%d %%", L.packSoc);
    small(rx, 618, 82, "PACK SOC", v1, C_GREEN, nullptr);
  } else {
    snprintf(v1, sizeof(v1), "%d %%", L.soc);
    small(rx, 618, 82, "SOC", v1, C_GREEN, nullptr);
  }
  small(rx + hw + 12, 618, 82, "AC OUT", v2, C_SKY, nullptr);
}
static void onCellOpen(lv_event_t *) { showCell(); }

// Changes when something shown on ALL UNITS (status bar clock included) changes.
static uint32_t g_ovSig = 0;
static uint32_t overviewSig() {
  uint32_t h = 2166136261u;
  auto add = [&](int v) { h = (h ^ (uint32_t)v) * 16777619u; };
  struct tm t;
  add(nowTm(&t) ? t.tm_hour * 60 + t.tm_min : -1);
  add(bluetti_wifi_state() == BW_CONNECTED);
  add(bluetti_net_is_bt());
  add(bluetti_net_usb_main());
  add(bluetti_bt_net_up());
  add(bluetti_share_running());
  add(cur);
  add(roomForUnit());
  add((int)bluetti_dpc_sig());
  add(g_remote);
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    const Unit &u = units[i];
    add(bluetti_ble_slot_valid(i) * 8 + liveUnit(i) * 4 + bluetti_ble_slot_via(i));
    add(bluetti_ble_slot_connfail(i) >= CONNFAIL_HINT);
    add(u.soc);
    add(u.charging * 4 + u.acOn * 2 + u.dcOn);
    add(u.acInW + u.dcInW);
    add(u.acOutW + u.dcOutW);
    for (const char *p = u.model; *p; p++) add(*p);
  }
  return h;
}
static void onDpcOpen(lv_event_t *);
static void showOverview() {
  g_pendingShow = showOverview;
  g_screen = 1;
  g_ovSig = overviewSig();
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "ALL UNITS", C_CYAN, &lv_font_montserrat_48, 250, 66);
  if (bluetti_dpc_count() > 0) {  // standalone CoreS3s on this Wi-Fi
    lv_obj_t *cb = panel(scr, 800, 60, 180, 54, 0x082630, C_SKY);
    lv_obj_set_style_border_width(cb, 2, 0);
    lv_obj_center(lbl(cb, "LINKED >", C_SKY, &lv_font_montserrat_20, 0, 0));
    clk(cb, onDpcOpen, LV_EVENT_CLICKED, nullptr);
  } else {
    lbl(scr, "tap a card to switch, swipe for the other page", C_DIM, &lv_font_montserrat_14, 560, 84);
  }
  lv_obj_t *pp = panel(scr, 1000, 60, 72, 54, 0x082630, C_CYAN);
  lv_obj_set_style_border_width(pp, 2, 0);
  lv_obj_center(lbl(pp, "<", C_CYAN, &lv_font_montserrat_28, 0, 0));
  clk(pp, onOvPrev, LV_EVENT_CLICKED, nullptr);
  g_ovPageLbl = lbl(scr, "", C_LIGHT, &lv_font_montserrat_28, 1096, 70);
  lv_obj_t *pn = panel(scr, 1172, 60, 72, 54, 0x082630, C_CYAN);
  lv_obj_set_style_border_width(pn, 2, 0);
  lv_obj_center(lbl(pn, ">", C_CYAN, &lv_font_montserrat_28, 0, 0));
  clk(pn, onOvNext, LV_EVENT_CLICKED, nullptr);

  lv_obj_t *box = g_ovBox = lv_obj_create(scr);
  lv_obj_set_pos(box, 230, 122);
  lv_obj_set_size(box, OV_W, 590);
  lv_obj_set_style_bg_opa(box, 0, 0);
  lv_obj_set_style_border_width(box, 0, 0);
  lv_obj_set_style_pad_all(box, 0, 0);
  lv_obj_set_style_radius(box, 0, 0);
  lv_obj_set_scroll_dir(box, LV_DIR_HOR);
  lv_obj_set_scroll_snap_x(box, LV_SCROLL_SNAP_START);  // always stops on a whole page
  lv_obj_add_flag(box, LV_OBJ_FLAG_SCROLL_ONE);
  lv_obj_set_scrollbar_mode(box, LV_SCROLLBAR_MODE_OFF);
  // cards: the Tab5's units, then the CoreS3s' units (1000 + code), then the empty slots
  int cards[BLUETTI_MAX_UNITS + DPC_MAX * DPC_UNITS];
  int ncard = 0;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++)
    if (bluetti_ble_slot_valid(i)) cards[ncard++] = i;
  {
    int rc[DPC_MAX * DPC_UNITS];
    int nr = remoteList(rc, DPC_MAX * DPC_UNITS);
    for (int j = 0; j < nr; j++) cards[ncard++] = 1000 + rc[j];
  }
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++)
    if (!bluetti_ble_slot_valid(i)) cards[ncard++] = i;
  OV_PAGES = (ncard + 3) / 4;
  if (OV_PAGES > 16) OV_PAGES = 16;
  if (g_ovPage >= OV_PAGES) g_ovPage = OV_PAGES - 1;
  ovPageText();
  lv_obj_t *pageObj[16];
  for (int g = 0; g < OV_PAGES; g++) {
    pageObj[g] = panel(box, g * OV_W, 0, OV_W, 590, C_BG, C_BG);
    lv_obj_set_style_border_width(pageObj[g], 0, 0);
    lv_obj_set_style_bg_opa(pageObj[g], 0, 0);
  }

  const int ow = 497, oh = 274, og = 20;
  const bool room = roomForUnit();
  g_ovBuilt = g_ovPage;
  for (int ci = 0; ci < ncard && ci < OV_PAGES * 4; ci++) {
    // Only the cards of the page on screen are built (13 units = 4 pages would
    // fill LVGL's memory); the loop rebuilds when the page changes.
    if (ci / 4 != g_ovPage) continue;
    lv_obj_t *pg = pageObj[ci / 4];
    int k = ci % 4;
    int cx = 20 + (k % 2) * (ow + og);
    int cy = 6 + (k / 2) * (oh + og);
    int i = cards[ci];
    if (i >= 1000) {  // a unit on a standalone CoreS3
      int code = i - 1000;
      dpc_unit_t ru;
      if (!remoteUnit(code, &ru)) continue;
      bool sel = g_remote == code;
      lv_obj_t *c = panel(pg, cx, cy, ow, oh, C_TILE, sel ? C_CYAN : C_SKY);
      lv_obj_set_style_border_width(c, sel ? 3 : 1, 0);
      clk(c, onPickRemote, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)code);
      char t[64];
      if (bluetti_dpc_is_tab(code / 100)) snprintf(t, sizeof(t), "%s-%d  %.16s", bluetti_dpc_tag(code / 100), code % 100, ru.model);
      else snprintf(t, sizeof(t), "Child %d-%d  %.16s", bluetti_dpc_num(code / 100), code % 100, ru.model);
      lbl(c, t, C_LIGHT, &lv_font_montserrat_28, 24, 20);
      lv_obj_t *vl = lbl(c, bluetti_dpc_net(code / 100) == DPC_NET_BLE ? "BT" : "WIFI", C_SKY, &lv_font_montserrat_14, 0, 0);
      lv_obj_align(vl, LV_ALIGN_TOP_RIGHT, -24, 28);
      if (!ru.connected) {
        lbl(c, "CONNECTING", C_AMBER, &lv_font_montserrat_28, 24, 80);
        continue;
      }
      char soc[16];
      if (ru.soc >= 0) snprintf(soc, sizeof(soc), "%d%%", ru.soc);
      else snprintf(soc, sizeof(soc), "--");  // a Charger 2 without a battery on its BAT port
      int in = ru.acIn + ru.dcIn, out = ru.acOut + ru.dcOut;
      lbl(c, soc, in > 0 ? C_GREEN : (ru.soc <= 15 ? C_AMBER : C_LIGHT), &lv_font_montserrat_48, 24, 66);
      lv_obj_t *sl = lbl(c, in > 0 ? "CHG" : out > 0 ? "DISCHG" : "STANDBY", in > 0 ? C_GREEN : out > 0 ? C_AMBER : C_DIM,
                         &lv_font_montserrat_28, 0, 0);
      lv_obj_align(sl, LV_ALIGN_TOP_RIGHT, -24, 72);
      char pw[24] = "", w[16];
      if (in > 0) { wattStr(in, w, sizeof(w)); snprintf(pw, sizeof(pw), "IN %s", w); }
      else if (out > 0) { wattStr(out, w, sizeof(w)); snprintf(pw, sizeof(pw), "OUT %s", w); }
      if (pw[0]) { lv_obj_t *pl = lbl(c, pw, C_DIM, &lv_font_montserrat_28, 0, 0); lv_obj_align(pl, LV_ALIGN_TOP_RIGHT, -24, 114); }
      if (ru.ac >= 0) ovBtn(c, 24, oh - 98, 215, 78, ru.ac > 0 ? "AC ON" : "AC OFF", ru.ac > 0, onRemoteAc, code);
      if (ru.dc >= 0) ovBtn(c, 258, oh - 98, 215, 78, ru.dc > 0 ? "DC ON" : "DC OFF", ru.dc > 0, onRemoteDc, code);
      continue;
    }
    if (!bluetti_ble_slot_valid(i)) {  // empty slot
      lv_obj_t *c = panel(pg, cx, cy, ow, oh, 0x070C11, C_PANEL_BD);
      char n[24];
      snprintf(n, sizeof(n), "Unit %d", i + 1);
      lbl(c, n, C_DIM, &lv_font_montserrat_28, 24, 20);
      lv_obj_t *p = lbl(c, room ? "+ ADD UNIT" : "(empty)", C_DIM, &lv_font_montserrat_28, 0, 0);
      lv_obj_align(p, LV_ALIGN_CENTER, 0, 0);
      if (!room) {
        lv_obj_t *q = lbl(c, fullWhy(), C_DIM, &lv_font_montserrat_14, 0, 0);
        lv_obj_align(q, LV_ALIGN_CENTER, 0, 38);
      }
      clk(c, onOvAdd, LV_EVENT_SHORT_CLICKED, nullptr);
      continue;
    }
    Unit &u = units[i];
    bool connected = liveUnit(i);
    lv_obj_t *c = panel(pg, cx, cy, ow, oh, C_TILE, i == cur ? C_CYAN : C_TILE_BD);
    lv_obj_set_style_border_width(c, i == cur ? 3 : 1, 0);
    clk(c, onPickUnit, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)i);
    char t[64];
    snprintf(t, sizeof(t), "Unit %d  %.23s", i + 1, connected ? u.model : "...");
    lbl(c, t, C_LIGHT, &lv_font_montserrat_28, 24, 20);
    if (int via = bluetti_ble_slot_via(i)) {  // which radio carries it
      lv_obj_t *vl = lbl(c, via == 2 ? bluetti_relay_is_dongle() ? "USB" : "S3" : "T5", via == 2 ? C_SKY : C_DIM, &lv_font_montserrat_14, 0, 0);
      lv_obj_align(vl, LV_ALIGN_TOP_RIGHT, -24, 28);
    }
    char soc[16];
    if (u.soc >= 0) snprintf(soc, sizeof(soc), "%d%%", u.soc);
    else snprintf(soc, sizeof(soc), "--");  // Charger 2 with no station reported
    uint32_t sc = u.charging ? C_GREEN : (u.soc <= 15 ? C_AMBER : C_LIGHT);
    lbl(c, soc, sc, &lv_font_montserrat_48, 24, 66);
    // state + power, right-aligned
    const char *st = !connected ? (bluetti_ble_slot_connfail(i) >= CONNFAIL_HINT ? "BUSY?" : "CONNECTING")
                                : (u.charging ? "CHG" : ((u.acOutW + u.dcOutW) > 0 ? "DISCHG" : "STANDBY"));
    uint32_t stc = !connected ? C_AMBER : (u.charging ? C_GREEN : ((u.acOutW + u.dcOutW) > 0 ? C_AMBER : C_DIM));
    lv_obj_t *sl = lbl(c, st, stc, &lv_font_montserrat_28, 0, 0);
    lv_obj_align(sl, LV_ALIGN_TOP_RIGHT, -24, 72);
    char pw[24] = "";
    if (u.charging && (u.acInW + u.dcInW) > 0) { char w[16]; wattStr(u.acInW + u.dcInW, w, sizeof(w)); snprintf(pw, sizeof(pw), "IN %s", w); }
    else if ((u.acOutW + u.dcOutW) > 0) { char w[16]; wattStr(u.acOutW + u.dcOutW, w, sizeof(w)); snprintf(pw, sizeof(pw), "OUT %s", w); }
    if (pw[0]) { lv_obj_t *pl = lbl(c, pw, C_DIM, &lv_font_montserrat_28, 0, 0); lv_obj_align(pl, LV_ALIGN_TOP_RIGHT, -24, 114); }
    bluetti_live_t Lo;
    bluetti_ble_get_live(i, &Lo);
    if (Lo.isCharger) {  // Charger 2: no AC / DC / LED; what it sends to the station instead
      char w[16], cg[40];
      wattStr(Lo.cgOutW > 0 ? Lo.cgOutW : 0, w, sizeof(w));
      snprintf(cg, sizeof(cg), "TO STATION  %s", w);
      lbl(c, cg, C_GREEN, &lv_font_montserrat_28, 24, oh - 78);
      continue;
    }
    // per-unit AC/DC toggles (large, easy to tap)
    char ac[12], dc[12];
    snprintf(ac, sizeof(ac), "AC %s", u.acOn ? "ON" : "OFF");
    snprintf(dc, sizeof(dc), "DC %s", u.dcOn ? "ON" : "OFF");
    ovBtn(c, 24, oh - 98, 215, 78, ac, u.acOn, onAcUnit, i);
    ovBtn(c, 258, oh - 98, 215, 78, dc, u.dcOn, onDcUnit, i);
  }
  ovPageText();
  lv_obj_update_layout(box);
  lv_obj_scroll_to_x(box, g_ovPage * OV_W, LV_ANIM_OFF);  // stay on the page across redraws
  lv_obj_add_event_cb(box, onOvScroll, LV_EVENT_SCROLL, nullptr);
}

// ---- spoken commands: SPEAK in the sidebar (bluetti_mic.h, say_logic.h) ----
static int g_lightLast = 5;  // external light: level restored by ON
static void (*g_micBack)() = nullptr;  // the screen it was called from
#define SUBFW_KINDS 5  // the last: the StickS3 with the external light (light-sticks3/)
static int g_micStep = 0;              // 0 listening / sending, 2 over
static uint32_t g_micAt = 0;
static SayCmd g_micCmd;
static int g_micCode = -1;             // own unit 0.., another device's 1000 + code, -1 none
static char g_micHead[40] = "";
static const char *g_micMsg = "";
static bool g_micOk = false;
static lv_obj_t *g_micFit = nullptr;
static lv_obj_t *g_micBar = nullptr;
static void showVoice();
static bool g_ringWait;
static void micBack() {
  bluetti_mic_cancel();
  g_micStep = 0;
  g_ringWait = false;
  if (g_micBack && g_micBack != showVoice) g_micBack();
  else showDashboard();
}
static void micEnd(bool ok, const char *msg) {
  g_micOk = ok;
  g_micMsg = msg;
  g_micStep = 2;
  g_micAt = lv_tick_get();
  if (ok) bluetti_sound_ac();
  else bluetti_sound_error();
}
static int micResolve(const SayCmd &c) {  // -1: no such unit
  if (c.dev) {
    char tag[8];
    snprintf(tag, sizeof(tag), "%c%d", c.dev, c.devNo);
    for (int k = 0; k < bluetti_dpc_count(); k++) {
      if (strcmp(bluetti_dpc_tag(k), tag)) continue;
      dpc_unit_t u[DPC_UNITS];
      const int n = bluetti_dpc_units(k, u, DPC_UNITS);
      for (int j = 0; j < n; j++) if (!c.unit || u[j].st == c.unit) return 1000 + k * 100 + u[j].st;
    }
    return -1;
  }
  if (!c.unit) return g_remote >= 0 ? 1000 + g_remote : bluetti_ble_slot_valid(cur) ? cur : -1;
  return c.unit <= BLUETTI_MAX_UNITS && bluetti_ble_slot_valid(c.unit - 1) ? c.unit - 1 : -1;
}
static void micLabel(int code, char *b, int n) {
  if (code >= 1000) snprintf(b, n, "%s-%d", bluetti_dpc_tag((code - 1000) / 100), (code - 1000) % 100);
  else snprintf(b, n, "Unit %d", code + 1);
}
// 1 done, 0 is so already, -1 not connected, -2 not possible there
static int micSwitch(int code, bool ac, bool on) {
  if (code >= 1000) {
    dpc_unit_t u;
    if (!remoteUnit(code - 1000, &u) || !u.connected) return -1;
    const int now = ac ? u.ac : u.dc;
    if (now < 0) return -2;
    if ((now > 0) == on) return 0;
    if (!bluetti_dpc_switch((code - 1000) / 100, (code - 1000) % 100, ac, on)) return -1;
    char t[48];
    snprintf(t, sizeof(t), "%s unit %d %s %s", bluetti_dpc_tag((code - 1000) / 100), (code - 1000) % 100, ac ? "AC" : "DC", on ? "ON" : "OFF");
    ui_event(-1, t, "voice");
    return 1;
  }
  bluetti_live_t L;
  bluetti_ble_get_live(code, &L);
  if (!L.connected) return -1;
  if (L.isCharger) return -2;
  if ((ac ? L.acOn : L.dcOn) == on) return 0;
  bluetti_ble_set_output(code, ac ? 0 : 1, on);
  ui_event_output(code, ac ? 0 : 1, on, "voice");
  return 1;
}
static void micSelect(int code) {
  if (code >= 1000) g_remote = code - 1000;
  else { g_remote = -1; cur = code; }
}
static void micDo() {
  const SayCmd &c = g_micCmd;
  if (c.kind == SayCmd::OUT_ALL) {
    int n = 0;
    for (int i = 0; i < BLUETTI_MAX_UNITS; i++) if (bluetti_ble_slot_valid(i) && micSwitch(i, c.ac, c.on) == 1) n++;
    snprintf(g_micHead, sizeof(g_micHead), "%d", n);
    return micEnd(true, "units of this Tab5 were switched");
  }
  const int r = micSwitch(g_micCode, c.ac, c.on);
  micEnd(r >= 0, r == 1 ? c.ac ? c.on ? "AC ON" : "AC OFF" : c.on ? "DC ON" : "DC OFF" : r == 0 ? "is so already" : r == -1 ? "not connected" : "has no such switch");
}
// A lost iPhone: Siri is asked silently to set a timer, and the iPhone itself makes the sound.
static void ringStart() {
  bluetti_mic_cancel();
  snprintf(g_micHead, sizeof(g_micHead), "iPhone");
  if (!bluetti_dongle_hfree_ready()) return micEnd(false, "the dongle is not set up for Siri");
  if (bluetti_dongle_siri_busy()) return micEnd(false, "Siri is busy, try again in a moment");
  bluetti_dongle_ring();
  ui_event(-1, "find the iPhone: asked for", "");
  g_ringWait = true;
  micEnd(true, "Calling the iPhone...");
}
static bool ringTick() {  // true: keeps the screen
  if (!g_ringWait) return false;
  g_micAt = lv_tick_get();
  if (bluetti_dongle_siri_busy()) return true;
  g_ringWait = false;
  const int st = bluetti_dongle_ring_state();
  if (st == 3) micEnd(true, "It rings now. Stop the timer on the iPhone when found");
  else micEnd(false, st == 5 ? "the iPhone is not near" : st == 6 ? "in a call" : "did not work");
  showVoice();
  return true;
}
static void micUnderstand() {
  g_micCmd = say_parse(bluetti_mic_text());
  const SayCmd &c = g_micCmd;
  g_micHead[0] = 0;
  g_micCode = -1;
  ESP_LOGI(TAG, "voice: kind %d unit %d %s %d, %d ms", (int)c.kind, c.unit, c.ac ? "AC" : "DC", c.on, bluetti_mic_ms());
  char ev[80];
  snprintf(ev, sizeof(ev), "voice command: %s, answered in %d ms", c.kind == SayCmd::NONE ? "not understood" : "understood", bluetti_mic_ms());
  ui_event(-1, ev, "");
  switch (c.kind) {
    case SayCmd::FIND: return ringStart();
    case SayCmd::NONE: return micEnd(false, "not understood");
    case SayCmd::OUT:
    case SayCmd::SHOW:
    case SayCmd::STATUS:
      g_micCode = micResolve(c);
      if (g_micCode < 0) return micEnd(false, "no such unit");
      micLabel(g_micCode, g_micHead, sizeof(g_micHead));
      if (c.kind == SayCmd::OUT) return micDo();
      micSelect(g_micCode);
      bluetti_mic_done();
      g_micStep = 0;
      bluetti_sound_ac();
      return showDashboard();
    case SayCmd::OUT_ALL: return micDo();
    case SayCmd::NEXT:
      bluetti_mic_done();
      g_micStep = 0;
      ui_next_unit();
      return showDashboard();
    case SayCmd::LIGHT:
    case SayCmd::LIGHT_STEP: {
      const int now = bluetti_light_get();
      if (now > 0) g_lightLast = now;
      int l = c.kind == SayCmd::LIGHT ? c.level >= 0 ? c.level : now > 0 ? now : g_lightLast : now + c.level;
      l = l < 0 ? 0 : l > 10 ? 10 : l;
      bluetti_light_set(l);
      if (l > 0) g_lightLast = l;
      snprintf(g_micHead, sizeof(g_micHead), "%d", l);
      return micEnd(true, "brightness of the external light");
    }
    case SayCmd::HOT:
      if (!bluetti_dongle_hfree_ready()) return micEnd(false, "the dongle is not set up for Siri");
      if (c.on) bluetti_dongle_siri();
      else bluetti_tether_share_off();
      return micEnd(true, c.on ? "Siri is asked: hotspot on" : "Siri is asked: hotspot off");
  }
}
static void micTick() {
  static int shown = -1;
  const mic_state_t st = bluetti_mic_state();
  if (g_micStep == 0) {
    if (st == MIC_TEXT) { micUnderstand(); if (g_lastShow == showVoice) showVoice(); return; }
    if (st == MIC_ERROR && bluetti_mic_by_name() && !strcmp(bluetti_mic_error(), "nothing was heard")) { micBack(); return; }  // a false call: no fuss
    if (st == MIC_ERROR) { g_micHead[0] = 0; micEnd(false, bluetti_mic_error()); showVoice(); return; }
    if (st != shown) { shown = st; showVoice(); return; }
    if (st == MIC_LISTEN && g_micBar) lv_obj_set_width(g_micBar, 10 + bluetti_mic_level() * 9);
    if (st == MIC_IDLE) micBack();
    return;
  }
  shown = -1;
  if (ringTick()) return;
  if (lv_tick_elaps(g_micAt) > (g_micOk ? 3000u : 8000u) && !uiBusy()) micBack();
}
static void onMic(lv_event_t *) {
  g_ringWait = false;
  if (bluetti_mic_state() == MIC_LISTEN) { bluetti_mic_stop(); return; }
  if (bluetti_mic_state() == MIC_SEND) return;
  if (g_lastShow != showVoice) g_micBack = g_lastShow;
  bluetti_mic_done();
  g_micStep = 0;
  if (bluetti_wifi_state() != BW_CONNECTED && !bluetti_bt_net_up()) {
    g_micHead[0] = 0;
    micEnd(false, "no internet");
  } else if (!bluetti_mic_start()) return;
  showVoice();
}
static void showVoice() {
  g_pendingShow = showVoice;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_screenTick = micTick;
  g_micBar = nullptr;
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "VOICE COMMAND", C_CYAN, &lv_font_montserrat_48, 250, 56);
  const mic_state_t st = bluetti_mic_state();
  if (g_micStep == 0 && st == MIC_LISTEN) {
    lbl(scr, "Speak now", C_GREEN, &lv_font_montserrat_48, 250, 150);
    lv_obj_t *tr = panel(scr, 250, 230, 920, 40, C_TILE, C_TILE_BD);
    g_micBar = panel(tr, 0, 0, 10, 38, C_GREEN, C_GREEN);
    lbl(scr, "For example:", C_DIM, &lv_font_montserrat_28, 250, 310);
    static const char *const EX[] = {"\"Unit 1, AC off\"", "\"Unit 2, DC on\"", "\"What is left in unit 3\"", "\"Brightness 5\"", "\"Hotspot on\"", "\"Where is the iPhone\""};
    for (int i = 0; i < 6; i++) lbl(scr, EX[i], C_LIGHT, &lv_font_montserrat_28, 280, 354 + i * 42);
  } else if (g_micStep == 0) {
    lbl(scr, "Understanding...", C_SKY, &lv_font_montserrat_48, 250, 150);
  } else {
    const char *what = g_micMsg;
    lbl(scr, g_micHead, C_LIGHT, &lv_font_montserrat_48, 250, 150);
    lv_obj_t *w = lbl(scr, what, g_micOk ? C_GREEN : C_AMBER, &lv_font_montserrat_48, 250, 220);
    lv_obj_set_width(w, 980);
    lv_label_set_long_mode(w, LV_LABEL_LONG_WRAP);
    if (bluetti_mic_text()[0]) {
      lbl(scr, "Heard:", C_DIM, &lv_font_montserrat_20, 250, 356);
      lv_obj_t *h = lbl(scr, bluetti_mic_text(), C_DIM, &lv_font_montserrat_28, 250, 384);
      lv_obj_set_width(h, 980);
      lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
    }
  }
  if (bluetti_dongle_hfree() && !g_ringWait && !(g_micStep == 0 && st == MIC_SEND)) {  // works without the internet too
    lv_obj_t *fi = panel(scr, 830, 640, 400, 64, 0x082630, C_CYAN);
    lv_obj_set_style_border_width(fi, 2, 0);
    lv_obj_center(lbl(fi, "RING THE IPHONE", C_CYAN, &lv_font_montserrat_28, 0, 0));
    clk(fi, [](lv_event_t *) { ringStart(); showVoice(); }, LV_EVENT_CLICKED, nullptr);
  }
  lv_obj_t *back = panel(scr, 250, 640, 240, 64, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(back, [](lv_event_t *) { micBack(); }, nullptr);
}
static void showMicSetup() {
  g_pendingShow = showMicSetup;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  static bool had;
  static int sig;
  had = bluetti_mic_ready();
  static int (*const mk)() = []() { return bluetti_mic_ready() * 100000 + bluetti_wake_state() * 1000 + bluetti_wake_progress() * 8 + bluetti_mic_call() * 2 + bluetti_mic_hears() + (int)strlen(bluetti_wake_test_text()) * 1000000; };
  sig = mk();
  g_screenTick = []() { static uint32_t at = 0; static uint32_t fa = 0;
    if (g_micFit && lv_tick_elaps(fa) > 200) { fa = lv_tick_get(); lv_label_set_text_fmt(g_micFit, "%d", bluetti_wake_score()); }
    if (sig != mk() && !uiBusy() && lv_tick_elaps(at) > 400) { at = lv_tick_get(); showMicSetup(); } };
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "VOICE COMMAND", C_CYAN, &lv_font_montserrat_48, 250, 56);
  char t[80], k[32];
  if (had) {
    bluetti_mic_key_hint(k, sizeof(k));
    lbl(scr, "Ready. SPEAK is at the bottom left.", C_GREEN, &lv_font_montserrat_28, 250, 140);
    lbl(scr, k, C_DIM, &lv_font_montserrat_28, 250, 184);
    const wake_state_t ws = bluetti_wake_state();
    const int call = bluetti_mic_call();
    lv_obj_t *cb = panel(scr, 640, 230, 600, 100, call ? 0x0A3A2A : 0x0C141B, call ? C_GREEN : C_PANEL_BD);
    lv_obj_set_style_border_width(cb, 2, 0);
    lbl(cb, "CALL BY NAME", call ? C_GREEN : C_LIGHT, &lv_font_montserrat_28, 20, 12);
    lbl(cb, bluetti_wake_words(), C_SKY, &lv_font_montserrat_28, 20, 52);
    lv_obj_align(lbl(cb, call ? "ON" : "OFF", call ? C_GREEN : C_AMBER, &lv_font_montserrat_28, 0, 0), LV_ALIGN_RIGHT_MID, -20, 0);
    clk(cb, [](lv_event_t *) { bluetti_mic_set_call(!bluetti_mic_call()); showMicSetup(); }, LV_EVENT_CLICKED, nullptr);
    char w[64] = "";
    if (ws == WAKE_FETCH || ws == WAKE_STORE) snprintf(w, sizeof(w), "Getting ready: %d%%", bluetti_wake_progress());
    else if (ws == WAKE_FAILED) snprintf(w, sizeof(w), "%s", bluetti_wake_error());
    else if (call) snprintf(w, sizeof(w), "%s", bluetti_mic_hears() ? "Listening for its name" : bluetti_ota_prefetch(nullptr) == 1 ? "Rests while an update is downloaded" : "Starting...");
    else snprintf(w, sizeof(w), "%s", "Works without pressing SPEAK");
    lbl(scr, w, ws == WAKE_FAILED ? C_AMBER : C_DIM, &lv_font_montserrat_20, 640, 336);
    g_micFit = nullptr;
    if (call && ws == WAKE_READY) {
      char f[16];
      lbl(scr, "Fit now", C_DIM, &lv_font_montserrat_20, 640, 556);
      g_micFit = lbl(scr, "0", C_LIGHT, &lv_font_montserrat_48, 640, 580);
      lbl(scr, "Called from", C_DIM, &lv_font_montserrat_20, 780, 556);
      snprintf(f, sizeof(f), "%d", bluetti_wake_limit());
      lbl(scr, f, C_GREEN, &lv_font_montserrat_48, 850, 580);
      for (int q = 0; q < 2; q++) {
        lv_obj_t *b = panel(scr, q ? 920 : 780, 582, 60, 56, 0x082630, C_SKY);
        lv_obj_center(lbl(b, q ? "+" : "-", C_SKY, &lv_font_montserrat_28, 0, 0));
        clk(b, [](lv_event_t *e) { bluetti_wake_set_limit(bluetti_wake_limit() + (lv_event_get_user_data(e) ? 1 : -1)); showMicSetup(); }, LV_EVENT_CLICKED, (void *)(intptr_t)q);
      }
      lv_obj_t *tb = panel(scr, 1070, 582, 170, 56, 0x082630, C_CYAN);
      lv_obj_center(lbl(tb, "TEST", C_CYAN, &lv_font_montserrat_28, 0, 0));
      clk(tb, [](lv_event_t *) { bluetti_sound_tap(); bluetti_mic_selftest(); showMicSetup(); }, LV_EVENT_CLICKED, nullptr);
      if (const char *tt = bluetti_wake_test_text(); tt[0]) lbl(scr, !strcmp(tt, "...") ? "Testing..." : tt, C_SKY, &lv_font_montserrat_28, 640, 656);
    }
    if (ws == WAKE_FAILED || (ws == WAKE_NONE && call)) {
      lv_obj_t *rt = panel(scr, 1070, 160, 170, 60, 0x082630, C_CYAN);
      lv_obj_center(lbl(rt, "RETRY", C_CYAN, &lv_font_montserrat_28, 0, 0));
      clk(rt, [](lv_event_t *) { bluetti_wake_fetch(); showMicSetup(); }, LV_EVENT_CLICKED, nullptr);
    }
  } else lbl(scr, "Needs a key of a speech service (Groq: free, no card)", C_AMBER, &lv_font_montserrat_28, 250, 140);
  if (bluetti_wifi_state() == BW_CONNECTED) {
    snprintf(t, sizeof(t), "http://%s/mic", bluetti_wifi_ip());
    lbl(scr, "Enter it with a phone on the same Wi-Fi:", C_LIGHT, &lv_font_montserrat_28, 250, 250);
    lbl(scr, t, C_GREEN, &lv_font_montserrat_28, 250, 294);
    if (lv_obj_t *qr = makeQr(scr, t, 7)) lv_obj_align(qr, LV_ALIGN_TOP_LEFT, 250, 344);
  } else lbl(scr, "Wi-Fi not connected (see WI-FI screen)", C_AMBER, &lv_font_montserrat_28, 250, 250);
  lv_obj_t *n = lbl(scr, "Only the sentence after SPEAK or the name is sent to that service. The name is listened for on the Tab5 itself; other talk does not leave it and is not kept.", C_DIM, &lv_font_montserrat_20, 640, 384);
  lv_obj_set_width(n, 600);
  lv_label_set_long_mode(n, LV_LABEL_LONG_WRAP);
  lv_obj_t *back = panel(scr, 250, 640, 240, 64, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(back, [](lv_event_t *) { showSettings(); }, nullptr);
}

// ---- light screen: external Grove-MOSFET light + station built-in LED ----
static void extLightEvent() {  // operation history: external light level
  char t[24];
  snprintf(t, sizeof(t), "EXT LIGHT %d", bluetti_light_get());
  ui_event(-1, t, "screen");
}
static void onLightOn(lv_event_t *) {
  bluetti_light_set(g_lightLast > 0 ? g_lightLast : 5);
  extLightEvent();
  showLight();
}
static void onLightOff(lv_event_t *) {
  int l = bluetti_light_get();
  if (l > 0) g_lightLast = l;
  bluetti_light_set(0);
  extLightEvent();
  showLight();
}
static void onLightMinus(lv_event_t *) {
  int l = bluetti_light_get();
  if (l > 0) {
    l--;
    bluetti_light_set(l);
    extLightEvent();
    if (l > 0) g_lightLast = l;
  }
  showLight();
}
static void onLightPlus(lv_event_t *) {
  int l = bluetti_light_get();
  if (l < 10) {
    l++;
    bluetti_light_set(l);
    extLightEvent();
    g_lightLast = l;
  }
  showLight();
}
static void onLedMode(lv_event_t *e) {
  int m = (int)(intptr_t)lv_event_get_user_data(e);
  units[cur].ledMode = m;  // optimistic: highlight the picked mode at once
  units[cur].ledOn = (m != 0);
  if (liveUnit(cur)) {
    bluetti_ble_set_led_mode(cur, m);
    ui_event_output(cur, 2, m, "screen");
  }
  showLight();
}
static int lightSig() { return bluetti_light_get() * 16 + bluetti_peer_sticks() * 4 + bluetti_peer_sticks_linked(); }
static int g_lightSig = 0;
static void lightTick() {  // changed on the stick, by voice or in the browser
  if (!uiBusy() && lightSig() != g_lightSig) showLight();
}
static void showLight() {
  g_pendingShow = showLight;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_screenTick = lightTick;
  g_lightSig = lightSig();
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "LIGHT", C_AMBER, &lv_font_montserrat_48, 250, 60);

  int lvl = bluetti_light_get();
  bool lit = lvl > 0;

  // external light (Grove MOSFET on Port.A G54): ON / OFF + dim bar
  lbl(scr, "EXTERNAL  -  12V MOSFET", C_DIM, &lv_font_montserrat_14, 250, 118);
  if (bluetti_peer_sticks())
    lbl(scr, bluetti_peer_sticks_linked() ? "StickS3: linked" : "StickS3: not in reach", bluetti_peer_sticks_linked() ? C_GREEN : C_AMBER, &lv_font_montserrat_20, 760, 112);
  lv_obj_t *bon = panel(scr, 250, 142, 490, 96, lit ? 0x231A06 : 0x0C141B, lit ? C_AMBER : C_GRAY);
  lv_obj_set_style_border_width(bon, 2, 0);
  lv_obj_t *lon = lbl(bon, "ON", lit ? C_AMBER : C_GRAYTX, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(lon);
  clk(bon, onLightOn, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *boff = panel(scr, 760, 142, 490, 96, !lit ? 0x1A1A1A : 0x0C141B, !lit ? C_LIGHT : C_GRAY);
  lv_obj_set_style_border_width(boff, 2, 0);
  lv_obj_t *loff = lbl(boff, "OFF", !lit ? C_LIGHT : C_GRAYTX, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(loff);
  clk(boff, onLightOff, LV_EVENT_CLICKED, nullptr);

  char dh[32];
  snprintf(dh, sizeof(dh), "DIM   %d / 10", lvl);
  lbl(scr, dh, C_LIGHT, &lv_font_montserrat_28, 250, 266);
  // [-] [10 segments] [+]
  lv_obj_t *bm = panel(scr, 250, 300, 100, 92, 0x0C141B, C_GRAY);
  lv_obj_set_style_border_width(bm, 2, 0);
  lv_obj_t *lm = lbl(bm, "-", C_SKY, &lv_font_montserrat_48, 0, 0);
  lv_obj_center(lm);
  clk(bm, onLightMinus, LV_EVENT_CLICKED, nullptr);
  for (int i = 0; i < 10; i++) {
    bool fill = i < lvl;
    lv_obj_t *seg = panel(scr, 370 + i * 74, 300, 64, 92, fill ? C_AMBER : 0x0C141B, fill ? C_AMBER : C_TILE_BD);
    lv_obj_set_style_border_width(seg, 1, 0);
  }
  lv_obj_t *bp = panel(scr, 1150, 300, 100, 92, 0x0C141B, C_GRAY);
  lv_obj_set_style_border_width(bp, 2, 0);
  lv_obj_t *lp = lbl(bp, "+", C_SKY, &lv_font_montserrat_48, 0, 0);
  lv_obj_center(lp);
  clk(bp, onLightPlus, LV_EVENT_CLICKED, nullptr);

  // station built-in LED mode (register 2007) for the current unit
  char lh[40];
  snprintf(lh, sizeof(lh), "BUILT-IN LED  -  Unit %d", cur + 1);
  lbl(scr, lh, C_DIM, &lv_font_montserrat_14, 250, 420);
  const char *lnm[4] = {ledName(cur, 0), ledName(cur, 1), ledName(cur, 2), ledName(cur, 3)};
  int mode = units[cur].ledMode & 3;
  for (int i = 0; i < 4; i++) {
    bool on = mode == i;
    bool sos = (i == 3);
    uint32_t bd = on ? (sos ? 0xF08080 : C_AMBER) : C_GRAY;
    uint32_t bg = on ? (sos ? 0x2A1012 : 0x231A06) : 0x0C141B;
    uint32_t tx = on ? (sos ? 0xF08080 : C_AMBER) : C_GRAYTX;
    lv_obj_t *b = panel(scr, 250 + i * 250, 448, 230, 110, bg, bd);
    lv_obj_set_style_border_width(b, 2, 0);
    lv_obj_t *l = lbl(b, lnm[i], tx, &lv_font_montserrat_28, 0, 0);
    lv_obj_center(l);
    clk(b, onLedMode, LV_EVENT_CLICKED, (void *)(intptr_t)i);
  }

  lv_obj_t *back = panel(scr, 250, 586, 200, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_t *bl = lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(bl);
  clkFast(back, onBack, nullptr);
}

// ---- settings: brightness slider + screen-sleep timeout (persisted) ----
static int g_brightness = 80;  // screen brightness % (normal/day)
static int g_sleepMin = 0;     // screen off after N min idle, 0 = never
static int g_volume = 80;      // beep volume %
// auto night-dim (time-based, 1-hour granularity)
static int g_dimEnable = 0;    // 0 = off, 1 = on
static int g_dimBright = 1;    // brightness % when dark (sensor) / in the dim window (clock)
static int g_dimStart = 22;    // dim from this hour (0-23)
static int g_dimEnd = 7;       // dim until this hour (0-23, exclusive)
static bool g_dimActive = false;  // currently inside the dim window (last applied)
static lv_obj_t *g_dimSlider = nullptr;
static lv_obj_t *g_dimVal = nullptr;
#define BRI_MIN 1              // lowest selectable brightness (1 = 0.1 % of the backlight)
// Brightness % (1-100) to the backlight's duty. 10 and up as it is; below 10 on a
// curve (1 -> 0.1 %, 2 -> 0.4 %, 5 -> 2.5 %), so the low end goes much darker in
// small steps (10-bit PWM: 0.1 % is its smallest step). For a dark room at night.
// Extra dim: the backlight cannot go dark enough on its own (it has a floor), so at
// the dark end a black layer is laid over the whole screen, like a phone's "extra
// dim". It takes no touches (they go to the screen below).
static int g_extraDim = 50;  // % of black over the screen at the dark end (0 = off, saved "xdim")
static lv_obj_t *g_dimOv = nullptr;
static int g_dimOvNow = 0;
static uint32_t g_xdimHold = 0;  // lv_tick: show the slider's value until then (preview)
static void dimOverlay(int pct) {
  if (pct < 0) pct = 0;
  if (pct > 95) pct = 95;
  if (pct == g_dimOvNow) return;
  g_dimOvNow = pct;
  if (!pct) {
    if (g_dimOv) lv_obj_add_flag(g_dimOv, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  if (!g_dimOv) {
    g_dimOv = lv_obj_create(lv_layer_top());
    lv_obj_set_size(g_dimOv, 1280, 720);
    lv_obj_set_pos(g_dimOv, 0, 0);
    lv_obj_set_style_bg_color(g_dimOv, lv_color_hex(0x000000), 0);  // RAWCOLOR
    lv_obj_set_style_border_width(g_dimOv, 0, 0);
    lv_obj_set_style_radius(g_dimOv, 0, 0);
    lv_obj_set_style_pad_all(g_dimOv, 0, 0);
    lv_obj_remove_flag(g_dimOv, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(g_dimOv, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_move_to_index(g_dimOv, 0);  // under any card shown on top
  }
  lv_obj_remove_flag(g_dimOv, LV_OBJ_FLAG_HIDDEN);
  lv_obj_set_style_bg_opa(g_dimOv, (lv_opa_t)(pct * 255 / 100), 0);
}
static float briPhys(int pct) {
  if (pct <= 0) return 0.0f;
  if (pct >= 10) return (float)pct;
  return pct * pct / 10.0f;
}
static bool g_slept = false;
static lv_obj_t *g_briSlider = nullptr;
static lv_obj_t *g_briVal = nullptr;
static lv_obj_t *g_volSlider = nullptr;
static lv_obj_t *g_volVal = nullptr;

static void ui_settings_save() {
  nvs_handle_t h;
  if (nvs_open("uisettings", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_i32(h, "cg1t", bluetti_ble_cg1_type_get());  // Charger 1 readings (TYPE screen)
  nvs_set_i32(h, "bri", g_brightness);
  nvs_set_i32(h, "slp", g_sleepMin);
  nvs_set_i32(h, "vol", g_volume);
  nvs_set_i32(h, "dmen", g_dimEnable);
  nvs_set_i32(h, "dmbr", g_dimBright);
  nvs_set_i32(h, "dmst", g_dimStart);
  nvs_set_i32(h, "dmnd", g_dimEnd);
  nvs_set_i32(h, "qcen", g_qcEnable);
  nvs_set_i32(h, "lang", g_lang);
  nvs_set_i32(h, "hicon", g_hiConUser);
  nvs_set_i32(h, "alsth", g_alsTh);
  nvs_set_i32(h, "alsfull", g_alsBriTh);
  nvs_set_i32(h, "xdim", g_extraDim);
  nvs_set_i32(h, "touch", g_touchHold);
  nvs_commit(h);
  nvs_close(h);
}
static void ui_settings_load() {
  nvs_handle_t h;
  if (nvs_open("uisettings", NVS_READONLY, &h) != ESP_OK) return;
  int32_t v;
  if (nvs_get_i32(h, "bri", &v) == ESP_OK && v >= BRI_MIN && v <= 100) g_brightness = v;
  if (nvs_get_i32(h, "slp", &v) == ESP_OK && v >= 0) g_sleepMin = v;
  if (nvs_get_i32(h, "vol", &v) == ESP_OK && v >= 0 && v <= 100) g_volume = v;
  if (nvs_get_i32(h, "dmen", &v) == ESP_OK) g_dimEnable = v ? 1 : 0;
  if (nvs_get_i32(h, "dmbr", &v) == ESP_OK && v >= BRI_MIN && v <= 100) g_dimBright = v;
  if (nvs_get_i32(h, "dmst", &v) == ESP_OK && v >= 0 && v <= 23) g_dimStart = v;
  if (nvs_get_i32(h, "dmnd", &v) == ESP_OK && v >= 0 && v <= 23) g_dimEnd = v;
  if (nvs_get_i32(h, "qcen", &v) == ESP_OK) g_qcEnable = v ? 1 : 0;
  if (nvs_get_i32(h, "lang", &v) == ESP_OK) g_lang = v ? 1 : 0;
  if (nvs_get_i32(h, "hicon", &v) == ESP_OK && v >= 0 && v <= 2) g_hiCon = g_hiConUser = v;
  if (nvs_get_i32(h, "alsth", &v) == ESP_OK && v >= 0 && v <= 200) g_alsTh = v;
  if (nvs_get_i32(h, "alsfull", &v) == ESP_OK && v >= 0 && v <= 250) g_alsBriTh = v;
  if (nvs_get_i32(h, "xdim", &v) == ESP_OK && v >= 0 && v <= 90) g_extraDim = v;
  else if (nvs_get_i32(h, "alsbt", &v) == ESP_OK && v >= 0 && v <= 200) g_alsBriTh = v ? v + 40 : 0;  // the old step's top
  if (nvs_get_i32(h, "touch", &v) == ESP_OK && v >= 0 && v <= 2) g_touchHold = v;
  // Charger 1 readings: always A now (confirmed on a unit); a choice made on
  // the raw-value screen lasts until the next restart only
  bluetti_ble_cg1_type(0);
  nvs_close(h);
}
// --- auto night-dim (time-based) ---
static bool dimWindowNow() {
  if (ALS_FEATURE || !g_dimEnable) return false;  // the light sensor replaces the clock-based dimming
  struct tm t;
  if (!nowTm(&t)) return false;  // clock not set -> no dimming
  int h = t.tm_hour;
  if (g_dimStart == g_dimEnd) return false;              // empty window
  if (g_dimStart < g_dimEnd) return h >= g_dimStart && h < g_dimEnd;
  return h >= g_dimStart || h < g_dimEnd;                // window wraps past midnight
}
// Apply the right level when the dim window is entered/left (force = apply now).
// Only acts on a transition, so the manual slide still works within a period.
static void applyAutoDim(bool force) {
  bool want = dimWindowNow();
  if (!force && want == g_dimActive) return;
  g_dimActive = want;
  int b = want ? g_dimBright : g_brightness;
  if (b < BRI_MIN) b = BRI_MIN;
  if (b > 100) b = 100;
  espp::M5StackTab5::get().brightness(briPhys(b));
}
// called from the loop; checks the dim window every few seconds
static void autoDimTick();

// ---- light sensor: the camera used as a light meter ----
// While the sensor is on the camera keeps running at a fixed exposure (the
// image pipeline's auto exposure is built out, so nothing is written to the
// sensor per frame and the shared I2C bus stays free), and once a second a
// frame is averaged (0-255) as the room's light. Pictures are never kept,
// saved or sent: a frame is only averaged inside the callback.
static volatile int g_alsLuma = -1;       // last reading 0-255, -1 none yet
static volatile int g_alsErr = 0;         // the camera didn't start
static volatile int g_alsNow = 0;         // (kept for the settings toggle)
static volatile uint32_t s_alsFrames = 0;
// Set while the camera is starting / running / stopping; kept over a crash
// restart (no-init RAM). Found set after an abnormal restart = the camera
// (or the work around it) froze the unit: the sensor is switched off at boot
// so it can't loop, and SETUP says why.
#define ALS_INFLIGHT 0x414C5331u
static __NOINIT_ATTR uint32_t s_alsInflight;
#include "bluetti_bb.h"
#include "bluetti_crash.h"
RTC_NOINIT_ATTR bb_t g_bb;  // LP memory: kept over every restart except a power cut
static const char *bbName(int slot, int code) {
  static const char *m[] = {"?", "ui draw", "sd log", "backup", "events", "wifi", "pc app", "loop", "idle"};
  static const char *b[] = {"?", "send", "wait reply", "reply ok", "no reply", "connect", "between polls"};
  static const char *c[] = {"?", "starting", "frame", "stopping", "idle"};
  static const char *n[] = {"?", "http", "ota", "c6 update", "pc app dl", "done"};
  static const char *d[] = {"?", "write", "done"};
  switch (slot) {
    case BB_MAIN: return code < 9 ? m[code] : "?";
    case BB_BLE0: case BB_BLE1: return code % 10 < 7 ? b[code % 10] : "?";
    case BB_CAM: return code < 5 ? c[code] : "?";
    case BB_NET: return code < 6 ? n[code] : "?";
    default: return code < 3 ? d[code] : "?";
  }
}
static bool g_alsCrashed = false;
static volatile bool s_camStoppedHold = false;  // stopped for an update: off until the restart
extern "C" bool bluetti_camera_stopped(void) { return s_camStoppedHold; }
static volatile int s_camHolds = 0;     // how many https jobs hold the camera off
static volatile bool s_camRunning = false;
// Only jobs that end in a restart hold the camera (the firmware update and the
// C6 write): stopping it (esp_video_deinit) left the SD card unreadable until a
// restart, and starting it again could freeze the unit. So after a hold the
// camera stays off until the next start-up.
extern "C" void bluetti_camera_hold(bool on) {
  if (!on) return;
  s_camHolds = s_camHolds + 1;
  for (int i = 0; i < 30 && s_camRunning; i++) vTaskDelay(pdMS_TO_TICKS(100));  // wait for the stop
}
// The camera is started once and left running (starting / stopping it again
// and again froze the unit: INT_WDT). Right after the start the sensor's frame
// length is stretched so it sends only ~2 frames a second instead of 30: the
// image pipeline then hardly loads the PSRAM / CPU, and the SD card, the web
// page and downloads keep their speed. It is stopped only while a firmware
// download / log send holds it.
#define SC202CS_ADDR 0x36
static i2c_master_dev_handle_t s_camDev = nullptr;
static bool camWrite(uint16_t reg, uint8_t v) {
  if (!s_camDev) {
    i2c_device_config_t dc = {};
    dc.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dc.device_address = SC202CS_ADDR;
    dc.scl_speed_hz = 400000;  // the sensor's SCCB speed
    if (i2c_master_bus_add_device(espp::M5StackTab5::get().internal_i2c().native_bus_handle(), &dc, &s_camDev) != ESP_OK) {
      s_camDev = nullptr;
      return false;
    }
  }
  uint8_t b[3] = {(uint8_t)(reg >> 8), (uint8_t)reg, v};
  return i2c_master_transmit(s_camDev, b, 3, 100) == ESP_OK;
}
static bool camSlow() {
  // VTS (frame length in lines): 30 fps uses ~1250; 0x4B00 = 19200 lines ~2 fps.
  // The exposure (in lines) stays as it is, so the readings do not change.
  bool ok = camWrite(0x320e, 0x4B) && camWrite(0x320f, 0x00);
  ESP_LOGI(TAG, "camera frame rate lowered: %s", ok ? "ok" : "failed");
  return ok;
}
static void alsTask(void *) {
  bool running = false;
  int64_t failAt = 0, resumeAt = 0;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(200));
    if (!running) bb_mark(BB_CAM, 4);
    auto &tab5 = espp::M5StackTab5::get();
    // Started once; stopped only for an update that ends in a restart.
    if (s_camHolds > 0) {
      if (running) {
        bb_mark(BB_CAM, 3);
        tab5.stop_camera();
        running = false;
        s_camStoppedHold = true;
        ui_event(-1, "light sensor: off for the update", "");
      }
      s_alsInflight = 0;
      s_camRunning = false;
      g_alsEnable = 0;  // stays off until the restart
      continue;
    }
    if (!g_alsEnable || running) continue;
    int64_t now = esp_timer_get_time();
    if (failAt && now - failAt < 60000000LL) continue;  // retry a failed start after a minute
    if (resumeAt == 0) { resumeAt = now + 5000000LL; continue; }  // 5 s after boot / a hold
    if (now < resumeAt) continue;
    resumeAt = 0;
    s_alsFrames = 0;
    s_alsInflight = ALS_INFLIGHT;
    s_camRunning = true;
    espp::M5StackTab5::CameraControls cc;
    cc.scale = espp::M5StackTab5::CameraScale::QUARTER;  // 320x180 is plenty for an average
    tab5.set_camera_controls(cc);
    bb_mark(BB_CAM, 1);
    running = tab5.initialize_camera(
        [](const uint8_t *d, int w, int h, size_t) {
          bb_mark(BB_CAM, 2);
          if (s_alsFrames++ < 3) return;  // the first frames are still settling
          const uint16_t *px = (const uint16_t *)d;
          uint32_t sum = 0, k = 0;
          for (int y = 0; y < h; y += 6)
            for (int x = 0; x < w; x += 6) {
              uint16_t c = px[y * w + x];
              uint32_t r = (c >> 11) << 3, g = ((c >> 5) & 63) << 2, b = (c & 31) << 3;
              sum += (r * 77 + g * 150 + b * 29) >> 8;
              k++;
            }
          if (!k) return;
          int v = (int)(sum / k);
          g_alsLuma = g_alsLuma < 0 ? v : (g_alsLuma * 2 + v) / 3;  // a little smoothing
        },
        {.name = "als_cam", .stack_size_bytes = 6 * 1024, .priority = 3, .core_id = 0});
    if (!running) {
      // A failed start is not retried: tearing the pipeline down and up again
      // is what upset the SD card and froze the unit. Restart the Tab5 to try again.
      g_alsErr = 1;
      s_alsInflight = 0;
      s_camRunning = false;
      ui_event(-1, "light sensor: camera start failed", "");
      g_alsEnable = 0;
      continue;
    }
    vTaskDelay(pdMS_TO_TICKS(300));  // the sensor is streaming: now slow it down
    bool slow = camSlow();
    g_alsErr = 0;
    failAt = 0;
    ui_event(-1, slow ? "light sensor: camera on, 2 fps" : "light sensor: on, 2 fps FAILED", "");
  }
}
// Apply a reading (UI task), SETUP > LIGHT SWITCH:
// colour: at g_alsTh or below the standard dark look, back at +10;
// level: follows the room in a straight line (see alsApply).
static int g_alsBri = -1;
static bool g_alsDark = false;  // colour side: dark look now
static bool g_alsDim = false;   // level side: dark level now
static void alsApply() {
  if (!g_alsEnable || g_alsLuma < 0) return;
  int L = g_alsLuma;
  if (!g_alsDark && g_alsTh > 0 && L <= g_alsTh) g_alsDark = true;
  else if (g_alsDark && (g_alsTh == 0 || L >= g_alsTh + 10)) g_alsDark = false;
  // Level like a phone: a straight line from the dark level (reading 0) up to the
  // normal level (reading g_alsBriTh and brighter). It moves at most 2 % a
  // second, so a passing shadow or a lamp switched on never makes it jump.
  int lo = g_dimBright < BRI_MIN ? BRI_MIN : g_dimBright;
  int hi = g_brightness < lo ? lo : g_brightness;
  // The sensor never reads 0: covered or in a dark room it still gives about 12
  // (its black level). That reading counts as darkness: the line starts there.
  static int zero = 12;
  if (L < zero) zero = L;
  int Lr = L;  // the raw reading (the colour threshold and "now" use it)
  int F = g_alsBriTh > 0 ? (g_alsBriTh - zero > 1 ? g_alsBriTh - zero : 1) : 0;
  L = Lr - zero < 0 ? 0 : Lr - zero;
  int target = F <= 0 ? hi : L >= F ? hi : lo + (hi - lo) * L / F;
  g_alsDim = target <= lo + 2;
  if (g_alsBri < 0) g_alsBri = target;  // first reading: straight there
  else if (target > g_alsBri) g_alsBri = g_alsBri + (target - g_alsBri > 2 ? 2 : target - g_alsBri);
  else if (target < g_alsBri) g_alsBri = g_alsBri - (g_alsBri - target > 2 ? 2 : g_alsBri - target);
  static int shown = -1;
  if (!g_slept && g_alsBri != shown) {
    shown = g_alsBri;
    espp::M5StackTab5::get().brightness(briPhys(g_alsBri));
  }
  if (g_slept) shown = -1;  // set again on waking
  // extra dim: from a quarter of the way down to darkness, more black the darker it is
  int q = F > 0 ? (F / 4 > 0 ? F / 4 : 1) : 0;
  int ovT = (F <= 0 || L >= q) ? 0 : g_extraDim * (q - L) / q;
  static int ov = 0;
  if (ovT > ov) ov += (ovT - ov > 2 ? 2 : ovT - ov);
  else if (ovT < ov) ov -= (ov - ovT > 2 ? 2 : ov - ovT);
  if (!g_xdimHold || lv_tick_elaps(g_xdimHold) < 0x80000000u) { g_xdimHold = 0; dimOverlay(ov); }  // not while previewing
  int want = g_alsDark ? 0 : (g_hiConUser == 0 ? 1 : g_hiConUser);
  if (want != g_hiCon) {
    g_hiCon = want;  // not saved: the sensor decides again next time
    if (g_lastShow) g_lastShow();  // redraw the open screen in the new look
  }
}

static void autoDimTick() {
  static int64_t last = 0;
  int64_t now = esp_timer_get_time();
  if (now - last < (g_alsEnable ? 1000000LL : 5000000LL)) return;  // sensor: every second, clock: ~5 s
  last = now;
  if (g_alsEnable) { alsApply(); return; }  // the light sensor takes over from the clock
  applyAutoDim(false);
  int lvl = (g_dimEnable && g_dimActive) ? g_dimBright : g_brightness;
  if (!g_xdimHold || lv_tick_elaps(g_xdimHold) < 0x80000000u) {  // not while previewing
    g_xdimHold = 0;
    dimOverlay(lvl <= BRI_MIN ? g_extraDim : 0);  // no sensor: extra dim at the lowest level
  }
}

// drag on the top status bar: map X (0..1280) to brightness, live.
// Adjusts whichever level is currently showing (dim level at night, else normal).
// ---- screenshot: hold a finger still on the status bar ----
// The screen is drawn again into a buffer in PSRAM (1280x720x2 = 1.8 MB, only
// while a shot is taken) and written to the SD card as SCRnnn.BMP (16-bit) by a
// background task, so the screen keeps running. Needs CONFIG_LV_USE_SNAPSHOT=y.
static volatile bool g_shotBusy = false;
struct Shot { uint8_t *px; uint32_t stride; };
static void shotWrite(void *arg) {
  Shot *sh = (Shot *)arg;
  char path[32] = "";
  for (int n = 1; n < 1000; n++) {
    snprintf(path, sizeof(path), SD_SHOTS "/SCR%03d.BMP", n);
    FILE *t = fopen(path, "rb");
    if (!t) break;
    fclose(t);
  }
  bool ok = false;
  FILE *f = fopen(path, "wb");
  if (f) {
    // 24-bit BMP: every viewer opens it (the 16-bit RGB565 "bitfields" kind
    // was refused by some phones and PCs). 2.7 MB.
    const uint32_t W = 1280, H = 720, row = W * 3, img = row * H, off = 14 + 40;
    uint8_t h[off];
    memset(h, 0, sizeof(h));
    auto u16 = [&](int o, uint32_t v) { h[o] = v; h[o + 1] = v >> 8; };
    auto u32 = [&](int o, uint32_t v) { u16(o, v & 0xFFFF); u16(o + 2, v >> 16); };
    h[0] = 'B'; h[1] = 'M';
    u32(2, off + img); u32(10, off);
    u32(14, 40); u32(18, W); u32(22, H); u16(26, 1); u16(28, 24);
    u32(30, 0);  // BI_RGB
    u32(34, img); u32(38, 2835); u32(42, 2835);
    ok = fwrite(h, 1, off, f) == off;
    uint8_t *line = (uint8_t *)heap_caps_malloc(row, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!line) ok = false;
    for (int y = (int)H - 1; ok && y >= 0; y--) {  // BMP rows go bottom-up
      const uint16_t *src = (const uint16_t *)(sh->px + (size_t)y * sh->stride);
      for (uint32_t x = 0; x < W; x++) {
        uint16_t c = src[x];
        uint8_t r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
        line[x * 3 + 0] = (b << 3) | (b >> 2);  // BMP pixel order: B, G, R
        line[x * 3 + 1] = (g << 2) | (g >> 4);
        line[x * 3 + 2] = (r << 3) | (r >> 2);
      }
      ok = fwrite(line, 1, row, f) == row;
    }
    if (line) heap_caps_free(line);
    ok = (fclose(f) == 0) && ok;
  }
  heap_caps_free(sh->px);
  delete sh;
  if (ok) { bluetti_sound_led(); ESP_LOGI(TAG, "screenshot %s", path); }
  else { bluetti_sound_error(); ESP_LOGW(TAG, "screenshot failed (%s)", path); }
  g_shotBusy = false;
  vTaskDelete(nullptr);
}
static void takeScreenshot() {
#if LV_USE_SNAPSHOT
  if (!g_sdOk || g_shotBusy) { bluetti_sound_error(); return; }
  const uint32_t W = 1280, H = 720, stride = W * 2;
  uint8_t *px = (uint8_t *)heap_caps_malloc(stride * H, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!px) { bluetti_sound_error(); return; }
  lv_draw_buf_t db;
  lv_draw_buf_init(&db, W, H, LV_COLOR_FORMAT_RGB565, stride, px, stride * H);
  if (lv_snapshot_take_to_draw_buf(lv_screen_active(), LV_COLOR_FORMAT_RGB565, &db) != LV_RESULT_OK) {
    heap_caps_free(px);
    bluetti_sound_error();
    return;
  }
  g_shotBusy = true;
  bluetti_sound_tap();
  Shot *sh = new Shot{px, stride};
  if (xTaskCreateWithCaps(shotWrite, "shot", 4096, sh, 1, nullptr, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
    heap_caps_free(px);
    delete sh;
    g_shotBusy = false;
    bluetti_sound_error();
  }
#else
  bluetti_sound_error();  // built without CONFIG_LV_USE_SNAPSHOT
#endif
}
// A press only changes the brightness once the finger has slid a little, so a
// finger held still can take a screenshot instead.
static int g_briPressX = -1;
static bool g_briSlid = false;
static void onStatusPress(lv_event_t *) {
  lv_point_t p;
  lv_indev_t *in = lv_indev_active();
  if (in) lv_indev_get_point(in, &p); else p.x = 0;
  g_briPressX = p.x;
  g_briSlid = false;
}
static void onStatusLong(lv_event_t *) {
  if (!g_briSlid) takeScreenshot();
}
static bool statusSlid() { return g_briSlid; }
static void onStatusBright(lv_event_t *) {
  lv_indev_t *in = lv_indev_active();
  if (!in) return;
  lv_point_t p;
  lv_indev_get_point(in, &p);
  if (!g_briSlid) {
    if (g_briPressX >= 0 && abs(p.x - g_briPressX) < 20) return;
    g_briSlid = true;
  }
  int x = p.x;
  if (x < 0) x = 0;
  if (x > 1280) x = 1280;
  int b = BRI_MIN + (100 - BRI_MIN) * x / 1280;
  if (b < BRI_MIN) b = BRI_MIN;
  if (b > 100) b = 100;
  int *lvl = (g_dimEnable && g_dimActive) ? &g_dimBright : &g_brightness;
  *lvl = b;
  g_slept = false;
  espp::M5StackTab5::get().brightness(briPhys(b));
}
static void onBriSlider(lv_event_t *) {
  if (!g_briSlider) return;
  int v = lv_slider_get_value(g_briSlider);
  g_brightness = v;
  espp::M5StackTab5::get().brightness(briPhys(v));
  if (g_briVal) {
    char t[8];
    snprintf(t, sizeof(t), "%d%%", v);
    lv_label_set_text(g_briVal, t);
  }
}
static void onBriReleased(lv_event_t *) { ui_settings_save(); }
static void onVolSlider(lv_event_t *) {
  if (!g_volSlider) return;
  int v = lv_slider_get_value(g_volSlider);
  g_volume = v;
  bluetti_sound_set_volume(v);
  if (g_volVal) {
    char t[8];
    snprintf(t, sizeof(t), "%d%%", v);
    lv_label_set_text(g_volVal, t);
  }
}
static void onVolReleased(lv_event_t *) {
  ui_settings_save();
  bluetti_sound_tap();  // preview the level
}
static void onSleepSel(lv_event_t *e) {
  g_sleepMin = (int)(intptr_t)lv_event_get_user_data(e);
  g_slept = false;
  ui_settings_save();
  showSettings();
}
// ---- clock set screen (manual RTC time, no NTP needed) ----
static struct tm g_clkEdit;
static void showClock();
static void onClockOpen(lv_event_t *) {
  if (!nowTm(&g_clkEdit)) {
    memset(&g_clkEdit, 0, sizeof(g_clkEdit));
    g_clkEdit.tm_year = 2026 - 1900;
    g_clkEdit.tm_mon = 0;
    g_clkEdit.tm_mday = 1;
    g_clkEdit.tm_hour = 12;
    g_clkEdit.tm_min = 0;
  }
  showClock();
}
static void onClkField(lv_event_t *e) {
  int v = (int)(intptr_t)lv_event_get_user_data(e);
  int field = v / 2, dir = (v & 1) ? 1 : -1;
  struct tm &c = g_clkEdit;
  switch (field) {
    case 0: c.tm_year += dir; if (c.tm_year < 123) c.tm_year = 123; if (c.tm_year > 199) c.tm_year = 199; break;
    case 1: c.tm_mon += dir; if (c.tm_mon < 0) c.tm_mon = 11; if (c.tm_mon > 11) c.tm_mon = 0; break;
    case 2: c.tm_mday += dir; if (c.tm_mday < 1) c.tm_mday = 31; if (c.tm_mday > 31) c.tm_mday = 1; break;
    case 3: c.tm_hour += dir; if (c.tm_hour < 0) c.tm_hour = 23; if (c.tm_hour > 23) c.tm_hour = 0; break;
    case 4: c.tm_min += dir; if (c.tm_min < 0) c.tm_min = 59; if (c.tm_min > 59) c.tm_min = 0; break;
  }
  showClock();
}
static void onClockSave(lv_event_t *) {
  g_clkEdit.tm_sec = 0;
  g_clkEdit.tm_isdst = 0;
  if (g_rtcReady) espp::M5StackTab5::get().set_rtc_time(g_clkEdit);
  syncSysFromRtc(true);  // set by hand: the system clock follows
  showSettings();
}
static void onClockBack(lv_event_t *) { showSettings(); }
static void showClock() {
  g_pendingShow = nullptr;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "SET CLOCK", C_CYAN, &lv_font_montserrat_48, 250, 56);

  // hour / minute: their own words here (the stats screen's HOUR / MIN mean "last hour" / "lowest")
  const char *fn[5] = {"YEAR", "MONTH", "DAY", g_lang ? "\xE6\x99\x82" : "HOUR", g_lang ? "\xE5\x88\x86" : "MIN"};  // 時 / 分
  int vals[5] = {g_clkEdit.tm_year + 1900, g_clkEdit.tm_mon + 1, g_clkEdit.tm_mday, g_clkEdit.tm_hour, g_clkEdit.tm_min};
  for (int i = 0; i < 5; i++) {
    int x = 250 + i * 198;
    lbl(scr, fn[i], C_DIM, &lv_font_montserrat_28, x + 4, 140);
    lv_obj_t *up = panel(scr, x, 178, 180, 76, 0x0C141B, C_GRAY);
    lv_obj_set_style_border_width(up, 2, 0);
    lv_obj_t *ul = lbl(up, "+", C_SKY, &lv_font_montserrat_48, 0, 0);
    lv_obj_center(ul);
    clk(up, onClkField, LV_EVENT_CLICKED, (void *)(intptr_t)(i * 2 + 1));
    lv_obj_t *vp = panel(scr, x, 262, 180, 80, C_TILE, C_TILE_BD);
    char vb[8];
    snprintf(vb, sizeof(vb), i == 0 ? "%d" : "%02d", vals[i]);
    lv_obj_t *vl = lbl(vp, vb, C_LIGHT, &lv_font_montserrat_28, 0, 0);
    lv_obj_center(vl);
    lv_obj_t *dn = panel(scr, x, 350, 180, 76, 0x0C141B, C_GRAY);
    lv_obj_set_style_border_width(dn, 2, 0);
    lv_obj_t *dl = lbl(dn, "-", C_SKY, &lv_font_montserrat_48, 0, 0);
    lv_obj_center(dl);
    clk(dn, onClkField, LV_EVENT_CLICKED, (void *)(intptr_t)(i * 2 + 0));
  }

  lv_obj_t *sv = panel(scr, 250, 468, 260, 70, 0x082630, C_CYAN);
  lv_obj_set_style_border_width(sv, 2, 0);
  lv_obj_t *sl = lbl(sv, "SAVE", C_CYAN, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(sl);
  clk(sv, onClockSave, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *back = panel(scr, 530, 468, 260, 70, 0x0C141B, C_PANEL_BD);
  lv_obj_t *bl = lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(bl);
  clkFast(back, onClockBack, nullptr);
}

// ---- Wi-Fi screen: scan, pick an AP, type the password, connect ----
// Uses a self-drawn keypad (panel/lbl/clk primitives) instead of lv_keyboard,
// which does not render on this BSP's LVGL build.
static char g_wifiSel[33] = "";
static char g_apSsid[20][33];
static char g_wifiPw[65] = "";   // password being typed
static int g_kbMode = 0;         // 0 lower, 1 upper, 2 symbols
static bool g_wifiReveal = false;  // show the password in clear
// the keypad types into this buffer; each screen that draws it sets these four
static char *g_kbBuf = g_wifiPw;
static int g_kbMax = (int)sizeof(g_wifiPw) - 1;
static void (*g_kbShow)() = nullptr;  // redraw after a layout switch
static void (*g_kbDone)() = nullptr;  // OK key
static lv_obj_t *g_wifiStatusLbl = nullptr;
static lv_obj_t *g_wifiSelLbl = nullptr;
static lv_obj_t *g_wifiPwLbl = nullptr;
static lv_obj_t *g_wifiListBox = nullptr;
static int g_wifiShownCount = -1;

// keypad control codes (anything >=32 is a literal character)
enum { KB_DEL = -1, KB_SPACE = -2, KB_SHIFT = -3, KB_SYM = -4, KB_CLEAR = -5, KB_DONE = -6 };

static void wifiStatusText(char *b, size_t n) {
  switch (bluetti_wifi_state()) {
    case BW_CONNECTED: snprintf(b, n, "Connected: %s  (%s)", bluetti_wifi_ssid(), bluetti_wifi_ip()); break;
    case BW_CONNECTING: snprintf(b, n, "Connecting to %s ...", bluetti_wifi_ssid()); break;
    case BW_FAILED: snprintf(b, n, "Failed: %s  (check password)", bluetti_wifi_ssid()); break;
    default: snprintf(b, n, "Not connected"); break;
  }
}
static void refreshPwLabel();
static void wifiPopulateList() {
  if (!g_wifiListBox) return;
  lv_obj_clean(g_wifiListBox);
  int n = bluetti_wifi_scan_count();
  if (n > 20) n = 20;
  if (n == 0) {
    lbl(g_wifiListBox, bluetti_wifi_scanning() ? "scanning..." : "tap SCAN", C_DIM, &lv_font_montserrat_28, 12, 12);
    return;
  }
  for (int k = 0; k < n; k++) {
    int rssi = 0;
    bool locked = false;
    if (!bluetti_wifi_scan_get(k, g_apSsid[k], sizeof(g_apSsid[k]), &rssi, &locked)) continue;
    if (!g_apSsid[k][0]) continue;
    lv_obj_t *row = panel(g_wifiListBox, 6, k * 64 + 6, 448, 56, C_TILE, C_TILE_BD);
    lbl(row, g_apSsid[k], C_LIGHT, &lv_font_montserrat_28, 12, 12);
    char rs[20];
    snprintf(rs, sizeof(rs), "%s %ddB", locked ? "#" : "o", rssi);
    lbl(row, rs, C_DIM, &lv_font_montserrat_14, 360, 20);
    clk(row, [](lv_event_t *e) {
      int idx = (int)(intptr_t)lv_event_get_user_data(e);
      snprintf(g_wifiSel, sizeof(g_wifiSel), "%s", g_apSsid[idx]);
      if (g_wifiSelLbl) {
        char s[48];
        snprintf(s, sizeof(s), "AP: %s", g_wifiSel);
        setTxt(g_wifiSelLbl, s, &lv_font_montserrat_28);
      }
      refreshPwLabel();
    }, LV_EVENT_CLICKED, (void *)(intptr_t)k);
  }
}
static void wifiTick() {
  if (g_wifiStatusLbl) {
    char s[80];
    wifiStatusText(s, sizeof(s));
    setTxt(g_wifiStatusLbl, s, &lv_font_montserrat_28);
  }
  if (!bluetti_wifi_scanning() && bluetti_wifi_scan_count() != g_wifiShownCount) {
    g_wifiShownCount = bluetti_wifi_scan_count();
    wifiPopulateList();
  }
}
static void onWifiScan(lv_event_t *) {
  bluetti_wifi_scan_start();
  g_wifiShownCount = -1;
  wifiPopulateList();
}
static int g_wifiSlot = 0;  // where CONNECT saves: 0 home, 1 phone (hotspot)
// Password of the chosen network if it is one of the two kept ones: not typed again
// (masapp 2026-12-26: every time he went back to the car's Wi-Fi).
static const char *wifiKeptPw() {
  for (int j = 0; j < 2; j++) {
    const int k = j ? 1 - g_wifiSlot : g_wifiSlot;
    if (g_wifiSel[0] && !strcmp(g_wifiSel, bluetti_wifi_saved(k))) return bluetti_wifi_saved_pass(k);
  }
  return "";
}
static void wifiGo() {
  if (!g_wifiSel[0]) return;
  char s[33], w[65];  // copies: what is kept is written anew
  snprintf(s, sizeof(s), "%s", g_wifiSel);
  snprintf(w, sizeof(w), "%s", g_wifiPw[0] ? g_wifiPw : wifiKeptPw());
  bluetti_wifi_connect_slot(g_wifiSlot, s, w);
}
static void refreshPwLabel() {
  if (!g_wifiPwLbl) return;
  int n = (int)strlen(g_kbBuf);
  const char *none = g_kbBuf == g_wifiPw && wifiKeptPw()[0] ? "(saved password)" : "(password)";
  if (g_wifiReveal) {
    setTxt(g_wifiPwLbl, n ? g_kbBuf : none, &lv_font_montserrat_28);
  } else {
    char dots[80];
    int m = n < 24 ? n : 24;
    int k = 0;
    for (; k < m; k++) dots[k] = '*';
    dots[k] = 0;
    setTxt(g_wifiPwLbl, n ? dots : none, &lv_font_montserrat_28);
  }
}
static void onWifiConnect(lv_event_t *) { wifiGo(); }
static void onWifiForget(lv_event_t *) {
  bluetti_wifi_forget_slot(g_wifiSlot);
  g_wifiSel[0] = 0;
  g_wifiPw[0] = 0;
  showWifi();  // "saved:" too
}
static void onWifiReveal(lv_event_t *) {
  g_wifiReveal = !g_wifiReveal;
  refreshPwLabel();
}
static void onKbKey(lv_event_t *e) {
  int code = (int)(intptr_t)lv_event_get_user_data(e);
  int n = (int)strlen(g_kbBuf);
  if (code >= 32) {
    if (n < g_kbMax) {
      g_kbBuf[n] = (char)code;
      g_kbBuf[n + 1] = 0;
    }
  } else if (code == KB_DEL) {
    if (n > 0) g_kbBuf[n - 1] = 0;
  } else if (code == KB_SPACE) {
    if (n < g_kbMax) {
      g_kbBuf[n] = ' ';
      g_kbBuf[n + 1] = 0;
    }
  } else if (code == KB_CLEAR) {
    g_kbBuf[0] = 0;
  } else if (code == KB_SHIFT) {
    g_kbMode = (g_kbMode == 1) ? 0 : 1;
    g_kbShow();
    return;
  } else if (code == KB_SYM) {
    g_kbMode = (g_kbMode == 2) ? 0 : 2;
    g_kbShow();
    return;
  } else if (code == KB_DONE) {
    g_kbDone();
    return;
  }
  refreshPwLabel();
}
static void onWifiBack(lv_event_t *) { showSettings(); }

// one keypad key: a panel with a centered label, wired to onKbKey
static void kbKey(lv_obj_t *scr, int x, int y, int w, int h, const char *label, int code, uint32_t txt) {
  lv_obj_t *k = panel(scr, x, y, w, h, 0x0C1620, C_GRAY);
  lv_obj_set_style_border_width(k, 1, 0);
  int keep = g_lang;
  g_lang = 0;  // the keyboard stays English (OK, space, del, clear)
  lv_obj_t *l = lbl(k, label, txt, &lv_font_montserrat_28, 0, 0);
  g_lang = keep;
  lv_obj_center(l);
  clk(k, onKbKey, LV_EVENT_CLICKED, (void *)(intptr_t)code);
}
// draw the keypad for the current mode at the bottom of the screen
static void drawKeypad(lv_obj_t *scr) {
  static const char *lower[3] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
  static const char *upper[3] = {"QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM"};
  static const char *sym[3] = {"1234567890", "-_.@!#$%&*", "+=/:,;?()"};
  const char **rows = g_kbMode == 1 ? upper : (g_kbMode == 2 ? sym : lower);
  int kw = 96, kh = 60, gx = 4, gy = 6, y0 = 384;
  for (int r = 0; r < 3; r++) {
    const char *row = rows[r];
    int len = (int)strlen(row);
    int x0 = 250 + (r == 1 ? 50 : (r == 2 ? 100 : 0));
    int y = y0 + r * (kh + gy);
    for (int c = 0; c < len; c++) {
      char ch[2] = {row[c], 0};
      kbKey(scr, x0 + c * (kw + gx), y, kw, kh, ch, (int)(unsigned char)row[c], C_LIGHT);
    }
  }
  // bottom control row
  int y = y0 + 3 * (kh + gy);
  kbKey(scr, 250, y, 150, kh, g_kbMode == 1 ? "abc" : "ABC", KB_SHIFT, C_CYAN);
  kbKey(scr, 404, y, 150, kh, g_kbMode == 2 ? "abc" : "123", KB_SYM, C_CYAN);
  kbKey(scr, 558, y, 300, kh, "space", KB_SPACE, C_SKY);
  kbKey(scr, 862, y, 150, kh, "del", KB_DEL, C_AMBER);
  kbKey(scr, 1016, y, 150, kh, "clear", KB_CLEAR, C_AMBER);
  kbKey(scr, 1170, y, 90, kh, "OK", KB_DONE, C_GREEN);
}

static void showWifi() {
  g_pendingShow = nullptr;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, g_wifiSlot ? "PHONE WI-FI" : "HOME WI-FI", C_CYAN, &lv_font_montserrat_48, 250, 56);
  g_wifiStatusLbl = nullptr;
  g_wifiSelLbl = nullptr;
  g_wifiPwLbl = nullptr;
  g_kbBuf = g_wifiPw;
  g_kbMax = (int)sizeof(g_wifiPw) - 1;
  g_kbShow = showWifi;
  g_kbDone = wifiGo;
  g_wifiListBox = nullptr;

  if (!bluetti_wifi_available()) {
    lbl(scr, "Wi-Fi stack unavailable.", C_AMBER, &lv_font_montserrat_28, 250, 150);
    lbl(scr, "The ESP32-C6 co-processor firmware reports BLE-only;", C_DIM, &lv_font_montserrat_28, 250, 200);
    lbl(scr, "a C6 (esp-hosted) firmware update is needed for Wi-Fi.", C_DIM, &lv_font_montserrat_28, 250, 240);
    lv_obj_t *bk = panel(scr, 250, 320, 220, 64, 0x0C141B, C_PANEL_BD);
    lv_obj_t *bl = lbl(bk, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0);
    lv_obj_center(bl);
    clkFast(bk, onWifiBack, nullptr);
    return;
  }

  char st[80];
  wifiStatusText(st, sizeof(st));
  g_wifiStatusLbl = lbl(scr, st, C_GREEN, &lv_font_montserrat_28, 250, 118);

  // SCAN button
  lv_obj_t *sc = panel(scr, 960, 108, 160, 56, 0x082630, C_CYAN);
  lv_obj_set_style_border_width(sc, 2, 0);
  lv_obj_t *scl = lbl(sc, "SCAN", C_CYAN, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(scl);
  clk(sc, onWifiScan, LV_EVENT_CLICKED, nullptr);

  lv_obj_t *bk = panel(scr, 1130, 108, 120, 56, 0x0C141B, C_PANEL_BD);
  lv_obj_t *bl = lbl(bk, "BACK", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(bl);
  clkFast(bk, onWifiBack, nullptr);

  // left: scrollable AP list
  g_wifiListBox = panel(scr, 250, 166, 468, 200, 0x0A1119, C_PANEL_BD);
  lv_obj_add_flag(g_wifiListBox, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(g_wifiListBox, LV_DIR_VER);
  wifiPopulateList();

  // right: selected AP + password display + buttons
  char selb[48];
  snprintf(selb, sizeof(selb), "AP: %s", g_wifiSel[0] ? g_wifiSel : "(none)");
  g_wifiSelLbl = lbl(scr, selb, C_SKY, &lv_font_montserrat_28, 760, 166);

  lv_obj_t *pwbox = panel(scr, 760, 210, 360, 60, C_TILE, C_TILE_BD);
  g_wifiPwLbl = lbl(pwbox, "(password)", C_LIGHT, &lv_font_montserrat_28, 12, 14);
  refreshPwLabel();
  lv_obj_t *sh = panel(scr, 1130, 210, 120, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_t *shl = lbl(sh, "SHOW", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(shl);
  clk(sh, onWifiReveal, LV_EVENT_CLICKED, nullptr);

  lv_obj_t *cn = panel(scr, 760, 288, 200, 60, 0x082630, C_CYAN);
  lv_obj_set_style_border_width(cn, 2, 0);
  lv_obj_t *cnl = lbl(cn, "CONNECT", C_CYAN, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(cnl);
  clk(cn, onWifiConnect, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *fg = panel(scr, 980, 288, 270, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_t *fgl = lbl(fg, "FORGET", C_AMBER, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(fgl);
  clk(fg, onWifiForget, LV_EVENT_CLICKED, nullptr);
  {  // what is kept now (FORGET drops it)
    char sv[64];
    const char *n = bluetti_wifi_saved(g_wifiSlot);
    if (n[0]) snprintf(sv, sizeof(sv), "saved: %s", n);
    else snprintf(sv, sizeof(sv), "nothing saved yet");
    lv_obj_t *l = lbl(scr, sv, C_DIM, &lv_font_montserrat_20, 700, 74);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_size(l, 540, 26);
  }

  // self-drawn keypad at the bottom
  drawKeypad(scr);

  g_screenTick = wifiTick;  // refresh status + scan list in place
}

// a button of the IPHONE HOTSPOT screen
static lv_obj_t *tetherBtn(lv_obj_t *scr, int x, int y, int w, const char *t, uint32_t col, bool strong) {
  lv_obj_t *p = panel(scr, x, y, w, 60, strong ? 0x082630 : 0x0C141B, col);
  lv_obj_set_style_border_width(p, 2, 0);
  lv_obj_center(lbl(p, t, col, &lv_font_montserrat_28, 0, 0));
  return p;
}

// ---- on-device QR rendered as an LVGL image ----
EXT_RAM_BSS_ATTR static uint8_t g_qrm[64 * 64];
static int g_qrn = 0;
static void qrModuleCb(esp_qrcode_handle_t h) {
  int n = esp_qrcode_get_size(h);
  if (n > 64) n = 64;
  g_qrn = n;
  for (int y = 0; y < n; y++)
    for (int x = 0; x < n; x++) g_qrm[y * 64 + x] = esp_qrcode_get_module(h, x, y) ? 1 : 0;
}
static lv_image_dsc_t g_qrDsc;  // persists while the image is shown
static lv_obj_t *makeQr(lv_obj_t *parent, const char *data, int scale) {
  g_qrn = 0;
  esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
  cfg.display_func = qrModuleCb;
  cfg.max_qrcode_version = 10;
  if (esp_qrcode_generate(&cfg, data) != ESP_OK || g_qrn == 0) return nullptr;
  int quiet = 2, mods = g_qrn + quiet * 2, px = mods * scale;
  size_t bytes = (size_t)px * px * 2;  // RGB565
  if (g_qrBuf) {
    free(g_qrBuf);
    g_qrBuf = nullptr;
  }
  g_qrBuf = (uint8_t *)malloc(bytes);
  if (!g_qrBuf) return nullptr;
  uint16_t *p = (uint16_t *)g_qrBuf;
  for (int y = 0; y < px; y++) {
    int my = y / scale - quiet;
    for (int x = 0; x < px; x++) {
      int mx = x / scale - quiet;
      bool black = (mx >= 0 && mx < g_qrn && my >= 0 && my < g_qrn && g_qrm[my * 64 + mx]);
      p[y * px + x] = black ? 0x0000 : 0xFFFF;
    }
  }
  memset(&g_qrDsc, 0, sizeof(g_qrDsc));
  g_qrDsc.header.cf = LV_COLOR_FORMAT_RGB565;
  g_qrDsc.header.w = px;
  g_qrDsc.header.h = px;
  g_qrDsc.header.stride = px * 2;
  g_qrDsc.data = g_qrBuf;
  g_qrDsc.data_size = bytes;
  lv_obj_t *img = lv_image_create(parent);
  lv_image_set_src(img, &g_qrDsc);
  return img;
}

// ---- WEB screen: the address for a browser and its QR ----
static void showWeb() {
  g_pendingShow = showWeb;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "WEB", C_CYAN, &lv_font_montserrat_48, 250, 56);
  char qu[48] = "";

  bool conn = bluetti_wifi_state() == BW_CONNECTED;
  if (conn) {
    char url[40];
    snprintf(url, sizeof(url), "http://%s/", bluetti_wifi_ip());
    strcpy(qu, url);
    lbl(scr, "Open in a browser:", C_DIM, &lv_font_montserrat_28, 250, 130);
    lbl(scr, url, C_GREEN, &lv_font_montserrat_28, 250, 170);
    char host[48];
    snprintf(host, sizeof(host), "or  http://%s.local/", bluetti_web_host()[0] ? bluetti_web_host() : bluetti_tab_host());
    lbl(scr, host, C_SKY, &lv_font_montserrat_28, 250, 214);
    if (bluetti_bt_net_up() && !bluetti_net_is_bt()) {  // the iPhone reaches it that way too
      snprintf(host, sizeof(host), bluetti_dongle_usb() ? "iPhone over USB:  http://%s/" : "iPhone over Bluetooth:  http://%s/", bluetti_bt_net_ip());
      lbl(scr, host, C_LIGHT, &lv_font_montserrat_20, 250, 254);
    }
  } else if (bluetti_share_running()) {  // no net, but devices on the Tab5's own Wi-Fi reach it
    lbl(scr, "From a device on the Tab5's own Wi-Fi:", C_DIM, &lv_font_montserrat_28, 250, 130);
    char host[48];
    snprintf(host, sizeof(host), "http://%s/", bluetti_share_ip());
    snprintf(qu, sizeof(qu), "%s", host);
    lbl(scr, host, C_GREEN, &lv_font_montserrat_28, 250, 170);
    snprintf(host, sizeof(host), "or  http://%s.local/", bluetti_web_host()[0] ? bluetti_web_host() : bluetti_tab_host());
    lbl(scr, host, C_SKY, &lv_font_montserrat_28, 250, 214);
  } else {
    lbl(scr, "Wi-Fi not connected (see WI-FI screen)", C_AMBER, &lv_font_montserrat_28, 250, 150);
  }

  if (lv_obj_t *qr = qu[0] ? makeQr(scr, qu, 8) : nullptr) {
    lv_obj_align(qr, LV_ALIGN_TOP_LEFT, 250, 334);
    lbl(scr, "Scan this QR with the iPhone camera", C_LIGHT, &lv_font_montserrat_28, 640, 360);
  }

  lv_obj_t *back = panel(scr, 250, 626, 240, 64, 0x0C141B, C_PANEL_BD);
  lv_obj_t *bl = lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(bl);
  clk(back, [](lv_event_t *) { showSettings(); }, LV_EVENT_CLICKED, nullptr);
}

static char g_setMsg[48] = "";  // transient status line on the settings screen
static void onBackupNow(lv_event_t *) {
  if (!g_sdOk) { snprintf(g_setMsg, sizeof(g_setMsg), "No SD card"); showSettings(); return; }
  bluetti_backup_save();
  snprintf(g_setMsg, sizeof(g_setMsg), "Backed up to SD");
  showSettings();
}
static void onRestoreNow(lv_event_t *) {
  if (!g_sdOk) { snprintf(g_setMsg, sizeof(g_setMsg), "No SD card"); showSettings(); return; }
  int n = bluetti_backup_restore_all();  // force-overwrite all settings from SD
  if (n < 0) snprintf(g_setMsg, sizeof(g_setMsg), "No backup on SD");
  else if (n == 0) snprintf(g_setMsg, sizeof(g_setMsg), "Nothing to restore");
  else snprintf(g_setMsg, sizeof(g_setMsg), "Restored %d - rebooting...", n);
  showSettings();
  if (n > 0) {  // reboot so running modules (units, Wi-Fi) reload from NVS
    lv_refr_now(lv_display_get_default());
    vTaskDelay(pdMS_TO_TICKS(1200));
    esp_restart();
  }
}
static void showDim();  // auto night-dim sub-screen (defined below)
static void showSpeed();
static void showBtTest();  // ways to run the Bluetooth link, measured
static void showShare();   // the Tab5's own Wi-Fi: its net for other devices
static void showUsbBle();  // BLUETTI units over the same dongle
static void showDongle();  // iPhone hotspot over a USB Bluetooth dongle (defined below)
static void showAlsTh();  // light switch level (defined below)
static void showUpdate();
static void showVersions();              // beta version picker / downgrade (defined below)
static void onOpenVersions(lv_event_t *);
static char g_verPending[24] = "";       // version awaiting install confirmation
static ota_state_t g_otaLastState = (ota_state_t)-1;
static int g_otaLastProg = -1;
static lv_obj_t *g_cpuLbl = nullptr;  // FIRMWARE screen: "CPU MAX / ECO / SLEEP", kept current
static lv_obj_t *g_ramLbl = nullptr;  // FIRMWARE screen: the RAM line (C6 part read every 30 s)
static void ramText(char *hl, int n) {
  char hp[96];
  bluetti_heap_text(hp, sizeof(hp));
  int cf, cl, cm;
  if (bluetti_c6_mem(&cf, &cl, &cm)) snprintf(hl, n, "RAM  %s   C6: free %dK (lowest %dK), largest %dK", hp, cf, cm, cl);
  else snprintf(hl, n, "RAM  %s   C6: -", hp);
}
static void cpuText(char *b, int n) {
  snprintf(b, n, "CPU %s  (power save %s)  BT scan %s", bluetti_power_mode(), bluetti_power_enabled() ? "on" : "off",
           !bluetti_ble_scan_on() ? "off" : bluetti_ble_scan_light() ? "light" : "full");
}
static void updateTick() {  // runs ~every 400ms while the FIRMWARE screen is open
  static uint32_t ramAt = 0;
  if (g_ramLbl && lv_tick_elaps(ramAt) > 5000) {  // the RAM line every 5 s
    ramAt = lv_tick_get();
    char b[180];
    ramText(b, sizeof(b));
    lv_label_set_text(g_ramLbl, b);
  }
  if (g_cpuLbl) {  // the power mode changes on its own (20 s untouched): just this line
    char b[64];
    cpuText(b, sizeof(b));
    char tb[96];
    const char *t = tr(b, tb, sizeof(tb));
    if (strcmp(lv_label_get_text(g_cpuLbl), t) != 0) lv_label_set_text(g_cpuLbl, t);
  }
  ota_state_t st = bluetti_ota_state();
  int pr = bluetti_ota_progress();
  static int lastPre = -1;
  int pp = 0, ps = bluetti_ota_prefetch(&pp);
  int pre = ps * 1000 + pp / 5;  // the background download: redraw every 5 %
  if (st != g_otaLastState || pr != g_otaLastProg || pre != lastPre) {
    lastPre = pre;
    showUpdate();  // state moved -> redraw
  }
}
static void onC6FwOpen(lv_event_t *);
static void onUpdCheck(lv_event_t *) { bluetti_ota_check(); showUpdate(); }
static void onUpdApply(lv_event_t *) { bluetti_ota_apply(); showUpdate(); }
static void onUpdBack(lv_event_t *) { showSettings(); }
// ---- FIRMWARE UPDATE (OTA) ----
// ---- the beta word (the same one the beta web flasher asks for) ----
static void onBetaDone() {
  if (strcmp(g_betaBuf, "BLUETTI") == 0) {
    g_wifiReveal = false;
    if (bluetti_ota_set_channel("beta") && bluetti_wifi_state() == BW_CONNECTED) bluetti_ota_check();
    showUpdate();
    return;
  }
  snprintf(g_betaMsg, sizeof(g_betaMsg), "Not the beta word");
  bluetti_sound_error();
  showBetaWord();
}
static void showBetaWord() {
  g_pendingShow = nullptr;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_wifiPwLbl = nullptr;
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "BETA CHANNEL", C_CYAN, &lv_font_montserrat_48, 250, 56);
  lbl(scr, "Test builds, for testers. Enter the beta word.", C_LIGHT, &lv_font_montserrat_28, 250, 130);
  if (g_betaMsg[0]) lbl(scr, g_betaMsg, C_AMBER, &lv_font_montserrat_28, 250, 190);
  lv_obj_t *box = panel(scr, 250, 270, 360, 60, C_TILE, C_TILE_BD);
  g_wifiPwLbl = lbl(box, "(password)", C_LIGHT, &lv_font_montserrat_28, 12, 14);
  g_kbBuf = g_betaBuf;
  g_kbMax = (int)sizeof(g_betaBuf) - 1;
  g_kbShow = showBetaWord;
  g_kbDone = onBetaDone;
  refreshPwLabel();
  lv_obj_t *sh = panel(scr, 626, 270, 110, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(sh, "SHOW", C_SKY, &lv_font_montserrat_28, 0, 0));
  clk(sh, onWifiReveal, LV_EVENT_CLICKED, nullptr);
  pwButton(scr, 756, 270, 200, "< BACK", C_SKY, [](lv_event_t *) { g_wifiReveal = false; showUpdate(); });
  drawKeypad(scr);
}
static const char *const FLASH_URL_REL  = "https://xcygnus764.github.io/Bluetti-Tab5/flash.html";
static const char *const FLASH_URL_BETA = "https://xcygnus764.github.io/Bluetti-Tab5/flash-beta.html";
static void showUpdate() {
  g_cpuLbl = nullptr;
  g_ramLbl = nullptr;
  g_pendingShow = showUpdate;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_screenTick = updateTick;  // poll OTA state so the screen leaves "Checking..." on its own
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "FIRMWARE UPDATE", C_CYAN, &lv_font_montserrat_48, 250, 56);

  char cv[64];
  bool relBuild = strcmp(bluetti_ota_build_channel(), "release") == 0;
  bool chanBeta = strcmp(bluetti_ota_channel(), "beta") == 0;
  bool crossChan = relBuild == chanBeta;  // following the other channel than this build's
  snprintf(cv, sizeof(cv), relBuild ? (chanBeta ? "Current: %s   release build / beta channel" : "Current: %s   release build / release channel")
                                     : (chanBeta ? "Current: %s   beta build / beta channel" : "Current: %s   beta build / release channel"),
           bluetti_ota_version());
  lbl(scr, cv, C_LIGHT, &lv_font_montserrat_28, 250, 140);
  if (bluetti_ota_old_layout())
    lbl(scr, "A bigger-partition update is ready - flash from a PC to add room (units are kept).", C_AMBER, &lv_font_montserrat_20, 250, 176);

  bool wconn = bluetti_wifi_state() == BW_CONNECTED;
  ota_state_t st = bluetti_ota_state();

  // status line
  char line[80];
  uint32_t lc = C_DIM;
  if (!wconn) { snprintf(line, sizeof(line), "Wi-Fi not connected - connect first (SETTINGS -> WI-FI)"); lc = C_AMBER; }
  else if (st == OTA_CHECKING) { snprintf(line, sizeof(line), "Checking GitHub..."); lc = C_SKY; }
  else if (st == OTA_UPTODATE) { snprintf(line, sizeof(line), "Up to date."); lc = C_GREEN; }
  else if (st == OTA_AVAILABLE && crossChan) { snprintf(line, sizeof(line), chanBeta ? "Beta version: %s - press UPDATE to switch" : "Release version: %s - press UPDATE to switch", bluetti_ota_latest()); lc = C_GREEN; }
  else if (st == OTA_AVAILABLE) { snprintf(line, sizeof(line), "Update available: %s", bluetti_ota_latest()); lc = C_GREEN; }
  else if (st == OTA_UPDATING) { snprintf(line, sizeof(line), "Updating... %d%%  (do not power off)", bluetti_ota_progress()); lc = C_SKY; }
  else if (st == OTA_DONE) { snprintf(line, sizeof(line), "Done - restarting..."); lc = C_GREEN; }
  else if (st == OTA_ERROR) { snprintf(line, sizeof(line), "Error: %s", bluetti_ota_error()); lc = C_AMBER; }
  else { snprintf(line, sizeof(line), "Press CHECK to look for a new version."); }
  lbl(scr, line, lc, &lv_font_montserrat_28, 250, 210);
  if (st == OTA_AVAILABLE) {  // downloaded in the background already?
    int pp = 0, ps = bluetti_ota_prefetch(&pp);
    char pl[80];
    if (ps == 1) snprintf(pl, sizeof(pl), "downloading in the background: %d%%", pp);
    else if (ps == 2) snprintf(pl, sizeof(pl), "downloaded - UPDATE takes a few seconds");
    else pl[0] = 0;
    if (pl[0]) lbl(scr, pl, ps == 2 ? C_GREEN : C_DIM, &lv_font_montserrat_20, 250, 248);
  }

  if (bluetti_ota_rolled_back() && st != OTA_UPDATING && st != OTA_DONE)
    lbl(scr, "Last update failed to start and was undone. Please try again.", C_AMBER, &lv_font_montserrat_28, 250, 270);

  // two bars while updating: the download, then the flash write
  if (st == OTA_UPDATING || st == OTA_DONE) {
    int dl = 100, wr = 100;
    if (st != OTA_DONE) bluetti_ota_bars(&dl, &wr);
    for (int b = 0; b < 2; b++) {
      int y = 262 + b * 44, pct = b ? wr : dl;
      lv_obj_t *track = panel(scr, 250, y, 640, 34, C_TILE, C_TILE_BD);
      int w = 640 * pct / 100;
      if (w < 4) w = 4;
      lv_obj_t *fill = panel(track, 0, 0, w, 34, b ? C_AMBER : C_GREEN, b ? C_AMBER : C_GREEN);
      lv_obj_set_style_radius(fill, 8, 0);
      char t[32];
      snprintf(t, sizeof(t), b ? "WRITE %d%%" : "DOWNLOAD %d%%", pct);
      lbl(scr, t, b ? C_AMBER : C_GREEN, &lv_font_montserrat_20, 906, y + 6);
    }
  }

  // CHECK button (disabled look while busy or offline)
  bool busy = (st == OTA_CHECKING || st == OTA_UPDATING);
  if (!busy && st != OTA_DONE) {
    lv_obj_t *cb = panel(scr, 250, 340, 300, 90, 0x0C141B, wconn ? C_CYAN : C_GRAY);
    lv_obj_set_style_border_width(cb, 2, 0);
    lv_obj_t *cl = lbl(cb, "CHECK", wconn ? C_CYAN : C_DIM, &lv_font_montserrat_28, 0, 0);
    lv_obj_center(cl);
    if (wconn) clk(cb, onUpdCheck, LV_EVENT_CLICKED, nullptr);
  }
  // UPDATE NOW button, only when an update is available
  if (st == OTA_AVAILABLE && wconn) {
    lv_obj_t *ub = panel(scr, 580, 340, 360, 90, 0x06261B, C_GREEN);
    lv_obj_set_style_border_width(ub, 2, 0);
    lv_obj_t *ul = lbl(ub, "UPDATE NOW", C_GREEN, &lv_font_montserrat_28, 0, 0);
    lv_obj_center(ul);
    clk(ub, onUpdApply, LV_EVENT_CLICKED, nullptr);
  }

  if (!busy && st != OTA_DONE && !bluetti_ota_old_layout()) {  // switch beta <-> release (to beta: the beta word)
    bool beta = strcmp(bluetti_ota_channel(), "beta") == 0;
    lv_obj_t *chb = panel(scr, 960, 340, 290, 90, 0x0C141B, C_SKY);
    lv_obj_set_style_border_width(chb, 2, 0);
    lv_obj_center(lbl(chb, beta ? "TO RELEASE" : "TO BETA", C_SKY, &lv_font_montserrat_28, 0, 0));
    clk(chb, [](lv_event_t *) {
      if (strcmp(bluetti_ota_channel(), "beta") == 0) {
        if (bluetti_ota_set_channel("release") && bluetti_wifi_state() == BW_CONNECTED) bluetti_ota_check();
        showUpdate();
      } else {
        g_betaBuf[0] = 0;
        g_betaMsg[0] = 0;
        showBetaWord();
      }
    }, LV_EVENT_CLICKED, nullptr);
  }
  if (bluetti_ota_old_layout()) {
    lbl(scr, "A partition upgrade is available. On a PC, open this page in Chrome or", C_LIGHT, &lv_font_montserrat_28, 250, 452);
    lbl(scr, "Edge and click Install - your registered units and settings are kept.", C_LIGHT, &lv_font_montserrat_28, 250, 494);
    if (lv_obj_t *qr = makeQr(scr, relBuild ? FLASH_URL_REL : FLASH_URL_BETA, 5)) lv_obj_align(qr, LV_ALIGN_TOP_LEFT, 1000, 150);
  } else {
    lbl(scr, "Keeps your registered units and settings. If an update ever fails to", C_DIM, &lv_font_montserrat_28, 250, 452);
    lbl(scr, "boot, the Tab5 falls back to the current firmware automatically.", C_DIM, &lv_font_montserrat_28, 250, 494);
  }

  if (st != OTA_UPDATING) {  // for speed reports: one photo of this screen tells where the time goes
    unsigned fk, mk;
    heapInfo(fk, mk);
    int mins = (int)((esp_timer_get_time() - g_perf.since) / 60000000) + 1;
    char pf[160];
    snprintf(pf, sizeof(pf), "SPEED  touch %d + draw %d ms   max %d + %d   other %d   redraws %d/min   RAM %u/%uK   S3 %s %d",
             g_perf.wait, g_perf.draw, g_perf.waitMax, g_perf.drawMax, g_perf.otherMax, g_perf.rebuilds / mins, fk, mk,
             bluetti_relay_up() ? "on" : "off", bluetti_ble_relay_links());
    lbl(scr, pf, C_DIM, &lv_font_montserrat_14, 250, 550);
    cpuText(pf, sizeof(pf));
    g_cpuLbl = lbl(scr, pf, C_DIM, &lv_font_montserrat_14, 900, 570);
    char hl[180];  // internal RAM in pieces: what an update can get
    ramText(hl, sizeof(hl));
    g_ramLbl = lbl(scr, hl, C_DIM, &lv_font_montserrat_14, 250, 570);
  }

  lv_obj_t *back = panel(scr, 250, 610, 240, 64, 0x0C141B, C_PANEL_BD);
  lv_obj_t *bl = lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(bl);
  clkFast(back, onUpdBack, nullptr);

  // VERSIONS / DOWNGRADE - beta channel only, pick an older recent build
  if (wconn && !busy && st != OTA_DONE && strcmp(bluetti_ota_channel(), "beta") == 0) {
    lv_obj_t *vb = panel(scr, 620, 610, 320, 64, 0x0C141B, C_CYAN);
    lv_obj_set_style_border_width(vb, 2, 0);
    lv_obj_t *vl = lbl(vb, "DOWNGRADE", C_CYAN, &lv_font_montserrat_28, 0, 0);
    lv_obj_center(vl);
    clk(vb, onOpenVersions, LV_EVENT_CLICKED, nullptr);
  }
  // the C6 radio chip's own firmware (Wi-Fi + Bluetooth)
  if (!busy && st != OTA_DONE) {
    lv_obj_t *cb6 = panel(scr, 960, 610, 280, 64, 0x0C141B, C_CYAN);
    lv_obj_set_style_border_width(cb6, 2, 0);
    lv_obj_center(lbl(cb6, "C6 RADIO", C_CYAN, &lv_font_montserrat_28, 0, 0));
    clk(cb6, onC6FwOpen, LV_EVENT_CLICKED, nullptr);
  }
  g_otaLastState = st;  // the tick redraws when this next changes
  g_otaLastProg = bluetti_ota_progress();
}

// ---- C6 RADIO: the Wi-Fi / Bluetooth chip's firmware, written over SDIO ----
static int g_c6Ask = 0;  // 1: confirm writing the latest (8), 2: the standard (3), 3: the 5-unit build
static void showC6Fw();
static unsigned c6FwSig() {
  return (unsigned)bluetti_c6_state() * 101 + (bluetti_wifi_state() == BW_CONNECTED ? 70001 : 0) +
         (unsigned)strlen(bluetti_c6_version()) * 7 + (unsigned)strlen(bluetti_c6_latest()) * 13;
}
static unsigned g_c6FwSig;
static lv_obj_t *g_c6Bar, *g_c6Pct;
static void c6FwProgress() {
  int p = bluetti_c6_progress();
  if (g_c6Bar) lv_obj_set_width(g_c6Bar, p < 1 ? 4 : 960 * p / 100);
  if (g_c6Pct) lv_label_set_text_fmt(g_c6Pct, "%d%%", p);
}
static void c6FwTick() {
  if (c6FwSig() != g_c6FwSig) showC6Fw();
  else c6FwProgress();
}
static void onC6FwOpen(lv_event_t *) {
  g_c6Ask = 0;
  if (!bluetti_c6_version()[0]) bluetti_c6_probe();  // Bluetooth may not have started
  if (!bluetti_c6_busy() && bluetti_wifi_state() == BW_CONNECTED) bluetti_c6_check();
  showC6Fw();
}
static void onC6FwCheck(lv_event_t *) { bluetti_c6_check(); showC6Fw(); }
static void onC6FwAsk(lv_event_t *) { g_c6Ask = 1; showC6Fw(); }
static void onC6FwAskStd(lv_event_t *) { g_c6Ask = 2; showC6Fw(); }
static void onC6FwAskMid(lv_event_t *) { g_c6Ask = 3; showC6Fw(); }
static void onC6FwAskTest8(lv_event_t *) { g_c6Ask = 4; showC6Fw(); }
static void onC6BusAsk(lv_event_t *) { g_c6Ask = 5; showC6Fw(); }
static void onC6FwNo(lv_event_t *) { g_c6Ask = 0; showC6Fw(); }
static void onC6FwYes(lv_event_t *) {
  int which = g_c6Ask;
  g_c6Ask = 0;
  if (which == 2) bluetti_c6_install_std();
  else if (which == 3) bluetti_c6_install_mid();
  else if (which == 4) bluetti_c6_install_test8();
  else if (which == 5) { bluetti_c6_bus_set(bluetti_c6_bus() == 40 ? 20 : 40); return; }
  else bluetti_c6_install();
  showC6Fw();
}
static void onC6FwBack(lv_event_t *) { g_c6Ask = 0; showUpdate(); }
static void showC6Fw() {
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_screenTick = c6FwTick;
  g_c6FwSig = c6FwSig();
  g_c6Bar = g_c6Pct = nullptr;
  const c6fw_state_t st = bluetti_c6_state();
  const bool busy = bluetti_c6_busy(), wconn = bluetti_wifi_state() == BW_CONNECTED;
  const char *cur = bluetti_c6_version(), *latest = bluetti_c6_latest();
  statusBar(scr);
  if (!busy) sidebar(scr, true);  // stay here while writing
  lbl(scr, "C6 RADIO", C_CYAN, &lv_font_montserrat_48, 250, 56);

  char t[120];
  snprintf(t, sizeof(t), "Now: %s   Bluetooth links: %d", cur[0] ? (strcmp(cur, "old") == 0 ? "factory" : cur) : "...",
           bluetti_c6_links());
  lbl(scr, t, C_LIGHT, &lv_font_montserrat_28, 250, 140);
  if (latest[0]) {
    snprintf(t, sizeof(t), "GitHub: %s", latest);
    lbl(scr, t, C_LIGHT, &lv_font_montserrat_28, 860, 140);
  }

  uint32_t lc = C_SKY;
  const bool same = latest[0] && strcmp(cur, latest) == 0;
  switch (st) {
    case C6FW_CHECKING: snprintf(t, sizeof(t), "Checking GitHub..."); break;
    case C6FW_DOWNLOAD: snprintf(t, sizeof(t), "1/2  Downloading..."); break;
    case C6FW_WRITE: snprintf(t, sizeof(t), "2/2  Writing to the C6...  (do not power off)"); break;
    case C6FW_RESTART: snprintf(t, sizeof(t), "Done. Restarting the Tab5..."); lc = C_GREEN; break;
    case C6FW_ERROR: snprintf(t, sizeof(t), "Error: %s", bluetti_c6_error()); lc = C_AMBER; break;
    default:
      if (!wconn) { snprintf(t, sizeof(t), "Wi-Fi not connected (SETTINGS -> WI-FI)"); lc = C_AMBER; }
      else if (!latest[0]) snprintf(t, sizeof(t), "Press CHECK.");
      else if (same) { snprintf(t, sizeof(t), "Up to date."); lc = C_GREEN; }
      else { snprintf(t, sizeof(t), "Ready to write %s.", latest); lc = C_GREEN; }
      break;
  }
  lbl(scr, t, lc, &lv_font_montserrat_28, 250, 205);

  if (busy) {
    lv_obj_t *track = panel(scr, 250, 265, 960, 40, C_TILE, C_TILE_BD);
    if (st == C6FW_DOWNLOAD || st == C6FW_WRITE) {
      g_c6Bar = panel(track, 0, 0, 4, 40, C_GREEN, C_GREEN);
      lv_obj_set_style_radius(g_c6Bar, 8, 0);
      g_c6Pct = lbl(scr, "0%", C_LIGHT, &lv_font_montserrat_28, 250, 320);
      c6FwProgress();
    }
    lbl(scr, "Units disconnect now. The Tab5 restarts by itself when it is done.", C_DIM, &lv_font_montserrat_28, 250, 400);
    return;
  }

  auto button = [&](int x, int w, const char *text, uint32_t c, lv_event_cb_t cb) {
    lv_obj_t *b = panel(scr, x, 300, w, 90, 0x0C141B, cb ? c : C_GRAY);
    lv_obj_set_style_border_width(b, 2, 0);
    lv_obj_center(lbl(b, text, cb ? c : C_DIM, &lv_font_montserrat_28, 0, 0));
    if (cb) clk(b, cb, LV_EVENT_CLICKED, nullptr);
  };
  if (g_c6Ask) {
    lbl(scr, g_c6Ask == 2   ? "Write the standard C6 firmware (3 units)? Units 4-8 on the Tab5 stop connecting."
             : g_c6Ask == 3 ? "Write the 5-unit C6 firmware (faster Wi-Fi)? Units 6-8 on the Tab5 stop connecting."
             : g_c6Ask == 5 ? (bluetti_c6_bus() == 40 ? "Bus to the C6 back to 20 MHz? The Tab5 restarts."
                                                      : "Try the bus to the C6 at 40 MHz? The Tab5 restarts, and goes back to 20 by itself if it fails.")
             : g_c6Ask == 4 ? "Write the 8-unit TEST C6 firmware (2.13.84)? If it misbehaves, write 2.13.50 again."
                            : "Write the C6 firmware? Keep a USB downloader at hand the first time.",
        C_AMBER, &lv_font_montserrat_28, 250, 250);
    button(250, 360, g_c6Ask == 5 ? "YES, RESTART" : "YES, WRITE", C_AMBER, onC6FwYes);
    button(640, 300, "CANCEL", C_SKY, onC6FwNo);
  } else if (st != C6FW_CHECKING) {
    button(250, 300, "CHECK", C_CYAN, wconn ? onC6FwCheck : nullptr);
    if (latest[0]) {
      snprintf(t, sizeof(t), same ? "WRITE AGAIN" : "WRITE %s", latest);
      button(580, 380, t, C_GREEN, wconn ? onC6FwAsk : nullptr);
    }
    // the way back: the standard 3-unit build. (The 8-unit build is withdrawn:
    // it left the C6 too little RAM for Wi-Fi; GitHub's latest is the 5-unit one.)
    button(980, 260, "STANDARD (3)", C_SKY, wconn ? onC6FwAskStd : nullptr);
    (void)onC6FwAskMid;
    if (strcmp(bluetti_ota_channel(), "beta") == 0) {  // beta only: the 8-unit test build
      lv_obj_t *tb = panel(scr, 580, 610, 380, 64, 0x0C141B, wconn ? C_AMBER : C_GRAY);
      lv_obj_set_style_border_width(tb, 2, 0);
      lv_obj_center(lbl(tb, "8 UNITS (TEST)", wconn ? C_AMBER : C_DIM, &lv_font_montserrat_28, 0, 0));
      if (wconn) clk(tb, onC6FwAskTest8, LV_EVENT_CLICKED, nullptr);
      lv_obj_t *bb = panel(scr, 980, 610, 260, 64, 0x0C141B, C_SKY);  // the bus to it, 20 or 40 MHz
      lv_obj_set_style_border_width(bb, 2, 0);
      lv_obj_center(lbl(bb, bluetti_c6_bus() == 40 ? "BUS: 40 MHz" : "BUS: 20 MHz", C_SKY, &lv_font_montserrat_28, 0, 0));
      clk(bb, onC6BusAsk, LV_EVENT_CLICKED, nullptr);
    }
  }
  static const char *const help[] = {
      "The C6 chip carries Wi-Fi and Bluetooth. Standard: 3 units, latest (2.13.50): 5 units.",
      "Registered units and settings stay. Units reconnect after the restart.",
      "If the C6 does not start afterwards, write it again with a USB downloader",
      "(M5Stack ESP32 Downloader), or put the factory firmware back the same way."};
  for (int i = 0; i < 4; i++) lbl(scr, help[i], C_DIM, CELL_FONT, 250, 430 + i * 34);

  lv_obj_t *back = panel(scr, 250, 610, 240, 64, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(back, onC6FwBack, nullptr);
}

// ---- FIRMWARE VERSIONS (beta downgrade picker) ----
static void versionsTick() {  // poll the list fetch + OTA state, redraw on change
  static int lastVs = -99;
  static ota_state_t lastSt = (ota_state_t)-9;
  int vs = bluetti_ota_list_state();
  ota_state_t st = bluetti_ota_state();
  if (vs != lastVs || st != lastSt) { lastVs = vs; lastSt = st; showVersions(); }
}
static void onVerPick(lv_event_t *e) {
  const char *v = (const char *)lv_event_get_user_data(e);
  snprintf(g_verPending, sizeof(g_verPending), "%s", v ? v : "");
  showVersions();
}
static void onVerInstall(lv_event_t *) {
  if (!g_verPending[0]) return;
  char v[24];
  snprintf(v, sizeof(v), "%s", g_verPending);
  g_verPending[0] = 0;
  bluetti_ota_apply_version(v);
  showUpdate();  // FIRMWARE screen shows the download progress + reboot
}
static void onVerCancel(lv_event_t *) { g_verPending[0] = 0; showVersions(); }
static void onVerBack(lv_event_t *)   { g_verPending[0] = 0; showUpdate(); }
static void onVerReload(lv_event_t *) { g_verPending[0] = 0; bluetti_ota_list_fetch(); showVersions(); }
static void onOpenVersions(lv_event_t *) { g_verPending[0] = 0; bluetti_ota_list_fetch(); showVersions(); }

static void showVersions() {
  g_pendingShow = showVersions;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_screenTick = versionsTick;
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "FIRMWARE VERSIONS", C_CYAN, &lv_font_montserrat_48, 250, 56);

  char cv[64];
  snprintf(cv, sizeof(cv), "Current: %s   (beta)", bluetti_ota_version());
  lbl(scr, cv, C_LIGHT, &lv_font_montserrat_28, 250, 136);

  int vs = bluetti_ota_list_state();
  if (vs == -1) {
    lbl(scr, "Loading recent versions...", C_SKY, &lv_font_montserrat_28, 250, 206);
  } else if (vs == -2) {
    lbl(scr, "Could not load the version list.", C_AMBER, &lv_font_montserrat_28, 250, 206);
    lv_obj_t *rb = panel(scr, 250, 266, 260, 72, 0x0C141B, C_CYAN);
    lv_obj_set_style_border_width(rb, 2, 0);
    lv_obj_center(lbl(rb, "RETRY", C_CYAN, &lv_font_montserrat_28, 0, 0));
    clk(rb, onVerReload, LV_EVENT_CLICKED, nullptr);
  } else if (vs == 0) {
    lbl(scr, "No recent versions published yet.", C_DIM, &lv_font_montserrat_28, 250, 206);
  } else {
    lbl(scr, "Tap a version to install it. Older = downgrade.", C_DIM, &lv_font_montserrat_14, 250, 196);
    int y = 230;
    for (int i = 0; i < vs; i++) {
      const char *v = bluetti_ota_list_item(i);
      bool cur = strcmp(v, bluetti_ota_version()) == 0;
      lv_obj_t *row = panel(scr, 250, y, 760, 72, cur ? 0x06261B : 0x0C141B, cur ? C_GREEN : C_PANEL_BD);
      lv_obj_set_style_border_width(row, 2, 0);
      char rl[48];
      if (cur)          snprintf(rl, sizeof(rl), "%s   (now)", v);
      else if (i == 0)  snprintf(rl, sizeof(rl), "%s   (latest)", v);
      else              snprintf(rl, sizeof(rl), "%s", v);
      lbl(row, rl, cur ? C_GREEN : C_LIGHT, &lv_font_montserrat_28, 24, 20);
      if (!cur) clk(row, onVerPick, LV_EVENT_CLICKED, (void *)v);
      y += 82;
    }
  }

  if (g_verPending[0]) {  // confirm bar after a pick
    char q[80];
    snprintf(q, sizeof(q), "Install %s ?", g_verPending);
    lbl(scr, q, C_AMBER, &lv_font_montserrat_28, 250, 516);
    lv_obj_t *ib = panel(scr, 250, 556, 300, 80, 0x06261B, C_GREEN);
    lv_obj_set_style_border_width(ib, 2, 0);
    lv_obj_center(lbl(ib, "INSTALL", C_GREEN, &lv_font_montserrat_28, 0, 0));
    clk(ib, onVerInstall, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *xb = panel(scr, 580, 556, 240, 80, 0x0C141B, C_PANEL_BD);
    lv_obj_set_style_border_width(xb, 2, 0);
    lv_obj_center(lbl(xb, "CANCEL", C_SKY, &lv_font_montserrat_28, 0, 0));
    clk(xb, onVerCancel, LV_EVENT_CLICKED, nullptr);
  }

  lv_obj_t *back = panel(scr, 250, 658, 240, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(back, onVerBack, nullptr);
}
// Tap the SETTINGS title 3x (within 1.5s) to reveal the support-chat QR.
static uint32_t g_setTapT = 0;
static int g_setTaps = 0;
static void onSettingsTap3(lv_event_t *) {
  uint32_t now = lv_tick_get();
  if (now - g_setTapT > 1500) g_setTaps = 0;
  g_setTapT = now;
  if (++g_setTaps >= 3) { g_setTaps = 0; showSupport(); }
}
// Tab5 charge switch. IO expander PI4IOE5V6408 (0x44):
//   P7 CHG_EN      active-high: 1 = charger on
//   P5 N_CHG_QC_EN active-low:  0 = 1000mA. 1 is documented as 500mA, but on
//                  hardware the battery current read 0mA, so it is not offered.
// ON  = 1000mA. P5 is set first and CHG_EN raised 50ms later, the order M5Stack's
//       own firmware uses.
// OFF = CHG_EN low: the charger itself is stopped.
// No battery = CHG_EN low too: into an empty bay the charger pulses up to 8.4V.
static void qc_apply() {
  auto &t = espp::M5StackTab5::get();
  t.set_charging_enabled(false);
  if (!g_qcEnable || !g_battPresent) return;
  qc_on();
}
static void qc_on() {
  auto &t = espp::M5StackTab5::get();
  t.set_io_expander_output(0x44, 5, false);  // low = 1000mA
  vTaskDelay(pdMS_TO_TICKS(50));
  t.set_charging_enabled(true);
}
static void onQuickCharge(lv_event_t *) {
  g_qcEnable = !g_qcEnable;
  g_packWake = 0;
  g_packTry = true;  // on again: look for an empty pack too
  qc_apply();
  ui_settings_save();
  showSettings();  // redraw to refresh the toggle label / colour
}
// Settings: one scrolling list of rows, like a phone's settings app. Each row
// says what it is and what it is set to now; ">" rows open their own screen.
static int g_setScrollY = 0;  // kept while the list is rebuilt after a change
static lv_obj_t *g_setList = nullptr;
static void onSetScroll(lv_event_t *e) {  // not from the list that is just being taken away
  if (lv_event_get_target(e) == g_setList) g_setScrollY = lv_obj_get_scroll_y(g_setList);
}
static void setSection(lv_obj_t *list, int &y, const char *t) {
  lbl(list, t, C_CYAN, &lv_font_montserrat_28, 8, y + 18);
  y += 66;
}
// a row: title, the current value under it, ">" when it opens a screen
static lv_obj_t *setRow(lv_obj_t *list, int &y, const char *title, const char *sub, uint32_t col, bool more,
                        lv_event_cb_t cb, lv_event_code_t code = LV_EVENT_CLICKED, void *data = nullptr) {
  lv_obj_t *p = panel(list, 0, y, 990, 92, 0x0C141B, C_GRAY);
  lbl(p, title, col, &lv_font_montserrat_28, 24, 12);
  if (sub && sub[0]) lbl(p, sub, HC3(0x9DB6C3, 0, 0xC4DBE6), &lv_font_montserrat_20, 24, 54);
  if (more) {
    lv_obj_t *m = lbl(p, ">", C_SKY, &lv_font_montserrat_28, 0, 0);
    lv_obj_align(m, LV_ALIGN_RIGHT_MID, -24, 0);
  }
  if (cb) clk(p, cb, code, data);
  y += 102;
  return p;
}
// the same row with a value on its right (a file name, an address)
static lv_obj_t *setRowR(lv_obj_t *list, int &y, const char *title, const char *sub, const char *right, uint32_t col,
                         lv_event_cb_t cb, lv_event_code_t code = LV_EVENT_CLICKED, void *data = nullptr) {
  lv_obj_t *p = setRow(list, y, title, sub, col, false, cb, code, data);
  lv_obj_t *r = lbl(p, right, C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_align(r, LV_ALIGN_RIGHT_MID, -24, 0);
  return p;
}
static lv_obj_t *setSlider(lv_obj_t *list, int &y, const char *title, int lo, int val, uint32_t col, lv_obj_t **valLbl,
                           lv_event_cb_t onChange, lv_event_cb_t onRelease) {
  lv_obj_t *p = panel(list, 0, y, 990, 112, 0x0C141B, C_GRAY);
  lbl(p, title, C_LIGHT, &lv_font_montserrat_28, 24, 12);
  char v[8];
  snprintf(v, sizeof(v), "%d%%", val);
  *valLbl = lbl(p, v, C_LIGHT, &lv_font_montserrat_28, 0, 12);
  lv_obj_align(*valLbl, LV_ALIGN_TOP_RIGHT, -24, 12);
  lv_obj_t *sl = lv_slider_create(p);
  lv_obj_set_pos(sl, 30, 64);
  lv_obj_set_size(sl, 920, 26);
  lv_slider_set_range(sl, lo, 100);
  lv_slider_set_value(sl, val, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(sl, TC(C_TILE), LV_PART_MAIN);
  lv_obj_set_style_bg_color(sl, TC(col), LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(sl, TC(col), LV_PART_KNOB);
  lv_obj_add_event_cb(sl, onChange, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_add_event_cb(sl, onRelease, LV_EVENT_RELEASED, nullptr);
  lv_obj_remove_flag(sl, LV_OBJ_FLAG_SCROLL_CHAIN);  // dragging the knob does not scroll the list
  y += 122;
  return sl;
}
static void onSleepNext(lv_event_t *) {
  static const int mins[6] = {0, 1, 3, 5, 10, 30};
  int k = 0;
  while (k < 6 && mins[k] != g_sleepMin) k++;
  g_sleepMin = mins[(k + 1) % 6];
  g_slept = false;
  ui_settings_save();
  showSettings();
}
static void onLangToggle(lv_event_t *) {
  g_lang = !g_lang;
  ui_settings_save();
  showSettings();
}

// SETTINGS is a short list of topics; each opens the list of its own rows. All of
// it is one screen with a page number, so a row that calls showSettings() after a
// change, or a sub-screen's BACK, lands on the list it was opened from.
enum { SP_TOP, SP_SCREEN, SP_NET, SP_UNITS, SP_STORE, SP_POWER, SP_WIFIMODE, SP_WIFI, SP_DONGLE, SP_HANDS, SP_N };
static const char *const SP_NAME[SP_N] = {"SETTINGS", "SCREEN & SOUND", "NETWORK", "BLUETTI", "CLOCK & STORAGE", "POWER & SUPPORT", "WI-FI CHOICE", "WI-FI & HOTSPOT", "USE OF THE DONGLE", "HANDS-FREE & SIRI"};
static int g_setPageY[SP_N] = {0};
static void setGo(int page) {
  g_setPageY[g_setPage] = g_setScrollY;
  g_setPage = page;
  g_setList = nullptr;
  g_setScrollY = page == SP_TOP ? g_setPageY[page] : 0;  // the other lists open at their top
  showSettings();
}
static void setHome() { setGo(SP_TOP); }
static void onSetPage(lv_event_t *e) { setGo((int)(intptr_t)lv_event_get_user_data(e)); }
static const char *const WIFI_MODES[6] = {"home only", "phone only", "home first", "phone first", "hotspot mode", "multihoming"};
// what the USB Bluetooth dongle is for: bit 0 the iPhone's net, bit 1 BLUETTI units
static const char *const DONGLE_USE[4] = {"not used", "net only", "BLUETTI only", "both"};
static int dongleUse() { return (bluetti_dongle_is_on() ? 1 : 0) | (bluetti_dongle_le_is_on() ? 2 : 0); }
static int setSig() {  // what the rows of the open page show and can change by itself
  dongle_info_t d;
  bluetti_dongle_info(&d);
  int t = 0, a = -1;
  const bool temp = bluetti_weather_temp(&t, &a);
  return shareSig() | (bluetti_wifi_state() == BW_CONNECTED ? 1 << 12 : 0) | (d.pan == 4 ? 1 << 13 : 0) | (d.leUp ? 1 << 14 : 0) | (d.leLinks & 15) << 15 |
         (temp ? 1 << 19 : 0) | (g_fwNew ? 1 << 20 : 0) | (bluetti_wifi_real() ? 1 << 21 : 0) | (bluetti_wifi_slot() == 1 ? 1 << 22 : 0) | ((int)d.state & 7) << 23 | (bluetti_dongle_siri_shown() & 7) << 26;
}
static void showSettings() {
  g_pendingShow = showSettings;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  const int page = g_setPage;
  g_settingsActive = page == SP_TOP;  // a second SETUP press now opens FIRMWARE
  statusBar(scr);
  sidebar(scr, true);
  lv_obj_t *stitle = lbl(scr, SP_NAME[page], C_CYAN, &lv_font_montserrat_48, 250, 56);
  clk(stitle, onSettingsTap3, LV_EVENT_SHORT_CLICKED, nullptr);  // 3 taps -> support chat QR
  if (g_setMsg[0]) {
    lv_obj_t *m = lbl(scr, g_setMsg, C_LIGHT, &lv_font_montserrat_20, 0, 0);
    lv_obj_align(m, LV_ALIGN_TOP_RIGHT, page == SP_TOP ? -30 : -290, 74);
  }

  if (page != SP_TOP) {
    lv_obj_t *back = panel(scr, 1010, 56, 240, 60, 0x0C141B, C_PANEL_BD);
    lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
    clkFast(back, [](lv_event_t *) { setGo(g_setPage == SP_WIFIMODE || g_setPage == SP_HANDS ? SP_WIFI : g_setPage == SP_WIFI || g_setPage == SP_DONGLE ? SP_NET : SP_TOP); }, nullptr);
  }
  static int s_sig;
  s_sig = setSig();
  g_screenTick = []() {  // a link came or went, the temperature arrived, ...
    static uint32_t last = 0;
    if (lv_tick_get() - last < 2000) return;
    last = lv_tick_get();
    if (g_setPage != SP_SCREEN && setSig() != s_sig && !uiBusy()) showSettings();
  };
  lv_obj_t *list = lv_obj_create(scr);
  g_setList = list;
  lv_obj_set_pos(list, 250, 128);
  lv_obj_set_size(list, 1010, 592);
  // no snapping: it let the list run on until its LAST row was at the top, the first ones out of sight
  lv_obj_set_style_bg_opa(list, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(list, 0, 0);
  lv_obj_set_style_pad_all(list, 0, 0);
  lv_obj_set_style_pad_bottom(list, 24, 0);
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_ACTIVE);
  lv_obj_add_event_cb(list, onSetScroll, LV_EVENT_SCROLL_END, nullptr);
  int y = 0;
  char sub[64];

  const bool wconn = bluetti_wifi_state() == BW_CONNECTED;
  if (page == SP_TOP) {
    auto topic = [&](int p, const char *what, const char *now, uint32_t col) {
      lv_obj_t *r = setRow(list, y, SP_NAME[p], what, col, true, onSetPage, LV_EVENT_CLICKED, (void *)(intptr_t)p);
      if (now[0]) lv_obj_align(lbl(r, now, C_SKY, &lv_font_montserrat_28, 0, 0), LV_ALIGN_RIGHT_MID, -70, 0);
    };
    topic(SP_NET, bluetti_dongle_hfree() ? "Wi-Fi, waking the iPhone's hotspot, Siri" : "Wi-Fi, BT hotspot, sharing the net, Siri", wconn ? bluetti_wifi_ip() : "Not connected", wconn ? C_GREEN : C_AMBER);
    topic(SP_SCREEN, "brightness, volume, colours, when it goes dark", "", C_LIGHT);
    topic(SP_UNITS, "password, link over USB, CoreS3 sub unit", "", C_LIGHT);
    topic(SP_STORE, "clock, outside temperature, SD card, backup", "", C_LIGHT);
    topic(SP_POWER, "charging the Tab5, power save, nickname, logs", "", C_LIGHT);
    if (g_fwNew) snprintf(sub, sizeof(sub), "new version available");
    else snprintf(sub, sizeof(sub), "now %s", bluetti_ota_version());
    setRow(list, y, "FIRMWARE UPDATE", sub, g_fwNew ? C_AMBER : C_LIGHT, true, [](lv_event_t *) { showUpdate(); });
    setRow(list, y, "LANGUAGE / \xE8\xA8\x80\xE8\xAA\x9E", g_lang ? "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E  -  tap: English" : "English  -  tap: \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E",
           C_LIGHT, false, onLangToggle);
  } else if (page == SP_SCREEN) {
    g_briSlider = setSlider(list, y, g_alsEnable && g_alsBriTh > 0 ? "SCREEN BRIGHTNESS IN A BRIGHT PLACE" : "SCREEN BRIGHTNESS", BRI_MIN, g_brightness, C_CYAN, &g_briVal, onBriSlider, onBriReleased);
    g_volSlider = setSlider(list, y, "BEEP VOLUME", 0, g_volume, C_GREEN, &g_volVal, onVolSlider, onVolReleased);
    if (g_sleepMin) snprintf(sub, sizeof(sub), "%d min  -  tap to change", g_sleepMin);
    else snprintf(sub, sizeof(sub), "never  -  tap to change");
    setRow(list, y, "SCREEN SLEEP", sub, C_LIGHT, false, onSleepNext);
    setRow(list, y, "TOUCH SENSITIVITY",
           g_touchHold == 1 ? "lower  -  tap: lowest" : g_touchHold == 2 ? "lowest  -  tap: normal" : "normal  -  tap: lower", C_LIGHT,
           false, [](lv_event_t *) {
      g_touchHold = (g_touchHold + 1) % 3;  // normal -> lower -> lowest
      ui_settings_save();
      showSettings();
    });
    if (!ALS_FEATURE) {  // with the light sensor, the dark level lives on the LIGHT SWITCH screen
      if (g_dimEnable) snprintf(sub, sizeof(sub), "on  %d:00 - %d:00", g_dimStart, g_dimEnd);
      else snprintf(sub, sizeof(sub), "off");
      setRow(list, y, "AUTO DIM  (NIGHT)", sub, C_LIGHT, true, [](lv_event_t *) { showDim(); });
    }
    setRow(list, y, "SCREEN COLOURS",
           g_hiConUser == 1 ? "bright text  -  tap: light" : g_hiConUser == 2 ? "light  -  tap: standard" : "standard  -  tap: bright text", C_LIGHT,
           false, [](lv_event_t *) {
      g_hiCon = g_hiConUser = g_hiConUser == 0 ? 1 : g_hiConUser == 1 ? 2 : 0;  // standard -> bright text -> light
      ui_settings_save();
      showSettings();
    });
    if (ALS_FEATURE) {
      char als[64];
      if (g_alsCrashed) snprintf(als, sizeof(als), "camera stopped this boot (froze)");
      else if (g_alsErr) snprintf(als, sizeof(als), "camera not available");
      else snprintf(als, sizeof(als), "colour %d / normal from %d  -  now %d", g_alsTh, g_alsBriTh, (int)g_alsLuma);
      setRow(list, y, "LIGHT SWITCH", als, C_LIGHT, true, [](lv_event_t *) { showAlsTh(); });
    }
  } else if (page == SP_NET) {
    auto row = [&](const char *title, const char *what, const char *now, uint32_t col, lv_event_cb_t cb, int data = 0) {
      lv_obj_t *r = setRow(list, y, title, what, col, true, cb, LV_EVENT_CLICKED, (void *)(intptr_t)data);
      lv_obj_align(lbl(r, now, C_SKY, &lv_font_montserrat_28, 0, 0), LV_ALIGN_RIGHT_MID, -70, 0);
    };
    row("WI-FI & HOTSPOT", bluetti_dongle_hfree() ? "home, iPhone, waking its hotspot, which one to use" : "home, phone, BT hotspot, which one to use, sharing", wconn ? bluetti_wifi_ip() : "Not connected", wconn ? C_GREEN : C_LIGHT, onSetPage, SP_WIFI);
    bluetti_dongle_start();  // looks what is plugged into USB-A
    dongle_info_t dg;
    bluetti_dongle_info(&dg);
    // Hands-free: the dongle only calls Siri. What is for its net, the cable and the jack is not shown,
    // but the jack's switch while it is off, or nobody could switch it on again.
    const bool lean = bluetti_dongle_hfree();
    if (lean && dg.state != DG_PHONE) {}
    else if (dg.state == DG_READY) row("USE OF THE DONGLE", "for the net, for BLUETTI units, or both", DONGLE_USE[dongleUse()], C_LIGHT, onSetPage, SP_DONGLE);
    else if (dg.state == DG_PHONE) row("USB HOTSPOT", "the iPhone's net over the cable on USB-A", dg.phone == PH_UP ? "linked" : "...", dg.phone == PH_UP ? C_GREEN : C_LIGHT, [](lv_event_t *) { showDongle(); });
    else {
      lv_obj_t *r = setRow(list, y, "USE OF THE DONGLE", "plug the Bluetooth dongle into USB-A to use this", C_GRAYTX, false, nullptr);
      lv_obj_align(lbl(r, dg.state == DG_ASKING ? "checking..." : "no dongle", C_GRAYTX, &lv_font_montserrat_28, 0, 0), LV_ALIGN_RIGHT_MID, -24, 0);
    }
    lv_obj_t *u = nullptr;
    if (!lean || !g_usbA) {
    u = setRow(list, y, "USB-A 5V", "power for the iPhone, the dongle or a CoreS3 there. On again after a restart", g_usbA ? C_LIGHT : C_AMBER, false, [](lv_event_t *) {
      if (usbABusy()) { bluetti_sound_error(); return; }
      if (g_usbA) { g_usbBack = 0; usbA(false, "by hand"); }
      else { g_usbKeep = true; usbA(true, "by hand"); }
      showSettings();
    });
    lv_obj_align(lbl(u, g_usbA ? "ON" : g_usbLow ? "OFF (battery low)" : "OFF", g_usbA ? C_SKY : C_AMBER, &lv_font_montserrat_28, 0, 0), LV_ALIGN_RIGHT_MID, -24, 0);
    }
    if (!lean) {
    u = setRow(list, y, "PLUG IN AGAIN", "USB-A without power for 2 seconds: the same as pulling the cable", C_LIGHT, false, [](lv_event_t *) { usbAAgain(); });
    u = setRow(list, y, "USB-A OFF BELOW 20%", "when the Tab5 runs on its battery. On again as soon as it is charged", C_LIGHT, false, [](lv_event_t *) { usbSaveSet(!g_usbSave); showSettings(); });
    lv_obj_align(lbl(u, g_usbSave ? "ON" : "OFF", C_SKY, &lv_font_montserrat_28, 0, 0), LV_ALIGN_RIGHT_MID, -24, 0);
    }
    if (!lean && dg.state == DG_READY) row("BT SPEED", "tries ways to make the BT hotspot faster, keeps the best", "", C_LIGHT, [](lv_event_t *) { showBtTest(); });
    row("SPEED TEST", "how fast the net is, and where it gets slow", "", C_LIGHT, [](lv_event_t *) { showSpeed(); });
    {
      const int no = bluetti_tab_no_saved();
      const bool other = no != bluetti_tab_no();
      u = setRow(list, y, "NUMBER OF THIS TAB5", other ? "it becomes valid with RESTART NOW below" : "with two or more Tab5s in one place: a different number on each", C_LIGHT, false, [](lv_event_t *) {
        bluetti_tab_no_set(bluetti_tab_no_saved() % 4 + 1);
        showSettings();
      });
      static const char *const H[4] = {"1   bluetti.local", "2   bluetti-2.local", "3   bluetti-3.local", "4   bluetti-4.local"};
      lv_obj_align(lbl(u, H[no - 1], other ? C_AMBER : C_SKY, &lv_font_montserrat_28, 0, 0), LV_ALIGN_RIGHT_MID, -24, 0);
      if (other) setRow(list, y, "RESTART NOW", "for the new number", C_AMBER, false, [](lv_event_t *) {
        bluetti_ble_prepare_reboot();
        bluetti_dongle_bye();
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_restart();
      });
    }
    row("LINK TAB5s / STICKS3", "other Tab5s and the StickS3 light, without any Wi-Fi", "", C_LIGHT, [](lv_event_t *) { showDpc(); });
    row("VOICE COMMAND", "speak to this Tab5: units, light, hotspot", "", C_LIGHT, [](lv_event_t *) { showMicSetup(); });
    row("WEB", "operate it from the phone's browser", "", C_LIGHT, [](lv_event_t *) { showWeb(); });
  } else if (page == SP_WIFI) {
    for (int k = 0; k < 2; k++) {
      const char *name = bluetti_wifi_saved(k);
      const bool in = name[0] && bluetti_wifi_real() && bluetti_wifi_slot() == k;
      lv_obj_t *p = setRow(list, y, k ? "PHONE WI-FI" : "HOME WI-FI", k ? "the phone's hotspot: choose it and enter its password" : "the router at home: choose it and enter its password",
                           in ? C_GREEN : C_LIGHT, true, [](lv_event_t *e) {
        g_wifiSlot = (int)(intptr_t)lv_event_get_user_data(e);
        snprintf(g_wifiSel, sizeof(g_wifiSel), "%s", bluetti_wifi_saved(g_wifiSlot));  // the kept one is chosen: CONNECT is enough
        g_wifiPw[0] = 0;
        if (!bluetti_wifi_scanning()) bluetti_wifi_scan_start();  // the list fills by itself: no need to press SCAN first
        g_wifiShownCount = -1;
        showWifi();
      }, LV_EVENT_CLICKED, (void *)(intptr_t)k);
      lv_obj_t *n = lbl(p, name[0] ? name : "not set", name[0] ? C_SKY : C_AMBER, &lv_font_montserrat_28, 0, 0);
      lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
      lv_obj_set_size(n, 330, 36);
      lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_RIGHT, 0);
      lv_obj_align(n, LV_ALIGN_RIGHT_MID, -70, 0);
    }
    bluetti_dongle_start();  // looks what is plugged into USB-A
    dongle_info_t dg;
    bluetti_dongle_info(&dg);
    const bool cable = dg.state == DG_PHONE;
    const bool ok = dg.state == DG_READY || cable;  // no dongle: shown, but it cannot be opened
    lv_obj_t *p = nullptr;
    if (cable || !bluetti_dongle_hfree()) {
      p = setRow(list, y, cable ? "USB HOTSPOT" : "BT HOTSPOT", cable ? "the iPhone's net over the cable on USB-A" : ok ? "the iPhone's net over Bluetooth" : "plug the Bluetooth dongle into USB-A to use this",
                 !ok ? C_GRAYTX : dg.pan == 4 || (cable && dg.phone == PH_UP) ? C_GREEN : C_LIGHT, ok, ok ? (lv_event_cb_t)[](lv_event_t *) { showDongle(); } : nullptr);
      lv_obj_align(lbl(p, dg.state == DG_ASKING ? "checking..." : !ok ? "no dongle" : dg.pan == 4 || (cable && dg.phone == PH_UP) ? "linked" : cable ? "..." : bluetti_dongle_is_on() ? "ON" : "OFF",
                       ok ? C_SKY : C_GRAYTX, &lv_font_montserrat_28, 0, 0), LV_ALIGN_RIGHT_MID, ok ? -70 : -24, 0);
    }
    if (bluetti_tether_on_hotspot())  // on the phone's Wi-Fi, home saved: without waiting for the search
      setRow(list, y, "TO HOME", "leave the phone's Wi-Fi and join the home one now", C_GREEN, false, [](lv_event_t *) { bluetti_tether_go_home(); showSettings(); });
    if (!bluetti_dongle_hfree() || cable) {
    p = setRow(list, y, "IPHONE: USB OR WI-FI", "with the iPhone on the cable. Tap to change", C_LIGHT, false, [](lv_event_t *) {
      bluetti_dongle_set_phone_order((bluetti_dongle_phone_order() + 2) % 3);
      showSettings();
    });
    lv_obj_align(lbl(p, bluetti_dongle_phone_order() == 1 ? "Wi-Fi first, USB waits" : bluetti_dongle_phone_order() ? "USB first, Wi-Fi waits" : "USB only", C_SKY, &lv_font_montserrat_28, 0, 0), LV_ALIGN_RIGHT_MID, -24, 0);
    }
    p = setRow(list, y, "WI-FI CHOICE", "home or phone: which one to use", C_LIGHT, true, onSetPage, LV_EVENT_CLICKED, (void *)(intptr_t)SP_WIFIMODE);
    lv_obj_align(lbl(p, bluetti_dongle_hfree() && bluetti_wifi_mode() >= 2 ? "automatic" : WIFI_MODES[bluetti_wifi_mode() % 6], C_SKY, &lv_font_montserrat_28, 0, 0), LV_ALIGN_RIGHT_MID, -70, 0);
    const bool hands = bluetti_dongle_hfree();
    p = setRow(list, y, "HANDS-FREE & SIRI", "Siri switches the iPhone's hotspot on and off", hands ? C_GREEN : C_LIGHT, true, onSetPage, LV_EVENT_CLICKED, (void *)(intptr_t)SP_HANDS);
    lv_obj_align(lbl(p, !hands ? bluetti_voice_auto() ? "ON" : "OFF" : dg.state != DG_READY ? "no dongle" : dg.paired && !dg.keyLost ? "ON" : "not paired",
                     hands && (dg.state != DG_READY || !dg.paired || dg.keyLost) ? C_AMBER : C_SKY, &lv_font_montserrat_28, 0, 0), LV_ALIGN_RIGHT_MID, -70, 0);
    const bool on = bluetti_share_running();
    if (on || !bluetti_dongle_hfree()) {
    p = setRow(list, y, "SHARE THE NET", "other devices use the internet through the Tab5", on ? C_GREEN : C_LIGHT, true, [](lv_event_t *) { showShare(); });
    lv_obj_align(lbl(p, on ? "ON" : "OFF", C_SKY, &lv_font_montserrat_28, 0, 0), LV_ALIGN_RIGHT_MID, -70, 0);
    }
  } else if (page == SP_HANDS) {  // the iPhone's hotspot switched on and off by Siri
    bluetti_dongle_start();
    dongle_info_t dg;
    bluetti_dongle_info(&dg);
    lv_obj_t *p = nullptr;
    const bool hands = bluetti_dongle_hfree(), ready = dg.state == DG_READY, have = bluetti_voice_have();
    if (ready || hands) {
      p = setRow(list, y, "DONGLE AS HANDS-FREE", "only wakes the iPhone's hotspot by Siri, no net over Bluetooth", C_LIGHT, false, [](lv_event_t *) {
        bluetti_dongle_set_hfree(!bluetti_dongle_hfree());
        if (bluetti_dongle_hfree() && bluetti_wifi_mode() >= 2) bluetti_wifi_set_mode(5);  // "automatic"
        showSettings();
      });
      lv_obj_align(lbl(p, bluetti_dongle_hfree() ? "ON" : "OFF", bluetti_dongle_hfree() ? C_GREEN : C_SKY, &lv_font_montserrat_28, 0, 0), LV_ALIGN_RIGHT_MID, -24, 0);
    }
    if (hands) {
      const bool paired = dg.paired && !dg.keyLost;
      p = setRow(list, y, "PAIRING", ready ? "once: the iPhone gets to know the Tab5 as hands-free" : "plug the Bluetooth dongle into USB-A to use this", !ready ? C_GRAYTX : paired ? C_LIGHT : C_AMBER, ready,
                 ready ? (lv_event_cb_t)[](lv_event_t *) { showDongle(); } : nullptr);
      lv_obj_align(lbl(p, !ready ? dg.state == DG_ASKING ? "checking..." : "no dongle" : paired ? "paired" : "not paired", ready && paired ? C_SKY : C_AMBER, &lv_font_montserrat_28, 0, 0),
                   LV_ALIGN_RIGHT_MID, ready ? -70 : -24, 0);
    } else {
      p = setRow(list, y, "CALL SIRI", have ? "plays your recording to the iPhone, then looks for its Wi-Fi" : "first put your recording in: bluetti.local/voice", have ? C_LIGHT : C_GRAYTX, false, have ? (lv_event_cb_t)[](lv_event_t *) {
        if (!bluetti_voice_play("button")) bluetti_sound_error();
      } : nullptr);
    }
    if (hands || have || (ready && dg.paired)) {
        p = setRow(list, y, "CALL SIRI BY ITSELF", bluetti_dongle_hfree() ? "when there is no net, day and night, silently" : "when the phone's Wi-Fi is not there: up to 3 times, not at night", C_LIGHT, false, [](lv_event_t *) {
          bluetti_voice_set_auto(!bluetti_voice_auto());
          showSettings();
        });
        lv_obj_align(lbl(p, bluetti_voice_auto() ? "ON" : "OFF", C_SKY, &lv_font_montserrat_28, 0, 0), LV_ALIGN_RIGHT_MID, -24, 0);
    }
    if (hands) {
      p = setRow(list, y, "SHARING OFF AT HOME", "after 1 minute on the home Wi-Fi Siri switches it off, silently", C_LIGHT, false, [](lv_event_t *) {
        bluetti_voice_set_home_off(!bluetti_voice_home_off());
        showSettings();
      });
      lv_obj_align(lbl(p, bluetti_voice_home_off() ? "ON" : "OFF", bluetti_voice_home_off() ? C_GREEN : C_SKY, &lv_font_montserrat_28, 0, 0), LV_ALIGN_RIGHT_MID, -24, 0);
    }
    if (ready && dg.paired) {  // now, by hand
      const int ss = bluetti_dongle_siri_shown();
      p = setRow(list, y, "SHARING ON", "Siri is asked over Bluetooth, now", C_LIGHT, false, [](lv_event_t *) {
        bluetti_dongle_siri();
        showSettings();
      });
      lv_obj_align(lbl(p, ss == 1 || ss == 2 ? "..." : ss == 3 ? "called" : ss == 4 ? bluetti_dongle_siri_elsewhere() ? "car audio has it" : "did not work" : ss == 5 ? "not near" : ss == 6 ? "in a call" : "", ss >= 4 ? C_AMBER : C_SKY, &lv_font_montserrat_28, 0, 0), LV_ALIGN_RIGHT_MID, -24, 0);
      if (hands) setRow(list, y, "SHARING OFF", "Siri is asked over Bluetooth, now", C_LIGHT, false, [](lv_event_t *) {
        bluetti_tether_share_off();
        showSettings();
      });
    }
  } else if (page == SP_DONGLE) {
    static const char *const WHAT[4] = {"", "the iPhone's net over Bluetooth. BLUETTI units stay on the Tab5", "for many BLUETTI units: up to 8 more links. No BT hotspot",
                                        "the iPhone's net and BLUETTI units together"};
    static const uint8_t ORDER[3] = {3, 1, 2};
    const int cur = dongleUse();
    for (int k : ORDER) {
      lv_obj_t *r = setRow(list, y, DONGLE_USE[k], WHAT[k], k == cur ? C_GREEN : C_LIGHT, false, [](lv_event_t *e) {
        const int use = (int)(intptr_t)lv_event_get_user_data(e);
        if (use == dongleUse()) return;
        // units fixed to the dongle would find no way any more: back to AUTO
        if (!(use & 2) && bluetti_relay_is_dongle())
          for (int i = 0; i < BLUETTI_MAX_UNITS; i++)
            if (bluetti_ble_slot_route(i) == BT_ROUTE_CORES3) bluetti_ble_slot_set_route(i, BT_ROUTE_AUTO);
        if (bluetti_dongle_is_on() != ((use & 1) != 0)) bluetti_dongle_set_on(use & 1);
        if (bluetti_dongle_le_is_on() != ((use & 2) != 0)) bluetti_dongle_le_set_on(use & 2);
        showSettings();
      }, LV_EVENT_CLICKED, (void *)(intptr_t)k);
      if (k == cur) lv_obj_align(lbl(r, "in use", C_GREEN, &lv_font_montserrat_28, 0, 0), LV_ALIGN_RIGHT_MID, -24, 0);
    }
  } else if (page == SP_WIFIMODE) {
    static const char *const WHAT[6] = {"always the home Wi-Fi", "always the phone's hotspot",
                                        "home Wi-Fi when it is there, else the phone", "the phone when it is there, else home Wi-Fi",
                                        "",
                                        "Wi-Fi and the iPhone's Bluetooth together  (needs a USB dongle)"};
    static const uint8_t ORDER[5] = {2, 5, 3, 0, 1};  // 4, hotspot mode, is part of 5 now
    // Hands-free: no net over Bluetooth, so "home first", "phone first" and "multihoming" are one and the same
    const bool lean = bluetti_dongle_hfree();
    char now[96];
    const char *m0 = bluetti_wifi_saved(0), *m1 = bluetti_wifi_saved(1);
    snprintf(now, sizeof(now), "home: %s   phone: %s", m0[0] ? m0 : "-", m1[0] ? m1 : "-");
    lbl(list, now, C_DIM, &lv_font_montserrat_20, 8, 6);
    y = 42;
    const int cur = bluetti_wifi_mode() % 6;
    bluetti_dongle_start();
    dongle_info_t dg;
    bluetti_dongle_info(&dg);
    for (int k : ORDER) {
      if (lean) {
        if (k == 2 || k == 3) continue;
        const bool in = k == 5 ? cur >= 2 : k == cur;
        lv_obj_t *r = setRow(list, y, k == 5 ? "automatic" : WIFI_MODES[k], k == 5 ? "home Wi-Fi when it is there, else the iPhone's, woken by Siri" : WHAT[k], in ? C_GREEN : C_LIGHT, false, [](lv_event_t *e) {
          bluetti_wifi_set_mode((int)(intptr_t)lv_event_get_user_data(e));
          showSettings();
        }, LV_EVENT_CLICKED, (void *)(intptr_t)k);
        if (in) lv_obj_align(lbl(r, "in use", C_GREEN, &lv_font_montserrat_28, 0, 0), LV_ALIGN_RIGHT_MID, -24, 0);
        continue;
      }
      if (k == 5 && k != cur && dg.state != DG_READY && dg.state != DG_PHONE) {  // needs the dongle: shown, but not to choose
        lv_obj_t *r = setRow(list, y, WIFI_MODES[k], "plug the Bluetooth dongle into USB-A to use this", C_GRAYTX, false, nullptr);
        lv_obj_align(lbl(r, "no dongle", C_GRAYTX, &lv_font_montserrat_28, 0, 0), LV_ALIGN_RIGHT_MID, -24, 0);
        continue;
      }
      lv_obj_t *r = setRow(list, y, WIFI_MODES[k], k == 5 && dg.state != DG_READY && dg.state != DG_PHONE ? "plug the Bluetooth dongle into USB-A to use this" : WHAT[k], k == cur ? C_GREEN : C_LIGHT, false, [](lv_event_t *e) {
        bluetti_wifi_set_mode((int)(intptr_t)lv_event_get_user_data(e));
        showSettings();
      }, LV_EVENT_CLICKED, (void *)(intptr_t)k);
      if (k == cur && k == 5 && dg.state != DG_READY && dg.state != DG_PHONE) lv_obj_align(lbl(r, "in use, no dongle", C_AMBER, &lv_font_montserrat_28, 0, 0), LV_ALIGN_RIGHT_MID, -24, 0);
      else if (k == cur) lv_obj_align(lbl(r, "in use", C_GREEN, &lv_font_montserrat_28, 0, 0), LV_ALIGN_RIGHT_MID, -24, 0);
    }
  } else if (page == SP_UNITS) {
    setRow(list, y, "UNIT PASSWORD",
           bluetti_ble_common_is_set() ? "One password for all units  -  set" : "One password for all units  -  not set",
           bluetti_ble_common_is_set() ? C_GREEN : C_LIGHT, true,
           [](lv_event_t *) { g_cpwMsg[0] = 0; showCommonPw(); });

    dongle_info_t dg;
    bluetti_dongle_info(&dg);
    char us[64];
    if (dg.leUp) snprintf(us, sizeof(us), "on  -  %d units", dg.leLinks);
    else snprintf(us, sizeof(us), "%s", dg.leOn ? "on" : "off  -  needs a USB Bluetooth dongle (trial)");
    setRow(list, y, "BLUETTI OVER USB", us, dg.leUp ? C_GREEN : C_LIGHT, true, [](lv_event_t *) { showUsbBle(); });
    {
      char rs[64];
      const bool s3 = bluetti_relay_up() && !bluetti_relay_is_dongle();
      if (s3) snprintf(rs, sizeof(rs), "running  -  %d / %d units", bluetti_ble_relay_links(), bluetti_relay_max_links());
      else snprintf(rs, sizeof(rs), "not connected  -  write its program here");
      setRow(list, y, "CORES3 SUB UNIT", rs, s3 ? C_GREEN : C_LIGHT, true, [](lv_event_t *e) {
        if (!bluetti_subfw_busy() && bluetti_subfw_kind() == 4) bluetti_subfw_set_kind(0);
        onSubFwOpen(e);
      });
      setRow(list, y, "STICKS3 LIGHT", "write the external light program to a StickS3", C_LIGHT, true, [](lv_event_t *e) {
        if (!bluetti_subfw_busy()) bluetti_subfw_set_kind(4);
        onSubFwOpen(e);
      });
    }
  } else if (page == SP_STORE) {
    {
      struct tm nt;
      if (nowTm(&nt)) strftime(sub, sizeof(sub), "%Y-%m-%d %H:%M", &nt);
      else snprintf(sub, sizeof(sub), "not set");
      setRow(list, y, "CLOCK", sub, C_LIGHT, true, onClockOpen);
    }
    {
      int wt = 0, wa = -1;
      bool has = bluetti_weather_home(nullptr, nullptr, nullptr, 0);
      if (has && bluetti_weather_temp(&wt, &wa)) snprintf(sub, sizeof(sub), "now %.1f C", wt / 10.0);
      else if (has && bluetti_weather_away()) snprintf(sub, sizeof(sub), "Set - read on the home Wi-Fi only");
      else snprintf(sub, sizeof(sub), "%s", has ? "Set - waiting for the first reading" : "Not set");
      setRow(list, y, "OUTSIDE TEMP", sub, has ? C_GREEN : C_LIGHT, true, [](lv_event_t *) { showZip(); });
    }
    if (g_sdOk) {
      uint32_t mb = 0, fmb = 0;
      espp::M5StackTab5::get().get_sd_card_info(&mb, &fmb);
      snprintf(sub, sizeof(sub), "%u MB free", (unsigned)fmb);
    } else {
      snprintf(sub, sizeof(sub), "not detected");
    }
    setRow(list, y, "SD CARD", sub, g_sdOk ? C_GREEN : C_DIM, g_sdOk, g_sdOk ? (lv_event_cb_t)[](lv_event_t *) { showSdFiles(); } : nullptr);
    setRow(list, y, "BACKUP NOW", "settings and units -> SD card", g_sdOk ? C_LIGHT : C_DIM, false, onBackupNow);
    setRow(list, y, "RESTORE", "hold: back from the SD card, then restart", g_sdOk ? C_AMBER : C_DIM, false,
           onRestoreNow, LV_EVENT_LONG_PRESSED);
  } else {
    setRow(list, y, "TAB5 CHARGING", g_qcEnable ? "on  -  hold to turn off" : "off  -  hold to turn on",
           g_qcEnable ? C_GREEN : C_LIGHT, false, onQuickCharge, LV_EVENT_LONG_PRESSED);
    setRow(list, y, "POWER SAVE",
           bluetti_power_enabled() ? "on  -  full speed while in use  -  tap: off" : "off  -  always full speed  -  tap: on",
           bluetti_power_enabled() ? C_GREEN : C_LIGHT, false, [](lv_event_t *) {
             bluetti_power_set_enabled(!bluetti_power_enabled());
             showSettings();
           });
    {
      char nk[24];
      bluetti_logsend_nick(nk, sizeof(nk));
      setRow(list, y, "NICKNAME", nk[0] ? nk : "not set  -  needed to send logs", nk[0] ? C_LIGHT : C_AMBER, true,
             [](lv_event_t *) { g_nickBuf[0] = 0; g_nickMsg[0] = 0; showNick(false); });
    }
    setRow(list, y, "DIAGNOSTICS", "register survey, frame log  (for development)", C_LIGHT, true,
           [](lv_event_t *) { showDiag(); });
  }

  lv_obj_update_layout(list);
  if (y <= 592) lv_obj_remove_flag(list, LV_OBJ_FLAG_SCROLLABLE);  // all of it is on the screen
  else if (g_setScrollY > 0) lv_obj_scroll_to_y(list, g_setScrollY, LV_ANIM_OFF);
}

// ---- outside temperature: home spot by postal code (SETUP > OUTSIDE TEMP) ----
// 7 digits, no hyphen. The weather task looks the code up (HeartRails Geo) and
// then fetches the temperature (Open-Meteo) every 15 min on this Wi-Fi.
static char g_zipBuf[8] = "";
static char g_zipMsg[64] = "";
static bool g_zipWait = false;
static void zipTick() {
  if (!g_zipWait) return;
  int st = bluetti_weather_lookup_state(nullptr, 0);  // 2: found -> home is saved here (UI task)
  if (st == 1) return;
  g_zipWait = false;
  if (st == 2) {
    snprintf(g_zipMsg, sizeof(g_zipMsg), "Saved - temperature in a moment");
    g_zipBuf[0] = 0;
  } else {
    snprintf(g_zipMsg, sizeof(g_zipMsg), "Not found / no internet");
  }
  showZip();
}
static void onZipDigit(lv_event_t *e) {
  size_t n = strlen(g_zipBuf);
  if (n < 7) { g_zipBuf[n] = (char)('0' + (int)(intptr_t)lv_event_get_user_data(e)); g_zipBuf[n + 1] = 0; }
  g_zipMsg[0] = 0;
  showZip();
}
static void onZipDel(lv_event_t *) {
  size_t n = strlen(g_zipBuf);
  if (n) g_zipBuf[n - 1] = 0;
  showZip();
}
static void onZipSet(lv_event_t *) {
  if (bluetti_wifi_state() != BW_CONNECTED) snprintf(g_zipMsg, sizeof(g_zipMsg), "Connect Wi-Fi first");
  else if (!bluetti_weather_lookup(g_zipBuf)) snprintf(g_zipMsg, sizeof(g_zipMsg), "Enter 7 digits");
  else { snprintf(g_zipMsg, sizeof(g_zipMsg), "Looking up..."); g_zipWait = true; }
  showZip();
}
static void showZip() {
  g_pendingShow = showZip;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_screenTick = zipTick;
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "OUTSIDE TEMP", C_CYAN, &lv_font_montserrat_48, 250, 56);
  lbl(scr, "Weather at home, by postal code", C_DIM, &lv_font_montserrat_28, 250, 112);

  lv_obj_t *disp = panel(scr, 250, 160, 420, 110, C_TILE, C_CYAN);
  lv_obj_set_style_border_width(disp, 2, 0);
  char zv[12];
  size_t n = strlen(g_zipBuf);
  if (n > 3) snprintf(zv, sizeof(zv), "%.3s-%s", g_zipBuf, g_zipBuf + 3);
  else snprintf(zv, sizeof(zv), "%s", n ? g_zipBuf : "-------");
  lv_obj_center(lbl(disp, zv, n ? C_LIGHT : C_GRAY, &lv_font_montserrat_48, 0, 0));

  // what is set now
  int wt = 0, wa = -1;
  char ss[33] = "";
  bool has = bluetti_weather_home(nullptr, nullptr, ss, sizeof(ss));
  char st[64];
  if (!has) snprintf(st, sizeof(st), "Not set");
  else if (bluetti_weather_temp(&wt, &wa)) snprintf(st, sizeof(st), "Now %.1f C  (%d min ago)", wt / 10.0, wa / 60);
  else if (bluetti_weather_away()) snprintf(st, sizeof(st), "Set - read on the home Wi-Fi only");
  else snprintf(st, sizeof(st), "Set - waiting for the first reading");
  lbl(scr, st, has ? (bluetti_weather_away() ? C_AMBER : C_GREEN) : C_DIM, &lv_font_montserrat_28, 250, 290);
  if (g_zipMsg[0]) lbl(scr, g_zipMsg, C_AMBER, &lv_font_montserrat_28, 250, 370);

  static const char *keys[12] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "", "0", "DEL"};
  for (int i = 0; i < 12; i++) {
    if (i == 9) continue;
    int x = 720 + (i % 3) * 160;
    int y = 130 + (i / 3) * 120;
    lv_obj_t *k = panel(scr, x, y, 140, 100, 0x0C141B, C_SKY);
    lv_obj_set_style_border_width(k, 2, 0);
    lv_obj_center(lbl(k, keys[i], C_LIGHT, &lv_font_montserrat_48, 0, 0));
    if (i < 9) clk(k, onZipDigit, LV_EVENT_CLICKED, (void *)(intptr_t)(i + 1));
    else if (i == 10) clk(k, onZipDigit, LV_EVENT_CLICKED, (void *)(intptr_t)0);
    else clkFast(k, onZipDel, nullptr);
  }

  lv_obj_t *dn = panel(scr, 250, 420, 420, 80, 0x0C241B, C_GREEN);
  lv_obj_set_style_border_width(dn, 2, 0);
  lv_obj_center(lbl(dn, "SET", C_GREEN, &lv_font_montserrat_48, 0, 0));
  clk(dn, onZipSet, LV_EVENT_CLICKED, nullptr);

  if (has) {  // hold to remove (no more requests, back to the date)
    lv_obj_t *rm = panel(scr, 250, 520, 200, 80, 0x0C141B, C_AMBER);
    lv_obj_set_style_border_width(rm, 2, 0);
    lv_obj_t *rl = lbl(rm, "REMOVE", C_AMBER, &lv_font_montserrat_28, 0, 0);
    lv_obj_align(rl, LV_ALIGN_TOP_MID, 0, 10);
    lv_obj_t *rh = lbl(rm, "hold", C_DIM, &lv_font_montserrat_14, 0, 0);
    lv_obj_align(rh, LV_ALIGN_BOTTOM_MID, 0, -8);
    clk(rm, [](lv_event_t *) { bluetti_weather_clear(); snprintf(g_zipMsg, sizeof(g_zipMsg), "Removed"); showZip(); },
        LV_EVENT_LONG_PRESSED, nullptr);
  }
  lv_obj_t *bk = panel(scr, 470, 520, 200, 80, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(bk, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clk(bk, [](lv_event_t *) { g_zipMsg[0] = 0; showSettings(); }, LV_EVENT_CLICKED, nullptr);
  lbl(scr, "Map / details: web page /weather", C_DIM, &lv_font_montserrat_14, 250, 620);
}

// ---- auto night-dim sub-screen ----
static void onDimSlider(lv_event_t *) {
  if (!g_dimSlider) return;
  int v = lv_slider_get_value(g_dimSlider);
  g_dimBright = v;
  if (g_dimEnable && g_dimActive) espp::M5StackTab5::get().brightness(briPhys(v));  // live if dim now
  if (g_dimVal) { char t[8]; snprintf(t, sizeof(t), "%d%%", v); lv_label_set_text(g_dimVal, t); }
}
static void onDimReleased(lv_event_t *) { ui_settings_save(); }
static void onDimToggle(lv_event_t *) { g_dimEnable = !g_dimEnable; ui_settings_save(); applyAutoDim(true); showDim(); }
static void onDimStartDelta(lv_event_t *e) {
  g_dimStart = (g_dimStart + (int)(intptr_t)lv_event_get_user_data(e) + 24) % 24;
  ui_settings_save(); applyAutoDim(true); showDim();
}
static void onDimEndDelta(lv_event_t *e) {
  g_dimEnd = (g_dimEnd + (int)(intptr_t)lv_event_get_user_data(e) + 24) % 24;
  ui_settings_save(); applyAutoDim(true); showDim();
}
static void onDimBack(lv_event_t *) { ui_settings_save(); applyAutoDim(true); showSettings(); }

static void hourStepper(lv_obj_t *scr, int x, int y, const char *label, int hour, lv_event_cb_t cb) {
  lbl(scr, label, C_DIM, &lv_font_montserrat_28, x, y);
  lv_obj_t *minus = panel(scr, x, y + 44, 80, 80, 0x0C141B, C_SKY);
  lv_obj_set_style_border_width(minus, 2, 0);
  lv_obj_t *ml = lbl(minus, "-", C_SKY, &lv_font_montserrat_48, 0, 0);
  lv_obj_center(ml);
  clk(minus, cb, LV_EVENT_CLICKED, (void *)(intptr_t)-1);
  char hh[8];
  snprintf(hh, sizeof(hh), "%02d", hour);
  lv_obj_t *hv = lbl(scr, hh, C_LIGHT, &lv_font_montserrat_48, x + 110, y + 54);
  (void)hv;
  lv_obj_t *plus = panel(scr, x + 200, y + 44, 80, 80, 0x0C141B, C_SKY);
  lv_obj_set_style_border_width(plus, 2, 0);
  lv_obj_t *pl = lbl(plus, "+", C_SKY, &lv_font_montserrat_48, 0, 0);
  lv_obj_center(pl);
  clk(plus, cb, LV_EVENT_CLICKED, (void *)(intptr_t)1);
}

// ---- light switch level: the camera reading at which the screen turns dark ----
static lv_obj_t *g_alsNowLbl = nullptr, *g_alsThLbl = nullptr, *g_alsDimLbl = nullptr;
static void alsThTick() {
  static int64_t last = 0;
  int64_t now = esp_timer_get_time();
  if (now - last < 500000LL || !g_alsNowLbl) return;
  last = now;
  char t[48];
  if (g_alsLuma < 0) snprintf(t, sizeof(t), "now: -");
  else snprintf(t, sizeof(t), g_alsDark ? "now: %d  (dark)" : "now: %d  (light)", (int)g_alsLuma);
  setTxt(g_alsNowLbl, t, &lv_font_montserrat_48);
}
// one slider row: title, slider, value on the right
static lv_obj_t *alsSlider(lv_obj_t *scr, int y, const char *title, int lo, int hi, int val, uint32_t col,
                           lv_obj_t **valLbl, const char *fmt0, lv_event_cb_t onChange) {
  lbl(scr, title, C_DIM, &lv_font_montserrat_28, 250, y);
  lv_obj_t *sl = lv_slider_create(scr);
  lv_obj_set_pos(sl, 250, y + 44);
  lv_obj_set_size(sl, 640, 30);
  lv_slider_set_range(sl, lo, hi);
  lv_slider_set_value(sl, val, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(sl, TC(C_TILE), LV_PART_MAIN);
  lv_obj_set_style_bg_color(sl, TC(col), LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(sl, TC(col), LV_PART_KNOB);
  char v[16];
  if (val == 0 && fmt0) snprintf(v, sizeof(v), "%s", fmt0);
  else snprintf(v, sizeof(v), (strcmp(title, "SCREEN LEVEL WHEN DARK") == 0 || strcmp(title, "EXTRA DIM WHEN DARK") == 0) ? "%d%%" : "%d", val);
  *valLbl = lbl(scr, v, C_LIGHT, &lv_font_montserrat_48, 920, y + 22);
  lv_obj_add_event_cb(sl, onChange, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_add_event_cb(sl, [](lv_event_t *) { ui_settings_save(); }, LV_EVENT_RELEASED, nullptr);
  return sl;
}
static lv_obj_t *g_alsBriLbl = nullptr;
static lv_obj_t *g_xdimLbl = nullptr;
static void showAlsTh() {
  g_pendingShow = showAlsTh;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "LIGHT SWITCH", C_CYAN, &lv_font_montserrat_48, 250, 56);
  g_alsNowLbl = lbl(scr, "now: -", C_GREEN, &lv_font_montserrat_48, 700, 56);
  // 1) colour: dark look at this reading or below
  alsSlider(scr, 124, "COLOUR: DARK LOOK AT", 0, 150, g_alsTh, C_CYAN, &g_alsThLbl, "off", [](lv_event_t *e) {
    g_alsTh = lv_slider_get_value((lv_obj_t *)lv_event_get_target(e));
    char t[16];
    if (g_alsTh) snprintf(t, sizeof(t), "%d", g_alsTh); else snprintf(t, sizeof(t), "off");
    setTxt(g_alsThLbl, t, &lv_font_montserrat_48);
  });
  // 2) level: the dark level at this reading or below, 100 % from +40
  alsSlider(scr, 228, "LEVEL: NORMAL LEVEL FROM", 0, 250, g_alsBriTh, C_GREEN, &g_alsBriLbl, "off", [](lv_event_t *e) {
    g_alsBriTh = lv_slider_get_value((lv_obj_t *)lv_event_get_target(e));
    char t[16];
    if (g_alsBriTh) snprintf(t, sizeof(t), "%d", g_alsBriTh); else snprintf(t, sizeof(t), "off");
    setTxt(g_alsBriLbl, t, &lv_font_montserrat_48);
  });
  // 3) the dark level itself
  alsSlider(scr, 332, "SCREEN LEVEL WHEN DARK", BRI_MIN, 100, g_dimBright, C_AMBER, &g_alsDimLbl, nullptr, [](lv_event_t *e) {
    g_dimBright = lv_slider_get_value((lv_obj_t *)lv_event_get_target(e));
    char t[16];
    snprintf(t, sizeof(t), "%d%%", g_dimBright);
    setTxt(g_alsDimLbl, t, &lv_font_montserrat_48);
    g_alsBri = -1;  // the next reading goes straight to the new line (see it now)
  });
  // 4) extra dim: black over the screen at the dark end (the backlight has a floor)
  alsSlider(scr, 436, "EXTRA DIM WHEN DARK", 0, 90, g_extraDim, C_AMBER, &g_xdimLbl, "off", [](lv_event_t *e) {
    g_extraDim = lv_slider_get_value((lv_obj_t *)lv_event_get_target(e));
    char t[16];
    if (g_extraDim) snprintf(t, sizeof(t), "%d%%", g_extraDim); else snprintf(t, sizeof(t), "off");
    setTxt(g_xdimLbl, t, &lv_font_montserrat_48);
    dimOverlay(g_extraDim);  // see it now: held while sliding and 5 s after (then the sensor decides)
    g_xdimHold = lv_tick_get() + 5000;
  });
  lbl(scr, "The level follows the room: the dark level at 0, the normal level at the value above and brighter.", C_DIM, &lv_font_montserrat_20, 250, 548);
  lbl(scr, "0 = off.  Cover the camera to see the dark reading.", C_DIM, &lv_font_montserrat_20, 250, 576);
  lv_obj_t *back = panel(scr, 250, 626, 240, 64, 0x0C141B, C_PANEL_BD);
  lv_obj_t *bl = lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(bl);
  clkFast(back, [](lv_event_t *) { g_alsNowLbl = nullptr; showSettings(); }, nullptr);
  // the recommended values: colour 17, normal from 62, dark level 1 %, extra dim 50 %
  lv_obj_t *def = panel(scr, 510, 626, 380, 64, 0x0C141B, C_AMBER);
  lv_obj_center(lbl(def, "DEFAULTS", C_AMBER, &lv_font_montserrat_28, 0, 0));
  clk(def, [](lv_event_t *) {
    g_alsTh = 17;
    g_alsBriTh = 62;
    g_dimBright = 1;
    g_extraDim = 50;
    g_alsBri = -1;  // the next reading goes straight to the new line
    ui_settings_save();
    bluetti_sound_tap();
    showAlsTh();
  }, LV_EVENT_CLICKED, nullptr);
  g_screenTick = alsThTick;
  alsThTick();
}

static void showDim() {
  g_pendingShow = showDim;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "AUTO DIM  (NIGHT)", C_CYAN, &lv_font_montserrat_48, 250, 56);

  uint32_t ec = g_dimEnable ? C_GREEN : C_GRAY;
  lv_obj_t *tgl = panel(scr, 250, 128, 400, 88, 0x0C141B, ec);
  lv_obj_set_style_border_width(tgl, 2, 0);
  lv_obj_t *tl = lbl(tgl, g_dimEnable ? "ENABLED - tap to turn OFF" : "DISABLED - tap to turn ON",
                     g_dimEnable ? C_GREEN : C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(tl);
  clk(tgl, onDimToggle, LV_EVENT_CLICKED, nullptr);

  lbl(scr, "DIM BRIGHTNESS", C_DIM, &lv_font_montserrat_28, 250, 248);
  g_dimSlider = lv_slider_create(scr);
  lv_obj_set_pos(g_dimSlider, 250, 292);
  lv_obj_set_size(g_dimSlider, 640, 34);
  lv_slider_set_range(g_dimSlider, BRI_MIN, 100);
  lv_slider_set_value(g_dimSlider, g_dimBright, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(g_dimSlider, TC(C_TILE), LV_PART_MAIN);
  lv_obj_set_style_bg_color(g_dimSlider, TC(C_CYAN), LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(g_dimSlider, TC(C_CYAN), LV_PART_KNOB);
  lv_obj_add_event_cb(g_dimSlider, onDimSlider, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_add_event_cb(g_dimSlider, onDimReleased, LV_EVENT_RELEASED, nullptr);
  char dv[8];
  snprintf(dv, sizeof(dv), "%d%%", g_dimBright);
  g_dimVal = lbl(scr, dv, C_LIGHT, &lv_font_montserrat_28, 904, 286);

  hourStepper(scr, 250, 366, "DIM FROM (hour)", g_dimStart, onDimStartDelta);
  hourStepper(scr, 650, 366, "DIM TO (hour)", g_dimEnd, onDimEndDelta);

  lbl(scr, "In the window: dim level.  Outside: normal level.", C_DIM, &lv_font_montserrat_28, 250, 536);
  lbl(scr, "The top-bar slide adjusts the level showing now.", C_DIM, &lv_font_montserrat_28, 250, 574);

  lv_obj_t *back = panel(scr, 250, 626, 240, 64, 0x0C141B, C_PANEL_BD);
  lv_obj_t *bl = lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(bl);
  clkFast(back, onDimBack, nullptr);
}

// ---- statistics screen (today / month / year energy) ----
static void fmtEnergyF(char *b, size_t n, float wh) {
  if (wh >= 1000.0f)
    snprintf(b, n, "%.2f kWh", wh / 1000.0f);
  else
    snprintf(b, n, "%.0f Wh", wh);
}
// Calendar date for the current period+offset: now shifted by offset day/month/year.
static void statTarget(int period, int offset, int *Y, int *Mo, int *D) {
  struct tm t;
  if (!nowTm(&t)) { *Y = *Mo = *D = 0; return; }
  if (period == 0) t.tm_mday += offset;
  else if (period == 1) t.tm_mon += offset;
  else t.tm_year += offset;
  t.tm_isdst = -1;
  mktime(&t);  // normalise the shifted date
  *Y = t.tm_year + 1900; *Mo = t.tm_mon + 1; *D = t.tm_mday;
}
static void onStatsPeriod(lv_event_t *e) {
  int newp = (int)(intptr_t)lv_event_get_user_data(e);
  if (newp == g_statsPeriod) { showStats(); return; }  // same granularity: keep the current view
  // Keep the viewed time context when changing granularity (don't jump to today),
  // landing on the FIRST sub-period of the viewed range, never in the future:
  //   MONTH(Nov) -> DAY = Nov 1;  YEAR(2025) -> DAY = 2025-01-01 / MONTH = Jan 2025;
  //   DAY -> its month / year;  MONTH -> its year. Step right to walk forward (<= today).
  int vY, vMo, vD;
  statTarget(g_statsPeriod, g_statsOffset, &vY, &vMo, &vD);  // date currently shown
  struct tm now;
  if (vY == 0 || !nowTm(&now)) { g_statsPeriod = newp; g_statsOffset = 0; showStats(); return; }
  int nowY = now.tm_year + 1900, nowMo = now.tm_mon + 1, oldp = g_statsPeriod;
  int off = 0;
  if (newp == 2) {                   // -> YEAR: the viewed year
    off = vY - nowY;
  } else if (newp == 1) {            // -> MONTH: first month of the viewed range
    int mo = (oldp == 2) ? 1 : vMo;  // from YEAR -> January; from DAY -> that day's month
    off = (vY * 12 + (mo - 1)) - (nowY * 12 + (nowMo - 1));
  } else {                           // -> DAY: first day of the viewed range (never future)
    int mo = (oldp == 2) ? 1 : vMo;  // from YEAR -> Jan 1; from MONTH -> 1st of that month
    struct tm t = {};
    t.tm_year = vY - 1900; t.tm_mon = mo - 1; t.tm_mday = 1; t.tm_isdst = -1;
    time_t tt = mktime(&t);
    struct tm td = now; td.tm_hour = td.tm_min = td.tm_sec = 0; td.tm_isdst = -1;
    time_t tnow = mktime(&td);
    if (tt > tnow) tt = tnow;         // never show a future day
    off = (int)((tt - tnow) / 86400);
  }
  g_statsPeriod = newp;
  g_statsOffset = off;
  showStats();
}
// Tap the left half of the stats screen = previous day/month/year, right half = next
// (capped at the current period — no future). Period TYPE is switched only by the
// three DAY/MONTH/YEAR buttons at the top; the STATS nav button resets to default.
// Step the stats date. dir<0 = older (left), dir>0 = newer (right); mag = 1 for a
// tap, 5 for a long press ("jump 5" — 5 days in DAY view, 5 months/years otherwise).
static void statsStep(int dir, int mag) {
  int lo = g_statsPeriod == 0 ? -366 : g_statsPeriod == 1 ? -36 : -10;
  if (dir < 0) { g_statsOffset -= mag; if (g_statsOffset < lo) g_statsOffset = lo; }
  else { g_statsOffset += mag; if (g_statsOffset > 0) g_statsOffset = 0; }  // never future
  showStats();
}
// Which side was tapped: -1 left, +1 right, 0 = dead zone (centre band, or the top
// row where the DAY/MONTH/YEAR buttons live, so those are never hit by mistake).
// Which part of a graph was touched: left quarter = back, right quarter = forward,
// the middle = that graph on its own (the 3-graph view) / nothing (single view).
static int statsZone(lv_event_t *e) {
  lv_obj_t *o = (lv_obj_t *)lv_event_get_current_target(e);
  lv_indev_t *dev = lv_indev_active();
  lv_point_t p = {0, 0};
  if (!dev || !o) return 0;
  lv_indev_get_point(dev, &p);
  lv_area_t a;
  lv_obj_get_coords(o, &a);
  int w = a.x2 - a.x1;
  if (p.x < a.x1 + w / 4) return -1;
  if (p.x > a.x2 - w / 4) return 1;
  return 0;
}
static void onStatsNav(lv_event_t *e) {
  int z = statsZone(e);
  if (z) { statsStep(z, 1); return; }
  if (g_statsDetail == 0) { g_statsDetail = (int)(intptr_t)lv_event_get_user_data(e); showStats(); }
}
static void onStatsNavFast(lv_event_t *e) { int z = statsZone(e); if (z) statsStep(z, 5); }

// Per-bucket accumulators used while reading the CSV logs.
struct StatAcc {
  double inWh, outWh, socSum, inWsum, outWsum;
  long cnt;
};
// Add every row of one CSV file (one day) for `unit` into bucket b.
static void accFile(int unit, const char *path, StatAcc *a, int b) {
  FILE *f = fopen(path, "rb");
  if (!f) return;
  char line[200];
  while (fgets(line, sizeof(line), f)) {
    int u, soc, ai, di, ao, dd;
    if (sscanf(line, "%*[^,],%d,%*[^,],%d,%d,%d,%d,%d", &u, &soc, &ai, &di, &ao, &dd) == 6 && u == unit + 1) {
      a[b].inWh += (ai + di) / 60.0;
      a[b].outWh += (ao + dd) / 60.0;
      a[b].inWsum += ai + di;
      a[b].outWsum += ao + dd;
      a[b].socSum += soc;
      a[b].cnt++;
    }
  }
  fclose(f);
}

// Energy/SOC/power per sub-bucket of the selected period, from the SD CSV logs:
//   period 0 DAY  -> 24 hourly buckets of TODAY       (x = hour 0..23)
//   period 1 MONTH-> 31 daily buckets of THIS MONTH   (x = day 1..31)
//   period 2 YEAR -> 12 monthly buckets of THIS YEAR  (x = month 1..12)
// Fills energy (Wh) and, for buckets with data, average SOC / IN / OUT watts;
// empty buckets get soc = -1 (so the line charts can skip them).
static int statBuckets(int unit, int period, int offset, float *inWh, float *outWh, float *soc, float *inW, float *outW) {
  int nb = period == 0 ? 24 : period == 1 ? 31 : 12;
  static StatAcc acc[31];
  for (int i = 0; i < nb; i++) acc[i] = StatAcc{};
  int Y, Mo, D;
  statTarget(period, offset, &Y, &Mo, &D);  // date for this period+offset
  bool haveNow = (Y != 0);

  if (haveNow && period == 0) {  // hourly, the selected day's file, bucket by HH
    char full[48];
    {
      char dn[40];
      snprintf(dn, sizeof(dn), "%04d%02d%02d.csv", Y, Mo, D);
      sd_path(full, sizeof(full), dn);
    }
    FILE *f = fopen(full, "rb");
    if (f) {
      char line[200];
      while (fgets(line, sizeof(line), f)) {
        int hh, u, soc, ai, di, ao, dd;
        if (sscanf(line, "%*d-%*d-%*d %d:%*d,%d,%*[^,],%d,%d,%d,%d,%d", &hh, &u, &soc, &ai, &di, &ao, &dd) == 7 &&
            u == unit + 1 && hh >= 0 && hh < 24) {
          acc[hh].inWh += (ai + di) / 60.0;
          acc[hh].outWh += (ao + dd) / 60.0;
          acc[hh].inWsum += ai + di;
          acc[hh].outWsum += ao + dd;
          acc[hh].socSum += soc;
          acc[hh].cnt++;
        }
      }
      fclose(f);
    }
  } else if (haveNow) {  // MONTH/YEAR: one file per day, bucket by day / month
    for (const std::string &nm : sd_day_files()) {
      const char *p = nm.c_str();  // YYYYMMDD.CSV
      int fy = (p[0] - '0') * 1000 + (p[1] - '0') * 100 + (p[2] - '0') * 10 + (p[3] - '0');
      int fm = (p[4] - '0') * 10 + (p[5] - '0');
      int fd = (p[6] - '0') * 10 + (p[7] - '0');
      if (fy != Y) continue;
      char full[64];
      sd_path(full, sizeof(full), p);
      if (period == 1 && fm == Mo && fd >= 1 && fd <= 31)
        accFile(unit, full, acc, fd - 1);
      else if (period == 2 && fm >= 1 && fm <= 12)
        accFile(unit, full, acc, fm - 1);
    }
  }

  for (int i = 0; i < nb; i++) {
    inWh[i] = (float)acc[i].inWh;
    outWh[i] = (float)acc[i].outWh;
    if (acc[i].cnt > 0) {
      soc[i] = (float)(acc[i].socSum / acc[i].cnt);
      inW[i] = (float)(acc[i].inWsum / acc[i].cnt);
      outW[i] = (float)(acc[i].outWsum / acc[i].cnt);
    } else {
      soc[i] = -1;  // no data
      inW[i] = outW[i] = 0;
    }
  }
  return nb;
}

// styled empty line chart, Y range [ymin,ymax]
static lv_obj_t *makeChart(lv_obj_t *parent, int x, int y, int w, int h, int ymin, int ymax) {
  lv_obj_t *c = lv_chart_create(parent);
  lv_obj_set_pos(c, x, y);
  lv_obj_set_size(c, w, h);
  lv_obj_set_style_bg_color(c, TC(C_TILE), 0);
  lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(c, TC(C_TILE_BD), 0);
  lv_obj_set_style_border_width(c, 1, 0);
  lv_obj_set_style_radius(c, 8, 0);
  lv_obj_set_style_pad_all(c, 6, 0);
  lv_obj_set_style_line_width(c, 3, LV_PART_ITEMS);
  lv_obj_set_style_width(c, 0, LV_PART_INDICATOR);   // hide data points
  lv_obj_set_style_height(c, 0, LV_PART_INDICATOR);
  lv_chart_set_type(c, LV_CHART_TYPE_LINE);
  lv_chart_set_div_line_count(c, 3, 0);
  lv_chart_set_range(c, LV_CHART_AXIS_PRIMARY_Y, ymin, ymax);
  return c;
}
// "<" / ">" at the left and right edges of a chart: tapping that side pages
// back / forward (">" only when there is a newer period to go to)
static void statsArrows(lv_obj_t *p) {
  lv_obj_t *l = lbl(p, "<", C_SKY, &lv_font_montserrat_48, 0, 0);
  lv_obj_align(l, LV_ALIGN_LEFT_MID, 6, 0);
  if (g_statsOffset < 0) {
    lv_obj_t *r = lbl(p, ">", C_SKY, &lv_font_montserrat_48, 0, 0);
    lv_obj_align(r, LV_ALIGN_RIGHT_MID, -6, 0);
  }
}
static int g_statsShown = 0;  // child's STATS: 0 none, 1 loading, 2 shown (redraw when it changes)
static void showStats();
static void statsRemoteTick() {
  dpc_stats_t t;
  bluetti_dpc_stats(&t);
  int now = t.valid ? 2 : t.loading ? 1 : 0;
  if (now != g_statsShown && !uiBusy()) showStats();
}
static void showStats() {
  g_pendingShow = showStats;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  // a CoreS3 child's unit: only 24H here (a month / year means reading many files
  // on the CoreS3); the PC app shows those from the collected records
  if (g_remote >= 0 && g_statsPeriod != 0) {
    g_statsPeriod = 0;
    g_statsOffset = 0;
  }
  // date currently shown on the graphs (period + offset)
  int tY, tMo, tD;
  statTarget(g_statsPeriod, g_statsOffset, &tY, &tMo, &tD);
  char datestr[16];
  if (g_statsPeriod == 0) snprintf(datestr, sizeof(datestr), "%04d-%02d-%02d", tY, tMo, tD);
  else if (g_statsPeriod == 1) snprintf(datestr, sizeof(datestr), "%04d-%02d", tY, tMo);
  else snprintf(datestr, sizeof(datestr), "%04d", tY);
  const char *gran = g_statsPeriod == 0 ? "by hour" : g_statsPeriod == 1 ? "by day" : "by month";
  char granB[32];
  gran = tr(gran, granB, sizeof(granB));  // it goes inside other texts: translate it here

  lbl(scr, "STATS", C_CYAN, &lv_font_montserrat_48, 250, 56);
  char sub[40];
  const bool remote = g_remote >= 0;  // a CoreS3 child's unit: its graphs come from the CoreS3's own records
  if (remote) snprintf(sub, sizeof(sub), "%s-%d    %s", bluetti_dpc_tag(g_remote / 100), g_remote % 100, datestr);
  else snprintf(sub, sizeof(sub), "Unit %d    %s", cur + 1, datestr);  // unit + the viewed date
  lbl(scr, sub, C_SKY, &lv_font_montserrat_28, 440, 66);

  // period tabs (group the energy history below by day / month / year)
  const char *pn[3] = {"24H", "DAY", "MONTH"};  // a day by hour, a month by day, a year by month
  for (int i = 0; i < 3; i++) {
    bool on = g_statsPeriod == i;
    if (g_remote >= 0 && i > 0) {  // child's unit: DAY / MONTH in the PC app
      if (i == 1) lbl(scr, "DAY / MONTH: PC app", C_DIM, &lv_font_montserrat_20, 828 + 146 + 10, 72);
      continue;
    }
    lv_obj_t *b = panel(scr, 828 + i * 146, 58, 126, 52, on ? 0x082630 : 0x0C141B, on ? C_CYAN : C_GRAY);
    lv_obj_set_style_border_width(b, on ? 2 : 1, 0);
    lv_obj_set_ext_click_area(b, 8);  // easier to hit: a little beyond the drawn button
    lv_obj_t *l = lbl(b, pn[i], on ? C_CYAN : C_SKY, &lv_font_montserrat_28, 0, 0);
    lv_obj_center(l);
    clk(b, onStatsPeriod, LV_EVENT_CLICKED, (void *)(intptr_t)i);
  }

  // energy/SOC/power per time bucket of the selected period, from the SD logs:
  // DAY -> 24 hours (0..23), MONTH -> 31 days (1..31), YEAR -> 12 months
  static float binIn[31], binOut[31], binSoc[31], binInW[31], binOutW[31];
  int nb;
  dpc_stats_t rs = {};
  if (remote) {
    g_screenTick = statsRemoteTick;  // redraw when the CoreS3's answer arrives
    bluetti_dpc_stats_request(g_remote, g_statsPeriod, tY, tMo, tD);
    bluetti_dpc_stats(&rs);
    g_statsShown = rs.valid ? 2 : rs.loading ? 1 : 0;
    nb = g_statsPeriod == 0 ? 24 : g_statsPeriod == 1 ? 31 : 12;
    for (int i = 0; i < nb; i++) {
      bool v = rs.valid && i < rs.n;
      binIn[i] = v ? rs.in[i] : 0;
      binOut[i] = v ? rs.out[i] : 0;
      binSoc[i] = v ? rs.soc[i] : -1;
      binInW[i] = v ? rs.inW[i] : 0;
      binOutW[i] = v ? rs.outW[i] : 0;
    }
    if (!rs.valid)
      lbl(scr, bluetti_dpc_is_tab(g_remote / 100) ? "its graphs are on that Tab5" : rs.loading ? "reading from the CoreS3..." : "no answer from the CoreS3", C_AMBER, &lv_font_montserrat_20, 440, 104);
  } else {
    nb = statBuckets(cur, g_statsPeriod, g_statsOffset, binIn, binOut, binSoc, binInW, binOutW);
  }
  char xperiod[40];
  snprintf(xperiod, sizeof(xperiod), "%s  -  %s", datestr, gran);

  // Where each graph goes: all three stacked, or the chosen one alone (big,
  // with its scale on the left and a button back to the three).
  const int D = g_statsDetail;
  auto geo = [&](int k, int &x, int &y, int &w, int &h) -> bool {
    if (D == 0) {
      const int Y[4] = {0, 132, 320, 486}, H[4] = {0, 156, 156, 150};
      x = 250; y = Y[k]; w = 990; h = H[k];
      return true;
    }
    if (D != k) return false;
    x = 336; y = 140; w = 904; h = 492;
    return true;
  };
  // scale on the left of a single graph: top / middle / zero
  auto yAxis = [&](int top, int bottom, int maxv, const char *unit) {
    char v[16];
    for (int q = 0; q < 3; q++) {
      int val = maxv * (2 - q) / 2;
      snprintf(v, sizeof(v), "%d%s", val, unit);
      lv_obj_t *l = lbl(scr, v, C_DIM, &lv_font_montserrat_20, 0, 0);
      lv_obj_update_layout(l);
      lv_obj_set_pos(l, 326 - lv_obj_get_width(l), top + (bottom - top) * q / 2 - 10);
    }
  };
  auto navigable = [&](lv_obj_t *o, int k) {
    clk(o, onStatsNav, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)k);  // edges: prev / next, middle: this graph alone
    lv_obj_add_event_cb(o, onStatsNavFast, LV_EVENT_LONG_PRESSED, nullptr);  // hold an edge: jump by 5
    if (D == k || (D == 0 && k == 2)) statsArrows(o);
  };
  int gx, gy, gw, gh;

  // SOC
  if (geo(1, gx, gy, gw, gh)) {
    char soclbl[64];
    snprintf(soclbl, sizeof(soclbl), "SOC (%%)  -  %s", xperiod);
    lbl(scr, soclbl, C_DIM, D ? &lv_font_montserrat_20 : &lv_font_montserrat_14, 250, gy - (D ? 28 : 20));
    lv_obj_t *c1 = makeChart(scr, gx, gy, gw, gh, 0, 100);
    navigable(c1, 1);
    lv_obj_set_style_width(c1, 6, LV_PART_INDICATOR);  // show data-point dots
    lv_obj_set_style_height(c1, 6, LV_PART_INDICATOR);
    lv_obj_set_style_radius(c1, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_chart_set_point_count(c1, nb);
    lv_chart_series_t *ss = lv_chart_add_series(c1, TC(C_GREEN), LV_CHART_AXIS_PRIMARY_Y);
    for (int i = 0; i < nb; i++)
      lv_chart_set_next_value(c1, ss, binSoc[i] < 0 ? LV_CHART_POINT_NONE : (int)(binSoc[i] + 0.5f));
    if (D) yAxis(gy + 6, gy + gh - 6, 100, "%");
  }

  // power in / out
  if (geo(2, gx, gy, gw, gh)) {
    char pwlbl[96];
    snprintf(pwlbl, sizeof(pwlbl), "POWER  IN / OUT (avg W)  -  %s", xperiod);
    const lv_font_t *f = D ? &lv_font_montserrat_20 : &lv_font_montserrat_14;
    int ly = gy - (D ? 28 : 20);
    lbl(scr, pwlbl, C_DIM, f, 250, ly);
    lbl(scr, "IN", C_GREEN, f, 1150, ly);
    lbl(scr, "OUT", C_SKY, f, 1200, ly);
    int pmax = 100;
    for (int i = 0; i < nb; i++) {
      if ((int)binInW[i] > pmax) pmax = (int)binInW[i];
      if ((int)binOutW[i] > pmax) pmax = (int)binOutW[i];
    }
    lv_obj_t *c2 = makeChart(scr, gx, gy, gw, gh, 0, pmax);
    navigable(c2, 2);
    lv_obj_set_style_width(c2, 6, LV_PART_INDICATOR);  // show data-point dots
    lv_obj_set_style_height(c2, 6, LV_PART_INDICATOR);
    lv_obj_set_style_radius(c2, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_chart_set_point_count(c2, nb);
    lv_chart_series_t *sin = lv_chart_add_series(c2, TC(C_GREEN), LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_series_t *sout = lv_chart_add_series(c2, TC(C_SKY), LV_CHART_AXIS_PRIMARY_Y);
    for (int i = 0; i < nb; i++) {
      bool empty = binSoc[i] < 0;
      lv_chart_set_next_value(c2, sin, empty ? LV_CHART_POINT_NONE : (int)binInW[i]);
      lv_chart_set_next_value(c2, sout, empty ? LV_CHART_POINT_NONE : (int)binOutW[i]);
    }
    if (D) yAxis(gy + 6, gy + gh - 6, pmax, "W");
  }

  // energy per bucket (bars)
  if (geo(3, gx, gy, gw, gh)) {
    bluetti_stats_t st;
    bluetti_stats_get(&st);
    float pin, pout;
    if (g_statsOffset == 0 && !remote) {  // current period: use the live running totals
      pin = g_statsPeriod == 0 ? st.todayIn : g_statsPeriod == 1 ? st.monthIn : st.yearIn;
      pout = g_statsPeriod == 0 ? st.todayOut : g_statsPeriod == 1 ? st.monthOut : st.yearOut;
    } else {  // a past day/month/year: sum the reconstructed buckets
      pin = pout = 0;
      for (int i = 0; i < nb; i++) { pin += binIn[i]; pout += binOut[i]; }
    }
    char plab[32];
    snprintf(plab, sizeof(plab), "%s  (%s)", datestr, gran);
    lv_obj_t *ep = panel(scr, gx, gy, gw, gh, C_TILE, C_TILE_BD);
    navigable(ep, 3);
    const lv_font_t *f = D ? &lv_font_montserrat_20 : &lv_font_montserrat_14;
    lbl(ep, "ENERGY (Wh)", C_DIM, f, 16, 8);
    lbl(ep, "IN", C_GREEN, f, D ? 200 : 180, 8);
    lbl(ep, "OUT", C_SKY, f, D ? 260 : 230, 8);
    char tt[128], ea[24], eb[24];
    fmtEnergyF(ea, sizeof(ea), pin);
    fmtEnergyF(eb, sizeof(eb), pout);
    snprintf(tt, sizeof(tt), "%s  IN %s  OUT %s", plab, ea, eb);
    lbl(ep, tt, C_LIGHT, f, D ? 360 : 320, 8);

    float mx = 1.0f;
    for (int i = 0; i < nb; i++) {
      if (binIn[i] > mx) mx = binIn[i];
      if (binOut[i] > mx) mx = binOut[i];
    }
    const char *mon3[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    int colW = (gw - 30) / nb, barW = colW / 2 - 2;
    if (barW < 3) barW = 3;
    const int baseY = gh - 38, maxH = gh - 78;
    for (int i = 0; i < nb; i++) {
      int cx = 16 + i * colW;
      int hi = (int)(maxH * binIn[i] / mx), ho = (int)(maxH * binOut[i] / mx);
      if (hi > 0) {
        lv_obj_t *b = panel(ep, cx, baseY - hi, barW, hi, C_GREEN, C_GREEN);
        lv_obj_set_style_radius(b, 1, 0);
      }
      if (ho > 0) {
        lv_obj_t *b = panel(ep, cx + barW + 1, baseY - ho, barW, ho, C_SKY, C_SKY);
        lv_obj_set_style_radius(b, 1, 0);
      }
      // sparse x labels: DAY every 3h, MONTH every 5d, YEAR every month
      bool show = (g_statsPeriod == 0) ? (i % 3 == 0) : (g_statsPeriod == 1) ? (i == 0 || (i + 1) % 5 == 0) : true;
      if (show) {
        char xl[6];
        if (g_statsPeriod == 2)
          snprintf(xl, sizeof(xl), "%s", mon3[i]);
        else
          snprintf(xl, sizeof(xl), "%d", g_statsPeriod == 0 ? i : i + 1);  // hour 0.. or day 1..
        lbl(ep, xl, C_DIM, f, cx, baseY + 6);
      }
    }
    if (D) yAxis(gy + baseY - maxH, gy + baseY, (int)(mx + 0.5f), "");
  }

  // session peaks
  int pi = 0, po = 0, ms = 0;
  if (remote) {  // the period's highest per-minute IN / OUT and lowest SOC, from the CoreS3
    pi = rs.pkIn;
    po = rs.pkOut;
    ms = rs.minSoc < 0 ? 0 : rs.minSoc;
  } else {
    bluetti_trend_peaks(cur, &pi, &po, &ms);
  }
  lv_obj_t *pp = panel(scr, 250, D ? 646 : 638, D ? 740 : 990, 60, C_TILE, C_TILE_BD);
  char pk[56];
  snprintf(pk, sizeof(pk), "PEAK IN %dW  OUT %dW  MIN SOC %d%%", pi, po, ms);
  lbl(pp, pk, C_LIGHT, &lv_font_montserrat_28, 18, 14);
  if (D) {  // back to the three graphs
    lv_obj_t *bk = panel(scr, 1006, 646, 234, 60, 0x0C141B, C_CYAN);
    lv_obj_set_style_border_width(bk, 2, 0);
    lv_obj_center(lbl(bk, "3 GRAPHS", C_CYAN, &lv_font_montserrat_28, 0, 0));
    clkFast(bk, [](lv_event_t *) { g_statsDetail = 0; showStats(); }, nullptr);
  }
}

// ---- device setup: registered slots (left) + nearby devices (right) ----
static int g_slotEdit = 0;
// Capacity is typed in Wh and may include one decimal place (e.g. "2764.8"),
// but it is stored and shown rounded to whole Wh. g_capBuf holds the live text.
static char g_capBuf[12] = "0";
static void capBufFromWh(int wh) { snprintf(g_capBuf, sizeof(g_capBuf), "%d", wh < 0 ? 0 : wh); }
static int capBufRoundWh() { return (int)(atof(g_capBuf) + 0.5); }  // round half-up to whole Wh
static int g_capEditExp = 0;  // 0 = editing main rated capacity, 1 = editing expansion battery
static void showSlot();
static void showDevice();
static void onSlotForget(lv_event_t *);
// ---- Bluetooth password of a unit (R7-R9): enter at registration, set, change, remove ----
enum { PW_MENU = 0, PW_UNLOCK, PW_CUR_CHANGE, PW_CUR_REMOVE, PW_NEW };
static int g_pwStep = PW_MENU;
static char g_pwBuf[24] = "";  // typed current/new password (fits the recovery password)
static char g_pwCur[24] = "";  // verified current password, kept only while changing it
static bool g_pwWait = false;  // a request is running
static bool g_pwForce = false; // hidden mode: change / remove without the current password
static bt_pw_op_t g_pwOp;      // which one
static char g_pwMsg[72] = "";
static uint32_t g_pwMsgCol = 0;
static int g_pwAsk = -1;       // slot just registered: open the entry once it turns out to be locked
// Per-slot, this session only: the recovery password already authorised this
// unit, so change / remove no longer re-ask for the current password. Reset on
// reboot and on FORGET.
static bool g_pwRecovered[BLUETTI_MAX_UNITS] = {false};
static void showPw();
static void pwClear() { memset(g_pwBuf, 0, sizeof(g_pwBuf)); memset(g_pwCur, 0, sizeof(g_pwCur)); }
static void pwMsg(const char *t, uint32_t col) { snprintf(g_pwMsg, sizeof(g_pwMsg), "%s", t); g_pwMsgCol = col; }
static void pwGo(int step) { g_pwStep = step; memset(g_pwBuf, 0, sizeof(g_pwBuf)); g_wifiReveal = false; }
static void pwRequest(bt_pw_op_t op, const char *cur, const char *next) {
  if (bluetti_ble_pw_request(g_slotEdit, op, cur, next, g_pwForce)) {
    g_pwWait = true;
    g_pwOp = op;
    pwMsg("Please wait...", C_SKY);
  } else {
    pwMsg("The unit is not connected.", C_AMBER);
    bluetti_sound_error();
  }
}
static void openPwMode(bool force) {
  g_pwForce = force || (g_slotEdit >= 0 && g_slotEdit < BLUETTI_MAX_UNITS && g_pwRecovered[g_slotEdit]);
  pwClear();
  g_pwWait = false;
  pwMsg("", C_DIM);
  if (!force && bluetti_ble_slot_locked(g_slotEdit)) pwGo(PW_UNLOCK);
  else { pwGo(PW_MENU); pwRequest(BT_PW_STATUS, "", ""); }
  showPw();
}
// The recovery password, typed where the current password is asked, authorises
// the action without the unit's own password. Returns true when it was entered.
static bool pwTakeRecovery() {
  if (bluetti_ble_is_recovery(g_pwBuf)) { g_pwForce = true; return true; }
  return false;
}
static void openPw() { openPwMode(false); }
static void pwSubmit() {  // OK on the keypad
  if (g_pwWait) return;
  size_t n = strlen(g_pwBuf);
  if (n == 0) return;
  switch (g_pwStep) {
    case PW_UNLOCK: pwTakeRecovery(); pwRequest(BT_PW_UNLOCK, g_pwBuf, ""); break;
    case PW_CUR_CHANGE: pwTakeRecovery(); pwRequest(BT_PW_CHECK, g_pwBuf, ""); break;
    case PW_CUR_REMOVE: pwTakeRecovery(); pwRequest(BT_PW_SET, g_pwBuf, ""); break;
    case PW_NEW:
      // The Bluetooth connection password is exactly 6 characters on every model.
      if (n != 6 || strchr(g_pwBuf, ' ')) {
        pwMsg("The password must be exactly 6 characters.", C_AMBER);
        bluetti_sound_error();
      } else {
        pwRequest(BT_PW_SET, g_pwCur, g_pwBuf);
      }
      break;
    default: return;
  }
  showPw();
}
static void pwTick() {
  if (g_pwStep != PW_UNLOCK && bluetti_ble_slot_locked(g_slotEdit)) { openPw(); return; }
  if (!g_pwWait) return;
  bt_pw_res_t r = bluetti_ble_pw_result();
  if (r == BT_PW_BUSY) return;
  g_pwWait = false;
  bool wasForce = g_pwForce;  // true when the recovery password drove this op
  if (r == BT_PW_OK) {
    if (wasForce && g_slotEdit >= 0 && g_slotEdit < BLUETTI_MAX_UNITS) g_pwRecovered[g_slotEdit] = true;
    if (g_pwOp == BT_PW_UNLOCK) { pwClear(); g_pwForce = false; showSlot(); return; }
    if (g_pwOp == BT_PW_CHECK) {
      memcpy(g_pwCur, g_pwBuf, sizeof(g_pwCur));
      pwGo(PW_NEW);
      pwMsg("", C_DIM);
    } else if (g_pwOp == BT_PW_SET) {
      bool removed = g_pwStep == PW_CUR_REMOVE;
      bool hid = g_pwForce;
      pwClear();
      g_pwForce = false;
      // a hidden change / remove may have unlocked the unit; show it right away
      if (hid && !bluetti_ble_slot_locked(g_slotEdit)) { showSlot(); return; }
      pwGo(PW_MENU);
      pwMsg(removed ? "Password removed." : "Password saved. Use it in the BLUETTI app too.", C_GREEN);
    } else {
      pwMsg("", C_DIM);
    }
  } else {
    bluetti_sound_error();
    if (r == BT_PW_WRONG) { memset(g_pwBuf, 0, sizeof(g_pwBuf)); pwMsg("Wrong password.", C_AMBER); }
    else if (r == BT_PW_WAIT) { memset(g_pwBuf, 0, sizeof(g_pwBuf)); pwMsg("Too many wrong entries. Wait 30 seconds.", C_AMBER); }
    else pwMsg(g_pwOp == BT_PW_SET ? "Not changed. Check it in the BLUETTI app." : "No answer from the unit. Try again.", C_AMBER);
  }
  showPw();
}
static void onPwOpen(lv_event_t *) { openPw(); }
static void onPwBack(lv_event_t *) {
  int step = g_pwStep;
  pwClear();
  if (step == PW_UNLOCK) { g_pwForce = false; showDevice(); return; }
  if (step == PW_MENU) { g_pwForce = false; showSlot(); return; }
  if (g_pwWait) return;  // a change is being written
  if (g_pwForce) { pwGo(PW_MENU); pwMsg("", C_DIM); showPw(); return; }  // force: no current-pw step to fall back to
  pwGo(PW_MENU);
  pwMsg("", C_DIM);
  showPw();
}
static void onPwSet(lv_event_t *) {
  if (g_pwWait) return;
  pwClear();
  pwMsg("", C_DIM);
  // hidden mode skips the current-password step and goes straight to the new one
  pwGo((g_pwForce || bluetti_ble_pw_status(g_slotEdit) != 1) ? PW_NEW : PW_CUR_CHANGE);
  showPw();
}
static void onPwRemove(lv_event_t *) {
  if (g_pwWait) return;
  pwMsg("", C_DIM);
  pwGo(PW_CUR_REMOVE);
  if (g_pwForce) pwRequest(BT_PW_SET, "", "");  // remove at once, no current password
  showPw();
}
static void pwButton(lv_obj_t *scr, int x, int y, int w, const char *t, uint32_t col, lv_event_cb_t cb) {
  lv_obj_t *b = panel(scr, x, y, w, 64, 0x0C141B, col);
  lv_obj_set_style_border_width(b, 2, 0);
  lv_obj_center(lbl(b, t, col, &lv_font_montserrat_28, 0, 0));
  clk(b, cb, LV_EVENT_CLICKED, nullptr);
}
static void showPw() {
  g_pendingShow = nullptr;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_screenTick = pwTick;
  g_wifiPwLbl = nullptr;
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "BLUETOOTH PASSWORD", C_CYAN, &lv_font_montserrat_48, 250, 56);
  char nm[24], t[96];
  bluetti_ble_slot_name(g_slotEdit, nm, sizeof(nm));
  int st = bluetti_ble_pw_status(g_slotEdit);
  const char *what =
      g_pwStep == PW_UNLOCK ? "enter the password set in the BLUETTI app"
      : g_pwStep == PW_CUR_CHANGE || g_pwStep == PW_CUR_REMOVE ? "enter the current password"
      : g_pwStep == PW_NEW ? "enter a new password (6 characters)"
      : st == 1 ? "password is set" : st == 0 ? "no password set" : "password status unknown";
  snprintf(t, sizeof(t), "Unit %d  %.12s - %s", g_slotEdit + 1, nm[0] ? nm : "BLUETTI", what);
  lbl(scr, t, C_LIGHT, &lv_font_montserrat_28, 250, 126);
  if (g_pwForce) lbl(scr, "Hidden mode: the current password is not required.", C_AMBER, &lv_font_montserrat_14, 250, 200);
  if (g_pwMsg[0]) lbl(scr, g_pwMsg, g_pwMsgCol, &lv_font_montserrat_28, 250, 172);

  if (g_pwStep == PW_MENU) {
    if (st >= 0 && !g_pwWait) {
      pwButton(scr, 250, 240, 300, st == 1 ? "CHANGE" : "SET PASSWORD", C_CYAN, onPwSet);
      if (st == 1) pwButton(scr, 570, 240, 300, "REMOVE", C_AMBER, onPwRemove);
    }
    lbl(scr, "The password is stored in the unit and is shared with the BLUETTI app.", C_DIM, &lv_font_montserrat_28, 250, 330);
    lbl(scr, "After a change, the app asks for the new password. Write it down.", C_DIM, &lv_font_montserrat_28, 250, 374);
    pwButton(scr, 250, 610, 240, "< BACK", C_SKY, onPwBack);
    return;
  }
  lv_obj_t *box = panel(scr, 250, 222, 360, 60, C_TILE, C_TILE_BD);
  g_wifiPwLbl = lbl(box, "(password)", C_LIGHT, &lv_font_montserrat_28, 12, 14);
    g_kbBuf = g_pwBuf;
  g_kbMax = g_pwStep == PW_NEW ? 6 : 20;
  g_kbShow = showPw;
  g_kbDone = pwSubmit;
  refreshPwLabel();
  lv_obj_t *sh = panel(scr, 626, 222, 110, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(sh, "SHOW", C_SKY, &lv_font_montserrat_28, 0, 0));
  clk(sh, onWifiReveal, LV_EVENT_CLICKED, nullptr);
  pwButton(scr, 250, 300, 200, "< BACK", C_SKY, onPwBack);
  if (g_pwStep == PW_UNLOCK) pwButton(scr, 470, 300, 200, "FORGET", 0xF08080, onSlotForget);
  if (!g_pwWait) drawKeypad(scr);
}

static void showPacks();
static void onPacksOpen(lv_event_t *) { showPacks(); }
static void showCapPad();
static void showConfig();
static void showEco();
static void onSlotOpen(lv_event_t *e) {
  g_slotEdit = (int)(intptr_t)lv_event_get_user_data(e);
  if (bluetti_ble_slot_locked(g_slotEdit)) { openPw(); return; }
  showSlot();
}
static bool g_devFull = false;  // the last ADD was refused: no room
// Which radio a unit added from NEARBY should use (shown with the CoreS3 attached).
// Same as the slot screen's route button, but chosen before the unit is added.
static bt_route_t g_addRoute = BT_ROUTE_AUTO;
static void onAddRoute(lv_event_t *) {
  g_addRoute = g_addRoute == BT_ROUTE_AUTO ? BT_ROUTE_TAB5 : g_addRoute == BT_ROUTE_TAB5 ? BT_ROUTE_CORES3 : BT_ROUTE_AUTO;
  showDevice();
}
static void onRegisterNearby(lv_event_t *e) {
  g_pwAsk = bluetti_ble_register_nearby((int)(intptr_t)lv_event_get_user_data(e));
  if (g_pwAsk >= 0) bluetti_ble_slot_set_route(g_pwAsk, bluetti_relay_up() ? g_addRoute : BT_ROUTE_AUTO);
  g_devFull = g_pwAsk < 0;
  if (g_devFull) bluetti_sound_error();
  showDevice();
}
// Remember how far the registered list is scrolled, so a background redraw (a
// unit connecting / a nearby model resolving) does not snap it back to the top
// while the user is scrolled down to units 5-8.
static int g_devScrollY = 0;
static void onDevScroll(lv_event_t *e) {
  lv_obj_t *box = (lv_obj_t *)lv_event_get_user_data(e);
  if (box) g_devScrollY = lv_obj_get_scroll_y(box);
  g_scrollAt = lv_tick_get();
}
static int g_nearScrollY = 0;  // same for the NEARBY list
static void onNearScroll(lv_event_t *e) {
  g_nearScrollY = lv_obj_get_scroll_y((lv_obj_t *)lv_event_get_user_data(e));
  g_scrollAt = lv_tick_get();
}
static void onPreferRelay(lv_event_t *) {  // AUTO units: which side is tried first
  bluetti_ble_set_prefer_relay(!bluetti_ble_prefer_relay());
  showDevice();
}
static void onDeviceRefresh(lv_event_t *) { bluetti_ble_nearby_reset(); g_devScrollY = g_nearScrollY = 0; g_devFull = false; showDevice(); }

// ---- CORES3 SUB UNIT: state, and writing its firmware over the USB-A cable ----
static bool g_subAsk = false;  // "write it?" is on screen
static void showSubFw();
static unsigned subFwSig() {
  return (unsigned)bluetti_subfw_state() * 101 + (bluetti_relay_up() ? 50021 : 0) +
         (bluetti_wifi_state() == BW_CONNECTED ? 70001 : 0);
}
static unsigned g_subFwSig;
static lv_obj_t *g_subBar, *g_subPct;
static void subFwProgress() {  // moves the bar without rebuilding the screen
  int p = bluetti_subfw_progress();
  if (g_subBar) lv_obj_set_width(g_subBar, p < 1 ? 4 : 960 * p / 100);
  if (g_subPct) lv_label_set_text_fmt(g_subPct, "%d%%", p);
}
static void subFwTick() {
  if (subFwSig() != g_subFwSig) showSubFw();
  else subFwProgress();
}
static void onSubFwOpen(lv_event_t *) {
  g_subAsk = false;
  if (!bluetti_subfw_busy()) bluetti_subfw_check();
  showSubFw();
}
static void onSubFwCheck(lv_event_t *) { bluetti_subfw_check(); showSubFw(); }
static void onSubFwAsk(lv_event_t *) { g_subAsk = true; showSubFw(); }
static void onSubFwNo(lv_event_t *) { g_subAsk = false; showSubFw(); }
static void onSubFwYes(lv_event_t *) {
  g_subAsk = false;
  bluetti_subfw_install();
  showSubFw();
}
static void onSubFwBack(lv_event_t *) { g_subAsk = false; showSettings(); }
static void onSubFwKind(lv_event_t *) {  // sub unit <-> standalone CoreS3 program
  g_subAsk = false;
  bluetti_subfw_set_kind((bluetti_subfw_kind() + 1) % SUBFW_KINDS);
  bluetti_subfw_check();
  showSubFw();
}
static void showSubFw() {
  g_pendingShow = showSubFw;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_screenTick = subFwTick;
  g_subFwSig = subFwSig();
  g_subBar = g_subPct = nullptr;
  const subfw_state_t st = bluetti_subfw_state();
  const bool busy = bluetti_subfw_busy(), up = bluetti_relay_up(), wconn = bluetti_wifi_state() == BW_CONNECTED;
  const int latest = bluetti_subfw_latest();
  const bool solo = bluetti_subfw_kind() > 0;  // the standalone CoreS3 program, or
  const bool srem = bluetti_subfw_kind() == 4;   // the StickS3 as a remote
  const bool stick = bluetti_subfw_kind() == 2 || srem;  // the StickS3 Wi-Fi relay
  const bool c3r = bluetti_subfw_kind() == 3;    // the CoreS3 as one, with the dongle
  statusBar(scr);
  if (!busy) sidebar(scr, true);  // stay here while writing
  lbl(scr, c3r ? "CORES3 RELAY" : srem ? "STICKS3 LIGHT" : stick ? "STICKS3 RELAY" : solo ? "CORES3 STANDALONE" : "CORES3 SUB UNIT", C_CYAN, &lv_font_montserrat_48, 250, 56);

  char t[96];
  if (c3r) snprintf(t, sizeof(t), "Program: relay with the USB dongle");
  else if (srem) snprintf(t, sizeof(t), "Program: external light without a cable");
  else if (stick) snprintf(t, sizeof(t), "Program: Wi-Fi relay for the M5StickS3");
  else if (solo) snprintf(t, sizeof(t), "Program: standalone CoreS3 (%s)", "beta");  // only published there so far
  else snprintf(t, sizeof(t), "Sub unit: %s", busy ? "-" : up ? "running" : "no answer");
  lbl(scr, t, up && !busy && !solo ? C_GREEN : C_DIM, &lv_font_montserrat_28, 250, 140);
  if (latest) {
    if (solo) snprintf(t, sizeof(t), "%s", bluetti_subfw_version_text());
    else snprintf(t, sizeof(t), "Program: v%d", latest);
    lbl(scr, t, C_LIGHT, &lv_font_montserrat_28, solo ? 900 : 720, 140);
  }
  if (!busy) {  // which program to write
    lv_obj_t *kb = panel(scr, 900, 50, 380, 64, 0x0C141B, C_PANEL_BD);
    lv_obj_center(lbl(kb, c3r ? SUBFW_KINDS > 4 ? "SWITCH TO STICKS3 LIGHT" : "SWITCH TO SUB UNIT" : srem ? "SWITCH TO SUB UNIT" : stick ? "SWITCH TO CORES3 RELAY" : solo ? "SWITCH TO STICKS3 RELAY" : "SWITCH TO STANDALONE", C_SKY, &lv_font_montserrat_28, 0, 0));
    clk(kb, onSubFwKind, LV_EVENT_CLICKED, nullptr);
  }

  uint32_t lc = C_SKY;
  switch (st) {
    case SUBFW_CHECKING: snprintf(t, sizeof(t), "Checking GitHub..."); break;
    case SUBFW_DOWNLOAD: snprintf(t, sizeof(t), "1/4  Downloading..."); break;
    case SUBFW_CONNECT: snprintf(t, sizeof(t), stick ? "2/4  Switching the stick to write mode..." : "2/4  Switching the CoreS3 to write mode..."); break;
    case SUBFW_ERASE: snprintf(t, sizeof(t), "3/4  Erasing...  (do not unplug)"); break;
    case SUBFW_WRITE: snprintf(t, sizeof(t), "3/4  Writing...  (do not unplug)"); break;
    case SUBFW_VERIFY: snprintf(t, sizeof(t), "4/4  Checking what was written..."); break;
    case SUBFW_DONE:
      if (srem) snprintf(t, sizeof(t), "Done. Press the stick's side button once.");
      else if (stick) snprintf(t, sizeof(t), "Done. Press the stick's side button once: it starts as a relay.");
      else if (solo) snprintf(t, sizeof(t), "Done. Press the CoreS3 reset button once if it does not start.");
      else if (up) snprintf(t, sizeof(t), "Done. The sub unit is running.");
      else snprintf(t, sizeof(t), "Written. Waiting for the CoreS3 to start...");
      lc = C_GREEN;
      break;
    case SUBFW_ERROR: snprintf(t, sizeof(t), "Error: %s", bluetti_subfw_error()); lc = C_AMBER; break;
    default:
      if (!wconn) { snprintf(t, sizeof(t), "Wi-Fi not connected (SETTINGS -> WI-FI)"); lc = C_AMBER; }
      else if (up && !solo) { snprintf(t, sizeof(t), "The sub unit is already running. No need to write."); lc = C_GREEN; }
      else if (solo) { snprintf(t, sizeof(t), "Ready to write %s.", bluetti_subfw_version_text()); lc = C_GREEN; }
      else { snprintf(t, sizeof(t), "Ready to write v%d.", latest); lc = C_GREEN; }
      break;
  }
  lbl(scr, t, lc, &lv_font_montserrat_28, 250, 205);

  if (busy) {
    lv_obj_t *track = panel(scr, 250, 265, 960, 40, C_TILE, C_TILE_BD);
    if (st == SUBFW_DOWNLOAD || st == SUBFW_WRITE) {
      g_subBar = panel(track, 0, 0, 4, 40, C_GREEN, C_GREEN);
      lv_obj_set_style_radius(g_subBar, 8, 0);
      g_subPct = lbl(scr, "0%", C_LIGHT, &lv_font_montserrat_28, 250, 320);
      subFwProgress();
    }
    lbl(scr, "If it is interrupted, just start again: the write mode cannot be erased.", C_DIM, &lv_font_montserrat_28, 250, 400);
    return;
  }

  auto button = [&](int x, int w, const char *text, uint32_t c, lv_event_cb_t cb) {
    lv_obj_t *b = panel(scr, x, 300, w, 90, 0x0C141B, cb ? c : C_GRAY);
    lv_obj_set_style_border_width(b, 2, 0);
    lv_obj_center(lbl(b, text, cb ? c : C_DIM, &lv_font_montserrat_28, 0, 0));
    if (cb) clk(b, cb, LV_EVENT_CLICKED, nullptr);
  };
  if (g_subAsk) {
    lbl(scr, c3r ? "The BLUETTI program on this CoreS3 is replaced. Write the relay?"
             : srem ? "Erases the program now on the stick. Write the light program?"
             : stick ? "Erases the door remote on the stick. Write the relay program?"
             : solo ? "Write the standalone program? Its settings on the CoreS3 stay."
                  : "Erases the program now on the CoreS3. Write the sub unit program?", C_AMBER, &lv_font_montserrat_28, 250, 250);
    button(250, 360, "YES, WRITE", C_AMBER, onSubFwYes);
    button(640, 300, "CANCEL", C_SKY, onSubFwNo);
  } else if (st != SUBFW_CHECKING) {
    button(250, 300, "CHECK", C_CYAN, wconn ? onSubFwCheck : nullptr);
    if (latest) {
      if (solo) snprintf(t, sizeof(t), "WRITE");
      else snprintf(t, sizeof(t), up ? "WRITE AGAIN" : "WRITE V%d", latest);
      button(580, 360, t, C_GREEN, wconn ? onSubFwAsk : nullptr);
    }
  }
  static const char *const help[] = {
      "Connect the CoreS3 to the Tab5 USB-A with a data cable. Any CoreS3 can be used.",
      "If it is not found: hold its reset button about 3 s until the green light comes on,",
      "then write again. If it does not start afterwards, press the reset button once.",
      "Units on the CoreS3 disconnect while it is being written."};
  static const char *const helpS[] = {
      "1. Unplug the USB dongle and connect the StickS3 to the Tab5 USB-A with a data cable.",
      "2. Hold the stick's side button about 2 s, let go when the green light blinks.",
      "3. Press WRITE. When it is done, press the side button once.",
      "4. Put the dongle back. The stick needs its own USB power."};
  static const char *const helpC[] = {
      "1. Unplug the Grove cable and the dongle from the CoreS3, wait 10 s.",
      "2. Connect the CoreS3 to the Tab5 USB-A with a data cable, then press WRITE.",
      "Not found? Hold its reset button about 3 s until the green light comes on, WRITE again.",
      "3. Then unplug the cable, put the dongle on the CoreS3 and give it power."};
  for (int i = 0; i < 4; i++) lbl(scr, c3r ? helpC[i] : srem && i == 3 ? "4. Then link it: SETTINGS > LINK TAB5s / STICKS3 > LINK A TAB5, and follow the stick's screen." : stick ? helpS[i] : help[i], C_DIM, CELL_FONT, 250, 430 + i * 34);

  lv_obj_t *back = panel(scr, 250, 610, 240, 64, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(back, onSubFwBack, nullptr);
}

// ---- PRIUS (OBD-II, hybrid battery) -- hold DEVICE ----
// 14 block voltages as bars (lowest red, highest green), SOC, spread, battery
// temperature, 12 V. Redrawn in place when the values move (about every 3 s).
static unsigned g_priusSig = 0;
static uint32_t g_priusAt = 0;
static unsigned priusSig() {
  bluetti_prius_t p;
  bluetti_obd_prius(&p);
  bluetti_obd_status_t st;
  bluetti_obd_status(&st);
  unsigned sig = (p.valid ? 1u : 0u) + st.state * 2u + (st.ready ? 16u : 0u) + (unsigned)p.soc10 * 31u +
                 (p.age_s > 10 ? (unsigned)p.age_s / 5u * 977u : 0u);
  for (int i = 0; i < BLUETTI_PRIUS_BLOCKS; i++) sig = sig * 31u + (unsigned)p.block_mv[i] + (unsigned)p.res_mohm[i];
  for (int i = 0; i < 4; i++) sig = sig * 31u + (unsigned)p.t10[i];
  sig = sig * 31u + (unsigned)(p.soc_lo + p.soc_hi * 3 + p.dl_lo * 5 + p.dl_hi * 7 + p.bt_lo * 11 + p.bt_hi * 13 +
                               p.aux_lo * 17 + p.aux_hi * 19 + p.pk_lo / 100 * 23 + p.pk_hi / 100 * 29);
  char last[64];
  int age = bluetti_remote_last(last, sizeof(last));
  unsigned rs = (unsigned)bluetti_remote_pair_left() * 7u + (age >= 0 && age < 20 ? 1u + (unsigned)strlen(last) * 3u + (unsigned)last[0] : 0u) +
                (unsigned)bluetti_remote_count() * 101u;
  bluetti_obd_car_t cr;
  bluetti_obd_car(&cr);
  unsigned cs = (cr.registered ? 1u : 0u) + (unsigned)cr.state * 2u + (cr.linked ? 16u : 0u) + (cr.cur_has_vin ? 32u : 0u);
  return (((sig * 31u + (unsigned)p.aux_mv) * 31u + 0u) * 31u + rs) * 31u + cs;
}
static void priusTick() {
  if (uiBusy() || lv_tick_elaps(g_priusAt) < 1000) return;
  if (priusSig() != g_priusSig) showPrius();
}
// "My car" line: what the Tab5 knows about the car it is talking to. Hold it to
// register this adapter (+ VIN) as mine, or to forget the registration.
static lv_obj_t *carLine(lv_obj_t *parent, int x, int y) {
  bluetti_obd_car_t c;
  bluetti_obd_car(&c);
  char b[160];
  uint32_t col = C_DIM;
  if (!c.registered) {
    if (c.linked)
      snprintf(b, sizeof(b), "MY CAR: not registered - HOLD HERE to register this one%s%s%s",
               c.cur_has_vin ? " (VIN ...." : "", c.cur_has_vin ? c.cur_tail : "", c.cur_has_vin ? ")" : " (adapter only)");
    else snprintf(b, sizeof(b), "MY CAR: not registered (wait for the adapter)");
    col = C_AMBER;
  } else {
    const char *st = c.state == 1 ? "this is my car" : c.state == 2 ? "ANOTHER CAR" :
                     c.state == 3 ? "VIN not checked (car off?) - adapter matches" : "checking";
    snprintf(b, sizeof(b), "MY CAR: adapter%s%s%s - %s   (hold to forget)", c.has_vin ? " + VIN ...." : "",
             c.has_vin ? c.reg_tail : "", "", st);
    col = c.state == 2 ? C_RED : c.state == 1 ? C_GREEN : C_DIM;
  }
  lv_obj_t *l = panel(parent, x, y, 760, 30, 0x0C141B, col);
  lv_obj_set_style_border_width(l, 2, 0);
  lv_obj_t *t = lbl(l, b, col, &lv_font_montserrat_14, 0, 0);
  lv_obj_align(t, LV_ALIGN_LEFT_MID, 8, 0);
  lv_obj_add_event_cb(l, [](lv_event_t *) {
    bluetti_obd_car_t c;
    bluetti_obd_car(&c);
    if (c.registered) bluetti_obd_car_forget();
    else bluetti_obd_car_register();
    showPrius();
  }, LV_EVENT_LONG_PRESSED, nullptr);
  return l;
}

static void showPrius() {
  g_pendingShow = showPrius;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  bluetti_obd_view(true);  // talk to the adapter while this screen is open
  g_screenTick = priusTick;
  g_priusSig = priusSig();
  g_priusAt = lv_tick_get();
  statusBar(scr);
  sidebar(scr, true);
  bluetti_prius_t p;
  bluetti_obd_prius(&p);
  bluetti_obd_status_t st;
  bluetti_obd_status(&st);
  {  // hold the title: PRIUS mode off (adapter let go, no more searching), back to DEVICE
    lv_obj_t *ttl = lbl(scr, "PRIUS HV", C_CYAN, &lv_font_montserrat_48, 250, 56);
    lv_obj_add_flag(ttl, LV_OBJ_FLAG_CLICKABLE);
    static int s_ttlHold = 0;  // a 3 s hold, not a brush: mode off is a big step
    lv_obj_add_event_cb(ttl, [](lv_event_t *) { s_ttlHold = 0; }, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(ttl, [](lv_event_t *) {
      if (++s_ttlHold == 26) {  // long press (0.4 s) + 26 repeats (~2.6 s)
        bluetti_obd_enable(false);
        showDevice();
      }
    }, LV_EVENT_LONG_PRESSED_REPEAT, nullptr);
  }
  char b[96];
  {
    {  // pocket remote: tap = pairing for 30 s, hold = forget all
      int pl = bluetti_remote_pair_left();
      uint32_t c = pl > 0 ? C_GREEN : C_DIM;
      lv_obj_t *bt = panel(scr, 810, 62, 104, 52, 0x0C141B, c);
      lv_obj_set_style_border_width(bt, 2, 0);
      lv_obj_t *t = lbl(bt, "PAIR", c, &lv_font_montserrat_28, 0, 0);
      lv_obj_center(t);
      clk(bt, [](lv_event_t *) { bluetti_remote_pair_start(); showPrius(); }, LV_EVENT_SHORT_CLICKED, nullptr);
      static int s_pairHold = 0;  // forget all remotes: a 3 s hold only
      lv_obj_add_event_cb(bt, [](lv_event_t *) { s_pairHold = 0; }, LV_EVENT_PRESSED, nullptr);
      lv_obj_add_event_cb(bt, [](lv_event_t *) {
        if (++s_pairHold == 26) { bluetti_remote_forget_all(); showPrius(); }
      }, LV_EVENT_LONG_PRESSED_REPEAT, nullptr);
    }
    const char *m = "";
    // the pocket remote's latest news wins while it is fresh (or pairing runs)
    char rm[96];
    int pl = bluetti_remote_pair_left();
    if (pl > 0) {
      snprintf(rm, sizeof(rm), "pairing %d s: hold B on the stick", pl);
      m = rm;
    } else {
      char last[64];
      int age = bluetti_remote_last(last, sizeof(last));
      if (age >= 0 && age < 20) {
        snprintf(rm, sizeof(rm), "remote: %s", last);
        m = rm;
      } else {
        snprintf(rm, sizeof(rm), "remotes: %d", bluetti_remote_count());
        m = rm;
      }
    }
    lv_obj_t *ml = lbl(scr, m, C_DIM, &lv_font_montserrat_14, 0, 0);
    lv_obj_align(ml, LV_ALIGN_TOP_RIGHT, -24, 100);
  }
  {
    static const char *const S[] = {"searching for the adapter", "connecting", "adapter OK", "adapter resting / lent to the stick"};
    const char *s = st.state >= 0 && st.state <= 3 ? S[st.state] : "?";
    bool fresh = p.valid && p.age_s >= 0 && p.age_s <= 10;
    char old[40];
    if (fresh) s = "READY - live";  // also across the 25 s link refresh
    else if (st.state == 2) {
      if (!st.ready) s = "car off";
      else if (fresh) s = "READY - live";
      else if (p.valid) { snprintf(old, sizeof(old), "READY - no reply %d s", p.age_s); s = old; }
      else s = "READY - reading";
    }
    lv_obj_t *l = lbl(scr, s, fresh ? C_GREEN : C_AMBER, &lv_font_montserrat_28, 0, 0);
    lv_obj_align(l, LV_ALIGN_TOP_RIGHT, -24, 62);
  }
  if (!p.valid && p.nblocks == 0) {  // nothing read since start-up (car off: the last drive stays shown)
    lbl(scr, "Values appear while the car is READY.", C_SKY, &lv_font_montserrat_28, 250, 160);
    lbl(scr, "Adapter: NEXAS NexLink (or another BLE ELM327) in the OBD port.", C_DIM, &lv_font_montserrat_28, 250, 210);
    lbl(scr, "BLUETTI units keep first call on the radio.", C_DIM, &lv_font_montserrat_28, 250, 250);
    carLine(scr, 250, 320);
    return;
  }
  // top tiles; H / L = highest / lowest of this drive (from READY until off,
  // kept while the car is off, started again at the next READY)
  char hs[16], ls[16];
  auto pk = [&](int lo, int hi, int div, int dec, const char *unit) {
    hs[0] = ls[0] = 0;
    if (lo > hi) return;
    snprintf(hs, sizeof(hs), "%.*f%s", dec, hi / (double)div, unit);
    snprintf(ls, sizeof(ls), "%.*f%s", dec, lo / (double)div, unit);
  };
  int delta = p.max_mv - p.min_mv;
  if (p.soc10 >= 0) snprintf(b, sizeof(b), "%d.%d%%", p.soc10 / 10, p.soc10 % 10);
  else snprintf(b, sizeof(b), "-");
  pk(p.soc_lo, p.soc_hi, 10, 1, "%");
  tilePk(scr, 232, 126, 200, 120, "SOC", b, C_GREEN, hs, ls);
  snprintf(b, sizeof(b), "%.2f V", delta / 1000.0);
  pk(p.dl_lo, p.dl_hi, 1000, 2, "");
  tilePk(scr, 442, 126, 200, 120, "DELTA", b, delta <= 200 ? C_GREEN : delta <= 400 ? C_AMBER : C_RED, hs, ls);
  int sum = 0;
  for (int i = 0; i < BLUETTI_PRIUS_BLOCKS; i++) sum += p.block_mv[i];
  snprintf(b, sizeof(b), "%.0f V", sum / 1000.0);
  pk(p.pk_lo, p.pk_hi, 1000, 0, "");
  tilePk(scr, 652, 126, 200, 120, "PACK", b, C_LIGHT, hs, ls);
  if (p.temp_valid) snprintf(b, sizeof(b), "%d C", (p.t10[1] + p.t10[2] + p.t10[3] + 15) / 30);
  else snprintf(b, sizeof(b), "-");
  pk(p.bt_lo, p.bt_hi, 10, 1, "");
  tilePk(scr, 862, 126, 200, 120, "BATT", b, C_LIGHT, hs, ls);
  if (p.aux_mv > 0) snprintf(b, sizeof(b), "%.1f V", p.aux_mv / 1000.0);
  else snprintf(b, sizeof(b), "-");
  pk(p.aux_lo, p.aux_hi, 1000, 2, "");
  tilePk(scr, 1072, 126, 196, 120, "12V", b, C_LIGHT, hs, ls);
  // bars: scale from a little under the lowest to a little over the highest
  // block, so 0.05 V differences show
  lv_obj_t *box = panel(scr, 232, 258, 1036, 452, C_PANEL, C_PANEL_BD);
  int lo = p.min_mv - 200, hi = p.max_mv + 60;
  if (hi - lo < 400) hi = lo + 400;
  const int top = 64, bot = 350;  // bar area inside the box (the MY CAR line below)
  for (int i = 0; i < BLUETTI_PRIUS_BLOCKS; i++) {
    int x = 12 + i * 73;
    int h = (int)((int64_t)(p.block_mv[i] - lo) * (bot - top) / (hi - lo));
    if (h < 6) h = 6;
    if (h > bot - top) h = bot - top;
    uint32_t col = i == p.min_i ? C_RED : i == p.max_i ? C_GREEN : C_CYAN;
    lv_obj_t *bar = panel(box, x, bot - h, 62, h, col, col);
    lv_obj_set_style_radius(bar, 3, 0);
    snprintf(b, sizeof(b), "%.2f", p.block_mv[i] / 1000.0);
    lv_obj_t *v = lbl(box, b, col, CELL_FONT, 0, 0);
    lv_obj_align_to(v, bar, LV_ALIGN_OUT_TOP_MID, 0, -4);
    snprintf(b, sizeof(b), "%d", i + 1);
    lv_obj_t *n = lbl(box, b, C_SKY, CELL_FONT, 0, 0);
    lv_obj_align_to(n, bar, LV_ALIGN_OUT_BOTTOM_MID, 0, 4);
    if (p.res_valid) {
      snprintf(b, sizeof(b), "%dm", p.res_mohm[i]);
      lv_obj_t *r = lbl(box, b, C_DIM, CELL_FONT, 0, 0);
      lv_obj_align_to(r, bar, LV_ALIGN_OUT_BOTTOM_MID, 0, 4 + CELL_FONT_H);
    }
  }
  snprintf(b, sizeof(b), "low #%d %.2f V   high #%d %.2f V%s", p.min_i + 1, p.min_mv / 1000.0, p.max_i + 1,
           p.max_mv / 1000.0, p.res_valid ? "   m = internal resistance (mOhm)" : "");
  lbl(box, b, C_DIM, &lv_font_montserrat_14, 12, 8);
  carLine(box, 12, 418);
  if (p.temp_valid) {
    snprintf(b, sizeof(b), "intake %.1f  TB1 %.1f  TB2 %.1f  TB3 %.1f C", p.t10[0] / 10.0, p.t10[1] / 10.0,
             p.t10[2] / 10.0, p.t10[3] / 10.0);
    lv_obj_t *t = lbl(box, b, C_DIM, &lv_font_montserrat_14, 0, 8);
    lv_obj_align(t, LV_ALIGN_TOP_RIGHT, -12, 8);
  }
}

// ---- standalone CoreS3s: pairing and their units over Wi-Fi ----
static void showDpc();
static void showDpcPair();
static void showPeer();
static void onChildSetOpen(lv_event_t *e);
static int g_dpcForget = -1;  // CoreS3 whose FORGET was tapped once (tap again to forget)
static unsigned g_dpcSig = 0;
static void onDpcPairTap(lv_event_t *e) {
  bluetti_dpc_pair((int)(intptr_t)lv_event_get_user_data(e));
  showDpcPair();
}
static void onDpcPairBack(lv_event_t *) {
  bluetti_dpc_pair_clear();
  showDevice();
}
static void onDpcPairShow(lv_event_t *) {
  bluetti_dpc_pair_clear();
  showDpc();
}
static void dpcPairTick() {
  if (bluetti_dpc_sig() != g_dpcSig || bluetti_dpc_pair_state() != DPC_PAIR_IDLE) {
    if (bluetti_dpc_sig() != g_dpcSig && !uiBusy()) showDpcPair();
  }
}
// ---- two Tab5s in one place: this one can be found, and the other one is found here ----
static void showPeer();
static void peerTick() {
  static int64_t at = 0;
  const int64_t now = esp_timer_get_time();
  static int was = -1;
  const int sig = bluetti_peer_phase() * 100 + bluetti_dpc_near_count();
  if (uiBusy() || (sig == was && (bluetti_peer_phase() != 1 || now - at < 3000000LL))) return;
  at = now;
  was = sig;
  showPeer();
}
static void showPeer() {
  g_pendingShow = showPeer;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_screenTick = peerTick;
  bluetti_peer_page(true);  // the main loop closes it when another screen is open
  const int ph = bluetti_peer_phase();
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "LINK A TAB5", C_CYAN, &lv_font_montserrat_48, 250, 56);
  char t[64];
  if (ph == 2) {
    snprintf(t, sizeof(t), bluetti_peer_is_stick() ? "StickS3 %s asks to be linked" : "Tab5 %s asks to be linked", bluetti_peer_from());
    lbl(scr, t, C_LIGHT, &lv_font_montserrat_28, 250, 150);
    lbl(scr, bluetti_peer_code(), C_CYAN, &lv_font_montserrat_48, 250, 220);
    lbl(scr, bluetti_peer_is_stick() ? "Is the same number on the stick?" : "Is the same number on the other Tab5?", C_LIGHT, &lv_font_montserrat_28, 250, 310);
    for (int w = 0; w < 2; w++) {
      lv_obj_t *b = panel(scr, 250 + w * 340, 390, 310, 110, w ? 0x0C141B : 0x0A3A2A, w ? C_AMBER : C_GREEN);
      lv_obj_set_style_border_width(b, 2, 0);
      lv_obj_center(lbl(b, w ? "NO" : "YES", w ? C_AMBER : C_GREEN, &lv_font_montserrat_48, 0, 0));
      clk(b, [](lv_event_t *e) { bluetti_peer_answer(lv_event_get_user_data(e) == nullptr); showPeer(); }, LV_EVENT_CLICKED, (void *)(intptr_t)w);
    }
  } else if (ph == 3 || ph == 4) {
    lbl(scr, ph == 3 ? bluetti_peer_is_stick() ? "Linked. The stick follows LIGHT on this Tab5." : "Linked. Its units appear in ALL UNITS in a moment." : "Not linked.", ph == 3 ? C_GREEN : C_AMBER, &lv_font_montserrat_28, 250, 150);
  } else {
    lbl(scr, "1. Open this page on both Tab5s\n2. Tap the other one in the list, on one of the two\n3. Compare the number and tap YES on the other", C_LIGHT, &lv_font_montserrat_28, 250, 140);
    snprintf(t, sizeof(t), "This Tab5: %s", bluetti_peer_my_id());
    lbl(scr, t, C_DIM, &lv_font_montserrat_28, 250, 280);
    int shown = 0;
    for (int i = 0; i < bluetti_dpc_near_count() && shown < 3; i++) {
      char id[8];
      int rssi = 0;
      bool reg = false;
      if (!bluetti_dpc_near_tab(i) || !bluetti_dpc_near_get(i, id, sizeof(id), &rssi, &reg)) continue;
      lv_obj_t *p = panel(scr, 250, 340 + shown * 98, 700, 86, C_TILE, C_CYAN);
      lv_obj_set_style_border_width(p, 2, 0);
      snprintf(t, sizeof(t), "Tab5 %s", id);
      lbl(p, t, C_LIGHT, &lv_font_montserrat_28, 18, 10);
      if (reg) lbl(p, "linked before - tap to link again", C_DIM, &lv_font_montserrat_20, 18, 50);
      snprintf(t, sizeof(t), "%d dBm", rssi);
      lv_obj_align(lbl(p, t, C_DIM, &lv_font_montserrat_20, 0, 0), LV_ALIGN_RIGHT_MID, -18, 0);
      clk(p, onDpcPairTap, LV_EVENT_CLICKED, (void *)(intptr_t)i);
      shown++;
    }
    if (SUBFW_KINDS > 4) lbl(scr, "StickS3: hold its big button now", C_DIM, &lv_font_montserrat_28, 620, 280);
    if (!shown) lbl(scr, "Looking for the other Tab5...", C_AMBER, &lv_font_montserrat_28, 250, 350);
  }
  lv_obj_t *back = panel(scr, 250, 640, 240, 64, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(back, onDpcPairShow, nullptr);
}
static void showDpcPair() {
  g_pendingShow = showDpcPair;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_screenTick = dpcPairTick;
  dpc_pair_t st = bluetti_dpc_pair_state();
  g_dpcSig = bluetti_dpc_sig();
  statusBar(scr);
  sidebar(scr, true);
  const bool tab = bluetti_dpc_pair_tab();
  lbl(scr, tab ? "LINK WITH A TAB5" : "CORES3 PAIRING", C_CYAN, &lv_font_montserrat_48, 250, 56);
  char t[80];
  snprintf(t, sizeof(t), "%s %s", tab ? "Tab5" : "CoreS3", bluetti_dpc_pair_id());
  lbl(scr, t, C_LIGHT, &lv_font_montserrat_28, 250, 140);
  const char *msg = "";
  uint32_t col = C_LIGHT;
  switch (st) {
    case DPC_PAIR_CONNECTING: msg = "Connecting over Bluetooth..."; break;
    case DPC_PAIR_ASKING: msg = tab ? "Compare the number with the other Tab5 and tap YES there." : "Press OK on the CoreS3 screen."; col = C_AMBER; break;
    case DPC_PAIR_DONE:
      if (tab) snprintf(t, sizeof(t), "Linked. Its units appear in ALL UNITS in a moment.");
      else snprintf(t, sizeof(t), "Registered as child %d (bluetti%d.local).", bluetti_dpc_pair_num(), bluetti_dpc_pair_num());
      msg = t;
      col = C_GREEN;
      break;
    case DPC_PAIR_REFUSED: msg = tab ? "Refused on the other Tab5." : "Refused on the CoreS3."; col = C_AMBER; break;
    case DPC_PAIR_FAILED: msg = tab ? "Could not reach the other Tab5. Open LINK A TAB5 there and try again." : "Could not reach the CoreS3. Press TAB5 on its Wi-Fi page and try again."; col = C_AMBER; break;
    case DPC_PAIR_NOTREADY: msg = tab ? "The other Tab5 is not waiting. Open LINK A TAB5 there first, then try again." : "The CoreS3 is not waiting. Press TAB5 on its Wi-Fi page first (WAITING), then try again."; col = C_AMBER; break;
    case DPC_PAIR_NOROOM: msg = "No free Bluetooth link: units take them all. One is needed. Forget a unit in DEVICE (or switch one off), then try again."; col = C_AMBER; break;
    case DPC_PAIR_FULL: msg = "4 devices are linked. Forget one first (LINKED >)."; col = C_AMBER; break;
    default: msg = ""; break;
  }
  lv_obj_t *ml = lbl(scr, msg, col, &lv_font_montserrat_28, 250, 190);
  lv_obj_set_width(ml, 1000);
  lv_label_set_long_mode(ml, LV_LABEL_LONG_WRAP);
  (void)t;
  if (tab && st == DPC_PAIR_ASKING) lbl(scr, bluetti_peer_code(), C_CYAN, &lv_font_montserrat_48, 250, 400);
  lbl(scr, tab ? "The two Tab5s speak over Bluetooth directly, without any Wi-Fi. No password is copied." : "The Tab5 links to it over Bluetooth and copies its Wi-Fi to it once. The CoreS3 works on its own too.", C_DIM,
      &lv_font_montserrat_20, 250, 330);
  lv_obj_t *back = panel(scr, 250, 640, 240, 64, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(back, onDpcPairBack, nullptr);
  if (st == DPC_PAIR_DONE) {
    lv_obj_t *go = panel(scr, 520, 640, 360, 64, 0x082630, C_CYAN);
    lv_obj_set_style_border_width(go, 2, 0);
    lv_obj_center(lbl(go, "LINKED DEVICES >", C_CYAN, &lv_font_montserrat_28, 0, 0));
    clk(go, onDpcPairShow, LV_EVENT_CLICKED, nullptr);
  }
}

static void onDpcSwitch(lv_event_t *e) {
  int v = (int)(intptr_t)lv_event_get_user_data(e);  // k*10000 + st*100 + ac*10 + on
  bluetti_dpc_switch(v / 10000, (v / 100) % 100, (v / 10) % 10, v % 10);
  showDpc();
}
static void onDpcForget(lv_event_t *e) {
  int k = (int)(intptr_t)lv_event_get_user_data(e);
  if (g_dpcForget == k) {
    if (k >= 50) bluetti_peer_stick_forget(k - 50);
    else bluetti_dpc_forget(k);
    g_dpcForget = -1;
  } else {
    g_dpcForget = k;
  }
  showDpc();
}
static void onDpcOpen(lv_event_t *) {
  g_dpcForget = -1;
  showDpc();
}
static void onDpcDevice(lv_event_t *) { showDevice(); }
static void dpcTick() {
  if (bluetti_dpc_sig() != g_dpcSig && !uiBusy()) showDpc();
}
static void showDpc() {
  g_pendingShow = showDpc;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_screenTick = dpcTick;
  g_dpcSig = bluetti_dpc_sig();
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "LINKED DEVICES", C_CYAN, &lv_font_montserrat_48, 250, 56);
  lbl(scr, "other Tab5s, StickS3 lights and standalone CoreS3s, over Bluetooth", C_DIM, &lv_font_montserrat_14, 250, 118);
  const char *sm = bluetti_dpc_switch_msg();
  if (sm[0]) lbl(scr, sm, C_DIM, &lv_font_montserrat_20, 760, 74);
  lv_obj_t *box = lv_obj_create(scr);
  lv_obj_set_pos(box, 250, 140);
  lv_obj_set_size(box, 1000, 490);
  lv_obj_set_style_bg_opa(box, 0, 0);
  lv_obj_set_style_border_width(box, 0, 0);
  lv_obj_set_style_pad_all(box, 0, 0);
  lv_obj_set_style_radius(box, 0, 0);
  lv_obj_set_scroll_dir(box, LV_DIR_VER);
  int nc = bluetti_dpc_count();
  int y = 0;
  for (int i = 0; i < bluetti_peer_sticks(); i++) {  // StickS3 remotes
    bool ln = false;
    char h[48];
    snprintf(h, sizeof(h), "StickS3 %s", bluetti_peer_stick(i, &ln));
    lbl(box, h, C_LIGHT, &lv_font_montserrat_28, 0, y + 6);
    lbl(box, ln ? "Bluetooth" : "not in reach", ln ? C_GREEN : C_AMBER, &lv_font_montserrat_20, 420, y + 12);
    lv_obj_t *fg = panel(box, 820, y, 170, 48, 0x0C141B, g_dpcForget == 50 + i ? C_AMBER : C_PANEL_BD);
    lv_obj_center(lbl(fg, g_dpcForget == 50 + i ? "TAP AGAIN" : "FORGET", g_dpcForget == 50 + i ? C_AMBER : C_DIM, &lv_font_montserrat_20, 0, 0));
    clk(fg, onDpcForget, LV_EVENT_CLICKED, (void *)(intptr_t)(50 + i));
    y += 64;
  }
  if (nc == 0 && !bluetti_peer_sticks())
    lbl(box, "Nothing linked yet.\nTab5: LINK A TAB5 below, on both.\nCoreS3: Wi-Fi > TAB5 on it, then tap it in DEVICE > NEARBY.", C_DIM,
        &lv_font_montserrat_20, 0, 10);
  for (int k = 0; k < nc; k++) {
    dpc_net_t net = bluetti_dpc_net(k);
    bool on = net == DPC_NET_BLE || net == DPC_NET_WIFI;
    char h[96];
    const bool tab = bluetti_dpc_is_tab(k);
    if (tab) snprintf(h, sizeof(h), "Tab5 %s  %s", bluetti_dpc_tag(k), bluetti_dpc_id(k));
    else if (bluetti_dpc_num(k) > 0) snprintf(h, sizeof(h), "CoreS3 %d  (bluetti%d)", bluetti_dpc_num(k), bluetti_dpc_num(k));
    else snprintf(h, sizeof(h), "CoreS3 %s", bluetti_dpc_id(k));
    lbl(box, h, C_LIGHT, &lv_font_montserrat_28, 0, y + 6);
    char ns[48];
    if (net == DPC_NET_BLE) snprintf(ns, sizeof(ns), "Bluetooth");
    else if (net == DPC_NET_WIFI) snprintf(ns, sizeof(ns), "Wi-Fi %s", bluetti_dpc_ip(k));
    else if (net == DPC_NET_REPAIR) snprintf(ns, sizeof(ns), tab ? "link it again" : "pair it again (DEVICE > NEARBY)");
    else if (net == DPC_NET_UNSEEN) snprintf(ns, sizeof(ns), "not in reach");
    else snprintf(ns, sizeof(ns), "looking...");
    lbl(box, ns, on ? C_GREEN : C_AMBER, &lv_font_montserrat_20, 420, y + 12);
    if (net == DPC_NET_BLE && !tab) {  // its own settings, over the link
      lv_obj_t *sb = panel(box, 640, y, 170, 48, 0x082630, C_CYAN);
      lv_obj_center(lbl(sb, "SETTINGS >", C_CYAN, &lv_font_montserrat_20, 0, 0));
      clk(sb, onChildSetOpen, LV_EVENT_CLICKED, (void *)(intptr_t)k);
    }
    lv_obj_t *fg = panel(box, 820, y, 170, 48, 0x0C141B, g_dpcForget == k ? C_AMBER : C_PANEL_BD);
    lv_obj_center(lbl(fg, g_dpcForget == k ? "TAP AGAIN" : "FORGET", g_dpcForget == k ? C_AMBER : C_DIM,
                      &lv_font_montserrat_20, 0, 0));
    clk(fg, onDpcForget, LV_EVENT_CLICKED, (void *)(intptr_t)k);
    y += 58;
    dpc_unit_t u[DPC_UNITS];
    int nu = on ? bluetti_dpc_units(k, u, DPC_UNITS) : 0;
    if (on && nu == 0) {
      lbl(box, tab ? "no unit is connected to that Tab5" : "no units registered on this CoreS3", C_DIM, &lv_font_montserrat_20, 20, y);
      y += 40;
    }
    for (int j = 0; j < nu; j++) {
      const dpc_unit_t &x = u[j];
      lv_obj_t *c = panel(box, 0, y, 990, 110, C_TILE, x.connected ? C_CYAN : C_TILE_BD);
      char t[64];
      snprintf(t, sizeof(t), "%d  %s", x.st, x.model[0] ? x.model : "?");
      lbl(c, t, C_LIGHT, &lv_font_montserrat_28, 16, 8);
      if (!x.connected) {
        lbl(c, "not connected", C_DIM, &lv_font_montserrat_20, 16, 60);
      } else {
        snprintf(t, sizeof(t), "%d%%", x.soc);
        lbl(c, t, C_CYAN, &lv_font_montserrat_48, 300, 20);
        snprintf(t, sizeof(t), "IN %d W", x.acIn + x.dcIn);
        lbl(c, t, C_GREEN, &lv_font_montserrat_20, 16, 52);
        snprintf(t, sizeof(t), "OUT %d W", x.acOut + x.dcOut);
        lbl(c, t, C_AMBER, &lv_font_montserrat_20, 16, 78);
        for (int w = 0; w < 2; w++) {  // AC, DC
          int on = w == 0 ? x.ac : x.dc;
          if (on < 0) continue;
          lv_obj_t *b = panel(c, 560 + w * 210, 18, 190, 74, on ? 0x0A3A2A : 0x0C141B, on ? C_GREEN : C_PANEL_BD);
          lv_obj_set_style_border_width(b, 2, 0);
          lv_obj_center(lbl(b, w == 0 ? (on ? "AC ON" : "AC OFF") : (on ? "DC ON" : "DC OFF"), on ? C_GREEN : C_DIM,
                            &lv_font_montserrat_28, 0, 0));
          clk(b, onDpcSwitch, LV_EVENT_CLICKED, (void *)(intptr_t)(k * 10000 + x.st * 100 + (w == 0 ? 10 : 0) + (on ? 0 : 1)));
        }
      }
      y += 122;
    }
    y += 16;
  }
  lv_obj_t *back = panel(scr, 250, 650, 240, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(back, onBack, nullptr);
  lv_obj_t *dv = panel(scr, 510, 650, 300, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(dv, "DEVICE >", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(dv, onDpcDevice, nullptr);
  lv_obj_t *lt = panel(scr, 830, 650, 420, 60, 0x082630, C_CYAN);
  lv_obj_set_style_border_width(lt, 2, 0);
  lv_obj_center(lbl(lt, "LINK A TAB5 >", C_CYAN, &lv_font_montserrat_28, 0, 0));
  clk(lt, [](lv_event_t *) { showPeer(); }, LV_EVENT_CLICKED, nullptr);
}

// ---- a CoreS3 child's own settings, from the Tab5's screen ----
static int g_csK = -1;           // which child
static unsigned g_csSig = 0;
static int g_csDel = -1;         // unit whose DELETE was tapped once
static void showChildSet();
static void showChildNear();
static void urlEnc(const char *in, char *out, int n) {
  int o = 0;
  for (const unsigned char *p = (const unsigned char *)in; *p && o < n - 4; p++) {
    if (isalnum(*p) || *p == '-' || *p == '_' || *p == '.' || *p == '~') out[o++] = (char)*p;
    else o += snprintf(out + o, n - o, "%%%02X", *p);
  }
  out[o] = 0;
}
static void csSend(const char *path) {
  if (!bluetti_dpc_cmd(g_csK, path)) bluetti_sound_error();
  else bluetti_sound_tap();
  showChildSet();
}
static void onCsUi(lv_event_t *e) {  // which * 10 + next value
  int v = (int)(intptr_t)lv_event_get_user_data(e);
  static const char *const key[4] = {"lang", "look", "touch", "bright"};
  char p[48];
  snprintf(p, sizeof(p), "/api/setui?%s=%d", key[v / 10], v % 10);
  csSend(p);
}
static void onCsVol(lv_event_t *e) {
  char p[40];
  snprintf(p, sizeof(p), "/api/setui?vol=%d", (int)(intptr_t)lv_event_get_user_data(e));
  csSend(p);
}
static void onCsCopyWifi(lv_event_t *) {
  char s1[100], p1[200], s2[100], p2[200];
  urlEnc(bluetti_wifi_saved(0), s1, sizeof(s1));
  urlEnc(bluetti_wifi_saved_pass(0), p1, sizeof(p1));
  urlEnc(bluetti_wifi_saved(1), s2, sizeof(s2));
  urlEnc(bluetti_wifi_saved_pass(1), p2, sizeof(p2));
  static char path[320];
  int n = snprintf(path, sizeof(path), "/api/setwifi?s1=%s&p1=%s&s2=%s&p2=%s&pref=%d", s1, p1, s2, p2, bluetti_wifi_mode_child());
  if (n >= (int)sizeof(path) || (!s1[0] && !s2[0])) { bluetti_sound_error(); return; }
  csSend(path);
}
static void onCsCopyLog(lv_event_t *) {
  char nick[32] = "", enc[100];
  bluetti_logsend_nick(nick, sizeof(nick));
  urlEnc(nick, enc, sizeof(enc));
  char p[140];
  snprintf(p, sizeof(p), "/api/setlog?nick=%s&auto=%d", enc, bluetti_logsend_auto() ? 1 : 0);
  csSend(p);
}
static void onCsSb(lv_event_t *e) {  // st * 1000 + ac(1)/dc(0) * 100 + new watts
  int v = (int)(intptr_t)lv_event_get_user_data(e);
  char p[48];
  snprintf(p, sizeof(p), "/api/setsb?st=%d&%s=%d", v / 1000, (v / 100) % 10 ? "ac" : "dc", v % 100);
  csSend(p);
}
static void onCsDel(lv_event_t *e) {
  int st = (int)(intptr_t)lv_event_get_user_data(e);
  if (g_csDel != st) {
    g_csDel = st;
    showChildSet();
    return;
  }
  g_csDel = -1;
  char p[32];
  snprintf(p, sizeof(p), "/api/del?st=%d", st);
  csSend(p);
}
static bool g_csFw = false;  // UPDATE was tapped once
static void onCsFw(lv_event_t *) {  // the child loads its newest program itself (its Wi-Fi comes on for it)
  if (!g_csFw) {
    g_csFw = true;
    showChildSet();
    return;
  }
  g_csFw = false;
  csSend("/api/fw?a=apply");
}
static void onCsAdd(lv_event_t *) { showChildNear(); }
static void onCsBack(lv_event_t *) { showDpc(); }
static void onChildSetOpen(lv_event_t *e) {
  g_csK = (int)(intptr_t)lv_event_get_user_data(e);
  g_csDel = -1;
  g_csFw = false;
  bluetti_dpc_cfg_request(g_csK);
  showChildSet();
}
static void childSetTick() {
  if (bluetti_dpc_sig() != g_csSig && !uiBusy()) showChildSet();
}
static lv_obj_t *csBtn(lv_obj_t *p, int x, int y, int w, int h, const char *t, uint32_t col, lv_event_cb_t cb, int v) {
  lv_obj_t *b = panel(p, x, y, w, h, 0x0C141B, col);
  lv_obj_set_style_border_width(b, 2, 0);
  lv_obj_center(lbl(b, t, col, &lv_font_montserrat_20, 0, 0));
  clk(b, cb, LV_EVENT_CLICKED, (void *)(intptr_t)v);
  return b;
}
static void showChildSet() {
  g_pendingShow = showChildSet;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_screenTick = childSetTick;
  g_csSig = bluetti_dpc_sig();
  statusBar(scr);
  sidebar(scr, true);
  int k = g_csK;
  char t[160];
  snprintf(t, sizeof(t), "CHILD %d SETTINGS", bluetti_dpc_num(k));
  lbl(scr, t, C_CYAN, &lv_font_montserrat_48, 250, 56);
  const char *m = bluetti_dpc_switch_msg();
  if (m[0]) lbl(scr, m, C_DIM, &lv_font_montserrat_20, 820, 74);
  lv_obj_t *back = panel(scr, 1040, 650, 200, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(back, onCsBack, nullptr);
  dpc_cfg_t c;
  if (bluetti_dpc_net(k) != DPC_NET_BLE) {
    lbl(scr, "Needs the Bluetooth link to the child (CORES3 UNITS shows it).", C_AMBER, &lv_font_montserrat_28, 250, 160);
    return;
  }
  if (!bluetti_dpc_cfg(k, &c)) {
    lbl(scr, "reading from the CoreS3...", C_AMBER, &lv_font_montserrat_28, 250, 160);
    return;
  }
  csBtn(scr, 250, 650, 420, 60, g_csFw ? "SURE? ITS UNITS PAUSE 3 MIN" : "UPDATE THE CORES3 (WI-FI)", g_csFw ? C_AMBER : C_SKY, onCsFw, 0);
  snprintf(t, sizeof(t), "now %s", bluetti_dpc_version(k));
  lbl(scr, t, C_DIM, &lv_font_montserrat_20, 690, 668);
  // display
  lbl(scr, "DISPLAY", C_DIM, &lv_font_montserrat_20, 250, 124);
  static const char *const LANG[2] = {"JAPANESE", "ENGLISH"};
  static const char *const LOOK[3] = {"COLOR: STANDARD", "COLOR: BRIGHT", "COLOR: LIGHT"};
  static const char *const TOUCH[3] = {"TOUCH: NORMAL", "TOUCH: LOWER", "TOUCH: LOWEST"};
  static const char *const BRIGHT[3] = {"BRIGHT: AUTO", "BRIGHT: HIGH", "BRIGHT: LOW"};
  csBtn(scr, 250, 152, 186, 56, LANG[c.lang & 1], C_SKY, onCsUi, 0 * 10 + (c.lang ? 0 : 1));
  csBtn(scr, 446, 152, 186, 56, LOOK[c.look % 3], C_SKY, onCsUi, 1 * 10 + (c.look + 1) % 3);
  csBtn(scr, 642, 152, 186, 56, TOUCH[c.touch % 3], C_SKY, onCsUi, 2 * 10 + (c.touch + 1) % 3);
  csBtn(scr, 838, 152, 186, 56, BRIGHT[c.bright % 3], C_SKY, onCsUi, 3 * 10 + (c.bright + 1) % 3);
  if (c.vol >= 0) {  // sound volume 0-10 (CoreS3 2026-12-23a and later)
    csBtn(scr, 1034, 152, 50, 56, "-", C_SKY, onCsVol, c.vol > 0 ? c.vol - 1 : 0);
    snprintf(t, sizeof(t), c.vol ? "VOL %d" : "MUTE", c.vol);
    lv_obj_t *vl = lbl(scr, t, C_LIGHT, &lv_font_montserrat_20, 1084, 168);
    lv_obj_update_layout(vl);
    lv_obj_set_x(vl, 1084 + (90 - lv_obj_get_width(vl)) / 2);
    csBtn(scr, 1174, 152, 50, 56, "+", C_SKY, onCsVol, c.vol < 10 ? c.vol + 1 : 10);
  }
  // copy from this Tab5
  lbl(scr, "COPY FROM THIS TAB5", C_DIM, &lv_font_montserrat_20, 250, 222);
  csBtn(scr, 250, 250, 480, 56, "WI-FI", C_GREEN, onCsCopyWifi, 0);
  csBtn(scr, 744, 250, 480, 56, "LOG NAME / AUTO SEND", C_GREEN, onCsCopyLog, 0);
  snprintf(t, sizeof(t), "now: %s%s%s   log: %s%s", c.ssid1[0] ? c.ssid1 : "-", c.ssid2[0] ? " / " : "", c.ssid2,
           c.nick[0] ? c.nick : "-", c.autoSend ? " (auto)" : "");
  lbl(scr, t, C_DIM, &lv_font_montserrat_14, 250, 312);
  // units
  snprintf(t, sizeof(t), "UNITS  %d / %d", c.nu, c.limit);
  lbl(scr, t, C_DIM, &lv_font_montserrat_20, 250, 340);
  lv_obj_t *box = lv_obj_create(scr);
  lv_obj_set_pos(box, 250, 368);
  lv_obj_set_size(box, 990, 274);
  lv_obj_set_style_bg_opa(box, 0, 0);
  lv_obj_set_style_border_width(box, 0, 0);
  lv_obj_set_style_pad_all(box, 0, 0);
  lv_obj_set_scroll_dir(box, LV_DIR_VER);
  int y = 0;
  for (int j = 0; j < c.nu; j++) {
    const dpc_cfg_unit_t &u = c.u[j];
    lv_obj_t *r = panel(box, 0, y, 970, 60, C_TILE, C_TILE_BD);
    snprintf(t, sizeof(t), "%d  %.16s", u.st, u.name);
    lbl(r, t, C_LIGHT, &lv_font_montserrat_20, 10, 18);
    snprintf(t, sizeof(t), "%d Wh", u.cap);
    lbl(r, t, C_DIM, &lv_font_montserrat_20, 250, 18);
    snprintf(t, sizeof(t), "STANDBY AC %d W", u.sbac);
    lbl(r, t, C_DIM, &lv_font_montserrat_20, 360, 18);
    csBtn(r, 560, 8, 44, 44, "-", C_SKY, onCsSb, u.st * 1000 + 100 + (u.sbac > 0 ? u.sbac - 1 : 0));
    csBtn(r, 608, 8, 44, 44, "+", C_SKY, onCsSb, u.st * 1000 + 100 + (u.sbac < 99 ? u.sbac + 1 : 99));
    snprintf(t, sizeof(t), "DC %d W", u.sbdc);
    lbl(r, t, C_DIM, &lv_font_montserrat_20, 670, 18);
    csBtn(r, 760, 8, 44, 44, "-", C_SKY, onCsSb, u.st * 1000 + (u.sbdc > 0 ? u.sbdc - 1 : 0));
    csBtn(r, 808, 8, 44, 44, "+", C_SKY, onCsSb, u.st * 1000 + (u.sbdc < 99 ? u.sbdc + 1 : 99));
    csBtn(r, 862, 8, 100, 44, g_csDel == u.st ? "SURE?" : "DELETE", g_csDel == u.st ? C_AMBER : C_DIM, onCsDel, u.st);
    y += 68;
  }
  if (c.nu < c.limit) csBtn(box, 0, y, 300, 56, "+ ADD A UNIT", C_CYAN, onCsAdd, 0);
}

// the child's NEARBY list: tap to register on the child
static void onCnReg(lv_event_t *e) {
  int i = (int)(intptr_t)lv_event_get_user_data(e);
  dpc_near_t n;
  if (!bluetti_dpc_near_list(g_csK, &n) || i >= n.n) return;
  char enc[64], p[96];
  urlEnc(n.addr[i], enc, sizeof(enc));
  snprintf(p, sizeof(p), "/api/reg?addr=%s", enc);
  if (!bluetti_dpc_cmd(g_csK, p)) bluetti_sound_error();
  else bluetti_sound_tap();
  showChildSet();
}
static void onCnBack(lv_event_t *) { showChildSet(); }
static int64_t g_cnAskAt = 0;
static void cnTick() {
  if (esp_timer_get_time() - g_cnAskAt > 3000000LL) {
    g_cnAskAt = esp_timer_get_time();
    bluetti_dpc_near_request(g_csK);
  }
  if (bluetti_dpc_sig() != g_csSig && !uiBusy()) showChildNear();
}
static void showChildNear() {
  g_pendingShow = showChildNear;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_screenTick = cnTick;
  g_csSig = bluetti_dpc_sig();
  statusBar(scr);
  sidebar(scr, true);
  char t[64];
  snprintf(t, sizeof(t), "CHILD %d: ADD A UNIT", bluetti_dpc_num(g_csK));
  lbl(scr, t, C_CYAN, &lv_font_montserrat_48, 250, 56);
  lbl(scr, "units the child hears (tap to register on it)", C_DIM, &lv_font_montserrat_20, 250, 118);
  lv_obj_t *back = panel(scr, 1040, 650, 200, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(back, onCnBack, nullptr);
  dpc_near_t n;
  if (!bluetti_dpc_near_list(g_csK, &n)) {
    if (!g_cnAskAt || esp_timer_get_time() - g_cnAskAt > 3000000LL) {
      g_cnAskAt = esp_timer_get_time();
      bluetti_dpc_near_request(g_csK);
    }
    lbl(scr, "scanning...", C_DIM, &lv_font_montserrat_28, 250, 170);
    return;
  }
  if (n.full) lbl(scr, "The child is full. Delete a unit first.", C_AMBER, &lv_font_montserrat_28, 250, 150);
  if (n.n == 0) lbl(scr, "scanning...", C_DIM, &lv_font_montserrat_28, 250, 200);
  for (int i = 0; i < n.n; i++) {
    lv_obj_t *p = panel(scr, 250, 190 + i * 56, 760, 48, C_TILE, C_CYAN);
    lv_obj_set_style_border_width(p, 2, 0);
    snprintf(t, sizeof(t), "%.20s   %d dBm", n.name[i], n.rssi[i]);
    lbl(p, t, C_LIGHT, &lv_font_montserrat_20, 14, 12);
    lv_obj_t *a = lbl(p, "+ ADD", C_CYAN, &lv_font_montserrat_20, 0, 0);
    lv_obj_align(a, LV_ALIGN_RIGHT_MID, -14, 0);
    if (!n.full) clk(p, onCnReg, LV_EVENT_CLICKED, (void *)(intptr_t)i);
  }
}

static void showDevice() {
  g_pendingShow = showDevice;
  if (g_pwAsk >= 0) {  // just registered: go straight to the password entry when it needs one
    if (!bluetti_ble_slot_valid(g_pwAsk)) g_pwAsk = -1;
    else if (bluetti_ble_slot_locked(g_pwAsk)) { g_slotEdit = g_pwAsk; g_pwAsk = -1; openPw(); return; }
  }
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_liveSub = showDevice;  // auto-refresh as links connect / nearby appear
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "DEVICE", C_CYAN, &lv_font_montserrat_48, 250, 56);

  // left column: registered slots (tap to configure)
  char rt[40];
  snprintf(rt, sizeof(rt), "REGISTERED  %d / %d   (scroll for more)", bluetti_ble_unit_count(), BLUETTI_MAX_UNITS);
  lbl(scr, rt, C_DIM, &lv_font_montserrat_14, 250, 118);
  lv_obj_t *reg = lv_obj_create(scr);
  lv_obj_set_pos(reg, 250, 140);
  lv_obj_set_size(reg, 500, 514);
  lv_obj_set_style_bg_opa(reg, 0, 0);
  lv_obj_set_style_border_width(reg, 0, 0);
  lv_obj_set_style_pad_all(reg, 0, 0);
  lv_obj_set_style_radius(reg, 0, 0);
  lv_obj_set_scroll_dir(reg, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(reg, LV_SCROLLBAR_MODE_AUTO);
  lv_obj_add_event_cb(reg, onDevScroll, LV_EVENT_SCROLL, reg);  // track the scroll position
  const bool room = roomForUnit();
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    lv_obj_t *p = panel(reg, 0, i * 129, 480, 118, C_TILE, i == cur ? C_CYAN : C_TILE_BD);
    lv_obj_set_style_border_width(p, i == cur ? 2 : 1, 0);
    char hdr[16];
    snprintf(hdr, sizeof(hdr), "Unit %d", i + 1);
    lbl(p, hdr, C_LIGHT, &lv_font_montserrat_28, 20, 18);
    if (!bluetti_ble_slot_valid(i)) {
      lbl(p, "- empty -", C_DIM, &lv_font_montserrat_28, 150, 18);
      lbl(p, room ? "tap a unit on the right to add it" : fullWhy(), C_DIM, &lv_font_montserrat_14, 20, 74);
      continue;
    }
    bluetti_live_t L;
    bluetti_ble_get_live(i, &L);
    char md[24];
    snprintf(md, sizeof(md), "%.20s", L.model[0] ? L.model : "...");
    lbl(p, md, C_SKY, &lv_font_montserrat_28, 150, 18);
    bool busy = !L.connected && !L.locked && bluetti_ble_slot_connfail(i) >= CONNFAIL_HINT;
    lbl(p, L.locked ? "ENTER PASSWORD" : L.connected ? "CONNECTED" : busy ? "BUSY?" : "CONNECTING", L.connected ? C_GREEN : C_AMBER,
        &lv_font_montserrat_28, 20, 64);
    if (busy)  // many refused / unanswered connects: something else holds the unit's one Bluetooth link
      lbl(p, "Another device may hold it (Display1, Charger 1, app). Or switch its Bluetooth off and on (AORA300: P06).",
          C_AMBER, &lv_font_montserrat_14, 20, 98);
    if (L.connected) {
      char s[24];
      snprintf(s, sizeof(s), "SOC %d%%", L.soc);
      lbl(p, s, C_LIGHT, &lv_font_montserrat_28, 222, 64);
    }
    // which radio carries it: large, on the status row (was a small note top right)
    if (int via = bluetti_ble_slot_via(i)) {
      lv_obj_t *vl = lbl(p, via == 2 ? bluetti_relay_is_dongle() ? "USB" : "CoreS3" : "Tab5", via == 2 ? C_SKY : C_LIGHT, &lv_font_montserrat_28, 0, 0);
      lv_obj_align(vl, LV_ALIGN_TOP_RIGHT, -16, 64);
    }
    lv_obj_t *gear = lbl(p, "SETTINGS >", C_SKY, &lv_font_montserrat_14, 0, 0);
    lv_obj_align(gear, LV_ALIGN_TOP_RIGHT, -16, 8);
    clk(p, onSlotOpen, LV_EVENT_CLICKED, (void *)(intptr_t)i);
  }
  lv_obj_update_layout(reg);                      // content height known
  lv_obj_scroll_to_y(reg, g_devScrollY, LV_ANIM_OFF);  // keep the scroll across redraws

  // right column: nearby devices (tap to register)
  if (!bluetti_relay_up()) {  // standalone CoreS3s (the sub unit's ADD button takes this place when it is on)
    lv_obj_t *cb = panel(scr, 930, 62, 150, 92, 0x082630, C_SKY);
    lv_obj_set_style_border_width(cb, 2, 0);
    lv_obj_center(lbl(cb, "LINKED >", C_SKY, &lv_font_montserrat_20, 0, 0));
    clk(cb, onDpcOpen, LV_EVENT_CLICKED, nullptr);
  }
  lbl(scr, "NEARBY\n(tap to register)", C_DIM, &lv_font_montserrat_20, 770, 86);
  lv_obj_t *rf = panel(scr, 1090, 62, 150, 92, 0x082630, C_CYAN);
  lv_obj_set_style_border_width(rf, 2, 0);
  lv_obj_t *rfl = lbl(rf, "RESCAN", C_CYAN, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(rfl);
  clk(rf, onDeviceRefresh, LV_EVENT_CLICKED, nullptr);
  if (bluetti_relay_up()) {  // which radio the next added unit uses
    lv_obj_t *ar = panel(scr, 930, 62, 150, 92, 0x082630, C_SKY);
    lv_obj_set_style_border_width(ar, 2, 0);
    lv_obj_t *arl = lbl(ar, g_addRoute == BT_ROUTE_TAB5 ? "ADD: TAB5" : g_addRoute == BT_ROUTE_CORES3 ? bluetti_relay_is_dongle() ? "ADD: USB" : "ADD: CORES3" : "ADD: AUTO",
                        C_SKY, &lv_font_montserrat_20, 0, 0);
    lv_obj_center(arl);
    clk(ar, onAddRoute, LV_EVENT_CLICKED, nullptr);
  }

  if (g_devFull)
    lbl(scr, bluetti_relay_up() ? "All slots are in use. Forget a unit first." : bluetti_c6_links() < 8 ? "Full. More units need the CoreS3 sub unit or the C6 update." : "Full. Units 9-13 need the CoreS3 sub unit on USB-A.",
        C_AMBER, &lv_font_montserrat_14, 470, 84);
  lv_obj_t *near = lv_obj_create(scr);
  lv_obj_set_pos(near, 770, 162);
  lv_obj_set_size(near, 486, 494);
  lv_obj_set_style_bg_opa(near, 0, 0);
  lv_obj_set_style_border_width(near, 0, 0);
  lv_obj_set_style_pad_all(near, 0, 0);
  lv_obj_set_style_radius(near, 0, 0);
  lv_obj_set_scroll_dir(near, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(near, LV_SCROLLBAR_MODE_AUTO);
  int n = bluetti_ble_nearby_count();
  int nd = bluetti_dpc_near_count();
  if (n == 0 && nd == 0) lbl(scr, "scanning...", C_DIM, &lv_font_montserrat_28, 770, 210);
  int shown = 0;
  for (int i = 0; i < nd && shown < 3; i++) {  // standalone CoreS3s waiting to be paired
    char id[8];
    int rssi = 0;
    bool reg = false;
    if (!bluetti_dpc_near_get(i, id, sizeof(id), &rssi, &reg)) continue;
    if (reg) {  // registered and working (Bluetooth or Wi-Fi): it lives in CORES3 >, not here
      bool working = false;
      for (int k = 0; k < bluetti_dpc_count(); k++)
        if (strcmp(bluetti_dpc_id(k), id) == 0) {
          dpc_net_t nt = bluetti_dpc_net(k);
          working = nt == DPC_NET_BLE || nt == DPC_NET_WIFI;
        }
      if (working) continue;
    }
    lv_obj_t *p = panel(near, 0, shown * 100, 470, 88, C_TILE, C_SKY);
    lv_obj_set_style_border_width(p, 2, 0);
    char t[32];
    snprintf(t, sizeof(t), "%s %s", bluetti_dpc_near_tab(i) ? "Tab5" : "CoreS3", id);
    lbl(p, t, C_LIGHT, &lv_font_montserrat_28, 18, 10);
    lbl(p, reg ? "registered - tap to register again" : bluetti_dpc_near_tab(i) ? "another Tab5" : "standalone CoreS3", C_DIM, &lv_font_montserrat_20, 18, 52);
    snprintf(t, sizeof(t), "%d dBm", rssi);
    lv_obj_t *rl = lbl(p, t, C_DIM, &lv_font_montserrat_20, 0, 0);
    lv_obj_align(rl, LV_ALIGN_BOTTOM_RIGHT, -18, -12);
    lv_obj_t *add = lbl(p, reg ? "SEND" : "+ ADD", C_SKY, &lv_font_montserrat_28, 0, 0);
    lv_obj_align(add, LV_ALIGN_TOP_RIGHT, -18, 10);
    clk(p, onDpcPairTap, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    shown++;
  }
  // At most 12 rows: each row is several LVGL objects, and 24 of them on top
  // of the rest ran LVGL's memory pool dry after hours with 8 units (hang).
  for (int pass = 0; pass < 2; pass++)  // units that can be added first
  for (int i = 0; i < n && shown < 12; i++) {
    char mac[24], name[24];
    int rssi = 0, inUse = -1;
    bool reg = false;
    if (!bluetti_ble_nearby_get(i, mac, sizeof(mac), name, sizeof(name), &rssi, &reg, &inUse)) continue;
    if (reg != (pass == 1)) continue;
    lv_obj_t *p = panel(near, 0, shown * 100, 470, 88, reg ? 0x0A1016 : C_TILE, reg ? C_TILE_BD : C_CYAN);
    lv_obj_set_style_border_width(p, reg ? 1 : 2, 0);
    lbl(p, name, reg ? C_DIM : C_LIGHT, &lv_font_montserrat_28, 18, 10);
    lbl(p, mac, C_DIM, &lv_font_montserrat_20, 18, 52);
    char rs[24];
    static const char *const byS[4] = {"", "T5  ", "S3  ", "T5+S3  "}, *const byU[4] = {"", "T5  ", "USB  ", "T5+USB  "};  // who hears it
    const char *const *by = bluetti_relay_is_dongle() ? byU : byS;
    snprintf(rs, sizeof(rs), "%s%d dBm", bluetti_relay_up() ? by[bluetti_ble_nearby_via(i) & 3] : "", rssi);
    lv_obj_t *rl = lbl(p, rs, C_DIM, &lv_font_montserrat_20, 0, 0);
    lv_obj_align(rl, LV_ALIGN_BOTTOM_RIGHT, -18, -12);
    if (reg) {
      lv_obj_t *ok = lbl(p, "registered", C_GREEN, &lv_font_montserrat_20, 0, 0);
      lv_obj_align(ok, LV_ALIGN_TOP_RIGHT, -18, 14);
    } else {
      lv_obj_t *add = lbl(p, "+ ADD", C_CYAN, &lv_font_montserrat_28, 0, 0);
      lv_obj_align(add, LV_ALIGN_TOP_RIGHT, -18, 10);
      clk(p, onRegisterNearby, LV_EVENT_CLICKED, (void *)(intptr_t)i);
      // station already bonded to another client (advert prefix bit15) -> warn before adding
      if (inUse == 1) lbl(p, "IN USE", C_AMBER, &lv_font_montserrat_14, 250, 52);
    }
    shown++;
  }
  lv_obj_update_layout(near);
  lv_obj_scroll_to_y(near, g_nearScrollY, LV_ANIM_OFF);
  lv_obj_add_event_cb(near, onNearScroll, LV_EVENT_SCROLL, near);

  lv_obj_t *back = panel(scr, 250, 668, 200, 50, 0x0C141B, C_PANEL_BD);
  lv_obj_t *bl = lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(bl);
  clkFast(back, onBack, nullptr);

  // CoreS3 sub unit (USB-A): state, and which side AUTO units use first
  {
    bool up = bluetti_relay_up();
    lv_obj_t *rb = panel(scr, 470, 668, 420, 50, 0x0C141B, up ? C_GREEN : C_PANEL_BD);
    char t[80];
    if (up) snprintf(t, sizeof(t), "%s %d/%d", bluetti_relay_is_dongle() ? "USB" : "CORES3", bluetti_ble_relay_links(), bluetti_relay_max_links());
    else bluetti_relay_status(t, sizeof(t));
    lv_obj_t *sl = lbl(rb, t, up ? C_GREEN : C_DIM, &lv_font_montserrat_28, 0, 0);
    lv_obj_align(sl, LV_ALIGN_LEFT_MID, 14, 0);  // writing its firmware: SETTINGS > CORES3 SUB UNIT
    lv_obj_t *pb = panel(scr, 900, 668, 340, 50, 0x0C141B, C_PANEL_BD);
    lv_obj_t *pl = lbl(pb, bluetti_ble_prefer_relay() ? bluetti_relay_is_dongle() ? "AUTO: USB FIRST" : "AUTO: CORES3 FIRST" : "AUTO: TAB5 FIRST", C_SKY,
                       &lv_font_montserrat_28, 0, 0);
    lv_obj_center(pl);
    clk(pb, onPreferRelay, LV_EVENT_CLICKED, nullptr);
  }
}

// ---- per-slot settings: capacity, standby power, relink, forget ----
static void onRoute(lv_event_t *) {  // AUTO -> TAB5 -> CORES3
  bt_route_t v = bluetti_ble_slot_route(g_slotEdit);
  bluetti_ble_slot_set_route(g_slotEdit, v == BT_ROUTE_AUTO ? BT_ROUTE_TAB5 : v == BT_ROUTE_TAB5 ? BT_ROUTE_CORES3 : BT_ROUTE_AUTO);
  showSlot();
}
static void onReconnect(lv_event_t *) {
  bluetti_ble_disconnect(g_slotEdit);
  showSlot();
}
static void onCapOpen(lv_event_t *) {  // open the keypad for the main rated capacity
  g_capEditExp = 0;
  capBufFromWh(bluetti_ble_slot_cap_wh(g_slotEdit));
  showCapPad();
}
static void onExpOpen(lv_event_t *) {  // open the keypad for the expansion-battery capacity
  g_capEditExp = 1;
  capBufFromWh(bluetti_ble_slot_exp_wh(g_slotEdit));
  showCapPad();
}
static bool g_packScanPending = false;  // a SUM-PACKS scan is running for g_slotEdit
static void onExpAuto(lv_event_t *) {   // sum expansion capacities into EXP
  int wh21 = bluetti_ble_exp21000_wh(g_slotEdit);
  if (wh21 >= 0) {  // unit answered 21000: exact per-pack sum, no scan needed
    bluetti_ble_slot_set_exp_wh(g_slotEdit, wh21);
    energyResyncCap(g_slotEdit);
    showSlot();
    return;
  }
  g_packScanPending = true;             // fall back to the R3006 pack scan
  bluetti_ble_packscan_start(g_slotEdit);
  showSlot();
}
static void onCapDigit(lv_event_t *e) {
  int d = (int)(intptr_t)lv_event_get_user_data(e);
  size_t L = strlen(g_capBuf);
  char *dot = strchr(g_capBuf, '.');
  if (dot) { if ((int)(g_capBuf + L - dot) > 1) { showCapPad(); return; } }  // max 1 decimal place
  else if (L >= 5 && strcmp(g_capBuf, "0") != 0) { showCapPad(); return; }   // max 5 int digits (<=99999)
  if (strcmp(g_capBuf, "0") == 0) {               // replace a lone leading zero
    if (d != 0) { g_capBuf[0] = '0' + d; g_capBuf[1] = 0; }
  } else if (L < sizeof(g_capBuf) - 1) {
    g_capBuf[L] = '0' + d; g_capBuf[L + 1] = 0;
  }
  showCapPad();
}
static void onCapPoint(lv_event_t *) {  // insert a single decimal point
  if (!strchr(g_capBuf, '.')) {
    size_t L = strlen(g_capBuf);
    if (L < sizeof(g_capBuf) - 2) { g_capBuf[L] = '.'; g_capBuf[L + 1] = 0; }
  }
  showCapPad();
}
static void onCapBack(lv_event_t *) {  // delete the last character
  size_t L = strlen(g_capBuf);
  if (L <= 1) strcpy(g_capBuf, "0");
  else g_capBuf[L - 1] = 0;
  showCapPad();
}
static void onCapClear(lv_event_t *) {
  strcpy(g_capBuf, "0");
  showCapPad();
}
static void onCapDone(lv_event_t *) {  // round to whole Wh, save, and return to the unit screen
  int wh = capBufRoundWh();
  if (g_capEditExp)
    bluetti_ble_slot_set_exp_wh(g_slotEdit, wh);
  else
    bluetti_ble_slot_set_cap_wh(g_slotEdit, wh);
  energyResyncCap(g_slotEdit);
  showSlot();
}
static void onCapAuto(lv_event_t *) {  // clear to 0 (main: AUTO/model default; expansion: none)
  if (g_capEditExp)
    bluetti_ble_slot_set_exp_wh(g_slotEdit, 0);
  else
    bluetti_ble_slot_set_cap_wh(g_slotEdit, 0);
  energyResyncCap(g_slotEdit);
  showSlot();
}
static void onCapCancel(lv_event_t *) { showSlot(); }  // leave the keypad without saving
static void onSbAcDelta(lv_event_t *e) {
  int a = bluetti_ble_slot_sb_ac(g_slotEdit) + (int)(intptr_t)lv_event_get_user_data(e);
  bluetti_ble_slot_set_standby(g_slotEdit, a, bluetti_ble_slot_sb_dc(g_slotEdit));
  showSlot();
}
static void onSbDcDelta(lv_event_t *e) {
  int d = bluetti_ble_slot_sb_dc(g_slotEdit) + (int)(intptr_t)lv_event_get_user_data(e);
  bluetti_ble_slot_set_standby(g_slotEdit, bluetti_ble_slot_sb_ac(g_slotEdit), d);
  showSlot();
}
static void onSlotForget(lv_event_t *) {
  if (g_slotEdit >= 0 && g_slotEdit < BLUETTI_MAX_UNITS) g_pwRecovered[g_slotEdit] = false;
  bluetti_ble_unregister(g_slotEdit);
  showDevice();
}
static void onSlotBack(lv_event_t *) { showDevice(); }
// a "- value unit +" stepper row at (x,y); cb gets -step / +step as user_data
static void stepperRow(lv_obj_t *scr, int x, int y, const char *label, int value, const char *unit,
                       int step, lv_event_cb_t cb) {
  lbl(scr, label, C_DIM, &lv_font_montserrat_28, x, y - 4);
  lv_obj_t *bm = panel(scr, x, y + 28, 90, 80, 0x0C141B, C_GRAY);
  lv_obj_set_style_border_width(bm, 2, 0);
  lv_obj_t *lm = lbl(bm, "-", C_SKY, &lv_font_montserrat_48, 0, 0);
  lv_obj_center(lm);
  clk(bm, cb, LV_EVENT_CLICKED, (void *)(intptr_t)(-step));
  lv_obj_t *vp = panel(scr, x + 102, y + 28, 300, 80, C_TILE, C_TILE_BD);
  char v[24];
  snprintf(v, sizeof(v), "%d %s", value, unit);
  lv_obj_t *vl = lbl(vp, v, C_LIGHT, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(vl);
  lv_obj_t *bp = panel(scr, x + 414, y + 28, 90, 80, 0x0C141B, C_GRAY);
  lv_obj_set_style_border_width(bp, 2, 0);
  lv_obj_t *lp = lbl(bp, "+", C_SKY, &lv_font_montserrat_48, 0, 0);
  lv_obj_center(lp);
  clk(bp, cb, LV_EVENT_CLICKED, (void *)(intptr_t)step);
}
// Register survey (read-only) of this unit -> /sdcard/REGDUMPn.TXT, for
// collecting the register map of a model that is not supported yet.
static lv_obj_t *g_dumpLbl = nullptr;
static lv_obj_t *g_flogLbl = nullptr;
static void dumpText(char *b, size_t n) {
  int pct = 0;
  switch (bluetti_ble_dump_state(&pct)) {
    case 1: snprintf(b, n, "STOP  %d%%", pct); break;
    case 2: snprintf(b, n, "DUMP DONE"); break;
    case 3: snprintf(b, n, "NO SD CARD"); break;
    case 4: snprintf(b, n, "DUMP STOPPED"); break;
    default: snprintf(b, n, "REG DUMP"); break;
  }
}
static void flogText(char *b, size_t n) {
  int cnt = 0;
  switch (bluetti_ble_framelog_state(&cnt)) {
    case 1: snprintf(b, n, "FLOG STOP %d", cnt); break;
    case 2: snprintf(b, n, "NO SD CARD"); break;
    default: snprintf(b, n, cnt > 0 ? "FLOG DONE %d" : "FRAME LOG", cnt); break;
  }
}
static void dumpTick() {  // ~400 ms: progress shown on the button
  if (g_packScanPending && bluetti_ble_packscan_state() >= 0) {  // pack scan finished
    g_packScanPending = false;
    int n = bluetti_ble_packscan_state(), sum = 0;
    for (int i = 0; i < n; i++) sum += packCapWh(bluetti_ble_pack_model(i));  // expansion packs only
    if (sum > 0) {
      bluetti_ble_slot_set_exp_wh(g_slotEdit, sum);
      energyResyncCap(g_slotEdit);
    } else {
      bluetti_sound_error();  // no known pack model found: keep the value already entered
    }
    showSlot();
    return;
  }
  if (g_flogLbl) {
    char ft[24];
    flogText(ft, sizeof(ft));
    lv_label_set_text(g_flogLbl, ft);
  }
  if (!g_dumpLbl) return;
  char t[24];
  dumpText(t, sizeof(t));
  lv_label_set_text(g_dumpLbl, t);
}
static void onDumpBtn(lv_event_t *) {
  if (bluetti_ble_dump_state(nullptr) == 1) {
    bluetti_ble_dump_stop();
  } else if (!g_sdOk || !bluetti_ble_dump_start(g_slotEdit)) {
    bluetti_sound_error();  // no SD card, or the unit is not connected
  }
  showSlot();
}
static void onDumpWide(lv_event_t *) {  // WIDE button: wide register survey (find extra-pack registers)
  if (bluetti_ble_dump_state(nullptr) == 1) {
    bluetti_ble_dump_stop();
  } else if (!g_sdOk || !bluetti_ble_dump_start_wide(g_slotEdit)) {
    bluetti_sound_error();
  }
  showSlot();
}
// FLOG button: log device-pushed FC10 frames (e.g. the register-21000
// sub-device / expansion-pack list) to /sdcard/FLOGn.TXT. Arm, then
// reconnect the unit so the join report is captured; tap again to stop.
static void onFrameLog(lv_event_t *) {
  if (bluetti_ble_framelog_state(nullptr) == 1) {
    bluetti_ble_framelog_stop();
  } else if (!g_sdOk || !bluetti_ble_framelog_start(g_slotEdit)) {
    bluetti_sound_error();
  }
  showSlot();
}
// ---- DIAGNOSTICS & LOGS (SETUP > DIAGNOSTICS): register survey, wide survey,
// frame log, for one unit at a time. Files go to the SD card. ----
static int g_diagUnit = -1;
static lv_obj_t *g_diagList = nullptr;
static int g_diagSig = 0;
static void showDiag();
static int diagSig() {
  int p = 0, c = 0;
  int a = bluetti_ble_dump_state(&p), b = bluetti_ble_framelog_state(&c);
  return a * 1000003 + p * 101 + b * 31 + c + bluetti_logsend_state(nullptr, 0) * 7919;
}
static void diagTick() {  // the states change in the background: redraw on a change
  static int lastLs = -1;
  int ls = bluetti_logsend_state(nullptr, 0);
  if (lastLs == 1 && ls == 2) bluetti_sound_ac();     // sent: a short chime
  if (lastLs == 1 && ls == 3) bluetti_sound_error();  // did not go
  lastLs = ls;
  // The survey's percentage changes every second or so. Rebuilding the list then,
  // under a finger or while it still glides, threw the scroll back (masapp): wait
  // until nobody touched the screen for a moment and the list stands still.
  if (uiBusy() || lv_display_get_inactive_time(NULL) < 1200) return;
  if (g_diagList && lv_obj_is_scrolling(g_diagList)) return;
  if (diagSig() != g_diagSig) showDiag();
}
static void diagFixUnit() {
  if (g_diagUnit >= 0 && bluetti_ble_slot_valid(g_diagUnit)) return;
  g_diagUnit = bluetti_ble_slot_valid(cur) ? cur : -1;
  for (int i = 0; g_diagUnit < 0 && i < BLUETTI_MAX_UNITS; i++)
    if (bluetti_ble_slot_valid(i)) g_diagUnit = i;
}
static void onDiagUnit(lv_event_t *) {
  for (int k = 1; k <= BLUETTI_MAX_UNITS; k++) {
    int i = (g_diagUnit + k) % BLUETTI_MAX_UNITS;
    if (bluetti_ble_slot_valid(i)) { g_diagUnit = i; break; }
  }
  showDiag();
}
static void onDiagDump(lv_event_t *e) {
  bool wide = (intptr_t)lv_event_get_user_data(e) != 0;
  if (bluetti_ble_dump_state(nullptr) == 1) bluetti_ble_dump_stop();
  else if (g_diagUnit < 0 || !g_sdOk || !(wide ? bluetti_ble_dump_start_wide(g_diagUnit) : bluetti_ble_dump_start(g_diagUnit)))
    bluetti_sound_error();  // no SD card, or the unit is not connected
  showDiag();
}
static void onDiagFlog(lv_event_t *) {
  if (bluetti_ble_framelog_state(nullptr) == 1) bluetti_ble_framelog_stop();
  else if (g_diagUnit < 0 || !g_sdOk || !bluetti_ble_framelog_start(g_diagUnit)) bluetti_sound_error();
  showDiag();
}
static void onDiagRelink(lv_event_t *) {
  if (g_diagUnit >= 0) bluetti_ble_disconnect(g_diagUnit);
  showDiag();
}
// QR for the phone: http://<Tab5>/logs.zip (same Wi-Fi). The phone saves one ZIP.
static void showLogQr() {
  g_pendingShow = showLogQr;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "ALL LOGS AS A ZIP", C_CYAN, &lv_font_montserrat_48, 250, 56);
  lv_obj_t *back = panel(scr, 1010, 56, 240, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(back, [](lv_event_t *) { showDiag(); }, nullptr);
  if (bluetti_wifi_state() != BW_CONNECTED) {
    lbl(scr, "Wi-Fi not connected (SETTINGS -> WI-FI)", C_AMBER, &lv_font_montserrat_28, 250, 160);
    return;
  }
  char url[64];
  snprintf(url, sizeof(url), "http://%s/logs.zip", bluetti_wifi_ip());
  lv_obj_t *qr = makeQr(scr, url, 8);
  if (qr) lv_obj_set_pos(qr, 250, 140);
  else lbl(scr, "(QR failed)", C_AMBER, &lv_font_montserrat_28, 250, 160);
  static const char *const STEP[] = {"1. Phone on the same Wi-Fi as the Tab5", "2. Scan this QR with the camera",
                                     "3. Download the ZIP", "4. Send it by LINE (share the file)"};
  for (int i = 0; i < 4; i++) lbl(scr, STEP[i], C_LIGHT, &lv_font_montserrat_28, 640, 160 + i * 56);
  lbl(scr, url, C_SKY, &lv_font_montserrat_20, 640, 400);
  lbl(scr, "Inside: restart / operation history, connection log, OBD log,", C_DIM, &lv_font_montserrat_20, 640, 450);
  lbl(scr, "register surveys, frame logs, the last 3 days. No passwords.", C_DIM, &lv_font_montserrat_20, 640, 478);
}
// ---- a USB Bluetooth dongle on USB-A (trial): pair with the iPhone, link to its hotspot over Bluetooth ----
static unsigned g_dongleSig = 0;
static void dongleErr(char *b, size_t n, int e) {
  char h[12];
  snprintf(h, sizeof(h), "%X", e);
  if (e == 0x04) snprintf(b, n, "The iPhone did not answer (out of reach, or its Bluetooth is off)");
  else if (e == 0x3000) snprintf(b, n, "No answer in time");
  else if (e >= 0x1000) snprintf(b, n, "The iPhone closed or refused the hotspot link (%s). Is Allow Others to Join on?", h);
  else snprintf(b, n, "Last time it ended with code %d", e);
}
static int shareSig() {
  return (bluetti_share_running() ? 1 : 0) | (bluetti_share_on() ? 2 : 0) | bluetti_share_clients() << 2 | (bluetti_wifi_real() ? 64 : 0) | (bluetti_bt_net_up() ? 128 : 0) |
         (bluetti_share_error()[0] ? 256 : 0) | (bluetti_net_usb_main() ? 512 : 0);
}
static void showShare() {
  g_pendingShow = showShare;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "SHARE THE NET", C_CYAN, &lv_font_montserrat_48, 250, 56);
  static int s_sig;
  static int s_chSig;
  s_sig = shareSig();
  s_chSig = bluetti_share_channel() | (bluetti_share_ch_busy() ? 64 : 0);
  const bool on = bluetti_share_on(), up = bluetti_share_running();
  lv_obj_t *t = lbl(scr, "Other devices join the Tab5's own Wi-Fi and use its net: home Wi-Fi, the phone or Bluetooth, whichever works.", C_LIGHT, &lv_font_montserrat_20, 250, 122);
  lv_obj_set_width(t, 1000);
  lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
  static bool s_next;
  s_next = !on;
  clk(tetherBtn(scr, 250, 186, 300, on ? "SHARING: ON" : "SHARING: OFF", up ? C_GREEN : on ? C_AMBER : C_GRAY, true), [](lv_event_t *) { bluetti_share_set(s_next); }, LV_EVENT_CLICKED, nullptr);
  char b[96];
  if (up) {
    lbl(scr, "Wi-Fi name", C_DIM, &lv_font_montserrat_20, 250, 280);
    lbl(scr, bluetti_share_ssid(), C_GREEN, &lv_font_montserrat_28, 250, 306);
    lbl(scr, "Password", C_DIM, &lv_font_montserrat_20, 250, 356);
    lbl(scr, bluetti_share_pass(), C_GREEN, &lv_font_montserrat_28, 250, 382);
    snprintf(b, sizeof(b), "%d of 4 devices joined", bluetti_share_clients());
    lbl(scr, b, C_LIGHT, &lv_font_montserrat_28, 250, 440);
    const char *way = bluetti_net_usb_main() ? "goes out over: USB, the phone's Wi-Fi waits" : bluetti_wifi_real() ? strncmp(bluetti_wifi_ip(), "172.20.10.", 10) ? "goes out over: home Wi-Fi" : "goes out over: the phone's Wi-Fi"
                      : bluetti_net_is_bt() ? bluetti_dongle_usb() ? "goes out over: the phone, USB cable" : "goes out over: the phone, Bluetooth" : "no net at the moment";
    lbl(scr, way, bluetti_wifi_state() == BW_CONNECTED ? C_SKY : C_AMBER, &lv_font_montserrat_28, 250, 484);
    snprintf(b, sizeof(b), "WIFI:T:WPA;S:%s;P:%s;;", bluetti_share_ssid(), bluetti_share_pass());
    lv_obj_t *qr = makeQr(scr, b, 8);
    if (qr) lv_obj_align(qr, LV_ALIGN_TOP_LEFT, 880, 280);
    if (!bluetti_share_big()) lbl(scr, "Faster after a restart of the Tab5", C_AMBER, &lv_font_montserrat_20, 250, 532);
    lbl(scr, "Join by camera", C_DIM, &lv_font_montserrat_20, 900, 252);
    const bool tied = bluetti_wifi_real(), chBusy = bluetti_share_ch_busy();
    lv_obj_t *fb = tetherBtn(scr, 566, 186, 420, chBusy ? "Looking around..." : "FIND A FREE CHANNEL", tied || chBusy ? C_GRAY : C_CYAN, false);
    if (!tied && !chBusy) clk(fb, [](lv_event_t *) { if (bluetti_share_ch_find()) bluetti_sound_error(); else showShare(); }, LV_EVENT_CLICKED, nullptr);
    int l[3];
    if (tied) snprintf(b, sizeof(b), "Channel %d: the one of the joined Wi-Fi", bluetti_share_channel());
    else if (bluetti_share_ch_loads(l)) snprintf(b, sizeof(b), "Channel %d   (crowded: 1: %d   6: %d   11: %d)", bluetti_share_channel(), l[0], l[1], l[2]);
    else snprintf(b, sizeof(b), "Channel %d", bluetti_share_channel());
    lbl(scr, b, C_LIGHT, &lv_font_montserrat_20, 250, 570);
  } else if (bluetti_share_error()[0]) {
    snprintf(b, sizeof(b), "Did not start: %s", bluetti_share_error());
    lbl(scr, b, C_AMBER, &lv_font_montserrat_28, 250, 290);
  } else if (on) lbl(scr, "Starting...", C_SKY, &lv_font_montserrat_28, 250, 290);
  t = lbl(scr, "Bluetooth carries about 0.5 Mbps: enough for small devices, not for video. Joined devices can open the Tab5's page.", C_DIM, &lv_font_montserrat_20, 250, 620);
  lv_obj_set_width(t, 1000);
  lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
  lv_obj_t *back = panel(scr, 1010, 56, 240, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(back, [](lv_event_t *) { showSettings(); }, nullptr);
  g_screenTick = []() { if ((shareSig() != s_sig || (bluetti_share_channel() | (bluetti_share_ch_busy() ? 64 : 0)) != s_chSig) && !uiBusy()) showShare(); };
}
// BT SPEED: the ways to run the Bluetooth link, measured one after the other
static const char *const BT_WAYS[BV_N] = {"As usual", "BLUETTI units rest", "They rest, all channels"};
static void showBtTest() {
  g_pendingShow = showBtTest;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "BT SPEED", C_CYAN, &lv_font_montserrat_48, 250, 56);
  bt_test_t t;
  bluetti_bt_test_info(&t);
  static int s_sig;
  s_sig = t.step + (t.run ? 100 : 0) + (bluetti_net_is_bt() ? 200 : 0);
  const bool bt = bluetti_net_is_bt() && !bluetti_dongle_usb();
  if (!t.run) clk(tetherBtn(scr, 250, 130, 460, "FIND THE FASTEST WAY", bt ? C_CYAN : C_GRAY, bt), [](lv_event_t *) { if (bluetti_bt_test_start()) bluetti_sound_error(); showBtTest(); }, LV_EVENT_CLICKED, nullptr);
  char b[96];
  if (t.run) { snprintf(b, sizeof(b), "Measuring %d of %d, about 3 minutes in all", t.step + 1, BT_STEPS); lbl(scr, b, C_SKY, &lv_font_montserrat_28, 250, 142); }
  else lbl(scr, bt ? "About 3 minutes. The net is slow meanwhile" : "Only while the net goes over Bluetooth", bt ? C_LIGHT : C_AMBER, &lv_font_montserrat_20, 730, 148);
  lbl(scr, "Average", C_DIM, &lv_font_montserrat_20, 700, 214);
  lbl(scr, "1st, 2nd, 3rd time", C_DIM, &lv_font_montserrat_20, 960, 214);
  int y = 256;
  for (int v = 0; v < BV_N; v++, y += 64) {
    const uint32_t c = t.done && v == t.best ? C_GREEN : C_LIGHT;
    lbl(scr, BT_WAYS[v], c, &lv_font_montserrat_28, 250, y);
    if (t.avg[v] >= 0) snprintf(b, sizeof(b), "%d.%02d Mbps", t.avg[v] / 1000, t.avg[v] / 10 % 100);
    else snprintf(b, sizeof(b), "-");
    lbl(scr, b, c, &lv_font_montserrat_28, 700, y);
    int o = 0;
    b[0] = 0;
    for (int r = 0; r < 3; r++) {
      const int k = t.kbps[v][r];
      if (k >= 0) o += snprintf(b + o, sizeof(b) - o, "%d.%02d   ", k / 1000, k / 10 % 100);
      else o += snprintf(b + o, sizeof(b) - o, k == -2 ? "x   " : "-   ");
    }
    lbl(scr, b, C_LIGHT, &lv_font_montserrat_28, 960, y);
  }
  snprintf(b, sizeof(b), "In use: %s", BT_WAYS[bluetti_dongle_var() % BV_N]);
  lbl(scr, b, C_GREEN, &lv_font_montserrat_28, 250, y + 8);
  lv_obj_t *back = panel(scr, 1010, 56, 240, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(back, [](lv_event_t *) { showSettings(); }, nullptr);
  g_screenTick = []() {
    bt_test_t n;
    bluetti_bt_test_info(&n);
    if (n.step + (n.run ? 100 : 0) + (bluetti_net_is_bt() ? 200 : 0) != s_sig && !uiBusy()) showBtTest();
  };
}
// SPEED TEST: the internet to the Tab5; the other two legs on the page /speed
// ---- TASKS: what runs at the same time, hold SETUP ----
static TaskView g_tv;
// One label for each column with all its lines: LVGL has 64 KB for all objects, and one label
// for each cell (45 x 6) used them up and crashed (nonchan 2026-12-26 01:40).
enum { TK_NAME, TK_WHAT, TK_CORE, TK_CPU, TK_STACK, TK_COLS };
static lv_obj_t *g_tkCol[TK_COLS];
static bool g_tkRead = false;
static uint32_t g_tkOpen = 0;
static bool g_tkTold = false;
static uint32_t g_tkAt = 0;
static lv_obj_t *g_tkBox, *g_tkCpu[2], *g_tkBar[2], *g_tkMem, *g_tkNum;
static void tkText(lv_obj_t *l, const char *t, const lv_font_t *f) {  // only what has changed is drawn again
  char b[128];
  const char *was = lv_label_get_text(l);
  if (!was || strcmp(was, tr(t, b, sizeof(b)))) setTxt(l, t, f);
}
static void tasksRead() {
  static TaskStatus_t *st = nullptr;
  static TvRow *r = nullptr;
  if (!st) st = (TaskStatus_t *)heap_caps_malloc(sizeof(TaskStatus_t) * TV_MAX, MALLOC_CAP_SPIRAM);
  if (!r) r = (TvRow *)heap_caps_malloc(sizeof(TvRow) * TV_MAX, MALLOC_CAP_SPIRAM);
  if (!st || !r) return;
  uint32_t total = 0;
  const int n = (int)uxTaskGetSystemState(st, TV_MAX, &total);
  const bool first = !g_tv.have;
  for (int i = 0; i < n; i++) {
    memset(&r[i], 0, sizeof(TvRow));
    snprintf(r[i].name, sizeof(r[i].name), "%s", st[i].pcTaskName);
    r[i].id = st[i].xTaskNumber;
    r[i].run = st[i].ulRunTimeCounter;
    r[i].stack = (int)st[i].usStackHighWaterMark;
    r[i].core = st[i].xCoreID == 0 || st[i].xCoreID == 1 ? (int8_t)st[i].xCoreID : -1;
  }
  const int m = g_tv.step(r, n, total);
  if (first) return;  // the first look only sets the marks
  char t[180];
  for (int c = 0; c < 2; c++) {
    const int v = g_tv.busy[c] < 0 ? 0 : g_tv.busy[c];
    snprintf(t, sizeof(t), "Core %d   %d%%", c, (v + 5) / 10);
    tkText(g_tkCpu[c], t, &lv_font_montserrat_28);
    lv_obj_set_width(g_tkBar[c], v * 480 / 1000 < 4 ? 4 : v * 480 / 1000);
    lv_obj_set_style_bg_color(g_tkBar[c], TC(v > 850 ? C_AMBER : C_GREEN), 0);
  }
  snprintf(t, sizeof(t), "%d tasks at the same time", m);
  tkText(g_tkNum, t, &lv_font_montserrat_20);
  snprintf(t, sizeof(t), "Memory free: fast %d KB (largest piece %d KB), large %d.%d MB", (int)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024),
           (int)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024), (int)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) >> 20),
           (int)(((heap_caps_get_free_size(MALLOC_CAP_SPIRAM) >> 10) & 1023) * 10 / 1024));
  tkText(g_tkMem, t, &lv_font_montserrat_20);
  static char *col = nullptr;
  static const int COL = TV_MAX * 64;
  if (!col) col = (char *)heap_caps_malloc(COL, MALLOC_CAP_SPIRAM);
  if (!col) return;
  for (int c = 0; c < TK_COLS; c++) {
    int o = 0;
    col[0] = 0;
    for (int k = 0; k < m && o < COL - 64; k++) {
      char tb[96];
      const char *nl = k ? "\n" : "";
      if (c == TK_NAME) o += snprintf(col + o, COL - o, "%s%s", nl, r[k].name);
      else if (c == TK_WHAT) o += snprintf(col + o, COL - o, "%s%s", nl, tr(tv_what(r[k].name), tb, sizeof(tb)));
      else if (c == TK_CORE) o += snprintf(col + o, COL - o, "%s%s", nl, r[k].core < 0 ? "0/1" : r[k].core ? "1" : "0");
      else if (c == TK_CPU) o += snprintf(col + o, COL - o, "%s%d.%d%%", nl, r[k].pm / 10, r[k].pm % 10);
      else o += snprintf(col + o, COL - o, "%s%d.%dK%s", nl, r[k].stack / 1024, (r[k].stack % 1024) * 10 / 1024, r[k].stack < 400 ? "  !" : "");
    }
    const char *was = lv_label_get_text(g_tkCol[c]);
    if (!was || strcmp(was, col)) lv_label_set_text(g_tkCol[c], col);
  }
  g_tkRead = true;
  if (!g_tkTold && lv_tick_elaps(g_tkOpen) > 6000) {  // once for each opening into EVENTS, so that a log tells it too
    g_tkTold = true;
    lv_mem_monitor_t mm;
    lv_mem_monitor(&mm);
    snprintf(t, sizeof(t), "tasks: %d, core 0 %d%%, core 1 %d%%, screen objects use %d%% of their memory", m, g_tv.busy[0] / 10, g_tv.busy[1] / 10, (int)mm.used_pct);
    ui_event(-1, t, "");
    for (int k = 0, line = 0; k < m && line < 3; line++) {  // the busiest, and who has little stack left
      int o = snprintf(t, sizeof(t), "tasks:");
      for (; k < m && o < 130; k++) o += snprintf(t + o, sizeof(t) - o, " %s %d.%d", r[k].name, r[k].pm / 10, r[k].pm % 10);
      ui_event(-1, t, "");
    }
    int o = snprintf(t, sizeof(t), "tasks with little stack left:");
    for (int k = 0; k < m && o < 140; k++) if (r[k].stack < 600) o += snprintf(t + o, sizeof(t) - o, " %s %d", r[k].name, r[k].stack);
    ui_event(-1, t, "");
  }
}
static void tasksTick() {
  if (uiBusy() || lv_tick_elaps(g_tkAt) < (g_tkRead ? 2000u : 1000u)) return;
  g_tkAt = lv_tick_get();
  tasksRead();
}
static void showTasks() {
  g_pendingShow = showTasks;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_screenTick = tasksTick;
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "TASKS", C_CYAN, &lv_font_montserrat_48, 250, 56);
  g_tkNum = lbl(scr, "Measuring...", C_DIM, &lv_font_montserrat_20, 560, 82);
  for (int c = 0; c < 2; c++) {
    g_tkCpu[c] = lbl(scr, c ? "Core 1   -" : "Core 0   -", C_LIGHT, &lv_font_montserrat_28, 250 + c * 510, 128);
    panel(scr, 250 + c * 510, 168, 480, 16, C_TILE, C_TILE_BD);
    g_tkBar[c] = panel(scr, 250 + c * 510, 168, 4, 16, C_GREEN, C_GREEN);
  }
  g_tkMem = lbl(scr, "", C_LIGHT, &lv_font_montserrat_20, 250, 198);
  static const struct { const char *t; int x; } H[] = {{"Name", 0}, {"What it does", 210}, {"Core", 590}, {"CPU", 660}, {"Stack left", 880}};
  for (auto &h : H) lbl(scr, h.t, C_SKY, &lv_font_montserrat_20, 250 + h.x, 236);
  g_tkBox = lv_obj_create(scr);
  lv_obj_set_pos(g_tkBox, 250, 270);
  lv_obj_set_size(g_tkBox, 1010, 440);
  lv_obj_set_style_bg_opa(g_tkBox, 0, 0);
  lv_obj_set_style_border_width(g_tkBox, 0, 0);
  lv_obj_set_style_pad_all(g_tkBox, 0, 0);
  lv_obj_set_style_radius(g_tkBox, 0, 0);
  lv_obj_set_scroll_dir(g_tkBox, LV_DIR_VER);
  static const int X[TK_COLS] = {0, 210, 600, 660, 890};
  const lv_font_t *f = g_lang ? &font_jp20 : &lv_font_montserrat_20;  // the same in all columns: the lines stay level
  for (int c = 0; c < TK_COLS; c++) {
    g_tkCol[c] = lv_label_create(g_tkBox);
    lv_label_set_text(g_tkCol[c], "");
    lv_obj_set_style_text_font(g_tkCol[c], f, 0);
    lv_obj_set_style_text_color(g_tkCol[c], TC(c == TK_NAME || c == TK_CPU ? C_LIGHT : C_DIM), 0);
    lv_obj_set_style_text_line_space(g_tkCol[c], 34 - lv_font_get_line_height(f), 0);
    lv_obj_set_pos(g_tkCol[c], X[c], 0);
  }
  g_tkRead = g_tkTold = false;
  g_tkOpen = lv_tick_get();
  g_tv = TaskView();
  g_tkAt = lv_tick_get();
  tasksRead();
  lv_obj_t *back = panel(scr, 1010, 56, 240, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(back, onBack, nullptr);
}

static void showSpeed() {
  g_pendingShow = showSpeed;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "SPEED TEST", C_CYAN, &lv_font_montserrat_48, 250, 56);
  speed_info_t s;
  bluetti_speed_info(&s);
  static int s_sig;
  s_sig = s.state * 100 + s.left;
  const bool run = s.state == SPD_RUN;
  lbl(scr, "From the internet to the Tab5", C_LIGHT, &lv_font_montserrat_28, 250, 134);
  char b[96];
  if (s.kbps) snprintf(b, sizeof(b), "%d.%d Mbps", s.kbps / 1000, s.kbps / 100 % 10);
  else snprintf(b, sizeof(b), "%s", run ? "..." : "-");
  lbl(scr, b, run ? C_SKY : C_GREEN, &lv_font_montserrat_48, 250, 178);
  if (run) { snprintf(b, sizeof(b), "measuring, %d s", s.left); lbl(scr, b, C_SKY, &lv_font_montserrat_28, 640, 190); }
  else if (s.state == SPD_FAIL) lbl(scr, "Nothing came from the internet", C_AMBER, &lv_font_montserrat_28, 640, 190);
  else if (s.state == SPD_DONE) { snprintf(b, sizeof(b), "best second %d.%d Mbps", s.peak / 1000, s.peak / 100 % 10); lbl(scr, b, C_LIGHT, &lv_font_montserrat_28, 640, 190); }
  if (s.way[0]) lbl(scr, s.way, C_DIM, &lv_font_montserrat_20, 250, 244);
  if (!run) clk(tetherBtn(scr, 250, 286, 300, "MEASURE", C_CYAN, true), [](lv_event_t *) { bluetti_speed_start(); showSpeed(); }, LV_EVENT_CLICKED, nullptr);
  lbl(scr, "All three legs of the shared net", C_LIGHT, &lv_font_montserrat_28, 250, 390);
  lv_obj_t *t = lbl(scr, "Open this address on the device that has joined the Tab5's Wi-Fi. It measures the internet to the Tab5, the Tab5 to the device, and the whole way.", C_LIGHT, &lv_font_montserrat_20, 250, 434);
  lv_obj_set_width(t, 600);
  lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
  char spUrl[48];
  snprintf(spUrl, sizeof(spUrl), "http://%s/speed", bluetti_share_ip());
  lbl(scr, spUrl, C_GREEN, &lv_font_montserrat_28, 250, 540);
  lv_obj_t *qr = makeQr(scr, spUrl, 7);
  if (qr) lv_obj_align(qr, LV_ALIGN_TOP_LEFT, 960, 390);
  lbl(scr, "One test takes about 10 to 40 MB.", C_DIM, &lv_font_montserrat_20, 250, 640);
  lv_obj_t *back = panel(scr, 1010, 56, 240, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(back, [](lv_event_t *) { showSettings(); }, nullptr);
  g_screenTick = []() {
    speed_info_t n;
    bluetti_speed_info(&n);
    if (n.state * 100 + n.left != s_sig && !uiBusy()) showSpeed();
  };
}
// More BLUETTI units over the USB Bluetooth dongle: it stands in for the CoreS3
// sub unit. Which unit goes over it: the unit's own page (LINK: USB).
static void showUsbBle() {
  g_pendingShow = showUsbBle;
  g_screen = 2;
  bluetti_dongle_start();
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "BLUETTI OVER USB", C_CYAN, &lv_font_montserrat_48, 250, 56);
  dongle_info_t d;
  bluetti_dongle_info(&d);
  g_dongleSig = d.sig;
  const bool ok = d.state == DG_READY;
  const char *m = "";
  uint32_t col = C_AMBER;
  char b[160];
  switch (d.state) {
    case DG_OFF:
    case DG_WAIT: m = g_usbA ? "Plug the dongle into USB-A" : g_usbBack ? "Switching USB-A on again..." : "USB-A 5V is switched off"; break;
    case DG_NOUSB: m = "The USB port did not start"; break;
    case DG_OTHER: m = "Something is plugged in, but it is not a Bluetooth dongle"; break;
    case DG_ASKING: m = "Dongle found - asking it..."; break;
    case DG_FAILED: m = "The dongle does not answer properly"; break;
    case DG_PHONE: m = "An iPhone is on USB-A, not the dongle"; break;
    case DG_READY:
      if (!d.le) m = "This dongle cannot do BLE";
      else if (!d.leOn) { m = "This dongle can do BLE"; col = C_GREEN; }
      else if (d.leErr) m = "The dongle does not listen";
      else if (d.leDeaf) m = "This dongle hears no device at all. Try another one (ELECOM LBT-UAN06C2 works).";
      else if (!d.leAdv) { m = "Listening..."; col = C_SKY; }
      else { snprintf(b, sizeof(b), "Works  -  %d units linked over the dongle", d.leLinks); m = b; col = C_GREEN; }
      break;
  }
  lbl(scr, m, col, &lv_font_montserrat_28, 250, 126);
  if ((ok && d.le) || d.leOn) {
    static bool s_next;
    s_next = !d.leOn;
    clk(tetherBtn(scr, 250, 180, 300, d.leOn ? "USE IT: ON" : "USE IT: OFF", d.leOn ? C_GREEN : C_GRAY, true),
        [](lv_event_t *) { bluetti_dongle_le_set_on(s_next); }, LV_EVENT_CLICKED, nullptr);
    if (d.leOn) clk(tetherBtn(scr, 570, 180, 300, "UNITS >", C_CYAN, true), [](lv_event_t *) { showDevice(); }, LV_EVENT_CLICKED, nullptr);
  }
  int y = 262;
  if (d.leUp && d.leMax < 8) { snprintf(b, sizeof(b), "This dongle holds %d links at most", d.leMax); lbl(scr, b, C_AMBER, &lv_font_montserrat_28, 250, y); y += 44; }
  if (d.leUp) {  // the stations it hears
    lbl(scr, "HEARD BY THE DONGLE", C_DIM, &lv_font_montserrat_20, 250, y);
    y += 32;
    int shown = 0;
    for (int i = 0; i < bluetti_ble_nearby_count() && shown < 7; i++) {
      if (!(bluetti_ble_nearby_via(i) & 2)) continue;
      char mac[20], name[32];
      int rssi = 0, inUse = -1;
      bool reg = false;
      if (!bluetti_ble_nearby_get(i, mac, sizeof(mac), name, sizeof(name), &rssi, &reg, &inUse)) continue;
      const int sl = bluetti_ble_nearby_slot(i);
      snprintf(b, sizeof(b), "%s%s   %d dBm", name[0] ? name : "BLUETTI", sl >= 0 && bluetti_ble_slot_via(sl) == 2 ? "  (USB)" : "", rssi);
      lbl(scr, b, C_LIGHT, &lv_font_montserrat_28, 270, y);
      y += 40;
      shown++;
    }
    if (!shown) { lbl(scr, "-", C_DIM, &lv_font_montserrat_28, 270, y); y += 40; }
  }
  y = y + 12 > 560 ? y + 12 : 560;
  if (y < 640) {
    lv_obj_t *l = lbl(scr, "With the dongle plugged in, units go over it by themselves. To keep one on the Tab5: UNITS > SETTINGS of the unit > LINK: TAB5.", C_LIGHT, &lv_font_montserrat_20, 250, y);
    lv_obj_set_width(l, 1000);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  }
  if (d.err[0]) lbl(scr, d.err, C_AMBER, &lv_font_montserrat_20, 250, 640);
  if (d.haveInfo) {
    snprintf(b, sizeof(b), "Dongle %04X:%04X   %04X rev %04X ROM %d   BLE %ux%u", d.vid, d.pid, d.lmpSub, d.hciRev, d.rom, d.leLen, d.leNum);
    lbl(scr, b, C_DIM, &lv_font_montserrat_20, 250, 676);
  }
  lv_obj_t *back = panel(scr, 1010, 56, 240, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(back, [](lv_event_t *) { showSettings(); }, nullptr);
  static uint32_t s_drawn;
  s_drawn = lv_tick_get();
  g_screenTick = []() {
    dongle_info_t n;
    bluetti_dongle_info(&n);
    const uint32_t age = lv_tick_elaps(s_drawn);
    if (((n.sig != g_dongleSig && age > 900) || (n.leUp && age > 4000)) && !uiBusy()) showUsbBle();
  };
}
static void showPhoneCable(lv_obj_t *scr, const dongle_info_t &d) {  // an iPhone on USB-A itself
  lbl(scr, "USB HOTSPOT", C_CYAN, &lv_font_montserrat_48, 250, 56);
  static const char *const W[] = {"", "Talking to the iPhone...", "Getting ready (the first time up to a minute)...", "Unlock the iPhone", "Press Trust on the iPhone, then its passcode",
                                  "Trusted", "Switch Personal Hotspot on (Allow Others to Join)", "Waiting for an address...", "Linked: the iPhone's net is there", "The iPhone said no. Press TRY AGAIN",
                                  "The iPhone does not answer. Plug it in again", "The iPhone does not let us in. Plug it in again", "Could not get ready. Press TRY AGAIN", "This iPhone behaves differently"};
  const bool up = d.phone == PH_UP;
  lbl(scr, W[d.phone], up ? C_GREEN : d.phone >= PH_DENIED || d.phone == PH_TRUST || d.phone == PH_UNLOCK || d.phone == PH_SHARE ? C_AMBER : C_SKY, &lv_font_montserrat_28, 250, 126);
  if (d.phone >= PH_DENIED)
    clk(tetherBtn(scr, 250, 190, 300, "TRY AGAIN", C_CYAN, true), [](lv_event_t *) { bluetti_dongle_phone_again(); }, LV_EVENT_CLICKED, nullptr);
  clk(tetherBtn(scr, 566, 190, 300, "PLUG IN AGAIN", C_CYAN, false), [](lv_event_t *) { usbAAgain(); }, LV_EVENT_CLICKED, nullptr);
  const int wf = bluetti_dongle_phone_order();
  clk(tetherBtn(scr, 250, 266, 616, wf == 1 ? "USE: WI-FI FIRST, USB WAITS" : wf ? "USE: USB FIRST, WI-FI WAITS" : "USE: USB ONLY", wf == 1 ? C_AMBER : C_GREEN, false), [](lv_event_t *) {
    bluetti_dongle_set_phone_order((bluetti_dongle_phone_order() + 2) % 3);
    showDongle();
  }, LV_EVENT_CLICKED, nullptr);
  int y = 354;
  for (const char *t : {"1. A-to-C data cable from the Tab5's USB-A to the iPhone. The Bluetooth dongle has to be out.", "2. On the iPhone: unlock it, Personal Hotspot on, press Trust the first time.",
                        "3. Without the home Wi-Fi the net goes over the cable. SHARE THE NET passes it on to other devices.", "The iPhone is charged from the Tab5: give the Tab5 power."}) {
    lv_obj_t *l = lbl(scr, t, C_LIGHT, &lv_font_montserrat_20, 250, y);
    lv_obj_set_width(l, 1000);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_update_layout(l);
    y += lv_obj_get_height(l) + 14;
  }
  lv_obj_t *back = panel(scr, 1010, 56, 240, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(back, [](lv_event_t *) { showSettings(); }, nullptr);
  g_dongleSig = d.sig;
  g_screenTick = []() {
    dongle_info_t n;
    bluetti_dongle_info(&n);
    if (n.sig != g_dongleSig && !uiBusy()) showDongle();
  };
}
static void showDongle() {
  g_pendingShow = showDongle;
  g_screen = 2;
  bluetti_dongle_start();
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  dongle_info_t d;
  bluetti_dongle_info(&d);
  if (d.state == DG_PHONE) { showPhoneCable(scr, d); return; }
  const bool hfr = bluetti_dongle_hfree();
  lbl(scr, hfr ? "HANDS-FREE" : "BT HOTSPOT", C_CYAN, &lv_font_montserrat_48, 250, 56);
  g_dongleSig = d.sig;
  const bool ok = d.state == DG_READY;
  const char *m = "";
  uint32_t col = C_AMBER;
  char b[160];
  switch (d.state) {
    case DG_OFF:
    case DG_WAIT: m = g_usbA ? "Plug the dongle into USB-A" : g_usbBack ? "Switching USB-A on again..." : "USB-A 5V is switched off"; break;
    case DG_NOUSB: m = "The USB port did not start"; break;
    case DG_OTHER: m = "Something is plugged in, but it is not a Bluetooth dongle"; break;
    case DG_ASKING: m = "Dongle found - asking it..."; break;
    case DG_FAILED: m = "The dongle does not answer properly"; break;
    case DG_PHONE: m = "An iPhone is on USB-A, not the dongle"; break;
    case DG_READY:
      if (d.ask) m = "Does the iPhone show the same number?";
      else if (d.pairing && d.pan) m = "Calling the iPhone...";
      else if (d.pairing) m = d.nph ? "Tap your iPhone" : "Open Settings > Bluetooth on the iPhone. Listening...";
      else if (d.keyLost) m = "The iPhone has forgotten Display Plus: pair again";
      else if (!d.paired) m = "The dongle works - pair the iPhone";
      else if (hfr && d.pan) { m = "Calling the iPhone..."; col = C_SKY; }
      else if (hfr) { m = "Paired: links only while it calls Siri"; col = C_GREEN; }
      else if (d.pan == 4) { snprintf(b, sizeof(b), "Linked to the iPhone's hotspot for %d s", d.upSec / 10 * 10); m = b; col = C_GREEN; }
      else if (d.pan) { m = "Calling the iPhone..."; col = C_SKY; }
      else if (d.home) { m = "Paired. On the home Wi-Fi the iPhone is left alone"; col = C_GREEN; }
      else if (d.on) m = "Paired - trying again in a moment";
      else { m = "Paired"; col = C_GREEN; }
      break;
  }
  lbl(scr, m, col, &lv_font_montserrat_28, 250, 126);
  if (d.ask) {
    snprintf(b, sizeof(b), "%03u %03u", (unsigned)(d.number / 1000), (unsigned)(d.number % 1000));
    lbl(scr, b, C_LIGHT, &lv_font_montserrat_48, 250, 190);
    clk(tetherBtn(scr, 250, 276, 240, "YES", C_GREEN, true), [](lv_event_t *) { bluetti_dongle_answer(true); }, LV_EVENT_CLICKED, nullptr);
    clk(tetherBtn(scr, 506, 276, 240, "NO", C_AMBER, false), [](lv_event_t *) { bluetti_dongle_answer(false); }, LV_EVENT_CLICKED, nullptr);
  } else if (ok) {
    clk(tetherBtn(scr, 250, 190, 240, "PAIR IPHONE", d.pairing ? C_GREEN : C_CYAN, !d.paired), [](lv_event_t *) { bluetti_dongle_pair(); },
        LV_EVENT_CLICKED, nullptr);
    if (d.paired && hfr) {
      clk(tetherBtn(scr, 506, 190, 330, "SHARING ON", C_GREEN, true), [](lv_event_t *) { bluetti_dongle_siri(); }, LV_EVENT_CLICKED, nullptr);
      clk(tetherBtn(scr, 852, 190, 330, "SHARING OFF", C_AMBER, true), [](lv_event_t *) { bluetti_tether_share_off(); }, LV_EVENT_CLICKED, nullptr);
      clk(tetherBtn(scr, 952, 648, 308, "FORGET (HOLD)", C_AMBER, false), [](lv_event_t *) { bluetti_dongle_forget(); }, LV_EVENT_LONG_PRESSED, nullptr);
    } else if (d.paired) {
      clk(tetherBtn(scr, 506, 190, 330, d.on ? "LINK BY ITSELF: ON" : "LINK BY ITSELF: OFF", d.on ? C_GREEN : C_GRAY, false),
          [](lv_event_t *) {
            dongle_info_t n;
            bluetti_dongle_info(&n);
            bluetti_dongle_set_on(!n.on);
          }, LV_EVENT_CLICKED, nullptr);
      clk(tetherBtn(scr, 852, 190, 200, "LINK NOW", C_CYAN, true), [](lv_event_t *) { bluetti_dongle_now(); }, LV_EVENT_CLICKED, nullptr);
      clk(tetherBtn(scr, 952, 648, 308, "FORGET (HOLD)", C_AMBER, false), [](lv_event_t *) { bluetti_dongle_forget(); }, LV_EVENT_LONG_PRESSED, nullptr);
    }
  }
  int y = d.ask ? 360 : 270;
  if (ok && d.paired && !hfr && !d.ask && !d.pairing && bluetti_wifi_mode() == 5) {  // the other choices do it anyway, or never ("phone ...")
    clk(tetherBtn(scr, 250, 266, 586, d.homeOff ? "OFF ON THE HOME WI-FI: ON" : "OFF ON THE HOME WI-FI: OFF", d.homeOff ? C_GREEN : C_GRAY, false),
        [](lv_event_t *) {
          dongle_info_t n;
          bluetti_dongle_info(&n);
          bluetti_dongle_set_home_off(!n.homeOff);
        }, LV_EVENT_CLICKED, nullptr);
    y = 344;
  }
  const bool list = ok && d.pairing && !d.ask && !d.pan;
  if (list)
    for (int k = 0; k < d.nph && k < 4; k++) {
      lv_obj_t *p = panel(scr, 250, 270 + k * 72, 620, 62, 0x082630, C_CYAN);
      lv_obj_set_style_border_width(p, 2, 0);
      lbl(p, d.ph[k][0] ? d.ph[k] : "(asking for its name)", C_LIGHT, &lv_font_montserrat_28, 20, 14);
      clk(p, [](lv_event_t *e) { bluetti_dongle_pick((int)(intptr_t)lv_event_get_user_data(e)); }, LV_EVENT_CLICKED, (void *)(intptr_t)k);
      y = 270 + (k + 1) * 72 + 6;
    }
  auto line = [&](const char *t, uint32_t c) {
    lv_obj_t *l = lbl(scr, t, c, &lv_font_montserrat_20, 250, y);
    lv_obj_set_width(l, 1000);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_update_layout(l);
    y += lv_obj_get_height(l) + 12;
  };
  if (d.pan == 4) {
    if (d.ip[0]) snprintf(b, sizeof(b), "Address from the iPhone: %d.%d.%d.%d  -  answers: %d", d.ip[0], d.ip[1], d.ip[2], d.ip[3], d.answers);
    else snprintf(b, sizeof(b), "Asking the iPhone for an address...");
    line(b, C_LIGHT);
  }
  else if (d.panErr && ok && !d.keyLost && (!hfr || d.pairing)) { dongleErr(b, sizeof(b), d.panErr); line(b, C_AMBER); }
  if (d.err[0]) line(d.err, C_AMBER);
  if (d.pan != 4 && d.lastUpSec >= 0 && ok && d.panErr) { snprintf(b, sizeof(b), "The last link lasted %d s", d.lastUpSec); line(b, C_LIGHT); }
  if (ok && d.paired && !d.ask && !d.pairing && d.trace[0]) {
    lv_obj_t *l = lbl(scr, d.trace, C_DIM, &lv_font_montserrat_14, 250, 590);
    lv_obj_set_width(l, 680);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  }
  if (ok && hfr && !d.ask && (!d.paired || d.pairing || d.keyLost)) {
    line("1. If the iPhone already lists this Tab5: Settings > Bluetooth > (i) > Forget This Device.", C_LIGHT);
    line("2. PAIR IPHONE, keep Settings > Bluetooth open on the iPhone, then tap the iPhone in the list here. Compare the number and press YES on both.", C_LIGHT);
  } else if (ok && !hfr && !d.ask && !(d.paired && !d.pairing)) {
    line("1. PAIR IPHONE, open Settings > Bluetooth on the iPhone, then tap the iPhone in the list here (not Display Plus on the iPhone). Compare the number and press YES on both.", C_LIGHT);
    line("2. On the iPhone leave Personal Hotspot > Allow Others to Join on.", C_LIGHT);
    line("3. LINK NOW links for 15 minutes even at home (to try it). LINK BY ITSELF: always when the home Wi-Fi is not there.", C_LIGHT);
    line("Trial: with no Wi-Fi the Tab5 uses this link for the weather, logs, Siri and updates (slower).", C_DIM);
  }
  if (d.haveInfo) {
    snprintf(b, sizeof(b), "Dongle %04X:%04X   %04X rev %04X ROM %d", d.vid, d.pid, d.lmpSub, d.hciRev, d.rom);
    lbl(scr, b, C_DIM, &lv_font_montserrat_20, 250, 676);
  }
  lv_obj_t *back = panel(scr, 1010, 56, 240, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(back, [](lv_event_t *) { showSettings(); }, nullptr);
  static bool s_hsShown;
  s_hsShown = bluetti_tether_on_hotspot();
  if (s_hsShown && !d.ask)  // on the phone's Wi-Fi hotspot: back to the home Wi-Fi now
    clk(tetherBtn(scr, 690, 648, 246, "TO HOME", C_GREEN, true), [](lv_event_t *) { bluetti_tether_go_home(); }, LV_EVENT_CLICKED, nullptr);
  g_screenTick = []() {
    dongle_info_t n;
    bluetti_dongle_info(&n);
    if ((n.sig != g_dongleSig || bluetti_tether_on_hotspot() != s_hsShown) && !uiBusy()) showDongle();
  };
}

// The list is redrawn when a state changes (sending, sent, survey progress):
// it keeps its scroll position, so SEND LOGS NOW stays in view with its result.
static int g_diagScroll = 0;
static void showDiag() {
  const bool again = g_screen == 2 && g_pendingShow == showDiag && g_diagList;
  g_diagScroll = again ? (int)lv_obj_get_scroll_y(g_diagList) : 0;
  g_diagList = nullptr;
  g_pendingShow = showDiag;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_screenTick = diagTick;
  g_diagSig = diagSig();
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "DIAGNOSTICS", C_CYAN, &lv_font_montserrat_48, 250, 56);
  diagFixUnit();
  lv_obj_t *list = lv_obj_create(scr);
  lv_obj_set_pos(list, 250, 124);
  lv_obj_set_size(list, 1010, 596);
  lv_obj_set_style_bg_opa(list, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(list, 0, 0);
  lv_obj_set_style_pad_all(list, 0, 0);
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  int y = 0;
  char t[64], sub[64];
  if (g_diagUnit >= 0) {
    bluetti_live_t L;
    bluetti_ble_get_live(g_diagUnit, &L);
    snprintf(t, sizeof(t), "Unit %d  %.20s", g_diagUnit + 1, L.model[0] ? L.model : "...");
    setRow(list, y, t, L.connected ? "connected  -  tap: next unit" : "not connected  -  tap: next unit",
           L.connected ? C_GREEN : C_AMBER, false, onDiagUnit);
  } else {
    setRow(list, y, "No unit registered", "", C_DIM, false, nullptr);
  }
  if (!g_sdOk) setRow(list, y, "NO SD CARD", "the logs are written to the SD card", C_AMBER, false, nullptr);
  char rf[32], ff[32];
  snprintf(rf, sizeof(rf), "SD: REGDUMP%d.TXT", g_diagUnit + 1);
  snprintf(ff, sizeof(ff), "SD: FLOG%d.TXT", g_diagUnit + 1);
  setSection(list, y, "REGISTER SURVEY  (read only)");
  int p = 0;
  int ds = bluetti_ble_dump_state(&p);
  if (ds == 1) snprintf(sub, sizeof(sub), "running %d%%  -  tap to stop", p);
  else if (ds == 2) snprintf(sub, sizeof(sub), "done");
  else if (ds == 4) snprintf(sub, sizeof(sub), "stopped");
  else snprintf(sub, sizeof(sub), "short survey");
  setRowR(list, y, "REG DUMP", sub, rf, ds == 1 ? C_AMBER : C_LIGHT, onDiagDump, LV_EVENT_CLICKED, (void *)0);
  if (ds != 1) setRowR(list, y, "WIDE SURVEY", "full survey (takes longer)", rf, C_LIGHT, onDiagDump, LV_EVENT_CLICKED, (void *)1);
  setSection(list, y, "FRAME LOG");
  int c = 0;
  int fs = bluetti_ble_framelog_state(&c);
  if (fs == 1) snprintf(sub, sizeof(sub), "recording %d  -  tap to stop", c);
  else if (c > 0) snprintf(sub, sizeof(sub), "done %d", c);
  else snprintf(sub, sizeof(sub), "start, then RELINK");
  setRowR(list, y, "FRAME LOG", sub, ff, fs == 1 ? C_AMBER : C_LIGHT, onDiagFlog);
  setRow(list, y, "RELINK", "reconnect the unit (to catch its report)", C_LIGHT, false, onDiagRelink);
  setSection(list, y, "SEND TO THE DEVELOPER (DISCORD)");
  if (!bluetti_logsend_configured()) {
    setRow(list, y, "SEND LOGS NOW", "not in this firmware", C_DIM, false, nullptr);
  } else {
    char nk[24], m[96], sb[128];
    bluetti_logsend_nick(nk, sizeof(nk));
    int ls = bluetti_logsend_state(m, sizeof(m));
    if (!nk[0]) snprintf(sb, sizeof(sb), "set a nickname first");
    else if (ls) snprintf(sb, sizeof(sb), "%s", m);
    else snprintf(sb, sizeof(sb), "as %s  -  all logs as one ZIP", nk);
    setRow(list, y, "SEND LOGS NOW", sb, ls == 2 ? C_GREEN : ls == 3 ? C_AMBER : C_LIGHT, !nk[0], [](lv_event_t *) {
      char n2[24];
      bluetti_logsend_nick(n2, sizeof(n2));
      if (!n2[0]) { g_nickBuf[0] = 0; g_nickMsg[0] = 0; showNick(false); return; }  // no name: set it now
      if (!bluetti_logsend_now()) bluetti_sound_error();
      showDiag();
    });
    setRow(list, y, "AUTO SEND AFTER A CRASH", bluetti_logsend_auto() ? "on  -  tap to turn off" : "off  -  tap to turn on",
           C_LIGHT, false, [](lv_event_t *) { bluetti_logsend_set_auto(!bluetti_logsend_auto()); showDiag(); });
  }
  setSection(list, y, "SEND TO A PHONE");
  setRow(list, y, "ALL LOGS AS A ZIP", "show a QR: the phone saves one ZIP, then send it by LINE", C_LIGHT, true,
         [](lv_event_t *) { showLogQr(); });
  setSection(list, y, "DOWNLOAD IN A BROWSER");
  bool wconn = bluetti_wifi_state() == BW_CONNECTED;
  char url[48];
  if (wconn) snprintf(url, sizeof(url), "http://%s/sd", bluetti_wifi_ip());
  else snprintf(url, sizeof(url), "Wi-Fi off");
  setRowR(list, y, "SD CARD FILES", "open on a phone / PC on the same Wi-Fi", url, wconn ? C_GREEN : C_DIM, nullptr);
  {
    char sdUrl[48];
    snprintf(sdUrl, sizeof(sdUrl), "http://%s.local/sd", bluetti_web_host()[0] ? bluetti_web_host() : bluetti_tab_host());
    setRowR(list, y, "OR", "if the address above does not open", sdUrl, C_LIGHT, nullptr);
  }
  if (g_diagScroll > 0) {
    lv_obj_update_layout(list);
    lv_obj_scroll_to_y(list, g_diagScroll, LV_ANIM_OFF);
  }
  g_diagList = list;
  lv_obj_t *back = panel(scr, 1010, 56, 240, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(back, [](lv_event_t *) { g_diagList = nullptr; showSettings(); }, nullptr);
}

// ---- SD CARD files (SETTINGS > SD CARD): look through the card, read a file,
// delete one (hold DELETE). Folders open; ".." goes up. ----
static char g_sdDir[160] = "/sdcard";
static char g_sdName[96] = "";     // the file open in the viewer
static int g_sdTail = 0;           // viewer: 1 = opened at the end (scrolled to the bottom)
static int g_sdPage = 0;           // viewer: which 8 KB page, -1 = the last one
static int g_sdScrollY = 0;
static char g_sdMsg[64] = "";
static void showSdFile();
// ---- a BMP from the SD card (screenshots), full screen; tap to close ----
// 24-bit (BI_RGB) and 16-bit RGB565 (BI_BITFIELDS, older screenshots), up to
// 1280x720. The picture is read into PSRAM and freed when it is closed.
static lv_obj_t *g_bmpView = nullptr;
static lv_image_dsc_t g_bmpDsc;
static uint8_t *g_bmpPx = nullptr;
static void bmpClose(lv_event_t *) {
  if (g_bmpView) { lv_obj_delete(g_bmpView); g_bmpView = nullptr; }
  if (g_bmpPx) {
    lv_image_cache_drop(&g_bmpDsc);  // the next picture reuses this descriptor
    heap_caps_free(g_bmpPx);
    g_bmpPx = nullptr;
  }
}
static bool showBmp(const char *path) {
  FILE *f = fopen(path, "rb");
  if (!f) return false;
  uint8_t h[54];
  bool ok = fread(h, 1, 54, f) == 54 && h[0] == 'B' && h[1] == 'M';
  auto rd16 = [&](int o) { return (uint32_t)h[o] | (uint32_t)h[o + 1] << 8; };
  auto rd32 = [&](int o) { return rd16(o) | rd16(o + 2) << 16; };
  uint32_t off = ok ? rd32(10) : 0, comp = ok ? rd32(30) : 0, bpp = ok ? rd16(28) : 0;
  int32_t w = ok ? (int32_t)rd32(18) : 0, hh = ok ? (int32_t)rd32(22) : 0;
  bool up = hh > 0;  // positive height: rows stored bottom-up
  if (hh < 0) hh = -hh;
  ok = ok && w > 0 && hh > 0 && w <= 1280 && hh <= 720 &&
       ((bpp == 24 && comp == 0) || (bpp == 16 && (comp == 3 || comp == 0)));
  if (!ok) { fclose(f); return false; }
  bmpClose(nullptr);
  uint32_t srow = ((uint32_t)w * (bpp / 8) + 3) & ~3u;  // rows padded to 4 bytes
  g_bmpPx = (uint8_t *)heap_caps_malloc((size_t)w * hh * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  uint8_t *line = (uint8_t *)heap_caps_malloc(srow, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!g_bmpPx || !line) { if (line) heap_caps_free(line); bmpClose(nullptr); fclose(f); return false; }
  fseek(f, off, SEEK_SET);
  for (int32_t y = 0; y < hh && ok; y++) {
    ok = fread(line, 1, srow, f) == srow;
    uint16_t *dst = (uint16_t *)(g_bmpPx + (size_t)(up ? hh - 1 - y : y) * w * 2);
    for (int32_t x = 0; ok && x < w; x++) {
      if (bpp == 16) dst[x] = (uint16_t)(line[x * 2] | line[x * 2 + 1] << 8);  // already RGB565
      else {
        uint8_t b = line[x * 3], g = line[x * 3 + 1], r = line[x * 3 + 2];
        dst[x] = (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
      }
    }
  }
  heap_caps_free(line);
  fclose(f);
  if (!ok) { bmpClose(nullptr); return false; }
  memset(&g_bmpDsc, 0, sizeof(g_bmpDsc));
  g_bmpDsc.header.cf = LV_COLOR_FORMAT_RGB565;
  g_bmpDsc.header.w = w;
  g_bmpDsc.header.h = hh;
  g_bmpDsc.header.stride = w * 2;
  g_bmpDsc.data = g_bmpPx;
  g_bmpDsc.data_size = (uint32_t)w * hh * 2;
  g_bmpView = overlayCard(&g_bmpDsc, bmpClose);
  {  // a BACK button in the lower right (tapping anywhere still closes it)
    lv_obj_t *bk = panel(g_bmpView, 1060, 636, 200, 68, 0x0C141B, C_SKY);
    lv_obj_set_style_border_width(bk, 2, 0);
    lv_obj_set_style_bg_opa(bk, LV_OPA_90, 0);
    lv_obj_center(lbl(bk, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
    lv_obj_remove_flag(bk, LV_OBJ_FLAG_CLICKABLE);  // the tap falls through to the card, which closes
  }
  return true;
}
struct SdEnt { char name[64]; bool dir; long size; time_t mt; };
static void sdSize(char *b, size_t n, long v) {
  if (v >= 1024L * 1024L) snprintf(b, n, "%.1f MB", v / 1048576.0);
  else if (v >= 1024) snprintf(b, n, "%.1f KB", v / 1024.0);
  else snprintf(b, n, "%ld B", v);
}
static void onSdEntry(lv_event_t *e) {
  const char *nm = (const char *)lv_event_get_user_data(e);
  if (!nm) return;
  g_sdMsg[0] = 0;
  if (strcmp(nm, "..") == 0) {
    char *sl = strrchr(g_sdDir, '/');
    if (sl && sl != g_sdDir && strcmp(g_sdDir, "/sdcard") != 0) *sl = 0;
    g_sdScrollY = 0;
    showSdFiles();
    return;
  }
  char full[260];
  snprintf(full, sizeof(full), "%s/%s", g_sdDir, nm);
  struct stat stt;
  if (stat(full, &stt) == 0 && S_ISDIR(stt.st_mode)) {
    if (strlen(full) < sizeof(g_sdDir)) snprintf(g_sdDir, sizeof(g_sdDir), "%s", full);
    g_sdScrollY = 0;
    showSdFiles();
    return;
  }
  snprintf(g_sdName, sizeof(g_sdName), "%s", nm);
  g_sdTail = 0;
  g_sdPage = 0;
  size_t L = strlen(nm);
  if (L > 4 && strcasecmp(nm + L - 4, ".bmp") == 0 && showBmp(full)) return;  // a picture: shown full screen
  showSdFile();
}
// delete a folder with everything in it; returns the number of files removed (-1: failed)
static int sdRmTree(const char *path, int depth = 0) {
  if (depth > 8) return -1;
  int n = 0;
  DIR *d = opendir(path);
  if (!d) return -1;
  while (struct dirent *de = readdir(d)) {
    if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
    char full[300];
    snprintf(full, sizeof(full), "%.200s/%.63s", path, de->d_name);
    struct stat stt;
    if (stat(full, &stt) == 0 && S_ISDIR(stt.st_mode)) {
      int k = sdRmTree(full, depth + 1);
      if (k < 0) { closedir(d); return -1; }
      n += k;
    } else if (remove(full) == 0) {
      n++;
    }
  }
  closedir(d);
  return rmdir(path) == 0 ? n : -1;
}
static void onSdRmDir(lv_event_t *) {  // held: delete the folder on screen, then go up
  if (strcmp(g_sdDir, "/sdcard") == 0) return;  // never the whole card
  char name[64];
  const char *sl = strrchr(g_sdDir, '/');
  snprintf(name, sizeof(name), "%.63s", sl ? sl + 1 : g_sdDir);
  int n = sdRmTree(g_sdDir);
  if (n >= 0) snprintf(g_sdMsg, sizeof(g_sdMsg), "Deleted folder %.24s (%d files)", name, n);
  else { snprintf(g_sdMsg, sizeof(g_sdMsg), "Could not delete: %.40s", name); bluetti_sound_error(); }
  char *up = strrchr(g_sdDir, '/');
  if (up && up != g_sdDir) *up = 0;
  g_sdScrollY = 0;
  showSdFiles();
}
static void onSdScroll(lv_event_t *e) { g_sdScrollY = lv_obj_get_scroll_y((lv_obj_t *)lv_event_get_target(e)); }
static void showSdFiles() {
  g_pendingShow = showSdFiles;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "SD CARD", C_CYAN, &lv_font_montserrat_48, 250, 56);
  lv_obj_t *path = lbl(scr, g_sdDir + 7 /* after /sdcard */, C_SKY, &lv_font_montserrat_28, 520, 70);
  (void)path;
  lv_obj_t *back = panel(scr, 1010, 56, 240, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(back, [](lv_event_t *) {  // one level up; from the top of the card back to SETTINGS
    g_sdMsg[0] = 0;
    g_sdScrollY = 0;
    char *sl = strrchr(g_sdDir, '/');
    if (strcmp(g_sdDir, "/sdcard") != 0 && sl && sl != g_sdDir) { *sl = 0; showSdFiles(); }
    else showSettings();
  }, nullptr);
  if (g_sdMsg[0]) lbl(scr, g_sdMsg, C_AMBER, &lv_font_montserrat_20, 250, 118);

  // read the folder: folders first, then files, each by name
  static SdEnt *ents = nullptr;  // PSRAM, reused
  const int MAXE = 300;
  if (!ents) ents = (SdEnt *)heap_caps_calloc(MAXE, sizeof(SdEnt), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  int n = 0;
  if (ents) {
    if (DIR *d = opendir(g_sdDir)) {
      while (struct dirent *de = readdir(d)) {
        if (de->d_name[0] == '.' || n >= MAXE) continue;
        SdEnt &en = ents[n];
        snprintf(en.name, sizeof(en.name), "%.63s", de->d_name);
        char full[260];
        snprintf(full, sizeof(full), "%.160s/%.63s", g_sdDir, de->d_name);
        struct stat stt;
        bool ok = stat(full, &stt) == 0;
        en.dir = ok ? S_ISDIR(stt.st_mode) : de->d_type == DT_DIR;
        en.size = ok ? (long)stt.st_size : 0;
        en.mt = ok ? stt.st_mtime : 0;
        n++;
      }
      closedir(d);
    }
    std::sort(ents, ents + n, [](const SdEnt &a, const SdEnt &b) {
      if (a.dir != b.dir) return a.dir;
      return strcasecmp(a.name, b.name) < 0;
    });
  }
  lv_obj_t *list = lv_obj_create(scr);
  lv_obj_set_pos(list, 250, 144);
  lv_obj_set_size(list, 1010, 576);
  lv_obj_set_style_bg_opa(list, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(list, 0, 0);
  lv_obj_set_style_pad_all(list, 0, 0);
  lv_obj_set_style_pad_bottom(list, 24, 0);
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  lv_obj_add_event_cb(list, onSdScroll, LV_EVENT_SCROLL_END, nullptr);
  int y = 0;
  if (strcmp(g_sdDir, "/sdcard") != 0) {
    setRow(list, y, ".. (up)", "", C_SKY, false, onSdEntry, LV_EVENT_CLICKED, (void *)"..");
    lv_obj_t *rm = setRow(list, y, "DELETE THIS FOLDER", "hold: the folder and everything in it", 0xF08080, false, onSdRmDir,
                          LV_EVENT_LONG_PRESSED);
    lv_obj_set_style_bg_color(rm, TC(0x2A1012), 0);
    lv_obj_set_style_border_color(rm, TC(0x6B2630), 0);
  }
  if (strcmp(g_sdDir, "/sdcard") == 0) {
    // the Windows app onto the card (PC/DPCOLL.EXE), to take to a PC
    int ps = bluetti_pcapp_state();
    char sub[96];
    if (ps == PCAPP_BUSY) snprintf(sub, sizeof(sub), "downloading... %d%%", bluetti_pcapp_pct());
    else if (ps == PCAPP_DONE) snprintf(sub, sizeof(sub), "saved: PC/DPCOLL.EXE  -  tap to download again");
    else if (ps == PCAPP_ERROR) snprintf(sub, sizeof(sub), "failed: %s", bluetti_pcapp_error());
    else snprintf(sub, sizeof(sub), "kept on the card automatically (PC/DPCOLL.EXE)  -  tap: now");
    setRow(list, y, "PC APP (WINDOWS)", sub, C_GREEN, false, [](lv_event_t *) {
      if (bluetti_wifi_state() != BW_CONNECTED) { snprintf(g_sdMsg, sizeof(g_sdMsg), "Wi-Fi not connected (SETTINGS -> WI-FI)"); showSdFiles(); return; }
      bluetti_pcapp_start();
      showSdFiles();
    }, LV_EVENT_CLICKED);
    if (ps == PCAPP_BUSY) {
      static int lastPct = -1, lastSt = -1;
      lastPct = bluetti_pcapp_pct(); lastSt = ps;
      g_screenTick = [] {  // redraw as the download moves on
        static int n = 0;
        if (++n % 5) return;
        if (bluetti_pcapp_pct() != lastPct || bluetti_pcapp_state() != lastSt) showSdFiles();
      };
    }
  }
  if (n == 0) setRow(list, y, "(empty)", "", C_DIM, false, nullptr);
  for (int i = 0; i < n; i++) {
    char sub[64] = "", sz[16];
    if (ents[i].dir) snprintf(sub, sizeof(sub), "folder");
    else {
      sdSize(sz, sizeof(sz), ents[i].size);
      struct tm tmv;
      if (ents[i].mt > 0 && localtime_r(&ents[i].mt, &tmv) && tmv.tm_year > 100)
        snprintf(sub, sizeof(sub), "%s    %04d-%02d-%02d %02d:%02d", sz, tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
                 tmv.tm_hour, tmv.tm_min);
      else snprintf(sub, sizeof(sub), "%s", sz);
    }
    // the name stays as it is (no translation): raw label over the row
    lv_obj_t *row = setRow(list, y, "", sub, C_LIGHT, true, onSdEntry, LV_EVENT_CLICKED, ents[i].name);
    lv_obj_t *nl = lv_label_create(row);
    lv_label_set_text(nl, ents[i].name);
    lv_obj_set_style_text_font(nl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(nl, TC(ents[i].dir ? C_CYAN : C_LIGHT), 0);
    lv_obj_set_pos(nl, 24, 12);
  }
  lv_obj_update_layout(list);
  if (g_sdScrollY > 0) lv_obj_scroll_to_y(list, g_sdScrollY, LV_ANIM_OFF);
}
static void onSdDelete(lv_event_t *) {  // held: delete the open file
  char full[260];
  snprintf(full, sizeof(full), "%s/%s", g_sdDir, g_sdName);
  bool ok = remove(full) == 0;
  snprintf(g_sdMsg, sizeof(g_sdMsg), ok ? "Deleted: %.40s" : "Could not delete: %.40s", g_sdName);
  if (!ok) bluetti_sound_error();
  showSdFiles();
}
static void showSdFile() {
  g_pendingShow = showSdFile;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  char full[260];
  snprintf(full, sizeof(full), "%s/%s", g_sdDir, g_sdName);
  struct stat stt;
  long size = stat(full, &stt) == 0 ? (long)stt.st_size : -1;
  lv_obj_t *t = lv_label_create(scr);  // the file name as it is
  lv_label_set_text(t, g_sdName);
  lv_obj_set_style_text_font(t, &lv_font_montserrat_28, 0);
  lv_obj_set_style_text_color(t, TC(C_CYAN), 0);
  lv_obj_set_pos(t, 250, 64);
  char sz[24] = "";
  // the whole file, 8 KB a page: |< first, < previous, > next, >| last
  const int CAP = 8192;
  int npages = size > 0 ? (int)((size + CAP - 1) / CAP) : 1;
  if (g_sdPage < 0 || g_sdPage >= npages) g_sdPage = npages - 1;
  long pos = (long)g_sdPage * CAP;
  if (g_sdPage == npages - 1 && size > CAP) pos = size - CAP;  // the last page: a full 8 KB up to the end
  g_sdTail = (npages > 1 && g_sdPage == npages - 1) ? 1 : 0;
  if (size >= 0) sdSize(sz, sizeof(sz), size);
  char pg[48];
  snprintf(pg, sizeof(pg), "%s   %d / %d", sz, g_sdPage + 1, npages);
  lbl(scr, pg, C_DIM, &lv_font_montserrat_20, 250, 100);

  // buttons: pages, delete (hold), back
  static const char *const nav[4] = {LV_SYMBOL_PREV, LV_SYMBOL_LEFT, LV_SYMBOL_RIGHT, LV_SYMBOL_NEXT};
  for (int k = 0; k < 4; k++) {
    bool can = (k < 2) ? g_sdPage > 0 : g_sdPage < npages - 1;
    lv_obj_t *nb = panel(scr, 520 + k * 78, 84, 70, 52, 0x0C141B, can ? C_CYAN : C_GRAY);
    lv_obj_center(lbl(nb, nav[k], can ? C_CYAN : C_GRAYTX, &lv_font_montserrat_28, 0, 0));
    if (can)
      clk(nb, [](lv_event_t *e) {
        int k = (int)(intptr_t)lv_event_get_user_data(e);
        if (k == 0) g_sdPage = 0;
        else if (k == 1) g_sdPage--;
        else if (k == 2) g_sdPage++;
        else g_sdPage = -1;
        showSdFile();
      }, LV_EVENT_CLICKED, (void *)(intptr_t)k);
  }
  lv_obj_t *dl = panel(scr, 840, 64, 200, 72, 0x2A1012, 0x6B2630);
  lv_obj_set_style_border_width(dl, 2, 0);
  lv_obj_center(lbl(dl, "DELETE\n(hold)", 0xF08080, &lv_font_montserrat_20, 0, 0));
  clk(dl, onSdDelete, LV_EVENT_LONG_PRESSED, nullptr);
  lv_obj_t *bk = panel(scr, 1050, 64, 190, 72, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(bk, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(bk, [](lv_event_t *) { showSdFiles(); }, nullptr);

  // the text: this page's 8 KB; other bytes shown as '.'
  char *buf = (char *)heap_caps_malloc(CAP + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  int got = 0, odd = 0;
  if (buf) {
    if (FILE *f = fopen(full, "rb")) {
      if (pos > 0) fseek(f, pos, SEEK_SET);
      got = (int)fread(buf, 1, CAP, f);
      fclose(f);
    }
    for (int i = 0; i < got; i++) {
      unsigned char c = (unsigned char)buf[i];
      if (c == '\n' || c == '\t') continue;
      if (c == '\r') { buf[i] = ' '; continue; }
      if (c < 32 || c >= 127) { buf[i] = '.'; odd++; }
    }
    buf[got] = 0;
  }
  // CSV: shown as a table (the header row from the file's first line, also at the end)
  size_t nl = strlen(g_sdName);
  bool csv = nl > 4 && strcasecmp(g_sdName + nl - 4, ".csv") == 0;
  if (csv && buf && got > 0 && odd <= got / 10) {
    char head[512] = "";
    if (pos > 0) {  // the header lives at the start
      if (FILE *f = fopen(full, "rb")) {
        if (!fgets(head, sizeof(head), f)) head[0] = 0;
        fclose(f);
      }
    }
    char *p = buf;
    if (pos > 0) {  // skip the cut first line
      char *e = strchr(p, '\n');
      p = e ? e + 1 : p + strlen(p);
    }
    // split into lines (at most 200) and cells (at most 16 columns)
    static char **lines = nullptr;  // PSRAM: the screen task's own RAM is short
    if (!lines) lines = (char **)heap_caps_calloc(201, sizeof(char *), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!lines) { free(buf); return; }
    int nlines = 0;
    if (head[0]) {
      char *e = strpbrk(head, "\r\n");
      if (e) *e = 0;
      lines[nlines++] = head;
    }
    while (*p && nlines < 201) {
      char *e = strchr(p, '\n');
      if (e) *e = 0;
      if (*p) lines[nlines++] = p;
      if (!e) break;
      p = e + 1;
    }
    int ncols = 1;
    for (const char *c = lines[0]; nlines && *c; c++) if (*c == ',') ncols++;
    if (ncols > 16) ncols = 16;
    // One label per column (cells joined by line breaks), so the rows line up and
    // LVGL holds a few texts instead of one object per cell (that ran it out of memory).
    char *colTxt = (char *)heap_caps_malloc(got + 600, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    typedef char *Row16[16];
    static Row16 *cells = nullptr;  // PSRAM (13 KB): not on the stack, not in internal RAM
    if (!cells) cells = (Row16 *)heap_caps_calloc(201, sizeof(Row16), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!cells) { free(buf); return; }
    for (int r = 0; r < nlines; r++) {
      char *c = lines[r];
      for (int kk = 0; kk < ncols; kk++) {
        cells[r][kk] = c;
        char *e = (kk < ncols - 1 && c) ? strchr(c, ',') : nullptr;
        if (e) { *e = 0; c = e + 1; }
        else c = (char *)"";
      }
    }
    lv_obj_t *box = lv_obj_create(scr);
    lv_obj_set_pos(box, 250, 146);
    lv_obj_set_size(box, 1000, 566);
    lv_obj_set_style_bg_color(box, TC(C_TILE), 0);
    lv_obj_set_style_border_color(box, TC(C_TILE_BD), 0);
    lv_obj_set_style_pad_all(box, 12, 0);
    lv_obj_set_scroll_dir(box, LV_DIR_ALL);
    int x = 0;
    for (int kk = 0; kk < ncols && colTxt; kk++) {
      for (int part = 0; part < 2; part++) {  // 0: the header cell, 1: the rest of the column
        size_t o = 0;
        int r0 = part ? 1 : 0, r1 = part ? nlines : (nlines ? 1 : 0);
        for (int r = r0; r < r1; r++) {
          size_t L = strlen(cells[r][kk]);
          if (o + L + 2 > (size_t)got + 600) break;
          memcpy(colTxt + o, cells[r][kk], L);
          o += L;
          colTxt[o++] = '\n';
        }
        colTxt[o] = 0;
        lv_obj_t *cl = lv_label_create(box);
        lv_label_set_text(cl, colTxt);
        lv_obj_set_style_text_font(cl, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(cl, TC(part ? C_LIGHT : C_CYAN), 0);
        lv_obj_set_pos(cl, x, part ? 32 : 0);
        if (part) {
          lv_obj_update_layout(cl);
          lv_obj_update_layout(lv_obj_get_child(box, lv_obj_get_child_count(box) - 2));
          int w1 = lv_obj_get_width(cl), w0 = lv_obj_get_width(lv_obj_get_child(box, lv_obj_get_child_count(box) - 2));
          x += (w1 > w0 ? w1 : w0) + 28;
        }
      }
    }
    free(colTxt);
    free(buf);
    if (g_sdTail) { lv_obj_update_layout(box); lv_obj_scroll_to_y(box, LV_COORD_MAX, LV_ANIM_OFF); }
    return;
  }
  lv_obj_t *box = lv_obj_create(scr);
  lv_obj_set_pos(box, 250, 146);
  lv_obj_set_size(box, 1000, 566);
  lv_obj_set_style_bg_color(box, TC(C_TILE), 0);
  lv_obj_set_style_border_color(box, TC(C_TILE_BD), 0);
  lv_obj_set_style_pad_all(box, 12, 0);
  lv_obj_set_scroll_dir(box, LV_DIR_VER);
  lv_obj_t *tx = lv_label_create(box);
  lv_obj_set_width(tx, 970);
  lv_label_set_long_mode(tx, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_font(tx, &lv_font_montserrat_20, 0);
  lv_obj_set_style_text_color(tx, TC(C_LIGHT), 0);
  if (!buf) lv_label_set_text(tx, "(no memory)");
  else if (got == 0) lv_label_set_text(tx, "(empty)");
  else if (odd > got / 10) lv_label_set_text(tx, "(not a text file)");
  else lv_label_set_text(tx, buf);
  free(buf);
  if (g_sdTail) { lv_obj_update_layout(box); lv_obj_scroll_to_y(box, LV_COORD_MAX, LV_ANIM_OFF); }
}

// ---- ECO: auto turn-off of AC / DC output when idle (V2 units) ----
static int g_ecoAcOn, g_ecoAcW, g_ecoAcHrs, g_ecoDcOn, g_ecoDcW, g_ecoDcHrs;
static void onEcoAcOn(lv_event_t *) { g_ecoAcOn = g_ecoAcOn ? 0 : 1; bluetti_ble_set_reg(g_slotEdit, 2017, (uint16_t)g_ecoAcOn); showEco(); }
static void onEcoDcOn(lv_event_t *) { g_ecoDcOn = g_ecoDcOn ? 0 : 1; bluetti_ble_set_reg(g_slotEdit, 2014, (uint16_t)g_ecoDcOn); showEco(); }
static void onEcoAcW(lv_event_t *e) {
  g_ecoAcW += (int)(intptr_t)lv_event_get_user_data(e);
  if (g_ecoAcW < 0) g_ecoAcW = 0;
  if (g_ecoAcW > 300) g_ecoAcW = 300;
  bluetti_ble_set_reg(g_slotEdit, 2019, (uint16_t)g_ecoAcW); showEco();
}
static void onEcoDcW(lv_event_t *e) {
  g_ecoDcW += (int)(intptr_t)lv_event_get_user_data(e);
  if (g_ecoDcW < 0) g_ecoDcW = 0;
  if (g_ecoDcW > 300) g_ecoDcW = 300;
  bluetti_ble_set_reg(g_slotEdit, 2016, (uint16_t)g_ecoDcW); showEco();
}
static void onEcoAcHrs(lv_event_t *) { g_ecoAcHrs = g_ecoAcHrs >= 4 ? 1 : g_ecoAcHrs + 1; bluetti_ble_set_reg(g_slotEdit, 2018, (uint16_t)g_ecoAcHrs); showEco(); }
static void onEcoDcHrs(lv_event_t *) { g_ecoDcHrs = g_ecoDcHrs >= 4 ? 1 : g_ecoDcHrs + 1; bluetti_ble_set_reg(g_slotEdit, 2015, (uint16_t)g_ecoDcHrs); showEco(); }
static void onEcoBack(lv_event_t *) { showConfig(); }
static void onEcoOpen(lv_event_t *) {
  bluetti_live_t L;
  bluetti_ble_get_live(g_slotEdit, &L);
  g_ecoAcOn = L.ecoAcOn ? 1 : 0; g_ecoAcW = L.ecoAcW; g_ecoAcHrs = (L.ecoAcHrs >= 1 && L.ecoAcHrs <= 4) ? L.ecoAcHrs : 2;
  g_ecoDcOn = L.ecoDcOn ? 1 : 0; g_ecoDcW = L.ecoDcW; g_ecoDcHrs = (L.ecoDcHrs >= 1 && L.ecoDcHrs <= 4) ? L.ecoDcHrs : 2;
  showEco();
}
// one ECO output row: ON/OFF, below N W (-/+), for H h (tap)
static void ecoRow(lv_obj_t *scr, int y, const char *label, int on, int w, int hrs,
                   lv_event_cb_t onCb, lv_event_cb_t wCb, lv_event_cb_t hCb) {
  lbl(scr, label, C_DIM, &lv_font_montserrat_28, 250, y - 2);
  lv_obj_t *tb = panel(scr, 250, y + 30, 150, 80, on ? 0x06261B : C_TILE, on ? C_GREEN : C_GRAY);
  lv_obj_set_style_border_width(tb, 2, 0);
  lv_obj_t *tl = lbl(tb, on ? "ON" : "OFF", on ? C_GREEN : C_DIM, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(tl);
  clk(tb, onCb, LV_EVENT_CLICKED, nullptr);
  // threshold: below N W
  lbl(scr, "below", C_DIM, &lv_font_montserrat_14, 420, y + 6);
  lv_obj_t *wm = panel(scr, 420, y + 30, 70, 80, 0x0C141B, C_GRAY);
  lv_obj_set_style_border_width(wm, 2, 0);
  lv_obj_t *wml = lbl(wm, "-", C_SKY, &lv_font_montserrat_48, 0, 0); lv_obj_center(wml);
  clk(wm, wCb, LV_EVENT_CLICKED, (void *)(intptr_t)(-5));
  lv_obj_t *wv = panel(scr, 494, y + 30, 150, 80, C_TILE, C_TILE_BD);
  char wt[16]; snprintf(wt, sizeof(wt), "%d W", w);
  lv_obj_t *wvl = lbl(wv, wt, C_LIGHT, &lv_font_montserrat_28, 0, 0); lv_obj_center(wvl);
  lv_obj_t *wp = panel(scr, 648, y + 30, 70, 80, 0x0C141B, C_GRAY);
  lv_obj_set_style_border_width(wp, 2, 0);
  lv_obj_t *wpl = lbl(wp, "+", C_SKY, &lv_font_montserrat_48, 0, 0); lv_obj_center(wpl);
  clk(wp, wCb, LV_EVENT_CLICKED, (void *)(intptr_t)5);
  // time: for H h
  lbl(scr, "for", C_DIM, &lv_font_montserrat_14, 740, y + 6);
  lv_obj_t *hb = panel(scr, 740, y + 30, 150, 80, C_TILE, C_CYAN);
  lv_obj_set_style_border_width(hb, 2, 0);
  char ht[16]; snprintf(ht, sizeof(ht), "%d h  >", hrs);
  lv_obj_t *hl = lbl(hb, ht, C_LIGHT, &lv_font_montserrat_28, 0, 0); lv_obj_center(hl);
  clk(hb, hCb, LV_EVENT_CLICKED, nullptr);
}
static void showEco() {
  g_pendingShow = showEco;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  char nm[24];
  bluetti_ble_slot_name(g_slotEdit, nm, sizeof(nm));
  char title[56];
  snprintf(title, sizeof(title), "ECO  -  Unit %d  %.16s", g_slotEdit + 1, nm[0] ? nm : "BLUETTI");
  lbl(scr, title, C_CYAN, &lv_font_montserrat_48, 250, 56);
  lbl(scr, "turn the output off when it stays below the power for the time", C_DIM, &lv_font_montserrat_14, 250, 116);
  ecoRow(scr, 170, "AC OUTPUT", g_ecoAcOn, g_ecoAcW, g_ecoAcHrs, onEcoAcOn, onEcoAcW, onEcoAcHrs);
  ecoRow(scr, 330, "DC OUTPUT", g_ecoDcOn, g_ecoDcW, g_ecoDcHrs, onEcoDcOn, onEcoDcW, onEcoDcHrs);
  lbl(scr, "changes apply on the next sync", C_DIM, &lv_font_montserrat_14, 250, 500);
  lv_obj_t *back = panel(scr, 250, 610, 240, 64, 0x0C141B, C_PANEL_BD);
  lv_obj_t *bl = lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(bl);
  clkFast(back, onEcoBack, nullptr);
}
// ---- CONFIG: V2 (AORA/Elite) charge settings for the edited slot ----
// ---- CONFIG: V2 (AORA/Elite) charge settings for the edited slot ----
// Values are read back from the unit; each change is queued and takes effect on
// the next sync. Offered only for connected V2 units (live.cfgValid).
static int g_cfgMax, g_cfgMin, g_cfgMode, g_cfgLift, g_cfgDisp;  // optimistic copy while editing
static const char *DISP_TO[] = {"?", "?", "30 sec", "1 min", "5 min", "never"};  // index = R2067 value
static const char *CHG_MODE[] = {"STANDARD", "SILENT", "TURBO", "?", "CUSTOM"};
static void onCfgMaxDelta(lv_event_t *e) {
  int d = (int)(intptr_t)lv_event_get_user_data(e);
  g_cfgMax += d;
  if (g_cfgMax > 100) g_cfgMax = 100;
  if (g_cfgMax < g_cfgMin + 5) g_cfgMax = g_cfgMin + 5;  // keep limit above floor
  bluetti_ble_set_reg(g_slotEdit, 2023, (uint16_t)g_cfgMax);
  showConfig();
}
static void onCfgMinDelta(lv_event_t *e) {
  int d = (int)(intptr_t)lv_event_get_user_data(e);
  g_cfgMin += d;
  if (g_cfgMin < 0) g_cfgMin = 0;
  if (g_cfgMin > g_cfgMax - 5) g_cfgMin = g_cfgMax - 5;
  bluetti_ble_set_reg(g_slotEdit, 2022, (uint16_t)g_cfgMin);
  showConfig();
}
static void onCfgMode(lv_event_t *) {
  g_cfgMode = g_cfgMode == 0 ? 1 : g_cfgMode == 1 ? 2 : 0;  // STANDARD -> SILENT -> TURBO
  bluetti_ble_set_reg(g_slotEdit, 2020, (uint16_t)g_cfgMode);
  showConfig();
}
static void onCfgLift(lv_event_t *) {
  g_cfgLift = g_cfgLift ? 0 : 1;
  bluetti_ble_set_reg(g_slotEdit, 2021, (uint16_t)g_cfgLift);
  showConfig();
}
static void onCfgDisp(lv_event_t *) {
  g_cfgDisp = (g_cfgDisp >= 5 || g_cfgDisp < 2) ? 2 : g_cfgDisp + 1;
  bluetti_ble_set_reg(g_slotEdit, 2067, (uint16_t)g_cfgDisp);
  showConfig();
}
static void onCfgBack(lv_event_t *) { showSlot(); }
static void onConfigOpen(lv_event_t *) {
  bluetti_live_t L;
  bluetti_ble_get_live(g_slotEdit, &L);
  g_cfgMax = (L.socMax >= 1 && L.socMax <= 100) ? L.socMax : 100;
  g_cfgMin = (L.socMin >= 0 && L.socMin <= 100) ? L.socMin : 0;
  g_cfgMode = (L.chargeMode >= 0 && L.chargeMode <= 4) ? L.chargeMode : 0;
  g_cfgLift = L.powerLift ? 1 : 0;
  g_cfgDisp = (L.dispTimeout >= 2 && L.dispTimeout <= 5) ? L.dispTimeout : 3;
  showConfig();
}
static void showConfig() {
  g_pendingShow = showConfig;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  char nm[24];
  bluetti_ble_slot_name(g_slotEdit, nm, sizeof(nm));
  char title[56];
  snprintf(title, sizeof(title), "CONFIG  -  Unit %d  %.16s", g_slotEdit + 1, nm[0] ? nm : "BLUETTI");
  lbl(scr, title, C_CYAN, &lv_font_montserrat_48, 250, 56);
  lbl(scr, "changes apply on the next sync", C_DIM, &lv_font_montserrat_14, 250, 116);

  // charge limit (upper SOC) and discharge floor (lower SOC)
  stepperRow(scr, 250, 150, "CHARGE LIMIT (stop charging at)", g_cfgMax, "%", 5, onCfgMaxDelta);
  stepperRow(scr, 250, 290, "DISCHARGE FLOOR (stop output at)", g_cfgMin, "%", 5, onCfgMinDelta);

  // charging mode (tap to cycle)
  lbl(scr, "CHARGING MODE", C_DIM, &lv_font_montserrat_28, 250, 426);
  lv_obj_t *mp = panel(scr, 250, 458, 504, 80, C_TILE, C_CYAN);
  lv_obj_set_style_border_width(mp, 2, 0);
  char mv[32];
  snprintf(mv, sizeof(mv), "%s  >", CHG_MODE[g_cfgMode & 7]);
  lv_obj_t *ml = lbl(mp, mv, C_LIGHT, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(ml);
  clk(mp, onCfgMode, LV_EVENT_CLICKED, nullptr);
  lbl(scr, "STANDARD / SILENT (quiet, slower) / TURBO (fastest)", C_DIM, &lv_font_montserrat_14, 250, 548);

  // power lifting (tap to toggle)
  lbl(scr, "POWER LIFTING", C_DIM, &lv_font_montserrat_28, 820, 150);
  lv_obj_t *pl = panel(scr, 820, 182, 300, 80, g_cfgLift ? 0x06261B : C_TILE, g_cfgLift ? C_GREEN : C_GRAY);
  lv_obj_set_style_border_width(pl, 2, 0);
  lv_obj_t *pll = lbl(pl, g_cfgLift ? "ON" : "OFF", g_cfgLift ? C_GREEN : C_DIM, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(pll);
  clk(pl, onCfgLift, LV_EVENT_CLICKED, nullptr);

  // ECO settings (own sub-screen)
  lv_obj_t *eb = panel(scr, 820, 320, 300, 80, 0x0C141B, C_CYAN);
  lv_obj_set_style_border_width(eb, 2, 0);
  lv_obj_t *el = lbl(eb, "ECO SETTINGS >", C_CYAN, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(el);
  clk(eb, onEcoOpen, LV_EVENT_CLICKED, nullptr);

  // screen timeout (tap to cycle)
  lbl(scr, "SCREEN TIMEOUT", C_DIM, &lv_font_montserrat_28, 820, 426);
  lv_obj_t *dp = panel(scr, 820, 458, 300, 80, C_TILE, C_CYAN);
  lv_obj_set_style_border_width(dp, 2, 0);
  char dv[24];
  snprintf(dv, sizeof(dv), "%s  >", DISP_TO[(g_cfgDisp >= 2 && g_cfgDisp <= 5) ? g_cfgDisp : 0]);
  lv_obj_t *dl = lbl(dp, dv, C_LIGHT, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(dl);
  clk(dp, onCfgDisp, LV_EVENT_CLICKED, nullptr);

  lv_obj_t *back = panel(scr, 250, 610, 240, 64, 0x0C141B, C_PANEL_BD);
  lv_obj_t *bl = lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(bl);
  clkFast(back, onCfgBack, nullptr);
}

static void showSlot() {
  g_pendingShow = showSlot;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_liveSub = showSlot;  // auto-refresh so RELINK status change is visible
  g_dumpLbl = nullptr;   // re-created below; the old label died with the screen
  g_flogLbl = nullptr;
  g_screenTick = dumpTick;
  statusBar(scr);
  sidebar(scr, true);
  if (!bluetti_ble_slot_valid(g_slotEdit)) { showDevice(); return; }
  if (bluetti_ble_slot_locked(g_slotEdit)) { openPw(); return; }
  char nm[24];
  bluetti_ble_slot_name(g_slotEdit, nm, sizeof(nm));
  char title[48];
  snprintf(title, sizeof(title), "Unit %d  -  %.20s", g_slotEdit + 1, nm[0] ? nm : "BLUETTI");
  lbl(scr, title, C_CYAN, &lv_font_montserrat_48, 250, 56);

  int capDef = slotCapDef(g_slotEdit, nm);  // effective default from the central model table
  int cap = bluetti_ble_slot_cap_wh(g_slotEdit);
  lbl(scr, "RATED CAPACITY", C_DIM,
      &lv_font_montserrat_28, 250, 126);
  // tappable value field -> opens the 0-9 keypad
  {
    lv_obj_t *cp = panel(scr, 250, 158, 400, 80, C_TILE, C_CYAN);
    lv_obj_set_style_border_width(cp, 2, 0);
    char cv[24];
    snprintf(cv, sizeof(cv), "%d Wh  >", cap == 0 ? capDef : cap);
    lv_obj_t *cl = lbl(cp, cv, C_LIGHT, &lv_font_montserrat_28, 0, 0);
    lv_obj_center(cl);
    clk(cp, onCapOpen, LV_EVENT_CLICKED, nullptr);
  }
  if (cap != 0) {  // typed in by hand (the keypad's AUTO goes back to the model value)
    lv_obj_t *m = lbl(scr, "MANUAL", C_AMBER, &lv_font_montserrat_28, 0, 0);
    lv_obj_align(m, LV_ALIGN_TOP_LEFT, 670, 182);
  }
  // expansion-battery capacity (0 = none); opens the same keypad in expansion mode
  {
    int ex = bluetti_ble_slot_exp_wh(g_slotEdit);
    lbl(scr, "EXP BATTERY", C_DIM, &lv_font_montserrat_28, 840, 126);
    lv_obj_t *xp = panel(scr, 840, 158, 300, 80, C_TILE, C_CYAN);
    lv_obj_set_style_border_width(xp, 2, 0);
    char xv[24];
    snprintf(xv, sizeof(xv), "%d Wh  >", ex == 0 ? expAutoWh(g_slotEdit) : ex);
    lv_obj_t *xl = lbl(xp, xv, C_LIGHT, &lv_font_montserrat_28, 0, 0);
    lv_obj_center(xl);
    clk(xp, onExpOpen, LV_EVENT_CLICKED, nullptr);
    if (ex != 0) lbl(scr, "MANUAL", C_AMBER, &lv_font_montserrat_28, 840, 250);  // typed in by hand
    {
      int wh21 = bluetti_ble_exp21000_wh(g_slotEdit);
      if (wh21 > 0) {  // 21000-capable: the exact detected total
        char h[40];
        snprintf(h, sizeof(h), "21000: %d packs, %d Wh", bluetti_ble_exp21000_count(g_slotEdit), wh21);
        lbl(scr, h, C_DIM, &lv_font_montserrat_14, 840, 312);
      }
    }
    // PACKS screen: per-node SOC / voltage / temperature (networked systems)
    if (bluetti_ble_pack_count(g_slotEdit) > 0) {
      lv_obj_t *pb = panel(scr, 840, 334, 300, 56, 0x0C141B, C_GREEN);
      lv_obj_set_style_border_width(pb, 2, 0);
      lv_obj_center(lbl(pb, "PACKS  >", C_GREEN, &lv_font_montserrat_28, 0, 0));
      clk(pb, onPacksOpen, LV_EVENT_CLICKED, nullptr);
    }
  }
  if (bluetti_relay_up() || bluetti_ble_slot_route(g_slotEdit) != BT_ROUTE_AUTO) {  // which radio carries this unit
    static const char *const rn[3] = {"LINK: AUTO", "LINK: TAB5", "LINK: CORES3"};
    int via = bluetti_ble_slot_via(g_slotEdit);
    lv_obj_t *vb = panel(scr, 840, 402, 300, 56, 0x0C141B, C_CYAN);
    lv_obj_set_style_border_width(vb, 2, 0);
    const bool usb = bluetti_relay_is_dongle();
    lv_obj_center(lbl(vb, usb && bluetti_ble_slot_route(g_slotEdit) == BT_ROUTE_CORES3 ? "LINK: USB" : rn[bluetti_ble_slot_route(g_slotEdit)], C_CYAN, &lv_font_montserrat_28, 0, 0));
    clk(vb, onRoute, LV_EVENT_CLICKED, nullptr);
    lbl(scr, via == 2 ? usb ? "now via the USB dongle" : "now via CoreS3" : via == 1 ? "now via Tab5" : "not linked", C_DIM, &lv_font_montserrat_14, 840, 464);
  }
  stepperRow(scr, 250, 258, "AC STANDBY POWER", bluetti_ble_slot_sb_ac(g_slotEdit), "W", 1, onSbAcDelta);
  stepperRow(scr, 250, 386, "DC STANDBY POWER", bluetti_ble_slot_sb_dc(g_slotEdit), "W", 1, onSbDcDelta);

  lv_obj_t *rb = panel(scr, 250, 520, 240, 70, 0x0C141B, C_PANEL_BD);
  lv_obj_set_style_border_width(rb, 2, 0);
  lv_obj_t *rl = lbl(rb, "RELINK", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(rl);
  clk(rb, onReconnect, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *fb = panel(scr, 510, 520, 240, 70, 0x2A1012, 0x6B2630);
  lv_obj_set_style_border_width(fb, 2, 0);
  lv_obj_t *fl = lbl(fb, "FORGET", 0xF08080, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(fl);
  clk(fb, onSlotForget, LV_EVENT_CLICKED, nullptr);
  {
    lv_obj_t *qb = panel(scr, 770, 520, 240, 70, 0x0C141B, C_CYAN);
    lv_obj_set_style_border_width(qb, 2, 0);
    lv_obj_center(lbl(qb, "BT PASSWORD", C_CYAN, &lv_font_montserrat_28, 0, 0));
    clk(qb, onPwOpen, LV_EVENT_CLICKED, nullptr);
  }
  {
    bluetti_live_t L;
    bluetti_ble_get_live(g_slotEdit, &L);
    if (L.connected && L.cfgValid) {  // V2 charge settings
      lv_obj_t *cb = panel(scr, 510, 610, 300, 64, 0x0C141B, C_CYAN);
      lv_obj_set_style_border_width(cb, 2, 0);
      lv_obj_t *cl = lbl(cb, "CHARGE SETTINGS >", C_CYAN, &lv_font_montserrat_28, 0, 0);
      lv_obj_center(cl);
      clk(cb, onConfigOpen, LV_EVENT_CLICKED, nullptr);
    }
  }
  lv_obj_t *back = panel(scr, 250, 610, 240, 64, 0x0C141B, C_PANEL_BD);
  lv_obj_t *bl = lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(bl);
  clkFast(back, onSlotBack, nullptr);
}


// ---- one common Bluetooth password for every unit (set in SETTINGS) ----
// Only its hash is stored (in bluetti_ble). A registered unit whose own
// password equals it unlocks with no prompt. The text is never kept on the Tab5.
static void onCommonSet() {
  size_t n = strlen(g_cpwBuf);
  if (n != 6 || strchr(g_cpwBuf, ' ') || bluetti_ble_is_recovery(g_cpwBuf)) {
    snprintf(g_cpwMsg, sizeof(g_cpwMsg), "%s", "The password must be exactly 6 characters.");
    g_cpwCol = C_AMBER;
    bluetti_sound_error();
  } else {
    bluetti_ble_common_set(g_cpwBuf);
    memset(g_cpwBuf, 0, sizeof(g_cpwBuf));
    snprintf(g_cpwMsg, sizeof(g_cpwMsg), "%s", "Saved. Matching units now skip the prompt.");
    g_cpwCol = C_GREEN;
  }
  showCommonPw();
}
static void onCommonClear(lv_event_t *) {
  bluetti_ble_common_set("");
  memset(g_cpwBuf, 0, sizeof(g_cpwBuf));
  snprintf(g_cpwMsg, sizeof(g_cpwMsg), "%s", "Cleared.");
  g_cpwCol = C_DIM;
  showCommonPw();
}
static void onCommonBack(lv_event_t *) { memset(g_cpwBuf, 0, sizeof(g_cpwBuf)); showSettings(); }
static void showCommonPw() {
  g_pendingShow = nullptr;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_wifiPwLbl = nullptr;
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "UNIT PASSWORD", C_CYAN, &lv_font_montserrat_48, 250, 56);
  lbl(scr, bluetti_ble_common_is_set() ? "One password for all units  -  set"
                                       : "One password for all units  -  not set",
      C_LIGHT, &lv_font_montserrat_28, 250, 126);
  lbl(scr, "Set the Bluetooth password your units share. A unit that uses it", C_DIM, &lv_font_montserrat_20, 250, 166);
  lbl(scr, "connects with no password prompt. Others still ask.", C_DIM, &lv_font_montserrat_20, 250, 194);
  if (g_cpwMsg[0]) lbl(scr, g_cpwMsg, g_cpwCol, &lv_font_montserrat_28, 250, 222);

  lv_obj_t *box = panel(scr, 250, 270, 360, 60, C_TILE, C_TILE_BD);
  g_wifiPwLbl = lbl(box, "(password)", C_LIGHT, &lv_font_montserrat_28, 12, 14);
  g_kbBuf = g_cpwBuf;
  g_kbMax = 6;
  g_kbShow = showCommonPw;
  g_kbDone = onCommonSet;
  refreshPwLabel();
  lv_obj_t *sh = panel(scr, 626, 270, 110, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(sh, "SHOW", C_SKY, &lv_font_montserrat_28, 0, 0));
  clk(sh, onWifiReveal, LV_EVENT_CLICKED, nullptr);

  pwButton(scr, 756, 270, 200, "< BACK", C_SKY, onCommonBack);  // beside the box: the keyboard is below
  if (bluetti_ble_common_is_set()) pwButton(scr, 972, 270, 200, "CLEAR", C_AMBER, onCommonClear);
  drawKeypad(scr);
}

// ---- NICKNAME: the name the logs are sent to Discord under. Asked at the first
// start (and at every start while it is empty); it cannot be skipped there. ----
static bool g_nickForced = false;
static void onNickDone() {
  int n = (int)strlen(g_nickBuf);
  while (n > 0 && g_nickBuf[n - 1] == ' ') g_nickBuf[--n] = 0;
  if (n < 2) {
    snprintf(g_nickMsg, sizeof(g_nickMsg), "At least 2 characters, please");
    bluetti_sound_error();
    showNick(g_nickForced);
    return;
  }
  bluetti_logsend_set_nick(g_nickBuf);
  bluetti_backup_save();  // the nickname is in the SD backup too
  g_wifiReveal = false;
  g_nickMsg[0] = 0;
  if (g_nickForced) showDashboard();
  else showSettings();
}
static void showNick(bool forced) {
  g_nickForced = forced;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_wifiPwLbl = nullptr;
  statusBar(scr);
  if (!forced) sidebar(scr, true);  // the first time there is no way around it
  int x0 = forced ? 40 : 250;
  lbl(scr, "NICKNAME", C_CYAN, &lv_font_montserrat_48, x0, 56);
  lbl(scr, "The name your logs are sent under, so the developer knows whose they are.", C_LIGHT,
      &lv_font_montserrat_20, x0, 126);
  lbl(scr, "Letters and numbers, 2 to 20. It can be changed later in SETTINGS.", C_DIM, &lv_font_montserrat_20, x0, 158);
  if (g_nickMsg[0]) lbl(scr, g_nickMsg, C_AMBER, &lv_font_montserrat_28, x0, 196);
  if (!g_nickBuf[0]) bluetti_logsend_nick(g_nickBuf, sizeof(g_nickBuf));
  lv_obj_t *box = panel(scr, x0, 270, 480, 60, C_TILE, C_CYAN);
  g_wifiPwLbl = lbl(box, "(nickname)", C_LIGHT, &lv_font_montserrat_28, 12, 14);
  g_kbBuf = g_nickBuf;
  g_kbMax = 20;
  g_kbShow = []() { showNick(g_nickForced); };
  g_kbDone = onNickDone;
  g_wifiReveal = true;  // a name, not a password: shown as typed
  refreshPwLabel();
  if (!forced) pwButton(scr, x0 + 500, 270, 200, "< BACK", C_SKY, [](lv_event_t *) {
    g_wifiReveal = false;
    g_nickMsg[0] = 0;
    g_nickBuf[0] = 0;
    showSettings();
  });
  drawKeypad(scr);
}

// Per-pack live readout for networked battery nodes (each pack's own 6100-block
// over its Modbus slave address): SOC / voltage / current / temperature.
static void onPacksBack(lv_event_t *) { showSlot(); }
static void showPacks() {
  g_pendingShow = showPacks;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_liveSub = showPacks;  // re-render as the poll fills each node's telemetry
  statusBar(scr);
  sidebar(scr, true);
  char nm[24];
  bluetti_ble_slot_name(g_slotEdit, nm, sizeof(nm));
  char title[48];
  snprintf(title, sizeof(title), "PACKS  -  Unit %d  %.12s", g_slotEdit + 1, nm[0] ? nm : "BLUETTI");
  lbl(scr, title, C_CYAN, &lv_font_montserrat_48, 250, 56);

  int n = bluetti_ble_pack_count(g_slotEdit);
  int wh = bluetti_ble_exp21000_wh(g_slotEdit);
  char hdr[48];
  snprintf(hdr, sizeof(hdr), "%d packs    %d Wh total", n, wh > 0 ? wh : 0);
  lbl(scr, hdr, C_DIM, &lv_font_montserrat_28, 250, 122);
  // column headers
  lbl(scr, "MODEL", C_DIM, &lv_font_montserrat_14, 266, 162);
  lbl(scr, "ADDR", C_DIM, &lv_font_montserrat_14, 456, 162);
  lbl(scr, "SOC", C_DIM, &lv_font_montserrat_14, 576, 162);
  lbl(scr, "VOLT", C_DIM, &lv_font_montserrat_14, 736, 162);
  lbl(scr, "CURR", C_DIM, &lv_font_montserrat_14, 916, 162);
  lbl(scr, "TEMP", C_DIM, &lv_font_montserrat_14, 1096, 162);

  for (int i = 0; i < n && i < BLUETTI_MAX_PACKS; i++) {
    bluetti_pack_t pk;
    if (!bluetti_ble_pack_info(g_slotEdit, i, &pk)) continue;
    int y = 186 + i * 58;
    lv_obj_t *row = panel(scr, 250, y, 1000, 50, C_TILE, C_PANEL_BD);
    lv_obj_set_style_border_width(row, 1, 0);
    char c[24];
    lbl(row, pk.model[0] ? pk.model : "pack", C_LIGHT, &lv_font_montserrat_28, 16, 9);
    snprintf(c, sizeof(c), "#%d", pk.slave);
    lbl(row, c, C_DIM, &lv_font_montserrat_28, 206, 9);
    if (pk.soc >= 0) snprintf(c, sizeof(c), "%d%%", pk.soc); else snprintf(c, sizeof(c), "--");
    lbl(row, c, C_GREEN, &lv_font_montserrat_28, 326, 9);
    if (pk.voltDV > 0) snprintf(c, sizeof(c), "%d.%02dV", pk.voltDV / 100, pk.voltDV % 100); else snprintf(c, sizeof(c), "--");
    lbl(row, c, C_SKY, &lv_font_montserrat_28, 486, 9);
    { int a = pk.currDA < 0 ? -pk.currDA : pk.currDA;
      snprintf(c, sizeof(c), "%s%d.%dA", pk.currDA < 0 ? "-" : "", a / 10, a % 10); }
    lbl(row, c, C_SKY, &lv_font_montserrat_28, 666, 9);
    if (pk.tempC > -100) snprintf(c, sizeof(c), "%d C", pk.tempC); else snprintf(c, sizeof(c), "--");
    lbl(row, c, C_LIGHT, &lv_font_montserrat_28, 846, 9);
  }
  if (n == 0) lbl(scr, "no networked packs detected", C_DIM, &lv_font_montserrat_28, 266, 200);

  lv_obj_t *back = panel(scr, 250, 626, 240, 64, 0x0C141B, C_PANEL_BD);
  lv_obj_center(lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0));
  clkFast(back, onPacksBack, nullptr);
}

// 0-9 keypad for entering the rated capacity by hand
static void showCapPad() {
  g_pendingShow = nullptr;
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  char nm[24];
  bluetti_ble_slot_name(g_slotEdit, nm, sizeof(nm));
  char title[48];
  snprintf(title, sizeof(title), g_capEditExp ? "Unit %d  -  EXP BATTERY CAPACITY" : "Unit %d  -  RATED CAPACITY",
           g_slotEdit + 1);
  lbl(scr, title, C_CYAN, &lv_font_montserrat_48, 250, 56);

  // entry display: typed value (one decimal allowed), rounded whole Wh underneath
  lv_obj_t *disp = panel(scr, 250, 150, 420, 110, C_TILE, C_CYAN);
  lv_obj_set_style_border_width(disp, 2, 0);
  char ev[24];
  snprintf(ev, sizeof(ev), "%s Wh", g_capBuf);
  lv_obj_t *el = lbl(disp, ev, C_LIGHT, &lv_font_montserrat_48, 0, 0);
  lv_obj_center(el);
  if (strchr(g_capBuf, '.')) {  // show the rounded value only while a decimal is present
    char rv[24];
    snprintf(rv, sizeof(rv), "rounds to %d Wh", capBufRoundWh());
    lbl(scr, rv, C_SKY, &lv_font_montserrat_28, 250, 268);
  }
  char hint[48];
  if (g_capEditExp)
    snprintf(hint, sizeof(hint), "0 = no expansion battery");
  else
    snprintf(hint, sizeof(hint), "model default: %d Wh", slotCapDef(g_slotEdit, nm));
  lbl(scr, hint, C_DIM, &lv_font_montserrat_28, 250, 312);

  // keypad: 1-9, then . / 0 / DEL
  static const char *keys[12] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", ".", "0", "DEL"};
  for (int i = 0; i < 12; i++) {
    int x = 720 + (i % 3) * 160;
    int y = 130 + (i / 3) * 120;
    lv_obj_t *k = panel(scr, x, y, 140, 100, 0x0C141B, C_SKY);
    lv_obj_set_style_border_width(k, 2, 0);
    lv_obj_t *kl = lbl(k, keys[i], C_LIGHT, &lv_font_montserrat_48, 0, 0);
    lv_obj_center(kl);
    if (i < 9)
      clk(k, onCapDigit, LV_EVENT_CLICKED, (void *)(intptr_t)(i + 1));
    else if (i == 9)
      clk(k, onCapPoint, LV_EVENT_CLICKED, nullptr);
    else if (i == 10)
      clk(k, onCapDigit, LV_EVENT_CLICKED, (void *)(intptr_t)0);
    else
      clkFast(k, onCapBack, nullptr);
  }
  // CLR moved out of the keypad grid (the . key took its slot)
  lv_obj_t *cl = panel(scr, 720, 610, 460, 70, 0x0C141B, C_GRAY);
  lv_obj_set_style_border_width(cl, 2, 0);
  lv_obj_t *cll = lbl(cl, "CLR", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(cll);
  clk(cl, onCapClear, LV_EVENT_CLICKED, nullptr);

  lv_obj_t *dn = panel(scr, 250, 400, 420, 80, 0x0C241B, C_GREEN);
  lv_obj_set_style_border_width(dn, 2, 0);
  lv_obj_t *dl = lbl(dn, "DONE", C_GREEN, &lv_font_montserrat_48, 0, 0);
  lv_obj_center(dl);
  clk(dn, onCapDone, LV_EVENT_CLICKED, nullptr);

  lv_obj_t *au = panel(scr, 250, 500, 200, 80, 0x0C141B, C_GRAY);
  lv_obj_set_style_border_width(au, 2, 0);
  lv_obj_t *aul = lbl(au, "AUTO", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(aul);
  clk(au, onCapAuto, LV_EVENT_CLICKED, nullptr);

  lv_obj_t *bk = panel(scr, 470, 500, 200, 80, 0x0C141B, C_PANEL_BD);
  lv_obj_t *bkl = lbl(bk, "CANCEL", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(bkl);
  clk(bk, onCapCancel, LV_EVENT_CLICKED, nullptr);
}

static void modbusSelfTest() {
  Bytes req = bluetti::buildRead(100, 6);
  char line[64] = {0};
  int n = 0;
  for (auto b : req) n += snprintf(line + n, sizeof(line) - n, "%02x ", b);
  ESP_LOGI(TAG, "read req reg100 x6: %s", line);
}
static void cryptoSelfTest() {
  BluettiCrypto c;
  ESP_LOGI(TAG, "crypto init ok (ready=%d)", (int)c.ready());
}

// Write queued operation-history lines to /sdcard/EVENTS.TXT (UI loop only).
static void eventsFlush() {
  if (!g_evQ || uxQueueMessagesWaiting(g_evQ) == 0) return;
  FILE *f = g_sdOk ? fopen(SD_LOGS "/events.txt", "a") : nullptr;
  unsigned fk, mk; heapInfo(fk, mk);  // heap now ~= the toggle that queued these events
  // DMA-capable internal RAM: what the SD card and HTTPS run short of
  unsigned dk = (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024);
  unsigned dm = (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024);
  UiEvent e;
  while (xQueueReceive(g_evQ, &e, 0) == pdTRUE) {
    char ts[24] = "no clock";
    struct tm t;
    if (nowTm(&t)) strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &t);
    char line[300];
    if (e.unit >= 0)
      snprintf(line, sizeof(line), "%s No.%d %s%s%s%s", ts, e.unit + 1, e.text, e.src[0] ? " (" : "", e.src,
               e.src[0] ? ")" : "");
    else
      snprintf(line, sizeof(line), "%s %s%s%s%s", ts, e.text, e.src[0] ? " (" : "", e.src, e.src[0] ? ")" : "");
    size_t ln = strlen(line);
    snprintf(line + ln, sizeof(line) - ln, "  [heap %uK/%uK dma %uK/%uK]", fk, mk, dk, dm);  // diagnostic suffix
    ESP_LOGI(TAG, "event: %s", line);
    if (f) fprintf(f, "%s\n", line);
  }
  if (f) fclose(f);
}

// Append one CSV line per connected unit, once a minute, to the SD card.
static void sdLogTick() {
  if (!g_sdOk) return;
  static int64_t lastLog = 0;
  int64_t now = esp_timer_get_time();
  if (lastLog != 0 && now - lastLog < 60000000LL) return;
  lastLog = now;

  struct tm t;
  bool haveTime = nowTm(&t);
  char fn[64], ts[24];
  // 8.3-compliant names (FATFS long-filename support is off): YYYYMMDD.csv
  if (haveTime) {
    {
      char dn[40];
      snprintf(dn, sizeof(dn), "%04d%02d%02d.csv", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
      sd_day_dirs(dn);
      sd_path(fn, sizeof(fn), dn);
    }
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M", &t);
  } else {
    snprintf(fn, sizeof(fn), SD_DATA "/notime.csv");
    snprintf(ts, sizeof(ts), "%lu", (unsigned long)(now / 1000000));
  }
  {  // per-minute internal-heap trend (reboot-on-AC-off investigation)
    unsigned fk, mk; heapInfo(fk, mk);
    FILE *hf = fopen(SD_LOGS "/heaplog.csv", "a");
    if (hf) { fprintf(hf, "%s,%u,%u\n", ts, fk, mk); fclose(hf); }
  }
  bool isNew = (access(fn, F_OK) != 0);
  errno = 0;
  FILE *f = fopen(fn, "a");
  if (!f) {
    static bool warned = false;
    if (!warned) {
      ESP_LOGW(TAG, "sd log fopen '%s' failed: errno=%d (%s)", fn, errno, strerror(errno));
      warned = true;
    }
    return;
  }
  if (isNew) fprintf(f, "time,unit,model,soc,ac_in,dc_in,ac_out,dc_out,pack_v,pack_a,temp_c,rem_wh\n");
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    bluetti_live_t L;
    bluetti_ble_get_live(i, &L);
    if (!L.connected) continue;
    fprintf(f, "%s,%d,%s,%d,%d,%d,%d,%d,%.2f,%.1f,%d,%.0f\n", ts, i + 1, L.model, L.soc,
            L.acIn, L.dcIn, L.acOut, L.dcOut, L.packV / 100.0f, L.packI / 10.0f, L.tempC, en[i].remWh);
  }
  fclose(f);
}

// Temporary: where does the time of a screen change go? Runs once before the
// radio starts and once 30 s after boot, and prints the result to the log.
static const bool PERF_LOG = false;  // measurements for the serial log: they cost time at the start
static void perfTest(const char *when) {
  auto now = [] { return (int)esp_timer_get_time(); };
  int t = now();
  uint32_t c = esp_cpu_get_cycle_count();
  volatile uint32_t x = 1;
  ESP_LOGW(TAG, "PERF %s: stack at %p, fast RAM free %u, largest %u, LP RAM free %u, stack left %u", when, (void *)&x,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_RTCRAM), (unsigned)uxTaskGetStackHighWaterMark(nullptr));
  t = now();
  c = esp_cpu_get_cycle_count();
  for (int i = 0; i < 2000000; i++) x = x * 1664525u + 1013904223u;
  int us = now() - t;
  c = esp_cpu_get_cycle_count() - c;
  ESP_LOGW(TAG, "PERF %s: loop %d us, clock %d MHz, LVGL %d.%d.%d, core %d", when, us, (int)(c / (us ? us : 1)),
           lv_version_major(), lv_version_minor(), lv_version_patch(), (int)xPortGetCoreID());
  const size_t n = 2 << 20;
  if (uint8_t *m = (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM)) {
    t = now();
    memset(m, 1, n);
    int w = now() - t;
    t = now();
    uint32_t sum = 0;
    for (size_t i = 0; i < n / 4; i += 8) sum += ((volatile uint32_t *)m)[i];
    int rd = now() - t;
    heap_caps_free(m);
    ESP_LOGW(TAG, "PERF %s: PSRAM write %d MB/s, read %d MB/s", when, (int)(n / w), (int)(n / rd));
  }
  struct tm tmv;
  t = now(); nowTm(&tmv); int tRtc = now() - t;
  t = now(); battRefresh(); int tBat = now() - t;
  t = now();
  for (int i = 0; i < 20; i++) lv_free(lv_malloc(100));
  int tMal = (now() - t) / 20;
  lv_obj_t *scr = lv_screen_active();
  t = now(); barForget(); lv_obj_clean(scr); int tClean = now() - t;
  g_battLbl = nullptr;
  g_bleTag[0] = nullptr;
  t = now();
  lv_obj_t *o = nullptr;
  for (int i = 0; i < 20; i++) o = lv_obj_create(scr);
  int tObj = (now() - t) / 20;
  t = now();
  for (int i = 0; i < 20; i++) lv_obj_set_style_border_width(o, i & 3, 0);
  int tSty = (now() - t) / 20;
  t = now();
  for (int i = 0; i < 20; i++) lbl(scr, "12345", C_LIGHT, &lv_font_montserrat_28, 0, 0);
  int tLbl = (now() - t) / 20;
  ESP_LOGW(TAG, "PERF %s: clock read %d, battery read %d, malloc %d, clean %d us", when, tRtc, tBat, tMal, tClean);
  ESP_LOGW(TAG, "PERF %s: object %d, style %d, label %d us, object in %s", when, tObj, tSty, tLbl,
           esp_ptr_external_ram(o) ? "PSRAM" : "internal RAM");
  for (int k = 0; k < 2; k++) {
    t = now(); showDashboard(); int b = now() - t;
    t = now(); lv_refr_now(nullptr); int d = now() - t;
    unsigned fk, mk;
    heapInfo(fk, mk);
    ESP_LOGW(TAG, "PERF %s: dashboard build %d ms, draw %d ms, RAM %u/%uK", when, b / 1000, d / 1000, fk, mk);
  }
}

// ---- start-up watchdog ----
// After a software restart (the automatic one after an update, say) the radio
// chip (C6) sometimes does not come back, and start-up stops before the screen
// loop runs: the screen stays frozen until the power is switched off and on.
// If the loop has not started 45 s after boot, the C6 is reset by its reset pin
// and the Tab5 restarts. At most twice in a row, so a real fault cannot loop.
static RTC_NOINIT_ATTR uint32_t s_bootWdMagic, s_bootWdTries;
static esp_timer_handle_t s_bootWd = nullptr;
static void bootWdFire(void *) {
  ESP_LOGE(TAG, "start-up stuck for 45 s: resetting the C6 and restarting (try %u)", (unsigned)s_bootWdTries + 1);
  s_bootWdTries++;
#ifdef CONFIG_ESP_HOSTED_SDIO_GPIO_RESET_SLAVE
  const gpio_num_t rp = (gpio_num_t)CONFIG_ESP_HOSTED_SDIO_GPIO_RESET_SLAVE;
#ifdef CONFIG_ESP_HOSTED_SDIO_RESET_ACTIVE_HIGH
  const int on = 1;
#else
  const int on = 0;
#endif
  gpio_reset_pin(rp);
  gpio_set_direction(rp, GPIO_MODE_OUTPUT);
  gpio_set_level(rp, on);
  esp_rom_delay_us(200000);
  gpio_set_level(rp, !on);
  esp_rom_delay_us(50000);
#endif
  esp_restart();
}
static void bootWdStart() {
  if (s_bootWdMagic != 0xB007D06u) { s_bootWdMagic = 0xB007D06u; s_bootWdTries = 0; }  // power-on: fresh count
  if (s_bootWdTries >= 2) return;
  esp_timer_create_args_t a = {};
  a.callback = bootWdFire;
  a.name = "bootwd";
  if (esp_timer_create(&a, &s_bootWd) == ESP_OK) esp_timer_start_once(s_bootWd, 45000000ULL);
}
static void bootWdDone() {  // the screen loop is running: start-up went fine
  if (s_bootWd) { esp_timer_stop(s_bootWd); esp_timer_delete(s_bootWd); s_bootWd = nullptr; }
  s_bootWdTries = 0;
}

// Automatic expansion-battery detection for units without the 21000 report:
// one pack scan per unit per start, a minute after boot, only while EXP is AUTO.
static int g_asSlot = -1;
static bool g_asDone[BLUETTI_MAX_UNITS];
static void expAutoTick() {
  if (g_asSlot >= 0) {
    int n = bluetti_ble_packscan_state();
    if (n == -1) return;  // still scanning
    if (n < 0) { g_asSlot = -1; return; }  // did not run (unit gone): try again next start
    int sum = 0;
    for (int i = 0; i < n; i++) sum += packCapWh(bluetti_ble_pack_model(i));
    g_expAuto[g_asSlot] = sum;
    energyResyncCap(g_asSlot);
    g_asSlot = -1;
    return;
  }
  if (g_packScanPending || esp_timer_get_time() < 60000000LL) return;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    if (g_asDone[i] || !bluetti_ble_slot_valid(i) || bluetti_ble_slot_exp_wh(i) != 0) continue;
    bluetti_live_t L;
    bluetti_ble_get_live(i, &L);
    if (!L.connected || L.packCount <= 1 || bluetti_ble_exp21000_wh(i) >= 0) continue;
    g_asDone[i] = true;
    g_asSlot = i;
    bluetti_ble_packscan_start(i);
    return;
  }
}
// The Wi-Fi / Bluetooth antenna. A switch between the C6 and its two antennas (built in,
// MMCX sockets) hangs on P0 of the IO expander 0x43: low = built in. The board library
// leaves that pin an input without a pull, so nothing held the switch. Very strong signals
// but two of three packets had to be sent again (nonchan 2026-12-24).
// 0 = built in, 1 = MMCX, 2 = as the library leaves it (only to compare). Returns what
// the line was before, -1 = not read.
extern "C" int bluetti_antenna(int how) {
  auto &bus = espp::M5StackTab5::get().internal_i2c();
  uint8_t in = 0, out = 0, dir = 0;
  if (!bus.read_at_register(0x43, 0x0F, &in, 1) || !bus.read_at_register(0x43, 0x05, &out, 1) || !bus.read_at_register(0x43, 0x03, &dir, 1)) return -1;
  uint8_t o[2] = {0x05, (uint8_t)(how == 1 ? out | 1 : out & ~1)}, d[2] = {0x03, (uint8_t)(how == 2 ? dir & ~1 : dir | 1)};
  bus.write(0x43, o, 2);
  uint8_t hz = 0;
  if (how != 2 && bus.read_at_register(0x43, 0x07, &hz, 1) && (hz & 1)) { uint8_t z[2] = {0x07, (uint8_t)(hz & ~1)}; bus.write(0x43, z, 2); }
  bus.write(0x43, d, 2);
  return (in & 1) | (dir & 1) << 1;  // bit 1: it was driven
}
static int g_antWas = -1;
// for the speed test: the backlight off, and back as it was
extern "C" void bluetti_light_test(bool off) {
  espp::M5StackTab5::get().brightness(off ? 0.0f : briPhys(g_alsEnable && g_alsBri > 0 ? g_alsBri : g_brightness));
}
static void uiMain(void *) {
  ESP_LOGI(TAG, "=== BLUETTI Tab5 — touch dashboard ===");

  // Keep the idle CPU clock from dropping to ~40 MHz (which made the first touch
  // after a long idle lag). Overrides the auto DFS floor. The requested vs actual
  // min and the result are recorded in boot.txt (viewable at bluetti.local) so no
  // serial cable is needed; if P4 rejects CPU_MIN_MHZ, try 40, 240 or 360.
  char pmInfo[48] = "";
  {
    esp_pm_config_t pm = {};
    pm.max_freq_mhz = 360;
    pm.min_freq_mhz = CPU_MIN_MHZ;
    pm.light_sleep_enable = false;
    esp_err_t pmerr = esp_pm_configure(&pm);
    esp_pm_config_t got = {};
    esp_pm_get_configuration(&got);
    snprintf(pmInfo, sizeof pmInfo, " cpumin=%d->%d(%s)", CPU_MIN_MHZ, got.min_freq_mhz,
             pmerr == ESP_OK ? "ok" : esp_err_to_name(pmerr));
    ESP_LOGI(TAG, "pm:%s max=360", pmInfo);
  }
  bluetti_power_begin();  // full speed in use, slower when untouched, slowest with the screen off

  modbusSelfTest();
  cryptoSelfTest();

  // Initialize NVS FIRST. A full-chip reflash (e.g. EasyLoader/merged bin) wipes
  // the NVS partition to 0xFF; it must be erased + formatted before anything —
  // SD restore, BLE slots, Wi-Fi creds — opens a namespace, or every nvs_open
  // fails and nothing can be restored or saved. idf.py flash leaves NVS intact,
  // which is why this only bit after a packed-binary flash.
  {
    esp_err_t nvserr = nvs_flash_init();
    if (nvserr == ESP_ERR_NVS_NO_FREE_PAGES || nvserr == ESP_ERR_NVS_NEW_VERSION_FOUND) {
      ESP_LOGW(TAG, "NVS needs format (%s) — erasing", esp_err_to_name(nvserr));
      nvs_flash_erase();
      nvserr = nvs_flash_init();
    }
    ESP_LOGI(TAG, "NVS init: %s", esp_err_to_name(nvserr));
  }
  bluetti_ota_boot_check();  // was the last update rolled back?
  bootWdStart();             // a start-up that hangs (radio chip after a soft restart) recovers itself

  auto &tab5 = espp::M5StackTab5::get();
  tab5.initialize_io_expanders();
  g_antWas = bluetti_antenna(0);
  if (!tab5.initialize_lcd()) {
    ESP_LOGE(TAG, "LCD init failed");
    while (true) vTaskDelay(pdMS_TO_TICKS(1000));
  }
  size_t px = tab5.display_width() * tab5.display_height();
  if (!tab5.initialize_display(px)) {
    ESP_LOGE(TAG, "display init failed");
    while (true) vTaskDelay(pdMS_TO_TICKS(1000));
  }
  lv_display_t *disp = lv_display_get_default();
  lv_display_set_rotation(disp, LV_DISPLAY_ROTATION_90);
  tab5.brightness(0.0f);  // dark until the opening screen is drawn (no blue / blank screen at start)

  if (!tab5.initialize_touch()) {
    ESP_LOGW(TAG, "touch init failed (continuing without touch)");
  }
  touchTune();
  lv_display_add_event_cb(disp, perfStart, LV_EVENT_REFR_START, nullptr);
  lv_display_add_event_cb(disp, perfDrawn, LV_EVENT_REFR_READY, nullptr);
  g_perf.since = esp_timer_get_time();

  ESP_LOGI(TAG, "display %ux%u (landscape)", (unsigned)lv_display_get_horizontal_resolution(disp),
           (unsigned)lv_display_get_vertical_resolution(disp));

  g_evQ = xQueueCreate(16, sizeof(UiEvent));  // operation history (EVENTS.TXT)
  bluetti_light_begin();  // external light PWM on Port.A
  bluetti_sound_begin();  // UI beeps on the speaker
  bluetti_mic_begin();
  bluetti_wake_begin();
  tab5.initialize_battery_monitoring();  // Tab5's own battery (INA226)
  // The charger stays off here; qc_apply() starts it below if a battery is present.

  g_rtcReady = tab5.initialize_rtc();  // RX8130CE real-time clock
  ESP_LOGI(TAG, "RTC %s", g_rtcReady ? "ready" : "unavailable");
  syncSysFromRtc(false);  // before the SD card: file dates right from boot
  {
    espp::M5StackTab5::SdCardConfig cfg;  // defaults: no format, 5 files
    g_sdOk = tab5.initialize_sdcard(cfg) && tab5.is_sd_card_available();
    ESP_LOGI(TAG, "SD card %s", g_sdOk ? "mounted" : "not detected");
    if (g_sdOk) bluetti_sd_migrate();  // DATA / LOGS / SCREEN folders; old flat files moved in
  }
  // Why did we (re)boot? Logged to serial and to boot.txt so an unexpected
  // restart (e.g. while the external light is on) can be diagnosed afterwards.
  const char *rr = "other";
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: rr = "POWERON (power applied / lost)"; break;
    case ESP_RST_BROWNOUT: rr = "BROWNOUT (supply voltage dip)"; break;
    case ESP_RST_PANIC: rr = "PANIC (firmware crash)"; break;
    case ESP_RST_INT_WDT: rr = "INT_WDT (watchdog)"; break;
    case ESP_RST_TASK_WDT: rr = "TASK_WDT (watchdog)"; break;
    case ESP_RST_WDT: rr = "WDT (watchdog)"; break;
    case ESP_RST_SW: rr = "SW (software restart)"; break;
    case ESP_RST_EXT: rr = "EXT (reset pin)"; break;
    case ESP_RST_USB: rr = "USB (reset by USB)"; break;
    default: break;
  }
  int rrNum = (int)esp_reset_reason();
  ESP_LOGW(TAG, "reset reason: %s (code %d)", rr, rrNum);
  if (g_sdOk) {  // diagnostic: can we actually write to the card?
    errno = 0;
    FILE *tf = fopen(SD_LOGS "/boot.txt", "a");
    if (tf) {
      struct tm bt;
      char bts[24] = "no clock";
      if (nowTm(&bt)) strftime(bts, sizeof(bts), "%Y-%m-%d %H:%M:%S", &bt);
      unsigned fk, mk; heapInfo(fk, mk);
      fprintf(tf, "boot %s reason=%s code=%d heap_free=%uK max=%uK ver=%s slot=%s%s%s\n", bts, rr, rrNum, fk, mk,
              bluetti_ota_version(), bluetti_ota_slot(), bluetti_ota_rolled_back() ? " UPDATE-ROLLED-BACK" : "", pmInfo);
      fclose(tf);
      ESP_LOGI(TAG, "SD write test OK (" SD_LOGS "/boot.txt)");
    } else {
      ESP_LOGW(TAG, "SD write test FAILED: fopen errno=%d (%s)", errno, strerror(errno));
    }
  }
  // After a reflash wipes NVS, pull settings back from the SD backup BEFORE the
  // modules load from NVS, so registered units and settings survive.
  if (g_sdOk && bluetti_backup_restore_if_needed())
    ESP_LOGI(TAG, "settings restored from SD backup");

  bluetti_stats_begin();  // energy statistics (NVS)
  bluetti_c6_bus_begin();  // 20 or 40 MHz to the C6, before anything uses it
  ui_settings_load();     // brightness + sleep timeout + volume + auto-dim + fast-charge
  {
    esp_reset_reason_t rr = esp_reset_reason();
    bool abnormal = rr == ESP_RST_PANIC || rr == ESP_RST_INT_WDT || rr == ESP_RST_TASK_WDT || rr == ESP_RST_WDT;
    if (s_alsInflight == ALS_INFLIGHT && abnormal && g_alsEnable) {
      g_alsEnable = 0;  // the camera was on when it froze: off for this boot, so it can't loop
      g_alsCrashed = true;
      ui_event(-1, "light sensor off (froze with camera)", "");
    }
    s_alsInflight = 0;
    if (abnormal && g_bb.magic != 0xB1ACB0C5)
      ui_event(-1, "blackbox: empty - the power was cut (power button or supply), not a freeze", "");
    if (abnormal && g_bb.magic == 0xB1ACB0C5) {
      static const char *sn[BB_SLOTS] = {"main", "ble0", "ble1", "cam", "net", "sd"};
      char line[200];
      int n = snprintf(line, sizeof(line), "blackbox:");
      for (int i = 0; i < BB_SLOTS && n < (int)sizeof(line) - 40; i++) {
        if (!g_bb.s[i].ms) continue;
        uint32_t age = g_bb.now - g_bb.s[i].ms;
        if ((i == BB_BLE0 || i == BB_BLE1) && g_bb.s[i].code >= 10)
          n += snprintf(line + n, sizeof(line) - n, " %s=No.%d %s", sn[i], g_bb.s[i].code / 10, bbName(i, g_bb.s[i].code));
        else
          n += snprintf(line + n, sizeof(line) - n, " %s=%s", sn[i], bbName(i, g_bb.s[i].code));
        if (g_bb.s[i].arg) n += snprintf(line + n, sizeof(line) - n, "(%u)", g_bb.s[i].arg);
        n += snprintf(line + n, sizeof(line) - n, " %lu.%lus", (unsigned long)(age / 1000), (unsigned long)(age % 1000 / 100));
      }
      ui_event(-1, line, "");
    }
    bluetti_crash_report([](const char *t) { ui_event(-1, t, ""); });
    memset(&g_bb, 0, sizeof(g_bb));
    g_bb.magic = 0xB1ACB0C5;
  }
  // light sensor task. Internal-RAM stack: the camera start (LDO, interrupts,
  // I2C) must not run on a PSRAM stack.
  // a firmware update asked for before this restart: start only what it needs
  const bool updBoot = bluetti_ota_boot_update();
  if (updBoot) ui_event(-1, "update: start-up for the update (camera, stations and children stay off)", "");
  if (ALS_FEATURE && !updBoot && g_alsEnable) xTaskCreatePinnedToCore(alsTask, "als", 6144, nullptr, 2, nullptr, tskNO_AFFINITY);
  g_battPresent = tab5.read_battery_status().is_present;  // charger still off: a clean reading
  qc_apply();             // start charging if enabled and a battery is present
  bluetti_sound_set_volume(g_volume);

  showDashboard();
  // the opening screen goes up at once, over the dashboard being built, so the
  // empty dashboard is never seen while Bluetooth / Wi-Fi start
  {
    char m[96];
    snprintf(m, sizeof(m), "antenna: built in (its switch was %s before)", g_antWas < 0 ? "not read" : g_antWas & 2 ? "held" : g_antWas & 1 ? "not held, high" : "not held, low");
    ui_event(-1, m, "");
  }
  if (updBoot) showUpdate();  // the update's progress instead
  else showDonate();
  lv_refr_now(nullptr);
  tab5.brightness(briPhys(g_brightness));  // the light comes on with the opening screen already there
  applyAutoDim(true);     // apply dim/normal level for the current time
  ESP_LOGI(TAG, "dashboard built — running LVGL");
  if (PERF_LOG && !updBoot) perfTest("quiet");  // it builds the dashboard twice: never over the update screen

  // Display, SD and settings work: keep this image. Done before the radio starts,
  // so a one-off C6 start failure after an update restarts the new version
  // instead of rolling back to the old one.
  bluetti_ota_begin();

  // Bring up BLE over the C6 (esp-hosted VHCI) and scan. Non-fatal: the UI
  // keeps running even if the radio path isn't ready.
  if (updBoot) bluetti_ble_quiet(true);  // the radio path comes up as usual, but no scan and no stations
  bluetti_ble_start();
  if (!updBoot) bluetti_dongle_boot();  // USB Bluetooth dongle: looked for unless both uses are switched off
  if (!updBoot) bluetti_c6_mem_start();  // the radio chip's own RAM, for the FIRMWARE screen
  if (!updBoot) bluetti_dpc_begin();

  // Wi-Fi on the C6 over the same esp-hosted link. Brought up after BLE so the
  // radio path is already settled; run in its own task so a slow co-processor
  // RPC can never stall the UI loop. If the C6 can't do Wi-Fi this just logs
  // and BLE is unaffected.
  xTaskCreate([](void *) { bluetti_wifi_begin(); vTaskDelete(nullptr); }, "wifi_init", 6144, nullptr, 1, nullptr);
  if (!updBoot) bluetti_logsend_begin();  // logs to Discord: by hand, and once after an abnormal restart
  bluetti_ota_boot_update_go();

  // Run the UI above the BLE poll task (priority 1) so touch and screen
  // transitions stay snappy; the NimBLE host task is higher still, so radio
  // events are handled promptly.
  vTaskPrioritySet(nullptr, 2);

  if (g_donate) g_donateUntil = lv_tick_get() + 6000;  // its ~6 s count from here, start-up done
  uint32_t beat = 0;
  bootWdDone();
  while (true) {
    bb_mark(BB_MAIN, 1);
    lv_timer_handler();
    bb_mark(BB_MAIN, 7);
    static bool perfDone = false;
    if (PERF_LOG && !perfDone && g_screen == 0 && !uiBusy() && esp_timer_get_time() > 30000000) {
      perfDone = true;
      perfTest("radio on");
    }
    const int64_t loopAt = esp_timer_get_time();
    if (!g_perf.build && !uiBusy()) g_perf.press = 0;  // that tap changed no screen
    donateTick();
    {  // no nickname yet: ask for it as soon as the opening screen has gone
      static bool nickChecked = false;
      if (!nickChecked && !g_donate && !updBoot) {  // an update start-up: the update screen stays
        nickChecked = true;
        char nk[24];
        bluetti_logsend_nick(nk, sizeof(nk));
        if (!nk[0]) { g_nickBuf[0] = 0; showNick(true); }
      }
    }
    supportTick();
    // screen sleep: dark after N min idle (or a double tap on the status bar), wake on touch
    {
      uint32_t idle = lv_display_get_inactive_time(NULL);
      bool held = g_sleepWakeAfter && lv_tick_elaps(g_sleepWakeAfter) > 0x80000000u;  // just put to sleep by hand
      if (!held) g_sleepWakeAfter = 0;
      if (g_sleepNow) {
        g_sleepNow = false;
        tab5.brightness(0.0f);
        g_slept = true;
      } else if (g_sleepMin > 0 && !g_slept && idle > (uint32_t)g_sleepMin * 60000u) {
        tab5.brightness(0.0f);
        g_slept = true;
      } else if (g_slept && !held && idle < 500) {
        tab5.brightness(briPhys(g_alsEnable && g_alsBri > 0 ? g_alsBri : g_brightness));
        g_slept = false;
      }
    }
    bluetti_power_tick(lv_display_get_inactive_time(NULL), g_slept);
    // listen hard for nearby devices only while a screen that lists them is open
    bluetti_ble_scan_full(g_lastShow == showDevice || g_lastShow == showDpcPair || g_lastShow == showChildNear || g_lastShow == showPeer);
    bluetti_peer_page(g_lastShow == showPeer);
    bluetti_web_tick();
    bluetti_tether_pause(g_screenTick == wifiTick);  // the Wi-Fi screen has the Wi-Fi to itself
    bb_mark(BB_MAIN, 2);
    sdLogTick();  // CSV logging to SD, once a minute
    bb_mark(BB_MAIN, 3);
    bluetti_backup_tick();  // mirror settings to SD every few minutes
    bb_mark(BB_MAIN, 4);
    eventsFlush();  // operation history -> EVENTS.TXT
    autoDimTick();  // apply time-based night dimming
    bb_mark(BB_MAIN, 5);
    bluetti_wifi_tick();  // master / slave: move back to the preferred network when it's in range
    bb_mark(BB_MAIN, 6);
    if (!updBoot) bluetti_pcapp_tick(g_sdOk);
    if (!updBoot) bluetti_web_name_tick();
    if (!updBoot) bluetti_mic_tick();  // an update start-up needs the memory for itself
    if (bluetti_mic_called()) {  // by its name: as if SPEAK had been pressed
      ui_event(-1, "voice command: called by name", "");
      lv_display_trigger_activity(NULL);  // a dark screen comes on
      if (g_lastShow != showVoice) g_micBack = g_lastShow;
      g_micStep = 0;
      bluetti_sound_tap();
      showVoice();
    }
    if (g_lastShow != showVoice && (bluetti_mic_state() == MIC_LISTEN || bluetti_mic_state() == MIC_SEND)) bluetti_mic_cancel();  // another screen was opened
    bluetti_dpc_tick();  // the Windows app on the card, kept up to date
    bb_mark(BB_MAIN, 7);

    // apply a clock set from the phone browser (/api/time), in the UI thread
    if (g_pendingEpoch > 1700000000L) {
      time_t t = (time_t)g_pendingEpoch + 9 * 3600;  // JST (Asia/Tokyo)
      g_pendingEpoch = 0;
      struct tm tmv;
      gmtime_r(&t, &tmv);
      if (g_rtcReady) espp::M5StackTab5::get().set_rtc_time(tmv);
    }
    // start the web / Siri server once Wi-Fi has an IP (needs netif up)
    if (!g_webStarted && !updBoot && (bluetti_wifi_state() == BW_CONNECTED || bluetti_share_running())) {  // also with only our own Wi-Fi
      bluetti_web_begin();
      g_webStarted = true;
    }

    // Reapply the external light to its pre-reboot level, but only after ~8s of
    // stable uptime. The Grove light's current can reset the board; delaying the
    // restore means a fast reset never re-applies it, so it can't loop. Once the
    // board survives 8s we know early boot is past and it's safe to turn back on.
    static bool g_lightRestored = false;
    if (!g_lightRestored && esp_timer_get_time() > 8000000LL) {
      g_lightRestored = true;
      bluetti_light_restore();
    }

    // live BLE data -> redraw the dashboard only when the shown unit's values
    // actually changed (idle stations no longer trigger constant rebuilds)
    // keep the poll loop aimed at the unit on screen (so it tracks the
    // station's ~1s updates); overview/sub-screens clear it for fair rotation
    if (const int pc = bluetti_peer_cells_wanted(); pc >= 0 && !(g_screen == 3 && g_remote < 0)) bluetti_ble_set_focus(pc, true);  // another Tab5 shows its cells
    else bluetti_ble_set_focus((g_screen == 0 || g_screen == 3) && g_remote < 0 ? cur : -1, g_screen == 3 && g_remote < 0);
    bluetti_dpc_cells_focus(g_screen == 3 && g_remote >= 0 ? g_remote : -1);
    bluetti_dpc_detail_focus(g_screen == 0 && g_remote >= 0 ? g_remote : -1);
    bool moved = applyLive();
    // Rebuilding a screen under a finger loses the tap, and no touch is read while
    // it is drawn: wait for the finger, and draw only what really changed.
    static bool stale = false;
    if (moved || g_uiDirty) stale = true;
    g_uiDirty = false;
    if (stale && !uiBusy()) {
      static uint32_t ovAt = 0;
      if (g_screen != 1) {
        stale = false;
        if (g_screen == 0 && dashChanged()) showDashboard();
        else if (g_screen == 3) showCell();
      } else if (lv_tick_elaps(ovAt) >= 1000) {  // ALL UNITS: at most once a second
        stale = false;
        ovAt = lv_tick_get();
        if (overviewSig() != g_ovSig) showOverview();
      }
    }
    // ALL UNITS: another page was scrolled to: build its cards once it has settled
    if (g_screen == 1 && g_ovBuilt != g_ovPage && !uiBusy()) showOverview();
    // a CoreS3's unit on the single-unit screen: redraw when its values change
    if (g_screen == 0 && g_remote >= 0 && bluetti_dpc_sig() != g_remoteSig && !uiBusy()) showDashboard();
    if (g_screen == 3 && g_remote >= 0 && bluetti_dpc_sig() != g_remoteSig && !uiBusy()) showCell();
    // ALL UNITS with CoreS3 cards: their values come from the CoreS3s, not from the live BLE data
    static uint32_t s_ovDpcAt = 0;
    if (g_screen == 1 && bluetti_dpc_count() > 0 && !uiBusy() && lv_tick_elaps(s_ovDpcAt) >= 1000) {
      s_ovDpcAt = lv_tick_get();
      if (overviewSig() != g_ovSig) showOverview();
    }
    // auto-refresh the DEVICE / slot screen when link status or nearby changes
    if (g_liveSub) {
      unsigned sig = bluetti_ble_nearby_count() * 8 + (bluetti_relay_up() ? 1 : 0) + (bluetti_relay_mismatch() ? 2 : 0);
      for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
        bluetti_live_t L;
        bluetti_ble_get_live(i, &L);
        sig = sig * 31 + bluetti_ble_slot_via(i) * 16 + (L.locked ? 8 : 0) + (L.present ? 4 : 0) + (L.connected ? 2 : 0) + (L.handshaking ? 1 : 0);
        sig = sig * 3 + (bluetti_ble_slot_connfail(i) >= CONNFAIL_HINT ? 1 : 0);
      }
      // On the DEVICE screen also fold in each nearby name, so the list redraws
      // itself the moment a device's model resolves from the plain "BLUETTI"
      // advert to its real name (the model id arrives in a later advert).
      if (g_liveSub == showDevice) {
        sig = sig * 31 + bluetti_dpc_sig() * 7 + bluetti_dpc_near_count();
        if (!bluetti_relay_up()) sig = sig * 31 + bluetti_relay_status(nullptr, 0);
        int nn = bluetti_ble_nearby_count();
        for (int k = 0; k < nn && k < 6; k++) {
          char mac[24], name[24];
          int rssi = 0, iu = -1;
          bool rg = false;
          if (bluetti_ble_nearby_get(k, mac, sizeof(mac), name, sizeof(name), &rssi, &rg, &iu))
            for (const char *p = name; *p; p++) sig = sig * 31 + (unsigned char)*p;
        }
      }
      if ((int)sig != g_subSig && !uiBusy()) {
        g_subSig = (int)sig;
        g_liveSub();  // resetScreen re-arms g_liveSub inside
      }
    }
    if (g_screenTick && beat % 40 == 0) g_screenTick();  // ~400ms, in-place refresh
    if (beat % 50 == 0) bleDotsRefresh();
    if (g_usbBack && (int32_t)(lv_tick_get() - g_usbBack) >= 0) { g_usbBack = 0; usbA(true, "plugged in again"); }
    if (beat % 100 == 0) { carTempRefresh(); barRefresh(); }
    if (beat % 100 == 50) expAutoTick();
    if (beat % 100 == 0) battRefresh();  // ~1s: keep battery/charge state live (no BLE/Wi-Fi dependency)
    // Background firmware check so the dashboard can flag a new version without a
    // manual CHECK: ~20s after boot, then every 15 min. Skipped on sub-screens (the
    // FIRMWARE screen runs its own check) and while an update is in progress.
    if (beat % 100 == 0 && bluetti_wifi_state() == BW_CONNECTED && g_screen != 2) {
      static int64_t s_fwChkAt = 0;
      ota_state_t os = bluetti_ota_state();
      if (os != OTA_CHECKING && os != OTA_UPDATING) {
        int64_t nowu = esp_timer_get_time();
        bool due = s_fwChkAt == 0 ? (nowu > 20000000LL) : (nowu - s_fwChkAt > 900000000LL);
        if (due) { s_fwChkAt = nowu; bluetti_ota_check(); }
      }
      bool was = g_fwNew;
      if (os == OTA_AVAILABLE) g_fwNew = true;
      else if (os == OTA_UPTODATE) g_fwNew = false;
      if (g_fwNew != was && g_screen == 0) showDashboard();  // show/clear the SETUP badge now
    }
    int other = (int)((esp_timer_get_time() - loopAt) / 1000);
    if (other > g_perf.otherMax && beat > 500) g_perf.otherMax = other;
    bb_mark(BB_MAIN, 8);
    vTaskDelay(pdMS_TO_TICKS(10));
    if (++beat % 1000 == 0) ESP_LOGI(TAG, "alive %lu", (unsigned long)(beat / 1000));
  }
}

// ESP-IDF creates the main task while only part of the internal RAM is open. Once
// the program grew (USB host), its stack no longer fitted there and landed in the
// LP RAM: uncached, some 200 CPU clocks per access, so every screen took a second.
// Run everything in a task of our own, with its stack in the fast RAM (the only
// internal RAM with DMA). The main task ends; its stack becomes free memory.
extern "C" void app_main(void) {
  // The system clock runs in UTC (SNTP); the RTC and the screen are Japan time.
  // With the zone set, every file and ZIP stamp uses the same Japan time.
  setenv("TZ", "JST-9", 1);
  tzset();
  en = (UEnergy *)heap_caps_calloc(BLUETTI_MAX_UNITS, sizeof(UEnergy), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!en) en = (UEnergy *)calloc(BLUETTI_MAX_UNITS, sizeof(UEnergy));
  int sp = 0;
  ESP_LOGW(TAG, "main stack at %p, LP RAM free %u", (void *)&sp, (unsigned)heap_caps_get_free_size(MALLOC_CAP_RTCRAM));
  const uint32_t fast = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
  if (xTaskCreatePinnedToCoreWithCaps(uiMain, "ui", 16384, nullptr, 1, nullptr, 0, fast) != pdPASS) {
    ESP_LOGE(TAG, "no fast RAM for the screen task");
    uiMain(nullptr);
  }
}
