// Part of bluetti_dpc.cpp: the other side of the link, so that a Tab5 can look at another
// Tab5's units as it does at a CoreS3's. The same service, requests and signature; one
// Bluetooth link carries both directions (who has the higher id calls, see peer_logic.h).
// Pairing: both show the page; the one that is tapped shows its public key, the other
// answers with its own, both show six digits made from the secret the two get. Neither
// the key nor any Wi-Fi password goes over the air.
#include "mbedtls/ecdh.h"
#include "mbedtls/sha256.h"
#include "bluetti_ota.h"
#include "bluetti_dongle.h"
#include "bluetti_voice.h"
#include "bluetti_tether.h"
#include "bluetti_light.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "esp_mac.h"

int ui_unit_json(int st, char *b, int n);  // main.cpp: all the single-unit screen shows
extern "C" void ui_event_output(int unit, int which, int value, const char *src);

static const char *myId() {
  static char id[8] = "";
  if (!id[0]) {
    uint8_t m[6] = {0};
    esp_read_mac(m, ESP_MAC_BASE);
    snprintf(id, sizeof(id), "%02X%02X%02X", m[3], m[4], m[5]);
  }
  return id;
}
// ---------------- keys ----------------
static int rnd(void *, unsigned char *p, size_t n) { esp_fill_random(p, n); return 0; }
struct Ecc {
  bool have = false;
  mbedtls_ecp_group g;
  mbedtls_mpi d;
  mbedtls_ecp_point q;
  uint8_t pub[65];
  bool make() {
    if (!have) { mbedtls_ecp_group_init(&g); mbedtls_mpi_init(&d); mbedtls_ecp_point_init(&q); }
    have = true;
    size_t l = 0;
    return mbedtls_ecp_group_load(&g, MBEDTLS_ECP_DP_SECP256R1) == 0 && mbedtls_ecp_gen_keypair(&g, &d, &q, rnd, nullptr) == 0 &&
           mbedtls_ecp_point_write_binary(&g, &q, MBEDTLS_ECP_PF_UNCOMPRESSED, &l, pub, 65) == 0 && l == 65;
  }
  // the shared key (32 hex) and the six digits; caller: this side tapped the other
  bool share(const uint8_t *other, bool caller, char key[33], char code[8]) {
    mbedtls_ecp_point o;
    mbedtls_mpi z;
    mbedtls_ecp_point_init(&o);
    mbedtls_mpi_init(&z);
    uint8_t in[32 + 130], h[32];
    bool ok = mbedtls_ecp_point_read_binary(&g, &o, other, 65) == 0 && mbedtls_ecp_check_pubkey(&g, &o) == 0 &&
              mbedtls_ecdh_compute_shared(&g, &z, &o, &d, rnd, nullptr) == 0 && mbedtls_mpi_write_binary(&z, in, 32) == 0;
    mbedtls_ecp_point_free(&o);
    mbedtls_mpi_free(&z);
    if (!ok) return false;
    memcpy(in + 32, caller ? pub : other, 65);
    memcpy(in + 97, caller ? other : pub, 65);
    mbedtls_sha256(in, sizeof(in), h, 0);
    for (int i = 0; i < 16; i++) snprintf(key + i * 2, 3, "%02x", h[i]);
    const uint32_t c = (uint32_t)h[16] << 24 | (uint32_t)h[17] << 16 | (uint32_t)h[18] << 8 | h[19];
    snprintf(code, 8, "%06u", (unsigned)(c % 1000000));
    return true;
  }
};
static Ecc s_ecc;
// ---- StickS3 remotes: they call and ask, are never asked themselves ----
#define STK_MAX 3
#define STK_K 100  // Srv.k of a stick: STK_K + its place
struct Stick { char id[8], key[33]; };
static Stick s_stk[STK_MAX];
static volatile int s_nstk = 0;
static volatile bool s_stkSave = false;
static volatile int s_lightWant = -1, s_hotWant = 0;  // done by the UI loop (flash writes)
static void stkLoad() {
  char b[STK_MAX * 48] = "";
  size_t n = sizeof(b);
  nvs_handle_t h;
  if (nvs_open("dpc", NVS_READONLY, &h) != ESP_OK) return;
  if (nvs_get_str(h, "stk", b, &n) != ESP_OK) b[0] = 0;
  nvs_close(h);
  for (char *p = b; *p && s_nstk < STK_MAX;) {
    Stick t = {};
    if (sscanf(p, "%6[0-9A-F]:%32[0-9a-f]", t.id, t.key) == 2 && strlen(t.key) == 32) { s_stk[s_nstk] = t; s_nstk = s_nstk + 1; }
    char *c = strchr(p, ',');
    if (!c) break;
    p = c + 1;
  }
}
static void stkSave() {
  char b[STK_MAX * 48] = "";
  for (int i = 0; i < s_nstk; i++) snprintf(b + strlen(b), sizeof(b) - strlen(b), "%s:%s,", s_stk[i].id, s_stk[i].key);
  nvs_handle_t h;
  if (nvs_open("dpc", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_str(h, "stk", b);
  nvs_commit(h);
  nvs_close(h);
}
static void toHex(const uint8_t *d, int n, char *o) { for (int i = 0; i < n; i++) snprintf(o + i * 2, 3, "%02x", d[i]); }
static bool fromHex(const char *s, uint8_t *d, int n) {
  for (int i = 0; i < n; i++) {
    unsigned v;
    if (!s[i * 2] || !s[i * 2 + 1] || sscanf(s + i * 2, "%2x", &v) != 1) return false;
    d[i] = (uint8_t)v;
  }
  return true;
}

// ---------------- the service ----------------
struct Srv {  // one device linked to us
  uint16_t conn;
  int64_t at;
  int k;  // which peer, -1 not known yet
  bool hello, want;
  char nonce[20];
  uint32_t seq;
  int64_t heard;  // its last request
  bool ending;    // told to go, the radio has not said so yet
  int lamp;  // what a stick was told last: Hz * 16 + level, 0 nothing
  char q[400];
};
#define SRV_MAX 8
static Srv *s_srv = nullptr;  // PSRAM
static uint16_t s_hvData, s_hvState, s_hvReq, s_hvRsp;
static volatile int s_wPhase = 0;       // the pairing page: 0 closed, 1 open, 2 somebody asks, 3 linked, 4 refused
static volatile bool s_wOpen = false, s_wGot = false, s_wMade = false;
static int64_t s_wAt = 0;
static char s_wState[136] = "2";        // what the caller reads: "0" + our public key, "1" yes, "2" no
static char s_wIn[200];                 // what it wrote
static char s_wId[8], s_wKey[33], s_wCode[8];
static bool s_svcOk = false, s_peerAdv = false;
static volatile int s_stkWhy = 0, s_stkLost = 0;  // for EVENTS, written by the dpc task
static int stkLinks();
static bool s_wStick = false;  // the one that asks is a stick
int bluetti_peer_sticks(void) { return s_nstk; }
int bluetti_peer_sticks_linked(void) { return stkLinks(); }
const char *bluetti_peer_stick(int i, bool *linked) {
  *linked = false;
  for (int j = 0; s_srv && j < SRV_MAX; j++) if (s_srv[j].conn != BLE_HS_CONN_HANDLE_NONE && s_srv[j].k == STK_K + i) *linked = true;
  return s_stk[i].id;
}
static int stkLinks() {
  int n = 0;
  for (int j = 0; s_srv && j < SRV_MAX; j++) if (s_srv[j].conn != BLE_HS_CONN_HANDLE_NONE && s_srv[j].k >= STK_K) n++;
  return n;
}
void bluetti_peer_stick_forget(int i) {
  if (i < 0 || i >= s_nstk) return;
  uint16_t c[SRV_MAX];
  int n = 0;
  taskENTER_CRITICAL(&s_mux);
  for (int j = 0; s_srv && j < SRV_MAX; j++) if (s_srv[j].conn != BLE_HS_CONN_HANDLE_NONE && s_srv[j].k >= STK_K) c[n++] = s_srv[j].conn;
  for (int j = i; j + 1 < s_nstk; j++) s_stk[j] = s_stk[j + 1];
  s_nstk = s_nstk - 1;
  taskEXIT_CRITICAL(&s_mux);
  while (n) ble_gap_terminate(c[--n], BLE_ERR_REM_USER_CONN_TERM);  // the others come back by themselves
  s_stkSave = true;
  bump();
}
bool bluetti_peer_is_stick(void) { return s_wStick; }

static Srv *srvOf(uint16_t conn, bool make) {
  if (!s_srv) return nullptr;
  for (int i = 0; i < SRV_MAX; i++) if (s_srv[i].conn == conn) return &s_srv[i];
  if (make)
    for (int i = 0; i < SRV_MAX; i++)
      if (s_srv[i].conn == BLE_HS_CONN_HANDLE_NONE) {
        memset(&s_srv[i], 0, sizeof(Srv));
        s_srv[i].conn = conn;
        s_srv[i].k = -1;
        s_srv[i].at = s_srv[i].heard = esp_timer_get_time();
        return &s_srv[i];
      }
  return nullptr;
}
static void srvGone(uint16_t conn) {
  taskENTER_CRITICAL(&s_mux);
  if (Srv *s = srvOf(conn, false)) { if (s->k >= STK_K) bump(); memset(s, 0, sizeof(Srv)); s->conn = BLE_HS_CONN_HANDLE_NONE; s->k = -1; }
  taskEXIT_CRITICAL(&s_mux);
}
enum { V_DATA = 1, V_STATE, V_REQ, V_RSP };
static int srv_access(uint16_t conn, uint16_t, struct ble_gatt_access_ctxt *c, void *arg) {
  const int id = (int)(intptr_t)arg;
  if (c->op == BLE_GATT_ACCESS_OP_READ_CHR && id == V_STATE) {
    char v[136];
    taskENTER_CRITICAL(&s_mux);
    memcpy(v, s_wState, sizeof(v));
    taskEXIT_CRITICAL(&s_mux);
    return os_mbuf_append(c->om, v, strlen(v)) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
  }
  if (c->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
  static char b[400];  // the host task only
  const int n = OS_MBUF_PKTLEN(c->om);
  if (n <= 0 || n >= (int)sizeof(b)) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
  os_mbuf_copydata(c->om, 0, n, b);
  b[n] = 0;
  taskENTER_CRITICAL(&s_mux);
  if (id == V_DATA) {
    if (s_wPhase == 1 && s_wMade && !s_wGot && n < (int)sizeof(s_wIn) && (!strncmp(b, "DT1\n", 4) || !strncmp(b, "DS1\n", 4))) {
      memcpy(s_wIn, b, n + 1);
      s_wGot = true;
    }
  } else if (id == V_REQ) {
    if (Srv *s = srvOf(conn, true)) {
      s->heard = esp_timer_get_time();
      if (!strcmp(b, "HELLO")) s->hello = true;
      else if (b[0] == 'Q' && !s->want) { memcpy(s->q, b, n + 1); s->want = true; }
    }
  }
  taskEXIT_CRITICAL(&s_mux);
  return 0;
}
void bluetti_peer_setup(void) {  // before the Bluetooth host starts
  static struct ble_gatt_chr_def ch[5];
  static struct ble_gatt_svc_def sv[2];
  memset(ch, 0, sizeof(ch));
  memset(sv, 0, sizeof(sv));
  const ble_uuid_t *u[4] = {&U_DATA.u, &U_STATE.u, &U_REQ.u, &U_RSP.u};
  uint16_t *h[4] = {&s_hvData, &s_hvState, &s_hvReq, &s_hvRsp};
  static const ble_gatt_chr_flags F[4] = {BLE_GATT_CHR_F_WRITE, BLE_GATT_CHR_F_READ, BLE_GATT_CHR_F_WRITE, BLE_GATT_CHR_F_NOTIFY};
  for (int i = 0; i < 4; i++) {
    ch[i].uuid = u[i];
    ch[i].access_cb = srv_access;
    ch[i].arg = (void *)(intptr_t)(i + 1);
    ch[i].flags = F[i];
    ch[i].val_handle = h[i];
  }
  sv[0].type = BLE_GATT_SVC_TYPE_PRIMARY;
  sv[0].uuid = &U_SVC.u;
  sv[0].characteristics = ch;
  if (!bluetti_tether_started()) {  // else the iPhone helper has done it
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_svc_gap_device_name_set(bluetti_tab_name());
  }
  int rc = ble_gatts_count_cfg(sv);
  if (rc == 0) rc = ble_gatts_add_svcs(sv);
  s_svcOk = rc == 0;
  if (rc) ESP_LOGE(TAG, "peer service not added (%d)", rc);
}

// ---------------- being found ----------------
static int srv_gap(struct ble_gap_event *ev, void *) {
  switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT:
      s_peerAdv = false;
      if (ev->connect.status == 0) {
        taskENTER_CRITICAL(&s_mux);
        const bool ok = srvOf(ev->connect.conn_handle, true) != nullptr;
        taskEXIT_CRITICAL(&s_mux);
        if (!ok) ble_gap_terminate(ev->connect.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
      }
      break;
    case BLE_GAP_EVENT_ADV_COMPLETE: s_peerAdv = false; break;
    case BLE_GAP_EVENT_DISCONNECT:
      for (int i = 0; s_srv && i < SRV_MAX; i++)
        if (s_srv[i].conn == ev->disconnect.conn.conn_handle && s_srv[i].k >= STK_K) { s_stkWhy = ev->disconnect.reason; s_stkLost = s_stkLost + 1; }
      srvGone(ev->disconnect.conn.conn_handle);
      if (regOfConn(ev->disconnect.conn.conn_handle) >= 0) return link_gap(ev, nullptr);
      break;
    case BLE_GAP_EVENT_NOTIFY_RX:
    case BLE_GAP_EVENT_MTU:
      return link_gap(ev, nullptr);
    default: break;
  }
  return 0;
}
static void advTick(int64_t now) {
  static int64_t at = 0;
  static int lastRc = 0, lastFast = -1;
  if (now - at < 1000000LL) return;
  at = now;
  if (!s_svcOk || !ble_hs_synced()) return;
  if (s_peerAdv && !ble_gap_adv_active()) s_peerAdv = false;  // ended without a word: start it again
  bool want = false;
  const bool fast = s_wPhase == 1 && s_wMade;
  for (int k = 0; k < s_nreg; k++)
    if (s_reg[k].tab && hasKey(s_reg[k]) && s_reg[k].conn == BLE_HS_CONN_HANDLE_NONE && !peer_calls(myId(), s_reg[k].id)) want = true;
  want = (want || fast || stkLinks() < s_nstk) && !bluetti_ble_is_quiet();
  if (want && !s_peerAdv && ble_gap_adv_active()) {  // the iPhone helper's: there is only one
    static bool told = false;
    if (!told) evlog("Tab5 link: waiting, the iPhone helper (Bluetooth way) is advertising");
    told = true;
    return;
  }
  if (s_peerAdv && (!want || (int)fast != lastFast)) { ble_gap_adv_stop(); s_peerAdv = false; }
  if (!want || s_peerAdv) return;
  struct ble_hs_adv_fields f, r;
  memset(&f, 0, sizeof(f));
  memset(&r, 0, sizeof(r));
  static ble_uuid128_t u = U_SVC;
  char n[16];
  snprintf(n, sizeof(n), "DPTab5-%s", myId());
  f.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
  f.uuids128 = &u;
  f.num_uuids128 = 1;
  f.uuids128_is_complete = 1;
  r.name = (const uint8_t *)n;
  r.name_len = (uint8_t)strlen(n);
  r.name_is_complete = 1;
  int rc = ble_gap_adv_set_fields(&f);
  if (rc == 0) rc = ble_gap_adv_rsp_set_fields(&r);
  struct ble_gap_adv_params p;
  memset(&p, 0, sizeof(p));
  p.conn_mode = BLE_GAP_CONN_MODE_UND;
  p.disc_mode = BLE_GAP_DISC_MODE_GEN;
  p.itvl_min = fast ? 160 : 400;  // 100 ms with the page open, else 250
  p.itvl_max = fast ? 200 : 480;
  uint8_t own = 0;
  ble_hs_id_infer_auto(0, &own);
  if (rc == 0) rc = ble_gap_adv_start(own, nullptr, BLE_HS_FOREVER, &p, srv_gap, nullptr);
  s_peerAdv = rc == 0;
  lastFast = fast;
  if (rc != lastRc) { lastRc = rc; if (rc) evlog("Tab5 link: adverts not started (%d)", rc); }
}

// ---------------- answers ----------------
static volatile int s_cellSt = -1;
static volatile int64_t s_cellWant = 0;
int bluetti_peer_cells_wanted(void) { return s_cellSt >= 0 && esp_timer_get_time() - s_cellWant < 8000000LL ? s_cellSt : -1; }
static bool siriReady() { return bluetti_dongle_hfree_ready() && bluetti_voice_auto(); }
static int unitsBody(char *b, int n) {
  int o = snprintf(b, n, "{\"device\":\"tab5\",\"id\":\"%s\",\"version\":\"%s\",\"ip\":\"\",\"tabno\":%d,\"siri\":%d,\"units\":[", myId(), bluetti_ota_version(),
                   bluetti_tab_no_saved(), siriReady() ? 1 : 0);
  int c = 0;
  for (int i = 0; i < BLUETTI_MAX_UNITS && c < DPC_UNITS && o < n - 260; i++) {
    if (!bluetti_ble_slot_valid(i)) continue;
    EXT_RAM_BSS_ATTR static bluetti_live_t L;  // this task only
    bluetti_ble_get_live(i, &L);
    if (!L.connected) continue;  // the other Tab5 may hold it itself
    const int in = L.isCharger ? (L.cgAltW > 0 ? L.cgAltW : 0) + L.cgSolarW : L.dcIn, out = L.isCharger ? (L.cgOutW > 0 ? L.cgOutW : 0) : L.dcOut;
    o += snprintf(b + o, n - o,
                  "%s{\"ok\":true,\"st\":%d,\"model\":\"%s\",\"connected\":true,\"soc\":%d,\"ac\":%d,\"dc\":%d,\"acIn\":%d,\"acOut\":%d,\"dcIn\":%d,\"dcOut\":%d}",
                  c ? "," : "", i + 1, L.model, L.soc, L.isCharger ? -1 : L.acOn, L.isCharger ? -1 : L.dcOn, L.isCharger ? 0 : L.acIn, L.isCharger ? 0 : L.acOut, in, out);
    c++;
  }
  return o + snprintf(b + o, n - o, "]}");
}
static int answer(char *path, char *b, int n) {
  const int st = peer_arg(path, "st", 0), i = st - 1;
  const bool ok = i >= 0 && i < BLUETTI_MAX_UNITS && bluetti_ble_slot_valid(i);
  auto is = [&](const char *r) { const size_t l = strlen(r); return !strncmp(path, r, l) && (path[l] == 0 || path[l] == '?'); };
  if (is("/api/units")) return unitsBody(b, n);
  if (!ok) return snprintf(b, n, "{\"ok\":false}");
  EXT_RAM_BSS_ATTR static bluetti_live_t L;
  bluetti_ble_get_live(i, &L);
  if (is("/api/unit")) return ui_unit_json(st, b, n);
  if (is("/api/cells")) {
    s_cellSt = i;
    s_cellWant = esp_timer_get_time();
    int o = snprintf(b, n, "{\"ok\":true,\"st\":%d,\"packV\":%d,\"packI\":%d,\"temp\":%d,\"chg\":%d,\"mv\":[", st, L.packV, L.packI, L.tempC, L.chgState);
    for (int c = 0; c < L.cellCount && c < 16; c++) o += snprintf(b + o, n - o, "%s%d", c ? "," : "", L.cellMv[c]);
    return o + snprintf(b + o, n - o, "]}");
  }
  if (is("/api/ac") || is("/api/dc")) {
    const bool ac = is("/api/ac"), on = peer_arg(path, "on", 0) != 0;
    if (!L.connected || L.isCharger) return snprintf(b, n, "not connected");
    if ((ac ? L.acOn : L.dcOn) != on) {
      bluetti_ble_set_output(i, ac ? 0 : 1, on);
      ui_event_output(i, ac ? 0 : 1, on, "Tab5 link");
    }
    return snprintf(b, n, "ok");
  }
  if (is("/api/led") && L.connected) {
    const int m = peer_arg(path, "m", 0) & 3;
    bluetti_ble_set_led_mode(i, m);
    ui_event_output(i, 2, m, "Tab5 link");
    return snprintf(b, n, "ok");
  }
  return snprintf(b, n, "{\"ok\":false}");
}
// What the stick shows, one line each: this Tab5, then every unit seen from here.
//   T <number> <hour, -1 unknown> <on the hotspot> <Siri can be asked> <Siri's state> <external light 0-10>
//   U <code> <label> <soc> <connected> <in W> <out W> <AC> <DC> <model>
static int stickAll(char *b, int n) {
  const time_t now = time(nullptr);
  struct tm t = {};
  localtime_r(&now, &t);
  int o = snprintf(b, n, "T %d %d %d %d %d %d\n", bluetti_tab_no_saved(), now > 1700000000 ? t.tm_hour : -1, bluetti_tether_on_hotspot() ? 1 : 0,
                   bluetti_dongle_hfree_ready() ? 1 : 0, bluetti_dongle_siri_state(), bluetti_light_get());
  EXT_RAM_BSS_ATTR static bluetti_live_t L;
  for (int i = 0; i < BLUETTI_MAX_UNITS && o < n - 96; i++) {
    if (!bluetti_ble_slot_valid(i)) continue;
    bluetti_ble_get_live(i, &L);
    const bool c = L.isCharger;
    o += snprintf(b + o, n - o, "U %d %d %d %d %d %d %d %d %s\n", i, i + 1, L.soc, L.connected ? 1 : 0,
                  c ? (L.cgAltW > 0 ? L.cgAltW : 0) + L.cgSolarW : L.acIn + L.dcIn, c ? (L.cgOutW > 0 ? L.cgOutW : 0) : L.acOut + L.dcOut,
                  c ? -1 : (int)L.acOn, c ? -1 : (int)L.dcOn, L.model[0] ? L.model : "-");
  }
  EXT_RAM_BSS_ATTR static dpc_unit_t u[DPC_UNITS];
  for (int k = 0; k < s_nreg; k++) {
    if (s_reg[k].net != DPC_NET_BLE && s_reg[k].net != DPC_NET_WIFI) continue;
    const int nu = bluetti_dpc_units(k, u, DPC_UNITS);
    for (int j = 0; j < nu && o < n - 96; j++)
      o += snprintf(b + o, n - o, "U %d %s-%d %d %d %d %d %d %d %s\n", 1000 + k * 100 + u[j].st, bluetti_dpc_tag(k), u[j].st, u[j].soc, u[j].connected ? 1 : 0,
                    u[j].acIn + u[j].dcIn, u[j].acOut + u[j].dcOut, u[j].ac, u[j].dc, u[j].model[0] ? u[j].model : "-");
  }
  return o;
}
static int stickAnswer(char *path, char *b, int n) {
  if (!strncmp(path, "/k/all", 6)) return stickAll(b, n);
  const int on = peer_arg(path, "on", 0);
  if (!strncmp(path, "/k/ac?", 6) || !strncmp(path, "/k/dc?", 6)) {
    const bool ac = path[3] == 'a';
    const int c = peer_arg(path, "c", -1);
    if (c >= 1000) return snprintf(b, n, bluetti_dpc_switch((c - 1000) / 100, (c - 1000) % 100, ac, on != 0) ? "ok" : "no");
    if (c < 0 || c >= BLUETTI_MAX_UNITS || !bluetti_ble_slot_valid(c)) return snprintf(b, n, "no");
    EXT_RAM_BSS_ATTR static bluetti_live_t L;
    bluetti_ble_get_live(c, &L);
    if (!L.connected || L.isCharger) return snprintf(b, n, "no");
    if ((ac ? L.acOn : L.dcOn) != (on != 0)) {
      bluetti_ble_set_output(c, ac ? 0 : 1, on != 0);
      ui_event_output(c, ac ? 0 : 1, on != 0, "stick");
    }
    return snprintf(b, n, "ok");
  }
  if (!strncmp(path, "/k/lamp", 7) && (path[7] == 0 || path[7] == '?')) {  // light-sticks3: the external light is on the stick
    const int l = s_lightWant >= 0 ? (int)s_lightWant : bluetti_light_get();
    if (path[7]) evlog("stick says: %.90s", path + 8);  // after a loss: how it went on its side
    if (!bluetti_light_known()) return snprintf(b, n, "wait\n");  // just started: the level comes in a moment, unasked
    return snprintf(b, n, "L %d %d\n", l, bluetti_light_get_freq());
  }
  if (!strncmp(path, "/k/light?", 9)) {
    const int l = peer_arg(path, "l", 0);
    s_lightWant = l < 0 ? 0 : l > 10 ? 10 : l;
    return snprintf(b, n, "ok");
  }
  if (!strncmp(path, "/k/hot?", 7)) {
    if (!bluetti_dongle_hfree_ready()) return snprintf(b, n, "no");
    evlog("stick: hotspot %s asked for", on ? "on" : "off");
    s_hotWant = on ? 1 : 2;
    return snprintf(b, n, "ok");
  }
  return snprintf(b, n, "no");
}
static void peerUiTick() {  // from bluetti_dpc_tick
  if (s_stkSave) { s_stkSave = false; stkSave(); }
  if (const int l = s_lightWant; l >= 0) { s_lightWant = -1; if (l != bluetti_light_get()) { bluetti_light_set(l); evlog("stick: external light %d", l); } }
  if (const int w = s_hotWant) { s_hotWant = 0; if (w == 1) bluetti_dongle_siri(); else bluetti_tether_share_off(); }
}
static bool srvSend(uint16_t conn, const char *b, int n) {
  int m = ble_att_mtu(conn) - 3;
  if (m < 20) m = 20;
  for (int o = 0, tries = 0; o < n;) {
    const int l = n - o < m ? n - o : m;
    struct os_mbuf *om = ble_hs_mbuf_from_flat(b + o, l);
    const int rc = om ? ble_gatts_notify_custom(conn, s_hvRsp, om) : BLE_HS_ENOMEM;
    if (rc == 0) { o += l; tries = 0; continue; }
    if (rc == BLE_HS_ENOTCONN || ++tries > 60) return false;
    vTaskDelay(pdMS_TO_TICKS(20));  // its buffers are full: a moment
  }
  return true;
}
static void adopt(int k, uint16_t conn) {  // the peer that called us: ask it over the same link
  Reg &g = s_reg[k];
  if (g.conn != BLE_HS_CONN_HANDLE_NONE) return;
  linkFresh(g, conn);
  g.mtu = ble_att_mtu(conn);
  if (ble_gattc_disc_svc_by_uuid(conn, &U_SVC.u, l_svc, nullptr) != 0) { g.conn = BLE_HS_CONN_HANDLE_NONE; evlog("Tab5 link: could not ask back"); }
}
static bool ble_gap_conn_find_ok(uint16_t c) { struct ble_gap_conn_desc d; return ble_gap_conn_find(c, &d) == 0; }
static void srvTick(int64_t now) {
  static int lost = 0;
  if (lost != s_stkLost) { lost = s_stkLost; evlog("stick: link lost (reason %d)", (int)s_stkWhy); }
  static char *out = nullptr;
  EXT_RAM_BSS_ATTR static char q[400];
  if (!s_srv) return;
  if (!out) out = (char *)heap_caps_malloc(RX_MAX + 32, MALLOC_CAP_SPIRAM);
  if (!out) return;
  for (int i = 0; i < SRV_MAX; i++) {
    Srv &s = s_srv[i];
    if (s.conn == BLE_HS_CONN_HANDLE_NONE) continue;
    if (s.k < 0 && s_wPhase == 0 && now - s.at > 15000000LL && regOfConn(s.conn) < 0) {  // a stranger
      s.at = now;
      ble_gap_terminate(s.conn, BLE_ERR_REM_USER_CONN_TERM);
      continue;
    }
    // A stick speaks every 10 s. Silent for 30 s: the link is dead, whatever the radio thinks.
    // As long as it counted as linked, nothing called the stick back (nonchan 2026-12-26 00:52).
    if (s.k >= STK_K && now - s.heard > 30000000LL) {
      if (!s.ending) {
        s.ending = true;
        const int rc = ble_gap_terminate(s.conn, BLE_ERR_REM_USER_CONN_TERM);
        evlog("stick %s: silent for 30 s, link ended (%d)", s.k - STK_K < s_nstk ? s_stk[s.k - STK_K].id : "?", rc);
        if (rc != BLE_HS_ENOTCONN) continue;
      }
      if (now - s.heard > 40000000LL || !ble_gap_conn_find_ok(s.conn)) srvGone(s.conn);
      continue;
    }
    if (s.hello) {
      s.hello = false;
      snprintf(s.nonce, sizeof(s.nonce), "%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
      s.seq = 0;
      char h[24];
      const int l = snprintf(h, sizeof(h), "N %s\n", s.nonce);
      srvSend(s.conn, h, l);
    }
    if (s.k >= STK_K && bluetti_light_known() && s_lightWant < 0) {  // changed here: told at once
      const int v = bluetti_light_get_freq() * 16 + bluetti_light_get();
      if (v != s.lamp) {
        char t[24];
        const int l = snprintf(t, sizeof(t), "L %d %d\n", v % 16, v / 16);
        if (srvSend(s.conn, t, l)) s.lamp = v;
      }
    }
    if (!s.want) continue;
    taskENTER_CRITICAL(&s_mux);
    memcpy(q, s.q, sizeof(q));
    s.want = false;
    taskEXIT_CRITICAL(&s_mux);
    unsigned long seq = 0;
    char *mac, *path;
    if (!s.nonce[0] || !peer_parse(q, &seq, &mac, &path)) continue;
    int who = -1;
    if (seq > s.seq)
      for (int k = 0; k < s_nreg && who < 0; k++) {
        if (!s_reg[k].tab || !hasKey(s_reg[k]) || (s.k >= 0 && s.k != k)) continue;
        char msg[440], want[17];
        snprintf(msg, sizeof(msg), "%s %lu %s", s.nonce, seq, path);
        hmac16(s_reg[k].key, msg, want);
        int d = 0;
        for (int c = 0; c < 16; c++) d |= want[c] ^ mac[c];
        if (!d) who = k;
      }
    if (seq > s.seq && who < 0)
      for (int k = 0; k < s_nstk && who < 0; k++) {
        if (s.k >= 0 && s.k != STK_K + k) continue;
        char msg[440], want[17];
        snprintf(msg, sizeof(msg), "%s %lu %s", s.nonce, seq, path);
        hmac16(s_stk[k].key, msg, want);
        int d = 0;
        for (int c = 0; c < 16; c++) d |= want[c] ^ mac[c];
        if (!d) who = STK_K + k;
      }
    const uint16_t conn = s.conn;
    if (who < 0) {  // refused: an empty answer
      if (s_nstk) evlog("Tab5 link: a request was refused (number %lu after %lu, %d sticks known)", seq, (unsigned long)s.seq, (int)s_nstk);
      const int l = snprintf(out, 32, "R %lu 0\n", seq);
      srvSend(conn, out, l);
      continue;
    }
    if (s.k != who && who >= STK_K) { evlog("stick %s linked", s_stk[who - STK_K].id); s.k = who; bump(); }
    s.k = who;
    s.seq = seq;
    const int bn = who >= STK_K ? stickAnswer(path, out + 32, RX_MAX - 64) : answer(path, out + 32, RX_MAX - 64);
    const int hn = snprintf(q, sizeof(q), "R %lu %d\n", seq, bn);
    memcpy(out + 32 - hn, q, hn);
    srvSend(conn, out + 32 - hn, hn + bn);
    if (who < STK_K) adopt(who, conn);
  }
}

// ---------------- pairing, the side that was tapped ----------------
static void waitTick(int64_t now) {
  if (s_wOpen && s_wPhase == 0) {  // the page was opened
    s_wGot = false;
    s_wMade = false;
    if (s_ecc.make()) {
      taskENTER_CRITICAL(&s_mux);
      s_wState[0] = '0';
      taskEXIT_CRITICAL(&s_mux);
      char h[131];
      toHex(s_ecc.pub, 65, h);
      taskENTER_CRITICAL(&s_mux);
      memcpy(s_wState + 1, h, 131);
      taskEXIT_CRITICAL(&s_mux);
      s_wMade = true;
    }
    s_wPhase = 1;
    bump();
  } else if (!s_wOpen && s_wPhase && s_wPhase != 2) {
    s_wPhase = 0;
    taskENTER_CRITICAL(&s_mux);
    if (s_wState[0] == '0') strcpy(s_wState, "2");
    taskEXIT_CRITICAL(&s_mux);
  }
  if (s_wPhase == 1 && s_wGot) {
    char id[8] = "", hex[140] = "";
    uint8_t p[65];
    const bool ok = sscanf(s_wIn + 3, " %6[0-9A-F] %130[0-9a-f]", id, hex) == 2 && strlen(id) == 6 && fromHex(hex, p, 65) && s_ecc.share(p, false, s_wKey, s_wCode);
    if (!ok) { s_wGot = false; evlog("Tab5 link: pairing not understood"); return; }
    memcpy(s_wId, id, sizeof(s_wId));
    s_wStick = s_wIn[1] == 'S';
    s_wAt = now;
    s_wPhase = 2;
    evlog("%s %s asks to be linked", s_wStick ? "stick" : "Tab5", s_wId);
    bump();
  }
  if (s_wPhase == 2 && now - s_wAt > 60000000LL) bluetti_peer_answer(false);
}
void bluetti_peer_page(bool open) { s_wOpen = open; if (!open && s_wPhase == 2) bluetti_peer_answer(false); }
int bluetti_peer_phase(void) { return s_wPhase; }
const char *bluetti_peer_code(void) { return s_pair == DPC_PAIR_ASKING || s_pair == DPC_PAIR_CONNECTING ? s_pcode : s_wCode; }
const char *bluetti_peer_from(void) { return s_wId; }
const char *bluetti_peer_my_id(void) { return myId(); }
void bluetti_peer_answer(bool yes) {
  if (s_wPhase != 2) return;
  int k = regOf(s_wId);
  if (s_wStick) {
    int i = 0;
    while (i < s_nstk && strcmp(s_stk[i].id, s_wId)) i++;
    if (i >= STK_MAX) yes = false;
    if (yes) {
      taskENTER_CRITICAL(&s_mux);
      memcpy(s_stk[i].id, s_wId, sizeof(s_wId));
      memcpy(s_stk[i].key, s_wKey, sizeof(s_wKey));
      if (i == s_nstk) s_nstk = i + 1;
      taskEXIT_CRITICAL(&s_mux);
      s_stkSave = true;
    }
  } else if (yes && k < 0 && s_nreg >= DPC_MAX) yes = false;
  if (yes && !s_wStick) {
    if (k >= 0 && s_reg[k].conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(s_reg[k].conn, BLE_ERR_REM_USER_CONN_TERM);
    keepReg(s_wId, freeNum(k), s_wKey, true);
    s_saveWant = true;
  }
  taskENTER_CRITICAL(&s_mux);
  strcpy(s_wState, yes ? "1" : "2");
  taskEXIT_CRITICAL(&s_mux);
  evlog("%s %s: %s", s_wStick ? "stick" : "Tab5", s_wId, yes ? "linked" : "refused");
  s_wPhase = yes ? 3 : 4;
  bump();
}
// ---------------- pairing, the side that tapped ----------------
static void askTick() {
  if (!s_pubReady) return;
  s_pubReady = false;
  uint8_t p[65];
  char hex[131];
  if (s_pair != DPC_PAIR_CONNECTING || !s_ecc.make() || !fromHex(s_pubIn + 1, p, 65) || !s_ecc.share(p, true, s_pkey, s_pcode)) { pairEnd(DPC_PAIR_FAILED); return; }
  toHex(s_ecc.pub, 65, hex);
  snprintf(s_payload, sizeof(s_payload), "DT1\n%s\n%s\n", myId(), hex);
  struct os_mbuf *om = ble_hs_mbuf_from_flat(s_payload, strlen(s_payload));
  if (!om || ble_gattc_write_long(s_conn, s_hData, 0, om, on_written, nullptr) != 0) pairEnd(DPC_PAIR_FAILED);
}
// ---------------- one of them speaks to Siri; different numbers ----------------
bool bluetti_dpc_siri_other(void) {
  for (int k = 0; k < s_nreg; k++)
    if (s_reg[k].tab && s_reg[k].net == DPC_NET_BLE && s_reg[k].siri && peer_before(s_reg[k].tabNo, s_reg[k].id, bluetti_tab_no_saved(), myId())) return true;
  return false;
}
static volatile int s_noNew = 0;
static void numberTick() {
  int no[DPC_MAX], n = 0;
  const char *id[DPC_MAX];
  for (int k = 0; k < s_nreg; k++)
    if (s_reg[k].tab && s_reg[k].net == DPC_NET_BLE && s_reg[k].tabNo) { no[n] = s_reg[k].tabNo; id[n++] = s_reg[k].id; }
  if (n && !s_noNew) s_noNew = peer_renumber(bluetti_tab_no_saved(), myId(), no, id, n);  // written by bluetti_dpc_tick
}
