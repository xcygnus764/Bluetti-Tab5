// Standalone CoreS3s looked after by the Tab5 (see bluetti_dpc.h).
#include "bluetti_dpc.h"
#include <time.h>
#include "bluetti_ble.h"
#include "bluetti_wifi.h"
#include "bluetti_web.h"
#include "bluetti_logsend.h"
#include "peer_logic.h"

#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cstdarg>
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "nvs.h"
#include "mdns.h"
#include "mbedtls/md.h"
#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_uuid.h"

static const char *TAG = "dpc";

// from bluetti_ble.cpp: one extra link at a time, BLUETTI stations first
bool bluetti_ble_ext_connect(const ble_addr_t *addr, ble_gap_event_fn *cb, void *arg);
void bluetti_ble_ext_done(bool connecting_done);
extern "C" void ui_event(int unit, const char *text, const char *src);
static void evlog(const char *fmt, ...) {
  char b[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof(b), fmt, ap);
  va_end(ap);
  ui_event(-1, b, "");
}

DRAM_ATTR static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile unsigned s_sig = 1;
static void bump() { s_sig = s_sig + 1; }

// 8c3e0001-5d2a-4b1e-9f6a-0d1f2e3c4b5a and its characteristics ...0002 to ...0005
#define DPC_UUID(n) BLE_UUID128_INIT(0x5a, 0x4b, 0x3c, 0x2e, 0x1f, 0x0d, 0x6a, 0x9f, 0x1e, 0x4b, 0x2a, 0x5d, n, 0x00, 0x3e, 0x8c)
static const ble_uuid128_t U_SVC = DPC_UUID(0x01);
static const ble_uuid128_t U_DATA = DPC_UUID(0x02);
static const ble_uuid128_t U_STATE = DPC_UUID(0x03);
static const ble_uuid128_t U_REQ = DPC_UUID(0x04);
static const ble_uuid128_t U_RSP = DPC_UUID(0x05);

#define RX_MAX 4096
#define NM(g) ((g).tab ? "Tab5" : "CoreS3")
struct Reg {
  bool tab;      // another Tab5 (else a standalone CoreS3)
  bool siri;     // ... that could call Siri by itself
  int tabNo;     // ... and its number
  char id[8];
  int num;       // child number, 0 = registered before numbers existed
  char key[33];  // 32 hex
  // what is shown
  dpc_net_t net;
  char ip[20];
  char ver[24];
  int64_t seenAt;  // last good answer (either way)
  int nu;
  dpc_unit_t u[DPC_UNITS];
  // Bluetooth link
  uint16_t conn;
  bool linking;
  int64_t lastTry;
  uint16_t mtu, hReq, hRsp, s0, s1;
  char nonce[20];
  uint32_t seq;
  int64_t viaAt;  // last told that this Tab5 passes on its logs and clock (0 = not yet)
  bool via;       // it knows that request (CoreS3 2026-12-23j on): its Wi-Fi rests while linked
  bool toldUrl;  // told it where this Tab5's page is (for its own page's link)
  bool waiting;
  int kind;  // 0 units, 1 switch
  int64_t sentAt, polledAt;
  int rxn;
  char rx[RX_MAX];
};
static Reg *s_reg = nullptr;  // in PSRAM
static volatile bool s_saveWant = false;
static int s_nreg = 0;

static bool hasKey(const Reg &r) { return strlen(r.key) == 32 && r.num > 0; }

// ---------------- the list (NVS "dpc" / "ids2": "E483DC:1:<key>,...") ----------------
static void saveList() {
  char b[DPC_MAX * 48 + 4] = {0};
  for (int k = 0; k < s_nreg; k++) {
    char e[48];
    snprintf(e, sizeof(e), "%s%s:%d:%s%s", k ? "," : "", s_reg[k].id, s_reg[k].num, s_reg[k].key, s_reg[k].tab ? ":T" : "");
    strcat(b, e);
  }
  nvs_handle_t h;
  if (nvs_open("dpc", NVS_READWRITE, &h) == ESP_OK) {
    nvs_set_str(h, "ids2", b);
    nvs_commit(h);
    nvs_close(h);
  }
}
static void resetReg(Reg &r) {
  memset(&r, 0, sizeof(Reg));
  r.conn = BLE_HS_CONN_HANDLE_NONE;
  r.mtu = 23;
}
static void loadList() {
  char b[DPC_MAX * 48 + 4] = {0};
  size_t n = sizeof(b);
  nvs_handle_t h;
  if (nvs_open("dpc", NVS_READONLY, &h) != ESP_OK) return;
  bool v2 = nvs_get_str(h, "ids2", b, &n) == ESP_OK;
  if (!v2) {  // the first beta kept ids only: they need pairing again
    n = sizeof(b);
    if (nvs_get_str(h, "ids", b, &n) != ESP_OK) b[0] = 0;
  }
  nvs_close(h);
  s_nreg = 0;
  for (char *p = b; *p && s_nreg < DPC_MAX;) {
    char *e = strchr(p, ',');
    if (e) *e = 0;
    Reg &r = s_reg[s_nreg];
    resetReg(r);
    char key[40] = {0};
    int num = 0;
    char id[8] = {0};
    if (v2 && sscanf(p, "%6[0-9A-F]:%d:%39[0-9a-fA-F]", id, &num, key) >= 2) {
      const size_t pl = strlen(p);
      r.tab = pl > 2 && !strcmp(p + pl - 2, ":T");
      snprintf(r.id, sizeof(r.id), "%s", id);
      r.num = num;
      snprintf(r.key, sizeof(r.key), "%s", key);
      s_nreg++;
    } else if (!v2 && strlen(p) == 6) {
      snprintf(r.id, sizeof(r.id), "%s", p);
      s_nreg++;
    }
    if (!e) break;
    p = e + 1;
  }
}
static int regOf(const char *id) {
  for (int k = 0; k < s_nreg; k++)
    if (!strcmp(s_reg[k].id, id)) return k;
  return -1;
}

int bluetti_dpc_count(void) { return s_nreg; }
// "C1" a CoreS3 by its child number, "T2" another Tab5 by its own number
const char *bluetti_dpc_tag(int k) {
  static char t[4][8];
  static int w = 0;
  char *o = t[w = (w + 1) & 3];
  if (k < 0 || k >= s_nreg) snprintf(o, 8, "?");
  else if (s_reg[k].tab) snprintf(o, 8, "T%d", s_reg[k].tabNo ? s_reg[k].tabNo : s_reg[k].num);
  else snprintf(o, 8, "C%d", s_reg[k].num);
  return o;
}
bool bluetti_dpc_is_tab(int k) { return k >= 0 && k < s_nreg && s_reg[k].tab; }
const char *bluetti_dpc_id(int k) { return (k >= 0 && k < s_nreg) ? s_reg[k].id : ""; }
int bluetti_dpc_num(int k) { return (k >= 0 && k < s_nreg) ? s_reg[k].num : 0; }
dpc_net_t bluetti_dpc_net(int k) {
  if (k < 0 || k >= s_nreg) return DPC_NET_UNSEEN;
  if (!hasKey(s_reg[k])) return DPC_NET_REPAIR;
  return s_reg[k].net;
}
const char *bluetti_dpc_ip(int k) { return (k >= 0 && k < s_nreg) ? s_reg[k].ip : ""; }
const char *bluetti_dpc_version(int k) { return (k >= 0 && k < s_nreg) ? s_reg[k].ver : ""; }
int bluetti_dpc_units(int k, dpc_unit_t *out, int max) {
  if (k < 0 || k >= s_nreg) return 0;
  taskENTER_CRITICAL(&s_mux);
  int n = s_reg[k].nu < max ? s_reg[k].nu : max;
  memcpy(out, s_reg[k].u, n * sizeof(dpc_unit_t));
  taskEXIT_CRITICAL(&s_mux);
  return n;
}
unsigned bluetti_dpc_sig(void) { return s_sig; }
static const char *myId();
int bluetti_dpc_unlinked(void) {  // those this Tab5 has to call (it listens for them)
  int n = 0;
  for (int k = 0; k < s_nreg; k++)
    if (!(s_reg[k].tab && !peer_calls(myId(), s_reg[k].id)) && hasKey(s_reg[k]) && s_reg[k].conn == BLE_HS_CONN_HANDLE_NONE) n++;
  return n;
}
static int stkLinks();
int bluetti_dpc_links(void) {
  int n = 0;
  for (int k = 0; k < s_nreg; k++)
    if (s_reg[k].conn != BLE_HS_CONN_HANDLE_NONE || s_reg[k].linking) n++;
  return n + stkLinks();
}

// ---------------- nearby CoreS3 adverts ----------------
struct Near {
  bool tab;
  uint8_t mac[6];
  uint8_t type;
  char id[8];
  int rssi;
  int64_t seen;
};
#define NEAR_MAX 6
static Near s_near[NEAR_MAX];
static int s_nnear = 0;

static bool has_svc(const ble_hs_adv_fields &f) {
  for (int i = 0; i < f.num_uuids128; i++)
    if (ble_uuid_cmp(&f.uuids128[i].u, &U_SVC.u) == 0) return true;
  return false;
}

// pairing state (the NimBLE host task drives it)
static volatile dpc_pair_t s_pair = DPC_PAIR_IDLE;
static uint8_t s_pmac[6];
static char s_pid[8];
static int s_pnum = 0;
static char s_pkey[33];
static volatile bool s_pwant = false;  // connect at its next advert
static int64_t s_pwantAt = 0;
static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_hData = 0, s_hState = 0, s_svcStart = 0, s_svcEnd = 0;
static int64_t s_askAt = 0;
static char s_payload[320];
static esp_timer_handle_t s_poll = nullptr;

static int pair_gap(struct ble_gap_event *event, void *arg);
static int link_gap(struct ble_gap_event *event, void *arg);

static bool s_ptab = false;            // it is a Tab5: dpc_server.h
static volatile bool s_pubReady = false;
static char s_pubIn[140], s_pcode[8];
static int s_pubN = 0;
static const char *myId();
bool bluetti_dpc_pair_tab(void) { return s_ptab; }
static bool pairBusy() { return s_pair == DPC_PAIR_CONNECTING || s_pair == DPC_PAIR_ASKING; }

bool bluetti_dpc_on_adv(const struct ble_gap_disc_desc *d) {
  struct ble_hs_adv_fields f;
  if (ble_hs_adv_parse_fields(&f, d->data, d->length_data) != 0) return false;
  char n[32] = {0};
  if (f.name && f.name_len > 0) memcpy(n, f.name, f.name_len < 31 ? f.name_len : 31);
  const bool tab = strncmp(n, "DPTab5-", 7) == 0;
  bool byName = tab || strncmp(n, "DPCoreS3-", 9) == 0;
  const char *nid = n + (tab ? 7 : 9);
  bool bySvc = has_svc(f);
  int64_t now = esp_timer_get_time();
  int k = -1;
  for (int i = 0; i < s_nnear; i++)
    if (!memcmp(s_near[i].mac, d->addr.val, 6)) k = i;
  if (!byName && !bySvc) {
    // the scan answer of a CoreS3 we know carries nothing else: it is still ours
    return k >= 0 && d->event_type == BLE_HCI_ADV_RPT_EVTYPE_SCAN_RSP;
  }
  taskENTER_CRITICAL(&s_mux);
  if (k < 0) {
    if (s_nnear < NEAR_MAX) k = s_nnear++;
    else {
      k = 0;
      for (int i = 1; i < NEAR_MAX; i++)
        if (s_near[i].seen < s_near[k].seen) k = i;
    }
    memset(&s_near[k], 0, sizeof(Near));
    memcpy(s_near[k].mac, d->addr.val, 6);
  }
  Near &e = s_near[k];
  bool newId = false;
  if (byName && strncmp(e.id, nid, 6) != 0) {
    snprintf(e.id, sizeof(e.id), "%.6s", nid);
    e.tab = tab;
    newId = true;
  }
  e.type = d->addr.type;
  e.rssi = d->rssi;
  e.seen = now;
  char id[8];
  memcpy(id, e.id, sizeof(id));
  taskEXIT_CRITICAL(&s_mux);
  if (newId) bump();
  if (d->event_type == BLE_HCI_ADV_RPT_EVTYPE_SCAN_RSP) return true;

  if (s_pwant && !memcmp(s_pmac, d->addr.val, 6)) {  // being paired
    if (bluetti_ble_ext_connect(&d->addr, pair_gap, nullptr)) {
      s_pwant = false;
      ESP_LOGI(TAG, "pair: connecting to %s", s_pid);
    }
    return true;
  }
  // a registered one: keep a link to it
  int r = (s_reg && id[0]) ? regOf(id) : -1;
  if (r >= 0 && hasKey(s_reg[r]) && !pairBusy()) {
    Reg &g = s_reg[r];
    if (g.tab && !peer_calls(myId(), g.id)) return true;  // that one calls us
    if (g.conn == BLE_HS_CONN_HANDLE_NONE && !g.linking && now - g.lastTry > 10000000LL) {
      g.lastTry = now;
      if (bluetti_ble_ext_connect(&d->addr, link_gap, (void *)(intptr_t)r)) g.linking = true;
    }
  }
  return true;
}

int bluetti_dpc_near_count(void) {
  // gone quiet for 2.5 minutes: off the list
  int64_t now = esp_timer_get_time();
  taskENTER_CRITICAL(&s_mux);
  for (int i = 0; i < s_nnear;) {
    if (now - s_near[i].seen > 150000000LL) {
      s_near[i] = s_near[--s_nnear];
      continue;
    }
    i++;
  }
  int n = s_nnear;
  taskEXIT_CRITICAL(&s_mux);
  return n;
}
bool bluetti_dpc_near_get(int i, char *id, int idn, int *rssi, bool *registered) {
  if (i < 0 || i >= s_nnear) return false;
  taskENTER_CRITICAL(&s_mux);
  Near e = s_near[i];
  taskEXIT_CRITICAL(&s_mux);
  if (!e.id[0]) return false;  // name not heard yet
  snprintf(id, idn, "%s", e.id);
  if (rssi) *rssi = e.rssi;
  if (registered) {
    int r = s_reg ? regOf(e.id) : -1;
    *registered = r >= 0 && hasKey(s_reg[r]);
  }
  return true;
}

bool bluetti_dpc_near_tab(int i) { return i >= 0 && i < s_nnear && s_near[i].tab; }

// ---------------- pairing over Bluetooth ----------------
static void keepReg(const char *id, int num, const char *key, bool tab) {
  taskENTER_CRITICAL(&s_mux);
  int k = regOf(id);
  if (k < 0 && s_nreg < DPC_MAX) {
    k = s_nreg;
    resetReg(s_reg[k]);
    snprintf(s_reg[k].id, sizeof(s_reg[k].id), "%s", id);
    s_nreg++;
  }
  if (k >= 0) {
    s_reg[k].num = num;
    s_reg[k].tab = tab;
    snprintf(s_reg[k].key, sizeof(s_reg[k].key), "%s", key);
    s_reg[k].lastTry = 0;
    s_reg[k].seenAt = esp_timer_get_time();
  }
  taskEXIT_CRITICAL(&s_mux);
}
// child number: the one it had (k), else the lowest free one
static int freeNum(int k) {
  int num = k >= 0 ? s_reg[k].num : 0;
  for (int n = 1; num == 0 && n <= 9; n++) {
    bool used = false;
    for (int j = 0; j < s_nreg; j++)
      if (s_reg[j].num == n) used = true;
    if (!used) num = n;
  }
  return num;
}
static void pairDone() {  // the other side said OK: keep it
  keepReg(s_pid, s_pnum, s_pkey, s_ptab);
  saveList();
}
static void pairEnd(dpc_pair_t st) {
  if (s_poll) esp_timer_stop(s_poll);
  s_pair = st;
  s_pwant = false;
  if (s_conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
  evlog("%s %s pairing: %s", s_ptab ? "Tab5" : "CoreS3", s_pid,
        st == DPC_PAIR_DONE ? "registered" : st == DPC_PAIR_REFUSED ? "refused on the CoreS3" : st == DPC_PAIR_NOTREADY ? "TAB5 not pressed on the CoreS3" : "failed");
  bump();
}
static int on_state_read(uint16_t, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *) {
  if (s_pair != DPC_PAIR_ASKING) return 0;
  if (err->status != 0 || !attr) return 0;  // try again at the next tick
  char v = 0;
  if (OS_MBUF_PKTLEN(attr->om) > 0) os_mbuf_copydata(attr->om, 0, 1, &v);
  if (v == '1') {
    pairDone();
    pairEnd(DPC_PAIR_DONE);
  } else if (v == '2') {
    pairEnd(DPC_PAIR_REFUSED);
  }
  return 0;
}
static void poll_tick(void *) {
  if (s_pair != DPC_PAIR_ASKING) return;
  if (esp_timer_get_time() - s_askAt > 70000000LL) {  // the CoreS3 gives a minute to answer
    pairEnd(DPC_PAIR_FAILED);
    return;
  }
  if (s_conn != BLE_HS_CONN_HANDLE_NONE && s_hState) ble_gattc_read(s_conn, s_hState, on_state_read, nullptr);
}
static int on_written(uint16_t, const struct ble_gatt_error *err, struct ble_gatt_attr *, void *) {
  if (err->status != 0) {
    ESP_LOGW(TAG, "pair: write failed %d", err->status);
    pairEnd(DPC_PAIR_FAILED);
    return 0;
  }
  s_pair = DPC_PAIR_ASKING;
  s_askAt = esp_timer_get_time();
  bump();
  if (!s_poll) {
    esp_timer_create_args_t a = {};
    a.callback = poll_tick;
    a.name = "dpcpoll";
    esp_timer_create(&a, &s_poll);
  }
  esp_timer_start_periodic(s_poll, 1000000);
  return 0;
}
// Its answer is read before we ask. A CoreS3 that waits for a Tab5 says '0'. Any
// other value is left from the last pairing: it ignores us then, and that old '1'
// was taken for a new OK - the Tab5 alone had the new key (2026-12-24, masapp).
static int on_state_before(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *) {
  if (s_pair != DPC_PAIR_CONNECTING) return 0;
  char v = 0;
  if (err->status == 0 && attr && OS_MBUF_PKTLEN(attr->om) > 0) os_mbuf_copydata(attr->om, 0, 1, &v);
  if (v != '0') {
    pairEnd(v ? DPC_PAIR_NOTREADY : DPC_PAIR_FAILED);
    return 0;
  }
  struct os_mbuf *om = ble_hs_mbuf_from_flat(s_payload, strlen(s_payload));
  if (!om || ble_gattc_write_long(conn, s_hData, 0, om, on_written, nullptr) != 0) pairEnd(DPC_PAIR_FAILED);
  return 0;
}
// a Tab5: "0" and its public key (130 hex); the task goes on from there
static int on_pub(uint16_t, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *) {
  if (s_pair != DPC_PAIR_CONNECTING) return 0;
  if (err->status == 0 && attr) {
    const int l = OS_MBUF_PKTLEN(attr->om);
    if (s_pubN + l < (int)sizeof(s_pubIn)) { os_mbuf_copydata(attr->om, 0, l, s_pubIn + s_pubN); s_pubN += l; s_pubIn[s_pubN] = 0; }
    return 0;
  }
  if (err->status == BLE_HS_EDONE && s_pubN == 131 && s_pubIn[0] == '0') s_pubReady = true;
  else pairEnd(err->status == BLE_HS_EDONE ? DPC_PAIR_NOTREADY : DPC_PAIR_FAILED);
  return 0;
}
static int on_chr(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_chr *chr, void *) {
  if (err->status == 0 && chr) {
    if (ble_uuid_cmp(&chr->uuid.u, &U_DATA.u) == 0) s_hData = chr->val_handle;
    if (ble_uuid_cmp(&chr->uuid.u, &U_STATE.u) == 0) s_hState = chr->val_handle;
    return 0;
  }
  if (err->status == BLE_HS_EDONE && s_hData && s_hState && s_ptab) {
    s_pubN = 0;
    if (ble_gattc_read_long(conn, s_hState, 0, on_pub, nullptr) != 0) pairEnd(DPC_PAIR_FAILED);
  } else if (err->status == BLE_HS_EDONE && s_hData && s_hState) {
    if (ble_gattc_read(conn, s_hState, on_state_before, nullptr) != 0) pairEnd(DPC_PAIR_FAILED);
  } else {
    pairEnd(DPC_PAIR_FAILED);
  }
  return 0;
}
static int on_svc(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_svc *svc, void *) {
  if (err->status == 0 && svc) {
    s_svcStart = svc->start_handle;
    s_svcEnd = svc->end_handle;
    return 0;
  }
  if (err->status == BLE_HS_EDONE && s_svcStart) {
    if (ble_gattc_disc_all_chrs(conn, s_svcStart, s_svcEnd, on_chr, nullptr) != 0) pairEnd(DPC_PAIR_FAILED);
  } else {
    pairEnd(DPC_PAIR_FAILED);
  }
  return 0;
}
static int pair_gap(struct ble_gap_event *event, void *) {
  switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
      if (event->connect.status == 0) {
        s_conn = event->connect.conn_handle;
        s_hData = s_hState = s_svcStart = s_svcEnd = 0;
        if (s_pair != DPC_PAIR_CONNECTING) ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
        else if (ble_gattc_disc_svc_by_uuid(s_conn, &U_SVC.u, on_svc, nullptr) != 0) pairEnd(DPC_PAIR_FAILED);
      } else if (s_pair == DPC_PAIR_CONNECTING) {
        s_pair = DPC_PAIR_FAILED;
        bump();
      }
      bluetti_ble_ext_done(true);
      break;
    case BLE_GAP_EVENT_DISCONNECT:
      s_conn = BLE_HS_CONN_HANDLE_NONE;
      if (pairBusy()) {
        if (s_poll) esp_timer_stop(s_poll);
        s_pair = DPC_PAIR_FAILED;
        bump();
      }
      bluetti_ble_ext_done(false);
      break;
    default:
      break;
  }
  return 0;
}

bool bluetti_dpc_pair(int i) {
  if (pairBusy() || !s_reg) return false;
  if (i < 0 || i >= s_nnear || !s_near[i].id[0]) return false;
  snprintf(s_pid, sizeof(s_pid), "%s", s_near[i].id);
  s_ptab = s_near[i].tab;
  s_pubReady = false;
  s_pcode[0] = 0;
  int k = regOf(s_pid);
  if (k < 0 && s_nreg >= DPC_MAX) {
    s_pair = DPC_PAIR_FULL;
    bump();
    return false;
  }
  if (bluetti_ble_free_links() < 1 && !(k >= 0 && s_reg[k].conn != BLE_HS_CONN_HANDLE_NONE)) {
    s_pair = DPC_PAIR_NOROOM;  // it would only time out
    bump();
    return false;
  }
  s_pnum = freeNum(k);
  uint8_t kb[16];
  esp_fill_random(kb, sizeof(kb));
  for (int j = 0; j < 16; j++) snprintf(s_pkey + j * 2, 3, "%02x", kb[j]);
  if (k >= 0 && s_reg[k].conn != BLE_HS_CONN_HANDLE_NONE)  // pairing again: drop the old link first
    ble_gap_terminate(s_reg[k].conn, BLE_ERR_REM_USER_CONN_TERM);
  // + this Tab5's Wi-Fi, copied once so the two share a network (the PC app collects
  // from both); the CoreS3 keeps its own Wi-Fi settings after that
  // + the log sender's nickname and auto-send, so the child's logs go out under the same name
  char nick[32] = "";
  bluetti_logsend_nick(nick, sizeof(nick));
  for (char *q = nick; *q; q++)
    if (*q == '\n' || *q == '\r') *q = ' ';
  snprintf(s_payload, sizeof(s_payload), "DP2\nTab5\n%d\n%s\n%s\n%s\n%s\n%s\n%d\n%s\n%d\n", s_pnum, s_pkey,
           bluetti_wifi_saved(0), bluetti_wifi_saved_pass(0), bluetti_wifi_saved(1), bluetti_wifi_saved_pass(1),
           bluetti_wifi_mode_child(), nick, bluetti_logsend_auto() ? 1 : 0);
  memcpy(s_pmac, s_near[i].mac, 6);
  s_pair = DPC_PAIR_CONNECTING;
  s_pwantAt = esp_timer_get_time();
  s_pwant = true;
  bump();
  return true;
}
dpc_pair_t bluetti_dpc_pair_state(void) {
  // no advert to connect to within 20 s (it stopped advertising, or no room)
  if (s_pair == DPC_PAIR_CONNECTING && s_pwant && esp_timer_get_time() - s_pwantAt > 20000000LL) {
    s_pwant = false;
    s_pair = DPC_PAIR_FAILED;
    bump();
  }
  return s_pair;
}
const char *bluetti_dpc_pair_id(void) { return s_pid; }
int bluetti_dpc_pair_num(void) { return s_pnum; }
void bluetti_dpc_pair_clear(void) {
  if (pairBusy()) {
    s_pwant = false;
    if (s_poll) esp_timer_stop(s_poll);
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
  }
  s_pair = DPC_PAIR_IDLE;
  bump();
}

// ---------------- the Bluetooth link ----------------
static int regOfConn(uint16_t c) {
  for (int k = 0; k < s_nreg; k++)
    if (s_reg[k].conn == c) return k;
  return -1;
}
static void hmac16(const char *keyHex, const char *msg, char out[17]) {
  uint8_t k[16], h[32];
  for (int i = 0; i < 16; i++) {
    char b[3] = {keyHex[i * 2], keyHex[i * 2 + 1], 0};
    k[i] = (uint8_t)strtol(b, nullptr, 16);
  }
  mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), k, 16, (const uint8_t *)msg, strlen(msg), h);
  for (int i = 0; i < 8; i++) snprintf(out + i * 2, 3, "%02x", h[i]);
}
static void linkDrop(int k, const char *why) {
  Reg &g = s_reg[k];
  if (g.conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(g.conn, BLE_ERR_REM_USER_CONN_TERM);
  ESP_LOGW(TAG, "link %s: %s", g.id, why);
}
static int l_written(uint16_t, const struct ble_gatt_error *, struct ble_gatt_attr *, void *) { return 0; }
static bool linkWrite(int k, const char *s) {
  Reg &g = s_reg[k];
  int n = strlen(s);
  if (n <= g.mtu - 3) return ble_gattc_write_flat(g.conn, g.hReq, s, n, l_written, nullptr) == 0;
  struct os_mbuf *om = ble_hs_mbuf_from_flat(s, n);
  return om && ble_gattc_write_long(g.conn, g.hReq, 0, om, l_written, nullptr) == 0;
}
static int l_sub(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *, void *) {
  int k = regOfConn(conn);
  if (k < 0) return 0;
  if (err->status != 0) {
    linkDrop(k, "subscribe failed");
    return 0;
  }
  s_reg[k].rxn = 0;
  linkWrite(k, "HELLO");  // the answer "N <nonce>" makes the link usable
  return 0;
}
static int l_chr(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_chr *chr, void *) {
  int k = regOfConn(conn);
  if (k < 0) return 0;
  Reg &g = s_reg[k];
  if (err->status == 0 && chr) {
    if (ble_uuid_cmp(&chr->uuid.u, &U_REQ.u) == 0) g.hReq = chr->val_handle;
    if (ble_uuid_cmp(&chr->uuid.u, &U_RSP.u) == 0) g.hRsp = chr->val_handle;
    return 0;
  }
  if (err->status == BLE_HS_EDONE && g.hReq && g.hRsp) {
    static const uint8_t on[2] = {1, 0};  // notifications on (its descriptor follows the value)
    if (ble_gattc_write_flat(conn, g.hRsp + 1, on, 2, l_sub, nullptr) != 0) linkDrop(k, "subscribe");
  } else {
    linkDrop(k, "an older CoreS3 program (no link service)");
  }
  return 0;
}
static int l_svc(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_svc *svc, void *) {
  int k = regOfConn(conn);
  if (k < 0) return 0;
  Reg &g = s_reg[k];
  if (err->status == 0 && svc) {
    g.s0 = svc->start_handle;
    g.s1 = svc->end_handle;
    return 0;
  }
  if (err->status == BLE_HS_EDONE && g.s0) {
    if (ble_gattc_disc_all_chrs(conn, g.s0, g.s1, l_chr, nullptr) != 0) linkDrop(k, "discovery");
  } else {
    linkDrop(k, "no service");
  }
  return 0;
}
static int l_mtu(uint16_t conn, const struct ble_gatt_error *err, uint16_t mtu, void *) {
  int k = regOfConn(conn);
  if (k < 0) return 0;
  if (err && err->status == 0) s_reg[k].mtu = mtu;
  if (ble_gattc_disc_svc_by_uuid(conn, &U_SVC.u, l_svc, nullptr) != 0) linkDrop(k, "discovery");
  return 0;
}
static void linkFresh(Reg &g, uint16_t conn) {
  g.conn = conn;
  g.mtu = 23;
  g.hReq = g.hRsp = g.s0 = g.s1 = 0;
  g.nonce[0] = 0;
  g.seq = 0;
  g.toldUrl = false;
  g.viaAt = 0;
  g.via = false;
  g.waiting = false;
  g.rxn = 0;
}
static void srvGone(uint16_t conn);
static int link_gap(struct ble_gap_event *event, void *arg) {
  switch (event->type) {
    case BLE_GAP_EVENT_CONNECT: {
      int k = (int)(intptr_t)arg;
      if (k >= 0 && k < s_nreg) {
        Reg &g = s_reg[k];
        g.linking = false;
        if (event->connect.status == 0) {
          linkFresh(g, event->connect.conn_handle);
          if (ble_gattc_exchange_mtu(g.conn, l_mtu, nullptr) != 0) l_mtu(g.conn, nullptr, 23, nullptr);
        }
      } else if (event->connect.status == 0) {
        ble_gap_terminate(event->connect.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
      }
      bluetti_ble_ext_done(true);
      break;
    }
    case BLE_GAP_EVENT_DISCONNECT: {
      srvGone(event->disconnect.conn.conn_handle);
      int k = regOfConn(event->disconnect.conn.conn_handle);
      if (k >= 0) {
        Reg &g = s_reg[k];
        bool was = g.nonce[0] != 0;
        g.conn = BLE_HS_CONN_HANDLE_NONE;
        g.nonce[0] = 0;
        g.waiting = false;
        if (g.net == DPC_NET_BLE) g.net = DPC_NET_LOOKING;
        if (was) evlog("%s %d (%s): Bluetooth link lost (reason %d)", NM(g), g.num, g.id, event->disconnect.reason);
        bump();
      }
      bluetti_ble_ext_done(false);
      break;
    }
    case BLE_GAP_EVENT_NOTIFY_RX: {
      int k = regOfConn(event->notify_rx.conn_handle);
      if (k < 0 || event->notify_rx.attr_handle != s_reg[k].hRsp) return 0;
      Reg &g = s_reg[k];
      uint16_t len = OS_MBUF_PKTLEN(event->notify_rx.om);
      taskENTER_CRITICAL(&s_mux);
      if (g.rxn + len < RX_MAX - 1) {
        os_mbuf_copydata(event->notify_rx.om, 0, len, g.rx + g.rxn);
        g.rxn += len;
        g.rx[g.rxn] = 0;
      }
      taskEXIT_CRITICAL(&s_mux);
      return 0;
    }
    case BLE_GAP_EVENT_MTU: {
      int k = regOfConn(event->mtu.conn_handle);
      if (k >= 0) s_reg[k].mtu = event->mtu.value;
      return 0;
    }
    default:
      break;
  }
  return 0;
}

// ---------------- answers (same JSON over Bluetooth and Wi-Fi) ----------------
static int jnum(const char *o, const char *key, int def) {
  char k[24];
  snprintf(k, sizeof(k), "\"%s\":", key);
  const char *p = strstr(o, k);
  if (!p) return def;
  p += strlen(k);
  if (!strncmp(p, "true", 4)) return 1;
  if (!strncmp(p, "false", 5)) return 0;
  return (int)strtol(p, nullptr, 10);
}
static void jstr(const char *o, const char *key, char *out, int n) {
  char k[24];
  snprintf(k, sizeof(k), "\"%s\":\"", key);
  const char *p = strstr(o, k);
  out[0] = 0;
  if (!p) return;
  p += strlen(k);
  int i = 0;
  for (; *p && *p != '"' && i < n - 1; p++) out[i++] = *p;
  out[i] = 0;
}
static bool takeUnits(int k, const char *body, dpc_net_t via) {
  char id[8];
  jstr(body, "id", id, sizeof(id));
  if (strcmp(id, s_reg[k].id) != 0) return false;  // another CoreS3 took that address
  dpc_unit_t u[DPC_UNITS];
  int nu = 0;
  const char *p = strstr(body, "\"units\":[");
  while (p && nu < DPC_UNITS && (p = strstr(p, "{\"ok\":"))) {
    const char *e = strchr(p, '}');
    if (!e) break;
    char o[420];
    int l = (int)(e - p) < (int)sizeof(o) - 1 ? (int)(e - p) : (int)sizeof(o) - 1;
    memcpy(o, p, l);
    o[l] = 0;
    dpc_unit_t &x = u[nu];
    memset(&x, 0, sizeof(x));
    x.st = jnum(o, "st", nu + 1);
    jstr(o, "model", x.model, sizeof(x.model));
    x.connected = jnum(o, "connected", 0);
    x.soc = jnum(o, "soc", -1);
    x.ac = jnum(o, "ac", -1);
    x.dc = jnum(o, "dc", -1);
    x.acIn = jnum(o, "acIn", 0);
    x.acOut = jnum(o, "acOut", 0);
    x.dcIn = jnum(o, "dcIn", 0);
    x.dcOut = jnum(o, "dcOut", 0);
    nu++;
    p = e;
  }
  char ver[24];
  jstr(body, "version", ver, sizeof(ver));
  // its address on its Wi-Fi (CoreS3 2026-12-22k on): kept when it is on this
  // Tab5's network (same first three numbers), for its pages and the PC app
  char ip[20];
  jstr(body, "ip", ip, sizeof(ip));
  bool ipNew = false;
  if (ip[0] && strcmp(ip, s_reg[k].ip) != 0) {
    const char *me = bluetti_wifi_ip();
    const char *a = strrchr(ip, '.'), *b = strrchr(me, '.');
    if (a && b && a - ip == b - me && strncmp(ip, me, a - ip) == 0) ipNew = true;
  }
  taskENTER_CRITICAL(&s_mux);
  Reg &r = s_reg[k];
  if (ipNew) snprintf(r.ip, sizeof(r.ip), "%s", ip);
  if (!ip[0] && r.via && strstr(body, "\"ip\":\"\"")) r.ip[0] = 0;  // its Wi-Fi rests: no page there now
  bool changed = r.nu != nu || memcmp(r.u, u, nu * sizeof(dpc_unit_t)) != 0 || r.net != via;
  memcpy(r.u, u, nu * sizeof(dpc_unit_t));
  r.nu = nu;
  r.net = via;
  if (r.tab) {
    r.siri = jnum(body, "siri", 0) == 1;
    r.tabNo = jnum(body, "tabno", 0);
  }
  r.seenAt = esp_timer_get_time();
  snprintf(r.ver, sizeof(r.ver), "%s", ver);
  taskEXIT_CRITICAL(&s_mux);
  if (changed || ipNew) bump();
  if (ipNew) evlog("%s %d (%s) is on this Wi-Fi at %s", NM(r), r.num, r.id, ip);
  return true;
}

// ---------------- over Wi-Fi ----------------
static int httpGet(const char *url, char *buf, int n) {
  esp_http_client_config_t cfg = {};
  cfg.url = url;
  cfg.timeout_ms = 4000;
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  if (!c) return -1;
  int got = -1;
  if (esp_http_client_open(c, 0) == ESP_OK) {
    esp_http_client_fetch_headers(c);
    int status = esp_http_client_get_status_code(c);
    int o = 0;
    while (o < n - 1) {
      int r = esp_http_client_read(c, buf + o, n - 1 - o);
      if (r <= 0) break;
      o += r;
    }
    buf[o] = 0;
    got = status == 200 ? o : -1;
  }
  esp_http_client_cleanup(c);
  return got;
}
static char *s_body = nullptr;  // RX_MAX bytes in PSRAM (an answer being read)
static int httpGetLong(const char *url, char *buf, int n) {  // STATS: the CoreS3 may read for a while
  esp_http_client_config_t cfg = {};
  cfg.url = url;
  cfg.timeout_ms = 90000;
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  if (!c) return -1;
  int got = -1;
  if (esp_http_client_open(c, 0) == ESP_OK) {
    esp_http_client_fetch_headers(c);
    int status = esp_http_client_get_status_code(c);
    int o = 0;
    while (o < n - 1) {
      int r = esp_http_client_read(c, buf + o, n - 1 - o);
      if (r <= 0) break;
      o += r;
    }
    buf[o] = 0;
    got = status == 200 ? o : -1;
  }
  esp_http_client_cleanup(c);
  return got;
}
static bool wifiUnits(int k) {
  char url[64];
  snprintf(url, sizeof(url), "http://%s/api/units", s_reg[k].ip);
  if (httpGet(url, s_body, RX_MAX) <= 0) return false;
  return takeUnits(k, s_body, DPC_NET_WIFI);
}
// mDNS: every CoreS3 answers _dpcores3._tcp with TXT id=<6 hex>
static void lookUp() {
  mdns_result_t *res = nullptr;
  if (mdns_query_ptr("_dpcores3", "_tcp", 2500, 8, &res) != ESP_OK) return;
  for (mdns_result_t *r = res; r; r = r->next) {
    char id[8] = {0};
    for (size_t t = 0; t < r->txt_count; t++)
      if (r->txt[t].key && !strcmp(r->txt[t].key, "id") && r->txt[t].value) snprintf(id, sizeof(id), "%s", r->txt[t].value);
    int k = regOf(id);
    if (k < 0) continue;
    if (!r->addr && r->hostname) {  // no address in the answer: ask for the name
      esp_ip4_addr_t a4 = {};
      if (mdns_query_a(r->hostname, 1500, &a4) == ESP_OK && a4.addr) {
        char ip[20];
        snprintf(ip, sizeof(ip), IPSTR, IP2STR(&a4));
        taskENTER_CRITICAL(&s_mux);
        snprintf(s_reg[k].ip, sizeof(s_reg[k].ip), "%s", ip);
        taskEXIT_CRITICAL(&s_mux);
        bump();
      }
    }
    for (mdns_ip_addr_t *a = r->addr; a; a = a->next) {
      if (a->addr.type != ESP_IPADDR_TYPE_V4) continue;
      char ip[20];
      snprintf(ip, sizeof(ip), IPSTR, IP2STR(&a->addr.u_addr.ip4));
      if (strcmp(ip, s_reg[k].ip)) {
        taskENTER_CRITICAL(&s_mux);
        snprintf(s_reg[k].ip, sizeof(s_reg[k].ip), "%s", ip);
        taskEXIT_CRITICAL(&s_mux);
        evlog("%s %d (%s) found on Wi-Fi at %s", NM(s_reg[k]), s_reg[k].num, s_reg[k].id, ip);
        bump();
      }
      break;
    }
  }
  mdns_query_results_free(res);
}

// ---------------- cells of one unit (the CELL screen) ----------------
static volatile int s_cellFocus = -1;
static int64_t s_cellAt = 0;
static int s_cellCode = -1;
static dpc_cells_t s_cells = {};
void bluetti_dpc_cells_focus(int code) {
  if (code != s_cellFocus) {
    taskENTER_CRITICAL(&s_mux);
    s_cellFocus = code;
    s_cellCode = -1;
    memset(&s_cells, 0, sizeof(s_cells));
    taskEXIT_CRITICAL(&s_mux);
    s_cellAt = 0;
  }
}
bool bluetti_dpc_cells(int code, dpc_cells_t *out) {
  taskENTER_CRITICAL(&s_mux);
  bool ok = code == s_cellCode && s_cells.valid;
  if (ok) *out = s_cells;
  taskEXIT_CRITICAL(&s_mux);
  return ok;
}
static void takeCells(int k, const char *body) {
  if (!jnum(body, "ok", 0)) return;
  dpc_cells_t c = {};
  c.packV = jnum(body, "packV", -1);
  c.packI = jnum(body, "packI", 0);
  c.temp = jnum(body, "temp", -100);
  c.chg = jnum(body, "chg", 0);
  const char *p = strstr(body, "\"mv\":[");
  if (p) {
    p += 6;
    while (*p && *p != ']' && c.n < 16) {
      char *e;
      long v = strtol(p, &e, 10);
      if (e == p) break;
      c.mv[c.n++] = (int)v;
      p = e;
      if (*p == ',') p++;
    }
  }
  c.valid = true;
  int code = k * 100 + jnum(body, "st", 0);
  taskENTER_CRITICAL(&s_mux);
  bool ch = code != s_cellCode || memcmp(&c, &s_cells, sizeof(c)) != 0;
  s_cells = c;
  s_cellCode = code;
  taskEXIT_CRITICAL(&s_mux);
  if (ch) bump();
}

// ---------------- the unit on the single-unit screen ----------------
static volatile int s_detFocus = -1;
static int64_t s_detAt = 0;
static int s_detCode = -1;
static dpc_detail_t s_det = {};
void bluetti_dpc_detail_focus(int code) {
  if (code != s_detFocus) {
    taskENTER_CRITICAL(&s_mux);
    s_detFocus = code;
    s_detCode = -1;
    memset(&s_det, 0, sizeof(s_det));
    taskEXIT_CRITICAL(&s_mux);
    s_detAt = 0;
  }
}
bool bluetti_dpc_detail(int code, dpc_detail_t *out) {
  taskENTER_CRITICAL(&s_mux);
  bool ok = code == s_detCode && s_det.valid;
  if (ok) *out = s_det;
  taskEXIT_CRITICAL(&s_mux);
  return ok;
}
static volatile bool s_detOld = false;  // the CoreS3 does not know /api/unit (older program)
bool bluetti_dpc_detail_old(void) { return s_detOld; }
static void takeDetail(int k, const char *b) {
  bool old = strstr(b, "unknown request") != nullptr;
  if (old != s_detOld) {
    s_detOld = old;
    bump();
  }
  if (!jnum(b, "ok", 0)) return;
  dpc_detail_t d = {};
  d.valid = true;
  jstr(b, "model", d.model, sizeof(d.model));
  d.connected = jnum(b, "connected", 0);
  d.soc = jnum(b, "soc", -1);
  d.temp = jnum(b, "temp", -100);
  d.acIn = jnum(b, "acIn", 0);
  d.acOut = jnum(b, "acOut", 0);
  d.dcIn = jnum(b, "dcIn", 0);
  d.dcOut = jnum(b, "dcOut", 0);
  d.ac = jnum(b, "ac", -1);
  d.dc = jnum(b, "dc", -1);
  d.hasLed = jnum(b, "hasLed", 0);
  d.led = jnum(b, "led", -1);
  d.remWh = jnum(b, "remWh", -1);
  d.calcPct10 = jnum(b, "calcPct10", -1);
  d.hourIn = jnum(b, "hourIn", 0);
  d.hourOut = jnum(b, "hourOut", 0);
  d.totIn = jnum(b, "totIn", 0);
  d.totOut = jnum(b, "totOut", 0);
  d.packV = jnum(b, "packV", -1);
  d.packI = jnum(b, "packI", 0);
  d.chg = jnum(b, "chg", -1);
  d.capWh = jnum(b, "capWh", 0);
  d.tlOk = jnum(b, "tlOk", 0);
  d.tlSt = jnum(b, "tlSt", 0);
  d.tlChg = jnum(b, "tlChg", 0);
  d.tlIdle = jnum(b, "tlIdle", 0);
  d.tlMin = jnum(b, "tlMin", 0);
  int code = k * 100 + jnum(b, "st", 0);
  taskENTER_CRITICAL(&s_mux);
  bool ch = code != s_detCode || memcmp(&d, &s_det, sizeof(d)) != 0;
  s_det = d;
  s_detCode = code;
  taskEXIT_CRITICAL(&s_mux);
  if (ch) bump();
}

// ---------------- STATS graphs of one unit ----------------
static dpc_stats_t s_st = {};
static volatile bool s_stWant = false;
void bluetti_dpc_stats_request(int code, int period, int y, int m, int d) {
  taskENTER_CRITICAL(&s_mux);
  bool same = s_st.code == code && s_st.period == period && s_st.y == y && s_st.m == m && s_st.d == d &&
              (s_st.valid || s_st.loading);
  if (!same) {
    memset(&s_st, 0, sizeof(s_st));
    s_st.code = code;
    s_st.period = period;
    s_st.y = y;
    s_st.m = m;
    s_st.d = d;
    s_st.loading = true;
    s_stWant = true;
  }
  taskEXIT_CRITICAL(&s_mux);
}
void bluetti_dpc_stats_drop(void) {
  taskENTER_CRITICAL(&s_mux);
  if (!s_st.loading) memset(&s_st, 0, sizeof(s_st));
  taskEXIT_CRITICAL(&s_mux);
}
bool bluetti_dpc_stats(dpc_stats_t *out) {
  taskENTER_CRITICAL(&s_mux);
  *out = s_st;
  taskEXIT_CRITICAL(&s_mux);
  return out->valid;
}
static void statsPath(char *p, int n) {
  snprintf(p, n, "/api/buckets?st=%d&p=%d&y=%d&m=%d&d=%d", s_st.code % 100, s_st.period, s_st.y, s_st.m, s_st.d);
}
static void jarr(const char *b, const char *key, float *out, int n) {
  char k[16];
  snprintf(k, sizeof(k), "\"%s\":[", key);
  const char *p = strstr(b, k);
  for (int i = 0; i < n; i++) out[i] = 0;
  if (!p) return;
  p += strlen(k);
  for (int i = 0; i < n && *p && *p != ']'; i++) {
    char *e;
    out[i] = strtof(p, &e);
    if (e == p) break;
    p = e;
    if (*p == ',') p++;
  }
}
static void takeStats(const char *b) {
  dpc_stats_t t;
  taskENTER_CRITICAL(&s_mux);
  t = s_st;
  taskEXIT_CRITICAL(&s_mux);
  t.loading = false;
  if (jnum(b, "ok", 0) && jnum(b, "p", -1) == t.period) {
    t.n = jnum(b, "n", 0);
    if (t.n > 31) t.n = 31;
    jarr(b, "in", t.in, t.n);
    jarr(b, "out", t.out, t.n);
    jarr(b, "soc", t.soc, t.n);
    jarr(b, "inW", t.inW, t.n);
    jarr(b, "outW", t.outW, t.n);
    t.pkIn = jnum(b, "pkIn", 0);
    t.pkOut = jnum(b, "pkOut", 0);
    t.minSoc = jnum(b, "minSoc", -1);
    t.valid = true;
  }
  taskENTER_CRITICAL(&s_mux);
  if (s_st.code == t.code && s_st.period == t.period && s_st.y == t.y && s_st.m == t.m && s_st.d == t.d) s_st = t;
  taskEXIT_CRITICAL(&s_mux);
  bump();
}

// ---------------- the child's settings and its nearby list ----------------
static dpc_cfg_t s_cfg = {};
static int s_cfgK = -1;
static volatile bool s_cfgWant = false;
void bluetti_dpc_cfg_request(int k) {
  taskENTER_CRITICAL(&s_mux);
  if (k != s_cfgK) memset(&s_cfg, 0, sizeof(s_cfg));
  s_cfgK = k;
  s_cfg.loading = true;
  s_cfgWant = true;
  taskEXIT_CRITICAL(&s_mux);
}
bool bluetti_dpc_cfg(int k, dpc_cfg_t *out) {
  taskENTER_CRITICAL(&s_mux);
  bool ok = k == s_cfgK;
  if (ok) *out = s_cfg;
  taskEXIT_CRITICAL(&s_mux);
  return ok && out->valid;
}
static void takeCfg(const char *b) {
  dpc_cfg_t c = {};
  c.valid = strstr(b, "\"units\":[") != nullptr;
  c.lang = jnum(b, "lang", 0);
  c.look = jnum(b, "look", 0);
  c.touch = jnum(b, "touch", 0);
  c.bright = jnum(b, "bright", 0);
  c.vol = jnum(b, "vol", -1);
  c.limit = jnum(b, "limit", 8);
  c.max = jnum(b, "max", 8);
  c.autoSend = jnum(b, "auto", 0);
  c.wx = jnum(b, "wx", 0);
  c.pref = jnum(b, "pref", 0);
  jstr(b, "nick", c.nick, sizeof(c.nick));
  jstr(b, "ssid1", c.ssid1, sizeof(c.ssid1));
  jstr(b, "ssid2", c.ssid2, sizeof(c.ssid2));
  const char *p = strstr(b, "\"units\":[");
  while (p && c.nu < 8 && (p = strstr(p, "{\"st\":"))) {
    const char *e = strchr(p, '}');
    if (!e) break;
    char o[200];
    int l = (int)(e - p) < (int)sizeof(o) - 1 ? (int)(e - p) : (int)sizeof(o) - 1;
    memcpy(o, p, l);
    o[l] = 0;
    dpc_cfg_unit_t &u = c.u[c.nu++];
    u.st = jnum(o, "st", 0);
    u.cap = jnum(o, "cap", 0);
    u.sbac = jnum(o, "sbac", 0);
    u.sbdc = jnum(o, "sbdc", 0);
    jstr(o, "name", u.name, sizeof(u.name));
    p = e;
  }
  taskENTER_CRITICAL(&s_mux);
  s_cfg = c;
  taskEXIT_CRITICAL(&s_mux);
  bump();
}
static dpc_near_t s_nl = {};
static int s_nlK = -1;
static volatile bool s_nlWant = false;
void bluetti_dpc_near_request(int k) {
  if (k != s_nlK) {
    taskENTER_CRITICAL(&s_mux);
    memset(&s_nl, 0, sizeof(s_nl));
    s_nlK = k;
    taskEXIT_CRITICAL(&s_mux);
  }
  s_nlWant = true;
}
bool bluetti_dpc_near_list(int k, dpc_near_t *out) {
  taskENTER_CRITICAL(&s_mux);
  bool ok = k == s_nlK;
  if (ok) *out = s_nl;
  taskEXIT_CRITICAL(&s_mux);
  return ok && out->valid;
}
static void takeNear(const char *b) {
  dpc_near_t n = {};
  n.valid = strstr(b, "\"near\":[") != nullptr;
  n.full = jnum(b, "full", 0);
  const char *p = strstr(b, "\"near\":[");
  while (p && n.n < 8 && (p = strstr(p, "{\"name\":"))) {
    const char *e = strchr(p, '}');
    if (!e) break;
    char o[160];
    int l = (int)(e - p) < (int)sizeof(o) - 1 ? (int)(e - p) : (int)sizeof(o) - 1;
    memcpy(o, p, l);
    o[l] = 0;
    jstr(o, "name", n.name[n.n], sizeof(n.name[0]));
    jstr(o, "addr", n.addr[n.n], sizeof(n.addr[0]));
    n.rssi[n.n] = jnum(o, "rssi", 0);
    n.n++;
    p = e;
  }
  bool ch;
  taskENTER_CRITICAL(&s_mux);
  ch = memcmp(&n, &s_nl, sizeof(n)) != 0;
  s_nl = n;
  taskEXIT_CRITICAL(&s_mux);
  if (ch) bump();
}

// ---------------- requests ----------------
static volatile bool s_swWant = false;
static int s_swK;
static char s_swPath[320];
static int s_swKind = 1;  // 1 switch / light, 8 a settings request (its answer is shown)
static char s_swMsg[48] = "";
static bool queueCmd(int k, const char *path, int kind = 1) {
  if (s_swWant || k < 0 || k >= s_nreg) return false;
  dpc_net_t n = s_reg[k].net;
  if (n != DPC_NET_BLE && n != DPC_NET_WIFI) return false;
  s_swK = k;
  snprintf(s_swPath, sizeof(s_swPath), "%s", path);
  s_swKind = kind;
  snprintf(s_swMsg, sizeof(s_swMsg), "sending...");
  s_swWant = true;
  bump();
  return true;
}
bool bluetti_dpc_cmd(int k, const char *path) {
  if (k < 0 || k >= s_nreg || s_reg[k].net != DPC_NET_BLE) return false;  // settings: over the signed link only
  return queueCmd(k, path, 8);
}
bool bluetti_dpc_switch(int k, int st, bool ac, bool on) {
  char p[64];
  snprintf(p, sizeof(p), "/api/%s?st=%d&on=%d&confirm=1", ac ? "ac" : "dc", st, on ? 1 : 0);
  return queueCmd(k, p);
}
bool bluetti_dpc_led(int k, int st, int mode) {
  char p[64];
  snprintf(p, sizeof(p), "/api/led?st=%d&m=%d", st, mode & 3);
  return queueCmd(k, p);
}
const char *bluetti_dpc_switch_msg(void) { return s_swMsg; }

// ---------------- the children's logs ----------------
#define LOG_CAP (60 * 1024)
static char *s_log[DPC_MAX];  // PSRAM, made when first used
static int s_logN[DPC_MAX];
static volatile int s_logK = -1;  // being fetched
static int s_logTries = 0;
int bluetti_dpc_log_get(int k, const char **p) {
  if (k < 0 || k >= s_nreg || !s_log[k]) return 0;
  *p = s_log[k];
  return s_logN[k];
}
void bluetti_dpc_logs_fetch(int timeoutMs) {
  static volatile bool busy = false;
  if (busy || !s_reg) return;
  busy = true;
  int64_t end = esp_timer_get_time() + timeoutMs * 1000LL;
  for (int k = 0; k < s_nreg; k++) {
    s_logN[k] = 0;
    if (s_reg[k].net != DPC_NET_BLE || !s_reg[k].via) continue;
    if (!s_log[k]) s_log[k] = (char *)heap_caps_malloc(LOG_CAP, MALLOC_CAP_SPIRAM);
    if (!s_log[k]) continue;
    s_logTries = 0;
    s_logK = k;
    while (s_logK == k && esp_timer_get_time() < end) vTaskDelay(pdMS_TO_TICKS(50));
    if (s_logK == k) s_logK = -1;  // out of time: what came so far is kept
  }
  busy = false;
}
static void takeLog(int k, const char *b, int len) {  // "T <total>\n" + a piece
  if (s_logK != k) return;
  const char *nl = strchr(b, '\n');
  int total = 0;
  if (!nl || sscanf(b, "T %d", &total) != 1) {
    s_logK = -1;
    return;
  }
  int n = len - (int)(nl + 1 - b);
  if (n > LOG_CAP - s_logN[k]) n = LOG_CAP - s_logN[k];
  if (n > 0) memcpy(s_log[k] + s_logN[k], nl + 1, n);
  s_logN[k] += n > 0 ? n : 0;
  s_logTries = 0;
  if (n <= 0 || s_logN[k] >= total) s_logK = -1;
}

static bool linkReady(const Reg &g) { return g.conn != BLE_HS_CONN_HANDLE_NONE && g.nonce[0] && hasKey(g); }
static bool linkSend(int k, const char *path, int kind) {
  Reg &g = s_reg[k];
  char msg[400], mac[17], q[400];
  g.seq++;
  snprintf(msg, sizeof(msg), "%s %lu %s", g.nonce, (unsigned long)g.seq, path);
  hmac16(g.key, msg, mac);
  snprintf(q, sizeof(q), "Q %lu %s %s", (unsigned long)g.seq, mac, path);
  taskENTER_CRITICAL(&s_mux);
  g.rxn = 0;
  g.rx[0] = 0;
  taskEXIT_CRITICAL(&s_mux);
  if (!linkWrite(k, q)) return false;
  g.waiting = true;
  g.kind = kind;
  g.sentAt = esp_timer_get_time();
  return true;
}
// what came in over the link: the nonce, or a whole answer
static void linkRx(int k) {
  Reg &g = s_reg[k];
  taskENTER_CRITICAL(&s_mux);
  int n = g.rxn;
  taskEXIT_CRITICAL(&s_mux);
  if (n < 3) return;
  const char *nl = strchr(g.rx, '\n');
  if (!nl) return;
  if (g.rx[0] == 'N' && g.rx[1] == ' ') {
    int l = (int)(nl - g.rx) - 2;
    if (l > 0 && l < (int)sizeof(g.nonce)) {
      memcpy(g.nonce, g.rx + 2, l);
      g.nonce[l] = 0;
      evlog("%s %d (%s): Bluetooth link up", NM(g), g.num, g.id);
    }
    taskENTER_CRITICAL(&s_mux);
    g.rxn = 0;
    taskEXIT_CRITICAL(&s_mux);
    g.polledAt = 0;  // ask for the units now
    bump();
    return;
  }
  if (g.rx[0] != 'R' || !g.waiting) {
    taskENTER_CRITICAL(&s_mux);
    g.rxn = 0;
    taskEXIT_CRITICAL(&s_mux);
    return;
  }
  unsigned long seq = 0, len = 0;
  if (sscanf(g.rx, "R %lu %lu", &seq, &len) != 2) return;
  if (seq != (unsigned long)g.seq) {  // a late answer to a request already given up
    taskENTER_CRITICAL(&s_mux);
    g.rxn = 0;
    taskEXIT_CRITICAL(&s_mux);
    return;
  }
  int have = n - (int)(nl + 1 - g.rx);
  if (have < (int)len) return;  // more to come
  g.waiting = false;
  if (len == 0) {  // refused: the key does not match (paired again elsewhere?)
    evlog("%s %d (%s): request refused - pair it again", NM(g), g.num, g.id);
    snprintf(s_swMsg, sizeof(s_swMsg), "refused - pair the CoreS3 again");
    taskENTER_CRITICAL(&s_mux);
    g.key[0] = 0;  // stop using it
    taskEXIT_CRITICAL(&s_mux);
    s_saveWant = true;  // written by bluetti_dpc_tick (this task's stack is in PSRAM: no flash writes here)
    linkDrop(k, "refused");
    bump();
    return;
  }
  if (len >= RX_MAX) len = RX_MAX - 1;
  memcpy(s_body, nl + 1, len);
  s_body[len] = 0;
  if (g.kind == 0) takeUnits(k, s_body, DPC_NET_BLE);
  else if (g.kind == 2) takeCells(k, s_body);
  else if (g.kind == 3) takeDetail(k, s_body);
  else if (g.kind == 5) takeStats(s_body);
  else if (g.kind == 6) takeCfg(s_body);
  else if (g.kind == 7) takeNear(s_body);
  else if (g.kind == 9) takeLog(k, s_body, (int)len);
  else if (g.kind == 10) g.via = strncmp(s_body, "ok", 2) == 0;
  else {
    // a settings request answers "ok" or why not; read the settings again
    if (g.kind == 1 || strncmp(s_body, "ok", 2) == 0) snprintf(s_swMsg, sizeof(s_swMsg), "sent");
    else snprintf(s_swMsg, sizeof(s_swMsg), "%.40s", s_body);
    if (s_cfgK == k) s_cfgWant = true;
    if (s_nlK == k) s_nlWant = true;
    g.polledAt = esp_timer_get_time() - 1500000;  // read the units again soon
    s_detAt = 0;
    bump();
  }
}

#include "dpc_server.h"

static void task(void *) {
  int64_t lookAt = 0, wifiAt = 0;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(100));
    int64_t now = esp_timer_get_time();
    // Firmware download: the C6 carries both Wi-Fi and Bluetooth. Let the
    // children go and stay off the air until it is done (they link again after).
    if (bluetti_ble_is_quiet()) {
      static int64_t dropAt = 0;
      if (now - dropAt > 5000000LL) {
        dropAt = now;
        for (int k = 0; k < s_nreg; k++)
          if (s_reg[k].conn != BLE_HS_CONN_HANDLE_NONE) linkDrop(k, "firmware download");
      }
      advTick(now);
      continue;
    }
    // ---- another Tab5 ----
    waitTick(now);
    askTick();
    advTick(now);
    srvTick(now);
    numberTick();
    // ---- Bluetooth links ----
    for (int k = 0; k < s_nreg; k++) {
      Reg &g = s_reg[k];
      if (g.conn == BLE_HS_CONN_HANDLE_NONE) continue;
      linkRx(k);
      if (!linkReady(g)) continue;
      if (g.waiting) {
        if (now - g.sentAt > (g.kind == 5 ? 90000000LL : 8000000LL)) {  // a year of STATS reads many files
          if (g.kind == 9 && ++s_logTries < 3) {  // a piece of the log got lost on the air: ask again
            g.waiting = false;
            continue;
          }
          if (s_logK == k) s_logK = -1;
          linkDrop(k, "no answer");
          g.waiting = false;
        }
        continue;
      }
      if (!g.tab && !g.toldUrl && bluetti_web_host()[0]) {  // its own page sends people to this Tab5's page
        g.toldUrl = true;
        char path[64];
        snprintf(path, sizeof(path), "/api/tab5?url=http://%s.local/", bluetti_web_host());
        linkSend(k, path, 4);
        continue;
      }
      if (!g.tab && (!g.viaAt || (g.via && now - g.viaAt > 600000000LL))) {  // its logs and clock go through this Tab5
        g.viaAt = now;
        time_t t = time(nullptr);
        char path[64];
        if (t > 1700000000) snprintf(path, sizeof(path), "/api/via?on=1&e=%lld", (long long)t);
        else {
          snprintf(path, sizeof(path), "/api/via?on=1");
          g.viaAt = now - 570000000LL;  // no clock here yet: again in half a minute
        }
        linkSend(k, path, 10);
        continue;
      }
      if (s_swWant && s_swK == k) {
        {  // the request without its values for settings (no Wi-Fi password in the log)
          char what[80];
          snprintf(what, sizeof(what), "%.79s", s_swPath);
          if (s_swKind == 8) {
            char *qm = strchr(what, '?');
            if (qm) *qm = 0;
          }
          evlog("%s %d (%s): %s (Bluetooth)", NM(g), g.num, g.id, what);
        }
        s_swWant = false;
        linkSend(k, s_swPath, s_swKind);
        continue;
      }
      if (s_cfgWant && s_cfgK == k) {
        s_cfgWant = false;
        linkSend(k, "/api/cfg", 6);
        continue;
      }
      if (s_nlWant && s_nlK == k) {
        s_nlWant = false;
        linkSend(k, "/api/near", 7);
        continue;
      }
      if (s_stWant && s_st.code / 100 == k) {
        s_stWant = false;
        char path[80];
        statsPath(path, sizeof(path));
        linkSend(k, path, 5);
        continue;
      }
      if (s_logK == k && now - g.polledAt < 4000000LL) {  // its log, between the unit reads
        char path[32];
        snprintf(path, sizeof(path), "/api/log?o=%d", s_logN[k]);
        linkSend(k, path, 9);
        continue;
      }
      int df = s_detFocus;
      if (df >= 0 && df / 100 == k && now - s_detAt > 1500000LL) {  // the single-unit screen: every 1.5 s
        s_detAt = now;
        char path[32];
        snprintf(path, sizeof(path), "/api/unit?st=%d", df % 100);
        linkSend(k, path, 3);
        continue;
      }
      int cf = s_cellFocus;
      if (cf >= 0 && cf / 100 == k && now - s_cellAt > 2000000LL && now - g.polledAt < 1500000LL) {
        s_cellAt = now;  // the CELL screen: cells every 2 s, between the unit reads
        char path[32];
        snprintf(path, sizeof(path), "/api/cells?st=%d", cf % 100);
        linkSend(k, path, 2);
        continue;
      }
      // the unit list: every 2 s, every 5 s while one unit is followed closely
      if (now - g.polledAt > ((df >= 0 && df / 100 == k) ? 5000000LL : 2000000LL)) {
        g.polledAt = now;
        linkSend(k, "/api/units", 0);
      }
    }
    // ---- Wi-Fi, for those without a Bluetooth link ----
    if (!s_swWant && now - wifiAt < 3000000LL) continue;
    wifiAt = now;
    bool wifiOk = bluetti_wifi_state() == BW_CONNECTED;
    bool missing = false;
    for (int k = 0; k < s_nreg; k++) {
      Reg &g = s_reg[k];
      if (linkReady(g)) continue;
      if (g.tab) {  // Bluetooth only: works without any Wi-Fi
        if (g.net == DPC_NET_LOOKING && now - g.seenAt > 60000000LL) { g.net = DPC_NET_UNSEEN; bump(); }
        continue;
      }
      if (!wifiOk) {
        if (g.net == DPC_NET_WIFI) { g.net = DPC_NET_LOOKING; bump(); }
        continue;
      }
      if (s_swWant && s_swK == k && s_swKind == 8) {  // settings never go over plain Wi-Fi
        snprintf(s_swMsg, sizeof(s_swMsg), "needs the Bluetooth link");
        s_swWant = false;
        bump();
      }
      if (s_swWant && s_swK == k && g.ip[0]) {
        char url[360], b[256];
        snprintf(url, sizeof(url), "http://%s%s", g.ip, s_swPath);
        int r = httpGet(url, b, sizeof(b));
        snprintf(s_swMsg, sizeof(s_swMsg), r >= 0 ? "sent" : "no answer from the CoreS3");
        evlog("%s %d (%s): %s (Wi-Fi): %s", NM(g), g.num, g.id, s_swPath, r >= 0 ? "sent" : "no answer");
        s_swWant = false;
        vTaskDelay(pdMS_TO_TICKS(800));
      }
      bool ok = g.ip[0] && wifiUnits(k);
      if (ok && s_stWant && s_st.code / 100 == k) {  // STATS over Wi-Fi
        s_stWant = false;
        char path[80], url[112];
        statsPath(path, sizeof(path));
        snprintf(url, sizeof(url), "http://%s%s", g.ip, path);
        if (httpGetLong(url, s_body, RX_MAX) > 0) takeStats(s_body);
        else takeStats("{}");
      }
      int dfw = s_detFocus;
      if (ok && dfw >= 0 && dfw / 100 == k) {  // the single-unit screen over Wi-Fi
        char url[64];
        snprintf(url, sizeof(url), "http://%s/api/unit?st=%d", g.ip, dfw % 100);
        if (httpGet(url, s_body, RX_MAX) > 0) takeDetail(k, s_body);
      }
      int cf = s_cellFocus;
      if (ok && cf >= 0 && cf / 100 == k) {  // the CELL screen over Wi-Fi
        char url[64];
        snprintf(url, sizeof(url), "http://%s/api/cells?st=%d", g.ip, cf % 100);
        if (httpGet(url, s_body, RX_MAX) > 0) takeCells(k, s_body);
      }
      if (!ok) {
        missing = true;
        if (g.net == DPC_NET_WIFI) { g.net = DPC_NET_LOOKING; bump(); }
        // a minute without an answer either way: not here
        if (g.net == DPC_NET_LOOKING && now - g.seenAt > 60000000LL && lookAt) {
          g.net = DPC_NET_UNSEEN;
          bump();
        }
      }
    }
    if (s_swWant && s_swK < s_nreg && !linkReady(s_reg[s_swK]) && (!wifiOk || !s_reg[s_swK].ip[0])) {
      snprintf(s_swMsg, sizeof(s_swMsg), "no answer from the CoreS3");
      s_swWant = false;
      bump();
    }
    bool noIp = false;  // linked over Bluetooth but its address on this Wi-Fi not known (for its pages)
    for (int k = 0; k < s_nreg; k++)
      if (!s_reg[k].tab && !s_reg[k].ip[0] && !s_reg[k].via) noIp = true;
    if (wifiOk && ((missing && now - lookAt > 15000000LL) || (noIp && now - lookAt > 60000000LL))) {  // look again
      lookAt = now;
      lookUp();
    }
  }
}

void bluetti_dpc_forget(int k) {
  if (k < 0 || k >= s_nreg) return;
  if (s_reg[k].conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(s_reg[k].conn, BLE_ERR_REM_USER_CONN_TERM);
  vTaskDelay(pdMS_TO_TICKS(300));  // let the link go before the slots move
  taskENTER_CRITICAL(&s_mux);
  for (int j = k; j + 1 < s_nreg; j++) memcpy(&s_reg[j], &s_reg[j + 1], sizeof(Reg));
  s_nreg--;
  resetReg(s_reg[s_nreg]);
  for (int j = 0; s_srv && j < SRV_MAX; j++) s_srv[j].k = -1;  // the places have moved
  taskEXIT_CRITICAL(&s_mux);
  saveList();
  bump();
}

static void peerUiTick();
void bluetti_dpc_tick(void) {  // UI loop: what the PSRAM-stack task may not do itself
  peerUiTick();
  if (s_saveWant) {
    s_saveWant = false;
    saveList();
  }
  if (s_noNew) {
    bluetti_tab_no_set(s_noNew);
    evlog("Tab5 link: the other one has this number too - this is Tab5 %d from the next start", s_noNew);
    s_noNew = 0;
    bump();
  }
}
void bluetti_dpc_begin(void) {
  s_reg = (Reg *)heap_caps_calloc(DPC_MAX, sizeof(Reg), MALLOC_CAP_SPIRAM);
  s_body = (char *)heap_caps_malloc(RX_MAX, MALLOC_CAP_SPIRAM);
  stkLoad();
  s_srv = (Srv *)heap_caps_calloc(SRV_MAX, sizeof(Srv), MALLOC_CAP_SPIRAM);
  if (!s_reg || !s_body || !s_srv) return;
  for (int i = 0; i < SRV_MAX; i++) { s_srv[i].conn = BLE_HS_CONN_HANDLE_NONE; s_srv[i].k = -1; }
  for (int k = 0; k < DPC_MAX; k++) resetReg(s_reg[k]);
  loadList();
  int64_t now = esp_timer_get_time();
  for (int k = 0; k < s_nreg; k++) s_reg[k].seenAt = now;
  // stack in PSRAM: internal RAM is short and gets cut into pieces (it only talks
  // over the network and Bluetooth; NVS writes go through bluetti_dpc_tick)
  xTaskCreatePinnedToCoreWithCaps(task, "dpc", 12288, nullptr, 2, nullptr, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
