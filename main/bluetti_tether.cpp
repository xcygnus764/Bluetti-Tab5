#include "bluetti_tether.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "bluetti_ble.h"
#include "bluetti_wifi.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "nvs.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "tether_logic.h"

extern "C" void ble_store_config_init(void);
extern "C" void ui_event(int unit, const char *text, const char *src);

static const char *T = "tether";
#define NAME "Display Plus"

static bool s_on = false;       // the switch (NVS)
static bool s_started = false;  // services registered at this start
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
  if (nvs_get_i32(h, "on", &v) == ESP_OK) s_on = v == 1;
  size_t n = sizeof(s_peer);
  s_havePeer = nvs_get_blob(h, "peer", s_peer, &n) == ESP_OK && n == sizeof(s_peer);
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
static void adv(bool want, bool fast) {
  if (!s_synced) return;
  bool act = ble_gap_adv_active();
  if (act && (!want || fast != s_fastAdv)) {
    ble_gap_adv_stop();
    act = false;
  }
  if (!want || act || s_conn != BLE_HS_CONN_HANDLE_NONE) return;
  static const ble_uuid16_t U[] = {BLE_UUID16_INIT(0x1812)};
  struct ble_hs_adv_fields f;
  memset(&f, 0, sizeof(f));
  f.flags = (fast ? BLE_HS_ADV_F_DISC_GEN : 0) | BLE_HS_ADV_F_BREDR_UNSUP;
  f.appearance = 0x03C0;  // generic HID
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
  s_fastAdv = fast;
  static int lastRc = 0;
  if (rc != lastRc) {
    lastRc = rc;
    if (rc != 0) evlog("tether: adverts not started (%d)", rc);
  }
}

static void task(void *) {
  tether_state_t shown = TET_OFF;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(1000));
    const int64_t ms = now_ms();
    const bool pairing = ms < s_pairUntil;
    uint16_t c = s_conn;
    // a link that does not get secured: a stranger, or keys that no longer match
    if (c != BLE_HS_CONN_HANDLE_NONE && !s_enc && ms - s_connAt > (pairing ? 60000 : 12000)) {
      ble_gap_terminate(c, BLE_ERR_REM_USER_CONN_TERM);
      continue;
    }
    const int hs = bluetti_wifi_hotspot_slot();
    const bool online = bluetti_wifi_state() == BW_CONNECTED;
    const bool linked = c != BLE_HS_CONN_HANDLE_NONE && s_enc;
    TetherIn in;
    in.ms = ms;
    in.on = s_on && s_havePeer && hs >= 0 && !pairing;
    in.paused = s_pause || bluetti_ble_is_quiet();
    in.haveHome = hs >= 0 && bluetti_wifi_saved(1 - hs)[0] != 0;
    in.online = online;
    in.linked = linked;
    in.scan = bluetti_wifi_look_result();
    TetherOut o = s_logic.step(in);
    switch (o.act) {
      case TA_LOOK_HOME: bluetti_wifi_hold(true); bluetti_wifi_look(1 - hs); break;
      case TA_LOOK_HS: bluetti_wifi_hold(true); bluetti_wifi_look(hs); break;
      case TA_JOIN_HOME: bluetti_wifi_hold(true); bluetti_wifi_join(1 - hs); break;
      case TA_JOIN_HS: bluetti_wifi_hold(true); bluetti_wifi_join(hs); break;
      case TA_RELEASE: bluetti_wifi_hold(false); break;
      default: break;
    }
    if (o.drop && c != BLE_HS_CONN_HANDLE_NONE && !pairing) ble_gap_terminate(c, BLE_ERR_REM_USER_CONN_TERM);
    // On the hotspot with the home network saved: look for home once a minute
    // and go back when it is there with a good signal, or the Tab5 would stay
    // on the phone's data at home.
    {
      static int64_t backAt = 0;
      static bool backLook = false;
      if (in.on && !in.paused && online && in.haveHome && bluetti_wifi_slot() == hs) {
        if (!backLook && ms - backAt > 60000) {
          backAt = ms;
          backLook = true;
          bluetti_wifi_look(1 - hs);
        } else if (backLook && bluetti_wifi_look_result() != -1) {
          backLook = false;
          if (bluetti_wifi_look_result() == 1 && bluetti_wifi_look_rssi() >= -70) {
            evlog("tether: the other saved network is here (rssi %d) - leaving the hotspot", bluetti_wifi_look_rssi());
            bluetti_wifi_join(1 - hs);
          }
        }
      } else {
        backLook = false;
      }
    }
    bool want = pairing ? c == BLE_HS_CONN_HANDLE_NONE : o.adv;
    const bool room = bluetti_ble_free_links() >= 1;
    adv(want && room, pairing);

    tether_state_t st;
    if (!s_on) st = TET_OFF;
    else if (pairing) st = TET_PAIRING;
    else if (!s_havePeer) st = TET_UNPAIRED;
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
                                      "iPhone answered - waiting for its hotspot"};
      if (st != TET_ONLINE || shown >= TET_LOOKING) evlog("tether: %s", N[st]);
      shown = st;
    }
  }
}

// ---------------- API ----------------
void bluetti_tether_setup(void) {
  load();
  if (!s_on) return;
  ble_svc_gap_init();
  ble_svc_gatt_init();
  ble_svc_gap_device_name_set(NAME);
  ble_svc_gap_device_appearance_set(0x03C0);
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
  xTaskCreate(task, "tether", 6144, nullptr, 1, nullptr);
  ESP_LOGI(T, "hotspot helper on (%s)", s_havePeer ? "paired" : "not paired");
}
void bluetti_tether_synced(void) { s_synced = true; }
bool bluetti_tether_enabled(void) { return s_on; }
void bluetti_tether_set_enabled(bool on) {
  s_on = on;
  nvs_handle_t h;
  if (nvs_open("tether", NVS_READWRITE, &h) == ESP_OK) {
    nvs_set_i32(h, "on", on ? 1 : 0);
    nvs_commit(h);
    nvs_close(h);
  }
  if (!on) s_pairUntil = 0;
  if (!s_started) s_state = on ? TET_RESTART : TET_OFF;
}
void bluetti_tether_pair_start(void) {
  if (s_started && s_on) s_pairUntil = now_ms() + 120000;
}
int bluetti_tether_pair_left(void) {
  int64_t l = s_pairUntil - now_ms();
  return l > 0 ? (int)(l / 1000) + 1 : 0;
}
bool bluetti_tether_paired(void) { return s_havePeer; }
void bluetti_tether_forget(void) {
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
void bluetti_tether_pause(bool on) { s_pause = on; }
tether_state_t bluetti_tether_state(void) { return s_state; }
int bluetti_tether_calls(void) { return s_calls; }
int bluetti_tether_links(void) { return s_conn != BLE_HS_CONN_HANDLE_NONE ? 1 : 0; }
