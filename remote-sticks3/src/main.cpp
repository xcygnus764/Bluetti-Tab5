// Display Plus pocket remote - M5Stack StickS3
//
// Power button: wake up. A: LOCK. B: UNLOCK. Hold B 3 s: pair with the Tab5
// (press PAIR on the Tab5's PRIUS screen first). Switches itself off after a
// few seconds, so the 250 mAh battery lasts months.
//
// It never connects: one signed message is sent in Bluetooth adverts for
// 2.5 s and the Tab5 (always scanning) picks it up. Format: see
// main/bluetti_remote.h in the Tab5 project.
//   command: FF FF 'D' 'P' 'R' 01 01 id[4] counter[4] cmd mac[8]
//   pairing: FF FF 'D' 'P' 'R' 01 02 id[4] key[16]
// The key is made here at random on the first start and kept in flash.
#include <M5Unified.h>
#include <NimBLEDevice.h>
#include <Preferences.h>
#include "mbedtls/md.h"
#include "esp_random.h"

static const uint32_t IDLE_OFF_MS = 8000;  // switch off after this long without a press
static const uint32_t ADV_MS = 2500;       // how long one message is sent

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

static void advertise(const uint8_t *payload, size_t n) {
  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  NimBLEAdvertisementData d;
  d.setManufacturerData(std::string((const char *)payload, n));  // AD type FF
  adv->setAdvertisementData(d);
  adv->setScanResponse(false);
  adv->setAdvertisementType(BLE_GAP_CONN_MODE_NON);  // nobody can connect
  adv->setMinInterval(32);                           // 20 ms
  adv->setMaxInterval(48);                           // 30 ms
  adv->start();
  delay(ADV_MS);
  adv->stop();
}

static void sendCmd(uint8_t cmd) {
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
  advertise(p, sizeof(p));
}

static void sendPair() {
  uint8_t p[7 + 20];
  const uint8_t head[7] = {0xFF, 0xFF, 'D', 'P', 'R', 1, 2};
  memcpy(p, head, 7);
  memcpy(p + 7, g_id, 4);
  memcpy(p + 11, g_key, 16);
  advertise(p, sizeof(p));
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
}

void loop() {
  M5.update();
  if (M5.BtnA.wasClicked()) {
    show("LOCK ...", TFT_ORANGE);
    sendCmd(1);
    show("LOCK sent", TFT_ORANGE);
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
    show("UNLOCK ...", TFT_SKYBLUE);
    sendCmd(2);
    show("UNLOCK sent", TFT_SKYBLUE);
    g_lastPress = millis();
  }
  if (millis() - g_lastPress > IDLE_OFF_MS) {
    show("off", TFT_DARKGREY, "power button: on");
    delay(300);
    M5.Display.setBrightness(0);
    M5.Power.powerOff();  // the PMIC switches everything off; the power button wakes it
    delay(2000);          // on USB power it may stay on: just wait for the next press
    g_lastPress = millis();
    M5.Display.setBrightness(80);
    show("READY", TFT_CYAN);
  }
  delay(10);
}
