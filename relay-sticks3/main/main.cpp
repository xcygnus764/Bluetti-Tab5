// Stick Relay - M5Stack StickS3 as a small Wi-Fi relay, nothing else.
//
//   iPhone's hotspot  ->  StickS3  ->  iPad, Display Plus (Tab5), ...
//
// Up to three networks to get the internet from, the first one preferred (links.h).
// The chip has no classic Bluetooth, so no Bluetooth tethering of its own: for that
// the shared net of a Tab5 with the USB dongle is saved as the second one.
//
// One radio does both sides in turns, on the hotspot's channel. Made to find out
// how much a chip that has nothing else to do can pass on (the Tab5: 6-7 Mbps).
// No Bluetooth at all: even a light scan costs half of the speed.
//
// The same program runs on a CoreS3 (CONFIG_RELAY_CORES3), there with a Bluetooth
// dongle on its own USB-C socket (dongle.cpp): when none of the Wi-Fi networks has
// internet, the net comes through the iPhone's Bluetooth tethering.
//
// Set up without a computer: join the network on the screen (QR code), open
// http://192.168.5.1, choose the iPhone, type its hotspot password.
// The name and password of the stick's own network are random, made on the stick.
// Neither network's name nor password goes into the log.
#include <M5Unified.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>

#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "mbedtls/md5.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_netif_net_stack.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_private/wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/sockets.h"
#include <net/if.h>
#include "nvs.h"
#include "nvs_flash.h"

#ifdef CONFIG_RELAY_CORES3
#include "dongle.h"
#define PROG "cores3-relay"
#define POWER_IN "/DC"
#define EXT_MIN 2000  // measured through a divider: 5 V read as 2.8
#define OTA_DIR "cores3-relay"
#define ITSELF "CoreS3"
#define VIA "BT テザリング"
#define VIA_LOG "Bluetooth"
#define alt_usb dongle_usb
#define alt_netif dongle_netif  // the other way out when no Wi-Fi has internet
#define alt_up dongle_up
#define DG_HELP "<p><small>iPhone の登録は本体の画面で：画面を右へ進めて「BT テザリング」。Wi-Fi のネットの元が使えない間だけ、自動で BT テザリングに切り替わります。</small></p>"
#else
#define PROG "stick-relay"
#define POWER_IN ""
#define EXT_MIN 4000
#define OTA_DIR "stick"
#define ITSELF "スティック"
#include "usbnet.h"
#define VIA "USB ケーブル"
#define VIA_LOG "the USB cable"
#define alt_netif usbnet_netif
#define alt_usb() false
#define alt_up usbnet_up
#define DG_HELP "<p><small>試験中：iPhone の USB-C にスティックを挿し、「インターネット共有」をオンにすると、LAN アダプターとして iPhone のネットを受け取れるか試します。Wi-Fi のネットの元が使えない間だけ使います。</small></p>"
#endif
static const char *HOST = "192.168.5.1";  // not 192.168.4.x: that is the Tab5's own shared net
#define NOW() (esp_timer_get_time() / 1000)

// ---------------- log (RAM, http://192.168.5.1/log) ----------------
static char (*s_log)[112];  // [80], in the PSRAM
static unsigned s_logN = 0;
static portMUX_TYPE s_logMux = portMUX_INITIALIZER_UNLOCKED;
static void ev(const char *fmt, ...) {
  if (!s_log) return;
  char b[112];
  const int s = (int)(NOW() / 1000);
  int k = snprintf(b, sizeof(b), "%d:%02d:%02d ", s / 3600, s / 60 % 60, s % 60);
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b + k, sizeof(b) - k, fmt, ap);
  va_end(ap);
  portENTER_CRITICAL(&s_logMux);
  memcpy(s_log[s_logN % 80], b, sizeof(b));
  s_logN++;
  portEXIT_CRITICAL(&s_logMux);
}

static volatile int s_mvBat = 0, s_mvUsb = 0, s_mvExt = 0, s_chg = -1, s_bat = -1;  // read by the main loop
static volatile bool s_viaBt = false, s_btNet = false;  // CoreS3: the net goes over the phone's Bluetooth; and it answers
#ifdef CONFIG_RELAY_CORES3
static const char *power_words() {  // for the page
  static char b[96];
  const int v = s_mvBat, x = s_mvExt;
  snprintf(b, sizeof(b), "%s（電池 %d %%、%d.%02d V）", s_chg == 1 ? "充電中" : x > 2000 ? "外部電源、充電は休み" : "電池だけ", (int)s_bat, v / 1000, v / 10 % 100);
  return b;
}
static void alt_words(char *o, size_t n) {
  dongle_info_t d;
  dongle_info(&d);
  if (d.state == DG_READY) {
    const char *w = d.pairing ? "登録中" : !d.paired ? "iPhone が未登録" : d.keyLost ? "登録し直してください" : d.net ? (s_viaBt ? "BT テザリングで通信中" : "BT テザリング待機中") : d.pan ? "iPhone につないでいます" : "iPhone を待っています";
    snprintf(o, n, "%s", w);
  }
  else if (d.state == DG_PHONE) snprintf(o, n, "%s", d.phone);
  else if (d.state == DG_OTHER) snprintf(o, n, "別の機器 %04X:%04X", d.vid, d.pid);
  else {
    static const char *const W[] = {"準備中", "USB ケーブルを抜いてください", "外から給電中", "USB が動きません", "さがしています", "ありません", "", "確認中", "", "応答なし"};
    snprintf(o, n, "%s", W[d.state]);
  }
}
#else
static const char *power_words() { return ""; }
static void alt_words(char *o, size_t n) {
  usbnet_info_t u;
  usbnet_info(&u);
  static const char *const W[] = {"相手なし", "相手が見つけた", "LAN として認識", "相手はもらう側", ""};
  if (u.state == UN_ADDRESS) snprintf(o, n, "%s", s_viaBt ? s_btNet ? "iPhone のネットで通信中" : "アドレスあり、確認中" : "使えます（待機中）");
  else if (u.state == UN_OFF) snprintf(o, n, "%s", W[0]);
  else snprintf(o, n, "%s 受%u 送%u", W[u.state], (unsigned)u.in, (unsigned)u.out);
}
#endif

// ---------------- settings ----------------
#include "links.h"
struct Net { char s[33], p[65]; uint8_t ch; };
static Net s_nets[Links::MAXN] = {};                 // where the internet comes from, in order
static volatile int s_nn = 0;
static portMUX_TYPE s_netMux = portMUX_INITIALIZER_UNLOCKED;
static Links s_lk;                                   // main loop only
static char s_ap[33] = "", s_apPass[17] = "";       // the stick's own network
static uint8_t s_ch = 6;                             // where the preferred one was last: our channel at start-up
static void nv_get(nvs_handle_t h, const char *k, char *v, size_t n) { if (nvs_get_str(h, k, v, &n) != ESP_OK) v[0] = 0; }
static void load() {
  nvs_handle_t h;
  if (nvs_open("relay", NVS_READWRITE, &h) != ESP_OK) return;
  size_t z = sizeof(s_nets);
  uint8_t c = 0;
  if (nvs_get_blob(h, "nets", s_nets, &z) != ESP_OK || z != sizeof(s_nets)) {
    memset(s_nets, 0, sizeof(s_nets));
    nv_get(h, "up", s_nets[0].s, sizeof(s_nets[0].s));  // the first versions knew one
    nv_get(h, "upp", s_nets[0].p, sizeof(s_nets[0].p));
    if (nvs_get_u8(h, "ch", &c) == ESP_OK && c >= 1 && c <= 13) s_nets[0].ch = c;
    if (s_nets[0].s[0]) { nvs_set_blob(h, "nets", s_nets, sizeof(s_nets)); nvs_erase_key(h, "up"); nvs_erase_key(h, "upp"); nvs_erase_key(h, "ch"); }
  }
  while (s_nn < Links::MAXN && s_nets[s_nn].s[0]) s_nn = s_nn + 1;
  nv_get(h, "ap", s_ap, sizeof(s_ap));
  nv_get(h, "app", s_apPass, sizeof(s_apPass));
  if (s_nets[0].ch) s_ch = s_nets[0].ch;
  if (!s_ap[0] || strlen(s_apPass) < 8) {  // the radio is on: true random numbers
    static const char C[] = "abcdefghjkmnpqrstuvwxyz23456789";  // 31 of them, none that look alike
    auto rnd = [&](char *p, int n) { for (int i = 0; i < n;) { uint8_t r; esp_fill_random(&r, 1); if (r < 248) p[i++] = C[r % 31]; } p[n] = 0; };
    char t[5];
    rnd(t, 4);
    snprintf(s_ap, sizeof(s_ap), "Relay-%s", t);
    rnd(s_apPass, 10);
    nvs_set_str(h, "ap", s_ap);
    nvs_set_str(h, "app", s_apPass);
  }
  nvs_commit(h);
  nvs_close(h);
}
static void save_nets() {
  nvs_handle_t h;
  if (nvs_open("relay", NVS_READWRITE, &h) != ESP_OK) return;
  Net t[Links::MAXN];
  portENTER_CRITICAL(&s_netMux);
  memcpy(t, s_nets, sizeof(t));
  portEXIT_CRITICAL(&s_netMux);
  nvs_set_blob(h, "nets", t, sizeof(t));
  nvs_commit(h);
  nvs_close(h);
}

// ---------------- counting, and waiting instead of dropping ----------------
// Both interfaces hand their packets to these. When the radio's buffers are full
// the packet waits a little (the queue then fills back towards the sender)
// instead of being dropped, which would slow the sender down far more.
static volatile uint32_t s_down = 0, s_upB = 0, s_waits = 0, s_drops = 0;
static netif_linkoutput_fn s_apOut = nullptr, s_staOut = nullptr;
static err_t IRAM_ATTR out_wait(netif_linkoutput_fn f, struct netif *n, struct pbuf *p) {
  err_t e = f(n, p);
  if (e == ERR_MEM) {
    s_waits = s_waits + 1;
    for (int i = 0; i < 25 && e == ERR_MEM; i++) { vTaskDelay(1); e = f(n, p); }
    if (e != ERR_OK) s_drops = s_drops + 1;
  }
  return e;
}
static err_t IRAM_ATTR ap_out(struct netif *n, struct pbuf *p) {
  const uint32_t l = p->tot_len;
  const err_t e = out_wait(s_apOut, n, p);
  if (e == ERR_OK) s_down = s_down + l;
  return e;
}
static err_t IRAM_ATTR sta_out(struct netif *n, struct pbuf *p) {
  const uint32_t l = p->tot_len;
  const err_t e = out_wait(s_staOut, n, p);
  if (e == ERR_OK) s_upB = s_upB + l;
  return e;
}

// ---------------- connections that died with a change of network ----------------
#include "oldconn.h"
static OldConn *s_old = nullptr;
static volatile int64_t s_oldAt = 0;  // the last change
static volatile uint32_t s_resets = 0;
static netif_input_fn s_apInp = nullptr;
static err_t ap_in(struct pbuf *p, struct netif *n) {  // everything a device sends
  uint8_t a[54];
  if (s_old && s_oldAt && NOW() - s_oldAt < 300000 && s_old->answer((const uint8_t *)p->payload, p->len, 0xC0A805, a)) {
    esp_wifi_internal_tx(WIFI_IF_AP, a, sizeof(a));
    s_resets = s_resets + 1;
    pbuf_free(p);
    return ERR_OK;
  }
  return s_apInp(p, n);
}

// ---------------- Wi-Fi ----------------
static esp_netif_t *s_apIf, *s_staIf;
static volatile bool s_joined = false, s_net = false, s_scanning = false;
static volatile int s_clients = 0, s_reason = 0, s_rtt = -1, s_cur = -1;
static volatile int64_t s_apIn = 0;
// from the event task to the main loop, which decides
static volatile int s_evScan = -1, s_evDown = 0;  // channel it was found on (0 = not there); reason
static volatile bool s_evUp = false, s_leaving = false;
static char s_ip[16] = "";
static wifi_ap_record_t s_aps[20];
static uint16_t s_apsN = 0;

static void ap_ready() {  // after every start of the access point its interface is new
  struct netif *n = (struct netif *)esp_netif_get_netif_impl(s_apIf);
  if (!n || !netif_is_up(n)) return;
  if (!n->napt) ev("passing on: %s", esp_err_to_name(esp_netif_napt_enable(s_apIf)));
  if (n->linkoutput != ap_out) { s_apOut = n->linkoutput; n->linkoutput = ap_out; }
  if (n->input != ap_in) { s_apInp = n->input; n->input = ap_in; }
}
static void sta_ready() {
  struct netif *n = (struct netif *)esp_netif_get_netif_impl(s_staIf);
  if (n && n->linkoutput != sta_out) { s_staOut = n->linkoutput; n->linkoutput = sta_out; }
}
static volatile bool s_look = false;
// how busy the two processors were at most since the last speed test, and what came from USB
static volatile int s_cpu0 = 0, s_cpu1 = 0;
static volatile uint32_t s_usbAll = 0, s_usbNone = 0;  // most in a second
static void load_tick() {
  static uint32_t i0 = 0, i1 = 0, a0 = 0, n0 = 0;
  static int64_t at = 0;
  const int64_t t = esp_timer_get_time();
  const uint32_t j0 = ulTaskGetIdleRunTimeCounterForCore(0), j1 = ulTaskGetIdleRunTimeCounterForCore(1);
  uint32_t a = 0, n = 0;
#ifdef CONFIG_RELAY_CORES3
  dongle_counts(&a, &n);
#endif
  if (at) {
    const float us = (float)(t - at);
    const int c0 = 100 - (int)((j0 - i0) * 100.f / us), c1 = 100 - (int)((j1 - i1) * 100.f / us);
    if (c0 > s_cpu0) s_cpu0 = c0;
    if (c1 > s_cpu1) s_cpu1 = c1;
    if (a - a0 > s_usbAll) s_usbAll = a - a0;
    if (n - n0 > s_usbNone) s_usbNone = n - n0;
  }
  at = t; i0 = j0; i1 = j1; a0 = a; n0 = n;
}
static volatile uint32_t s_looks = 0;
static void look(int k, int ch) {
  static char name[33];
  portENTER_CRITICAL(&s_netMux);
  memcpy(name, s_nets[k].s, sizeof(name));
  portEXIT_CRITICAL(&s_netMux);
  wifi_scan_config_t sc = {};
  sc.ssid = (uint8_t *)name;
  sc.channel = ch;
  sc.scan_time.active.min = 60;
  sc.scan_time.active.max = 100;
  s_evScan = -1;
  s_look = s_scanning = true;
  s_looks = s_looks + 1;
  if (esp_wifi_scan_start(&sc, false) != ESP_OK) { s_look = s_scanning = false; s_evScan = 0; }
}
static void join(int k, int ch) {
  Net t;
  portENTER_CRITICAL(&s_netMux);
  t = s_nets[k];
  portEXIT_CRITICAL(&s_netMux);
  wifi_config_t c = {};
  memcpy(c.sta.ssid, t.s, strlen(t.s));
  memcpy(c.sta.password, t.p, strlen(t.p) > 63 ? 64 : strlen(t.p));
  c.sta.threshold.authmode = t.p[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
  c.sta.pmf_cfg.capable = true;
  c.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
  c.sta.scan_method = WIFI_FAST_SCAN;
  c.sta.channel = ch;  // where it was just seen
  s_evDown = 0;
  s_evUp = false;
  s_leaving = false;
  s_cur = k;
  esp_wifi_set_config(WIFI_IF_STA, &c);
  if (esp_wifi_connect() != ESP_OK) s_evDown = 1;
}
static void on_event(void *, esp_event_base_t base, int32_t id, void *data) {
  if (base == IP_EVENT) {
    if (id == IP_EVENT_STA_GOT_IP) {
      auto *e = (ip_event_got_ip_t *)data;
      snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&e->ip_info.ip));
      s_joined = true;
      s_reason = 0;
      s_evUp = true;
      wifi_ap_record_t a;
      if (esp_wifi_sta_get_ap_info(&a) == ESP_OK) {
        ev("network %d joined: ch %d, %d dBm", s_cur + 1, a.primary, a.rssi);
      }
    }
    return;
  }
  switch (id) {
    case WIFI_EVENT_STA_DISCONNECTED: {
      auto *d = (wifi_event_sta_disconnected_t *)data;
      if (s_leaving) { s_joined = s_net = false; break; }  // we left it ourselves
      if (s_joined || d->reason != s_reason) ev("network %d %s (reason %d, %d dBm)", s_cur + 1, s_joined ? "lost" : "not joined", d->reason, d->rssi);
      s_reason = d->reason;
      s_joined = s_net = false;
      s_ip[0] = 0;
      s_evDown = d->reason ? d->reason : 1;
      break;
    }
    case WIFI_EVENT_AP_START: s_clients = 0; break;
    case WIFI_EVENT_AP_STACONNECTED:
      s_clients = s_clients + 1;
      s_apIn = NOW();
      ev("a device joined (%d now)", (int)s_clients);
      break;
    case WIFI_EVENT_AP_STADISCONNECTED: {
      auto *d = (wifi_event_ap_stadisconnected_t *)data;
      if (s_clients > 0) s_clients = s_clients - 1;
      ev("a device left (reason %d) after %d s, %d now", d->reason, (int)((NOW() - s_apIn) / 1000), (int)s_clients);
      break;
    }
    case WIFI_EVENT_SCAN_DONE: {
      if (s_look) {
        wifi_ap_record_t a[4];
        uint16_t n = 4;
        s_look = false;
        const bool ok = esp_wifi_scan_get_ap_records(&n, a) == ESP_OK && n > 0;  // the strongest comes first
        s_evScan = ok ? a[0].primary : 0;
        s_scanning = false;
        break;
      }
      uint16_t n = 20;
      s_apsN = esp_wifi_scan_get_ap_records(&n, s_aps) == ESP_OK ? n : 0;
      s_scanning = false;
      break;
    }
    default: break;
  }
}
// 0, 1, 2 = channel 1, 6 or 11 has the least around it
static int s_load[3] = {-1, -1, -1};
static int quietest(const wifi_ap_record_t *l, int n, int sum[3]) {
  int best = 0;
  sum[0] = sum[1] = sum[2] = 0;
  for (int k = 0; k < 3; k++) {
    const int c = 1 + 5 * k;
    for (int i = 0; i < n; i++) {
      const int d = l[i].primary > c ? l[i].primary - c : c - l[i].primary;
      if (d < 4 && l[i].rssi > -90) sum[k] += (l[i].rssi + 90) * (4 - d);
    }
    if (sum[k] < sum[best]) best = k;
  }
  for (int k = 0; k < 3; k++) s_load[k] = sum[k];
  return best;
}
static volatile int s_wantCh = 0;  // look for the quietest channel: 1 asked for, 2 the search runs
static void wifi_begin() {
  s_apIf = esp_netif_create_default_wifi_ap();
  s_staIf = esp_netif_create_default_wifi_sta();
  wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&ic));
  esp_wifi_set_storage(WIFI_STORAGE_RAM);
  esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, nullptr);
  esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, nullptr);
  wifi_country_t jp = {};
  memcpy(jp.cc, "JP", 3);
  jp.schan = 1;
  jp.nchan = 13;
  jp.policy = WIFI_COUNTRY_POLICY_MANUAL;
  esp_wifi_set_country(&jp);
  esp_wifi_set_mode(WIFI_MODE_APSTA);
  // our own address and the name server the devices get
  esp_netif_dhcps_stop(s_apIf);
  esp_netif_ip_info_t ip = {};
  ip.ip.addr = ip.gw.addr = esp_ip4addr_aton(HOST);
  ip.netmask.addr = esp_ip4addr_aton("255.255.255.0");
  esp_netif_set_ip_info(s_apIf, &ip);
  uint8_t offer = 1;
  esp_netif_dhcps_option(s_apIf, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &offer, sizeof(offer));
  esp_netif_dns_info_t d = {};
  d.ip.type = ESP_IPADDR_TYPE_V4;
  d.ip.u_addr.ip4.addr = esp_ip4addr_aton("8.8.8.8");
  esp_netif_set_dns_info(s_apIf, ESP_NETIF_DNS_MAIN, &d);
  esp_netif_dhcps_start(s_apIf);
  ESP_ERROR_CHECK(esp_wifi_start());
  load();
  if (!s_nets[0].ch) {  // free to choose our channel: the quietest of 1, 6, 11
    wifi_scan_config_t sc = {};
    sc.scan_time.active.min = 60;
    sc.scan_time.active.max = 100;
    if (esp_wifi_scan_start(&sc, true) == ESP_OK) {
      vTaskDelay(150);  // on_event() has fetched the list
      const wifi_ap_record_t *l = s_aps;
      const int n = s_apsN;
      int sum[3];
      const int best = quietest(l, n, sum);
      s_ch = (uint8_t)(1 + 5 * best);
      ev("channel %d chosen (load of 1, 6, 11: %d, %d, %d)", s_ch, sum[0], sum[1], sum[2]);
    }
  }
  wifi_config_t a = {};
  strncpy((char *)a.ap.ssid, s_ap, sizeof(a.ap.ssid));
  a.ap.ssid_len = strlen(s_ap);
  strncpy((char *)a.ap.password, s_apPass, sizeof(a.ap.password));
  a.ap.channel = s_ch;
  a.ap.authmode = WIFI_AUTH_WPA2_PSK;
  a.ap.pairwise_cipher = WIFI_CIPHER_TYPE_CCMP;
  a.ap.max_connection = 6;
  a.ap.beacon_interval = 100;
  esp_wifi_set_config(WIFI_IF_AP, &a);
  // 20 MHz on both: that is what the iPhone's hotspot and iPads use on 2.4 GHz
  esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20);
  esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT20);
  esp_wifi_set_ps(WIFI_PS_NONE);
  for (int i = 0; i < s_nn; i++) s_lk.ch[i] = s_nets[i].ch;
  s_lk.reset(s_nn, -1, NOW());
}
// Is the internet there? A small question to a name server every 10 s. It also
// keeps the hotspot from going to sleep for want of anybody using it. The question
// goes out on the given interface, whichever one the devices are using.
static int question(esp_netif_t *over) {  // ms until the answer, -1 = none
  static const uint8_t Q[] = {0x12, 0x34, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 5, 'a', 'p', 'p', 'l', 'e', 3, 'c', 'o', 'm', 0, 0, 1, 0, 1};
  int s = socket(AF_INET, SOCK_DGRAM, 0);
  if (s < 0) return -1;
  struct ifreq f = {};
  int res = -1;
  if (esp_netif_get_netif_impl_name(over, f.ifr_name) == ESP_OK && setsockopt(s, SOL_SOCKET, SO_BINDTODEVICE, &f, sizeof(f)) == 0) {
    struct timeval tv = {3, 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    struct sockaddr_in to = {};
    to.sin_family = AF_INET;
    to.sin_port = htons(53);
    to.sin_addr.s_addr = esp_ip4addr_aton("8.8.8.8");
    uint8_t b[256];
    const int64_t t = esp_timer_get_time();
    sendto(s, Q, sizeof(Q), 0, (struct sockaddr *)&to, sizeof(to));
    const int n = recv(s, b, sizeof(b), 0);
    if (n > 12 && b[0] == 0x12 && b[1] == 0x34) res = (int)((esp_timer_get_time() - t) / 1000);
  }
  close(s);
  return res;
}
static void net_task(void *) {
  int miss = 0, btMiss = 0;
  int64_t at = 0, btAt = 0;
  for (;;) {
    vTaskDelay(200);
    if (!s_joined) { miss = 0; at = 0; }
    else if (NOW() >= at) {
      const int ms = question(s_staIf);
      if (ms >= 0) {
        miss = 0;
        s_rtt = ms;
        if (!s_net && s_joined) { s_net = true; ev("internet: there (%d ms)", ms); }
      } else if (++miss >= 3 && s_net) {
        s_net = false;
        ev("internet: no answer");
      }
      at = NOW() + (s_net && !miss ? 10000 : 1500);
    }
    esp_netif_t *bt = s_viaBt ? alt_netif() : nullptr;  // asked only while it is used: otherwise it rests
    if (!bt) { btMiss = 0; btAt = 0; s_btNet = false; }
    else if (NOW() >= btAt) {
      const int ms = question(bt);
      if (ms >= 0) {
        btMiss = 0;
        if (!s_btNet && s_viaBt) { s_btNet = true; ev("internet over %s: there (%d ms)", alt_usb() ? "the USB cable" : VIA_LOG, ms); }
      } else if (++btMiss >= 3 && s_btNet) {
        s_btNet = false;
        ev("internet over %s: no answer", alt_usb() ? "the USB cable" : VIA_LOG);
      }
      btAt = NOW() + (s_btNet && !btMiss ? 10000 : 2000);
    }
  }
}

// ---------------- web page (only for devices on the stick's own network) ----------------
static bool from_ap(httpd_req_t *r) {
  struct sockaddr_in a = {};
  socklen_t l = sizeof(a);
  if (getsockname(httpd_req_to_sockfd(r), (struct sockaddr *)&a, &l) == 0 && a.sin_addr.s_addr == esp_ip4addr_aton(HOST)) return true;
  httpd_resp_send_err(r, HTTPD_403_FORBIDDEN, "no");
  return false;
}
static std::string esc(const char *s) {  // for JSON; the page puts it in as text, never as HTML
  std::string o;
  for (; *s; s++) {
    const unsigned char c = *s;
    if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
    else if (c < 32) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
    else o += (char)c;
  }
  return o;
}
static const char PAGE[] = R"H(<!doctype html><html lang=ja><meta charset=utf-8><meta name=viewport content="width=device-width,initial-scale=1"><title>)H" ITSELF R"H( 中継器</title>
<style>body{font-family:system-ui,sans-serif;background:#0b0f17;color:#e6f2f0;max-width:640px;margin:20px auto;padding:0 16px;line-height:1.7}h1{color:#f5b53a;font-size:1.4rem}h2{font-size:1.1rem;color:#9fd4df;margin-top:28px}
button,input{font-size:1rem;padding:12px;border-radius:10px;border:1px solid #3a5565;background:#111826;color:#e6f2f0;box-sizing:border-box}input{width:100%;margin:6px 0}button.go{border-color:#f5b53a;color:#f5b53a}
.n{display:block;width:100%;text-align:left;margin:6px 0}.n.on{border-color:#5fd38a}pre{white-space:pre-wrap;font-size:12px;background:#111826;padding:10px;border-radius:8px}a{color:#9fd4df}small{color:#8aa}</style>
<h1>)H" ITSELF R"H( 中継器</h1><p id=st>...</p><p id=dg></p>)H" DG_HELP R"H(
<h2>ネットの元（上から優先、3 つまで）</h2><div id=ns></div><p><small>上のものが使えないときは自動で下へ、直ったら上へ戻ります。2 番目に Tab5 の「ネットの中継」を入れると、iPhone の Wi-Fi が切れても Tab5 の Bluetooth テザリングで続きます。</small></p><h2>1. 追加する</h2><p><small>iPhone は「設定 → インターネット共有」を開いたままにして、「互換性を優先」をオンにしてください。</small></p>
<button onclick=scan()>さがす</button><div id=l></div>
<input id=s placeholder="ネットワーク名" autocapitalize=off autocorrect=off><input id=p type=password placeholder="そのパスワード" autocapitalize=off autocorrect=off autocomplete=off>
<label><input type=checkbox style="width:auto" onchange="$('p').type=this.checked?'text':'password'"> パスワードを見る</label><br><button class=go onclick=save()>追加する</button> <span id=m></span>
<h2>空いているチャンネル</h2><p><small>まわりの Wi-Fi を調べて、1・6・11 のうち一番空いているものに変えます。Wi-Fi のネットの元につながっている間は、その Wi-Fi と同じチャンネルになります。つないでいる機器は数秒切れます。</small></p><button class=go id=chb onclick=chf()>探して変える</button> <span id=cho></span>
<h2>2. 速度テスト</h2><button class=go id=go onclick=test()>はじめる</button><p>)H" ITSELF R"H( → この機器：<b id=b>-</b></p><p>インターネット → この機器：<b id=c>-</b></p>
<h2>記録</h2><button onclick=log()>見る</button><pre id=g></pre>
<h2>プログラムの更新</h2><button class=go id=nb onclick=net()>ネットから更新</button> <span id=nu></span><p><small>ファイルから更新（パソコン向け）</small></p><input type=file id=f><button onclick=up()>更新する</button> <span id=u></span>
<script>
const $=i=>document.getElementById(i),nap=t=>new Promise(r=>setTimeout(r,t)),mb=x=>x?(x/1000).toFixed(1)+' Mbps':'測れませんでした';
async function st(){try{const j=await(await fetch('/st')).json();$('st').textContent=(j.bt?(j.bt==2?(j.us?'USB テザリング':')H" VIA R"H(')+' でインターネットに出られます':(j.us?'USB テザリング':')H" VIA R"H(')+' につながりました。インターネットを確かめています'):j.joined?(j.net?'インターネットに出られます':'つながりました。インターネットを確かめています'):(j.set?'ネットの元をさがしています':'ネットの元がまだありません'))+(j.joined?'（ch '+j.ch+'、'+j.rssi+' dBm）':'')+'　つないだ機器 '+j.n+' 台　版 '+j.ver;if(j.dg)$('dg').textContent=(j.us?'USB テザリング':')H" VIA R"H(')+'：'+j.dg+(j.pw?'　電源：'+j.pw:'')}catch(e){}}
let nsT='';async function ns(op,i){try{const o=op?{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({op,i})}:{};const t=await(await fetch('/nets',o)).text();if(t==nsT)return;nsT=t;const j=JSON.parse(t),d=$('ns');d.textContent=j.l.length?'':'まだありません';
j.l.forEach((s,i)=>{const p=document.createElement('p');p.append((i+1)+'. '+s+(i==j.cur?'　← いまこれ':'')+'　');const b=(t,f)=>{const x=document.createElement('button');x.textContent=t;x.onclick=f;p.append(x,' ')};if(i!=j.cur)b('これにする',()=>ns('go',i));if(i)b('上へ',()=>ns('up',i));b('消す',()=>{if(confirm(s+' を消しますか？'))ns('del',i)});d.append(p)})}catch(e){}}
async function scan(){$('l').textContent='さがしています…';try{await fetch('/scan?go=1')}catch(e){}for(let i=0;i<12;i++){await nap(1500);try{const j=await(await fetch('/scan')).json();if(j.busy)continue;$('l').textContent=j.l.length?'':'見つかりませんでした';
for(const a of j.l){const b=document.createElement('button');b.className='n';b.textContent=a.s+'　'+a.r+' dBm';b.onclick=()=>{$('s').value=a.s;document.querySelectorAll('.n').forEach(x=>x.classList.remove('on'));b.classList.add('on');$('p').focus()};$('l').appendChild(b)}return}catch(e){}}$('l').textContent='見つかりませんでした。もう一度お試しください'}
async function save(){if(!$('s').value){$('m').textContent='ネットワークをえらんでください';return}if($('p').value&&$('p').value.length<8){$('m').textContent='パスワードは 8 文字以上です';return}$('m').textContent='保存しています…';try{const r=await fetch('/save',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({s:$('s').value,p:$('p').value})});if(r.ok)$('p').value='';$('m').textContent=r.ok?'追加しました。一度 Wi-Fi が切れることがあります':{full:'3 つまでです。どれか消してください',locked:'パスワードを入れてください'}[await r.text()]||'保存できませんでした';ns()}catch(e){$('m').textContent='つなぎなおしています'}}
async function dl(u,n,ms){const ac=new AbortController();let got=0,base=0,t0=0;const s=performance.now();const stop=setTimeout(()=>ac.abort(),ms);
const one=async()=>{try{while(performance.now()-s<ms){const r=await fetch(u+'?x='+Math.random(),{signal:ac.signal,cache:'no-store'});if(!r.ok)return;const d=r.body.getReader();for(;;){const v=await d.read();if(v.done)break;got+=v.value.length;const t=performance.now();if(!t0&&t-s>1500){t0=t;base=got}}}}catch(e){}};
await Promise.all(Array.from({length:n},one));clearTimeout(stop);const e=performance.now();return t0&&e>t0?(got-base)*8/(e-t0):0}
async function test(){$('go').disabled=true;$('b').textContent='測定中…';$('c').textContent='-';const b=await dl('/data',1,8000);$('b').textContent=mb(b);await nap(1000);$('c').textContent='測定中…';const c=await dl('https://raw.githubusercontent.com/xcygnus764/Bluetti-Tab5/main/ota/beta/bluetti-tab5.bin',3,10000);$('c').textContent=mb(c);try{await fetch('/st?b='+Math.round(b)+'&c='+Math.round(c))}catch(e){}$('go').disabled=false}
const chs=j=>'いま '+j.ch+(j.l[0]<0?'':'（混み具合  1：'+j.l[0]+'  6：'+j.l[1]+'  11：'+j.l[2]+'、小さいほど空き）');
async function chf(){$('chb').disabled=true;$('cho').textContent='調べています…';let s='つながるまで待って、もう一度押してください';try{let j=await(await fetch('/ch',{method:'POST',headers:{'Content-Type':'application/json'},body:'{}'})).json();if(j.tied)s='いまは Wi-Fi のネットの元と同じチャンネル（'+j.ch+'）です';else for(let i=0;i<15;i++){await nap(2000);try{j=await(await fetch('/ch')).json();if(!j.busy){s=chs(j);break}}catch(e){}}}catch(e){}$('cho').textContent=s;$('chb').disabled=false}
async function log(){try{$('g').textContent=await(await fetch('/log')).text()}catch(e){}}
async function net(){$('nb').disabled=true;$('nu').textContent='確かめています…';try{await fetch('/net',{method:'POST',headers:{'Content-Type':'application/json'},body:'{}'})}catch(e){}
for(let i=0;i<200;i++){await nap(1000);try{const j=await(await fetch('/net')).json();if(j.st==1){$('nu').textContent='ダウンロード中 '+j.pct+'%';continue}$('nu').textContent=j.st==2?'もう最新です':j.st==3?'できました。再起動します。1 分ほどで Wi-Fi が戻ります':'更新できませんでした：'+j.why;break}catch(e){}}$('nb').disabled=false}
async function up(){const f=$('f').files[0];if(!f)return;$('u').textContent='送っています…';try{const r=await fetch('/update',{method:'POST',headers:{'Content-Type':'application/octet-stream'},body:f});$('u').textContent=r.ok?'できました。再起動します':'書き込めませんでした：'+await r.text()}catch(e){$('u').textContent='途中で切れました'}}
st();ns();setInterval(()=>{st();ns()},3000)</script>)H";
static esp_err_t h_root(httpd_req_t *r) {
  if (!from_ap(r)) return ESP_OK;
  httpd_resp_set_type(r, "text/html; charset=utf-8");
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  return httpd_resp_send(r, PAGE, sizeof(PAGE) - 1);
}
static esp_err_t json(httpd_req_t *r, const std::string &s) {
  httpd_resp_set_type(r, "application/json");
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  return httpd_resp_send(r, s.data(), s.size());
}
static esp_err_t h_st(httpd_req_t *r) {
  if (!from_ap(r)) return ESP_OK;
  char q[48] = "", v[12];
  httpd_req_get_url_query_str(r, q, sizeof(q));
  if (httpd_query_key_value(q, "b", v, sizeof(v)) == ESP_OK) {
    const int b = atoi(v), c = httpd_query_key_value(q, "c", v, sizeof(v)) == ESP_OK ? atoi(v) : 0;
    ev("speed: us to device %d.%d, internet to device %d.%d Mbps (waits %u, drops %u, RAM %u, low %u)", b / 1000, b / 100 % 10, c / 1000, c / 100 % 10,
       (unsigned)s_waits, (unsigned)s_drops, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    wifi_sta_list_t l = {};
    uint8_t ch = 0;
    wifi_second_chan_t c2;
    esp_wifi_ap_get_sta_list(&l);
    esp_wifi_get_channel(&ch, &c2);
    ev("ch %d, device heard at %d dBm, CPU up to %d/%d %%, USB answers up to %u/s, empty %u/s", ch, l.num ? l.sta[0].rssi : 0, (int)s_cpu0, (int)s_cpu1, (unsigned)s_usbAll, (unsigned)s_usbNone);
    s_cpu0 = s_cpu1 = 0;
    s_usbAll = s_usbNone = 0;
    ev("way out: %s, looks for Wi-Fi so far %u", s_viaBt ? alt_usb() ? "USB cable" : VIA_LOG : "Wi-Fi", (unsigned)s_looks);
  }
  wifi_ap_record_t a = {};
  if (s_joined) esp_wifi_sta_get_ap_info(&a);
  char dg[260] = "";
  char w[64];
  alt_words(w, sizeof(w));
  snprintf(dg, sizeof(dg), ",\"us\":%d,\"bt\":%d,\"dg\":\"%s\",\"pw\":\"%s\"", alt_usb() ? 1 : 0, s_viaBt ? s_btNet ? 2 : 1 : 0, w, power_words());
  char b[480];
  snprintf(b, sizeof(b), "{\"joined\":%d,\"net\":%d,\"set\":%d,\"ch\":%d,\"rssi\":%d,\"n\":%d,\"ver\":\"%s\"%s}", s_joined, s_net, s_nn > 0 ? 1 : 0, a.primary, a.rssi, (int)s_clients, FW_VER, dg);
  return json(r, b);
}
static volatile bool s_wantScan = false;
static esp_err_t h_scan(httpd_req_t *r) {
  if (!from_ap(r)) return ESP_OK;
  char q[16] = "";
  httpd_req_get_url_query_str(r, q, sizeof(q));
  if (strstr(q, "go=1")) { s_wantScan = true; return json(r, "{\"busy\":1,\"l\":[]}"); }
  if (s_scanning || s_wantScan) return json(r, "{\"busy\":1,\"l\":[]}");
  std::string o = "{\"busy\":0,\"l\":[";
  bool first = true;
  for (int i = 0; i < s_apsN; i++) {
    const char *n = (const char *)s_aps[i].ssid;
    if (!n[0] || !strcmp(n, s_ap)) continue;
    bool dup = false;
    for (int k = 0; k < i; k++) dup |= !strcmp((const char *)s_aps[k].ssid, n);
    if (dup) continue;
    if (!first) o += ',';
    first = false;
    o += "{\"s\":\"" + esc(n) + "\",\"r\":" + std::to_string(s_aps[i].rssi) + "}";
  }
  return json(r, o + "]}");
}
// {"s":"...","p":"..."} as JSON.stringify writes it
static bool jstr(const char *b, const char *key, char *out, size_t n) {
  char k[8];
  snprintf(k, sizeof(k), "\"%s\":\"", key);
  const char *p = strstr(b, k);
  if (!p) return false;
  p += strlen(k);
  size_t o = 0;
  while (*p && *p != '"') {
    unsigned c = (unsigned char)*p++;
    if (c == '\\') {
      c = (unsigned char)*p;
      if (!c) return false;
      p++;
      if (c == 'u') return false;  // control characters: not in a Wi-Fi name
      if (c != '"' && c != '\\' && c != '/') return false;
    }
    if (o + 1 >= n) return false;
    out[o++] = (char)c;
  }
  out[o] = 0;
  return *p == '"';
}
static volatile bool s_newUp = false;
static volatile int s_goNet = -1;
static esp_err_t h_save(httpd_req_t *r) {
  if (!from_ap(r)) return ESP_OK;
  char ct[40] = "", b[512];
  // a foreign web page cannot send this type without asking first, and is not allowed to
  if (httpd_req_get_hdr_value_str(r, "Content-Type", ct, sizeof(ct)) != ESP_OK || strncmp(ct, "application/json", 16)) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "type");
  int n = 0;
  while (n < (int)r->content_len && n < (int)sizeof(b) - 1) {
    const int k = httpd_req_recv(r, b + n, sizeof(b) - 1 - n);
    if (k <= 0) return ESP_FAIL;
    n += k;
  }
  b[n] = 0;
  char s[33], p[65];
  // the password comes second: looked for behind the name, so a name cannot pose as one
  if (!jstr(b, "s", s, sizeof(s)) || !s[0]) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "name");
  const char *t = nullptr;
  for (const char *x = b; (x = strstr(x, "\",\"p\":\"")); x++) t = x;
  if (!t || !jstr(t, "p", p, sizeof(p)) || (p[0] && strlen(p) < 8)) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "password");
  if (!strcmp(s, s_ap)) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "own");
  int k = 0;
  while (k < s_nn && strcmp(s_nets[k].s, s)) k++;
  if (!p[0] && k < s_nn) strcpy(p, s_nets[k].p);  // "add" pressed again with the password box empty: it stays as it was
  if (!p[0]) for (int i = 0; i < s_apsN; i++) if (!strcmp((const char *)s_aps[i].ssid, s) && s_aps[i].authmode != WIFI_AUTH_OPEN) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "locked");
  if (k >= Links::MAXN) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "full");
  Net x = {};
  strcpy(x.s, s);
  strcpy(x.p, p);
  for (int i = 0; i < s_apsN && !x.ch; i++) if (!strcmp((const char *)s_aps[i].ssid, s)) x.ch = s_aps[i].primary;
  portENTER_CRITICAL(&s_netMux);
  s_nets[k] = x;
  if (k == s_nn) s_nn = s_nn + 1;
  portEXIT_CRITICAL(&s_netMux);
  save_nets();
  ev("network %d saved", k + 1);
  httpd_resp_sendstr(r, "ok");
  s_newUp = true;
  return ESP_OK;
}
// GET: the saved networks. POST {"op":"del|up|go","i":0}
static esp_err_t h_nets(httpd_req_t *r) {
  if (!from_ap(r)) return ESP_OK;
  if (r->method == HTTP_POST) {
    char ct[40] = "", b[64];
    if (httpd_req_get_hdr_value_str(r, "Content-Type", ct, sizeof(ct)) != ESP_OK || strncmp(ct, "application/json", 16)) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "type");
    const int n = httpd_req_recv(r, b, sizeof(b) - 1);
    if (n <= 0) return ESP_FAIL;
    b[n] = 0;
    char op[6];
    const char *q = strstr(b, "\"i\":");
    const int i = q ? atoi(q + 4) : -1;
    if (!jstr(b, "op", op, sizeof(op)) || i < 0 || i >= s_nn) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "what");
    if (!strcmp(op, "go")) s_goNet = i;
    else {
      portENTER_CRITICAL(&s_netMux);
      if (!strcmp(op, "up") && i > 0) { Net t = s_nets[i]; s_nets[i] = s_nets[i - 1]; s_nets[i - 1] = t; }
      else if (!strcmp(op, "del")) {
        for (int k = i; k + 1 < Links::MAXN; k++) s_nets[k] = s_nets[k + 1];
        memset(&s_nets[Links::MAXN - 1], 0, sizeof(Net));
        s_nn = s_nn - 1;
      }
      portEXIT_CRITICAL(&s_netMux);
      save_nets();
      ev("the list of networks was changed (%d)", (int)s_nn);
      s_newUp = true;
    }
  }
  std::string o = "{\"cur\":" + std::to_string(s_joined ? (int)s_cur : -1) + ",\"l\":[";
  for (int i = 0; i < s_nn; i++) o += (i ? ",\"" : "\"") + esc(s_nets[i].s) + "\"";
  return json(r, o + "]}");
}
static esp_err_t h_data(httpd_req_t *r) {  // as fast as it goes, 9 s at most
  if (!from_ap(r)) return ESP_OK;
  static char *buf = nullptr;
  const int N = 8192;
  if (!buf) {
    buf = (char *)heap_caps_malloc(N, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!buf) return ESP_FAIL;
    for (int i = 0; i < N; i++) buf[i] = (char)(i * 31 + (i >> 5));
  }
  httpd_resp_set_type(r, "application/octet-stream");
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  const int64_t t0 = NOW();
  esp_err_t e = ESP_OK;
  while (e == ESP_OK && NOW() - t0 < 9000) e = httpd_resp_send_chunk(r, buf, N);
  if (e == ESP_OK) httpd_resp_send_chunk(r, nullptr, 0);
  return e;
}
static esp_err_t h_log(httpd_req_t *r) {
  if (!from_ap(r)) return ESP_OK;
  std::string o = std::string(PROG " ") + FW_VER;
  char b[200];
  snprintf(b, sizeof(b), "\nstart reason %d, free %u (lowest %u), PSRAM %u, waits %u, drops %u, closed %u, answer %d ms\n", (int)esp_reset_reason(), (unsigned)esp_get_free_internal_heap_size(),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)s_waits, (unsigned)s_drops, (unsigned)s_resets, (int)s_rtt);
  o += b;
  snprintf(b, sizeof(b), "battery %d mV (%s), USB %d mV, Grove" POWER_IN " %d mV\n\n", (int)s_mvBat, s_chg == 1 ? "charging" : s_chg == 0 ? "not charging" : "?", (int)s_mvUsb, (int)s_mvExt);
  o += b;
  const unsigned n = s_logN, from = n > 80 ? n - 80 : 0;
  for (unsigned i = from; i < n; i++) {
    char l[112];
    portENTER_CRITICAL(&s_logMux);
    memcpy(l, s_log[i % 80], sizeof(l));
    portEXIT_CRITICAL(&s_logMux);
    o += l;
    o += '\n';
  }
  httpd_resp_set_type(r, "text/plain; charset=utf-8");
  return httpd_resp_send(r, o.data(), o.size());
}
static volatile int64_t s_rebootAt = 0;
static esp_err_t h_update(httpd_req_t *r) {
  if (!from_ap(r)) return ESP_OK;
  char ct[40] = "";
  if (httpd_req_get_hdr_value_str(r, "Content-Type", ct, sizeof(ct)) != ESP_OK || strncmp(ct, "application/octet-stream", 24)) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "type");
  const esp_partition_t *p = esp_ota_get_next_update_partition(nullptr);
  esp_ota_handle_t h = 0;
  const char *why = nullptr;
  if (!p || r->content_len < 100000 || r->content_len > p->size) why = "size";
  else if (esp_ota_begin(p, OTA_WITH_SEQUENTIAL_WRITES, &h) != ESP_OK) why = "begin";
  static char b[2048];
  int left = r->content_len, slow = 0;
  while (!why && left > 0) {
    const int k = httpd_req_recv(r, b, left < (int)sizeof(b) ? left : (int)sizeof(b));
    if (k == HTTPD_SOCK_ERR_TIMEOUT && ++slow < 5) continue;
    if (k <= 0) { esp_ota_abort(h); return ESP_FAIL; }
    if (esp_ota_write(h, b, k) != ESP_OK) why = "write";
    left -= k;
  }
  esp_app_desc_t d;
  if (!why && esp_ota_end(h) != ESP_OK) why = "not a program for this stick";
  else if (!why && (esp_ota_get_partition_description(p, &d) != ESP_OK || strcmp(d.project_name, PROG))) why = "another program";
  if (!why && esp_ota_set_boot_partition(p) != ESP_OK) why = "boot";
  if (why) { ev("update: %s", why); return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, why); }
  httpd_resp_sendstr(r, "ok");
  s_rebootAt = NOW() + 1500;
  return ESP_OK;
}
// From GitHub, over the hotspot: app.txt = "<version> <size> <md5>" of stick-relay.bin
#define OTA_BASE "https://raw.githubusercontent.com/xcygnus764/Bluetti-Tab5/main/ota/" OTA_DIR "/"
static volatile int s_upSt = 0, s_upPct = 0;  // 0 idle, 1 busy, 2 up to date, 3 written, 4 failed
static char s_upWhy[64] = "";
static esp_http_client_handle_t gh_open(const char *leaf) {
  char u[160];
  snprintf(u, sizeof(u), OTA_BASE "%s?cb=%u", leaf, (unsigned)NOW());
  esp_http_client_config_t c = {};
  c.url = u;
  c.crt_bundle_attach = esp_crt_bundle_attach;
  c.timeout_ms = 15000;
  esp_http_client_handle_t h = esp_http_client_init(&c);
  if (h && esp_http_client_open(h, 0) == ESP_OK) {
    esp_http_client_fetch_headers(h);
    if (esp_http_client_get_status_code(h) == 200) return h;
  }
  if (h) esp_http_client_cleanup(h);
  return nullptr;
}
static const char *net_update() {  // nullptr = written
  char l[96] = "", ver[24] = "", md[33] = "";
  int size = 0;
  esp_http_client_handle_t h = gh_open("app.txt");
  if (!h) return "GitHub につながりません";
  int n = esp_http_client_read_response(h, l, sizeof(l) - 1);
  esp_http_client_cleanup(h);
  if (n < 0) n = 0;
  l[n] = 0;
  const esp_partition_t *p = esp_ota_get_next_update_partition(nullptr);
  if (!p || sscanf(l, "%23s %d %32[0-9a-f]", ver, &size, md) != 3 || strlen(md) != 32 || size < 100000 || size > (int)p->size) return "版のファイルが読めません";
  if (!strcmp(ver, FW_VER)) { s_upSt = 2; return nullptr; }
  h = gh_open(PROG ".bin");
  if (!h) return "ダウンロードできません";
  esp_ota_handle_t o = 0;
  char *b = (char *)malloc(4096);
  const char *why = !b || esp_ota_begin(p, OTA_WITH_SEQUENTIAL_WRITES, &o) != ESP_OK ? "書き込みを始められません" : nullptr;
  const bool begun = !why;
  mbedtls_md5_context m;
  mbedtls_md5_init(&m);
  mbedtls_md5_starts(&m);
  int got = 0;
  while (!why && got < size) {
    const int k = esp_http_client_read(h, b, 4096);
    if (k <= 0) { why = "途中で切れました"; break; }
    mbedtls_md5_update(&m, (uint8_t *)b, k);
    if (esp_ota_write(o, b, k) != ESP_OK) why = "書き込めません";
    got += k;
    s_upPct = (int)((int64_t)got * 100 / size);
  }
  uint8_t d[16];
  char x[33];
  mbedtls_md5_finish(&m, d);
  mbedtls_md5_free(&m);
  for (int i = 0; i < 16; i++) snprintf(x + 2 * i, 3, "%02x", d[i]);
  free(b);
  esp_http_client_cleanup(h);
  if (!why && (got != size || strcmp(x, md))) why = "中身が合いません";
  if (why) { if (begun) esp_ota_abort(o); return why; }
  esp_app_desc_t a;
  if (esp_ota_end(o) != ESP_OK || esp_ota_get_partition_description(p, &a) != ESP_OK || strcmp(a.project_name, PROG)) return "この機器用ではありません";
  if (esp_ota_set_boot_partition(p) != ESP_OK) return "切り替えられません";
  s_upSt = 3;
  return nullptr;
}
static esp_err_t h_net(httpd_req_t *r) {  // POST: start, GET: how it goes
  if (!from_ap(r)) return ESP_OK;
  if (r->method == HTTP_POST) {
    char ct[40] = "";
    if (httpd_req_get_hdr_value_str(r, "Content-Type", ct, sizeof(ct)) != ESP_OK || strncmp(ct, "application/json", 16)) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "type");
    if (s_upSt != 1 && s_upSt != 3) {
      s_upPct = 0;
      s_upWhy[0] = 0;
      s_upSt = 1;
      if (xTaskCreatePinnedToCore([](void *) {
            const char *w = net_update();
            if (w) { snprintf(s_upWhy, sizeof(s_upWhy), "%s", w); s_upSt = 4; ev("update from the net failed"); }
            else if (s_upSt == 3) { ev("update written"); s_rebootAt = NOW() + 4000; }
            vTaskDelete(nullptr);
          }, "netup", 8192, nullptr, 3, nullptr, 1) != pdPASS) { s_upSt = 4; snprintf(s_upWhy, sizeof(s_upWhy), "メモリが足りません"); }
    }
  }
  char b[120];
  snprintf(b, sizeof(b), "{\"st\":%d,\"pct\":%d,\"why\":\"%s\"}", (int)s_upSt, (int)s_upPct, s_upWhy);
  return json(r, b);
}
static esp_err_t h_ch(httpd_req_t *r) {  // POST: look for the quietest channel and go there; GET: where we are
  if (!from_ap(r)) return ESP_OK;
  uint8_t ch = 0;
  wifi_second_chan_t c2;
  esp_wifi_get_channel(&ch, &c2);
  if (r->method == HTTP_POST) {
    char ct[40] = "";
    if (httpd_req_get_hdr_value_str(r, "Content-Type", ct, sizeof(ct)) != ESP_OK || strncmp(ct, "application/json", 16)) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "type");
    if (!s_joined && !s_wantCh) s_wantCh = 1;
  }
  char b[120];
  snprintf(b, sizeof(b), "{\"ch\":%d,\"tied\":%d,\"busy\":%d,\"l\":[%d,%d,%d]}", ch, s_joined ? 1 : 0, s_wantCh ? 1 : 0, s_load[0], s_load[1], s_load[2]);
  return json(r, b);
}
static void web_begin() {
  httpd_config_t c = HTTPD_DEFAULT_CONFIG();
  c.stack_size = 8192;
  c.max_uri_handlers = 18;
  c.lru_purge_enable = true;
  c.recv_wait_timeout = 8;
  httpd_handle_t h = nullptr;
  if (httpd_start(&h, &c) != ESP_OK) { ev("web page did not start"); return; }
  auto on = [&](const char *u, httpd_method_t m, esp_err_t (*f)(httpd_req_t *)) {
    httpd_uri_t x = {};
    x.uri = u; x.method = m; x.handler = f;
    httpd_register_uri_handler(h, &x);
  };
  on("/", HTTP_GET, h_root);
  on("/st", HTTP_GET, h_st);
  on("/scan", HTTP_GET, h_scan);
  on("/save", HTTP_POST, h_save);
  on("/nets", HTTP_GET, h_nets);
  on("/nets", HTTP_POST, h_nets);
  on("/data", HTTP_GET, h_data);
  on("/log", HTTP_GET, h_log);
  on("/update", HTTP_POST, h_update);
  on("/net", HTTP_POST, h_net);
  on("/net", HTTP_GET, h_net);
  on("/ch", HTTP_POST, h_ch);
  on("/ch", HTTP_GET, h_ch);
}

// ---------------- screen ----------------
static M5Canvas s_cv(&M5.Display);
static int s_page = 0;  // 0 state, 1 join (QR), 2 address (QR)
static float s_mbD = 0, s_mbU = 0, s_mbMax = 0;
#include "screen.h"
static uint32_t up_bt() {
  return alt_up();
}
static void draw() {
  View v = {};
  v.page = s_page;
  v.set = s_nn > 0;
  v.cur = s_joined ? s_cur + 1 : 0;
  v.joined = s_joined;
  v.net = s_net;
  v.clients = s_clients;
  v.d = s_mbD; v.u = s_mbU; v.max = s_mbMax;
  v.bat = s_bat;
  wifi_ap_record_t a;
  if (s_joined && esp_wifi_sta_get_ap_info(&a) == ESP_OK) { v.ch = a.primary; v.rssi = a.rssi; }
  v.ap = s_ap; v.pass = s_apPass; v.host = HOST;
  v.badPass = !s_joined && (s_reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT || s_reason == WIFI_REASON_HANDSHAKE_TIMEOUT || s_reason == WIFI_REASON_AUTH_FAIL || s_reason == WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY);
  char w[64];
  alt_words(w, sizeof(w));
  v.dongle = w;
  v.bt = s_viaBt ? s_btNet ? 2 : 1 : 0;
#ifdef CONFIG_RELAY_CORES3
  dongle_info_t dg;
  dongle_info(&dg);
  v.dongleOk = dg.net || (dongle_usb() && dongle_netif());
  v.usb = dongle_usb();
  v.charging = s_chg == 1;
  if (s_page == 3) paint_bt(s_cv, dg, w); else paint_big(s_cv, v);
#else
  v.dongleOk = usbnet_netif() != nullptr;
  paint(s_cv, v);
#endif
  s_cv.pushSprite(0, 0);
}

extern "C" void app_main(void) {
  s_old = (OldConn *)heap_caps_calloc(1, sizeof(OldConn), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  s_log = (char (*)[112])heap_caps_calloc_prefer(80, 112, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_8BIT);
  esp_err_t e = nvs_flash_init();
  if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) { nvs_flash_erase(); nvs_flash_init(); }
  auto cfg = M5.config();
  cfg.internal_spk = false;
  cfg.internal_mic = false;
  cfg.internal_imu = false;
  // The Grove port takes 5 V instead of giving it: the stick can hang on the Tab5's
  // Grove port for its power. With the output on, two 5 V would be tied together.
  cfg.output_power = false;
  M5.begin(cfg);
#ifdef CONFIG_RELAY_CORES3
  M5.Power.setUsbOutput(false);  // may still be on from before a restart
  // The battery is charged from the DC socket or the Grove port: gently (the Base DIN's
  // has 500 mAh) and to 4.1 V, as it may hang on a car's 12 V day and night.
  M5.Power.setChargeCurrent(200);
  M5.Power.setChargeVoltage(4100);
  M5.Power.setBatteryCharge(true);
#endif
#ifdef CONFIG_RELAY_CORES3
  if (M5.Display.width() < M5.Display.height()) M5.Display.setRotation(M5.Display.getRotation() ^ 1);  // this panel lies by itself
#else
  M5.Display.setRotation(1);
#endif
  M5.Display.setBrightness(110);
  s_cv.setColorDepth(16);
  s_cv.setPsram(true);
  if (!s_cv.createSprite(M5.Display.width(), M5.Display.height())) { s_cv.setPsram(false); s_cv.createSprite(M5.Display.width(), M5.Display.height()); }
  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  wifi_begin();
  web_begin();
  xTaskCreatePinnedToCore(net_task, "net", 4096, nullptr, 3, nullptr, 1);
#ifdef CONFIG_RELAY_CORES3
  dongle_begin([](const char *t) { ev("%s", t); });
#else
  usbnet_begin([](const char *t) { ev("%s", t); });
#endif
#ifndef CONFIG_RELAY_CORES3  // there the dongle's line on the first page counts
  if (!s_nn) s_page = 1;
#endif
  ev("started, version %s, reason %d", FW_VER, (int)esp_reset_reason());

  int64_t sec = NOW(), touched = NOW();
  uint32_t d0 = s_down, u0 = s_upB;
  bool dim = false, dark = false, okd = false, redraw = true;
  for (;;) {
    vTaskDelay(20);
    const int64_t t = NOW();
    M5.update();
#ifdef CONFIG_RELAY_CORES3
    // A tap: next page. The last line of the first page leads to the Bluetooth page,
    // which has buttons. Held: screen off, a tap brings it back.
    dongle_info_t dg;
    dongle_info(&dg);
    static bool asked = false;
    if (dg.ask && !asked) { s_page = 3; dark = false; touched = t; redraw = true; }  // the number is to be compared
    asked = dg.ask;
    const auto tp = M5.Touch.getDetail();
    if (tp.wasPressed()) touched = t;
    if (tp.wasClicked()) {
      const int hit = s_page == 3 ? bt_hit(dg, tp.x, tp.y) : BT_NEXT;
      if (dark) dark = false;
      else if (s_page == 0 && tp.y >= 196) s_page = 3;
      else if (hit == BT_NEXT) s_page = (s_page + 1) % 4;
      else if (hit == BT_LOOK) dongle_look();
      else if (hit == BT_PAIR) dongle_pair(true);
      else if (hit == BT_STOP) dongle_pair(false);
      else if (hit == BT_YES || hit == BT_NO) dongle_answer(hit == BT_YES);
      else if (hit >= BT_PHONE) dongle_pick(hit - BT_PHONE);
      redraw = true;
    }
    if (tp.wasHold()) { dark = true; redraw = true; }
#else
    // A: next page. B: screen off / on. B held 5 s: forget all networks.
    const bool any = M5.BtnA.wasPressed() || M5.BtnB.wasPressed();
    if (any) touched = t;
    if (M5.BtnA.wasClicked()) {
      if (dark) dark = false; else s_page = (s_page + 1) % 3;
      redraw = true;
    }
    if (M5.BtnB.wasClicked()) { dark = !dark; redraw = true; }
    if (M5.BtnB.pressedFor(5000) && s_nn) {
      portENTER_CRITICAL(&s_netMux);
      memset(s_nets, 0, sizeof(s_nets));
      s_nn = 0;
      portEXIT_CRITICAL(&s_netMux);
      save_nets();
      ev("all networks were forgotten");
      s_newUp = true;
      s_page = 1;
      dark = false;
      redraw = true;
    }
#endif
    const bool nd = t - touched > 60000;
    static int lit = -1;
    dim = nd;
    const int want = dark ? 0 : dim ? 30 : 110;
    if (want != lit) { lit = want; M5.Display.setBrightness(want); }

    // the devices' connections are gone with the old way out
    auto fresh = [&]() {
      if (s_apIf) { esp_netif_napt_disable(s_apIf); esp_netif_napt_enable(s_apIf); }
      if (s_old) s_old->clear();
      s_oldAt = t;
    };
    // ---- Wi-Fi, or the other way (Bluetooth, USB cable) when the Wi-Fi has no internet ----
    {
      static int64_t badAt = 0;
      esp_netif_t *bt = alt_netif();
      const bool wifi = s_joined && s_net;
      if (wifi || !bt) badAt = 0; else if (!badAt) badAt = t;
      const bool want = badAt && (s_viaBt || t - badAt > 4000);  // not for the moment a change of Wi-Fi takes
      if (want != s_viaBt) {
        esp_netif_t *n = want ? bt : s_staIf;
        esp_netif_set_default_netif(n);
        esp_netif_dns_info_t d = {};
        d.ip.type = ESP_IPADDR_TYPE_V4;
        d.ip.u_addr.ip4.addr = esp_ip4addr_aton("8.8.8.8");
        esp_netif_set_dns_info(n, ESP_NETIF_DNS_MAIN, &d);  // for the update from the net
        s_viaBt = want;
        fresh();
        ev("the net now comes over %s", want ? alt_usb() ? "the USB cable" : VIA_LOG : "Wi-Fi");
        redraw = true;
      }
#ifdef CONFIG_RELAY_CORES3
      dongle_rest(!s_viaBt && wifi);
#endif
      s_lk.calm = s_viaBt && s_clients > 0;
    }

    // ---- which network ----
    auto act = [&](Links::Act a) {
      if (a.d == Links::SCAN) look(a.k, a.ch);
      else if (a.d == Links::JOIN) join(a.k, a.ch);
      else if (a.d == Links::LEAVE_JOIN) {
        ev("network %d instead of %d", a.k + 1, s_cur + 1);
        s_leaving = true;
        esp_wifi_disconnect();
        for (int i = 0; i < 25 && s_joined; i++) vTaskDelay(20);
        vTaskDelay(50);
        join(a.k, a.ch);
      } else if (a.d == Links::GIVE_UP) { s_leaving = true; esp_wifi_disconnect(); }
    };
    if (s_newUp && !s_look) {
      s_newUp = false;
      // still on one that is in the list (with the same password)? Then it stays
      wifi_config_t c = {};
      esp_wifi_get_config(WIFI_IF_STA, &c);
      int keep = -1;
      for (int i = 0; i < s_nn; i++) {
        s_lk.ch[i] = s_nets[i].ch;
        if (s_joined && !strncmp((char *)c.sta.ssid, s_nets[i].s, 32) && !strncmp((char *)c.sta.password, s_nets[i].p, 64)) keep = i;
      }
      if (keep < 0) { s_leaving = true; esp_wifi_disconnect(); }
      s_cur = keep;
      s_reason = 0;
      s_evUp = false;
      s_evDown = 0;
      s_evScan = -1;
      s_lk.reset(s_nn, keep, t);
      redraw = true;
    }
    if (s_evScan >= 0) { const int c = s_evScan; s_evScan = -1; act(s_lk.scanned(t, c > 0, c)); }
    if (s_evUp) {
      s_evUp = false;
      s_lk.joined(t);
      s_lk.after_join(t);
      if (!s_viaBt) fresh();
      wifi_ap_record_t a;
      if (s_cur >= 0 && s_cur < s_nn && esp_wifi_sta_get_ap_info(&a) == ESP_OK && s_nets[s_cur].ch != a.primary) { s_nets[s_cur].ch = a.primary; save_nets(); }
      redraw = true;
    }
    if (s_evDown) { s_evDown = 0; s_lk.down(t); redraw = true; }
    if (s_goNet >= 0 && !s_look) { const int k = s_goNet; s_goNet = -1; if (!s_joined || k != s_cur) act(s_lk.go(t, k)); }
    // ---- the quietest channel: by hand, and once when the net begins to come over USB or
    // Bluetooth while nothing binds us to the Wi-Fi's channel ----
    static bool viaWas = false;
    if (s_viaBt && !viaWas && !s_wantCh) s_wantCh = 1;
    viaWas = s_viaBt;
    if (s_wantCh && s_joined) s_wantCh = 0;
    if (s_wantCh == 1 && !s_scanning && !s_wantScan && s_lk.st != Links::JOINING) { s_wantCh = 2; s_wantScan = true; }
    else if (s_wantCh == 2 && !s_scanning && !s_wantScan) {
      int sum[3];
      const int c = 1 + 5 * quietest(s_aps, s_apsN, sum);
      uint8_t ch = 0;
      wifi_second_chan_t c2;
      esp_wifi_get_channel(&ch, &c2);
      const int now = ch == 1 || ch == 6 || ch == 11 ? sum[(ch - 1) / 5] : 100000;
      wifi_config_t g;
      const bool go = c != ch && sum[(c - 1) / 5] < now && s_apsN > 0;
      if (go && esp_wifi_get_config(WIFI_IF_AP, &g) == ESP_OK) {
        g.ap.channel = (uint8_t)c;
        esp_wifi_set_config(WIFI_IF_AP, &g);
      }
      ev("channel %d %s (load of 1, 6, 11: %d, %d, %d)", go ? c : ch, go ? "chosen" : "stays", sum[0], sum[1], sum[2]);
      s_wantCh = 0;
    }
    if (s_wantScan && !s_scanning && s_lk.st != Links::JOINING) {
      s_apsN = 0;
      wifi_scan_config_t sc = {};
      sc.scan_time.active.min = 60;
      sc.scan_time.active.max = 100;
      s_scanning = true;
      s_wantScan = false;
      if (esp_wifi_scan_start(&sc, false) != ESP_OK) s_scanning = false;
    }
    // While the net comes the other way and is used, a look for the Wi-Fi only once a minute:
    // each takes the radio away from the devices.
    static int64_t lookAt = 0;
    const bool leaveIt = s_lk.calm && s_lk.st == Links::IDLE && t - lookAt < (s_mbD + s_mbU > 0.2f ? 60000 : 8000);
    if (!s_scanning && !s_wantScan && !leaveIt) {
      const Links::Act a = s_lk.step(t, s_net, s_clients, s_mbD + s_mbU < 0.3f);
      if (a.d == Links::SCAN) lookAt = t;
      act(a);
    }
    if (s_rebootAt && t >= s_rebootAt) {
#ifdef CONFIG_RELAY_CORES3
      dongle_bye();
#endif
      esp_restart();
    }

    if (t - sec >= 1000) {
      const float ms = (float)(t - sec);
      const uint32_t d = s_down, u = s_upB + up_bt();
      s_mbD = (d - d0) * 8 / ms / 1000;
      s_mbU = (u - u0) * 8 / ms / 1000;
      if (s_mbD > s_mbMax) s_mbMax = s_mbD;
      d0 = d; u0 = u; sec = t;
      ap_ready();
      sta_ready();
      load_tick();
      static int pw = 0;
      if (pw++ % 5 == 0) {
        s_mvBat = M5.Power.getBatteryVoltage();
        s_mvUsb = M5.Power.getVBUSVoltage();
#ifdef CONFIG_RELAY_CORES3
        s_mvExt = dongle_bus_out() ? 0 : (int)(M5.Power.Axp2101.getTSVoltage() * 1000);  // the 5 V line of DC socket and Grove, unless we feed it
#else
        s_mvExt = (int)M5.Power.getExtVoltage(m5::ext_PA);
#endif
        s_bat = M5.Power.getBatteryLevel();
        const auto c = M5.Power.isCharging();
        s_chg = c == m5::Power_Class::is_charging ? 1 : c == m5::Power_Class::is_discharging ? 0 : -1;
#ifndef CONFIG_RELAY_CORES3  // there dongle.cpp switches it
        if (M5.Power.getExtOutput()) { M5.Power.setExtOutput(false); ev("Grove 5 V was on - switched off"); }
#endif
        static int last = -2;
        const int src = (s_mvUsb > 4000 ? 1 : 0) + (s_mvExt > EXT_MIN ? 2 : 0) + (s_chg == 1 ? 4 : 0);
        if (src != last) { last = src; ev("power: USB %d mV, Grove%s %d mV, battery %d mV, %s", (int)s_mvUsb, POWER_IN, (int)s_mvExt, (int)s_mvBat, s_chg == 1 ? "charging" : "not charging"); }
      }
      if (!okd && t > 30000) { okd = true; esp_ota_mark_app_valid_cancel_rollback(); }
      redraw = true;
    }
    if (redraw && !dark) { redraw = false; draw(); }
  }
}
