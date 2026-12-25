// Display Plus unit remote - M5Stack StickS3, always on USB power.
//
// Linked to a Tab5 over Bluetooth (no Wi-Fi): shows every unit the Tab5 sees and
// switches AC / DC, asks for the iPhone's hotspot, sets the external light and
// drives a second one on its own Grove port. The link, the signature of each
// request and the pairing are those of main/dpc_server.h in the Tab5 project.
//   A (big): click = choose, hold = do it.  B (side): click = next page, hold = units <-> functions
#include <M5Unified.h>
#include <NimBLEDevice.h>
#include <Preferences.h>
#include "mbedtls/ecdh.h"
#include "mbedtls/md.h"
#include "mbedtls/sha256.h"
#include "esp_random.h"
#include "remote_logic.h"

static const NimBLEUUID U_SVC("8c3e0001-5d2a-4b1e-9f6a-0d1f2e3c4b5a"), U_DATA("8c3e0002-5d2a-4b1e-9f6a-0d1f2e3c4b5a"),
    U_STATE("8c3e0003-5d2a-4b1e-9f6a-0d1f2e3c4b5a"), U_REQ("8c3e0004-5d2a-4b1e-9f6a-0d1f2e3c4b5a"), U_RSP("8c3e0005-5d2a-4b1e-9f6a-0d1f2e3c4b5a");

static Preferences prefs;
static char g_me[8];
// ---- shared between the Bluetooth task and the screen ----
static SemaphoreHandle_t g_mux;
static RState g_st;
static volatile bool g_ready = false, g_have = false, g_refused = false;
static volatile uint32_t g_rev = 0;
static char g_tab[8] = "", g_key[33] = "";
static char g_cmd[64] = "";                 // the next request of a button
static volatile int g_cmdRes = 0;           // 0 none / waiting, 1 ok, 2 refused or not sent
enum { P_IDLE, P_SEARCH, P_CODE, P_OK, P_NO, P_NONE };
static volatile int g_pair = P_IDLE;
static volatile bool g_pairWant = false;
static char g_code[8] = "";
struct Lock { Lock() { xSemaphoreTake(g_mux, portMAX_DELAY); } ~Lock() { xSemaphoreGive(g_mux); } };

// ================= Bluetooth =================
static NimBLEClient *g_cli = nullptr;
static NimBLERemoteCharacteristic *c_data, *c_state, *c_req, *c_rsp;
static char *g_rx = nullptr;
static volatile int g_rxn = 0;
static const int RXCAP = 4200;
static void onRsp(NimBLERemoteCharacteristic *, uint8_t *d, size_t n, bool) {
  if (g_rxn + (int)n >= RXCAP) return;
  memcpy(g_rx + g_rxn, d, n);
  g_rx[g_rxn + n] = 0;
  g_rxn = g_rxn + n;
}
struct Found { NimBLEAddress a; int rssi; char id[8]; };
// Tab5s in reach, the nearest first. want: only this one, and stop as soon as it is heard
static char s_want[8] = "";
static volatile bool s_heard = false;
static NimBLEAddress s_heardAt;
class ScanCb : public NimBLEAdvertisedDeviceCallbacks {
  void onResult(NimBLEAdvertisedDevice *d) override {
    if (s_heard || !s_want[0] || !d->haveName()) return;
    const std::string n = d->getName();
    if (n.compare(0, 7, "DPTab5-") || n.compare(7, 6, s_want)) return;
    s_heardAt = d->getAddress();
    s_heard = true;
    NimBLEDevice::getScan()->stop();
  }
};
static ScanCb s_cb;
static int look(const char *want, Found *f, int max, int secs) {
  NimBLEScan *sc = NimBLEDevice::getScan();
  sc->setActiveScan(true);
  sc->setInterval(100);
  sc->setWindow(90);
  sc->setAdvertisedDeviceCallbacks(&s_cb, false);
  snprintf(s_want, sizeof(s_want), "%s", want);
  s_heard = false;
  NimBLEScanResults r = sc->start(secs, false);
  int n = 0;
  if (want[0]) {
    if (s_heard) { f[0].a = s_heardAt; snprintf(f[0].id, 8, "%s", want); n = 1; }
  } else {
    for (int i = 0; i < r.getCount(); i++) {
      NimBLEAdvertisedDevice d = r.getDevice(i);
      if (!d.haveName() || d.getName().compare(0, 7, "DPTab5-") || d.getName().size() < 13) continue;
      Found x{d.getAddress(), d.getRSSI(), ""};
      snprintf(x.id, 8, "%.6s", d.getName().c_str() + 7);
      int p = n < max ? n++ : max - 1;
      while (p > 0 && f[p - 1].rssi < x.rssi) { f[p] = f[p - 1]; p--; }
      f[p] = x;
    }
  }
  sc->clearResults();
  return n;
}
static bool join(const NimBLEAddress &a) {
  if (!g_cli) {
    g_cli = NimBLEDevice::createClient();
    g_cli->setConnectTimeout(5);
    g_cli->setConnectionParams(40, 60, 0, 500);  // 50-75 ms: leaves the Tab5's air to the units
  }
  if (!g_cli->connect(a)) return false;
  NimBLERemoteService *s = g_cli->getService(U_SVC);
  c_data = c_state = c_req = c_rsp = nullptr;
  if (s) {
    c_data = s->getCharacteristic(U_DATA);
    c_state = s->getCharacteristic(U_STATE);
    c_req = s->getCharacteristic(U_REQ);
    c_rsp = s->getCharacteristic(U_RSP);
  }
  if (c_data && c_state && c_req && c_rsp) return true;
  g_cli->disconnect();
  return false;
}
static char s_nonce[24];
static uint32_t s_seq = 0;
static bool waitRx(bool (*done)(), uint32_t ms) {
  for (const uint32_t t0 = millis(); millis() - t0 < ms; delay(5)) {
    if (done()) return true;
    if (!g_cli->isConnected()) return false;
  }
  return false;
}
// -1 no answer, 0 the signature was refused, else the length; the text is at *body
static int ask(const char *path, const char **body) {
  char msg[160], q[160], mac[17];
  s_seq++;
  snprintf(msg, sizeof(msg), "%s %u %s", s_nonce, (unsigned)s_seq, path);
  uint8_t h[32], k[16];
  if (!l_key(g_key, k)) return 0;
  mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), k, 16, (const uint8_t *)msg, strlen(msg), h);
  for (int i = 0; i < 8; i++) snprintf(mac + i * 2, 3, "%02x", h[i]);
  const int n = snprintf(q, sizeof(q), "Q %u %s %s", (unsigned)s_seq, mac, path);
  g_rxn = 0;
  g_rx[0] = 0;
  if (!c_req->writeValue((const uint8_t *)q, n, true)) return -1;
  static int len;
  static const char *b;
  len = -1;
  if (!waitRx([]() {
        const char *nl = strchr(g_rx, '\n');
        unsigned s = 0, l = 0;
        if (!nl || sscanf(g_rx, "R %u %u", &s, &l) != 2) return false;
        if (g_rxn - (int)(nl + 1 - g_rx) < (int)l) return false;
        len = s == s_seq ? (int)l : -1;
        b = nl + 1;
        return true;
      }, 6000)) return -1;
  *body = b;
  return len;
}
static void say(const char *f, int v) { Serial.printf(f, v); Serial.println(); }
static bool readAll() {
  const char *b;
  const int n = ask("/k/all", &b);
  if (n == 0) {
    g_refused = true;
    g_rev = g_rev + 1;
    return false;
  }
  static RState t;
  if (n < 0 || !r_parse(b, &t)) return false;
  Lock l;
  g_st = t;
  g_have = true;
  g_rev = g_rev + 1;
  return true;
}
// ---- pairing: a key both sides work out, six digits to compare ----
static int rnd(void *, unsigned char *p, size_t n) { esp_fill_random(p, n); return 0; }
static bool pairWith(const Found &f) {
  if (!join(f.a)) return false;
  const std::string st = c_state->readValue();
  bool ok = false;
  if (st.size() == 131 && st[0] == '0') {  // its page is open; else "2"
    uint8_t other[65], mine[65], in[162], h[32];
    for (int i = 0; i < 65; i++) { unsigned v = 0; sscanf(st.c_str() + 1 + i * 2, "%2x", &v); other[i] = v; }
    mbedtls_ecp_group g;
    mbedtls_mpi d, z;
    mbedtls_ecp_point q, o;
    mbedtls_ecp_group_init(&g); mbedtls_mpi_init(&d); mbedtls_mpi_init(&z); mbedtls_ecp_point_init(&q); mbedtls_ecp_point_init(&o);
    size_t l = 0;
    const bool good = mbedtls_ecp_group_load(&g, MBEDTLS_ECP_DP_SECP256R1) == 0 && mbedtls_ecp_gen_keypair(&g, &d, &q, rnd, nullptr) == 0 &&
                      mbedtls_ecp_point_write_binary(&g, &q, MBEDTLS_ECP_PF_UNCOMPRESSED, &l, mine, 65) == 0 && mbedtls_ecp_point_read_binary(&g, &o, other, 65) == 0 &&
                      mbedtls_ecp_check_pubkey(&g, &o) == 0 && mbedtls_ecdh_compute_shared(&g, &z, &o, &d, rnd, nullptr) == 0 && mbedtls_mpi_write_binary(&z, in, 32) == 0;
    mbedtls_ecp_group_free(&g); mbedtls_mpi_free(&d); mbedtls_mpi_free(&z); mbedtls_ecp_point_free(&q); mbedtls_ecp_point_free(&o);
    if (good) {
      memcpy(in + 32, mine, 65);
      memcpy(in + 97, other, 65);
      mbedtls_sha256(in, sizeof(in), h, 0);
      char key[33], pay[160];
      for (int i = 0; i < 16; i++) snprintf(key + i * 2, 3, "%02x", h[i]);
      const uint32_t c = (uint32_t)h[16] << 24 | (uint32_t)h[17] << 16 | (uint32_t)h[18] << 8 | h[19];
      int n = snprintf(pay, sizeof(pay), "DS1\n%s\n", g_me);
      for (int i = 0; i < 65; i++) n += snprintf(pay + n, sizeof(pay) - n, "%02x", mine[i]);
      pay[n++] = '\n';
      if (c_data->writeValue((const uint8_t *)pay, n, true)) {
        snprintf(g_code, sizeof(g_code), "%06u", (unsigned)(c % 1000000));
        g_pair = P_CODE;
        g_rev = g_rev + 1;
        for (const uint32_t t0 = millis(); millis() - t0 < 65000 && g_cli->isConnected(); delay(700)) {
          const std::string a = c_state->readValue();
          if (a.empty() || a[0] == '0') continue;
          if (a[0] == '1') {
            Lock lk;
            strcpy(g_tab, f.id);
            strcpy(g_key, key);
            prefs.putString("tab", g_tab);
            prefs.putString("key", g_key);
            g_refused = false;
            ok = true;
          }
          break;
        }
        g_pair = ok ? P_OK : P_NO;
        g_rev = g_rev + 1;
        g_cli->disconnect();
        return true;  // this was the one: no other is tried
      }
    }
  }
  g_cli->disconnect();
  return false;
}
static void doPair() {
  g_pair = P_SEARCH;
  g_rev = g_rev + 1;
  if (g_cli && g_cli->isConnected()) { g_cli->disconnect(); delay(300); }
  static Found f[4];
  for (int r = 0; r < 4; r++) {
    const int n = look("", f, 4, 4);
    for (int i = 0; i < n; i++) if (pairWith(f[i])) return;
  }
  g_pair = P_NONE;
  g_rev = g_rev + 1;
}
static void bleTask(void *) {
  static Found f[1];
  uint32_t polled = 0;
  for (;;) {
    delay(20);
    if (g_pairWant) { g_pairWant = false; g_ready = false; doPair(); continue; }
    if (!g_key[0] || g_refused) continue;
    if (!g_cli || !g_cli->isConnected()) {
      if (g_ready) { g_ready = false; g_rev = g_rev + 1; say("link lost", 0); }
      if (!look(g_tab, f, 1, 5) || g_pairWant) continue;
      if (!join(f[0].a)) { delay(1500); continue; }
      g_rxn = 0;
      g_rx[0] = 0;
      s_seq = 0;
      s_nonce[0] = 0;
      if (!c_rsp->subscribe(true, onRsp) || !c_req->writeValue((const uint8_t *)"HELLO", 5, true) ||
          !waitRx([]() { return sscanf(g_rx, "N %23s", s_nonce) == 1 && strchr(g_rx, '\n') != nullptr; }, 5000) || !readAll()) {
        g_cli->disconnect();
        delay(1500);
        continue;
      }
      g_ready = true;
      g_rev = g_rev + 1;
      polled = millis();
      continue;
    }
    char c[64];
    { Lock l; memcpy(c, g_cmd, sizeof(c)); g_cmd[0] = 0; }
    if (c[0]) {
      const char *b;
      const int n = ask(c, &b);
      g_cmdRes = n > 1 && !strncmp(b, "ok", 2) ? 1 : 2;
      polled = millis() - 1500;  // see the result soon
      g_rev = g_rev + 1;
      if (n < 0) g_cli->disconnect();
      continue;
    }
    if (millis() - polled >= 2000) {
      polled = millis();
      if (!readAll()) g_cli->disconnect();
    }
  }
}

// ================= external light on the Grove port =================
// The signal wire is on one or the other pin depending on the unit: both get the same PWM.
static const int LIGHT_PIN[2] = {9, 10};
static int g_light = -1;
static void light(int level) {
  if (level == g_light) return;
  const int from = g_light < 0 ? 0 : (int)r_duty(g_light), to = (int)r_duty(level);
  g_light = level;
  for (int i = 1; i <= 10; i++) {  // softly: no current peak
    for (int p = 0; p < 2; p++) ledcWrite(2 + p, from + (to - from) * i / 10);
    delay(5);
  }
}

// ================= screen =================
static M5Canvas cv(&M5.Display);
static int g_page = 0;     // 0..n-1 units, n hotspot, n+1 light, n+2 settings
static int g_pick = 0;     // units: 0 AC, 1 DC; hotspot: 0 on, 1 off
static bool g_sound = true;
static int g_bright = 1;   // 0..2
static uint32_t g_touch = 0;
static char g_note[40] = "";
static uint32_t g_noteAt = 0;
static RAlert g_alert = {0, ""};
static uint32_t g_alertAt = 0;
static int g_wantCode = -1, g_wantOut = 0, g_wantOn = 0;  // a switch under way
static uint32_t g_wantAt = 0;
#define JP24 &fonts::lgfxJapanGothic_24
#define JP16 &fonts::lgfxJapanGothic_16
static void note(const char *t) { snprintf(g_note, sizeof(g_note), "%s", t); g_noteAt = millis(); }
static void beep(int f, int ms) { if (g_sound) M5.Speaker.tone(f, ms); }
static bool post(const char *path) {
  if (!g_ready) { note("Tab5 とつながっていません"); beep(300, 200); return false; }
  Lock l;
  snprintf(g_cmd, sizeof(g_cmd), "%s", path);
  g_cmdRes = 0;
  return true;
}
static void text(const lgfx::IFont *f, uint16_t c, int x, int y, const char *t, textdatum_t d = top_left) {
  cv.setFont(f);
  cv.setTextColor(c);
  cv.setTextDatum(d);
  cv.drawString(t, x, y);
}
static void button(int x, int y, int w, int h, const char *t, bool on, bool sel, bool wait) {
  cv.fillRoundRect(x, y, w, h, 6, on ? 0x0320 : 0x18E3);
  if (sel) { cv.drawRoundRect(x, y, w, h, 6, TFT_CYAN); cv.drawRoundRect(x + 1, y + 1, w - 2, h - 2, 5, TFT_CYAN); }
  text(JP24, wait ? TFT_ORANGE : on ? TFT_GREEN : TFT_LIGHTGREY, x + w / 2, y + h / 2, t, middle_center);
}
static void draw(const RState &s) {
  cv.fillScreen(TFT_BLACK);
  char t[48];
  if (g_alert.kind) {
    cv.fillScreen(g_alert.kind == 2 ? 0x0320 : 0x9000);
    text(JP24, TFT_WHITE, 120, 30, g_alert.kind == 1 ? "残量が少ないです" : g_alert.kind == 2 ? "満充電です" : "号機が切れました", middle_center);
    text(&fonts::FreeSansBold24pt7b, TFT_WHITE, 120, 78, g_alert.text, middle_center);
    text(JP16, TFT_WHITE, 120, 122, "ボタンで閉じる", middle_center);
    cv.pushSprite(0, 0);
    return;
  }
  const int pr = g_pair;
  if (pr != P_IDLE || !g_key[0] || g_refused) {
    text(JP24, TFT_CYAN, 120, 14, "Tab5 と連携", middle_center);
    if (pr == P_SEARCH) text(JP24, TFT_ORANGE, 120, 68, "Tab5 を探索中", middle_center);
    else if (pr == P_CODE) {
      text(&fonts::FreeSansBold24pt7b, TFT_WHITE, 120, 60, g_code, middle_center);
      text(JP16, TFT_LIGHTGREY, 120, 104, "Tab5 と同じ番号なら", middle_center);
      text(JP16, TFT_LIGHTGREY, 120, 122, "Tab5 で「はい」", middle_center);
    } else if (pr == P_OK) text(JP24, TFT_GREEN, 120, 68, "連携しました", middle_center);
    else {
      if (pr == P_NO) text(JP16, TFT_ORANGE, 120, 38, "連携できませんでした", middle_center);
      else if (pr == P_NONE) text(JP16, TFT_ORANGE, 120, 38, "Tab5 が待っていません", middle_center);
      else if (g_refused) text(JP16, TFT_ORANGE, 120, 38, "連携し直してください", middle_center);
      text(JP16, TFT_LIGHTGREY, 4, 58, "1. Tab5 の設定で「ほかの");
      text(JP16, TFT_LIGHTGREY, 4, 76, "   Tab5・stick と連携」を開く");
      text(JP16, TFT_LIGHTGREY, 4, 94, "2.「Tab5 を連携する」を押す");
      text(JP16, TFT_WHITE, 4, 114, "3. この大きいボタンを長押し");
    }
    cv.pushSprite(0, 0);
    return;
  }
  if (!g_have) {
    text(JP24, TFT_ORANGE, 120, 56, "Tab5 に接続中", middle_center);
    snprintf(t, sizeof(t), "Tab5 %s", g_tab);
    text(JP16, TFT_DARKGREY, 120, 92, t, middle_center);
    cv.pushSprite(0, 0);
    return;
  }
  const int n = s.n;
  snprintf(t, sizeof(t), "%d/%d", g_page + 1, n + 3);
  text(JP16, TFT_DARKGREY, 236, 4, t, top_right);
  if (!g_ready) cv.fillCircle(186, 11, 5, TFT_ORANGE);  // the link is away: old values
  if (g_page < n) {
    const RUnit &u = s.u[g_page];
    snprintf(t, sizeof(t), "%s %.10s", u.label, u.model);
    text(JP24, TFT_CYAN, 4, 2, t);
    if (!u.on) text(JP24, TFT_ORANGE, 120, 64, "つながっていません", middle_center);
    else {
      if (u.soc >= 0) snprintf(t, sizeof(t), "%d%%", u.soc);
      else snprintf(t, sizeof(t), "--");
      text(&fonts::FreeSansBold24pt7b, u.soc >= 0 && u.soc <= 20 ? TFT_RED : TFT_WHITE, 4, 36, t);
      snprintf(t, sizeof(t), "入 %dW", u.in);
      text(JP24, TFT_GREEN, 236, 30, t, top_right);
      snprintf(t, sizeof(t), "出 %dW", u.out);
      text(JP24, TFT_ORANGE, 236, 56, t, top_right);
      for (int w = 0; w < 2; w++) {
        const int on = w ? u.dc : u.ac;
        if (on < 0) continue;
        const bool wait = g_wantAt && g_wantCode == u.code && g_wantOut == w;
        snprintf(t, sizeof(t), "%s %s", w ? "DC" : "AC", wait ? "..." : on ? "オン" : "オフ");
        button(2 + w * 120, 88, 116, 44, t, on > 0, g_pick == w, wait);
      }
    }
  } else if (g_page == n) {
    text(JP24, TFT_CYAN, 4, 2, "テザリング");
    if (!s.siri) text(JP16, TFT_ORANGE, 120, 62, "Tab5 のドングルが未準備", middle_center);
    else {
      static const char *const S[] = {"", "iPhone を待っています", "Siri に頼んでいます", "Siri に頼みました", "うまくいきませんでした", "iPhone が近くにいません", "通話中です"};
      const char *m = s.siriSt == 1 || s.siriSt == 2 ? S[s.siriSt] : s.hot ? "Tab5 が使っています" : s.siriSt >= 3 && s.siriSt <= 6 ? S[s.siriSt] : "使っていません";
      text(JP16, s.hot ? TFT_GREEN : TFT_LIGHTGREY, 120, 56, m, middle_center);
      button(2, 88, 116, 44, "オンに", false, g_pick == 0, false);
      button(122, 88, 116, 44, "オフに", false, g_pick == 1, false);
    }
  } else if (g_page == n + 1) {
    text(JP24, TFT_CYAN, 4, 2, "外部照明");
    const int l = g_light < 0 ? s.light : g_light;
    if (l) snprintf(t, sizeof(t), "%d", l);
    else snprintf(t, sizeof(t), "OFF");
    text(&fonts::FreeSansBold24pt7b, l ? TFT_YELLOW : TFT_DARKGREY, 120, 54, t, middle_center);
    for (int i = 0; i < 10; i++) cv.fillRect(12 + i * 22, 84, 18, 14, i < l ? TFT_YELLOW : 0x18E3);
    text(JP16, TFT_LIGHTGREY, 120, 120, "押す：明るく　長押し：入/切", middle_center);
  } else {
    text(JP24, TFT_CYAN, 4, 2, "stick の設定");
    static const char *const B[] = {"暗い", "ふつう", "明るい"};
    snprintf(t, sizeof(t), "画面：%s（押す）", B[g_bright]);
    text(JP16, TFT_LIGHTGREY, 8, 38, t);
    snprintf(t, sizeof(t), "音：%s（長押し）", g_sound ? "あり" : "なし");
    text(JP16, TFT_LIGHTGREY, 8, 62, t);
    text(JP16, TFT_DARKGREY, 8, 86, "22時〜7時は鳴りません");
    snprintf(t, sizeof(t), "Tab5 %s  %s", g_tab, FW_BUILD);
    text(&fonts::Font2, TFT_DARKGREY, 8, 112, t);
  }
  if (g_note[0]) {
    cv.fillRoundRect(4, 98, 232, 34, 6, 0x4208);
    text(JP16, TFT_WHITE, 120, 115, g_note, middle_center);
  }
  cv.pushSprite(0, 0);
}
static void backlight() {
  static const uint8_t F[3] = {60, 120, 220}, D[3] = {15, 40, 100};  // a minute after the last press: dimmer
  static int now = -1;
  const int v = g_alert.kind || millis() - g_touch < 60000 ? F[g_bright] : D[g_bright];
  if (v != now) M5.Display.setBrightness(now = v);
}
static void doA(const RState &s, bool hold) {
  char p[64];
  const int n = s.n;
  if (g_page < n) {
    const RUnit &u = s.u[g_page];
    if (!u.on || u.ac < 0) { beep(300, 120); return; }
    if (!hold) { g_pick ^= 1; beep(2000, 20); return; }
    const int on = !((g_pick ? u.dc : u.ac) > 0);
    snprintf(p, sizeof(p), "/k/%s?c=%d&on=%d", g_pick ? "dc" : "ac", u.code, on);
    if (!post(p)) return;
    g_wantCode = u.code; g_wantOut = g_pick; g_wantOn = on; g_wantAt = millis() | 1;
    beep(on ? 2600 : 1600, 80);
  } else if (g_page == n) {
    if (!s.siri) { beep(300, 120); return; }
    if (!hold) { g_pick ^= 1; beep(2000, 20); return; }
    snprintf(p, sizeof(p), "/k/hot?on=%d", g_pick ? 0 : 1);
    if (post(p)) { note(g_pick ? "オフを頼みました" : "オンを頼みました"); beep(2600, 80); }
  } else if (g_page == n + 1) {
    static int last = 5;
    const int cur = g_light < 0 ? s.light : g_light;
    if (cur > 0) last = cur;
    const int l = hold ? (cur ? 0 : last) : cur >= 10 ? 1 : cur + 1;
    snprintf(p, sizeof(p), "/k/light?l=%d", l);
    if (post(p)) { light(l); beep(2000, 20); }
  } else if (hold) {
    g_sound = !g_sound;
    prefs.putBool("snd", g_sound);
    beep(2000, 60);
  } else {
    g_bright = (g_bright + 1) % 3;
    prefs.putUChar("bri", g_bright);
  }
}

void setup() {
  auto cfg = M5.config();
  cfg.internal_mic = false;
  M5.begin(cfg);
  Serial.begin(115200);
  M5.Display.setRotation(1);
  cv.setColorDepth(16);
  cv.createSprite(240, 135);
  M5.Speaker.setVolume(160);
  for (int p = 0; p < 2; p++) { ledcSetup(2 + p, 1000, 8); ledcAttachPin(LIGHT_PIN[p], 2 + p); ledcWrite(2 + p, 0); }
  g_mux = xSemaphoreCreateMutex();
  g_rx = (char *)malloc(RXCAP + 1);
  const uint64_t m = ESP.getEfuseMac();
  snprintf(g_me, sizeof(g_me), "%02X%02X%02X", (int)(m >> 24 & 255), (int)(m >> 32 & 255), (int)(m >> 40 & 255));
  prefs.begin("urem", false);
  snprintf(g_tab, sizeof(g_tab), "%s", prefs.getString("tab", "").c_str());
  snprintf(g_key, sizeof(g_key), "%s", prefs.getString("key", "").c_str());
  g_sound = prefs.getBool("snd", true);
  g_bright = prefs.getUChar("bri", 1) % 3;
  NimBLEDevice::init("");
  NimBLEDevice::setMTU(255);
  NimBLEDevice::setPower(ESP_PWR_LVL_P9);
  xTaskCreatePinnedToCore(bleTask, "ble", 12288, nullptr, 3, nullptr, 0);
  g_touch = millis();
}

void loop() {
  static RState s;
  static RWatch watch;
  static uint32_t rev = ~0u, drawn = 0, lightKeep = 0;
  static bool heldA = false, heldB = false;
  M5.update();
  bool dirty = false;
  if (rev != g_rev) {
    rev = g_rev;
    { Lock l; s = g_st; }
    dirty = true;
    if (g_ready) {
      if (g_wantAt) {
        for (int i = 0; i < s.n; i++)
          if (s.u[i].code == g_wantCode && ((g_wantOut ? s.u[i].dc : s.u[i].ac) > 0) == (g_wantOn != 0)) g_wantAt = 0;
        if (g_wantAt && g_cmdRes == 2) { g_wantAt = 0; note("送れませんでした"); beep(300, 200); }
      }
      if (!lightKeep || millis() - lightKeep > 4000) light(s.light);  // as set on the Tab5
      const RAlert a = watch.step(s, millis());
      if (a.kind) {
        g_alert = a;
        g_alertAt = millis();
        if (!r_night(s.hour)) for (int i = 0; i < 3 && g_sound; i++) { M5.Speaker.tone(a.kind == 2 ? 2600 : 1800, 150); delay(220); }
      }
    }
  }
  if (g_wantAt && millis() - g_wantAt > 12000) { g_wantAt = 0; note("変わりませんでした"); beep(300, 200); dirty = true; }
  if (g_note[0] && millis() - g_noteAt > 2500) { g_note[0] = 0; dirty = true; }
  if (g_alert.kind && millis() - g_alertAt > 600000) { g_alert.kind = 0; dirty = true; }
  if ((g_pair == P_OK || g_pair == P_NO || g_pair == P_NONE)) {
    static uint32_t since = 0;
    static int was = 0;
    if (was != g_pair) { was = g_pair; since = millis(); }
    if (g_pair == P_OK && millis() - since > 2000) { g_pair = P_IDLE; was = 0; dirty = true; }
  }

  // buttons: a hold acts while still pressed, once
  bool aClick = false, aHold = false, bClick = false, bHold = false;
  if (M5.BtnA.isPressed() && M5.BtnB.isPressed()) heldA = heldB = true;  // both: only for linking anew
  if (M5.BtnA.pressedFor(700) && !heldA) aHold = heldA = true;
  if (M5.BtnB.pressedFor(700) && !heldB) bHold = heldB = true;
  if (M5.BtnA.wasReleased()) { aClick = !heldA; heldA = false; }
  if (M5.BtnB.wasReleased()) { bClick = !heldB; heldB = false; }
  if (aClick || aHold || bClick || bHold) {
    g_touch = millis();
    dirty = true;
    const bool pairing = g_pair != P_IDLE || !g_key[0] || g_refused;
    if (g_alert.kind) g_alert.kind = 0;
    else if (pairing) {
      if (aHold && g_pair != P_SEARCH && g_pair != P_CODE) { g_pairWant = true; beep(2600, 80); }
      else if (g_key[0] && !g_refused && (g_pair == P_NO || g_pair == P_NONE)) g_pair = P_IDLE;
    } else if (g_have) {
      if (bClick) { g_page = (g_page + 1) % (s.n + 3); g_pick = 0; beep(2000, 20); }
      else if (bHold) { g_page = g_page < s.n ? s.n : 0; g_pick = 0; beep(2300, 40); }
      else {
        const int before = g_light;
        doA(s, aHold);
        if (g_light != before) lightKeep = millis() | 1;  // the Tab5 tells the old level for a moment
      }
    }
  }
  // link it anew (another Tab5): both buttons 3 s
  static uint32_t both = 0;
  if (M5.BtnA.isPressed() && M5.BtnB.isPressed()) {
    if (!both) both = millis() | 1;
    else if (millis() - both > 3000 && g_pair == P_IDLE) { g_pair = P_NONE; both = millis() | 1; dirty = true; }
  } else both = 0;
  if (g_page >= s.n + 3) g_page = 0;
  if (dirty || millis() - drawn > 1000) { drawn = millis(); draw(s); }
  backlight();
  delay(10);
}
