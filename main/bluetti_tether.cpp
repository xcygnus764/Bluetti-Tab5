#include "bluetti_tether.h"
#include "bluetti_ota.h"
#include "bluetti_voice.h"
#include "voice_logic.h"
#include "esp_netif.h"
#include <net/if.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "bluetti_ble.h"
#include "bluetti_wifi.h"
#include "bluetti_dongle.h"
#include "bluetti_dpc.h"
#include "bluetti_mic.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "tether_logic.h"

extern "C" void ble_store_config_init(void);
extern "C" void ui_event(int unit, const char *text, const char *src);

static const char *T = "tether";
#define NAME bluetti_tab_name()

static bool s_on = false;       // the switch (NVS)
static bool s_started = false;  // Bluetooth part registered at this start
static bool s_task = false;
static int s_method = 0;        // 0 Bluetooth, 1 Wi-Fi signal
static int s_look = 0;          // Bluetooth: which kind of device
static const struct { uint16_t code; const char *name; } LOOKS[] = {
    {0x03C0, "input device"}, {0x0087, "tablet"}, {0x0080, "computer"}, {0x0040, "phone"},
    {0x00C0, "watch"}, {0x0280, "media player"}, {0x0943, "headphones"}, {0x0841, "speaker"}};
#define NLOOKS ((int)(sizeof(LOOKS) / sizeof(LOOKS[0])))
// Wi-Fi signal: name and password made on this Tab5 (NVS), a phone has joined it once
static char s_sigName[24] = "", s_sigPass[16] = "";
static volatile bool s_sigKnown = false;
static volatile int64_t s_sigAnswer = 0;  // when the phone last came to it (0 = not)
static volatile bool s_sigFail = false;
static volatile bool s_setupSeen = false;
static bool s_homeHeard = false;
static volatile bool s_offReq = false;  // "sharing off" was pressed
static volatile bool s_goHome = false, s_onHs = false;
static volatile bool s_synced = false, s_pause = false;
static volatile uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static volatile bool s_enc = false;
static volatile int64_t s_connAt = 0, s_pairUntil = 0;
static uint8_t s_peer[6];
static volatile bool s_havePeer = false;
static volatile tether_state_t s_state = TET_OFF;
static volatile int s_calls = 0;
static TetherLogic s_logic;

static int64_t now_ms() { return esp_timer_get_time() / 1000; }
static void evlog(const char *fmt, ...) {
  char b[128];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof(b), fmt, ap);
  va_end(ap);
  ESP_LOGI(T, "%s", b);
  ui_event(-1, b, "");
}

// ---------------- settings ----------------
static void load() {
  nvs_handle_t h;
  if (nvs_open("tether", NVS_READONLY, &h) != ESP_OK) return;
  int32_t v = 0;
  // "on" is no longer read: calling the iPhone by BLE or by a Wi-Fi signal did not
  // wake a resting hotspot. The USB dongle does (bluetti_dongle.cpp). What stays
  // in use here is the moving between home and hotspot (WI-FI CHOICE: hotspot mode).
  size_t n = sizeof(s_peer);
  s_havePeer = nvs_get_blob(h, "peer", s_peer, &n) == ESP_OK && n == sizeof(s_peer);
  if (nvs_get_i32(h, "how", &v) == ESP_OK) s_method = v == 1 ? 1 : 0;
  if (nvs_get_i32(h, "look", &v) == ESP_OK && v >= 0 && v < NLOOKS) s_look = v;
  if (nvs_get_i32(h, "sigk", &v) == ESP_OK) s_sigKnown = v == 1;
  n = sizeof(s_sigName);
  if (nvs_get_str(h, "sign", s_sigName, &n) != ESP_OK) s_sigName[0] = 0;
  n = sizeof(s_sigPass);
  if (nvs_get_str(h, "sigp", s_sigPass, &n) != ESP_OK) s_sigPass[0] = 0;
  nvs_close(h);
}
static void save_i(const char *k, int v) {
  nvs_handle_t h;
  if (nvs_open("tether", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_i32(h, k, v);
  nvs_commit(h);
  nvs_close(h);
}
// The signal network's name and password: random, made once, kept on this Tab5.
static void signal_make() {
  if (s_sigName[0] && strlen(s_sigPass) >= 8) return;
  static const char A[] = "abcdefghjkmnpqrstuvwxyz23456789";  // no look-alikes
  uint8_t r[12];
  esp_fill_random(r, sizeof(r));
  snprintf(s_sigName, sizeof(s_sigName), "DisplayPlus-%02X%02X", r[10], r[11]);
  for (int i = 0; i < 10; i++) s_sigPass[i] = A[r[i] % (sizeof(A) - 1)];
  s_sigPass[10] = 0;
  nvs_handle_t h;
  if (nvs_open("tether", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_str(h, "sign", s_sigName);
  nvs_set_str(h, "sigp", s_sigPass);
  nvs_commit(h);
  nvs_close(h);
}
static void save_peer(bool have) {
  nvs_handle_t h;
  if (nvs_open("tether", NVS_READWRITE, &h) != ESP_OK) return;
  if (have) nvs_set_blob(h, "peer", s_peer, sizeof(s_peer));
  else nvs_erase_key(h, "peer");
  nvs_commit(h);
  nvs_close(h);
}

// ---------------- what the iPhone sees: a media remote that never presses its key ----------------
enum { A_INFO = 1, A_MAP, A_CTRL, A_REPORT, A_REPREF, A_PNP, A_MFR, A_BATT };
static const uint8_t REPORT_MAP[] = {
    0x05, 0x0C,  // Usage Page (Consumer)
    0x09, 0x01,  // Usage (Consumer Control)
    0xA1, 0x01,  // Collection (Application)
    0x85, 0x01,  //   Report ID 1
    0x15, 0x00,  //   Logical Minimum 0
    0x25, 0x01,  //   Logical Maximum 1
    0x75, 0x01,  //   Report Size 1
    0x95, 0x01,  //   Report Count 1
    0x09, 0xCD,  //   Usage (Play / Pause) - never sent
    0x81, 0x02,  //   Input (Data, Variable, Absolute)
    0x95, 0x07,  //   Report Count 7
    0x81, 0x03,  //   Input (Constant) - padding
    0xC0};
static int on_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *c, void *arg) {
  static const uint8_t INFO[] = {0x11, 0x01, 0x00, 0x02};  // HID 1.11, not localised, normally connectable
  static const uint8_t REPREF[] = {0x01, 0x01};            // report 1, input
  static const uint8_t PNP[] = {0x02, 0x3A, 0x30, 0x01, 0x80, 0x01, 0x00};
  static const uint8_t ZERO = 0, FULL = 100;
  const void *d = nullptr;
  int n = 0;
  switch ((int)(intptr_t)arg) {
    case A_INFO: d = INFO; n = sizeof(INFO); break;
    case A_MAP: d = REPORT_MAP; n = sizeof(REPORT_MAP); break;
    case A_REPORT: d = &ZERO; n = 1; break;
    case A_REPREF: d = REPREF; n = sizeof(REPREF); break;
    case A_PNP: d = PNP; n = sizeof(PNP); break;
    case A_MFR: d = NAME; n = (int)strlen(NAME); break;
    case A_BATT: d = &FULL; n = 1; break;
    case A_CTRL: return 0;  // suspend / exit suspend: nothing to do
  }
  if (c->op == BLE_GATT_ACCESS_OP_WRITE_CHR || c->op == BLE_GATT_ACCESS_OP_WRITE_DSC) return 0;
  return os_mbuf_append(c->om, d, n) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}
static const ble_uuid16_t U_HID = BLE_UUID16_INIT(0x1812), U_INFO = BLE_UUID16_INIT(0x2A4A), U_MAP = BLE_UUID16_INIT(0x2A4B),
                          U_CTRL = BLE_UUID16_INIT(0x2A4C), U_REPORT = BLE_UUID16_INIT(0x2A4D),
                          U_REPREF = BLE_UUID16_INIT(0x2908), U_DIS = BLE_UUID16_INIT(0x180A),
                          U_PNP = BLE_UUID16_INIT(0x2A50), U_MFR = BLE_UUID16_INIT(0x2A29), U_BAS = BLE_UUID16_INIT(0x180F),
                          U_BATT = BLE_UUID16_INIT(0x2A19);
static struct ble_gatt_dsc_def s_repDsc[2];
static struct ble_gatt_chr_def s_hidChr[5], s_disChr[3], s_basChr[2];
static struct ble_gatt_svc_def s_svcs[4];
static uint16_t s_hReport;
static void chr(struct ble_gatt_chr_def &c, const ble_uuid16_t &u, int id, ble_gatt_chr_flags f) {
  c.uuid = &u.u;
  c.access_cb = on_access;
  c.arg = (void *)(intptr_t)id;
  c.flags = f;
}
static bool add_services() {
  memset(s_repDsc, 0, sizeof(s_repDsc));
  memset(s_hidChr, 0, sizeof(s_hidChr));
  memset(s_disChr, 0, sizeof(s_disChr));
  memset(s_basChr, 0, sizeof(s_basChr));
  memset(s_svcs, 0, sizeof(s_svcs));
  const ble_gatt_chr_flags RD = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC;  // reading asks the iPhone to pair
  s_repDsc[0].uuid = &U_REPREF.u;
  s_repDsc[0].att_flags = BLE_ATT_F_READ | BLE_ATT_F_READ_ENC;
  s_repDsc[0].access_cb = on_access;
  s_repDsc[0].arg = (void *)(intptr_t)A_REPREF;
  chr(s_hidChr[0], U_INFO, A_INFO, RD);
  chr(s_hidChr[1], U_MAP, A_MAP, RD);
  chr(s_hidChr[2], U_CTRL, A_CTRL, BLE_GATT_CHR_F_WRITE_NO_RSP);
  chr(s_hidChr[3], U_REPORT, A_REPORT, RD | BLE_GATT_CHR_F_NOTIFY);
  s_hidChr[3].descriptors = s_repDsc;
  s_hidChr[3].val_handle = &s_hReport;
  chr(s_disChr[0], U_PNP, A_PNP, BLE_GATT_CHR_F_READ);
  chr(s_disChr[1], U_MFR, A_MFR, BLE_GATT_CHR_F_READ);
  chr(s_basChr[0], U_BATT, A_BATT, BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY);
  s_svcs[0].type = s_svcs[1].type = s_svcs[2].type = BLE_GATT_SVC_TYPE_PRIMARY;
  s_svcs[0].uuid = &U_HID.u;
  s_svcs[0].characteristics = s_hidChr;
  s_svcs[1].uuid = &U_DIS.u;
  s_svcs[1].characteristics = s_disChr;
  s_svcs[2].uuid = &U_BAS.u;
  s_svcs[2].characteristics = s_basChr;
  int rc = ble_gatts_count_cfg(s_svcs);
  if (rc == 0) rc = ble_gatts_add_svcs(s_svcs);
  if (rc != 0) ESP_LOGE(T, "services not added (%d)", rc);
  return rc == 0;
}

// ---------------- the link ----------------
static int on_gap(struct ble_gap_event *ev, void *) {
  switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT:
      if (ev->connect.status == 0) {
        s_enc = false;
        s_connAt = now_ms();
        s_conn = ev->connect.conn_handle;
        ble_gap_security_initiate(ev->connect.conn_handle);  // a paired iPhone starts the encryption at once
      }
      break;
    case BLE_GAP_EVENT_DISCONNECT:
      if (ev->disconnect.conn.conn_handle == s_conn) {
        if (s_enc) evlog("tether: iPhone link ended (%d)", ev->disconnect.reason);
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        s_enc = false;
      }
      break;
    case BLE_GAP_EVENT_ENC_CHANGE: {
      struct ble_gap_conn_desc d;
      if (ev->enc_change.conn_handle != s_conn || ble_gap_conn_find(s_conn, &d) != 0) break;
      const bool pairing = now_ms() < s_pairUntil;
      if (ev->enc_change.status != 0) {
        evlog("tether: the link was not secured (%d)%s", ev->enc_change.status,
              pairing ? "" : " - forget Display Plus on the iPhone and pair again");
        break;
      }
      if (pairing && d.sec_state.bonded) {
        if (s_havePeer && memcmp(s_peer, d.peer_id_addr.val, 6) != 0) {  // one iPhone: the earlier one goes
          ble_addr_t old = d.peer_id_addr;
          memcpy(old.val, s_peer, 6);
          for (uint8_t t = 0; t < 2; t++) { old.type = t; ble_store_util_delete_peer(&old); }
        }
        memcpy(s_peer, d.peer_id_addr.val, 6);
        s_havePeer = true;
        save_peer(true);
        s_pairUntil = 0;
        s_enc = true;
        evlog("tether: iPhone paired");
      } else if (s_havePeer && memcmp(s_peer, d.peer_id_addr.val, 6) == 0) {
        s_enc = true;
        s_calls = s_calls + 1;
        evlog("tether: iPhone answered (%d)", (int)s_calls);
        struct ble_gap_upd_params up;  // a relaxed link: it only has to exist
        memset(&up, 0, sizeof(up));
        up.itvl_min = 72;   // 90 ms
        up.itvl_max = 96;   // 120 ms
        up.supervision_timeout = 500;
        ble_gap_update_params(s_conn, &up);
      } else {  // somebody else's device: not while pairing is closed
        ble_store_util_delete_peer(&d.peer_id_addr);
        ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
      }
      break;
    }
    case BLE_GAP_EVENT_REPEAT_PAIRING: {  // the iPhone forgot us and pairs again
      if (now_ms() >= s_pairUntil) return BLE_GAP_REPEAT_PAIRING_IGNORE;
      struct ble_gap_conn_desc d;
      if (ble_gap_conn_find(ev->repeat_pairing.conn_handle, &d) == 0) ble_store_util_delete_peer(&d.peer_id_addr);
      return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
    default:
      break;
  }
  return 0;
}
static bool s_fastAdv = false;
static bool s_advMine = false;  // else the adverts are those of the link with Tab5s / StickS3s (dpc_server.h)
static void adv(bool want, bool fast) {
  if (!s_synced) return;
  bool act = ble_gap_adv_active();
  if (!act) s_advMine = false;
  // Stopping the others' adverts here left a lost StickS3 without a way back.
  if (act && s_advMine && (!want || fast != s_fastAdv)) {
    ble_gap_adv_stop();
    act = s_advMine = false;
  }
  if (!want || act || s_conn != BLE_HS_CONN_HANDLE_NONE) return;
  static const ble_uuid16_t U[] = {BLE_UUID16_INIT(0x1812)};
  struct ble_hs_adv_fields f;
  memset(&f, 0, sizeof(f));
  f.flags = (fast ? BLE_HS_ADV_F_DISC_GEN : 0) | BLE_HS_ADV_F_BREDR_UNSUP;
  f.appearance = LOOKS[s_look].code;
  f.appearance_is_present = 1;
  f.uuids16 = U;
  f.num_uuids16 = 1;
  f.uuids16_is_complete = 1;
  f.name = (const uint8_t *)NAME;
  f.name_len = (uint8_t)strlen(NAME);
  f.name_is_complete = 1;
  int rc = ble_gap_adv_set_fields(&f);
  struct ble_gap_adv_params p;
  memset(&p, 0, sizeof(p));
  p.conn_mode = BLE_GAP_CONN_MODE_UND;
  p.disc_mode = fast ? BLE_GAP_DISC_MODE_GEN : BLE_GAP_DISC_MODE_NON;  // listed on phones only while pairing
  p.itvl_min = fast ? 48 : 244;  // 30 ms while pairing, else 152.5 ms (one of the steps an iPhone listens for)
  p.itvl_max = fast ? 80 : 244;
  uint8_t own = 0;
  ble_hs_id_infer_auto(0, &own);
  if (rc == 0) rc = ble_gap_adv_start(own, nullptr, BLE_HS_FOREVER, &p, on_gap, nullptr);
  s_advMine = rc == 0;
  s_fastAdv = fast;
  static int lastRc = 0;
  if (rc != lastRc) {
    lastRc = rc;
    if (rc != 0) evlog("tether: adverts not started (%d)", rc);
  }
}

// An iPhone lets a device go that sends nothing for about 90 s, and then rests
// its hotspot; only its own settings page wakes that up again. So a tiny
// question goes to the phone every 20 s (a name lookup, about 80 bytes each way).
static void keep_alive(int64_t ms) {
  static int64_t at = 0, okAt = 0, toldAt = 0;
  static int fd = -1;
  static uint16_t id = 1;
  static char ip[16] = "";
  const char *now = bluetti_wifi_sta_ip();
  if (!bluetti_wifi_real() || strncmp(now, "172.20.10.", 10) != 0) {
    if (fd >= 0) { close(fd); fd = -1; }
    ip[0] = 0;
    return;
  }
  if (strcmp(ip, now) != 0) {  // a new join
    snprintf(ip, sizeof(ip), "%s", now);
    if (fd >= 0) { close(fd); fd = -1; }
    okAt = toldAt = ms;
    at = 0;
  }
  if (fd < 0) {
    fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) return;
    struct ifreq q = {};  // over the Wi-Fi itself: the cable and Bluetooth reach the same phone
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (sta && esp_netif_get_netif_impl_name(sta, q.ifr_name) == ESP_OK) setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &q, sizeof(q));
  }
  uint8_t r[256];
  while (recv(fd, r, sizeof(r), MSG_DONTWAIT) > 0) okAt = ms;
  if (at && ms - at < 20000) return;
  at = ms;
  if (ms - okAt > 90000 && ms - toldAt > 300000) {
    toldAt = ms;
    evlog("tether: joined, but the iPhone has not answered for %d s", (int)((ms - okAt) / 1000));
  }
  uint8_t q[29] = {0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 7, 'e', 'x', 'a', 'm', 'p', 'l', 'e', 3, 'c', 'o', 'm', 0, 0, 1, 0, 1};
  id++;
  q[0] = (uint8_t)(id >> 8);
  q[1] = (uint8_t)id;
  struct sockaddr_in to;
  memset(&to, 0, sizeof(to));
  to.sin_family = AF_INET;
  to.sin_port = htons(53);
  to.sin_addr.s_addr = inet_addr("172.20.10.1");
  sendto(fd, q, sizeof(q), MSG_DONTWAIT, (struct sockaddr *)&to, sizeof(to));
}

static void task(void *) {
  tether_state_t shown = TET_OFF;
  for (;;) {
    // about once a second; at once when a look has ended or the net went away
    const bool looking = bluetti_wifi_look_result() == -1, had = bluetti_wifi_real();
    for (int k = 0; k < 10; k++) {
      vTaskDelay(pdMS_TO_TICKS(100));
      if ((looking && bluetti_wifi_look_result() != -1) || (had && !bluetti_wifi_real())) break;
    }
    bluetti_wifi_way_tick();
    const int64_t ms = now_ms();
    // WI-FI CHOICE "hotspot mode": the same moving between home and hotspot, with
    // or without calling the iPhone. The phone network is the hotspot by definition.
    // Siri was just called with the owner's recorded voice: for 90 s the phone's Wi-Fi is
    // looked for every 3 s, whatever the choice says otherwise
    const bool voiceWin = bluetti_voice_at() && ms - bluetti_voice_at() < 90000 && bluetti_wifi_saved(1)[0];
    const bool wakes = bluetti_dongle_wakes();  // hands-free: Siri switches the sharing on and off as needed
    const bool mode4 = bluetti_wifi_mode() >= 4 || voiceWin || wakes;
    // The USB dongle links the iPhone over Bluetooth: the net goes that way (its
    // Wi-Fi hotspot sleeps and only wakes with the screen, so it is not waited for).
    // Wi-Fi is for home only: looked for every 30 s. The phone's Wi-Fi is taken only
    // when Bluetooth has not come up for 45 s, never with the choice "home only".
    const int wmode = bluetti_wifi_mode();
    const bool btWay = bluetti_dongle_way();
    static int lastMode = -1;
    if (wmode != lastMode) {  // another choice: look anew at once, home first
      lastMode = wmode;
      s_logic.btLooks = 3;
      s_logic.homeBad = 0;
      s_logic.t0 = 0;
    }
    static int64_t noBt = 0;
    if (!btWay || bluetti_net_is_bt()) noBt = ms;
    const bool smart = mode4 || btWay;
    // "phone only": off the home Wi-Fi. "phone first": as soon as the iPhone is linked.
    if (btWay && !s_pause && !bluetti_ble_is_quiet() && bluetti_wifi_real() && bluetti_wifi_slot() == 0 &&
        (wmode == 1 || (wmode == 3 && bluetti_bt_net_up()))) {
      evlog("tether: leaving the home Wi-Fi, the choice is phone %s", wmode == 1 ? "only" : "first");
      bluetti_wifi_hold(true);
    }
    if (s_on || smart) keep_alive(ms);
    const bool pairing = ms < s_pairUntil;
    const bool wifiWay = s_method == 1;
    uint16_t c = s_conn;
    // a link that does not get secured: a stranger, or keys that no longer match
    if (c != BLE_HS_CONN_HANDLE_NONE && !s_enc && ms - s_connAt > (pairing ? 60000 : 12000)) {
      ble_gap_terminate(c, BLE_ERR_REM_USER_CONN_TERM);
      continue;
    }
    const int hs = btWay ? 1 : mode4 ? (bluetti_wifi_saved(1)[0] ? 1 : -1) : bluetti_wifi_hotspot_slot();
    const bool online = bluetti_wifi_real();
    // Wi-Fi signal: a phone on our small network is the answer. It is remembered
    // after the network is taken down again (the phone needs its Wi-Fi back to
    // carry the hotspot).
    if (wifiWay && bluetti_wifi_signal_stations() > 0) {
      if (pairing) {
        if (!s_setupSeen) {
          s_setupSeen = true;
          s_sigKnown = true;
          save_i("sigk", 1);
          s_pairUntil = ms + 8000;  // the QR stays a moment, then the network goes down again
          evlog("tether: an iPhone joined the signal network (set up)");
        }
      } else if (!s_sigAnswer && !online) {
        s_sigAnswer = ms;
        s_calls = s_calls + 1;
        evlog("tether: iPhone came to the signal network (%d)", (int)s_calls);
      }
    }
    if (online || !wifiWay || pairing) s_sigAnswer = 0;
    const bool linked = wifiWay ? (s_sigAnswer != 0 && !pairing) : (c != BLE_HS_CONN_HANDLE_NONE && s_enc);
    const bool known = wifiWay ? (bool)s_sigKnown : (bool)s_havePeer;
    TetherIn in;
    in.ms = ms;
    const bool calls = s_on && known && (wifiWay || s_started);  // may call the iPhone
    in.on = (calls || smart) && hs >= 0 && !pairing && bluetti_wifi_available();  // at the start the radio takes a few seconds
    in.haveHome = hs >= 0 && bluetti_wifi_saved(1 - hs)[0] != 0 && !(wakes && wmode == 1) && !(btWay && (wmode == 1 || (wmode == 3 && (bluetti_net_is_bt() || ms - noBt < 45000))));
    in.quick = smart;
    const bool onUsb = bluetti_dongle_usb() && bluetti_bt_net_up();
    const bool wifiToo = bluetti_dongle_phone_order() && bluetti_wifi_saved(1)[0] && wmode != 0;  // the owner wants both joined
    const bool cable = onUsb && !wifiToo;  // the phone on USB-A: faster than its Wi-Fi, and our channel stays free
    if (cable && online && bluetti_wifi_slot() == hs && !s_pause) {
      evlog("tether: the phone hangs on the cable, its Wi-Fi is not needed");
      bluetti_wifi_hold(true);
    }
    in.noHs = cable || (!(onUsb && wifiToo) && btWay && wmode != 5 && (ms - noBt < 45000 || wmode == 0 || !bluetti_wifi_saved(1)[0]));
    if (voiceWin && !cable) in.noHs = false;
    // near home? Heard while on the hotspot (every 30 s) or while looking for it.
    static int64_t homeSeen = -1000000;
    static bool lastHs = false;
    if (online) lastHs = hs >= 0 && bluetti_wifi_slot() == hs;
    if (s_homeHeard) { s_homeHeard = false; homeSeen = ms; }
    if (s_logic.st == TS_LOOK_HOME && bluetti_wifi_look_result() == 1) homeSeen = ms;
    in.nearHome = in.haveHome && lastHs && ms - homeSeen < (wakes ? 45000 : 180000);  // Siri can bring the phone's back at once: no long wait for a weak home
    in.homeTrying = in.haveHome && !online && bluetti_wifi_slot() == 1 - hs && bluetti_wifi_joining();
    // The Bluetooth link carries the net. The phone's Wi-Fi hotspot is faster but not
    // always on the air: look at once, every 3 s in the first minute, then every 15 s.
    static int64_t btAt = 0;
    static bool btWas = false;
    const bool bt = bluetti_net_is_bt();
    in.bt = bt && smart;
    in.phoneNow = in.bt && !btWas;
    if (bt && !btWas) btAt = ms;
    btWas = bt;
    in.relook = !smart ? 60000 : !bt ? 10000 : in.noHs ? 30000 : ms - btAt < 90000 ? 3000 : bluetti_share_clients() > 0 ? 10000 : 15000;
    // (with sharing on it was 30 s: every look then went over all channels and the devices
    // dropped out. Now it is one channel, see look_channel(); nonchan 2026-12-24, 45 s to join)
    // Joining the phone's Wi-Fi next to its Bluetooth link often ends in "handshake
    // timed out" (2026-12-24: 88 times; it went well right after that link was gone).
    if (voiceWin) { in.relook = wakes ? 1000 : 3000; in.hsNow = wakes; }
    static int64_t lostAt = ms;  // the start counts as a loss
    static bool wasOn = false, lostPhone = false;
    if (wasOn && !online) {
      lostAt = ms;
      lostPhone = lastHs;
      if (wakes) evlog("tether: the %s Wi-Fi is lost - looking for both, then Siri", lastHs ? "phone's" : "home");
    }
    wasOn = online;
    if (wakes && !in.noHs && lostAt && ms - lostAt < 120000) in.relook = 2000;
    static int joinFails = 0;
    static bool wasTry = false;
    static int64_t trickAt = -10000000, trickJoin = 0;
    if (online) joinFails = 0;
    if (joinFails >= 2 && in.bt && !in.noHs) { in.relook = 60000; in.homeEvery = 1; }  // it only disturbs the Bluetooth link
    static int64_t seenJoin = -100000;
    if (smart && hs >= 0 && !in.noHs && !online && bluetti_wifi_seen(hs, 6) && ms - seenJoin > 20000) {
      // another search (the Wi-Fi screen's) has just heard the phone
      if (s_pause) {  // that screen: join without a look of our own, its list stays
        if (!bluetti_wifi_scanning() && !(in.haveHome && bluetti_wifi_seen(1 - hs, 6))) {
          seenJoin = ms;
          evlog("tether: the search on the Wi-Fi screen heard the phone - joining");
          bluetti_wifi_join(hs);
        }
      } else if (s_logic.st == TS_CALL) { seenJoin = ms; in.relook = 0; in.homeEvery = 1000000; }
    }
    static bool btTold = true;
    if (in.phoneNow && !in.noHs) btTold = false;
    if (!btTold && ms - btAt > 60000) {
      btTold = true;
      if (bt && !online) evlog("tether: 60 s after the Bluetooth link the phone's Wi-Fi is not on the air");
    }

    bluetti_wifi_near_home(in.on && in.nearHome && !bluetti_net_is_bt());
    in.paused = s_pause || bluetti_ble_is_quiet();
    in.online = online;
    bluetti_wifi_auto_pref(in.on && !in.paused && in.haveHome ? 1 - hs : -1);
    in.linked = linked;
    in.scan = bluetti_wifi_look_result();
    // a home network that is only just heard cannot be joined: not worth 25 s of trying
    if (smart && in.scan == 1 && s_logic.st == TS_LOOK_HOME && bluetti_wifi_look_rssi() < -84) in.scan = 0;
    {  // calling Siri by itself, and what came of it
      static VoiceLogic vl;
      const bool hfr = bluetti_dongle_hfree_ready();  // works with the sharing switched off too
      static bool mine = false;
      vl.wait = !hfr ? 45000 : lostPhone ? 8000 : 12000;  // it was just there: the usual return has had its chance by then
      vl.on = hfr;
      static OffLogic ol;
      static OffCheck oc;
      static bool olInit = false, byHand = false;
      if (!olInit) { olInit = true; ol.due = bluetti_voice_due(); }
      const bool other = bluetti_dpc_siri_other();  // another linked Tab5 speaks to Siri
      const bool offOn = hfr && bluetti_voice_home_off() && !other;
      const bool onPhone = online && bluetti_wifi_slot() == 1, siriOn = mine && bluetti_dongle_siri_state() == 3;
      if ((onPhone || siriOn) && !oc.active()) { if (!ol.due) bluetti_voice_set_due(true); ol.used(); }
      const bool onHome = online && bluetti_wifi_slot() == 0 && strncmp(bluetti_wifi_ip(), "172.20.10.", 10) != 0;
      if (s_offReq) {  // the button. At home the outcome is looked at, elsewhere it is only asked
        s_offReq = false;
        if (!oc.active() && !bluetti_dongle_siri_busy()) {
          if (onHome && hfr) { byHand = true; mine = false; oc.start(ms, bluetti_dongle_probe_known()); }
          else bluetti_dongle_siri(false, true);
        }
      }
      if (!oc.active() && ol.step(ms, onHome && !cable, offOn && !bluetti_dongle_siri_busy() && !in.paused && bluetti_ota_state() != OTA_UPDATING)) {
        evlog("tether: the home Wi-Fi holds: sharing off (try %d)", ol.tries);
        byHand = mine = false;
        oc.start(ms, bluetti_dongle_probe_known());
      }
      if (oc.active()) {
        OffCheck::Act act;
        const int sr = bluetti_dongle_siri_busy() ? -1 : bluetti_dongle_siri_state();
        const OffCheck::Verdict v = oc.step(ms, onHome, sr, bluetti_wifi_look_result(), oc.st >= OffCheck::LOOKING && bluetti_wifi_seen(1, 2),
                                            (OffCheck::Pr)bluetti_dongle_probe_result(), bluetti_dongle_probe_known(), act);
        if (act == OffCheck::SIRI) bluetti_dongle_siri(!byHand || oc.asked > 1, true);
        else if (act == OffCheck::LOOK) bluetti_wifi_look(1);
        else if (act == OffCheck::PROBE) bluetti_dongle_probe();
        const char *const way = oc.heard ? "its Wi-Fi is heard" : "its net over Bluetooth is given";
        if (v == OffCheck::V_OFF) evlog("sharing check: オフ確認 (request %d) Wi-Fi not heard, net over Bluetooth refused", oc.asked);
        else if (v == OffCheck::V_ON_AGAIN) evlog("sharing check: まだオン (request %d) %s - asking again", oc.asked, way);
        else if (v == OffCheck::V_ON) evlog("sharing check: まだオン (request %d) %s - no more tries", oc.asked, way);
        else if (v == OffCheck::V_UNKNOWN) evlog("sharing check: 不明 (request %d) %s", oc.asked, !onHome ? "the home Wi-Fi went away" : oc.siriRes >= 5 ? "the iPhone was not reached again" :
                                                 oc.pr == OffCheck::P_CLOSED ? "Wi-Fi not heard, but this pairing never got the net" : "Wi-Fi not heard, no clear answer over Bluetooth");
        else if (v == OffCheck::V_NOT_ASKED) evlog("sharing check: 不明 (not asked) %s", !onHome ? "the home Wi-Fi went away" : oc.siriRes == 6 ? "in a call" : "the iPhone is not near");
        if (v == OffCheck::V_NOT_ASKED) { if (!byHand) ol.away(ms); }
        else if (v != OffCheck::V_NONE && v != OffCheck::V_ON_AGAIN) { ol.done(); bluetti_voice_set_due(false); }
      }
      if (mine) {  // how that call went
        const int r = bluetti_dongle_siri_state();
        if (r == 5) { mine = false; vl.away(ms); }
        else if (r == 3 && bluetti_dongle_siri_busy()) {}  // called, but not yet through
        else if (r == 4 && bluetti_dongle_siri_elsewhere()) {
          // CarPlay or the car audio holds the iPhone's sound. In the getting-in window (a loud sound set
          // vl.rushTo) keep trying every few seconds, to catch the moment before CarPlay has fully started;
          // outside it, leave the iPhone alone and let it come round again in 10 minutes (nonchan 2026-12-26).
          mine = false;
          if (ms < vl.rushTo) { vl.rest = ms + 5000; evlog("siri: CarPlay/car audio has the iPhone - trying again in 5 s"); }
          else { vl.here(); vl.rest = ms + 600000; evlog("siri: CarPlay or the car audio has the iPhone - by itself again in 10 min"); }
        }
        else if (r == 6) { mine = false; vl.calls = 0; vl.rest = ms + 60000; }
        else if (r == 3 || r == 4 || r == 0) { mine = false; vl.here(); }
      }
      if (hfr && !online && vl.awayAt) {  // the owner is away: a loud sound tells that somebody is back
        static int64_t heardAt = 0;
        int64_t la = 0;
        const int loud = bluetti_mic_loud(&la);
        la /= 1000;
        if (loud && la > ms - 3000 && la > vl.awayAt && la - heardAt > 60000) {
          heardAt = la;
          vl.bang(ms);
          bluetti_dongle_rush(180);
          evlog("siri: a loud sound (%d) at the car - the iPhone is called without a pause for 3 min", loud);
        }
      }
      const bool want = bluetti_voice_auto() && !other && (bt || hfr || bluetti_voice_have()) && bluetti_wifi_saved(1)[0] && wmode != 0 && !online && !cable && !in.paused &&
                        !in.nearHome && !in.homeTrying && !(btWay && !bt) && !bluetti_wifi_seen(1, 10) && bluetti_ota_state() != OTA_UPDATING;
      if (vl.step(ms, want, online, in.phoneNow, !bluetti_voice_auto() || (!hfr && bluetti_voice_quiet()))) { if (bt || hfr) { bluetti_dongle_siri(true); mine = hfr; } else bluetti_voice_play("by itself, no Wi-Fi of the phone"); }
      static int64_t told = 0, heard = 0;
      const int64_t va = bluetti_voice_at();
      if (va && told != va) {
        if (!heard && bluetti_wifi_seen(1, 3)) { heard = ms; evlog("voice: the phone's Wi-Fi was heard %d s after the call", (int)((ms - va) / 1000)); }
        if (online && bluetti_wifi_slot() == 1) { told = va; heard = 0; evlog("voice: on the phone's Wi-Fi %d s after the call", (int)((ms - va) / 1000)); }
        else if (ms - va > 100000) { told = va; evlog("voice: 100 s after the call the phone's Wi-Fi is %s", heard ? "heard but not joined" : "not on the air"); heard = 0; }
      }
    }
    TetherOut o = s_logic.step(in);
    if (!calls) o.adv = false;
    {  // how looking for the phone's Wi-Fi goes, for the log
      static int64_t hsAt = 0, toldAt = 0;
      static int misses = 0;
      if (hsAt && (o.act != TA_NONE || s_logic.st != TS_LOOK_HS)) {
        if (o.act == TA_JOIN_HS) {
          evlog("tether: the phone's Wi-Fi is there (rssi %d) after %d looks without it - joining", bluetti_wifi_look_rssi(), misses);
          misses = 0;
        } else if (++misses == 1 || misses == 5 || ms - toldAt > 300000) {
          toldAt = ms;
          evlog("tether: the phone's Wi-Fi was not heard, look %d (%d ms)", misses, (int)(ms - hsAt));
        }
        hsAt = 0;
      }
      if (o.act == TA_LOOK_HS) hsAt = ms;
      if (online) misses = 0;
    }
    // the net goes over Bluetooth: no more tries for the phone's Wi-Fi in the background
    if (in.on && !in.paused && in.noHs && !online && s_logic.st == TS_CALL) bluetti_wifi_rest();
    switch (o.act) {
      case TA_LOOK_HOME: bluetti_wifi_hold(true); bluetti_wifi_look(1 - hs, o.quick); break;
      case TA_LOOK_HS: bluetti_wifi_hold(true); bluetti_wifi_look(hs, o.quick); break;
      case TA_JOIN_HOME: bluetti_wifi_hold(true); bluetti_wifi_join(1 - hs); break;
      case TA_JOIN_HS: bluetti_wifi_hold(true); bluetti_wifi_join(hs); break;
      case TA_RELEASE: bluetti_wifi_hold(false); break;
      default: break;
    }
    if (o.drop && c != BLE_HS_CONN_HANDLE_NONE && !pairing) ble_gap_terminate(c, BLE_ERR_REM_USER_CONN_TERM);
    if (o.drop) s_sigAnswer = 0;
    // On the hotspot with the home network saved: look for home every 30 s and
    // go back as soon as it is usable, also from the car outside (a weak signal
    // must be there twice in a row). If home was joined and lost again within
    // 3 minutes it is too weak here: leave it alone for 10 minutes.
    {
      static int64_t backAt = 0, wentAt = 0, restUntil = 0, heardAt = 0, tellAt = 0;
      static int looks = 0, heard = 0, bestR = -127, hung = 0;
      static bool wasHome = false;
      static bool backLook = false;
      static int weak = 0;
      const bool onHs = in.on && !in.paused && online && in.haveHome && bluetti_wifi_slot() == hs;
      if (wentAt && online && bluetti_wifi_slot() == 1 - hs) wasHome = true;
      if (onHs && wentAt) {
        if (ms - wentAt < 180000) restUntil = ms + (wasHome ? 180000 : 45000);  // too weak here: only when it is strong
        wentAt = 0;
        wasHome = false;
      }
      if (onHs && s_goHome) {  // the button: no conditions
        s_goHome = false;
        backLook = false;
        weak = 0;
        restUntil = 0;
        wentAt = ms;
        s_homeHeard = true;  // the person says so
        evlog("tether: to the other saved network (button)");
        bluetti_wifi_join(1 - hs);
      } else if (onHs) {
        if (!backLook && ms - backAt > 10000) {  // one short channel each while devices are joined
          backAt = ms;
          backLook = true;
          bluetti_wifi_look(1 - hs);
        } else if (backLook && bluetti_wifi_look_result() == -1 && ms - backAt > 14000) {
          backLook = false;  // the end of that search was never told: it used to wait for it forever
          hung++;
        } else if (backLook && bluetti_wifi_look_result() != -1) {
          backLook = false;
          looks++;
          const int rssi = bluetti_wifi_look_result() == 1 ? bluetti_wifi_look_rssi() : -127;
          if (rssi > -127) s_homeHeard = true;
          if (rssi > -127) { heard++; if (rssi > bestR) bestR = rssi; }
          // with devices joined only one channel is heard at a time: a turn on another says nothing
          if (ms - heardAt > 60000) weak = 0;
          if (rssi >= -82) { weak++; heardAt = ms; }
          if (!tellAt) tellAt = ms;
          if (ms - tellAt > 300000) {
            evlog("tether: on the phone's Wi-Fi: home heard %d of %d looks, best %d dBm, %d hung%s", heard, looks, bestR, hung, ms < restUntil ? ", resting after a weak try" : "");
            tellAt = ms;
            looks = heard = hung = 0;
            bestR = -127;
          }
          if (ms < restUntil ? rssi >= -62 : rssi >= -70 || weak >= 2) {
            weak = 0;
            wentAt = ms;
            evlog("tether: the other saved network is here (rssi %d) - leaving the hotspot", rssi);
            bluetti_wifi_join(1 - hs);
          }
        }
      } else {
        backLook = false;
        s_goHome = false;
      }
      s_onHs = onHs;
    }
    {
      const bool tr = s_logic.st == TS_TRY_HS;
      bluetti_ble_scan_rest(tr && !online);  // the air for the join
      bluetti_dongle_scan_rest(tr && !online);
      if (wasTry && !tr) {
        if (online) {
          if (trickAt > 0 && ms - trickAt < 45000) {
            evlog("tether: joined the phone's Wi-Fi without its Bluetooth link - linking that again");
            bluetti_dongle_pause(4);
          }
        } else if (++joinFails, in.bt && btWay && in.on && !in.paused && ms - trickAt > 1800000) {
          // once per half hour: let the Bluetooth link go, join, link again
          trickAt = ms;
          trickJoin = ms + 2500;
          bluetti_dongle_pause(35);
          s_logic.go(TS_TRY_HS, ms);
          evlog("tether: the phone's Wi-Fi does not let us in - trying it without the Bluetooth link");
        } else {
          evlog("tether: not joined to the phone's Wi-Fi (%d)", joinFails);
        }
      }
      if (trickJoin && ms >= trickJoin) {
        trickJoin = 0;
        if (s_logic.st == TS_TRY_HS && !online) bluetti_wifi_join(hs);
      }
      wasTry = s_logic.st == TS_TRY_HS;
    }
    bool want = pairing ? (wifiWay || c == BLE_HS_CONN_HANDLE_NONE) : o.adv;
    bool room = true;
    if (wifiWay) {
      // up while calling; 5 s after the phone came it goes down again, before the join starts
      bool up = pairing ? true : (o.adv || (s_sigAnswer != 0 && ms - s_sigAnswer < 5000));
      if (up) signal_make();
      s_sigFail = up && !bluetti_wifi_signal(true, s_sigName, s_sigPass);
      if (!up) bluetti_wifi_signal(false, nullptr, nullptr);
      if (s_started) adv(false, false);
    } else {
      bluetti_wifi_signal(false, nullptr, nullptr);
      room = bluetti_ble_free_links() >= 1;
      if (s_started) adv(want && room, pairing);
    }

    tether_state_t st;
    if (!s_on) st = TET_OFF;
    else if (!wifiWay && !s_started) st = TET_RESTART;
    else if (wifiWay && s_sigFail) st = TET_NO_SIGNAL;
    else if (pairing) st = TET_PAIRING;
    else if (!known) st = TET_UNPAIRED;
    else if (hs < 0) st = TET_NO_HS;
    else if (online) st = TET_ONLINE;
    else if (linked) st = TET_LINKED;
    else if (want && !room) st = TET_NO_LINK;
    else if (want) st = TET_CALLING;
    else st = TET_LOOKING;
    s_state = st;
    if (st != shown) {
      static const char *const N[] = {"off", "restart", "not paired", "pairing", "hotspot network not known yet", "online",
                                      "looking for the networks", "calling the iPhone", "no Bluetooth link free",
                                      "iPhone answered - waiting for its hotspot", "signal network did not start"};
      if (st != TET_ONLINE || shown >= TET_LOOKING) evlog("tether: %s", N[st]);
      shown = st;
    }
  }
}

// ---------------- API ----------------
static void start_task() {
  if (s_task) return;
  s_task = true;
  xTaskCreate(task, "tether", 6144, nullptr, 1, nullptr);
}
void bluetti_tether_setup(void) {
  load();
  if (!s_on) return;
  start_task();
  if (s_method != 0) return;  // the Wi-Fi way needs nothing from Bluetooth
  ble_svc_gap_init();
  ble_svc_gatt_init();
  ble_svc_gap_device_name_set(NAME);
  ble_svc_gap_device_appearance_set(LOOKS[s_look].code);
  if (!add_services()) return;
  // keys of the paired iPhone are kept (NVS), so it is recognised after a restart
  ble_store_config_init();
  ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
  ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
  ble_hs_cfg.sm_bonding = 1;
  ble_hs_cfg.sm_mitm = 0;
  ble_hs_cfg.sm_sc = 1;
  ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
  ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
  s_started = true;
  s_state = s_havePeer ? TET_LOOKING : TET_UNPAIRED;
  ESP_LOGI(T, "hotspot helper on (%s)", s_havePeer ? "paired" : "not paired");
}
void bluetti_tether_synced(void) { s_synced = true; }
bool bluetti_tether_enabled(void) { return s_on; }
bool bluetti_tether_started(void) { return s_started; }
void bluetti_tether_set_enabled(bool on) {
  s_on = on;
  nvs_handle_t h;
  if (nvs_open("tether", NVS_READWRITE, &h) == ESP_OK) {
    nvs_set_i32(h, "on", on ? 1 : 0);
    nvs_commit(h);
    nvs_close(h);
  }
  if (!on) s_pairUntil = 0;
  if (on) start_task();  // the Wi-Fi way works at once; Bluetooth after a restart
  if (!s_task) s_state = TET_OFF;
}
void bluetti_tether_pair_start(void) {
  if (!s_on) return;
  if (s_method == 1) {
    s_sigAnswer = 0;
    s_setupSeen = false;
    s_pairUntil = now_ms() + 180000;
  } else if (s_started) {
    s_pairUntil = now_ms() + 120000;
  }
}
int bluetti_tether_pair_left(void) {
  int64_t l = s_pairUntil - now_ms();
  return l > 0 ? (int)(l / 1000) + 1 : 0;
}
bool bluetti_tether_paired(void) { return s_method == 1 ? (bool)s_sigKnown : (bool)s_havePeer; }
int bluetti_tether_method(void) { return s_method; }
void bluetti_tether_set_method(int m) {
  m = m == 1 ? 1 : 0;
  if (m == s_method) return;
  s_pairUntil = 0;
  s_sigAnswer = 0;
  s_method = m;
  save_i("how", m);
  if (m == 1 && s_conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
}
int bluetti_tether_look(void) { return s_look; }
int bluetti_tether_look_count(void) { return NLOOKS; }
const char *bluetti_tether_look_name(int i) { return (i >= 0 && i < NLOOKS) ? LOOKS[i].name : ""; }
void bluetti_tether_set_look(int i) {
  if (i < 0 || i >= NLOOKS || i == s_look) return;
  s_look = i;
  save_i("look", i);
  bluetti_tether_forget();  // the iPhone remembers the old kind: pair again
  if (s_started) {
    ble_svc_gap_device_appearance_set(LOOKS[i].code);
    if (s_advMine && ble_gap_adv_active()) ble_gap_adv_stop();
  }
  evlog("tether: shown as %s", LOOKS[i].name);
}
const char *bluetti_tether_signal_name(void) {
  signal_make();
  return s_sigName;
}
void bluetti_tether_signal_qr(char *out, int n) {
  signal_make();
  snprintf(out, n, "WIFI:T:WPA;S:%s;P:%s;;", s_sigName, s_sigPass);
}
void bluetti_tether_forget(void) {
  if (s_method == 1) {
    if (!s_sigKnown) return;
    s_sigKnown = false;
    save_i("sigk", 0);
    // a new name and password: the old ones stop working
    s_sigName[0] = 0;
    s_sigPass[0] = 0;
    bluetti_wifi_signal(false, nullptr, nullptr);
    signal_make();
    evlog("tether: signal network renewed");
    return;
  }
  if (!s_havePeer) return;
  s_havePeer = false;
  save_peer(false);
  if (s_started) {
    ble_addr_t a;
    memcpy(a.val, s_peer, 6);
    for (uint8_t t = 0; t < 2; t++) { a.type = t; ble_store_util_delete_peer(&a); }
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
  }
  evlog("tether: iPhone forgotten");
}
void bluetti_tether_pause(bool on) {  // called about once a second
  s_pause = on;
  if (bluetti_wifi_mode() >= 4 || bluetti_dongle_way() || ((bluetti_voice_auto() || bluetti_voice_home_off()) && bluetti_dongle_hfree())) start_task();
}
bool bluetti_tether_on_hotspot(void) { return s_onHs; }
void bluetti_tether_go_home(void) { s_goHome = true; }
void bluetti_tether_share_off(void) { s_offReq = true; start_task(); }
tether_state_t bluetti_tether_state(void) { return s_state; }
int bluetti_tether_calls(void) { return s_calls; }
int bluetti_tether_links(void) { return s_conn != BLE_HS_CONN_HANDLE_NONE ? 1 : 0; }
