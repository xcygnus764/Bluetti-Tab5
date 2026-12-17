// Display Plus sub unit for the M5Stack CoreS3.
//
// A plain Bluetooth extension for the Tab5: it scans for BLUETTI stations,
// connects the ones the Tab5 asks for (up to 5) and passes the bytes both ways
// over USB (relay_proto.h). Encryption, readings, settings and control all stay
// on the Tab5; nothing is stored here.
//
// Tasks: usbTask reads the USB link and writes to the stations at once;
// bleTask does what takes time (scan, connect); loop() draws the status screen.

#include <M5Unified.h>
#include <NimBLEDevice.h>
#include <driver/usb_serial_jtag.h>
#include <hal/usb_serial_jtag_ll.h>

#include "relay_proto.h"

static const int MAX_LINKS = 5;
static const int MAX_CH = 8;  // unit slots on the Tab5
static const uint32_t HOST_TIMEOUT_MS = 5000;
static const NimBLEUUID SVC((uint16_t)0xFF00), CHR_NOTIFY((uint16_t)0xFF01), CHR_WRITE((uint16_t)0xFF02),
    CHR_NOTIFY3((uint16_t)0xFF03);

struct Chan {
  NimBLEClient *client = nullptr;
  volatile bool wanted = false;        // the Tab5 wants this link
  volatile bool gone = false;          // disconnected, still to be reported
  volatile uint16_t conn = BLE_HS_CONN_HANDLE_NONE, writeH = 0;  // set while ready for writes
};
static Chan chans[MAX_CH];

struct Job {
  bool connect;  // false = disconnect
  uint8_t ch, mac[6], type;
};
static QueueHandle_t jobs;
static SemaphoreHandle_t txLock;
static volatile uint32_t hostAt = 0;    // last valid frame from the Tab5
static volatile bool hostOn = false;    // HELLO received
static volatile bool linked = false;    // the Tab5 also hears us (it sends PING only then)
static volatile uint32_t session = 0;   // counts HELLOs: each starts over
static volatile int unitsOnTab5 = 0;

// Write straight to the USB FIFO. The IDF 4.4 driver's own transmit path waits for
// a "FIFO empty" interrupt that it may already have cleared while it had nothing
// to send, and then never sends anything.
static bool usbWrite(const uint8_t *d, size_t n) {
  while (n) {
    for (int i = 0; !usb_serial_jtag_ll_txfifo_writable(); i++) {  // host has not fetched the last packet yet
      if (i < 20) delayMicroseconds(25);
      else if (i < 120) vTaskDelay(pdMS_TO_TICKS(1));
      else return false;
    }
    size_t k = usb_serial_jtag_ll_write_txfifo(d, n > 63 ? 63 : n);  // always a short packet
    usb_serial_jtag_ll_txfifo_flush();
    d += k;
    n -= k;
  }
  return true;
}
static void sendFrame(uint8_t type, uint8_t ch, const uint8_t *d = nullptr, size_t n = 0) {
  if (!hostOn) return;
  uint8_t f[relay::MAX_FRAME];
  size_t len = relay::encode(f, type, ch, d, n);
  if (!len) return;
  xSemaphoreTake(txLock, portMAX_DELAY);
  usbWrite(f, len);
  xSemaphoreGive(txLock);
}
static int linksUsed() {
  int n = 0;
  for (auto &c : chans) n += c.wanted;
  return n;
}

// ---- scanning ----
static bool startsCi(const char *s, const char *p) { return strncasecmp(s, p, strlen(p)) == 0; }
static bool looksLikeBluetti(const char *n) {  // same rule as the Tab5 program
  if (!n[0]) return false;
  if (strstr(n, "AORA") || strstr(n, "BLUETTI") || startsCi(n, "ELITE") || startsCi(n, "APEX")) return true;
  for (const char *p : {"AC", "EB", "EP", "PR"})
    if (startsCi(n, p) && isdigit((unsigned char)n[2])) return true;
  return false;
}

class ScanCB : public NimBLEAdvertisedDeviceCallbacks {
  struct Seen { uint8_t mac[6]; uint32_t at; uint16_t dev; bool named; } seen[16] = {};

  void onResult(NimBLEAdvertisedDevice *d) override {
    std::string name = d->getName();
    std::string m = d->haveManufacturerData() ? d->getManufacturerData() : std::string();
    const uint8_t *b = (const uint8_t *)m.data();
    bool bl = m.size() >= 2 && b[0] == 0x4C && b[1] == 0x42;
    if (!d->isAdvertisingService(SVC) && !looksLikeBluetti(name.c_str()) && !(bl && name.size())) return;
    int8_t inUse = -1;
    uint16_t dev = 0;
    if (bl && m.size() >= 6) {
      uint16_t prefix = b[2] | (b[3] << 8);
      if ((prefix & 0x7FFF) == 0x02F0) {
        inUse = (prefix & 0x8000) ? 1 : 0;
        dev = b[4] | (b[5] << 8);
      }
    }
    NimBLEAddress a = d->getAddress();
    uint8_t p[11 + 23];
    memcpy(p, a.getNative(), 6);
    // at most two reports a second per station, but pass on new details at once
    Seen *s = &seen[0];
    for (auto &x : seen) {
      if (memcmp(x.mac, p, 6) == 0) { s = &x; break; }
      if (x.at < s->at) s = &x;
    }
    uint32_t now = millis();
    bool named = name.size() > 0;
    if (memcmp(s->mac, p, 6) == 0 && now - s->at < 500 && (!dev || s->dev == dev) && (!named || s->named)) return;
    if (memcmp(s->mac, p, 6) != 0) *s = Seen();
    memcpy(s->mac, p, 6);
    s->at = now;
    if (dev) s->dev = dev;
    s->named |= named;

    p[6] = a.getType();
    p[7] = (uint8_t)(int8_t)constrain(d->getRSSI(), -127, 0);
    p[8] = (uint8_t)inUse;
    p[9] = dev & 0xFF;
    p[10] = dev >> 8;
    size_t nl = name.size() > 23 ? 23 : name.size();
    memcpy(p + 11, name.data(), nl);
    sendFrame(relay::R_ADV, 0, p, 11 + nl);
  }
};
static ScanCB scanCB;
static int scanDuty = -1;  // -1 off, 0 light (links open), 1 full
static void setScan(int duty) {
  NimBLEScan *s = NimBLEDevice::getScan();
  if (duty == scanDuty && (duty < 0 || s->isScanning())) return;
  if (s->isScanning()) s->stop();
  scanDuty = duty;
  if (duty < 0) return;
  // open links share the one radio: listen only part of the time then
  s->setInterval(duty ? 100 : 320);
  s->setWindow(duty ? 99 : 40);
  s->start(0, nullptr, false);
}

// ---- links ----
class ClientCB : public NimBLEClientCallbacks {
  void onDisconnect(NimBLEClient *c) override {
    for (auto &x : chans)
      if (x.client == c) {
        x.writeH = 0;
        x.conn = BLE_HS_CONN_HANDLE_NONE;
        x.gone = true;
      }
  }
};
static ClientCB clientCB;

static void dropAll() {
  for (auto &c : chans) {
    c.wanted = false;
    if (c.client && c.client->isConnected()) c.client->disconnect();
    c.gone = false;
  }
}

static void doConnect(const Job &j) {
  Chan &c = chans[j.ch];
  uint32_t ses = session;
  uint8_t why = 0;
  if (!c.wanted && linksUsed() >= MAX_LINKS) {
    why = 1;
    sendFrame(relay::R_CONNECT_FAIL, j.ch, &why, 1);
    return;
  }
  if (c.client && c.client->isConnected()) c.client->disconnect();
  for (int i = 0; i < 20 && c.client && c.client->isConnected(); i++) delay(50);
  c.gone = false;
  c.wanted = true;
  ble_addr_t raw;
  raw.type = j.type;
  memcpy(raw.val, j.mac, 6);
  NimBLEAddress addr(raw);
  if (!c.client) {
    c.client = NimBLEDevice::createClient();
    if (c.client) {
      c.client->setClientCallbacks(&clientCB, false);
      c.client->setConnectTimeout(5);
    }
  }
  uint8_t ch = j.ch;
  bool ok = false;
  do {
    if (!c.client || !c.client->connect(addr)) { why = 2; break; }
    NimBLERemoteService *svc = c.client->getService(SVC);
    if (!svc) { why = 3; break; }
    NimBLERemoteCharacteristic *n1 = svc->getCharacteristic(CHR_NOTIFY), *w = svc->getCharacteristic(CHR_WRITE),
                               *n3 = svc->getCharacteristic(CHR_NOTIFY3);
    if (!n1 || !w) { why = 4; break; }
    if (ses != session || !hostOn || !c.wanted) { why = 5; break; }
    c.conn = c.client->getConnId();
    c.writeH = w->getHandle();
    // report first: the station starts the key exchange as soon as we subscribe
    uint8_t p[8];
    memcpy(p, j.mac, 6);
    uint16_t mtu = c.client->getMTU();
    p[6] = mtu & 0xFF;
    p[7] = mtu >> 8;
    sendFrame(relay::R_CONNECTED, ch, p, 8);
    auto cb1 = [ch](NimBLERemoteCharacteristic *, uint8_t *d, size_t n, bool) { sendFrame(relay::R_NOTIFY1, ch, d, n); };
    auto cb3 = [ch](NimBLERemoteCharacteristic *, uint8_t *d, size_t n, bool) { sendFrame(relay::R_NOTIFY3, ch, d, n); };
    if (!n1->subscribe(true, cb1, true)) { why = 6; break; }
    if (n3) n3->subscribe(true, cb3, true);  // optional, older models have none
    ok = true;
  } while (false);
  if (ok) return;
  c.writeH = 0;
  if (c.client && c.client->isConnected()) c.client->disconnect();
  c.wanted = false;
  c.gone = false;
  if (ses == session) sendFrame(relay::R_CONNECT_FAIL, ch, &why, 1);
}

static void bleTask(void *) {
  uint32_t ses = session;
  for (;;) {
    if (hostOn && millis() - hostAt > HOST_TIMEOUT_MS) hostOn = false;  // Tab5 off or unplugged
    if (!hostOn || ses != session) {
      ses = session;
      setScan(-1);
      dropAll();
      if (!hostOn) {
        xQueueReset(jobs);
        delay(100);
        continue;
      }
    }
    for (int i = 0; i < MAX_CH; i++) {
      Chan &c = chans[i];
      if (!c.gone) continue;
      c.gone = false;
      if (!c.wanted) continue;  // we dropped it ourselves
      c.wanted = false;
      uint8_t z = 0;
      sendFrame(relay::R_DISCONNECTED, i, &z, 1);
    }
    setScan(linksUsed() ? 0 : 1);
    Job j;
    if (xQueueReceive(jobs, &j, pdMS_TO_TICKS(50)) != pdTRUE) continue;
    if (j.connect) {
      setScan(-1);  // connecting and scanning at once does not work
      doConnect(j);
    } else {
      Chan &c = chans[j.ch];
      if (c.client && c.client->isConnected()) {
        c.client->disconnect();  // onDisconnect -> reported above
      } else {
        c.wanted = false;
        c.gone = false;
        uint8_t z = 0;
        sendFrame(relay::R_DISCONNECTED, j.ch, &z, 1);
      }
    }
  }
}

// ---- USB link ----
static void sendHello() {
  uint8_t p[2] = {relay::PROTO_VER, MAX_LINKS};
  sendFrame(relay::R_HELLO, 0, p, 2);
}
static void onFrame(uint8_t type, uint8_t ch, const uint8_t *d, size_t n) {
  hostAt = millis();
  switch (type) {
    case relay::H_PING:
      if (hostOn) {
        unitsOnTab5 = n ? d[0] : 0;
        linked = true;
        uint16_t kb = ESP.getFreeHeap() / 1024;
        uint8_t p[3] = {(uint8_t)linksUsed(), (uint8_t)kb, (uint8_t)(kb >> 8)};
        sendFrame(relay::R_PONG, 0, p, 3);
        break;
      }
      // we restarted while the Tab5 kept running: same as HELLO
      [[fallthrough]];
    case relay::H_HELLO:
      xQueueReset(jobs);
      session++;
      linked = false;
      hostOn = true;
      sendHello();
      break;
    case relay::H_CONNECT:
    case relay::H_DISCONNECT: {
      if (ch >= MAX_CH || (type == relay::H_CONNECT && n < 7)) break;
      Job j = {type == relay::H_CONNECT, ch, {0}, 0};
      if (j.connect) {
        memcpy(j.mac, d, 6);
        j.type = d[6];
      }
      xQueueSend(jobs, &j, 0);
      break;
    }
    case relay::H_WRITE: {
      if (ch >= MAX_CH || !n) break;
      uint16_t h = chans[ch].writeH, conn = chans[ch].conn;
      if (h && conn != BLE_HS_CONN_HANDLE_NONE) ble_gattc_write_no_rsp_flat(conn, h, d, n);
      break;
    }
    default:
      break;
  }
}
static void usbTask(void *) {
  static relay::Parser parser;
  static uint8_t buf[256];
  for (;;) {
    int n = usb_serial_jtag_read_bytes(buf, sizeof(buf), pdMS_TO_TICKS(50));
    if (n > 0) parser.feed(buf, n, onFrame);
  }
}

// ---- status screen ----
// The CoreS3's own battery: icon, level and what it is doing.
static void drawBattery(M5Canvas &cv, int y) {
  static int level = -1;
  static bool charging = false, usb = false;
  static uint32_t at = 0;
  if (!at || millis() - at > 2000) {
    at = millis();
    level = M5.Power.getBatteryLevel();
    charging = M5.Power.isCharging() == m5::Power_Class::is_charging;
    usb = M5.Power.getVBUSVoltage() > 4000;
  }
  bool known = level >= 0;
  int pct = constrain(level, 0, 100);
  const char *what = charging ? "Charging" : !usb ? "On battery" : pct >= 95 ? "Full" : "USB power";
  uint16_t col = charging ? 0x07E0 : !usb && pct <= 20 ? 0xF800 : !usb ? 0xFD20 : 0xC618;
  char t[32];
  if (known) snprintf(t, sizeof(t), "%d%%  %s", pct, what);
  else snprintf(t, sizeof(t), "No battery reading");
  cv.setFont(&fonts::FreeSans9pt7b);
  const int iw = 34, ih = 16, gap = 10;
  int x = 160 - (iw + gap + cv.textWidth(t)) / 2;
  cv.drawRoundRect(x, y, iw - 3, ih, 3, col);
  cv.fillRect(x + iw - 3, y + 5, 3, ih - 10, col);
  if (known && pct) cv.fillRect(x + 2, y + 2, (iw - 7) * pct / 100, ih - 4, col);
  cv.setTextDatum(middle_left);
  cv.setTextColor(col);
  cv.drawString(t, x + iw + gap, y + ih / 2);
  cv.setTextDatum(top_center);
}
static void draw() {
  static M5Canvas cv(&M5.Display);
  if (!cv.width()) {
    cv.setPsram(true);
    cv.createSprite(M5.Display.width(), M5.Display.height());
  }
  int used = 0, live = 0;
  for (auto &c : chans) { used += c.wanted; live += c.writeH != 0; }
  cv.fillScreen(0x0000);
  cv.setTextDatum(top_center);
  cv.setFont(&fonts::FreeSansBold12pt7b);
  cv.setTextColor(0x07FF);
  cv.drawString("Display Plus", 160, 10);
  cv.setFont(&fonts::FreeSans9pt7b);
  cv.setTextColor(0x7BEF);
  cv.drawString("SUB UNIT", 160, 38);
  cv.setFont(&fonts::FreeSansBold18pt7b);
  bool ok = hostOn && linked;
  cv.setTextColor(ok ? 0x07E0 : 0xFD20);
  cv.drawString(ok ? "TAB5 OK" : hostOn ? "NO REPLY" : "NO TAB5", 160, 70);
  for (int i = 0; i < MAX_LINKS; i++) {
    int x = 160 + (i - 2) * 46;
    if (i < live) cv.fillCircle(x, 142, 14, 0x07E0);
    else cv.drawCircle(x, 142, 14, i < used ? 0xFD20 : 0x39E7);
  }
  cv.setFont(&fonts::FreeSans9pt7b);
  cv.setTextColor(0xC618);
  char t[40];
  if (hostOn) snprintf(t, sizeof(t), "%d / %d links   v3", live, MAX_LINKS);
  else snprintf(t, sizeof(t), "Connect to the Tab5 USB-A   v3");
  cv.drawString(t, 160, 172);
  drawBattery(cv, 208);
  cv.pushSprite(0, 0);
}

void setup() {
  auto cfg = M5.config();
  cfg.serial_baudrate = 0;     // the USB serial port is ours
  cfg.output_power = false;    // never feed 5 V back towards the Tab5
  cfg.internal_mic = cfg.internal_spk = cfg.internal_imu = false;
  M5.begin(cfg);
  M5.Power.setUsbOutput(false);
  M5.Power.setChargeCurrent(200);  // go easy on the Tab5's USB-A jack
  M5.Display.setBrightness(60);

  jobs = xQueueCreate(16, sizeof(Job));
  txLock = xSemaphoreCreateMutex();
  usb_serial_jtag_driver_config_t uc = {.tx_buffer_size = 4096, .rx_buffer_size = 4096};
  usb_serial_jtag_driver_install(&uc);  // used for receiving only, see usbWrite()
  usb_serial_jtag_ll_disable_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY);

  NimBLEDevice::init("");
  NimBLEDevice::setMTU(256);
  NimBLEScan *s = NimBLEDevice::getScan();
  s->setAdvertisedDeviceCallbacks(&scanCB, true);  // repeated adverts too
  s->setActiveScan(true);
  s->setMaxResults(0);
  xTaskCreatePinnedToCore(usbTask, "usb", 6144, nullptr, 5, nullptr, 1);
  xTaskCreatePinnedToCore(bleTask, "ble", 8192, nullptr, 3, nullptr, 1);
}

void loop() {
  M5.update();
  static uint32_t at = 0, touched = 0;
  static bool dim = false;
  if (M5.Touch.getCount()) touched = millis();
  bool d = hostOn && millis() - touched > 30000;  // dim once it just works, touch to wake
  if (d != dim) {
    dim = d;
    M5.Display.setBrightness(dim ? 8 : 60);
  }
  if (millis() - at > 500) {
    at = millis();
    draw();
  }
  delay(20);
}
