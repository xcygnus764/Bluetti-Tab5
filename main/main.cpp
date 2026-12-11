// BLUETTI controller — M5Stack Tab5 (ESP32-P4), cyber dashboard (static v1).
//
// Landscape 1280x720 via LVGL software rotation of the native-portrait panel.
// This lays out the agreed cyber dashboard with placeholder data and English
// labels (a CJK font for Japanese comes next). Touch + live BLE data follow.
#include <cstddef>
#include <cstdint>
#include <cstdio>

#include "bluetti_crypto.h"
#include "bluetti_modbus.h"
#include "esp_log.h"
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
#define C_DIM 0x5B7A8C
#define C_LABEL 0x3B5A6B
#define C_LIGHT 0xD6F3F0
#define C_SKY 0x9FD4DF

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
static void tile(lv_obj_t *parent, int x, int y, int w, int h, const char *label, const char *value,
                 uint32_t valColor) {
  lv_obj_t *t = panel(parent, x, y, w, h, C_TILE, C_TILE_BD);
  lbl(t, label, C_LABEL, &lv_font_montserrat_14, 12, 8);
  lbl(t, value, valColor, &lv_font_montserrat_28, 12, 34);
}
static void bigbtn(lv_obj_t *parent, int x, int y, int w, int h, const char *name, const char *state,
                   uint32_t bg, uint32_t bd, uint32_t txt) {
  lv_obj_t *b = panel(parent, x, y, w, h, bg, bd);
  lv_obj_set_style_border_width(b, 2, 0);
  lv_obj_t *n = lbl(b, name, txt, &lv_font_montserrat_28, 0, 0);
  lv_obj_align(n, LV_ALIGN_TOP_MID, 0, 24);
  lv_obj_t *s = lbl(b, state, txt, &lv_font_montserrat_28, 0, 0);
  lv_obj_align(s, LV_ALIGN_TOP_MID, 0, 64);
}

static void buildDashboard() {
  lv_obj_t *scr = lv_screen_active();
  lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_all(scr, 0, 0);
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

  // status bar
  lv_obj_t *status = panel(scr, 0, 0, 1280, 52, C_STATUS, 0x2A4A5F);
  lv_obj_set_style_radius(status, 0, 0);
  lbl(status, "11:12", 0x39F0DF, &lv_font_montserrat_28, 16, 8);
  lbl(status, "11 DEC 2026", 0x7FA6BA, &lv_font_montserrat_14, 150, 18);
  lv_obj_t *wifi = lbl(status, "WIFI  BLE  OK", 0x79B4C7, &lv_font_montserrat_14, 0, 18);
  lv_obj_align(wifi, LV_ALIGN_TOP_RIGHT, -20, 18);

  // sidebar
  lv_obj_t *side = panel(scr, 0, 52, 210, 668, C_SIDE, 0x223A49);
  lv_obj_set_style_radius(side, 0, 0);
  lv_obj_t *stbtn = panel(side, 16, 16, 178, 84, 0x082630, C_CYAN);
  lv_obj_set_style_border_width(stbtn, 2, 0);
  lbl(stbtn, "1", C_CYAN, &lv_font_montserrat_48, 18, 8);
  lbl(stbtn, "UNIT", C_CYAN, &lv_font_montserrat_14, 92, 20);
  lbl(stbtn, ">", C_CYAN, &lv_font_montserrat_28, 138, 24);
  const char *navs[] = {"STATS", "SETUP", "LIGHT"};
  for (int i = 0; i < 3; i++) {
    lv_obj_t *nv = panel(side, 16, 120 + i * 64, 178, 54, 0x091320, 0x2B4150);
    lv_obj_t *nl = lbl(nv, navs[i], 0x7FA0B2, &lv_font_montserrat_28, 0, 0);
    lv_obj_center(nl);
  }

  // main area
  const int mx = 230, gx = 20, tw = 320, th = 84, bw = 320;
  lbl(scr, "Unit 1   -   AORA300", C_LIGHT, &lv_font_montserrat_28, mx, 64);
  lbl(scr, "85%", C_GREEN, &lv_font_montserrat_48, mx, 98);
  lbl(scr, "CHARGING", C_GREEN, &lv_font_montserrat_14, mx + 150, 120);
  lv_obj_t *lft = lbl(scr, "LEFT 7h10m", 0xEAFFF8, &lv_font_montserrat_28, 0, 0);
  lv_obj_align(lft, LV_ALIGN_TOP_RIGHT, -24, 72);
  lv_obj_t *ful = lbl(scr, "FULL 1h05m", C_SKY, &lv_font_montserrat_14, 0, 0);
  lv_obj_align(ful, LV_ALIGN_TOP_RIGHT, -24, 112);

  // tiles: col1 battery, col2 AC, col3 DC  /  row1 in-side, row2 out-side
  int ty1 = 180, ty2 = ty1 + th + 10;
  tile(scr, mx + 0 * (tw + gx), ty1, tw, th, "REMAIN", "2.56 kWh", C_LIGHT);
  tile(scr, mx + 1 * (tw + gx), ty1, tw, th, "AC IN", "1.2 kW", C_GREEN);
  tile(scr, mx + 2 * (tw + gx), ty1, tw, th, "DC IN", "0 W", C_GREEN);
  tile(scr, mx + 0 * (tw + gx), ty2, tw, th, "TEMP", "23 C", C_LIGHT);
  tile(scr, mx + 1 * (tw + gx), ty2, tw, th, "AC OUT", "0 W", C_SKY);
  tile(scr, mx + 2 * (tw + gx), ty2, tw, th, "DC OUT", "45 W", C_SKY);

  // switch panel (HOUR / TOTAL / BATT — tap-cycle later)
  lv_obj_t *sw = panel(scr, mx, 374, 3 * tw + 2 * gx, 60, C_PANEL, C_PANEL_BD);
  lbl(sw, "HOUR", C_CYAN, &lv_font_montserrat_28, 16, 14);
  lbl(sw, "IN 320 Wh", C_GREEN, &lv_font_montserrat_28, 170, 14);
  lbl(sw, "OUT 90 Wh", C_LIGHT, &lv_font_montserrat_28, 430, 14);

  // big buttons
  int by = 456, bh = 120;
  bigbtn(scr, mx + 0 * (bw + gx), by, bw, bh, "AC", "ON", 0x06261B, C_GREEN, C_GREEN);
  bigbtn(scr, mx + 1 * (bw + gx), by, bw, bh, "DC", "OFF", 0x0C141B, 0x2B3B47, 0x4A6675);
  bigbtn(scr, mx + 2 * (bw + gx), by, bw, bh, "LED", "COOL", 0x231A06, C_AMBER, C_AMBER);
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

extern "C" void app_main(void) {
  ESP_LOGI(TAG, "=== BLUETTI Tab5 — cyber dashboard v1 ===");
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
  ESP_LOGI(TAG, "display %ux%u (landscape)", (unsigned)lv_display_get_horizontal_resolution(disp),
           (unsigned)lv_display_get_vertical_resolution(disp));

  buildDashboard();
  ESP_LOGI(TAG, "dashboard built — running LVGL");

  uint32_t beat = 0;
  while (true) {
    lv_timer_handler();
    vTaskDelay(pdMS_TO_TICKS(10));
    if (++beat % 1000 == 0) ESP_LOGI(TAG, "alive %lu", (unsigned long)(beat / 1000));
  }
}
