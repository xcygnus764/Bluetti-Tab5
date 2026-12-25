// Display Plus external light - M5Stack StickS3, always on USB power.
//
// Drives a lamp on its Grove port (Seeed Grove - MOSFET) as the Tab5 says, over Bluetooth
// (no Wi-Fi, no cable to the Tab5). The link, the signature of each request and the pairing
// are those of main/dpc_server.h in the Tab5 project.
//   A (big): click = brighter, hold = on / off.  B (side): click = darker, hold = screen brightness
//   both 3 s: link with another Tab5
#include <M5Unified.h>
#include <NimBLEDevice.h>
#include <Preferences.h>
#include "mbedtls/ecdh.h"
#include "mbedtls/md.h"
#include "mbedtls/sha256.h"
#include "esp_random.h"
#include "esp_system.h"
#include "light_logic.h"

static const NimBLEUUID U_SVC("8c3e0001-5d2a-4b1e-9f6a-0d1f2e3c4b5a"), U_DATA("8c3e0002-5d2a-4b1e-9f6a-0d1f2e3c4b5a"),
    U_STATE("8c3e0003-5d2a-4b1e-9f6a-0d1f2e3c4b5a"), U_REQ("8c3e0004-5d2a-4b1e-9f6a-0d1f2e3c4b5a"), U_RSP("8c3e0005-5d2a-4b1e-9f6a-0d1f2e3c4b5a");

static Preferences prefs;
static char g_me[8];
// ---- shared between the Bluetooth task and the screen ----
static SemaphoreHandle_t g_mux;
static LampSet g_set = {0, 1000};
static volatile uint32_t g_setRev = 0;     // a number from the Tab5 has come
static volatile bool g_ready = false, g_refused = false, g_oldTab = false;
static volatile uint32_t g_rev = 0;
static char g_tab[8] = "", g_key[33] = "";
static char g_cmd[64] = "";                 // the next request of a button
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
static const int RXCAP = 600;
// how linking goes, small on the screen and told to the Tab5 after a loss
static volatile char g_phase = '-';  // S looks for the Tab5, C calls it, H greets, R linked
static volatile int g_lost = 0, g_miss = 0, g_noCall = 0, g_noHello = 0;
static volatile char g_why = '-';    // e the radio ended it, n no answer
static volatile uint32_t g_beat = 0;
static void take(const LampSet &s) {
  Lock l;
  g_set = s;
  g_setRev = g_setRev + 1;
}
static void onRsp(NimBLERemoteCharacteristic *, uint8_t *d, size_t n, bool) {
  LampSet s;  // changed on the Tab5: it says so without being asked, one message of its own
  if (l_parse((const char *)d, (int)n, &s)) { take(s); return; }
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
    g_cli->setConnectionParams(40, 60, 0, 800);  // 50-75 ms: leaves the Tab5's air to the units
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
static bool readLamp() {
  const char *t;
  char p[96] = "/k/lamp";
  static int told = 0;
  if (told != g_lost) snprintf(p, sizeof(p), "/k/lamp?lost=%d&why=%c&nosight=%d&nocall=%d&nohello=%d", (int)g_lost, (char)g_why, (int)g_miss, (int)g_noCall, (int)g_noHello);
  const int n = ask(p, &t);
  if (n > 0) { told = g_lost; g_miss = g_noCall = g_noHello = 0; if (g_refused) { g_refused = false; g_rev = g_rev + 1; } }
  if (n == 0) { g_refused = true; g_rev = g_rev + 1; return false; }
  if (n < 0) return false;
  if (!strncmp(t, "wait", 4)) return true;  // the Tab5 has just started
  LampSet s;
  if (!l_parse(t, n, &s)) { g_oldTab = true; g_rev = g_rev + 1; return true; }  // a Tab5 from before this
  g_oldTab = false;
  take(s);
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
    g_beat = millis();
    if (g_pairWant) { g_pairWant = false; g_ready = false; doPair(); continue; }
    if (!g_key[0]) continue;
    if (g_refused) {  // asked again now and then: once refused must not mean for ever
      static uint32_t again = 0;
      if (!again) again = millis() | 1;
      if (millis() - again < 15000) continue;
      again = 0;
    }
    if (!g_cli || !g_cli->isConnected()) {
      if (g_ready) { g_ready = false; g_lost = g_lost + 1; if (g_why != 'n') g_why = 'e'; g_rev = g_rev + 1; }
      g_phase = 'S';
      if (!look(g_tab, f, 1, 5) || g_pairWant) { g_miss = g_miss + 1; continue; }
      g_phase = 'C';
      if (!join(f[0].a)) { g_noCall = g_noCall + 1; delay(1500); continue; }
      g_phase = 'H';
      g_rxn = 0;
      g_rx[0] = 0;
      s_seq = 0;
      s_nonce[0] = 0;
      if (!c_rsp->subscribe(true, onRsp) || !c_req->writeValue((const uint8_t *)"HELLO", 5, true) ||
          !waitRx([]() { return sscanf(g_rx, "N %23s", s_nonce) == 1 && strchr(g_rx, '\n') != nullptr; }, 5000) || !readLamp()) {
        g_noHello = g_noHello + 1;
        g_cli->disconnect();
        delay(1500);
        continue;
      }
      g_ready = true;
      g_phase = 'R';
      g_why = '-';
      g_rev = g_rev + 1;
      polled = millis();
      continue;
    }
    char c[64];
    { Lock l; memcpy(c, g_cmd, sizeof(c)); g_cmd[0] = 0; }
    if (c[0]) {
      const char *b;
      const int n = ask(c, &b);
      (void)b;
      polled = millis() - 9500;  // hear soon what became of it
      if (n < 0) { g_why = 'n'; g_cli->disconnect(); }  // the press is sent again after the next link
      continue;
    }
    if (millis() - polled >= 10000) {  // is it still there, and did a message get lost
      polled = millis();
      if (!readLamp()) { g_why = 'n'; g_cli->disconnect(); }
    }
  }
}

// ================= the lamp on the Grove port =================
// The signal wire is on one or the other pin depending on the unit: both get the same PWM.
static const int LIGHT_PIN[2] = {9, 10};
static int s_hz = 1000;
static void light(int level) {  // softly, half a second for the whole way: no current peak
  static float now = 0;
  static uint32_t at = 0;
  static int out = -1;
  const uint32_t t = millis();
  if (t - at < 5) return;
  float step = 256.0f * (t - at) / 500;
  at = t;
  const float to = (float)l_duty(level);
  if (step > 40) step = 40;
  now = to > now ? min(now + step, to) : max(now - step, to);
  const int d = (int)(now + 0.5f);
  if (d == out) return;
  out = d;
  for (int p = 0; p < 2; p++) ledcWrite(2 + p, d);
}
static void setHz(int hz) {
  if (hz == s_hz) return;
  s_hz = hz;
  for (int p = 0; p < 2; p++) ledcChangeFrequency(2 + p, hz, 8);
}

// ================= screen =================
static M5Canvas cv(&M5.Display);
static Lamp lamp;
static int g_bright = 1;   // 0..2
static uint32_t g_touch = 0;
static bool g_low = false;  // the last start came from a voltage drop
#define JP24 &fonts::lgfxJapanGothic_24
#define JP16 &fonts::lgfxJapanGothic_16
static void text(const lgfx::IFont *f, uint16_t c, int x, int y, const char *t, textdatum_t d = top_left) {
  cv.setFont(f);
  cv.setTextColor(c);
  cv.setTextDatum(d);
  cv.drawString(t, x, y);
}
static void draw() {
  cv.fillScreen(TFT_BLACK);
  char t[48];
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
  text(JP24, TFT_CYAN, 4, 2, "外部照明");
  const bool ok = g_ready;
  cv.fillCircle(224, 14, 6, ok ? TFT_GREEN : TFT_ORANGE);
  text(JP16, TFT_LIGHTGREY, 212, 6, ok ? "Tab5" : "接続中", top_right);
  snprintf(t, sizeof(t), "%s  %c%d%c", FW_BUILD, (char)g_phase, (int)g_lost, (char)g_why);
  text(&fonts::Font0, TFT_DARKGREY, 4, 32, t);
  const int l = lamp.level;
  if (l) snprintf(t, sizeof(t), "%d", l);
  else snprintf(t, sizeof(t), "OFF");
  text(&fonts::FreeSansBold24pt7b, l ? TFT_YELLOW : TFT_DARKGREY, 120, 54, t, middle_center);
  for (int i = 0; i < 10; i++) cv.fillRect(12 + i * 22, 84, 18, 14, i < l ? TFT_YELLOW : 0x18E3);
  if (g_low) text(JP16, TFT_RED, 120, 118, "電源が弱く再起動しました", middle_center);
  else if (g_oldTab) text(JP16, TFT_ORANGE, 120, 118, "Tab5 を更新してください", middle_center);
  else text(JP16, TFT_DARKGREY, 120, 118, "押す：明るく　長押し：入/切", middle_center);
  cv.pushSprite(0, 0);
}
static void backlight() {
  static const uint8_t F[3] = {40, 100, 200};
  static int now = -1;
  const bool busy = g_pair == P_SEARCH || g_pair == P_CODE || !g_key[0] || g_refused;
  const int v = busy || millis() - g_touch < 60000 ? F[g_bright] : 0;  // dark a minute after the last press
  if (v != now) M5.Display.setBrightness(now = v);
}

// Kept over a restart by the program itself, so that the light stays as it was.
static RTC_NOINIT_ATTR uint32_t s_keepMagic, s_keepLevel;
void setup() {
  auto cfg = M5.config();
  cfg.internal_mic = false;
  cfg.internal_spk = false;
  M5.begin(cfg);
  for (int p = 0; p < 2; p++) { ledcSetup(2 + p, s_hz, 8); ledcAttachPin(LIGHT_PIN[p], 2 + p); ledcWrite(2 + p, 0); }
  M5.Power.setExtOutput(true);  // 5 V on the Grove port: off unless asked for
  M5.Display.setRotation(1);
  cv.setColorDepth(16);
  cv.createSprite(240, 135);
  g_low = esp_reset_reason() == ESP_RST_BROWNOUT;
  lamp.held = g_low;
  if (esp_reset_reason() == ESP_RST_SW && s_keepMagic == 0x4C414D50 && s_keepLevel <= 10) lamp.set((int)s_keepLevel);
  s_keepMagic = 0;
  g_mux = xSemaphoreCreateMutex();
  g_rx = (char *)malloc(RXCAP + 1);
  const uint64_t m = ESP.getEfuseMac();
  snprintf(g_me, sizeof(g_me), "%02X%02X%02X", (int)(m >> 24 & 255), (int)(m >> 32 & 255), (int)(m >> 40 & 255));
  prefs.begin("lamp", false);
  snprintf(g_tab, sizeof(g_tab), "%s", prefs.getString("tab", "").c_str());
  snprintf(g_key, sizeof(g_key), "%s", prefs.getString("key", "").c_str());
  g_bright = prefs.getUChar("bri", 1) % 3;
  NimBLEDevice::init("");
  NimBLEDevice::setMTU(255);
  NimBLEDevice::setPower(ESP_PWR_LVL_P9);
  xTaskCreatePinnedToCore(bleTask, "ble", 12288, nullptr, 3, nullptr, 0);
  g_touch = millis();
}

void loop() {
  static uint32_t rev = ~0u, setRev = 0, drawn = 0, sent = 0;
  static bool heldA = false, heldB = false;
  M5.update();
  bool dirty = rev != g_rev;
  rev = g_rev;
  if (setRev != g_setRev) {
    LampSet s;
    { Lock l; s = g_set; setRev = g_setRev; }
    setHz(s.hz);
    lamp.tab(s.level, millis());
    dirty = true;
  }
  if (g_pair == P_OK || g_pair == P_NO || g_pair == P_NONE) {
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
    int l = lamp.level;
    if (pairing && aHold) {
      if (g_pair != P_SEARCH && g_pair != P_CODE) g_pairWant = true;
    } else if (pairing && aClick) {
      if (g_key[0] && !g_refused && (g_pair == P_NO || g_pair == P_NONE)) g_pair = P_IDLE;
    } else if (bHold) {
      g_bright = (g_bright + 1) % 3;
      prefs.putUChar("bri", g_bright);
    } else {  // works without the Tab5 too
      if (aHold) l = l ? 0 : lamp.last;
      else if (aClick && l < 10) l++;
      else if (bClick && l > 0) l--;
      if (l != lamp.level) { lamp.press(l, millis()); g_low = false; sent = 0; }
    }
  }
  if (lamp.toSend() && !g_ready) lamp.mineAt = millis();  // not linked: told when it is back
  if (lamp.toSend() && g_ready && (!sent || millis() - sent > 1500)) {
    sent = millis() | 1;
    Lock l;
    snprintf(g_cmd, sizeof(g_cmd), "/k/light?l=%d", lamp.mine);
  }
  light(lamp.level);
  if (g_beat && millis() - g_beat > 150000) {  // the Bluetooth part hangs
    s_keepLevel = lamp.level;
    s_keepMagic = 0x4C414D50;
    ESP.restart();
  }
  // link it anew (another Tab5): both buttons 3 s
  static uint32_t both = 0;
  if (M5.BtnA.isPressed() && M5.BtnB.isPressed()) {
    if (!both) both = millis() | 1;
    else if (millis() - both > 3000 && g_pair == P_IDLE) { g_pair = P_NONE; both = millis() | 1; g_touch = millis(); dirty = true; }
  } else both = 0;
  if (dirty || millis() - drawn > 1000) { drawn = millis(); draw(); }
  backlight();
  delay(5);
}
