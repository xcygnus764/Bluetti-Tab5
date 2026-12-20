// Display Plus pocket remote - M5Stack StickS3
//
// Press A: LOCK. Press B: UNLOCK - straight from sleep, no power button.
// Hold A 5 s: forget my car. Hold B 3 s: pair with the Tab5 (press PAIR on the
// Tab5's PRIUS screen first). Sleeps (deep sleep, woken by A / B) a few seconds
// after the last press.
//
// The stick does the door itself: it connects to the OBD-II adapter (NEXAS
// NexLink, ELM327 over BLE) and sends the body ECU command - so it works even
// with the Tab5 and the power station flat. The adapter takes one link only:
// first a signed message goes out in adverts for 1.5 s, telling a Tab5 that
// holds the adapter to let go for 20 s (format: main/bluetti_remote.h in the
// Tab5 project). No Tab5 around: the stick just goes ahead.
//   command: FF FF 'D' 'P' 'R' 01 01 id[4] counter[4] cmd mac[8]
//   pairing: FF FF 'D' 'P' 'R' 01 02 id[4] key[16]
// The key is made here at random on the first start and kept in flash.
#include <M5Unified.h>
#include <NimBLEDevice.h>
#include <Preferences.h>
#include "mbedtls/md.h"
#include "esp_random.h"
#include "esp_sleep.h"
#include "driver/rtc_io.h"

static const uint32_t IDLE_OFF_MS = 5000;  // sleep after this long without a press
static const uint32_t ADV_MS = 1500;       // how long the "let go" message is sent
static const uint8_t CMD_STICK_LOCK = 3;    // to the Tab5: "release the adapter, the stick locks"
static const uint8_t CMD_STICK_UNLOCK = 4;

static Preferences prefs;
static uint8_t g_id[4], g_key[16];
static uint32_t g_ctr = 0;
static uint32_t g_lastPress = 0;

static void show(const char *big, uint16_t col, const char *small = nullptr) {
  auto &d = M5.Display;
  d.fillScreen(TFT_BLACK);
  d.setTextColor(TFT_DARKGREY, TFT_BLACK);
  d.setTextSize(1);
  d.setCursor(4, 4);
  int bat = M5.Power.getBatteryLevel();
  d.printf("Display Plus remote   bat %d%%", bat);
  d.setTextColor(col, TFT_BLACK);
  d.setTextSize(3);
  d.setCursor(4, 40);
  d.print(big);
  d.setTextSize(1);
  d.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  d.setCursor(4, 100);
  d.print(small ? small : "A: LOCK   B: UNLOCK   hold B: pair");
}

static void loadKeys() {
  prefs.begin("dpr", false);
  if (prefs.getBytesLength("key") != 16 || prefs.getBytesLength("id") != 4) {
    esp_fill_random(g_id, 4);  // the radio is on (NimBLE started): true random numbers
    esp_fill_random(g_key, 16);
    prefs.putBytes("id", g_id, 4);
    prefs.putBytes("key", g_key, 16);
    prefs.putUInt("ctr", 0);
  }
  prefs.getBytes("id", g_id, 4);
  prefs.getBytes("key", g_key, 16);
  g_ctr = prefs.getUInt("ctr", 0);
}

static void advertise(const uint8_t *payload, size_t n, uint32_t ms = ADV_MS) {
  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  NimBLEAdvertisementData d;
  d.setManufacturerData(std::string((const char *)payload, n));  // AD type FF
  adv->setAdvertisementData(d);
  adv->setScanResponse(false);
  adv->setAdvertisementType(BLE_GAP_CONN_MODE_NON);  // nobody can connect
  adv->setMinInterval(32);                           // 20 ms
  adv->setMaxInterval(48);                           // 30 ms
  adv->start();
  if (ms) {  // 0: keep sending in the background (advStop() ends it)
    delay(ms);
    adv->stop();
  }
}
static void advStop() { NimBLEDevice::getAdvertising()->stop(); }

static void sendCmd(uint8_t cmd, uint32_t ms = ADV_MS) {  // the signed "let go" message for the Tab5
  g_ctr++;
  prefs.putUInt("ctr", g_ctr);  // stored before sending: a counter is never used twice
  uint8_t p[7 + 17];
  const uint8_t head[7] = {0xFF, 0xFF, 'D', 'P', 'R', 1, 1};
  memcpy(p, head, 7);
  uint8_t *m = p + 7;
  memcpy(m, g_id, 4);
  m[4] = g_ctr & 0xFF;
  m[5] = (g_ctr >> 8) & 0xFF;
  m[6] = (g_ctr >> 16) & 0xFF;
  m[7] = (g_ctr >> 24) & 0xFF;
  m[8] = cmd;
  uint8_t full[32];
  mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), g_key, 16, m, 9, full);
  memcpy(m + 9, full, 8);
  advertise(p, sizeof(p), ms);
}

static void sendPair() {
  uint8_t p[7 + 20];
  const uint8_t head[7] = {0xFF, 0xFF, 'D', 'P', 'R', 1, 2};
  memcpy(p, head, 7);
  memcpy(p + 7, g_id, 4);
  memcpy(p + 11, g_key, 16);
  advertise(p, sizeof(p), 2500);
}

// ---- the OBD-II adapter (ELM327 over BLE) ----
static NimBLEClient *g_cli = nullptr;
static NimBLERemoteCharacteristic *g_wr = nullptr;
static String g_rx;
static volatile bool g_prompt = false;

static bool nameIsObd(const std::string &n) {
  String s = String(n.c_str());
  s.toUpperCase();
  const char *k[] = {"NEXAS", "NEXLINK", "OBD", "ELM", "VLINK", "V-LINK", "VEEPEAK", "VGATE", "KONNWEI", "ICAR"};
  for (auto x : k)
    if (s.indexOf(x) >= 0) return true;
  return false;
}

// The adapter's address: remembered after the first time, else a short scan.
// "My car": the adapter's address (only this one is ever used once registered)
// and a fingerprint of the VIN (HMAC with the stick's key; the VIN itself is
// never stored). Registered on the first use, after a yes on the screen.
static bool g_newAdapter = false;
static String g_seen;  // what the last search heard (shown when no adapter was found)
// Stop the scan the moment an adapter's name is heard (no waiting out the 6 s).
static volatile bool g_hit = false;
static NimBLEAddress g_hitAddr;
class ScanCb : public NimBLEAdvertisedDeviceCallbacks {
  void onResult(NimBLEAdvertisedDevice *d) override {
    if (g_hit || !d->haveName() || !nameIsObd(d->getName())) return;
    g_hitAddr = d->getAddress();
    g_hit = true;
    NimBLEDevice::getScan()->stop();
  }
};
static ScanCb g_scanCb;
static bool findAdapter(NimBLEAddress &out) {
  String a = prefs.getString("obd", "");
  g_newAdapter = false;
  if (a.length()) {
    out = NimBLEAddress(std::string(a.c_str()), (uint8_t)prefs.getUChar("obdt", 0));
    return true;
  }
  g_newAdapter = true;
  NimBLEScan *sc = NimBLEDevice::getScan();
  sc->setActiveScan(true);   // the name often comes only in the scan response
  sc->setInterval(100);
  sc->setWindow(99);         // listen nearly all the time
  sc->setAdvertisedDeviceCallbacks(&g_scanCb, false);
  g_hit = false;
  g_seen = "";
  int seen = 0;
  // Two looks of 6 s: a Tab5 that held the adapter needs a moment to let go,
  // and the adapter only advertises again once it is free.
  for (int t = 0; t < 2; t++) {
    show("searching", TFT_YELLOW, t ? "OBD adapter... (2nd look)" : "OBD adapter...");
    NimBLEScanResults r = sc->start(6, false);
    if (g_hit) {
      out = g_hitAddr;
      sc->clearResults();
      return true;
    }
    for (int i = 0; i < r.getCount(); i++) {
      NimBLEAdvertisedDevice d = r.getDevice(i);
      if (d.haveName() && nameIsObd(d.getName())) {
        out = d.getAddress();  // saved only when the car is registered (yes on the screen)
        sc->clearResults();
        return true;
      }
    }
    seen = r.getCount();
    g_seen = "";
    for (int i = 0, k = 0; i < r.getCount() && k < 2; i++) {  // a hint of what was heard
      NimBLEAdvertisedDevice d = r.getDevice(i);
      if (!d.haveName()) continue;
      g_seen += (k++ ? ", " : " ");
      g_seen += String(d.getName().substr(0, 10).c_str());
    }
    sc->clearResults();
  }
  g_seen = String("heard ") + seen + g_seen;
  return false;
}

static void onRx(NimBLERemoteCharacteristic *, uint8_t *d, size_t n, bool) {
  for (size_t i = 0; i < n; i++) {
    if (d[i] == '>') g_prompt = true;
    else if (g_rx.length() < 600) g_rx += (char)d[i];
  }
}

static bool elm(const char *c, String &ans, uint32_t ms = 2500) {
  g_rx = "";
  g_prompt = false;
  String line = String(c) + "\r";
  if (!g_wr->writeValue((const uint8_t *)line.c_str(), line.length(), !g_wr->canWriteNoResponse())) return false;
  uint32_t t0 = millis();
  while (!g_prompt) {
    if (millis() - t0 > ms || !g_cli->isConnected()) return false;
    delay(10);
  }
  ans = g_rx;
  ans.replace("\r", " ");
  ans.trim();
  return true;
}

// ISO 15765 answer "7E8 10 14 49 02 01 4A .. 7E8 21 .." -> bytes after 49 02.
static int vinBytes(const String &a, uint8_t *out, int maxn, uint8_t sid = 0x49, uint8_t pid = 0x02) {
  uint8_t buf[64];
  int n = 0, want = -1;
  int i = 0, len = a.length();
  auto tok = [&](String &t) -> bool {
    while (i < len && a[i] == ' ') i++;
    t = "";
    while (i < len && a[i] != ' ') t += a[i++];
    return t.length() > 0;
  };
  String t;
  while (tok(t)) {
    if (t.length() == 3) {  // header, then the PCI byte
      String p;
      if (!tok(p)) break;
      int pci = strtol(p.c_str(), nullptr, 16);
      if ((pci >> 4) == 0) { n = 0; want = pci & 0x0F; }
      else if ((pci >> 4) == 1) {
        String l2;
        if (!tok(l2)) break;
        n = 0;
        want = ((pci & 0x0F) << 8) | strtol(l2.c_str(), nullptr, 16);
      }
      continue;
    }
    if (t.length() == 2 && want >= 0 && n < want && n < (int)sizeof(buf)) buf[n++] = strtol(t.c_str(), nullptr, 16);
  }
  if (want < 2 || n < want || buf[0] != sid || buf[1] != pid) return -1;
  int m = n - 2 < maxn ? n - 2 : maxn;
  memcpy(out, buf + 2, m);
  return m;
}

// The VIN from the engine ECU (only with the car switched on). True + the
// fingerprint and the last 4 characters when it answered.
static bool readVin(uint8_t fp[32], char tail[5]) {
  String a;
  uint8_t d[40];
  int n = -1;
  const char *sh[] = {"ATSH7E0", "ATSH7E2"};  // engine ECU, then hybrid ECU
  const char *ra[] = {"ATCRA7E8", "ATCRA7EA"};
  for (int q = 0; q < 2 && n < 17; q++)  // 0902 (OBD-II), then 1A90 (Toyota's own; JDM cars)
    for (int k = 0; k < 2 && n < 17; k++) {
      elm(sh[k], a);
      elm(ra[k], a);
      n = elm(q == 0 ? "0902" : "1A90", a, 3000) ? vinBytes(a, d, sizeof(d), q == 0 ? 0x49 : 0x5A, q == 0 ? 0x02 : 0x90) : -1;
    }
  elm("ATCRA", a);
  if (n < 17) return false;
  const char *v = (const char *)d + (n - 17);  // the VIN is the last 17 bytes
  mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), g_key, 16, (const uint8_t *)v, 17, fp);
  memcpy(tail, v + 13, 4);
  tail[4] = 0;
  return true;
}

// First use: "register this car?" A = yes, B = no (10 s).

// Connect, send the door command, put the adapter back (ATZ) and let go.
// Returns: 2 OK, 3 refused, 4 no answer, 5 adapter not found / not connected.
static int obdDoor(bool lock) {
  NimBLEAddress addr;
  g_seen = "";
  if (!findAdapter(addr)) return 5;
  show(lock ? "LOCK ..." : "UNLOCK ...", lock ? TFT_ORANGE : TFT_SKYBLUE, "connecting to the adapter");
  if (!g_cli) g_cli = NimBLEDevice::createClient();
  g_cli->setConnectTimeout(3);
  bool up = false;
  for (int i = 0; i < 4 && !up; i++) up = g_cli->connect(addr);  // a Tab5 may still be letting go
  if (!up) { advStop(); g_seen = "found it, but it did not let me in"; return 5; }
  advStop();  // connected: the Tab5 (if it held the adapter) has let go
  g_wr = nullptr;
  NimBLERemoteCharacteristic *nt = nullptr;
  // the usual serial service first (quick); the full discovery only without it
  if (NimBLERemoteService *sv = g_cli->getService(NimBLEUUID((uint16_t)0xFFF0))) {
    nt = sv->getCharacteristic(NimBLEUUID((uint16_t)0xFFF1));
    g_wr = sv->getCharacteristic(NimBLEUUID((uint16_t)0xFFF2));
    if (nt && !nt->canNotify()) nt = nullptr;
  }
  if (!nt || !g_wr) {
    nt = nullptr;
    g_wr = nullptr;
  }
  auto *svcs = (nt && g_wr) ? nullptr : g_cli->getServices(true);
  if (svcs) for (auto *sv : *svcs) {
    auto *chrs = sv->getCharacteristics(true);
    for (auto *ch : *chrs) {
      if (ch->getUUID() == NimBLEUUID((uint16_t)0xFFF1) && ch->canNotify() && !nt) nt = ch;
      if (ch->getUUID() == NimBLEUUID((uint16_t)0xFFF2) && !g_wr) g_wr = ch;
    }
  }
  if (!nt || !g_wr || !nt->subscribe(true, onRx)) {
    g_cli->disconnect();
    g_seen = "connected, no serial channel";
    return 5;
  }
  String a;
  // ATD (defaults) is quick; ATZ (a full reset, ~1 s) only if that gets no answer
  if (!elm("ATD", a, 1500)) {
    elm("ATZ", a, 3000);
    delay(200);
  }
  elm("ATE0", a);
  elm("ATSP6", a);   // CAN 11 bit 500 k (ZVW30)
  elm("ATH1", a);
  elm("ATS1", a);
  // is this my car?
  uint8_t fp[32];
  char tail[5] = "";
  // a registered car without a VIN fingerprint (the ZVW30 gives none): skip the questions
  bool hasVin = (g_newAdapter || prefs.getBytesLength("vinfp") == 32) ? readVin(fp, tail) : false;
  if (g_newAdapter) {
    (void)tail;  // the first adapter found becomes "my car" - no question asked
    prefs.putString("obd", addr.toString().c_str());
    prefs.putUChar("obdt", addr.getType());
    if (hasVin) prefs.putBytes("vinfp", fp, 32);
    else prefs.remove("vinfp");
    show(lock ? "LOCK ..." : "UNLOCK ...", lock ? TFT_ORANGE : TFT_SKYBLUE, "my car registered");
  } else if (hasVin && prefs.getBytesLength("vinfp") == 32) {
    uint8_t reg[32];
    prefs.getBytes("vinfp", reg, 32);
    if (memcmp(reg, fp, 32) != 0) {  // the adapter is in another car now
      elm("ATZ", a, 3000);
      g_cli->disconnect();
      return 7;
    }
  }
  // (car off: no VIN answer - the registered adapter address is the check)
  // body ECU 750, extended address 40, answers on 758 with 40
  elm("ATSH750", a);
  elm("ATCRA758", a);
  elm("ATCEA40", a);
  elm("ATCER40", a);
  int res = 4;
  for (int tryn = 0; tryn < 2 && res == 4; tryn++) {  // a sleeping bus may need a second go
    if (elm(lock ? "3011068000" : "3011064000", a, 3000)) {
      if (a.indexOf(" 70 ") >= 0 || a.endsWith(" 70") || a.indexOf(" 70 11") >= 0) res = 2;
      else if (a.indexOf("7F") >= 0) res = 3;
    }
    Serial.printf("door: %s\n", a.c_str());
  }
  return res;  // doDoor shows the result first, then obdLetGo()
}
// Back to factory settings (the Tab5 starts it over cleanly) and let go.
static void obdLetGo() {
  if (!g_cli || !g_cli->isConnected()) return;
  String a;
  elm("ATZ", a, 3000);
  g_cli->disconnect();
}

static void doDoor(bool lock) {
  show(lock ? "LOCK ..." : "UNLOCK ...", lock ? TFT_ORANGE : TFT_SKYBLUE, "connecting to the adapter");
  // "let go" for a Tab5 that holds the adapter: sent in the background while connecting
  sendCmd(lock ? CMD_STICK_LOCK : CMD_STICK_UNLOCK, 0);
  int r = obdDoor(lock);
  advStop();
  const char *w = lock ? "LOCK" : "UNLOCK";
  char big[24], small[48];
  if (r == 2) snprintf(big, sizeof(big), "%s OK", w);
  else snprintf(big, sizeof(big), "%s ?", w);
  snprintf(small, sizeof(small), "%s", r == 2 ? "the car said OK" : r == 3 ? "the car refused" :
                                      r == 4 ? "no answer from the car" : r == 6 ? "not registered - nothing sent" :
                                      r == 7 ? "NOT MY CAR - nothing sent" :
                                      g_seen.length() ? g_seen.c_str() : "adapter not found");
  show(big, r == 2 ? TFT_GREEN : TFT_RED, small);
  obdLetGo();
}

// Deep sleep, woken by A (GPIO11) or B (GPIO12): both buttons pull their pin
// low. The screen is put to sleep; the RTC pull-ups keep the pins high.
static const gpio_num_t PIN_A = GPIO_NUM_11, PIN_B = GPIO_NUM_12;
static void goToSleep() {
  while (M5.BtnA.isPressed() || M5.BtnB.isPressed()) { M5.update(); delay(10); }  // not while held
  M5.Display.setBrightness(0);
  M5.Display.sleep();
  M5.Display.waitDisplay();
  NimBLEDevice::deinit(true);
  rtc_gpio_pullup_en(PIN_A);
  rtc_gpio_pullup_en(PIN_B);
  rtc_gpio_pulldown_dis(PIN_A);
  rtc_gpio_pulldown_dis(PIN_B);
  esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);  // keep the pull-ups
  esp_sleep_enable_ext1_wakeup((1ULL << PIN_A) | (1ULL << PIN_B), ESP_EXT1_WAKEUP_ANY_LOW);
  esp_deep_sleep_start();
}

// Woken by a button: act on it at once. A short press does the door; held
// long it is "forget my car" (A, 5 s) or "pair" (B, 3 s) as before.
static void onWake() {
  if (esp_sleep_get_wakeup_cause() != ESP_SLEEP_WAKEUP_EXT1) return;
  uint64_t st = esp_sleep_get_ext1_wakeup_status();
  bool a = st & (1ULL << PIN_A), b = st & (1ULL << PIN_B);
  if (!a && !b) return;
  uint32_t t0 = millis();
  // short press: released within 0.8 s -> the door; still held -> leave it to loop()
  while (millis() - t0 < 800) {
    M5.update();
    if (a && !M5.BtnA.isPressed()) { doDoor(true); M5.update(); M5.update(); g_lastPress = millis(); return; }
    if (b && !M5.BtnB.isPressed()) { doDoor(false); M5.update(); M5.update(); g_lastPress = millis(); return; }
    delay(10);
  }
  M5.update();
}

void setup() {
  auto cfg = M5.config();
  cfg.internal_spk = false;  // not needed: less current
  cfg.internal_mic = false;
  M5.begin(cfg);
  M5.Display.setRotation(1);
  M5.Display.setBrightness(80);
  NimBLEDevice::init("");
  NimBLEDevice::setPower(ESP_PWR_LVL_P9);  // reach the car from a few metres away
  loadKeys();
  char s[48];
  snprintf(s, sizeof(s), "id %02X%02X%02X%02X   A: LOCK  B: UNLOCK", g_id[0], g_id[1], g_id[2], g_id[3]);
  show("READY", TFT_CYAN, s);
  g_lastPress = millis();
  onWake();
}

void loop() {
  M5.update();
  if (M5.BtnA.pressedFor(5000)) {  // forget my car (adapter + VIN)
    prefs.remove("obd");
    prefs.remove("obdt");
    prefs.remove("vinfp");
    show("car forgotten", TFT_YELLOW, "next press: registers again");
    while (M5.BtnA.isPressed()) { M5.update(); delay(10); }
    M5.update();
    g_lastPress = millis();
  } else if (M5.BtnA.wasClicked()) {
    doDoor(true);
    g_lastPress = millis();
  }
  if (M5.BtnB.pressedFor(3000)) {
    show("PAIRING", TFT_GREEN, "Tab5: PRIUS screen -> PAIR first");
    sendPair();
    show("pair sent", TFT_GREEN, "Tab5 should say: paired");
    while (M5.BtnB.isPressed()) { M5.update(); delay(10); }
    M5.update();  // drop the release of this long press
    g_lastPress = millis();
  } else if (M5.BtnB.wasClicked()) {
    doDoor(false);
    g_lastPress = millis();
  }
  if (millis() - g_lastPress > IDLE_OFF_MS) {
    show("off", TFT_DARKGREY, "power button: on");
    delay(300);
    goToSleep();
  }
  delay(10);
}
