// Standalone CoreS3s looked after by the Tab5 (see bluetti_dpc.h).
#include "bluetti_dpc.h"
#include "bluetti_ble.h"
#include "bluetti_wifi.h"
#include "bluetti_bb.h"

#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cstdarg>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_http_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "mdns.h"
#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_uuid.h"

static const char *TAG = "dpc";

// from bluetti_ble.cpp: one extra link at a time, BLUETTI stations first
bool bluetti_ble_ext_connect(const ble_addr_t *addr, ble_gap_event_fn *cb, void *arg);
void bluetti_ble_ext_done(bool connecting_done);
extern "C" void ui_event(int unit, const char *text, const char *src);
static void bluetti_events_add(const char *fmt, ...) {
  char b[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof(b), fmt, ap);
  va_end(ap);
  ui_event(-1, b, "");
}

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile unsigned s_sig = 1;
static void bump() { s_sig = s_sig + 1; }

// 8c3e0001-5d2a-4b1e-9f6a-0d1f2e3c4b5a and its characteristics ...0002 / ...0003
static const ble_uuid128_t U_SVC = BLE_UUID128_INIT(0x5a, 0x4b, 0x3c, 0x2e, 0x1f, 0x0d, 0x6a, 0x9f, 0x1e, 0x4b, 0x2a,
                                                    0x5d, 0x01, 0x00, 0x3e, 0x8c);
static const ble_uuid128_t U_DATA = BLE_UUID128_INIT(0x5a, 0x4b, 0x3c, 0x2e, 0x1f, 0x0d, 0x6a, 0x9f, 0x1e, 0x4b, 0x2a,
                                                     0x5d, 0x02, 0x00, 0x3e, 0x8c);
static const ble_uuid128_t U_STATE = BLE_UUID128_INIT(0x5a, 0x4b, 0x3c, 0x2e, 0x1f, 0x0d, 0x6a, 0x9f, 0x1e, 0x4b, 0x2a,
                                                      0x5d, 0x03, 0x00, 0x3e, 0x8c);

// ---------------- registered list (NVS "dpc" / "ids": "E483DC,A1B2C3") ----------------
struct Reg {
  char id[8];
  dpc_net_t net;
  char ip[20];
  char ver[24];
  int64_t seenAt;  // last good answer
  int nu;
  dpc_unit_t u[DPC_UNITS];
};
static Reg s_reg[DPC_MAX];
static int s_nreg = 0;

static void saveList() {
  char b[DPC_MAX * 8 + 4] = {0};
  for (int k = 0; k < s_nreg; k++) {
    if (k) strcat(b, ",");
    strcat(b, s_reg[k].id);
  }
  nvs_handle_t h;
  if (nvs_open("dpc", NVS_READWRITE, &h) == ESP_OK) {
    nvs_set_str(h, "ids", b);
    nvs_commit(h);
    nvs_close(h);
  }
}
static void loadList() {
  char b[DPC_MAX * 8 + 4] = {0};
  size_t n = sizeof(b);
  nvs_handle_t h;
  if (nvs_open("dpc", NVS_READONLY, &h) != ESP_OK) return;
  if (nvs_get_str(h, "ids", b, &n) != ESP_OK) b[0] = 0;
  nvs_close(h);
  s_nreg = 0;
  for (char *p = b; *p && s_nreg < DPC_MAX;) {
    char *e = strchr(p, ',');
    int l = e ? (int)(e - p) : (int)strlen(p);
    if (l == 6) {
      memset(&s_reg[s_nreg], 0, sizeof(Reg));
      memcpy(s_reg[s_nreg].id, p, 6);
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
static void addReg(const char *id) {
  taskENTER_CRITICAL(&s_mux);
  bool added = false;
  if (regOf(id) < 0 && s_nreg < DPC_MAX) {
    memset(&s_reg[s_nreg], 0, sizeof(Reg));
    snprintf(s_reg[s_nreg].id, sizeof(s_reg[0].id), "%s", id);
    s_nreg++;
    added = true;
  }
  taskEXIT_CRITICAL(&s_mux);
  if (added) saveList();
  bump();
}

int bluetti_dpc_count(void) { return s_nreg; }
const char *bluetti_dpc_id(int k) { return (k >= 0 && k < s_nreg) ? s_reg[k].id : ""; }
void bluetti_dpc_forget(int k) {
  if (k < 0 || k >= s_nreg) return;
  taskENTER_CRITICAL(&s_mux);
  for (int j = k; j + 1 < s_nreg; j++) s_reg[j] = s_reg[j + 1];
  s_nreg--;
  taskEXIT_CRITICAL(&s_mux);
  saveList();
  bump();
}
dpc_net_t bluetti_dpc_net(int k) { return (k >= 0 && k < s_nreg) ? s_reg[k].net : DPC_NET_UNSEEN; }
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

// ---------------- nearby CoreS3 adverts ----------------
struct Near {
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
static volatile bool s_pwant = false;   // connect at its next advert
static int64_t s_pwantAt = 0;
static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_hData = 0, s_hState = 0, s_svcStart = 0, s_svcEnd = 0;
static int64_t s_askAt = 0;
static char s_payload[260];
static esp_timer_handle_t s_poll = nullptr;

static int gap_cb(struct ble_gap_event *event, void *arg);

bool bluetti_dpc_on_adv(const struct ble_gap_disc_desc *d) {
  struct ble_hs_adv_fields f;
  if (ble_hs_adv_parse_fields(&f, d->data, d->length_data) != 0) return false;
  char n[32] = {0};
  if (f.name && f.name_len > 0) memcpy(n, f.name, f.name_len < 31 ? f.name_len : 31);
  bool byName = strncmp(n, "DPCoreS3-", 9) == 0;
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
  if (byName && strncmp(e.id, n + 9, 6) != 0) {
    snprintf(e.id, sizeof(e.id), "%.6s", n + 9);
    newId = true;
  }
  e.type = d->addr.type;
  e.rssi = d->rssi;
  e.seen = now;
  taskEXIT_CRITICAL(&s_mux);
  if (newId) bump();

  if (s_pwant && !memcmp(s_pmac, d->addr.val, 6) && d->event_type != BLE_HCI_ADV_RPT_EVTYPE_SCAN_RSP) {
    if (bluetti_ble_ext_connect(&d->addr, gap_cb, nullptr)) {
      s_pwant = false;
      ESP_LOGI(TAG, "pair: connecting to %s", s_pid);
    }
  }
  return true;
}

int bluetti_dpc_near_count(void) {
  // gone quiet for 2.5 minutes: off the list (the CoreS3 advertises for 2)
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
  if (registered) *registered = regOf(e.id) >= 0;
  return true;
}

// ---------------- pairing over Bluetooth ----------------
static void pairEnd(dpc_pair_t st) {
  if (s_poll) esp_timer_stop(s_poll);
  s_pair = st;
  s_pwant = false;
  if (s_conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
  bluetti_events_add("CoreS3 %s pairing: %s", s_pid,
                     st == DPC_PAIR_DONE ? "registered" : st == DPC_PAIR_REFUSED ? "refused on the CoreS3" : "failed");
  bump();
}

static int on_state_read(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *) {
  if (s_pair != DPC_PAIR_ASKING) return 0;
  if (err->status != 0 || !attr) return 0;  // try again at the next tick
  char v = 0;
  if (OS_MBUF_PKTLEN(attr->om) > 0) os_mbuf_copydata(attr->om, 0, 1, &v);
  if (v == '1') {
    addReg(s_pid);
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

static int on_written(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *, void *) {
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
static void writePayload() {
  if (!s_hData || !s_hState) {
    ESP_LOGW(TAG, "pair: service not complete");
    pairEnd(DPC_PAIR_FAILED);
    return;
  }
  struct os_mbuf *om = ble_hs_mbuf_from_flat(s_payload, strlen(s_payload));
  if (!om || ble_gattc_write_long(s_conn, s_hData, 0, om, on_written, nullptr) != 0) pairEnd(DPC_PAIR_FAILED);
}
static int on_chr(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_chr *chr, void *) {
  if (err->status == 0 && chr) {
    if (ble_uuid_cmp(&chr->uuid.u, &U_DATA.u) == 0) s_hData = chr->val_handle;
    if (ble_uuid_cmp(&chr->uuid.u, &U_STATE.u) == 0) s_hState = chr->val_handle;
    return 0;
  }
  if (err->status == BLE_HS_EDONE) writePayload();
  else pairEnd(DPC_PAIR_FAILED);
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
static int on_mtu(uint16_t conn, const struct ble_gatt_error *, uint16_t, void *) {
  if (ble_gattc_disc_svc_by_uuid(conn, &U_SVC.u, on_svc, nullptr) != 0) pairEnd(DPC_PAIR_FAILED);
  return 0;
}

static int gap_cb(struct ble_gap_event *event, void *) {
  switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
      if (event->connect.status == 0) {
        s_conn = event->connect.conn_handle;
        s_hData = s_hState = s_svcStart = s_svcEnd = 0;
        if (s_pair != DPC_PAIR_CONNECTING) {
          ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);  // cancelled meanwhile
        } else if (ble_gattc_exchange_mtu(s_conn, on_mtu, nullptr) != 0) {
          on_mtu(s_conn, nullptr, 0, nullptr);
        }
      } else if (s_pair == DPC_PAIR_CONNECTING) {
        s_pair = DPC_PAIR_FAILED;
        bump();
      }
      bluetti_ble_ext_done(true);
      break;
    case BLE_GAP_EVENT_DISCONNECT:
      s_conn = BLE_HS_CONN_HANDLE_NONE;
      if (s_pair == DPC_PAIR_CONNECTING || s_pair == DPC_PAIR_ASKING) {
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
  if (s_pair == DPC_PAIR_CONNECTING || s_pair == DPC_PAIR_ASKING) return false;
  if (i < 0 || i >= s_nnear || !s_near[i].id[0]) return false;
  const char *ss1 = bluetti_wifi_saved(0), *ss2 = bluetti_wifi_saved(1);
  snprintf(s_pid, sizeof(s_pid), "%s", s_near[i].id);
  if (!ss1[0] && !ss2[0]) {
    s_pair = DPC_PAIR_NOWIFI;
    bump();
    return false;
  }
  snprintf(s_payload, sizeof(s_payload), "DP1\nTab5\n%s\n%s\n%s\n%s\n%d\n", ss1, bluetti_wifi_saved_pass(0), ss2,
           bluetti_wifi_saved_pass(1), bluetti_wifi_mode());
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
void bluetti_dpc_pair_clear(void) {
  if (s_pair == DPC_PAIR_CONNECTING || s_pair == DPC_PAIR_ASKING) {
    s_pwant = false;
    if (s_poll) esp_timer_stop(s_poll);
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
  }
  s_pair = DPC_PAIR_IDLE;
  bump();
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

static bool readUnits(int k, const char *ip) {
  static char body[4096];
  char url[64];
  snprintf(url, sizeof(url), "http://%s/api/units", ip);
  if (httpGet(url, body, sizeof(body)) <= 0) return false;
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
  taskENTER_CRITICAL(&s_mux);
  Reg &r = s_reg[k];
  bool changed = r.nu != nu || memcmp(r.u, u, nu * sizeof(dpc_unit_t)) != 0 || r.net != DPC_NET_ONLINE;
  memcpy(r.u, u, nu * sizeof(dpc_unit_t));
  r.nu = nu;
  r.net = DPC_NET_ONLINE;
  r.seenAt = esp_timer_get_time();
  snprintf(r.ver, sizeof(r.ver), "%s", ver);
  taskEXIT_CRITICAL(&s_mux);
  if (changed) bump();
  return true;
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
    for (mdns_ip_addr_t *a = r->addr; a; a = a->next) {
      if (a->addr.type != ESP_IPADDR_TYPE_V4) continue;
      char ip[20];
      snprintf(ip, sizeof(ip), IPSTR, IP2STR(&a->addr.u_addr.ip4));
      if (strcmp(ip, s_reg[k].ip)) {
        taskENTER_CRITICAL(&s_mux);
        snprintf(s_reg[k].ip, sizeof(s_reg[k].ip), "%s", ip);
        taskEXIT_CRITICAL(&s_mux);
        bluetti_events_add("CoreS3 %s found on Wi-Fi at %s", s_reg[k].id, ip);
        bump();
      }
      break;
    }
  }
  mdns_query_results_free(res);
}

// one switch request at a time
static volatile bool s_swWant = false;
static int s_swK, s_swSt;
static bool s_swAc, s_swOn;
static char s_swMsg[48] = "";
bool bluetti_dpc_switch(int k, int st, bool ac, bool on) {
  if (s_swWant || k < 0 || k >= s_nreg || s_reg[k].net != DPC_NET_ONLINE) return false;
  s_swK = k;
  s_swSt = st;
  s_swAc = ac;
  s_swOn = on;
  snprintf(s_swMsg, sizeof(s_swMsg), "sending...");
  s_swWant = true;
  bump();
  return true;
}
const char *bluetti_dpc_switch_msg(void) { return s_swMsg; }

static void task(void *) {
  int64_t lookAt = 0;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(s_swWant ? 50 : 3000));
    if (bluetti_wifi_state() != BW_CONNECTED || s_nreg == 0) {
      bool ch = false;
      for (int k = 0; k < s_nreg; k++)
        if (s_reg[k].net != DPC_NET_LOOKING) { s_reg[k].net = DPC_NET_LOOKING; ch = true; }
      if (ch) bump();
      continue;
    }
    if (s_swWant) {
      char url[96], b[256];
      int k = s_swK;
      snprintf(url, sizeof(url), "http://%s/api/%s?st=%d&on=%d&confirm=1", s_reg[k].ip, s_swAc ? "ac" : "dc", s_swSt,
               s_swOn ? 1 : 0);
      int r = httpGet(url, b, sizeof(b));
      snprintf(s_swMsg, sizeof(s_swMsg), r >= 0 ? "sent" : "no answer from the CoreS3");
      bluetti_events_add("CoreS3 %s unit %d %s %s: %s", s_reg[k].id, s_swSt, s_swAc ? "AC" : "DC", s_swOn ? "on" : "off",
                         r >= 0 ? "sent" : "no answer");
      s_swWant = false;
      vTaskDelay(pdMS_TO_TICKS(800));  // let the unit change before reading again
      readUnits(k, s_reg[k].ip);
      continue;
    }
    int64_t now = esp_timer_get_time();
    bool missing = false;
    for (int k = 0; k < s_nreg; k++) {
      bool ok = s_reg[k].ip[0] && readUnits(k, s_reg[k].ip);
      if (!ok) {
        missing = true;
        // a minute without an answer (and not found by mDNS): another network
        if (s_reg[k].net != DPC_NET_UNSEEN && now - s_reg[k].seenAt > 60000000LL && now - lookAt < 30000000LL &&
            lookAt) {
          s_reg[k].net = DPC_NET_UNSEEN;
          bump();
        }
      }
    }
    if (missing && now - lookAt > 15000000LL) {  // look again every 15 s while one is missing
      lookAt = now;
      lookUp();
    }
  }
}

void bluetti_dpc_begin(void) {
  loadList();
  int64_t now = esp_timer_get_time();
  for (int k = 0; k < s_nreg; k++) s_reg[k].seenAt = now;
  xTaskCreatePinnedToCore(task, "dpc", 6144, nullptr, 2, nullptr, 1);
}
