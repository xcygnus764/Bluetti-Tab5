// BLUETTI controller — M5Stack Tab5 (ESP32-P4), cyber dashboard.
//
// Landscape 1280x720 via LVGL software rotation of the native-portrait panel.
// Stage: TOUCH interaction on mock data (unit switch, panel cycle, AC/DC/LED
// toggle, long-press -> 4-up overview, STATS/SETUP/LIGHT screens).
// Live BLE data replaces the mock state in the next stage.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <unistd.h>

#include "bluetti_ble.h"
#include "bluetti_crypto.h"
#include "bluetti_light.h"
#include "bluetti_modbus.h"
#include "bluetti_stats.h"
#include "bluetti_trend.h"
#include "nvs.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "m5stack-tab5.hpp"

static const char *TAG = "bluetti_tab5";
using bluetti::Bytes;

// ---- colors ----
#define C_BG 0x0A0E16
#define C_STATUS 0x17304A
#define C_SIDE 0x0D1824
#define C_TILE 0x0C1620
#define C_TILE_BD 0x1D3A4A
#define C_PANEL 0x09131C
#define C_PANEL_BD 0x24505F
#define C_CYAN 0x2FE6D6
#define C_GREEN 0x3EF0A8
#define C_AMBER 0xF5B53A
#define C_GRAY 0x2B3B47
#define C_GRAYTX 0x4A6675
#define C_DIM 0x5B7A8C
#define C_LABEL 0x3B5A6B
#define C_LIGHT 0xD6F3F0
#define C_SKY 0x9FD4DF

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

static Unit units[4] = {
    {"AORA300", 85, true, 2.56f, 23, 1200, 0, 0, 45, true, false, true, 430, 65, 320, 90, 11200, 7400, 42, 98},
    {"AORA300", 61, false, 1.83f, 25, 0, 240, 0, 12, false, true, false, 0, 190, 0, 1260, 980, 15400, 73, 96},
    {"AC180", 44, false, 0.53f, 22, 0, 0, 0, 0, false, false, false, 0, 0, 0, 0, 0, 0, 20, 99},
    {"AC500", 92, true, 4.80f, 24, 2400, 1200, 0, 0, true, false, false, 55, 40, 2400, 1200, 60000, 44000, 110, 94},
};
static int numUnits = 2;  // units currently "paired"
static int cur = 0;
static int panelMode = 0;  // 0=HOUR 1=TOTAL 2=BATT 3=CELL

// snapshot of what the dashboard last drew, so live updates only trigger a
// redraw when the *displayed* unit's visible values actually change.
static Unit g_dashShown;
static int g_dashShownCur = -1;
static int g_dashShownPanel = -1;

// units[i] mirror BLE link slot i.
static bool g_live_connected = false;  // is the *current* unit connected
static int g_screen = 0;               // 0 dashboard, 1 overview, 2 sub-screen
// an auto-refreshing sub-screen (DEVICE/slot): rebuilt when link status changes
static void (*g_liveSub)() = nullptr;
static int g_subSig = -1;
static bool liveUnit(int u) {
  bluetti_live_t L;
  bluetti_ble_get_live(u, &L);
  return L.connected;
}
static int capFor(const char *model) {
  if (strstr(model, "AORA300") || strstr(model, "ELITE")) return 3072;
  if (strstr(model, "AC500")) return 5120;
  if (strstr(model, "AC180")) return 1152;
  if (strstr(model, "AORA10")) return 1024;
  return 0;
}

// ---- per-unit energy integration (real hourly Wh, session total, remaining) ----
struct UEnergy {
  bool init;
  int64_t last;               // us of last integration step
  double totIn, totOut;       // session cumulative Wh
  double hrIn[60], hrOut[60];  // one-minute buckets -> rolling last hour
  int bucket;
  int64_t bucketStart;
  double remWh;               // remaining-energy estimate (finer than integer SOC)
  int lastSoc;
};
static UEnergy en[BLUETTI_MAX_UNITS];

static void energyReset(UEnergy &e, int cap, int soc, int64_t now) {
  e.last = now;
  e.bucketStart = now;
  e.bucket = 0;
  for (int k = 0; k < 60; k++) { e.hrIn[k] = 0; e.hrOut[k] = 0; }
  e.remWh = cap * soc / 100.0f;
  e.lastSoc = soc;
  e.init = true;
}
static void energyStep(int i, const bluetti_live_t &L, int cap) {
  UEnergy &e = en[i];
  int64_t now = esp_timer_get_time();
  if (!e.init) { e.totIn = e.totOut = 0; energyReset(e, cap, L.soc, now); return; }
  float dt_h = (now - e.last) / 3.6e9f;  // microseconds -> hours
  e.last = now;
  if (dt_h <= 0) return;
  if (dt_h > 0.5f) { energyReset(e, cap, L.soc, now); return; }  // long gap
  int inW = L.acIn + L.dcIn, outW = L.acOut + L.dcOut;
  int rolls = 0;
  while (now - e.bucketStart >= 60000000LL && rolls < 60) {
    e.bucketStart += 60000000LL;
    e.bucket = (e.bucket + 1) % 60;
    e.hrIn[e.bucket] = 0;
    e.hrOut[e.bucket] = 0;
    rolls++;
  }
  e.hrIn[e.bucket] += inW * dt_h;
  e.hrOut[e.bucket] += outW * dt_h;
  e.totIn += inW * dt_h;
  e.totOut += outW * dt_h;
  // remaining energy: integrate cell-side watts (V x A, signed) for finer %
  float cellW = (L.packV / 100.0f) * (L.packI / 10.0f);
  e.remWh += cellW * dt_h;
  if (cap > 0) {
    if (e.remWh < 0) e.remWh = 0;
    if (e.remWh > cap) e.remWh = cap;
  }
  if (L.soc != e.lastSoc) { e.remWh = cap * L.soc / 100.0f; e.lastSoc = L.soc; }  // resync drift
}
static void energyClear(int i) { en[i].init = false; }

// Pull every slot's BLE snapshot into units[]. Returns true if anything changed.
static bool applyLive() {
  bool changed = false;
  int count = 0, totalIn = 0, totalOut = 0;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    bool d = bluetti_ble_dirty_take(i);
    if (d) changed = true;
    bluetti_live_t L;
    bluetti_ble_get_live(i, &L);
    if (L.present) count++;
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
    else snprintf(u.model, sizeof(u.model), "...");
    u.soc = L.soc;
    u.charging = (L.chgState == 1);
    u.tempC = (L.tempC > -100) ? L.tempC : 0;
    u.acInW = L.acIn;
    u.acOutW = L.acOut;
    u.dcInW = L.dcIn;
    u.dcOutW = L.dcOut;
    u.acOn = L.acOn;
    u.dcOn = L.dcOn;
    u.ledOn = L.ledOn;
    u.ledMode = L.ledMode;
    u.packV = L.packV;
    u.packI = L.packI;
    u.leftMin = L.minEmpty;
    u.fullMin = L.minFull;
    int cap = bluetti_ble_slot_cap_wh(i);  // user override, else model default
    if (cap == 0) cap = capFor(L.model);
    if (L.connected) {
      energyStep(i, L, cap);
      double hi = 0, ho = 0;
      for (int k = 0; k < 60; k++) { hi += en[i].hrIn[k]; ho += en[i].hrOut[k]; }
      u.hourInWh = (int)(hi + 0.5);
      u.hourOutWh = (int)(ho + 0.5);
      u.totalInWh = (int)(en[i].totIn + 0.5f);
      u.totalOutWh = (int)(en[i].totOut + 0.5f);
      u.remainKWh = en[i].remWh / 1000.0f;
      u.calcPct = cap > 0 ? en[i].remWh / cap * 100.0f : 0;
    } else {
      u.remainKWh = cap ? cap * (L.soc / 100.0f) / 1000.0f : 0;
      u.calcPct = L.soc;
    }
  }
  numUnits = count > 0 ? count : 1;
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
  if (wh >= 1000 || wh <= -1000)
    snprintf(b, n, "%.2f kWh", wh / 1000.0);
  else
    snprintf(b, n, "%d Wh", wh);
}

// ---- tiny widget helpers ----
static lv_obj_t *panel(lv_obj_t *parent, int x, int y, int w, int h, uint32_t bg, uint32_t bd) {
  lv_obj_t *p = lv_obj_create(parent);
  lv_obj_set_pos(p, x, y);
  lv_obj_set_size(p, w, h);
  lv_obj_set_style_bg_color(p, lv_color_hex(bg), 0);
  lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(p, lv_color_hex(bd), 0);
  lv_obj_set_style_border_width(p, 1, 0);
  lv_obj_set_style_radius(p, 8, 0);
  lv_obj_set_style_pad_all(p, 0, 0);
  lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
  return p;
}
static lv_obj_t *lbl(lv_obj_t *parent, const char *t, uint32_t color, const lv_font_t *font, int x, int y) {
  lv_obj_t *l = lv_label_create(parent);
  lv_label_set_text(l, t);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_align(l, LV_ALIGN_TOP_LEFT, x, y);
  return l;
}
// make an object tappable and attach a handler
static void clk(lv_obj_t *o, lv_event_cb_t cb, lv_event_code_t code, void *data) {
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(o, cb, code, data);
}

static void tile(lv_obj_t *parent, int x, int y, int w, int h, const char *label, const char *value,
                 uint32_t valColor) {
  lv_obj_t *t = panel(parent, x, y, w, h, C_TILE, C_TILE_BD);
  lbl(t, label, C_LABEL, &lv_font_montserrat_28, 14, 12);
  lbl(t, value, valColor, &lv_font_montserrat_28, 14, 54);
}

// ---- screens ----
static void showDashboard();
static void showOverview();
static void showLight();
static void showSettings();
static void showStats();

// event handlers
static void onStationTap(lv_event_t *) {
  cur = (cur + 1) % numUnits;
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
  bool nv = !units[cur].acOn;
  units[cur].acOn = nv;
  if (liveUnit(cur)) bluetti_ble_set_output(cur, 0, nv);
  showDashboard();
}
static void onDC(lv_event_t *) {
  bool nv = !units[cur].dcOn;
  units[cur].dcOn = nv;
  if (liveUnit(cur)) bluetti_ble_set_output(cur, 1, nv);
  showDashboard();
}
static void onLED(lv_event_t *) {
  int m = (units[cur].ledMode + 1) & 3;  // off -> cool -> warm -> SOS -> off
  units[cur].ledMode = m;
  units[cur].ledOn = (m != 0);
  if (liveUnit(cur)) bluetti_ble_set_led_mode(cur, m);
  showDashboard();
}
// per-unit toggles used by the 4-up overview cards
static void showOverview();
static void onAcUnit(lv_event_t *e) {
  int i = (int)(intptr_t)lv_event_get_user_data(e);
  bool nv = !units[i].acOn;
  units[i].acOn = nv;
  if (liveUnit(i)) bluetti_ble_set_output(i, 0, nv);
  showOverview();
}
static void onDcUnit(lv_event_t *e) {
  int i = (int)(intptr_t)lv_event_get_user_data(e);
  bool nv = !units[i].dcOn;
  units[i].dcOn = nv;
  if (liveUnit(i)) bluetti_ble_set_output(i, 1, nv);
  showOverview();
}
static void showDevice();
static void onNav(lv_event_t *e) {
  int i = (int)(intptr_t)lv_event_get_user_data(e);
  if (i == 3) showDevice();
  else if (i == 2) showLight();
  else if (i == 1) showSettings();
  else showStats();
}
static void onBack(lv_event_t *) { showDashboard(); }
static void onPickUnit(lv_event_t *e) {
  cur = (int)(intptr_t)lv_event_get_user_data(e);
  showDashboard();
}

static lv_obj_t *resetScreen() {
  g_liveSub = nullptr;  // screens that want live refresh re-arm it after this
  lv_obj_t *scr = lv_screen_active();
  lv_obj_clean(scr);
  lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_all(scr, 0, 0);
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  return scr;
}

static bool g_rtcReady = false;  // RTC (RX8130CE) initialized
static bool g_sdOk = false;      // microSD mounted
// current local time from the RTC; false if the clock isn't set to a sane value
static bool nowTm(struct tm *out) {
  if (!g_rtcReady) return false;
  if (!espp::M5StackTab5::get().get_rtc_time(*out)) return false;
  return (out->tm_year + 1900) >= 2023;
}

static void statusBar(lv_obj_t *scr) {
  lv_obj_t *status = panel(scr, 0, 0, 1280, 52, C_STATUS, 0x2A4A5F);
  lv_obj_set_style_radius(status, 0, 0);
  struct tm t;
  if (nowTm(&t)) {
    char hm[8], dt[20];
    snprintf(hm, sizeof(hm), "%02d:%02d", t.tm_hour, t.tm_min);
    strftime(dt, sizeof(dt), "%d %b %Y", &t);
    lbl(status, hm, 0x39F0DF, &lv_font_montserrat_28, 16, 8);
    lbl(status, dt, 0x7FA6BA, &lv_font_montserrat_14, 150, 18);
  } else {
    lbl(status, "--:--", 0x39F0DF, &lv_font_montserrat_28, 16, 8);
    lbl(status, "SET CLOCK", 0x7FA6BA, &lv_font_montserrat_14, 150, 18);
  }
  // "BLE" + one dot per connected unit, right-aligned
  int connected = 0;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    bluetti_live_t L;
    bluetti_ble_get_live(i, &L);
    if (L.connected) connected++;
  }
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    bool on = i < connected;
    lv_obj_t *d = panel(status, 0, 0, 12, 12, on ? C_GREEN : 0x24414F, on ? C_GREEN : 0x24414F);
    lv_obj_set_style_radius(d, 6, 0);
    lv_obj_set_style_border_width(d, 0, 0);
    lv_obj_align(d, LV_ALIGN_TOP_RIGHT, -20 - (BLUETTI_MAX_UNITS - 1 - i) * 20, 20);
  }
  lv_obj_t *bl = lbl(status, "BLE", connected > 0 ? C_LIGHT : C_DIM, &lv_font_montserrat_14, 0, 18);
  lv_obj_align(bl, LV_ALIGN_TOP_RIGHT, -20 - BLUETTI_MAX_UNITS * 20 - 6, 18);
}

// left sidebar with station button (tap=cycle, long=overview) + nav
static void sidebar(lv_obj_t *scr, bool navActive) {
  lv_obj_t *side = panel(scr, 0, 52, 210, 668, C_SIDE, 0x223A49);
  lv_obj_set_style_radius(side, 0, 0);

  lv_obj_t *stbtn = panel(side, 16, 18, 178, 112, 0x082630, C_CYAN);
  lv_obj_set_style_border_width(stbtn, 2, 0);
  char num[12];
  snprintf(num, sizeof(num), "%d", cur + 1);
  lbl(stbtn, num, C_CYAN, &lv_font_montserrat_48, 20, 18);
  lbl(stbtn, "UNIT", C_CYAN, &lv_font_montserrat_14, 96, 28);
  lbl(stbtn, ">", C_CYAN, &lv_font_montserrat_28, 142, 32);
  // count dots
  for (int i = 0; i < numUnits; i++) {
    lv_obj_t *d = panel(stbtn, 22 + i * 22, 84, 14, 14, i == cur ? C_CYAN : 0x1C3A44, 0x1C3A44);
    lv_obj_set_style_radius(d, 7, 0);
    lv_obj_set_style_border_width(d, 0, 0);
  }
  clk(stbtn, onStationTap, LV_EVENT_SHORT_CLICKED, nullptr);
  clk(stbtn, onStationLong, LV_EVENT_LONG_PRESSED, nullptr);

  // 4 nav buttons spread down the full sidebar height
  const char *navs[] = {"STATS", "SETUP", "LIGHT", "DEVICE"};
  for (int i = 0; i < 4; i++) {
    bool on = navActive && (i == 0);  // highlight handled by caller via showScreen
    lv_obj_t *nv = panel(side, 16, 164 + i * 124, 178, 104, 0x091320, 0x2B4150);
    lv_obj_t *nl = lbl(nv, navs[i], 0x7FA0B2, &lv_font_montserrat_28, 0, 0);
    lv_obj_center(nl);
    clk(nv, onNav, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    (void)on;
  }
}

// True if the displayed unit (or panel mode) differs from what the dashboard
// last drew — i.e. a redraw is actually warranted.
static bool dashChanged() {
  if (cur != g_dashShownCur || panelMode != g_dashShownPanel) return true;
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

static void showDashboard() {
  g_screen = 0;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, false);
  Unit &u = units[cur];
  g_dashShown = u;  // sync snapshot so the live loop won't redraw until data moves
  g_dashShownCur = cur;
  g_dashShownPanel = panelMode;

  const int mx = 228, gx = 22, tw = 335, th = 104, bw = 335;
  char buf[24], l1[64];

  snprintf(l1, sizeof(l1), "Unit %d   -   %.23s", cur + 1, u.model);
  lbl(scr, l1, C_LIGHT, &lv_font_montserrat_28, mx, 64);
  snprintf(buf, sizeof(buf), "%d%%", u.soc);
  uint32_t socCol = u.soc <= 15 ? C_AMBER : (u.soc <= 40 ? C_SKY : C_GREEN);
  lbl(scr, buf, socCol, &lv_font_montserrat_48, mx, 98);
  bool curLive = liveUnit(cur);
  const char *dstate = !curLive ? "CONNECTING" : (u.charging ? "CHARGING" : "IDLE");
  lbl(scr, dstate, !curLive ? C_AMBER : (u.charging ? C_GREEN : C_DIM), &lv_font_montserrat_28, mx + 160, 108);

  char lf[40];
  snprintf(lf, sizeof(lf), "LEFT %dh%02dm", u.leftMin / 60, u.leftMin % 60);
  lv_obj_t *lft = lbl(scr, lf, 0xEAFFF8, &lv_font_montserrat_28, 0, 0);
  lv_obj_align(lft, LV_ALIGN_TOP_RIGHT, -24, 72);
  char ff[40];
  snprintf(ff, sizeof(ff), "FULL %dh%02dm", u.fullMin / 60, u.fullMin % 60);
  lv_obj_t *ful = lbl(scr, ff, C_SKY, &lv_font_montserrat_14, 0, 0);
  lv_obj_align(ful, LV_ALIGN_TOP_RIGHT, -24, 112);

  // tiles: col1 battery, col2 AC, col3 DC / row1 in-side, row2 out-side
  int ty1 = 180, ty2 = ty1 + th + 14;
  char acin[16], dcin[16], acout[16], dcout[16], rem[16], tmp[16];
  snprintf(rem, sizeof(rem), "%.2f kWh", u.remainKWh);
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
  lv_obj_t *sw = panel(scr, mx, 418, 3 * tw + 2 * gx, 72, C_PANEL, C_PANEL_BD);
  clk(sw, onPanelTap, LV_EVENT_CLICKED, nullptr);
  const char *modeName = panelMode == 0 ? "HOUR" : panelMode == 1 ? "TOTAL" : panelMode == 2 ? "REMAIN" : "CELL";
  lbl(sw, modeName, C_CYAN, &lv_font_montserrat_28, 18, 20);
  char a[28], b[28];
  if (panelMode == 2) {
    // remaining energy + a finer % derived from the energy estimate
    snprintf(a, sizeof(a), "%.2f kWh", u.remainKWh);
    snprintf(b, sizeof(b), "%.1f %%", u.calcPct);
  } else if (panelMode == 3) {
    // CoreS3's battery view: pack voltage and cell-side power (V x A)
    float v = u.packV / 100.0f, amp = u.packI / 10.0f;
    int cellW = (int)(v * amp + 0.5f);
    if (cellW < 0) cellW = -cellW;
    snprintf(a, sizeof(a), "%.2f V", v);
    snprintf(b, sizeof(b), "%s %d W", u.charging ? "CELL IN" : "CELL OUT", cellW);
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
  lbl(sw, a, C_GREEN, &lv_font_montserrat_28, 180, 20);
  lbl(sw, b, C_LIGHT, &lv_font_montserrat_28, 520, 20);

  // big buttons
  int by = 506, bh = 184;
  struct {
    const char *name, *on, *off;
    bool state;
    uint32_t onBg, onBd, onTx;
    lv_event_cb_t cb;
  } btns[3] = {
      {"AC", "ON", "OFF", u.acOn, 0x06261B, C_GREEN, C_GREEN, onAC},
      {"DC", "ON", "OFF", u.dcOn, 0x06261B, C_GREEN, C_GREEN, onDC},
      {"LED", "COOL", "OFF", u.ledOn, 0x231A06, C_AMBER, C_AMBER, onLED},
  };
  for (int i = 0; i < 3; i++) {
    uint32_t bg = btns[i].state ? btns[i].onBg : 0x0C141B;
    uint32_t bd = btns[i].state ? btns[i].onBd : C_GRAY;
    uint32_t tx = btns[i].state ? btns[i].onTx : C_GRAYTX;
    lv_obj_t *bt = panel(scr, mx + i * (bw + gx), by, bw, bh, bg, bd);
    lv_obj_set_style_border_width(bt, 2, 0);
    lv_obj_t *n = lbl(bt, btns[i].name, tx, &lv_font_montserrat_28, 0, 0);
    lv_obj_align(n, LV_ALIGN_TOP_MID, 0, 52);
    static const char *ledNm[4] = {"OFF", "COOL", "WARM", "SOS"};
    const char *sub = (i == 2) ? ledNm[u.ledMode & 3] : (btns[i].state ? btns[i].on : btns[i].off);
    lv_obj_t *s = lbl(bt, sub, tx, &lv_font_montserrat_28, 0, 0);
    lv_obj_align(s, LV_ALIGN_TOP_MID, 0, 104);
    clk(bt, btns[i].cb, LV_EVENT_CLICKED, nullptr);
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
  lv_obj_t *b = panel(card, x, y, w, h, on ? 0x0E2A1C : C_TILE, on ? C_GREEN : C_TILE_BD);
  lv_obj_set_style_border_width(b, 2, 0);
  lv_obj_t *t = lbl(b, txt, on ? C_GREEN : C_GRAYTX, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(t);
  clk(b, cb, LV_EVENT_CLICKED, (void *)(intptr_t)unit);
}
static void showOverview() {
  g_screen = 1;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "ALL UNITS", C_CYAN, &lv_font_montserrat_48, 250, 66);
  lbl(scr, "long-press card: single", C_DIM, &lv_font_montserrat_14, 1024, 86);

  const int ox = 250, oy = 128, ow = 497, oh = 274, og = 20;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    int cx = ox + (i % 2) * (ow + og);
    int cy = oy + (i / 2) * (oh + og);
    bool present = (i < numUnits);
    if (!present) {  // empty slot
      lv_obj_t *c = panel(scr, cx, cy, ow, oh, 0x070C11, C_PANEL_BD);
      lv_obj_t *p = lbl(c, "+ ADD UNIT", C_DIM, &lv_font_montserrat_28, 0, 0);
      lv_obj_align(p, LV_ALIGN_CENTER, 0, -14);
      lv_obj_t *s = lbl(c, "(empty slot)", C_DIM, &lv_font_montserrat_14, 0, 0);
      lv_obj_align(s, LV_ALIGN_CENTER, 0, 24);
      continue;
    }
    Unit &u = units[i];
    bool connected = liveUnit(i);
    lv_obj_t *c = panel(scr, cx, cy, ow, oh, C_TILE, i == cur ? C_CYAN : C_TILE_BD);
    lv_obj_set_style_border_width(c, i == cur ? 3 : 1, 0);
    clk(c, onPickUnit, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)i);
    char t[64];
    snprintf(t, sizeof(t), "Unit %d  %.23s", i + 1, connected ? u.model : "...");
    lbl(c, t, C_LIGHT, &lv_font_montserrat_28, 24, 20);
    char soc[16];
    snprintf(soc, sizeof(soc), "%d%%", u.soc);
    uint32_t sc = u.charging ? C_GREEN : (u.soc <= 15 ? C_AMBER : C_LIGHT);
    lbl(c, soc, sc, &lv_font_montserrat_48, 24, 66);
    // state + power, right-aligned
    const char *st = !connected ? "CONNECTING" : (u.charging ? "CHG" : ((u.acOutW + u.dcOutW) > 0 ? "DISCHG" : "STANDBY"));
    uint32_t stc = !connected ? C_AMBER : (u.charging ? C_GREEN : ((u.acOutW + u.dcOutW) > 0 ? C_AMBER : C_DIM));
    lv_obj_t *sl = lbl(c, st, stc, &lv_font_montserrat_28, 0, 0);
    lv_obj_align(sl, LV_ALIGN_TOP_RIGHT, -24, 72);
    char pw[24] = "";
    if (u.charging && (u.acInW + u.dcInW) > 0) { char w[16]; wattStr(u.acInW + u.dcInW, w, sizeof(w)); snprintf(pw, sizeof(pw), "IN %s", w); }
    else if ((u.acOutW + u.dcOutW) > 0) { char w[16]; wattStr(u.acOutW + u.dcOutW, w, sizeof(w)); snprintf(pw, sizeof(pw), "OUT %s", w); }
    if (pw[0]) { lv_obj_t *pl = lbl(c, pw, C_DIM, &lv_font_montserrat_28, 0, 0); lv_obj_align(pl, LV_ALIGN_TOP_RIGHT, -24, 114); }
    // per-unit AC/DC toggles (large, easy to tap)
    char ac[12], dc[12];
    snprintf(ac, sizeof(ac), "AC %s", u.acOn ? "ON" : "OFF");
    snprintf(dc, sizeof(dc), "DC %s", u.dcOn ? "ON" : "OFF");
    ovBtn(c, 24, oh - 98, 215, 78, ac, u.acOn, onAcUnit, i);
    ovBtn(c, 258, oh - 98, 215, 78, dc, u.dcOn, onDcUnit, i);
  }
}

// ---- light screen: external Grove-MOSFET light + station built-in LED ----
static int g_lightLast = 5;  // level restored by ON
static void onLightOn(lv_event_t *) {
  bluetti_light_set(g_lightLast > 0 ? g_lightLast : 5);
  showLight();
}
static void onLightOff(lv_event_t *) {
  int l = bluetti_light_get();
  if (l > 0) g_lightLast = l;
  bluetti_light_set(0);
  showLight();
}
static void onLightMinus(lv_event_t *) {
  int l = bluetti_light_get();
  if (l > 0) {
    l--;
    bluetti_light_set(l);
    if (l > 0) g_lightLast = l;
  }
  showLight();
}
static void onLightPlus(lv_event_t *) {
  int l = bluetti_light_get();
  if (l < 10) {
    l++;
    bluetti_light_set(l);
    g_lightLast = l;
  }
  showLight();
}
static void onLedMode(lv_event_t *e) {
  int m = (int)(intptr_t)lv_event_get_user_data(e);
  units[cur].ledMode = m;  // optimistic: highlight the picked mode at once
  units[cur].ledOn = (m != 0);
  if (liveUnit(cur)) bluetti_ble_set_led_mode(cur, m);
  showLight();
}
static void showLight() {
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "LIGHT", C_AMBER, &lv_font_montserrat_48, 250, 60);

  int lvl = bluetti_light_get();
  bool lit = lvl > 0;

  // external light (Grove MOSFET on Port.A G54): ON / OFF + dim bar
  lbl(scr, "EXTERNAL  -  12V MOSFET", C_DIM, &lv_font_montserrat_14, 250, 118);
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
  const char *lnm[4] = {"OFF", "COOL", "WARM", "SOS"};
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
  clk(back, onBack, LV_EVENT_CLICKED, nullptr);
}

// ---- settings: brightness slider + screen-sleep timeout (persisted) ----
static int g_brightness = 80;  // screen brightness %
static int g_sleepMin = 0;     // screen off after N min idle, 0 = never
static bool g_slept = false;
static lv_obj_t *g_briSlider = nullptr;
static lv_obj_t *g_briVal = nullptr;

static void ui_settings_save() {
  nvs_handle_t h;
  if (nvs_open("uisettings", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_i32(h, "bri", g_brightness);
  nvs_set_i32(h, "slp", g_sleepMin);
  nvs_commit(h);
  nvs_close(h);
}
static void ui_settings_load() {
  nvs_handle_t h;
  if (nvs_open("uisettings", NVS_READONLY, &h) != ESP_OK) return;
  int32_t v;
  if (nvs_get_i32(h, "bri", &v) == ESP_OK && v >= 10 && v <= 100) g_brightness = v;
  if (nvs_get_i32(h, "slp", &v) == ESP_OK && v >= 0) g_sleepMin = v;
  nvs_close(h);
}
static void onBriSlider(lv_event_t *) {
  if (!g_briSlider) return;
  int v = lv_slider_get_value(g_briSlider);
  g_brightness = v;
  espp::M5StackTab5::get().brightness((float)v);
  if (g_briVal) {
    char t[8];
    snprintf(t, sizeof(t), "%d%%", v);
    lv_label_set_text(g_briVal, t);
  }
}
static void onBriReleased(lv_event_t *) { ui_settings_save(); }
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
  showSettings();
}
static void onClockBack(lv_event_t *) { showSettings(); }
static void showClock() {
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "SET CLOCK", C_CYAN, &lv_font_montserrat_48, 250, 56);

  const char *fn[5] = {"YEAR", "MONTH", "DAY", "HOUR", "MIN"};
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
  clk(back, onClockBack, LV_EVENT_CLICKED, nullptr);
}

static void showSettings() {
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "SETTINGS", C_CYAN, &lv_font_montserrat_48, 250, 56);

  // brightness slider (live)
  lbl(scr, "SCREEN BRIGHTNESS", C_DIM, &lv_font_montserrat_28, 250, 122);
  g_briSlider = lv_slider_create(scr);
  lv_obj_set_pos(g_briSlider, 250, 166);
  lv_obj_set_size(g_briSlider, 820, 34);
  lv_slider_set_range(g_briSlider, 10, 100);
  lv_slider_set_value(g_briSlider, g_brightness, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(g_briSlider, lv_color_hex(C_TILE), LV_PART_MAIN);
  lv_obj_set_style_bg_color(g_briSlider, lv_color_hex(C_CYAN), LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(g_briSlider, lv_color_hex(C_CYAN), LV_PART_KNOB);
  lv_obj_add_event_cb(g_briSlider, onBriSlider, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_add_event_cb(g_briSlider, onBriReleased, LV_EVENT_RELEASED, nullptr);
  char bv[8];
  snprintf(bv, sizeof(bv), "%d%%", g_brightness);
  g_briVal = lbl(scr, bv, C_LIGHT, &lv_font_montserrat_28, 1110, 160);

  // screen-sleep timeout
  lbl(scr, "SCREEN SLEEP  (touch wakes)", C_DIM, &lv_font_montserrat_28, 250, 248);
  const int mins[6] = {0, 1, 3, 5, 10, 30};
  const char *mn[6] = {"NEVER", "1m", "3m", "5m", "10m", "30m"};
  for (int i = 0; i < 6; i++) {
    bool on = g_sleepMin == mins[i];
    lv_obj_t *p = panel(scr, 250 + i * 166, 290, 150, 120, 0x0C141B, on ? C_CYAN : C_GRAY);
    lv_obj_set_style_border_width(p, on ? 2 : 1, 0);
    lv_obj_t *l = lbl(p, mn[i], on ? C_CYAN : C_SKY, &lv_font_montserrat_28, 0, 0);
    lv_obj_center(l);
    clk(p, onSleepSel, LV_EVENT_CLICKED, (void *)(intptr_t)mins[i]);
  }

  // clock + storage
  lbl(scr, "CLOCK & STORAGE", C_DIM, &lv_font_montserrat_28, 250, 440);
  lv_obj_t *clkb = panel(scr, 250, 478, 320, 76, 0x0C141B, C_SKY);
  lv_obj_set_style_border_width(clkb, 2, 0);
  lv_obj_t *cl = lbl(clkb, "SET CLOCK >", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(cl);
  clk(clkb, onClockOpen, LV_EVENT_CLICKED, nullptr);
  char sd[48];
  if (g_sdOk) {
    uint32_t mb = 0, fmb = 0;
    espp::M5StackTab5::get().get_sd_card_info(&mb, &fmb);
    snprintf(sd, sizeof(sd), "SD: %u / %u MB free", (unsigned)fmb, (unsigned)mb);
  } else {
    snprintf(sd, sizeof(sd), "SD: not detected");
  }
  lbl(scr, sd, g_sdOk ? C_GREEN : C_DIM, &lv_font_montserrat_28, 610, 500);

  lv_obj_t *back = panel(scr, 250, 584, 220, 64, 0x0C141B, C_PANEL_BD);
  lv_obj_t *bl = lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(bl);
  clk(back, onBack, LV_EVENT_CLICKED, nullptr);
}

// ---- statistics screen (today / month / year energy) ----
static void fmtEnergyF(char *b, size_t n, float wh) {
  if (wh >= 1000.0f)
    snprintf(b, n, "%.2f kWh", wh / 1000.0f);
  else
    snprintf(b, n, "%.0f Wh", wh);
}
static void onStatsReset(lv_event_t *) {
  bluetti_stats_reset();
  showStats();
}
static int g_statsPeriod = 0;  // 0 today, 1 month, 2 year
static void onStatsPeriod(lv_event_t *e) {
  g_statsPeriod = (int)(intptr_t)lv_event_get_user_data(e);
  showStats();
}
// styled empty line chart, Y range [ymin,ymax]
static lv_obj_t *makeChart(lv_obj_t *parent, int x, int y, int w, int h, int ymin, int ymax) {
  lv_obj_t *c = lv_chart_create(parent);
  lv_obj_set_pos(c, x, y);
  lv_obj_set_size(c, w, h);
  lv_obj_set_style_bg_color(c, lv_color_hex(C_TILE), 0);
  lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(c, lv_color_hex(C_TILE_BD), 0);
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
static void showStats() {
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  statusBar(scr);
  sidebar(scr, true);
  char title[40];
  snprintf(title, sizeof(title), "STATISTICS  -  Unit %d", cur + 1);
  lbl(scr, title, C_CYAN, &lv_font_montserrat_48, 250, 56);

  // period tabs (drive the energy summary below)
  const char *pn[3] = {"DAY", "MONTH", "YEAR"};
  for (int i = 0; i < 3; i++) {
    bool on = g_statsPeriod == i;
    lv_obj_t *b = panel(scr, 912 + i * 110, 60, 100, 48, on ? 0x082630 : 0x0C141B, on ? C_CYAN : C_GRAY);
    lv_obj_set_style_border_width(b, on ? 2 : 1, 0);
    lv_obj_t *l = lbl(b, pn[i], on ? C_CYAN : C_SKY, &lv_font_montserrat_28, 0, 0);
    lv_obj_center(l);
    clk(b, onStatsPeriod, LV_EVENT_CLICKED, (void *)(intptr_t)i);
  }

  static int socA[BT_TREND_CAP], inA[BT_TREND_CAP], outA[BT_TREND_CAP];
  int m = bluetti_trend_get(cur, socA, inA, outA);

  // SOC chart
  lbl(scr, "SOC (%)", C_DIM, &lv_font_montserrat_14, 250, 112);
  lv_obj_t *c1 = makeChart(scr, 250, 132, 990, 156, 0, 100);
  lv_chart_set_point_count(c1, m > 0 ? m : 1);
  lv_chart_series_t *ss = lv_chart_add_series(c1, lv_color_hex(C_GREEN), LV_CHART_AXIS_PRIMARY_Y);
  for (int i = 0; i < m; i++) lv_chart_set_next_value(c1, ss, socA[i]);

  // power chart (IN green / OUT sky)
  lbl(scr, "POWER  IN / OUT (W)", C_DIM, &lv_font_montserrat_14, 250, 300);
  lbl(scr, "IN", C_GREEN, &lv_font_montserrat_14, 1140, 300);
  lbl(scr, "OUT", C_SKY, &lv_font_montserrat_14, 1190, 300);
  int pmax = 100;
  for (int i = 0; i < m; i++) {
    if (inA[i] > pmax) pmax = inA[i];
    if (outA[i] > pmax) pmax = outA[i];
  }
  lv_obj_t *c2 = makeChart(scr, 250, 320, 990, 156, 0, pmax);
  lv_chart_set_point_count(c2, m > 0 ? m : 1);
  lv_chart_series_t *sin = lv_chart_add_series(c2, lv_color_hex(C_GREEN), LV_CHART_AXIS_PRIMARY_Y);
  lv_chart_series_t *sout = lv_chart_add_series(c2, lv_color_hex(C_SKY), LV_CHART_AXIS_PRIMARY_Y);
  for (int i = 0; i < m; i++) {
    lv_chart_set_next_value(c2, sin, inA[i]);
    lv_chart_set_next_value(c2, sout, outA[i]);
  }

  // energy summary for the selected period
  bluetti_stats_t st;
  bluetti_stats_get(&st);
  float in = g_statsPeriod == 0 ? st.todayIn : g_statsPeriod == 1 ? st.monthIn : st.yearIn;
  float out = g_statsPeriod == 0 ? st.todayOut : g_statsPeriod == 1 ? st.monthOut : st.yearOut;
  const char *pname = g_statsPeriod == 0 ? "TODAY" : g_statsPeriod == 1 ? "MONTH" : "YEAR";
  lv_obj_t *sp = panel(scr, 250, 492, 990, 66, C_TILE, C_TILE_BD);
  lbl(sp, pname, C_CYAN, &lv_font_montserrat_28, 24, 20);
  char ea[24], eb[24], ins[40], outs[40];
  fmtEnergyF(ea, sizeof(ea), in);
  fmtEnergyF(eb, sizeof(eb), out);
  snprintf(ins, sizeof(ins), "IN  %s", ea);
  snprintf(outs, sizeof(outs), "OUT  %s", eb);
  lbl(sp, ins, C_GREEN, &lv_font_montserrat_28, 260, 20);
  lbl(sp, outs, C_SKY, &lv_font_montserrat_28, 640, 20);

  // session peaks
  int pi = 0, po = 0, ms = 0;
  bluetti_trend_peaks(cur, &pi, &po, &ms);
  lv_obj_t *pp = panel(scr, 250, 566, 990, 60, C_TILE, C_TILE_BD);
  char pk[48];
  snprintf(pk, sizeof(pk), "PEAK IN %dW   OUT %dW   MIN SOC %d%%", pi, po, ms);
  lbl(pp, pk, C_LIGHT, &lv_font_montserrat_28, 24, 14);

  lv_obj_t *rst = panel(scr, 250, 638, 200, 60, 0x2A1012, 0x6B2630);
  lv_obj_set_style_border_width(rst, 2, 0);
  lv_obj_t *rl = lbl(rst, "RESET", 0xF08080, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(rl);
  clk(rst, onStatsReset, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *back = panel(scr, 468, 638, 200, 60, 0x0C141B, C_PANEL_BD);
  lv_obj_t *bl = lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(bl);
  clk(back, onBack, LV_EVENT_CLICKED, nullptr);
}

// ---- device setup: registered slots (left) + nearby devices (right) ----
static int g_slotEdit = 0;
static void showSlot();
static void onSlotOpen(lv_event_t *e) {
  g_slotEdit = (int)(intptr_t)lv_event_get_user_data(e);
  showSlot();
}
static void onRegisterNearby(lv_event_t *e) {
  bluetti_ble_register_nearby((int)(intptr_t)lv_event_get_user_data(e));
  showDevice();
}
static void onDeviceRefresh(lv_event_t *) { showDevice(); }

static void showDevice() {
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_liveSub = showDevice;  // auto-refresh as links connect / nearby appear
  statusBar(scr);
  sidebar(scr, true);
  lbl(scr, "DEVICE", C_CYAN, &lv_font_montserrat_48, 250, 56);

  // left column: registered slots (tap to configure)
  lbl(scr, "REGISTERED", C_DIM, &lv_font_montserrat_14, 250, 118);
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    int y = 142 + i * 128;
    lv_obj_t *p = panel(scr, 250, y, 490, 116, C_TILE, i == cur ? C_CYAN : C_TILE_BD);
    lv_obj_set_style_border_width(p, i == cur ? 2 : 1, 0);
    char hdr[16];
    snprintf(hdr, sizeof(hdr), "Unit %d", i + 1);
    lbl(p, hdr, C_LIGHT, &lv_font_montserrat_28, 20, 16);
    if (!bluetti_ble_slot_valid(i)) {
      lbl(p, "- empty -", C_DIM, &lv_font_montserrat_28, 150, 16);
      continue;
    }
    bluetti_live_t L;
    bluetti_ble_get_live(i, &L);
    char md[24];
    snprintf(md, sizeof(md), "%.20s", L.model[0] ? L.model : "...");
    lbl(p, md, C_SKY, &lv_font_montserrat_28, 150, 16);
    lbl(p, L.connected ? "CONNECTED" : "CONNECTING", L.connected ? C_GREEN : C_AMBER, &lv_font_montserrat_28, 20, 62);
    if (L.connected) {
      char s[24];
      snprintf(s, sizeof(s), "SOC %d%%", L.soc);
      lbl(p, s, C_LIGHT, &lv_font_montserrat_28, 290, 62);
    }
    lv_obj_t *gear = lbl(p, "SETTINGS >", C_SKY, &lv_font_montserrat_14, 0, 0);
    lv_obj_align(gear, LV_ALIGN_BOTTOM_RIGHT, -16, -14);
    clk(p, onSlotOpen, LV_EVENT_CLICKED, (void *)(intptr_t)i);
  }

  // right column: nearby devices (tap to register)
  lbl(scr, "NEARBY  (tap to register)", C_DIM, &lv_font_montserrat_14, 770, 118);
  lv_obj_t *rf = panel(scr, 1110, 108, 130, 46, 0x082630, C_CYAN);
  lv_obj_set_style_border_width(rf, 2, 0);
  lv_obj_t *rfl = lbl(rf, "RESCAN", C_CYAN, &lv_font_montserrat_14, 0, 0);
  lv_obj_center(rfl);
  clk(rf, onDeviceRefresh, LV_EVENT_CLICKED, nullptr);

  int n = bluetti_ble_nearby_count();
  if (n == 0) lbl(scr, "scanning...", C_DIM, &lv_font_montserrat_28, 770, 210);
  int shown = 0;
  for (int i = 0; i < n && shown < 5; i++) {
    char mac[24], name[24];
    int rssi = 0;
    bool reg = false;
    if (!bluetti_ble_nearby_get(i, mac, sizeof(mac), name, sizeof(name), &rssi, &reg)) continue;
    int y = 142 + shown * 100;
    lv_obj_t *p = panel(scr, 770, y, 470, 88, reg ? 0x0A1016 : C_TILE, reg ? C_TILE_BD : C_CYAN);
    lv_obj_set_style_border_width(p, reg ? 1 : 2, 0);
    lbl(p, name, reg ? C_DIM : C_LIGHT, &lv_font_montserrat_28, 18, 10);
    lbl(p, mac, C_DIM, &lv_font_montserrat_14, 18, 52);
    char rs[12];
    snprintf(rs, sizeof(rs), "%d dBm", rssi);
    lv_obj_t *rl = lbl(p, rs, C_DIM, &lv_font_montserrat_14, 0, 0);
    lv_obj_align(rl, LV_ALIGN_BOTTOM_RIGHT, -18, -12);
    if (reg) {
      lv_obj_t *ok = lbl(p, "registered", C_GREEN, &lv_font_montserrat_14, 0, 0);
      lv_obj_align(ok, LV_ALIGN_TOP_RIGHT, -18, 14);
    } else {
      lv_obj_t *add = lbl(p, "+ ADD", C_CYAN, &lv_font_montserrat_28, 0, 0);
      lv_obj_align(add, LV_ALIGN_TOP_RIGHT, -18, 10);
      clk(p, onRegisterNearby, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    shown++;
  }

  lv_obj_t *back = panel(scr, 250, 668, 200, 50, 0x0C141B, C_PANEL_BD);
  lv_obj_t *bl = lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(bl);
  clk(back, onBack, LV_EVENT_CLICKED, nullptr);
}

// ---- per-slot settings: capacity, standby power, relink, forget ----
static void onReconnect(lv_event_t *) {
  bluetti_ble_disconnect(g_slotEdit);
  showSlot();
}
static void onCapDelta(lv_event_t *e) {
  int c = bluetti_ble_slot_cap_wh(g_slotEdit) + (int)(intptr_t)lv_event_get_user_data(e);
  if (c < 0) c = 0;
  bluetti_ble_slot_set_cap_wh(g_slotEdit, c);
  showSlot();
}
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
static void showSlot() {
  g_screen = 2;
  lv_obj_t *scr = resetScreen();
  g_liveSub = showSlot;  // auto-refresh so RELINK status change is visible
  statusBar(scr);
  sidebar(scr, true);
  if (!bluetti_ble_slot_valid(g_slotEdit)) { showDevice(); return; }
  char nm[24];
  bluetti_ble_slot_name(g_slotEdit, nm, sizeof(nm));
  char title[48];
  snprintf(title, sizeof(title), "Unit %d  -  %.20s", g_slotEdit + 1, nm[0] ? nm : "BLUETTI");
  lbl(scr, title, C_CYAN, &lv_font_montserrat_48, 250, 56);

  int capDef = 0;  // show the effective default when unset
  {
    if (strstr(nm, "AORA300") || strstr(nm, "ELITE")) capDef = 3072;
    else if (strstr(nm, "AC500")) capDef = 5120;
    else if (strstr(nm, "AC180")) capDef = 1152;
    else if (strstr(nm, "AORA10")) capDef = 1024;
  }
  int cap = bluetti_ble_slot_cap_wh(g_slotEdit);
  stepperRow(scr, 250, 130, cap == 0 ? "RATED CAPACITY (0 = model default)" : "RATED CAPACITY",
             cap == 0 ? capDef : cap, "Wh", 100, onCapDelta);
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
  lv_obj_t *back = panel(scr, 250, 610, 240, 64, 0x0C141B, C_PANEL_BD);
  lv_obj_t *bl = lbl(back, "< BACK", C_SKY, &lv_font_montserrat_28, 0, 0);
  lv_obj_center(bl);
  clk(back, onSlotBack, LV_EVENT_CLICKED, nullptr);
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
  if (haveTime) {
    snprintf(fn, sizeof(fn), "/sdcard/bluetti_%04d%02d%02d.csv", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M", &t);
  } else {
    snprintf(fn, sizeof(fn), "/sdcard/bluetti_notime.csv");
    snprintf(ts, sizeof(ts), "%lu", (unsigned long)(now / 1000000));
  }
  bool isNew = (access(fn, F_OK) != 0);
  FILE *f = fopen(fn, "a");
  if (!f) return;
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

extern "C" void app_main(void) {
  ESP_LOGI(TAG, "=== BLUETTI Tab5 — touch dashboard ===");
  modbusSelfTest();
  cryptoSelfTest();

  auto &tab5 = espp::M5StackTab5::get();
  tab5.initialize_io_expanders();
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
  tab5.brightness(80.0f);

  if (!tab5.initialize_touch()) {
    ESP_LOGW(TAG, "touch init failed (continuing without touch)");
  }

  ESP_LOGI(TAG, "display %ux%u (landscape)", (unsigned)lv_display_get_horizontal_resolution(disp),
           (unsigned)lv_display_get_vertical_resolution(disp));

  bluetti_light_begin();  // external light PWM on Port.A
  bluetti_stats_begin();  // energy statistics (NVS)
  ui_settings_load();     // brightness + sleep timeout
  tab5.brightness((float)g_brightness);

  g_rtcReady = tab5.initialize_rtc();  // RX8130CE real-time clock
  ESP_LOGI(TAG, "RTC %s", g_rtcReady ? "ready" : "unavailable");
  {
    espp::M5StackTab5::SdCardConfig cfg;  // defaults: no format, 5 files
    g_sdOk = tab5.initialize_sdcard(cfg) && tab5.is_sd_card_available();
    ESP_LOGI(TAG, "SD card %s", g_sdOk ? "mounted" : "not detected");
  }

  showDashboard();
  ESP_LOGI(TAG, "dashboard built — running LVGL");

  // Bring up BLE over the C6 (esp-hosted VHCI) and scan. Non-fatal: the UI
  // keeps running even if the radio path isn't ready.
  bluetti_ble_start();

  // Run the UI above the BLE poll task (priority 1) so touch and screen
  // transitions stay snappy; the NimBLE host task is higher still, so radio
  // events are handled promptly.
  vTaskPrioritySet(nullptr, 2);

  uint32_t beat = 0;
  while (true) {
    lv_timer_handler();
    // screen sleep: dark after N min idle, wake on touch
    if (g_sleepMin > 0) {
      uint32_t idle = lv_display_get_inactive_time(NULL);
      if (!g_slept && idle > (uint32_t)g_sleepMin * 60000u) {
        tab5.brightness(0.0f);
        g_slept = true;
      } else if (g_slept && idle < 500) {
        tab5.brightness((float)g_brightness);
        g_slept = false;
      }
    }
    sdLogTick();  // CSV logging to SD, once a minute
    // live BLE data -> redraw the dashboard only when the shown unit's values
    // actually changed (idle stations no longer trigger constant rebuilds)
    bool moved = applyLive();
    if (moved && g_screen == 0 && dashChanged()) showDashboard();
    // auto-refresh the DEVICE / slot screen when link status or nearby changes
    if (g_liveSub) {
      int sig = bluetti_ble_nearby_count();
      for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
        bluetti_live_t L;
        bluetti_ble_get_live(i, &L);
        sig = sig * 8 + (L.present ? 4 : 0) + (L.connected ? 2 : 0) + (L.handshaking ? 1 : 0);
      }
      if (sig != g_subSig) {
        g_subSig = sig;
        g_liveSub();  // resetScreen re-arms g_liveSub inside
      }
    }
    vTaskDelay(pdMS_TO_TICKS(10));
    if (++beat % 1000 == 0) ESP_LOGI(TAG, "alive %lu", (unsigned long)(beat / 1000));
  }
}
