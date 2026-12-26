#include "esp_attr.h"
#include <stdarg.h>
#include "bluetti_web.h"  // ui_event: the Wi-Fi history goes to EVENTS.TXT
#include "esp_heap_caps.h"
extern "C" {
#include "esp_hosted_os_abstraction.h"
}
#include "ch_pick.h"
#include "oldconn.h"
#include "esp_netif.h"
#include "esp_netif_net_stack.h"
#include "lwip/netif.h"
#include "bluetti_wifi.h"
#include "esp_random.h"
#include "bluetti_dongle.h"
#include "bluetti_ota.h"
#include "bluetti_ble.h"  // bluetti_ble_is_quiet

#include <cstdio>
#include <cstring>

#include <sys/time.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "esp_timer.h"
#include "nvs.h"

// defined in main.cpp — hand the synced UTC epoch to the UI thread to set RTC
extern "C" void ui_set_clock_epoch(long epoch);

static const char *TAG = "bluetti_wifi";

static bool s_avail = false;
static volatile bw_state_t s_state = BW_OFF;
static char s_ssid[33] = "";
static char s_ip[16] = "0.0.0.0";
static int s_retry = 0;
static volatile bool s_switching = false;  // do_connect is changing networks: ignore its own disconnect

// Two saved networks: 0 = master ("ssid"/"pass", the original keys), 1 = slave
// ("ssid2"/"pass2"). Mode ("mode"): 0 master only (default), 1 slave only,
// 2 master first, 3 slave first. With a "first" mode the other network is used
// after 3 failed tries, and while on it a scan every 3 minutes moves back to
// the preferred one as soon as it is in range.
static char s_cs[2][33] = {"", ""}, s_cp[2][65] = {"", ""};
static int s_mode = 0;
static volatile bool s_share = false, s_shareUp = false, s_shareBusy = false;
static void share_load();
static bool s_big = false;  // started with the bigger Wi-Fi buffers
static void share_apply();
static void share_ch_tick();
static void share_napt_tick();
static volatile int s_shCh = 6, s_staCh = 0;  // channel of the shared network / of the joined one
static esp_netif_dns_info_t s_dns[2] = {};
static esp_netif_t *s_staIf = nullptr;
static int s_cur = 0;  // the slot being used / tried now
static int64_t s_lastPrefScan = 0;
static int s_curRssi = 0;           // of the joined network when that scan began
static volatile bool s_prefScan = false;  // a background scan for the preferred network
static void do_connect(const char *ssid, const char *pass);
// The hotspot helper (bluetti_tether.cpp) drives the Wi-Fi while it looks for
// the home network and the iPhone's hotspot: the usual retries rest meanwhile.
static volatile bool s_hold = false, s_holdJoin = false;
static volatile int s_look = 0;  // -1 looking, 0 not there, 1 there
static volatile bool s_lookScan = false;
static char s_lookSsid[33] = "";
static volatile int s_lookRssi = 0;
static int s_hs = -1;  // the saved network that is an iPhone hotspot (learned from its address range)
// A small network of the Tab5's own, only as a signal: the iPhone joins it by
// itself and its Shortcut ("when I join ...") switches the hotspot on.
static esp_netif_t *s_apNetif = nullptr;
static volatile bool s_apOn = false;
static volatile int s_apSta = 0;
static int64_t s_apIn = 0;  // when the last device joined
static uint8_t s_slotCh[2] = {0, 0};  // the channel each saved network was last joined on
// Looking for a network while something hangs on this radio (joined, or devices on
// our shared net): a look at all channels takes a second and more, and the shared
// net's devices dropped out at it: the drops fell on the 30 s beat of the
// look for the home network, whose channel was not known (nonchan 2026-12-24).
// So with devices joined it is one channel at a time, always: the known one, or
// 1, 6, 11 and the others in turns.
#include "look_ch.h"
static volatile int64_t s_seenAt[2] = {0, 0};  // when any search last heard that saved network
static uint8_t look_channel(int k) {
  static uint8_t n[2] = {0, 0};
  static int64_t allAt = 0;
  if (k < 0 || k > 1) return 0;
  const bool fresh = s_slotCh[k] && s_seenAt[k] && esp_timer_get_time() - s_seenAt[k] < 40000000LL;  // just heard: there again
  if (s_shareUp && s_apSta > 0) return fresh ? s_slotCh[k] : look_turn(n[k]++, s_slotCh[k]);
  if (!s_slotCh[k] || !bluetti_wifi_real()) return 0;
  const int64_t now = esp_timer_get_time();
  if (!allAt) allAt = now;
  if (now - allAt > 150000000LL) { allAt = now; return 0; }  // a router moves
  return s_slotCh[k];
}
// While the hotspot helper works, the network that is not the hotspot is the
// preferred one whatever WI-FI CHOICE says, and only the helper moves between
// the two. Otherwise both did: with the hotspot set as "first" the Tab5 went
// home and was pulled straight back to the hotspot, again and again.
static volatile int s_autoPref = -1;
static volatile bool s_nearHome = false;
static int pref_slot() { return s_autoPref >= 0 ? s_autoPref : (s_mode == 1 || s_mode == 3) ? 1 : 0; }
static bool fixed_mode() { return s_mode == 0 || s_mode == 1; }
static void connect_slot(int k) {
  if (!s_cs[k][0]) k = 1 - k;  // the wanted one isn't saved: use the other
  if (!s_cs[k][0]) return;
  s_cur = k;
  do_connect(s_cs[k], s_cp[k]);
}

EXT_RAM_BSS_ATTR static wifi_ap_record_t s_aps[20];
static volatile int s_ap_n = 0;
static volatile bool s_scanning = false;
static volatile int64_t s_scanAt = 0;  // since when

// Reconnect driver: keep retrying forever with escalating backoff so that a
// long Wi-Fi outage (router reboot, hotspot off for hours) recovers on its own.
// Credentials live in NVS and are never dropped — the old code just gave up
// after 5 immediate retries and never tried again.
static esp_timer_handle_t s_reco_timer = nullptr;
static wifi_config_t s_pendCfg;           // a new network the Wi-Fi didn't take yet
static volatile bool s_pend = false;
static void reco_cb(void *) {
  if (s_pend) {
    esp_wifi_disconnect();
    if (esp_wifi_set_config(WIFI_IF_STA, &s_pendCfg) == ESP_OK) s_pend = false;
  }
  if (s_state == BW_CONNECTING || s_state == BW_FAILED) esp_wifi_connect();
}
static void schedule_reconnect(int ms) {
  if (!s_reco_timer) {
    esp_timer_create_args_t a = {};
    a.callback = reco_cb;
    a.name = "wifi_reco";
    if (esp_timer_create(&a, &s_reco_timer) != ESP_OK) {
      esp_wifi_connect();  // fall back to an immediate attempt
      return;
    }
  }
  esp_timer_stop(s_reco_timer);
  esp_timer_start_once(s_reco_timer, (uint64_t)ms * 1000);
}


// Wi-Fi history for EVENTS.TXT. Failed tries repeat every 30 s while a network
// is away, so a run of them is logged at its start and then every 20th.
static int s_evFails = 0;
static void wev(const char *fmt, ...) {
  char b[96];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof(b), fmt, ap);
  va_end(ap);
  ui_event(-1, b, "");
}
// which saved network, not its name: logs are shared, an SSID can be personal
static const char *wname(const char *ssid) {
  if (s_cs[0][0] && strcmp(ssid, s_cs[0]) == 0) return pref_slot() == 0 ? "network 1 (preferred)" : "network 1";
  if (s_cs[1][0] && strcmp(ssid, s_cs[1]) == 0) return pref_slot() == 1 ? "network 2 (preferred)" : "network 2";
  return "a network";
}
static const char *wreason(int r) {
  switch (r) {
    case WIFI_REASON_AUTH_EXPIRE: return "auth expired";
    case WIFI_REASON_AUTH_FAIL: return "auth failed";
    case WIFI_REASON_ASSOC_FAIL: return "assoc failed";
    case WIFI_REASON_HANDSHAKE_TIMEOUT: return "wrong password?";
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT: return "wrong password?";
    case WIFI_REASON_NO_AP_FOUND: return "not found";
    case WIFI_REASON_BEACON_TIMEOUT: return "signal lost";
    case WIFI_REASON_ASSOC_LEAVE: return "left";
    case WIFI_REASON_CONNECTION_FAIL: return "connection failed";
    default: return "other";
  }
}
static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
  if (base == WIFI_EVENT) {
    if (id == WIFI_EVENT_STA_DISCONNECTED) {
      bool had = strcmp(s_ip, "0.0.0.0") != 0 && s_ip[0];
      snprintf(s_ip, sizeof(s_ip), "0.0.0.0");
      {
        wifi_event_sta_disconnected_t *d = (wifi_event_sta_disconnected_t *)data;
        int r = d ? d->reason : 0;
        if (had) { wev("wifi: lost %s (%s %d, rssi %d)", wname(s_ssid), wreason(r), r, d ? d->rssi : 0); s_evFails = 0; }
        else if (!s_switching && (s_evFails++ < 3 || s_evFails % 20 == 0))
          wev("wifi: %s not joined (%s %d) try %d", wname(s_ssid), wreason(r), r, s_evFails);
      }
      if (s_switching) return;  // do_connect connects again itself
      if (s_hold) {  // the hotspot helper decides what comes next
        if (s_holdJoin) schedule_reconnect(3000);
        return;
      }
      if ((s_mode >= 4 || bluetti_dongle_way() || bluetti_dongle_wakes()) && s_autoPref >= 0 && s_state == BW_CONNECTED) {  // lost: the helper looks what is there
        s_state = BW_IDLE;
        return;
      }
      if (s_state == BW_CONNECTING || s_state == BW_CONNECTED) {
        s_state = BW_CONNECTING;
        // Escalating backoff, then retry indefinitely (never give up).
        int delay_ms = (s_retry < 5) ? 1000 : (s_retry < 10) ? 5000 : 30000;
        // near home and let go by the hotspot: not straight back to it, the
        // helper looks for home first (it takes over within a second)
        if (s_nearHome && s_autoPref >= 0 && s_cur != s_autoPref && delay_ms < 8000) delay_ms = 8000;
        if (s_retry < 1000000) s_retry++;
        // priority modes: after 3 failed tries, try the other saved network
        if (s_autoPref < 0 && !fixed_mode() && s_retry >= 3 && s_cs[1 - s_cur][0]) {
          int k = 1 - s_cur;
          ESP_LOGI(TAG, "no luck with %s, trying %s", s_cs[s_cur], s_cs[k]);
          wev("wifi: no luck with %s, trying %s", wname(s_cs[s_cur]), wname(s_cs[k]));
          s_cur = k;
          wifi_config_t cfg;
          memset(&cfg, 0, sizeof(cfg));
          snprintf((char *)cfg.sta.ssid, sizeof(cfg.sta.ssid), "%s", s_cs[k]);
          snprintf((char *)cfg.sta.password, sizeof(cfg.sta.password), "%s", s_cp[k]);
          cfg.sta.threshold.authmode = s_cp[k][0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
          snprintf(s_ssid, sizeof(s_ssid), "%s", s_cs[k]);
          s_retry = 0;
          esp_wifi_set_config(WIFI_IF_STA, &cfg);
          delay_ms = 1000;
        }
        schedule_reconnect(delay_ms);
      }
    } else if (id == WIFI_EVENT_AP_STOP) {
      s_apSta = 0;
    } else if (id == WIFI_EVENT_AP_STACONNECTED) {
      s_apSta = s_apSta + 1;
      s_apIn = esp_timer_get_time();
    } else if (id == WIFI_EVENT_AP_STADISCONNECTED) {
      if (s_apSta > 0) s_apSta = s_apSta - 1;
      // why it left: seen going and coming back 2 s later, in the middle of downloads too (nonchan 2026-12-24)
      const int r = data ? ((wifi_event_ap_stadisconnected_t *)data)->reason : 0;
      if (s_shareUp) wev("wifi: sharing: a device left (%s %d) after %d s", wreason(r), r, s_apIn ? (int)((esp_timer_get_time() - s_apIn) / 1000000) : 0);
    } else if (id == WIFI_EVENT_SCAN_DONE) {
      uint16_t n = 20;
      if (esp_wifi_scan_get_ap_records(&n, s_aps) == ESP_OK)
        s_ap_n = n;
      else
        s_ap_n = 0;
      s_scanning = false;
      for (int i = 0; i < s_ap_n; i++)
        for (int k = 0; k < 2; k++)
          if (s_cs[k][0] && strcmp((char *)s_aps[i].ssid, s_cs[k]) == 0) {
            s_seenAt[k] = esp_timer_get_time();
            s_slotCh[k] = s_aps[i].primary;  // where it is now
          }
      if (s_lookScan) {
        s_lookScan = false;
        int f = 0;
        for (int i = 0; i < s_ap_n; i++)
          if (strcmp((char *)s_aps[i].ssid, s_lookSsid) == 0) {
            f = 1;
            s_lookRssi = s_aps[i].rssi;
          }
        s_look = f;
      }
      // on the other network and the preferred one is in range: move back
      if (s_prefScan) {
        s_prefScan = false;
        int k = pref_slot();
        if (!fixed_mode() && s_cur == k && s_cs[1 - k][0] && s_state == BW_CONNECTED)
          // On the preferred network, but it is weak and the other one is right here: in the car beside
          // the house the Tab5 clung to the one at home (masapp 2026-12-26).
          for (int i = 0; i < s_ap_n; i++)
            if (strcmp((char *)s_aps[i].ssid, s_cs[1 - k]) == 0) {
              if (s_aps[i].rssi < -65 || s_aps[i].rssi < s_curRssi + 15) break;
              wev("wifi: %s is weak (%d dBm), %s is strong (%d dBm) - switching", wname(s_cs[k]), s_curRssi, wname(s_cs[1 - k]), s_aps[i].rssi);
              connect_slot(1 - k);
              break;
            }
        if (!fixed_mode() && s_cur != k && s_cs[k][0] && s_state == BW_CONNECTED)
          for (int i = 0; i < s_ap_n; i++)
            if (strcmp((char *)s_aps[i].ssid, s_cs[k]) == 0) {
              // Only heard is not enough: from the car the one at home came in at -80 and was joined
              // again and again instead of the strong one beside it (masapp 2026-12-26).
              // Nor is -70 while the one in use has -37 (masapp, same day). A phone's hotspot is left early.
              const int r = s_aps[i].rssi;
              if (r < s_curRssi + 5 && (r < -70 || (s_cur != s_hs && r < -60 && r < s_curRssi - 10))) break;
              ESP_LOGI(TAG, "%s is back in range: switching", s_cs[k]);
              wev("wifi: %s is back in range - switching", wname(s_cs[k]));
              connect_slot(k);
              break;
            }
      }
    }
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
    snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&e->ip_info.ip));
    for (int i = 0; i < 2; i++)  // kept: setting an address on the Bluetooth net clears them for all (esp_netif)
      if (esp_netif_get_dns_info(e->esp_netif, i ? ESP_NETIF_DNS_BACKUP : ESP_NETIF_DNS_MAIN, &s_dns[i]) != ESP_OK) s_dns[i] = {};
    if (!s_dns[0].ip.u_addr.ip4.addr) {
      s_dns[0].ip.type = ESP_IPADDR_TYPE_V4;
      s_dns[0].ip.u_addr.ip4.addr = e->ip_info.gw.addr;
    }
    s_staIf = e->esp_netif;
    s_state = BW_CONNECTED;
    s_retry = 0;
    s_hold = false;
    s_holdJoin = false;
    // An iPhone's Personal Hotspot always hands out 172.20.10.x: remember which
    // saved network that is.
    if (strncmp(s_ip, "172.20.10.", 10) == 0 && s_hs != s_cur) {
      s_hs = s_cur;
      nvs_handle_t h;
      if (nvs_open("wifi", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "hs", s_hs);
        nvs_commit(h);
        nvs_close(h);
      }
      wev("wifi: %s is an iPhone hotspot (remembered)", wname(s_ssid));
    }
    ESP_LOGI(TAG, "connected, ip=%s", s_ip);
    {
      wifi_ap_record_t ap;
      int rssi = esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0;
      s_staCh = rssi ? ap.primary : 0;
      if (s_staCh && s_slotCh[s_cur] != s_staCh) {
        s_slotCh[s_cur] = (uint8_t)s_staCh;
        nvs_handle_t h;
        if (nvs_open("wifi", NVS_READWRITE, &h) == ESP_OK) {
          nvs_set_i32(h, s_cur ? "ch1" : "ch0", s_staCh);
          nvs_commit(h);
          nvs_close(h);
        }
      }
      wev("wifi: joined %s ip %s rssi %d ch %d", wname(s_ssid), s_ip, rssi, (int)s_staCh);
      s_evFails = 0;
    }
    // start SNTP once we have an IP so the clock auto-syncs over Wi-Fi
    static bool s_sntp = false;
    if (!s_sntp) {
      esp_sntp_config_t c = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
      c.sync_cb = [](struct timeval *tv) { ui_set_clock_epoch((long)tv->tv_sec); };
      if (esp_netif_sntp_init(&c) == ESP_OK) s_sntp = true;
    }
  }
}

static const char *const KS[2] = {"ssid", "ssid2"}, *const KP[2] = {"pass", "pass2"};
static void load_all(void) {
  nvs_handle_t h;
  if (nvs_open("wifi", NVS_READONLY, &h) != ESP_OK) return;
  for (int k = 0; k < 2; k++) {
    size_t a = sizeof(s_cs[k]), b = sizeof(s_cp[k]);
    if (nvs_get_str(h, KS[k], s_cs[k], &a) != ESP_OK) s_cs[k][0] = 0;
    if (nvs_get_str(h, KP[k], s_cp[k], &b) != ESP_OK) s_cp[k][0] = 0;
  }
  int32_t m = 0;
  if (nvs_get_i32(h, "mode", &m) == ESP_OK && m >= 0 && m <= 5) s_mode = m == 4 ? 5 : m;  // 4 (hotspot mode) is gone: 5 does the same, and more with a dongle
  if (nvs_get_i32(h, "hs", &m) == ESP_OK && (m == 0 || m == 1) && s_cs[m][0]) s_hs = m;
  for (int k = 0; k < 2; k++) if (nvs_get_i32(h, k ? "ch1" : "ch0", &m) == ESP_OK && m >= 1 && m <= 13) s_slotCh[k] = (uint8_t)m;
  nvs_close(h);
}

static void forget_hs(int k) {  // that slot holds another network now
  if (s_hs != k) return;
  s_hs = -1;
  nvs_handle_t h;
  if (nvs_open("wifi", NVS_READWRITE, &h) == ESP_OK) {
    nvs_erase_key(h, "hs");
    nvs_commit(h);
    nvs_close(h);
  }
}
static void save_slot(int k, const char *ssid, const char *pass) {
  if (strcmp(s_cs[k], ssid) != 0) { forget_hs(k); s_slotCh[k] = 0; }
  snprintf(s_cs[k], sizeof(s_cs[k]), "%s", ssid);
  snprintf(s_cp[k], sizeof(s_cp[k]), "%s", pass);
  nvs_handle_t h;
  if (nvs_open("wifi", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_str(h, KS[k], ssid);
  nvs_set_str(h, KP[k], pass);
  nvs_commit(h);
  nvs_close(h);
}

static void do_connect(const char *ssid, const char *pass) {
  wifi_config_t cfg;
  memset(&cfg, 0, sizeof(cfg));
  snprintf((char *)cfg.sta.ssid, sizeof(cfg.sta.ssid), "%s", ssid);
  snprintf((char *)cfg.sta.password, sizeof(cfg.sta.password), "%s", pass);
  cfg.sta.threshold.authmode = pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
  if (s_cur >= 0 && s_cur < 2 && !strcmp(ssid, s_cs[s_cur])) cfg.sta.channel = s_slotCh[s_cur];  // begins there, goes on over the others
  snprintf(s_ssid, sizeof(s_ssid), "%s", ssid);
  s_retry = 0;
  s_evFails = 0;
  wev("wifi: connecting to %s", wname(ssid));
  if (s_reco_timer) esp_timer_stop(s_reco_timer);  // cancel any pending retry
  s_state = BW_CONNECTING;
  // A new network / password while connected or still trying the old one: the
  // Wi-Fi refuses a new setting until it has let go of the old connection
  // (it only took effect after a restart). Let go first, then set and connect.
  s_pend = false;
  s_switching = true;
  esp_wifi_disconnect();
  esp_err_t err = ESP_FAIL;
  for (int i = 0; i < 10; i++) {
    vTaskDelay(pdMS_TO_TICKS(200));
    err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    if (err == ESP_OK) break;
    esp_wifi_disconnect();
  }
  s_switching = false;
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "new network not taken: %s - retrying", esp_err_to_name(err));
    wev("wifi: %s not taken yet (%s) - retrying", wname(ssid), esp_err_to_name(err));
    s_pendCfg = cfg;
    s_pend = true;
    schedule_reconnect(5000);  // reco_cb sets it and connects
    return;
  }
  s_retry = 0;
  esp_wifi_connect();
}
// How wide the Wi-Fi sends. 20 MHz as on the StickS3 relay: our dongle keeps off only
// the 20 MHz of the channel. It did not cure the many repeats by itself (nonchan
// 2026-12-24: 58 to 113 % with either width, also with the dongle quiet).
static bool s_ht40 = false, s_ap6 = true;
static void width(wifi_interface_t f) {
  const esp_err_t e = esp_wifi_set_bandwidth(f, s_ht40 ? WIFI_BW_HT40 : WIFI_BW_HT20);
  if (e != ESP_OK) wev("wifi: %d MHz on the %s side refused (%s)", s_ht40 ? 40 : 20, f == WIFI_IF_AP ? "sharing" : "net", esp_err_to_name(e));
}
// Our own net as Wi-Fi 6 too: unless told, the C6 offers b/g/n only (nonchan 2026-12-24:
// the iPad joined with 11n, 80 % of the air used at 20 Mbps). Older devices join as before.
static void ap_kind() {
  const uint8_t bgn = WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N;
  const bool six = s_ap6 && !s_ht40;  // Wi-Fi 6 of the C6 is 20 MHz wide only
  esp_err_t e = esp_wifi_set_protocol(WIFI_IF_AP, six ? bgn | WIFI_PROTOCOL_11AX : bgn);
  if (e != ESP_OK && six) {
    wev("wifi: sharing: Wi-Fi 6 refused (%s), Wi-Fi 4 as before", esp_err_to_name(e));
    esp_wifi_set_protocol(WIFI_IF_AP, bgn);
    return;
  }
  uint8_t now = 0;
  esp_wifi_get_protocol(WIFI_IF_AP, &now);
  wev("wifi: sharing as Wi-Fi %d", now & WIFI_PROTOCOL_11AX ? 6 : 4);
}
int bluetti_wifi_width(void) {
  nvs_handle_t h;
  int32_t v = 0;
  if (nvs_open("share", NVS_READONLY, &h) == ESP_OK) { nvs_get_i32(h, "ht40", &v); nvs_close(h); }
  return v == 1 || v == 2 ? (int)v : 0;
}

static void *(*s_plainMalloc)(size_t) = nullptr;
void bluetti_wifi_begin(void) {
  esp_err_t e = esp_event_loop_create_default();
  if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
    ESP_LOGW(TAG, "event loop: %d", e);
  }
  if (esp_netif_init() != ESP_OK) {
    ESP_LOGW(TAG, "netif init failed");
    return;
  }
  esp_netif_create_default_wifi_sta();
  // Received packets wait in PSRAM. In the internal RAM (malloc's choice below 16 KB) a
  // fast download left 1 KB of it for everything else.
  if (!s_plainMalloc) {
    s_plainMalloc = g_h.funcs->_h_malloc;
    g_h.funcs->_h_malloc = [](size_t n) -> void * {
      if (n >= 600 && n <= 1700)
        if (void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)) return p;
      return s_plainMalloc(n);
    };
  }
  // Sharing the net switched on: more packets per go and more room for them on
  // the C6 (it had ~136 KB free). Only then: the others keep what is proven.
  {
    nvs_handle_t h;
    int32_t v = 0;
    if (nvs_open("share", NVS_READONLY, &h) == ESP_OK) {
      nvs_get_i32(h, "on", &v);
      nvs_close(h);
    }
    s_big = v == 1;
  }
  wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
  if (s_big) {
    ic.static_rx_buf_num = 16;
    ic.dynamic_rx_buf_num = 48;
    ic.static_tx_buf_num = 24;
    ic.rx_ba_win = 16;
    // With the radio to itself it had 32 send, 64 receive and a window of 32: no faster
    // (18.9 Mbps once, against 19.7 on average), but 4 to 15 KB of its RAM left instead of 55
    // (nonchan 2026-12-25).
  }
  e = esp_wifi_init(&ic);
  if (e != ESP_OK && s_big) {  // no room: the normal sizes
    wev("wifi: the big buffers were refused (%s), normal ones", esp_err_to_name(e));
    s_big = false;
    esp_wifi_deinit();
    wifi_init_config_t nc = WIFI_INIT_CONFIG_DEFAULT();
    e = esp_wifi_init(&nc);
  } else if (s_big) wev("wifi: big buffers for sharing (window %d, %d receive)", (int)ic.rx_ba_win, (int)ic.dynamic_rx_buf_num);
  if (e != ESP_OK) {
    ESP_LOGW(TAG, "esp_wifi_init: %d (co-processor may be BLE-only)", e);
    return;
  }
  esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, nullptr, nullptr);
  esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, nullptr, nullptr);
  esp_wifi_set_mode(WIFI_MODE_STA);
  e = esp_wifi_start();
  if (e != ESP_OK) {
    ESP_LOGW(TAG, "esp_wifi_start: %d", e);
    return;
  }
  s_ht40 = bluetti_wifi_width() == 1;
  s_ap6 = bluetti_wifi_width() == 0;
  width(WIFI_IF_STA);
  esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
  s_avail = true;
  s_state = BW_IDLE;
  ESP_LOGI(TAG, "wifi stack up");

  load_all();
  if (!bluetti_ble_is_quiet()) {  // not during an update start
    share_load();
    if (s_share) share_apply();
  }
  // Hotspot mode never joins blindly: the helper (bluetti_tether.cpp) looks which
  // of the two networks is there and joins that one. Not during an update start:
  // the helper rests then, the usual tries go between the two.
  if (s_mode >= 4 && s_cs[1][0] && !bluetti_ble_is_quiet()) return;
  connect_slot(pref_slot());
}

// UI loop, about once a second: while on the other network, look for the
// preferred one every 3 minutes.
void bluetti_wifi_tick(void) {
  share_napt_tick();
  share_ch_tick();
  if (!s_avail || s_autoPref >= 0 || s_mode >= 4 || fixed_mode() || s_state != BW_CONNECTED || s_cur < 0 || s_cur > 1) return;
  const bool onPref = s_cur == pref_slot();
  const int want = 1 - s_cur;
  if (!s_cs[want][0] || (onPref && want == s_hs) || bluetti_ota_state() == OTA_UPDATING) return;  // an iPhone's hotspot costs data: only when the other is gone
  int64_t now = esp_timer_get_time();
  // Every 30 s: an iPhone's Personal Hotspot only shows for about 90 s while
  // nothing is joined to it, so 3 minutes often missed it (nonchan). The scan
  // asks for that one name and stays short on each channel, so the Wi-Fi /
  // Bluetooth radio is only busy for about a second.
  if (now - s_lastPrefScan < 30000000LL || s_scanning) return;
  int pct = 0;
  if (bluetti_ota_prefetch(&pct) == 1) return;
  if (onPref) {  // well received: nothing to look for
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK || ap.rssi >= -67) { s_lastPrefScan = now - 20000000LL; return; }
  }
  s_lastPrefScan = now;
  s_ap_n = 0;
  s_scanning = true;
  s_scanAt = esp_timer_get_time();
  s_prefScan = true;
  {
    wifi_ap_record_t ap;
    s_curRssi = esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : -100;
  }
  wifi_scan_config_t sc;
  memset(&sc, 0, sizeof(sc));
  sc.ssid = (uint8_t *)s_cs[want];
  sc.channel = look_channel(want);
  sc.scan_type = WIFI_SCAN_TYPE_ACTIVE;
  sc.scan_time.active.min = 30;
  sc.scan_time.active.max = 60;
  if (esp_wifi_scan_start(&sc, false) != ESP_OK) { s_scanning = false; s_prefScan = false; }
}

int bluetti_wifi_mode(void) { return s_mode; }
int bluetti_wifi_mode_child(void) { return s_mode >= 4 ? 2 : s_mode; }  // a CoreS3 knows 0 to 3 only
void bluetti_wifi_set_mode(int m) {
  if (m == 4) m = 5;
  if (m < 0 || m > 5) return;
  s_mode = m;
  nvs_handle_t h;
  if (nvs_open("wifi", NVS_READWRITE, &h) == ESP_OK) {
    nvs_set_i32(h, "mode", m);
    nvs_commit(h);
    nvs_close(h);
  }
  s_autoPref = -1;  // the helper's wish belonged to the old choice (it stayed on the home network, 2026-12-24)
  // follow the new rule now: fixed or "first" -> the preferred network
  if (m < 4 && s_avail && s_cur != pref_slot() && s_cs[pref_slot()][0]) connect_slot(pref_slot());
}
const char *bluetti_wifi_saved(int slot) { return (slot == 0 || slot == 1) ? s_cs[slot] : ""; }
const char *bluetti_wifi_saved_pass(int slot) { return (slot == 0 || slot == 1) ? s_cp[slot] : ""; }
int bluetti_wifi_slot(void) { return s_cur; }

bool bluetti_wifi_available(void) { return s_avail; }
// The rest of the program asks "is there a net, and at which address". The
// iPhone's hotspot over Bluetooth (USB dongle) is one too. Who means the Wi-Fi
// itself asks bluetti_wifi_real().
static char s_btIp[16] = "";
static volatile bool s_btNet = false;
void bluetti_wifi_bt_net(const char *ip) {
  if (ip && ip[0]) { snprintf(s_btIp, sizeof(s_btIp), "%s", ip); s_btNet = true; }
  else s_btNet = false;
}
bool bluetti_wifi_real(void) { return s_state == BW_CONNECTED; }
void bluetti_wifi_dns(const char *btGw) {
  if (!s_staIf || s_state != BW_CONNECTED) return;
  esp_netif_dns_info_t now = {}, b = s_dns[1];
  if (!b.ip.u_addr.ip4.addr || b.ip.u_addr.ip4.addr == s_dns[0].ip.u_addr.ip4.addr) {
    b = {};
    b.ip.type = ESP_IPADDR_TYPE_V4;
    b.ip.u_addr.ip4.addr = esp_ip4addr_aton(btGw);
  }
  if (esp_netif_get_dns_info(s_staIf, ESP_NETIF_DNS_MAIN, &now) != ESP_OK || now.ip.u_addr.ip4.addr != s_dns[0].ip.u_addr.ip4.addr)
    esp_netif_set_dns_info(s_staIf, ESP_NETIF_DNS_MAIN, &s_dns[0]);
  if (esp_netif_get_dns_info(s_staIf, ESP_NETIF_DNS_BACKUP, &now) != ESP_OK || now.ip.u_addr.ip4.addr != b.ip.u_addr.ip4.addr)
    esp_netif_set_dns_info(s_staIf, ESP_NETIF_DNS_BACKUP, &b);
}
const char *bluetti_bt_net_ip(void) { return s_btIp; }
bool bluetti_bt_net_up(void) { return s_btNet; }
static int tab_read() {
  nvs_handle_t h;
  int32_t v = 1;
  if (nvs_open("tab", NVS_READONLY, &h) == ESP_OK) { nvs_get_i32(h, "no", &v); nvs_close(h); }
  return v >= 1 && v <= 4 ? (int)v : 1;
}
int bluetti_tab_no(void) { static const int n = tab_read(); return n; }
int bluetti_tab_no_saved(void) { return tab_read(); }
void bluetti_tab_no_set(int n) {
  bluetti_tab_no();  // the one in use stays until the restart
  nvs_handle_t h;
  if (nvs_open("tab", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_i32(h, "no", n);
  nvs_commit(h);
  nvs_close(h);
}
const char *bluetti_tab_host(void) { static const char *const N[4] = {"bluetti", "bluetti-2", "bluetti-3", "bluetti-4"}; return N[bluetti_tab_no() - 1]; }
const char *bluetti_tab_name(void) { static const char *const N[4] = {"Display Plus", "Display Plus 2", "Display Plus 3", "Display Plus 4"}; return N[bluetti_tab_no() - 1]; }
const char *bluetti_share_ip(void) { static const char *const N[4] = {"192.168.4.1", "192.168.14.1", "192.168.24.1", "192.168.34.1"}; return N[bluetti_tab_no() - 1]; }
const char *bluetti_wifi_sta_ip(void) { return s_ip; }
bool bluetti_net_usb_main(void) {
  return s_btNet && s_state == BW_CONNECTED && strncmp(s_ip, "172.20.10.", 10) == 0 && bluetti_dongle_phone_order() == 2 && bluetti_dongle_usb();
}
bool bluetti_net_is_bt(void) { return s_btNet && (s_state != BW_CONNECTED || bluetti_net_usb_main()); }

// ---- the way out ----
// The Wi-Fi, when there is one, goes before the cable and Bluetooth: esp_netif sees to
// that. Only "the cable first, the phone's Wi-Fi waits" needs a hand, and once taken
// over it stays ours (esp_netif then no longer chooses).
// After a change the devices' open connections are dead: they are told so (oldconn.h),
// or they would wait for minutes.
static OldConn *s_old = nullptr;
static volatile int64_t s_oldAt = 0;
static volatile uint32_t s_resets = 0;
static netif_input_fn s_apInp = nullptr;
static err_t ap_in(struct pbuf *p, struct netif *n) {  // everything a device sends
  if (s_oldAt && p->len >= 54 && esp_timer_get_time() - s_oldAt < 300000000LL) {
    uint8_t a[54];
    if (s_old->answer((const uint8_t *)p->payload, p->len, 0xC0A800u | (uint32_t)(bluetti_tab_no() * 10 - 6), a)) {
      esp_netif_transmit(s_apNetif, a, sizeof(a));
      s_resets = s_resets + 1;
      pbuf_free(p);
      return ERR_OK;
    }
  }
  return s_apInp(p, n);
}
void bluetti_wifi_way_tick(void) {
  static bool ours = false;
  static char last[24] = "";
  static uint32_t told = 0;
  const bool wifi = s_state == BW_CONNECTED, usb = bluetti_net_usb_main();
  if (usb) ours = true;
  if (ours && (wifi || s_btNet)) {
    esp_netif_t *w = wifi && !usb ? s_staIf : bluetti_dongle_netif();
    struct netif *n = w ? (struct netif *)esp_netif_get_netif_impl(w) : nullptr;
    if (n && netif_is_up(n) && netif_default != n) {
      esp_netif_set_default_netif(w);
      wev("wifi: the net now goes over %s", w == s_staIf ? "the Wi-Fi" : bluetti_dongle_usb() ? "the USB cable" : "Bluetooth");
    }
  }
  if (s_resets != told && esp_timer_get_time() - s_oldAt > 20000000LL) {
    wev("wifi: sharing: %u old connections of the devices closed after the change", (unsigned)(s_resets - told));
    told = s_resets;
  }
  if (!s_shareUp || s_shareBusy || !s_apNetif) return;
  struct netif *a = (struct netif *)esp_netif_get_netif_impl(s_apNetif);  // new after every start of the access point
  if (!a || !netif_is_up(a)) return;
  if (!s_old) s_old = (OldConn *)heap_caps_calloc(1, sizeof(OldConn), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!s_old) return;
  if (a->input != ap_in) { s_apInp = a->input; a->input = ap_in; }
  if (!wifi && !s_btNet) return;
  char now[24];
  snprintf(now, sizeof(now), "%d %s", bluetti_net_is_bt() ? 1 : 0, bluetti_wifi_ip());
  if (strcmp(now, last) == 0) return;
  snprintf(last, sizeof(last), "%s", now);
  esp_netif_napt_disable(s_apNetif);
  esp_netif_napt_enable(s_apNetif);
  s_old->clear();
  s_oldAt = esp_timer_get_time();
}
bw_state_t bluetti_wifi_state(void) { return s_btNet ? BW_CONNECTED : s_state; }
const char *bluetti_wifi_ssid(void) { return bluetti_net_is_bt() ? bluetti_dongle_usb() ? "iPhone USB" : "Bluetooth" : s_ssid; }
const char *bluetti_wifi_ip(void) { return bluetti_net_is_bt() ? s_btIp : s_ip; }

void bluetti_wifi_scan_start(void) {
  if (!s_avail || s_scanning) return;
  s_ap_n = 0;
  s_scanning = true;
  s_scanAt = esp_timer_get_time();
  wifi_scan_config_t sc;
  memset(&sc, 0, sizeof(sc));
  sc.show_hidden = false;
  if (esp_wifi_scan_start(&sc, false) != ESP_OK) s_scanning = false;
}

bool bluetti_wifi_scanning(void) { return s_scanning; }
int bluetti_wifi_scan_count(void) { return s_ap_n; }

bool bluetti_wifi_scan_get(int idx, char *ssid, int n, int *rssi, bool *locked) {
  if (idx < 0 || idx >= s_ap_n) return false;
  snprintf(ssid, n, "%s", (char *)s_aps[idx].ssid);
  if (rssi) *rssi = s_aps[idx].rssi;
  if (locked) *locked = s_aps[idx].authmode != WIFI_AUTH_OPEN;
  return true;
}

// CONNECT on the Wi-Fi screen: save into a slot and connect to it now (to
// use and check it); the mode decides again after the next restart / failure.
void bluetti_wifi_connect_slot(int slot, const char *ssid, const char *pass) {
  if (!s_avail || slot < 0 || slot > 1) return;
  save_slot(slot, ssid, pass);
  s_cur = slot;
  s_lastPrefScan = esp_timer_get_time() + 570000000LL;  // chosen by hand: stays 10 minutes, then the rule again
  do_connect(ssid, pass);
}
void bluetti_wifi_connect(const char *ssid, const char *pass) { bluetti_wifi_connect_slot(0, ssid, pass); }

void bluetti_wifi_forget_slot(int slot) {
  if (slot < 0 || slot > 1) return;
  forget_hs(slot);
  s_cs[slot][0] = 0;
  s_cp[slot][0] = 0;
  nvs_handle_t h;
  if (nvs_open("wifi", NVS_READWRITE, &h) == ESP_OK) {
    nvs_erase_key(h, KS[slot]);
    nvs_erase_key(h, KP[slot]);
    nvs_commit(h);
    nvs_close(h);
  }
  if (s_cur != slot) return;  // the other one is in use: keep it
  s_state = BW_IDLE;  // set before disconnect so the retry driver stays idle
  if (s_reco_timer) esp_timer_stop(s_reco_timer);
  if (s_avail) esp_wifi_disconnect();
  s_ssid[0] = 0;
  snprintf(s_ip, sizeof(s_ip), "0.0.0.0");
  if (s_avail && s_cs[1 - slot][0]) connect_slot(1 - slot);  // fall over to the other saved one
}
void bluetti_wifi_forget(void) { bluetti_wifi_forget_slot(0); }

// ---- for the hotspot helper ----
int bluetti_wifi_hotspot_slot(void) { return s_hs; }
void bluetti_wifi_near_home(bool on) { s_nearHome = on; }
void bluetti_wifi_auto_pref(int slot) { s_autoPref = (slot == 0 || slot == 1) && s_cs[slot][0] ? slot : -1; }
void bluetti_wifi_hold(bool on) {
  if (!s_avail || on == s_hold) return;
  if (on) {
    s_hold = true;
    s_holdJoin = false;
    if (s_reco_timer) esp_timer_stop(s_reco_timer);
    s_state = BW_IDLE;  // nothing is being joined: only looking
    esp_wifi_disconnect();
  } else {
    s_hold = false;
    s_holdJoin = false;
    if (s_state != BW_CONNECTED && s_mode < 4) connect_slot(pref_slot());  // the usual rule again
  }
}
void bluetti_wifi_rest(void) {
  if (!s_avail || (s_hold && !s_holdJoin)) return;
  if (!s_hold) { bluetti_wifi_hold(true); return; }
  s_holdJoin = false;
  if (s_reco_timer) esp_timer_stop(s_reco_timer);
  s_state = BW_IDLE;
  esp_wifi_disconnect();
}
// Is that saved network in range? One short look for its name only.
void bluetti_wifi_look(int slot, bool quick) {
  s_look = 0;
  if (s_scanning && esp_timer_get_time() - s_scanAt > 12000000LL) {  // its end was never told: no look would ever start again
    wev("wifi: a scan got stuck - started anew");
    esp_wifi_scan_stop();
    s_scanning = s_lookScan = s_prefScan = false;
  }
  if (!s_avail || slot < 0 || slot > 1 || !s_cs[slot][0] || s_scanning) return;
  if (s_hold) {
    s_holdJoin = false;
    if (s_reco_timer) esp_timer_stop(s_reco_timer);
    s_state = BW_IDLE;
    esp_wifi_disconnect();  // a look does not start while a join is under way
  } else if (s_state != BW_CONNECTED) {
    return;
  }
  snprintf(s_lookSsid, sizeof(s_lookSsid), "%s", s_cs[slot]);
  wifi_scan_config_t sc;
  memset(&sc, 0, sizeof(sc));
  sc.ssid = (uint8_t *)s_lookSsid;
  sc.channel = look_channel(slot);
  quick = quick && s_slotCh[slot] && !sc.channel;
  if (quick) sc.channel = s_slotCh[slot];
  sc.scan_type = WIFI_SCAN_TYPE_ACTIVE;
  // nothing hangs on the Wi-Fi (the net goes over Bluetooth): listen longer, short
  // looks miss a phone among all the Bluetooth traffic around
  const bool calm = s_hold && s_btNet;
  const bool guests = s_shareUp && s_apSta > 0 && sc.channel != (bluetti_wifi_real() ? s_staCh : s_shCh);  // they wait meanwhile
  sc.scan_time.active.min = guests ? 30 : calm ? 100 : 40;
  sc.scan_time.active.max = guests ? 60 : calm ? 180 : 80;
  if (quick) { sc.scan_time.active.min = 120; sc.scan_time.active.max = 220; }  // one channel: time to listen well
  s_ap_n = 0;
  s_look = -1;
  s_lookScan = true;
  s_scanning = true;
  s_scanAt = esp_timer_get_time();
  // Right after letting go of a join the Wi-Fi may still refuse: a look that
  // did not start must not count as "not in range" (the home network would be
  // taken for gone), so it is tried for 2 s.
  esp_err_t e = esp_wifi_scan_start(&sc, false);
  for (int i = 0; i < 6 && e != ESP_OK; i++) {
    vTaskDelay(pdMS_TO_TICKS(350));
    e = esp_wifi_scan_start(&sc, false);
  }
  if (e != ESP_OK) {
    wev("wifi: could not look for %s (%s)", wname(s_lookSsid), esp_err_to_name(e));
    s_scanning = false;
    s_lookScan = false;
    s_look = 0;
  }
}
bool bluetti_wifi_seen(int slot, int sec) {
  return slot >= 0 && slot < 2 && s_seenAt[slot] && esp_timer_get_time() - s_seenAt[slot] < (int64_t)sec * 1000000;
}
int bluetti_wifi_look_result(void) { return s_look; }
bool bluetti_wifi_joining(void) { return s_hold && s_holdJoin; }
int bluetti_wifi_look_rssi(void) { return s_lookRssi; }
void bluetti_wifi_join(int slot) {
  if (!s_avail || slot < 0 || slot > 1 || !s_cs[slot][0]) return;
  bluetti_wifi_hold(true);
  s_holdJoin = true;
  s_cur = slot;
  do_connect(s_cs[slot], s_cp[slot]);
}

// The signal network. Its name and password come from bluetti_tether.cpp
// (made on this Tab5, never logged).
bool bluetti_wifi_signal(bool on, const char *ssid, const char *pass) {
  if (!s_avail) return false;
  if (s_share || s_shareUp || s_shareBusy) return !on;  // the Tab5's own network is in use for sharing
  if (on == s_apOn) return true;
  if (!on) {
    s_apOn = false;
    s_apSta = 0;
    esp_wifi_set_mode(WIFI_MODE_STA);
    wev("wifi: signal network off");
    return true;
  }
  if (!ssid || !pass || strlen(pass) < 8) return false;
  if (!s_apNetif) s_apNetif = esp_netif_create_default_wifi_ap();
  wifi_config_t c;
  memset(&c, 0, sizeof(c));
  snprintf((char *)c.ap.ssid, sizeof(c.ap.ssid), "%s", ssid);
  c.ap.ssid_len = (uint8_t)strlen((char *)c.ap.ssid);
  snprintf((char *)c.ap.password, sizeof(c.ap.password), "%s", pass);
  c.ap.channel = 6;
  c.ap.authmode = WIFI_AUTH_WPA2_PSK;
  c.ap.max_connection = 2;
  c.ap.beacon_interval = 100;
  esp_err_t e = esp_wifi_set_mode(WIFI_MODE_APSTA);
  if (e == ESP_OK) e = esp_wifi_set_config(WIFI_IF_AP, &c);
  if (e != ESP_OK) {
    esp_wifi_set_mode(WIFI_MODE_STA);
    wev("wifi: signal network not started (%s)", esp_err_to_name(e));
    return false;
  }
  s_apSta = 0;
  s_apOn = true;
  wev("wifi: signal network on");
  return true;
}
// ---- sharing the net ----
static char s_shSsid[24] = "", s_shPass[16] = "", s_shErr[64] = "";
static void share_load() {
  nvs_handle_t h;
  if (nvs_open("share", NVS_READWRITE, &h) != ESP_OK) return;
  size_t n = sizeof(s_shSsid);
  if (nvs_get_str(h, "ssid", s_shSsid, &n) != ESP_OK) s_shSsid[0] = 0;
  n = sizeof(s_shPass);
  if (nvs_get_str(h, "pass", s_shPass, &n) != ESP_OK) s_shPass[0] = 0;
  if (!s_shSsid[0] || strlen(s_shPass) < 8) {
    static const char A[] = "abcdefghjkmnpqrstuvwxyz23456789";  // no look-alikes
    uint8_t r[14];
    esp_fill_random(r, sizeof(r));
    snprintf(s_shSsid, sizeof(s_shSsid), "DisplayPlus-%02X%02X", r[12], r[13]);
    for (int i = 0; i < 12; i++) s_shPass[i] = A[r[i] % (sizeof(A) - 1)];
    s_shPass[12] = 0;
    nvs_set_str(h, "ssid", s_shSsid);
    nvs_set_str(h, "pass", s_shPass);
    nvs_commit(h);
  }
  int32_t v = 0;
  if (nvs_get_i32(h, "on", &v) == ESP_OK) s_share = v == 1;
  nvs_close(h);
}
// The channel of the shared network. Joined to a Wi-Fi it is that network's, there
// is only one radio; without (the net comes over Bluetooth) the quietest of 1, 6, 11.
static int phone_ch() {  // the phone's Wi-Fi is wanted too: its channel, 0 = free to choose (also when the phone hangs on the cable)
  if (s_hs < 0 || !s_slotCh[s_hs]) return 0;
  if (bluetti_dongle_usb() && s_btNet) { if (!bluetti_dongle_phone_order() || s_mode == 0) return 0; }
  else if (s_mode != 5) return 0;
  return s_slotCh[s_hs];
}
static int s_chLoad[3] = {-1, -1, -1};
static volatile bool s_chAsked = false;  // by hand
static volatile bool s_chBusy = false;
static int share_ch_look(int now, int need) {  // blocks for ~2 s; `now` when nothing could be heard
  for (int i = 0; i < 30 && s_scanning; i++) vTaskDelay(pdMS_TO_TICKS(100));
  if (s_scanning || bluetti_wifi_real()) return now;
  // The phone's Wi-Fi is wanted too (multihoming): wait on its channel. It is found there
  // without leaving the devices, and they stay joined when it comes.
  if (phone_ch() && !s_chAsked) return phone_ch();
  bluetti_wifi_scan_start();
  for (int i = 0; i < 60 && s_scanning; i++) vTaskDelay(pdMS_TO_TICKS(100));
  if (s_scanning || !s_ap_n || bluetti_wifi_real()) return now;
  static ChSeen seen[20];
  int n = 0;
  for (int i = 0; i < s_ap_n && i < 20; i++) seen[n++] = {s_aps[i].primary, s_aps[i].rssi};
  const int c = ch_pick(seen, n, now, need);
  for (int k = 0; k < 3; k++) s_chLoad[k] = ch_load(seen, n, 1 + 5 * k);
  wev("wifi: sharing on channel %d  (%d networks around, load 1: %d  6: %d  11: %d)", c, n, ch_load(seen, n, 1), ch_load(seen, n, 6), ch_load(seen, n, 11));
  return c;
}
static void share_ch_task(void *) {
  // devices are joined: they drop out for some seconds, so only for a much better one
  const int was = s_shCh, c = share_ch_look(was, s_chAsked ? 5 : s_apSta > 0 ? 50 : 20);
  wifi_config_t cfg;
  if (c != was && s_shareUp && !bluetti_wifi_real() && esp_wifi_get_config(WIFI_IF_AP, &cfg) == ESP_OK) {
    cfg.ap.channel = (uint8_t)c;
    if (esp_wifi_set_config(WIFI_IF_AP, &cfg) == ESP_OK) s_shCh = c;
  }
  s_chAsked = s_chBusy = false;
  s_shareBusy = false;
  if (s_share != s_shareUp) share_apply();  // switched meanwhile
  vTaskDelete(nullptr);
}
// About once a second: a look 60 s after the Wi-Fi was lost, and every 15 min while nobody is joined.
static void share_napt_tick() {
  // Every restart of the access point (its settings or channel changed) makes its
  // interface anew, without the address translation: the devices then reach the
  // Tab5 itself but not the internet (nonchan 2026-12-24). So it is looked after.
  if (!s_shareUp || s_shareBusy || !s_apNetif) return;
  const struct netif *n = (const struct netif *)esp_netif_get_netif_impl(s_apNetif);
  if (!n || !netif_is_up(n) || n->napt) return;
  const esp_err_t e = esp_netif_napt_enable(s_apNetif);
  static int64_t told = 0;
  if (e == ESP_OK || !told || esp_timer_get_time() - told > 60000000LL) {
    told = esp_timer_get_time();
    wev("wifi: sharing: the way to the internet had gone - set again (%s)", esp_err_to_name(e));
  }
}
static void share_ch_tick() {
  static int64_t lost = 0, looked = 0;
  if (!s_avail || !s_shareUp || s_shareBusy || bluetti_wifi_real() || bluetti_ble_is_quiet()) { if (bluetti_wifi_real() || !s_shareUp) lost = 0; return; }
  const int64_t now = esp_timer_get_time();
  if (!lost) {
    lost = now;
    uint8_t ch = 0;
    wifi_second_chan_t sec;
    if (esp_wifi_get_channel(&ch, &sec) == ESP_OK && ch >= 1 && ch <= 13) s_shCh = ch;  // where it was left
    looked = 0;
  }
  static bool cable = false;  // the phone has just been plugged in: its Wi-Fi channel is not wanted any more, look at once
  const bool c = bluetti_dongle_usb() && s_btNet && !phone_ch();
  if (c && !cable) { looked = 0; lost = now - 57000000LL; }
  cable = c;
  if (looked ? s_apSta > 0 || now - looked < 900000000LL : now - lost < 60000000LL) return;
  looked = now;
  s_shareBusy = true;
  if (xTaskCreate(share_ch_task, "share_ch", 4096, nullptr, 2, nullptr) != pdPASS) s_shareBusy = false;
}
static void share_task(void *) {
  while (s_share != s_shareUp && s_avail) {
    if (!s_share) {
      if (s_apNetif) esp_netif_napt_disable(s_apNetif);
      esp_wifi_set_mode(WIFI_MODE_STA);
      s_shareUp = false;
      s_apSta = 0;
      wev("wifi: sharing the net: off");
      continue;
    }
    s_shErr[0] = 0;
    if (!s_apNetif) s_apNetif = esp_netif_create_default_wifi_ap();
    esp_err_t e = s_apNetif ? ESP_OK : ESP_ERR_NO_MEM;
    if (e == ESP_OK) {  // the devices ask a public name server: it is reached over any of our nets
      esp_netif_dhcps_stop(s_apNetif);
      esp_netif_ip_info_t own = {};
      own.ip.addr = own.gw.addr = esp_ip4addr_aton(bluetti_share_ip());
      own.netmask.addr = ESP_IP4TOADDR(255, 255, 255, 0);
      esp_netif_set_ip_info(s_apNetif, &own);
      uint8_t offer = 1;
      esp_netif_dhcps_option(s_apNetif, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &offer, sizeof(offer));
      esp_netif_dns_info_t d = {};
      d.ip.type = ESP_IPADDR_TYPE_V4;
      d.ip.u_addr.ip4.addr = ESP_IP4TOADDR(8, 8, 8, 8);
      esp_netif_set_dns_info(s_apNetif, ESP_NETIF_DNS_MAIN, &d);
      esp_netif_dhcps_start(s_apNetif);
      wifi_config_t c;
      memset(&c, 0, sizeof(c));
      snprintf((char *)c.ap.ssid, sizeof(c.ap.ssid), "%s", s_shSsid);
      c.ap.ssid_len = (uint8_t)strlen(s_shSsid);
      snprintf((char *)c.ap.password, sizeof(c.ap.password), "%s", s_shPass);
      // not in the first minute: the search for the home network comes first, share_ch_tick() looks later
      if (!bluetti_wifi_real() && esp_timer_get_time() > 60000000LL) s_shCh = share_ch_look(0, 0);
      else if (!bluetti_wifi_real() && phone_ch()) s_shCh = phone_ch();  // the phone's: nobody has to move when it is joined
      c.ap.channel = s_shCh >= 1 && s_shCh <= 13 ? s_shCh : 6;  // while the Wi-Fi is joined somewhere: that network's channel
      c.ap.authmode = WIFI_AUTH_WPA2_PSK;
      c.ap.max_connection = 4;
      c.ap.beacon_interval = 100;
      s_apSta = 0;
      // Switched on again soon after off it failed once (ESP_FAIL, nonchan 2026-12-24):
      // the radio may be in the middle of a scan or a join. Up to 5 tries.
      for (int t = 0; t < 5; t++) {
        for (int i = 0; i < 30 && s_scanning; i++) vTaskDelay(pdMS_TO_TICKS(100));
        const char *at = "mode";
        e = esp_wifi_set_mode(WIFI_MODE_APSTA);
        if (e == ESP_OK) { width(WIFI_IF_AP); ap_kind(); }
        if (e == ESP_OK) { at = "settings"; e = esp_wifi_set_config(WIFI_IF_AP, &c); }
        if (e == ESP_OK) {
          at = "start";
          for (int i = 0; i < 30 && !esp_netif_is_netif_up(s_apNetif); i++) vTaskDelay(pdMS_TO_TICKS(100));
          if (!esp_netif_is_netif_up(s_apNetif)) e = ESP_ERR_TIMEOUT;
        }
        if (e == ESP_OK) { at = "passing on"; e = esp_netif_napt_enable(s_apNetif); }
        if (e == ESP_OK || !s_share) break;
        wev("wifi: sharing: try %d stopped at %s (%s)", t + 1, at, esp_err_to_name(e));
        esp_wifi_set_mode(WIFI_MODE_STA);
        vTaskDelay(pdMS_TO_TICKS(1500));
      }
    }
    if (e != ESP_OK) {
      esp_wifi_set_mode(WIFI_MODE_STA);
      s_share = false;  // not kept in NVS: tried again after a restart
      snprintf(s_shErr, sizeof(s_shErr), "%s", esp_err_to_name(e));
      wev("wifi: sharing the net did not start (%s)", s_shErr);
      break;
    }
    s_shareUp = true;
    wev("wifi: sharing the net: on");
  }
  s_shareBusy = false;
  vTaskDelete(nullptr);
}
static void share_apply() {
  if (s_shareBusy || !s_avail) return;
  s_shareBusy = true;
  if (xTaskCreate(share_task, "share", 4096, nullptr, 2, nullptr) != pdPASS) s_shareBusy = false;
}
int bluetti_share_ch_find(void) {
  if (!s_shareUp) return 3;
  if (bluetti_wifi_real()) return 1;
  if (s_shareBusy || s_scanning) return 2;
  s_shareBusy = s_chAsked = s_chBusy = true;
  if (xTaskCreate(share_ch_task, "share_ch", 4096, nullptr, 2, nullptr) != pdPASS) { s_shareBusy = s_chAsked = s_chBusy = false; return 2; }
  return 0;
}
bool bluetti_share_ch_busy(void) { return s_chBusy; }
int bluetti_share_channel(void) { return bluetti_wifi_channel(); }
bool bluetti_share_ch_loads(int out[3]) {
  for (int k = 0; k < 3; k++) out[k] = s_chLoad[k];
  return s_chLoad[0] >= 0;
}
void bluetti_share_set(bool on) {
  if (!s_shSsid[0]) share_load();
  s_share = on;
  nvs_handle_t h;
  if (nvs_open("share", NVS_READWRITE, &h) == ESP_OK) {
    nvs_set_i32(h, "on", on ? 1 : 0);
    nvs_commit(h);
    nvs_close(h);
  }
  share_apply();
}
bool bluetti_share_on(void) { return s_share; }
bool bluetti_share_running(void) { return s_shareUp; }
int bluetti_share_clients(void) { return s_shareUp ? (int)s_apSta : 0; }
bool bluetti_share_big(void) { return s_big; }
void bluetti_wifi_width_set(int w) {
  nvs_handle_t h;
  if (nvs_open("share", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_i32(h, "ht40", w);
  nvs_commit(h);
  nvs_close(h);
  wev("wifi: from the next start with %s", w == 1 ? "40 MHz wide, Wi-Fi 4" : w == 2 ? "20 MHz wide, Wi-Fi 4" : "20 MHz wide, Wi-Fi 6");
}
int bluetti_wifi_channel(void) { return bluetti_wifi_real() ? (int)s_staCh : s_shareUp ? (int)s_shCh : 0; }
void bluetti_share_note(bool fast) {
  wifi_ap_record_t a;
  if (!fast) wev("wifi: sharing: nobody joined, normal power save");
  else if (bluetti_wifi_real() && esp_wifi_sta_get_ap_info(&a) == ESP_OK)
    wev("wifi: sharing: %d joined, full speed (net over Wi-Fi, channel %d, %d dBm%s)", (int)s_apSta, a.primary, a.rssi, bluetti_bt_net_up() ? ", BT too" : "");
  else wev("wifi: sharing: %d joined, full speed (net over %s)", (int)s_apSta, bluetti_bt_net_up() ? bluetti_dongle_usb() ? "USB" : "BT" : "nothing");
}
const char *bluetti_share_ssid(void) { return s_shSsid; }
const char *bluetti_share_pass(void) { return s_shPass; }
const char *bluetti_share_error(void) { return s_shErr; }
int bluetti_wifi_signal_stations(void) { return s_apOn ? (int)s_apSta : 0; }
