// BLE client — see bluetti_ble.h.
//
// Scans continuously; every BLUETTI found (service FF00, or a BLUETTI model
// name: AORA/BLUETTI/Elite/Apex, or AC/EB/EP/PR + digits e.g. AC60, EB3A)
// that isn't already connected is given a free Link slot and connected. Per
// link: exchange MTU, discover FF00/FF01(notify)/FF02(write), subscribe, run
// the bluetti_crypto V2 handshake, then a poll task reads Modbus registers
// (encrypted) and fills that slot's live snapshot.
#include "esp_attr.h"
#include "bluetti_bb.h"
#include "bluetti_ble.h"
#include "bluetti_sdpath.h"
#include "build_flags.h"

#include <cstring>
#include <strings.h>  // strcasecmp
#include <cstdio>
#include <cctype>
#include <cstdarg>
#include "esp_timer.h"
#include <string>
#include <ctime>
#include "mbedtls/md5.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

#include "nimble/nimble_port.h"
#include "adv_read.h"
#include "bluetti_tether.h"
#include "bluetti_wifi.h"
#include "bluetti_dongle.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_att.h"
#include "host/ble_uuid.h"

#include "bluetti_c6.h"
#include "bluetti_obd.h"
#include "bluetti_dpc.h"
#include "bluetti_remote.h"
#include "bluetti_crypto.h"
extern "C" void ui_event(int unit, const char *what, const char *src);  // a line in EVENTS
#include "bluetti_modbus.h"
#include "bluetti_relay.h"
#include "relay_proto.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"

#include "nvs.h"
#include "esp_timer.h"
#include <cctype>

static const char *T = "bluetti_ble";
using bluetti::Bytes;

static const ble_uuid16_t UUID_SVC = BLE_UUID16_INIT(0xFF00);
static const ble_uuid16_t UUID_NOTIFY = BLE_UUID16_INIT(0xFF01);   // ESP32 TX (poll replies)
static const ble_uuid16_t UUID_WRITE = BLE_UUID16_INIT(0xFF02);    // ESP32 RX (our commands)
static const ble_uuid16_t UUID_NOTIFY3 = BLE_UUID16_INIT(0xFF03);  // ESP32 TX, self-report channel (21000 list, TLV)
static const ble_uuid16_t UUID_CCCD = BLE_UUID16_INIT(0x2902);

// ---- in-RAM connection log, served by the web page (no SD writes from the BLE task) ----
EXT_RAM_BSS_ATTR static char s_clog[4096];
static size_t s_clen = 0;
static SemaphoreHandle_t s_clog_mtx = nullptr;
static void conn_log(const char *fmt, ...) {
  if (!s_clog_mtx) return;
  char line[200];
  uint32_t ms = (uint32_t)(esp_timer_get_time() / 1000);
  int p = snprintf(line, sizeof line, "%u.%03u  ", (unsigned)(ms / 1000), (unsigned)(ms % 1000));
  if (p < 0 || p >= (int)sizeof(line)) p = 0;
  va_list ap;
  va_start(ap, fmt);
  int q = vsnprintf(line + p, sizeof(line) - p - 2, fmt, ap);
  va_end(ap);
  if (q < 0) return;
  p += q;
  if (p > (int)sizeof(line) - 2) p = sizeof(line) - 2;
  line[p++] = '\n';
  line[p] = 0;
  xSemaphoreTake(s_clog_mtx, portMAX_DELAY);
  if (s_clen + (size_t)p >= sizeof s_clog) {  // full: keep the most recent half (recent attempts survive)
    size_t keep = sizeof(s_clog) / 2;
    if (s_clen > keep) { memmove(s_clog, s_clog + (s_clen - keep), keep); s_clen = keep; }
    else s_clen = 0;
    s_clog[s_clen] = 0;
  }
  if (s_clen + (size_t)p < sizeof s_clog) { memcpy(s_clog + s_clen, line, p); s_clen += p; s_clog[s_clen] = 0; }
  xSemaphoreGive(s_clog_mtx);
}
int bluetti_ble_conn_log(char *out, int maxn) {
  if (!out || maxn <= 0) return 0;
  if (!s_clog_mtx) { out[0] = 0; return 0; }
  xSemaphoreTake(s_clog_mtx, portMAX_DELAY);
  int n = (int)s_clen;
  if (n > maxn - 1) n = maxn - 1;
  memcpy(out, s_clog, n);
  out[n] = 0;
  xSemaphoreGive(s_clog_mtx);
  return n;
}

static const uint16_t REG_LED = 2007, REG_AC = 2011, REG_DC = 2012;

struct Frame {
  uint16_t len;
  uint8_t data[300];
};
struct Cmd {
  uint16_t reg, val;
};

// one BLUETTI connection
struct Link {
  volatile bool in_use;
  bool relay;           // carried by the CoreS3 sub unit; conn is then RELAY_CONN + slot
  uint16_t conn;
  ble_addr_t addr;
  uint16_t notify_h, write_h, cccd_h, svc_start, svc_end;
  uint16_t notify3_h, cccd3_h;  // FF03 self-report channel + its CCCD
  BluettiCrypto *crypto;
  SemaphoreHandle_t crypto_lock;
  bool handshake_done, session_has_data;
  bool encrypted;       // true = V2 crypto session; false = V1 plaintext Modbus
  bool plain_tried;     // V1 plaintext probe already attempted this connection
  int charger;          // 0 no, 1 BLUETTI Charger 1, 2 Charger 2: registers 15500-15631 only
  bool layout_v1;       // old register layout (AC200L/AC300/EB3A/AC240...): SOC R43, powers R36-39.
                        // Independent of `encrypted`: AC240 is encrypted AND old layout.
  int64_t sub_us;       // esp_timer time at subscribe, 0 = not subscribed yet
  uint16_t rawlen;      // bytes buffered in rawbuf (V1 plaintext reassembly)
  uint8_t rawbuf[320];
  QueueHandle_t resp_q;
  QueueHandle_t cmd_q;
  SemaphoreHandle_t live_lock;
  bluetti_live_t live;
  volatile bool dirty;
  int fail_count;       // consecutive poll failures after handshake; forces a reconnect
  int pw_miss;          // unanswered password reads while locked
  int64_t cells_us;     // last per-cell read (R6300 / R105) — throttled when not on the CELL screen
  int64_t cfg_us;       // last CONFIG-block read (R2014 / R2067) — rarely changes
  int64_t pmodel_us;    // last V1 pack-model read (R206)
  // Fewer requests per poll: R100-147 in one read, R2007-2023 in one read. A model
  // that refuses a merged read (0 not known yet, 1 works, -1 refused) keeps the
  // separate reads. light_n counts the short polls of a unit that is not shown.
  int8_t merge_a, merge_c;
  uint8_t mfail_a, mfail_c, light_n;
};

EXT_RAM_BSS_ATTR static Link L[BLUETTI_MAX_UNITS];  // PSRAM: keeps internal RAM for Wi-Fi / TLS / OTA
static const uint16_t RELAY_CONN = 0x4000;  // above any real NimBLE connection handle
static volatile int s_req21000[BLUETTI_MAX_UNITS] = {0};   // >0: write R21000=1 on the next polls
static volatile int s_exp21000_wh[BLUETTI_MAX_UNITS];      // summed battery Wh from 21000; -1 = no answer, 0 = answered/no packs
static volatile int s_exp21000_n[BLUETTI_MAX_UNITS];       // battery nodes counted
static int relay_ch(int slot);  // CoreS3 channel of a slot (defined at free_link)
static bluetti_pack_t (*s_packs)[BLUETTI_MAX_PACKS] = nullptr;  // per-node pack telemetry [unit][node], in PSRAM
static volatile int s_packs_n[BLUETTI_MAX_UNITS];          // networked battery nodes stored
static uint8_t s_own_addr_type = 0;
static volatile bool s_scanning = false;
static volatile bool s_connecting = false;  // one connect attempt at a time
static volatile int64_t s_connect_at = 0;    // when it started
static volatile int s_connect_slot = -1;
static volatile bool s_shutdown = false;    // set before an OTA reboot: stop (re)connecting
// Set while a firmware update downloads: the C6 radio is shared by Wi-Fi and
// BLE, so scanning stops and the connected units only get keepalives (and a
// full read every ~10 s), leaving the air to Wi-Fi.
static volatile bool s_quiet = false;
static SemaphoreHandle_t s_wake[2] = {nullptr, nullptr};  // wakes the poll loops ([0] Tab5 C6, [1] CoreS3)
static void wake_polls(void) {
  for (SemaphoreHandle_t w : s_wake)
    if (w) xSemaphoreGive(w);
}

// ---- registered slots (persisted) + nearby scan list ----
struct Slot {
  bool valid;
  uint8_t mac[6];
  uint8_t type;
  char name[24];   // cleaned model name
  int capWh;       // rated capacity, 0 = default by model
  int sbAC, sbDC;  // standby watts while AC / DC is on
  int expWh;       // expansion-battery capacity Wh (0 = none); kept LAST for NVS back-compat
};
static Slot slots[BLUETTI_MAX_UNITS];

struct Nearby {
  uint8_t mac[6];
  uint8_t type;
  char name[32];  // whole advertised name: "AORA100mini" / "Handsfree 1" + serial is 24 chars
  int rssi;
  int64_t seen;
  int8_t inUse;    // advert prefix bit15: -1 unknown, 0 free, 1 already connected elsewhere
  uint16_t devId;  // advert device_id (SN_TYPE product code), 0 = unknown
  int64_t seenBy[2];  // last advert heard by [0] the Tab5, [1] the CoreS3 sub unit
};
#define NEARBY_MAX 24
// Does a registered unit that is heard accept a link at all? Adverts of the kinds "scannable" and
// "not connectable" say no by themselves: something else has its one link, or the unit thinks so
// (masapp's AORA300 2026-12-26: 28 connects without an answer at -47 dBm, back only after its own restart).
struct AdvKind { uint32_t yes, no; int64_t yesAt, noAt, firstNo, told, tryAt; int failTold; int rssi; };
static AdvKind s_adv[BLUETTI_MAX_UNITS];
// Units that once stayed shut although near (masapp's AORA300: 500 tries at -35 dBm without an answer until its
// Bluetooth was switched off and on). It came back by itself after each link that was closed in order, never after
// one that broke off. So such a unit's link is closed in order while the signal is fading. Learned, kept by address.
static int8_t s_sticky[BLUETTI_MAX_UNITS];           // 0 not read yet, 1 yes, -1 no
static volatile int64_t s_left[BLUETTI_MAX_UNITS];   // closed because of a fading signal
static bool adv_shut(int i, int64_t now) {  // only "not connectable" for the last 20 s
  const AdvKind &a = s_adv[i];
  return a.noAt && now - a.noAt < 60000000 && (!a.yesAt || a.noAt - a.yesAt > 20000000);
}
static Nearby *nearby = nullptr;  // in PSRAM: fast internal RAM is short with the radio on
static int nearby_n = 0;
static SemaphoreHandle_t s_reg_lock = nullptr;  // guards slots[] and nearby[]

// "AORA300xxxxxxxxxxxxx" -> "AORA300" (strip a trailing 13-digit serial)
static void model_of(const char *in, char *out, int n) {
  char t[32] = {0};
  int len = 0;
  for (; in && in[len] && len < 31; len++) t[len] = in[len];
  if (len > 13) {
    bool dig = true;
    for (int i = len - 13; i < len; i++)
      if (!isdigit((unsigned char)t[i])) dig = false;
    if (dig) len -= 13;
  }
  while (len > 0 && t[len - 1] == ' ') len--;
  t[len] = 0;
  snprintf(out, n, "%s", t);
}

// Map a BLUETTI advert device_id (= SN_TYPE product code, ble_adv.c DEVICE_TYPE)
// to a model name. Covers the current inverter/host line; returns null if unknown.
static const char *model_from_devid(uint16_t id) {
  switch (id) {
    case 1: return "AC200MAX"; case 2: return "AC200L"; case 3: return "AC300";
    case 4: return "AC500"; case 5: return "AC70"; case 6: return "AP300";
    case 9: return "RV5"; case 11: return "EL300"; case 12: return "EB3A";
    case 13: return "AC60"; case 14: return "EB55"; case 15: return "EB70";
    case 18: return "EP500"; case 19: return "EP500Pro"; case 20: return "AC2A";
    case 21: return "AC50B"; case 22: return "AC60P"; case 23: return "AC180";
    case 24: return "AC200P"; case 25: return "AC240"; case 28: return "EL320";
    case 29: return "EL400"; case 30: return "EL80V2"; case 31: return "EL100";
    case 32: return "EL30V2"; case 33: return "AC200PL"; case 35: return "AC45";
    case 36: return "AC50P"; case 37: return "AC55"; case 38: return "AC70P";
    case 39: return "AC240P"; case 40: return "AC180P"; case 41: return "AC2P";
    case 43: return "KW1000"; case 44: return "LFP700"; case 45: return "PR30V2";
    case 46: return "PR100V2"; case 47: return "PR200V2"; case 48: return "AORA10";
    case 49: return "AORA30P"; case 50: return "AORA30V2"; case 53: return "AORA100V2";
    case 54: return "AORA200"; case 55: return "AORA320"; case 56: return "AP500";
    case 57: return "POWER5"; case 58: return "HS5"; case 59: return "HS3";
    case 60: return "HS2"; case 61: return "AORA400"; case 62: return "EL10";
    case 3007: return "DCHUB"; case 3008: return "ACHUB"; case 3009: return "SolarX4K";
    case 3010: return "Charger1"; case 3011: return "Charger2";
    default: return nullptr;
  }
}

// Best display model for a nearby unit: the advertised name (SN stripped), or the
// advert device_id when the name is empty/generic (some units only advertise "BLUETTI").
static void resolve_model(const char *advName, uint16_t devId, char *out, int n) {
  char m[24];
  model_of(advName, m, sizeof(m));
  if (!m[0] || strcasecmp(m, "BLUETTI") == 0) {
    const char *d = model_from_devid(devId);
    if (d) { snprintf(out, n, "%s", d); return; }
  }
  snprintf(out, n, "%s", m[0] ? m : "BLUETTI");
}

static void save_slots(void) {
  nvs_handle_t h;
  if (nvs_open("btslots", NVS_READWRITE, &h) != ESP_OK) return;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    char k[8];
    snprintf(k, sizeof(k), "s%d", i);
    nvs_set_blob(h, k, &slots[i], sizeof(Slot));
  }
  nvs_commit(h);
  nvs_close(h);
}
static void load_slots(void) {
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) slots[i].valid = false;
  nvs_handle_t h;
  if (nvs_open("btslots", NVS_READONLY, &h) != ESP_OK) return;
  const size_t OLD = sizeof(Slot) - sizeof(int);  // layout from before expWh was appended
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    char k[8];
    snprintf(k, sizeof(k), "s%d", i);
    Slot tmp;
    memset(&tmp, 0, sizeof(tmp));  // an old-format blob lacks expWh -> leaves it 0
    size_t sz = sizeof(Slot);
    if (nvs_get_blob(h, k, &tmp, &sz) == ESP_OK && (sz == sizeof(Slot) || sz == OLD))
      slots[i] = tmp;
    else
      slots[i].valid = false;
  }
  nvs_close(h);
}
// Password check still pending for a slot (set when it is registered, cleared
// once the password was entered or the unit turned out to have none). The
// password itself is never stored on the Tab5.
static volatile bool s_lock[BLUETTI_MAX_UNITS] = {false};

// Which unit is shown right now, so poll_task can refresh it close to the
// station's own ~1s cadence while the others tick over more slowly. -1 = none
// (e.g. the 4-up overview), where the normal rotation keeps every unit fresh.
static volatile int  s_focus = -1;        // slot currently displayed, or -1
static volatile bool s_focus_cells = false;  // the CELL screen is open on s_focus
void bluetti_ble_set_focus(int idx, bool cells) {
  s_focus = (idx >= 0 && idx < BLUETTI_MAX_UNITS) ? idx : -1;
  s_focus_cells = cells;
}
static volatile int s_pw_stat[BLUETTI_MAX_UNITS];  // see bluetti_ble_pw_status
static void lock_save(int i, bool on) {
  s_lock[i] = on;
  nvs_handle_t h;
  if (nvs_open("btlock", NVS_READWRITE, &h) != ESP_OK) return;
  char k[8];
  snprintf(k, sizeof(k), "l%d", i);
  nvs_set_i32(h, k, on ? 1 : 0);
  nvs_commit(h);
  nvs_close(h);
}
static void load_locks(void) {
  nvs_handle_t h;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) s_pw_stat[i] = -1;
  if (nvs_open("btlock", NVS_READONLY, &h) != ESP_OK) return;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    char k[8];
    int32_t v = 0;
    snprintf(k, sizeof(k), "l%d", i);
    s_lock[i] = nvs_get_i32(h, k, &v) == ESP_OK && v == 1;
  }
  nvs_close(h);
}
static int slot_of(const uint8_t *mac) {
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++)
    if (slots[i].valid && memcmp(slots[i].mac, mac, 6) == 0) return i;
  return -1;
}
static int charger_kind(const char *name);
static void nearby_update(const uint8_t *mac, uint8_t type, const char *name, int rssi, int inUse,
                          uint16_t devId, int by) {
  int64_t now = esp_timer_get_time();
  for (int i = 0; i < nearby_n; i++) {
    if (memcmp(nearby[i].mac, mac, 6) == 0) {
      // the Tab5's own signal strength wins while it hears the unit itself
      if (by == 0 || !nearby[i].seenBy[0] || now - nearby[i].seenBy[0] > 10000000) nearby[i].rssi = rssi;
      nearby[i].seen = now;
      nearby[i].seenBy[by] = now;
      if (inUse >= 0) nearby[i].inUse = (int8_t)inUse;
      if (devId) nearby[i].devId = devId;
      if (name && name[0]) snprintf(nearby[i].name, sizeof(nearby[i].name), "%s", name);
      return;
    }
  }
  // full: reuse only an entry silent for 30 s, so units in range keep their
  // place and the list does not shuffle while many stations are around
  int slot = nearby_n;
  if (nearby_n >= NEARBY_MAX) {
    slot = 0;
    for (int i = 1; i < nearby_n; i++)
      if (nearby[i].seen < nearby[slot].seen) slot = i;
    if (now - nearby[slot].seen < 30000000) return;
  } else {
    nearby_n++;
  }
  {
    Nearby &x = nearby[slot];
    memcpy(x.mac, mac, 6);
    x.type = type;
    x.rssi = rssi;
    x.seen = now;
    x.seenBy[0] = x.seenBy[1] = 0;
    x.seenBy[by] = now;
    x.inUse = (int8_t)inUse;
    x.devId = devId;
    x.name[0] = 0;
    if (name && name[0]) snprintf(x.name, sizeof(x.name), "%s", name);
  }
}

// RESCAN: drop units not heard for 5 s; the running scan refills the list.
void bluetti_ble_nearby_reset(void) {
  int64_t now = esp_timer_get_time();
  xSemaphoreTake(s_reg_lock, portMAX_DELAY);
  int n = 0;
  for (int i = 0; i < nearby_n; i++)
    if (now - nearby[i].seen < 5000000) nearby[n++] = nearby[i];
  nearby_n = n;
  xSemaphoreGive(s_reg_lock);
}

// ---- public accessors ----
int bluetti_ble_unit_count(void) {  // number of registered slots
  int n = 0;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++)
    if (slots[i].valid) n++;
  return n;
}
void bluetti_ble_get_live(int idx, bluetti_live_t *out) {
  // live_lock is NULL until bluetti_ble_start() runs; the UI draws before then.
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS || !L[idx].live_lock) {
    memset(out, 0, sizeof(*out));
    out->tempC = -100;
    return;
  }
  xSemaphoreTake(L[idx].live_lock, portMAX_DELAY);
  *out = L[idx].live;
  xSemaphoreGive(L[idx].live_lock);
  // present reflects registration, not the live connection; show the stored
  // name until the first poll fills in the model.
  out->present = slots[idx].valid;
  if (out->model[0] == 0 && slots[idx].valid && slots[idx].name[0]) {
    snprintf(out->model, sizeof(out->model), "%s", slots[idx].name);
  }
}
bool bluetti_ble_dirty_take(int idx) {
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS) return false;
  bool d = L[idx].dirty;
  L[idx].dirty = false;
  return d;
}
// V1 multi-pack: which pack poll_one_v1 should select (write R3006) each poll.
// 0 = leave as-is. Persisted per slot because the selection must be re-asserted
// every cycle (set_reg is V2-only and refuses V1 units).
static const int V1_MAX_PACKS = 5;  // AC240: internal + up to 4 (R91 = 5); AC200L: R91 = 3
static int s_sel_pack[BLUETTI_MAX_UNITS] = {0};
void bluetti_ble_select_pack(int idx, int pack) {
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS) return;
  s_sel_pack[idx] = (pack >= 0 && pack <= V1_MAX_PACKS) ? pack : 0;
  wake_polls();  // apply on the next poll without waiting
}
// Pack scan (for auto capacity): poll_one_v1 cycles R3006=1..R91 (at least 3), records the
// model string of each present pack (plausible pack voltage), so the UI can sum
// the expansion capacities. s_pack_models_n: -1 = scanning, >=0 = result count.
static char s_pack_models[V1_MAX_PACKS][16];
static volatile int s_pack_models_n = -2;  // -2 = never run, -1 = scanning, >=0 = done
static volatile int s_scan_slot = -1;      // slot being scanned, -1 = none
static int s_scan_max = 3;                 // packs to try
static int s_scan_p = 1, s_scan_n = 0;     // pack being held (1..R91), packs found so far
static int64_t s_scan_t0 = 0;              // us when the current pack was first selected
void bluetti_ble_packscan_start(int idx) {
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS) return;
  int pc = L[idx].live.packCount;
  s_scan_max = (pc > 3 && pc <= V1_MAX_PACKS) ? pc : 3;
  s_scan_p = 1;
  s_scan_n = 0;
  s_scan_t0 = 0;
  s_pack_models_n = -1;  // scanning
  s_scan_slot = idx;
  wake_polls();
}
int bluetti_ble_packscan_state(void) { return s_pack_models_n; }
const char *bluetti_ble_pack_model(int i) {
  return (i >= 0 && i < V1_MAX_PACKS && i < s_pack_models_n) ? s_pack_models[i] : "";
}
void bluetti_ble_set_output(int idx, int which, bool on) {
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS || !L[idx].cmd_q) return;
  Cmd c;
  c.reg = which == 0 ? REG_AC : which == 1 ? REG_DC : REG_LED;
  c.val = on ? 1 : 0;
  xQueueSend(L[idx].cmd_q, &c, 0);
  wake_polls();  // act now, don't wait for the next poll
}
void bluetti_ble_set_reg(int idx, uint16_t reg, uint16_t val) {
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS || !L[idx].cmd_q) return;
  // V2 only: do not write these registers to a V1-layout unit.
  if (L[idx].layout_v1 || !L[idx].encrypted) return;
  Cmd c;
  c.reg = reg;
  c.val = val;
  xQueueSend(L[idx].cmd_q, &c, 0);
  wake_polls();
}
// Charger 2 keeps both switches in register 15600 as one word, so the command
// is queued as a marker and turned into a read-modify-write in cmd_run.
static const uint16_t CMD_CG_POWER = 0xFFF0, CMD_CG_SILENT = 0xFFF1, CMD_CG_SETV = 0xFFF2, CMD_CG_SETW = 0xFFF3,
                      CMD_CG_REV = 0xFFF4, CMD_CG_RMODE = 0xFFF5, CMD_CG_TOPW = 0xFFF6;
// Charger 2 charge settings, the same ranges the BLUETTI app allows:
// R15603 charging voltage in 0.1 V, R15620 charging power in W.
static int64_t s_cgSetAt[BLUETTI_MAX_UNITS];  // the app asks for 10 s between setting changes
void bluetti_ble_charger_setting(int idx, int which, int val) {
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS || !L[idx].cmd_q || L[idx].charger != 2) return;
  if (which == 0 && (val < CG2_V_MIN_DV || val > CG2_V_MAX_DV)) return;
  if (which == 1 && (val < CG2_W_MIN || val > CG2_W_MAX)) return;
  if (which == 2 && val != 0 && val != 1) return;
  if (which == 3 && val != 1 && val != 2 && val != 4) return;
  if (which == 4 && (val < CG2_TOP_MIN || val > CG2_TOP_MAX)) return;
  Cmd c;
  static const uint16_t cmds[5] = {CMD_CG_SETV, CMD_CG_SETW, CMD_CG_REV, CMD_CG_RMODE, CMD_CG_TOPW};
  if (which < 0 || which > 4) return;
  c.reg = cmds[which];
  c.val = (uint16_t)val;
  xQueueSend(L[idx].cmd_q, &c, 0);
  wake_polls();
}
void bluetti_ble_charger_set(int idx, int which, bool on) {
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS || !L[idx].cmd_q || !L[idx].charger) return;
  Cmd c;
  c.reg = which ? CMD_CG_SILENT : CMD_CG_POWER;
  c.val = on ? 1 : 0;
  xQueueSend(L[idx].cmd_q, &c, 0);
  wake_polls();
}
void bluetti_ble_set_led_mode(int idx, int mode) {
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS || !L[idx].cmd_q) return;
  if (mode < 0) mode = 0;
  if (mode > 3) mode = 3;
  Cmd c;
  c.reg = REG_LED;
  c.val = (uint16_t)mode;
  xQueueSend(L[idx].cmd_q, &c, 0);
  wake_polls();
}
static void link_terminate(Link &lk) {
  if (!lk.relay) ble_gap_terminate(lk.conn, BLE_ERR_REM_USER_CONN_TERM);
  else {
    int c = relay_ch((int)(&lk - L));
    if (c >= 0) bluetti_relay_send(relay::H_DISCONNECT, (uint8_t)c, nullptr, 0);  // answered by R_DISCONNECTED
  }
}
bool bluetti_ble_get_mac(int idx, char *buf, int n) {
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS || !L[idx].in_use) {
    if (n > 0) buf[0] = 0;
    return false;
  }
  const uint8_t *a = L[idx].addr.val;
  snprintf(buf, n, "%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1], a[0]);
  return true;
}
void bluetti_ble_disconnect(int idx) {
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS) return;
  if (L[idx].in_use && L[idx].conn != BLE_HS_CONN_HANDLE_NONE)
    link_terminate(L[idx]);
}

// Called just before an OTA reboot. Stops scanning (so nothing reconnects) and
// cleanly terminates every link, so each BLUETTI unit drops its encrypted
// session before we restart. The caller then waits ~1.5s for the terminates to
// go out on-air. Nothing is re-enabled; the reboot follows.
static volatile bool s_ble_started = false;
void bluetti_ble_prepare_reboot(void) {
  bluetti_dongle_bye();
  s_shutdown = true;
  if (!s_ble_started) return;  // the radio was never started (update start-up)
  ble_gap_disc_cancel();
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++)
    if (L[i].in_use && L[i].conn != BLE_HS_CONN_HANDLE_NONE)
      link_terminate(L[i]);
}

// ---- helpers ----
static void set_live(Link &lk, bool connected, bool handshaking) {
  xSemaphoreTake(lk.live_lock, portMAX_DELAY);
  lk.live.present = lk.in_use;
  // a unit waiting for its password is not shown as connected
  lk.live.connected = connected && !s_lock[(int)(&lk - L)];
  lk.live.handshaking = handshaking;
  xSemaphoreGive(lk.live_lock);
  lk.dirty = true;
  // On a fresh live session, ask for the 21000 node list (harmless if the unit
  // doesn't answer); clear the previous result so a stale sum isn't reused.
  if (connected && !handshaking) {
    int i = (int)(&lk - L);
    if (i >= 0 && i < BLUETTI_MAX_UNITS) { s_exp21000_wh[i] = -1; s_packs_n[i] = 0; s_req21000[i] = 4; }
  }
}
static Link *link_for_conn(uint16_t conn) {
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++)
    if (L[i].in_use && L[i].conn == conn) return &L[i];
  return nullptr;
}
static int64_t s_free_at[BLUETTI_MAX_UNITS];  // when the slot last lost its link (route fallback timer)
// The CoreS3 (sub unit v3) numbers its links 0-7 ("ch"), but the Tab5 has more
// slots than that. Each unit carried by the CoreS3 gets a free channel while it
// is linked; the CoreS3 itself is unchanged. Least recently used channel first,
// so a late answer for a released channel does not hit its next owner.
static const int RELAY_CH = 8;
static int8_t s_ch2slot[RELAY_CH] = {-1, -1, -1, -1, -1, -1, -1, -1};
static int64_t s_ch_freed[RELAY_CH];
DRAM_ATTR static portMUX_TYPE s_ch_mux = portMUX_INITIALIZER_UNLOCKED;
static int relay_ch(int slot) {  // -1 = none
  for (int c = 0; c < RELAY_CH; c++)
    if (s_ch2slot[c] == slot) return c;
  return -1;
}
static int relay_ch_take(int slot) {
  taskENTER_CRITICAL(&s_ch_mux);
  int c = relay_ch(slot);
  if (c < 0)
    for (int k = 0; k < RELAY_CH; k++)
      if (s_ch2slot[k] < 0 && (c < 0 || s_ch_freed[k] < s_ch_freed[c])) c = k;
  if (c >= 0) s_ch2slot[c] = (int8_t)slot;
  taskEXIT_CRITICAL(&s_ch_mux);
  return c;
}
static void relay_ch_drop(int slot) {
  taskENTER_CRITICAL(&s_ch_mux);
  for (int c = 0; c < RELAY_CH; c++)
    if (s_ch2slot[c] == slot) {
      s_ch2slot[c] = -1;
      s_ch_freed[c] = esp_timer_get_time();
    }
  taskEXIT_CRITICAL(&s_ch_mux);
}
// Connect attempts in a row that never got as far as a working session (GAP
// connect refused / no answer / dropped before the handshake). Many in a row
// while the unit is heard nearby usually means another device (BLUETTI's own
// Display1, Charger 1, the phone app) holds the unit's single Bluetooth link.
static volatile uint8_t s_cfail[BLUETTI_MAX_UNITS];
int bluetti_ble_slot_connfail(int slot) {
  return slot >= 0 && slot < BLUETTI_MAX_UNITS ? s_cfail[slot] : 0;
}
static void cfail_bump(int i) {
  if (i >= 0 && i < BLUETTI_MAX_UNITS && s_cfail[i] < 250) s_cfail[i]++;
}
static void free_link(Link &lk) {
  if (lk.relay) relay_ch_drop((int)(&lk - L));
  lk.conn = BLE_HS_CONN_HANDLE_NONE;
  lk.handshake_done = false;
  s_free_at[&lk - L] = esp_timer_get_time();
  Frame junk;
  while (xQueueReceive(lk.resp_q, &junk, 0) == pdTRUE) {}
  xSemaphoreTake(lk.live_lock, portMAX_DELAY);
  memset(&lk.live, 0, sizeof(lk.live));
  lk.live.tempC = -100;
  xSemaphoreGive(lk.live_lock);
  lk.dirty = true;
  lk.in_use = false;  // last: from here the other radio may take the slot
}

// ---- which radio carries a unit: the Tab5's own C6 or the CoreS3 sub unit ----
// Links the Tab5's own C6 holds: 3 with the factory firmware, 8 with ours.
#define DIRECT_MAX (bluetti_c6_links())
static const int64_t ROUTE_WAIT_US = 10000000;    // AUTO: the preferred side gets this long first
static uint8_t s_route[BLUETTI_MAX_UNITS];        // bt_route_t per slot
static bool s_prefSet = false, s_prefUser = false;  // chosen on the UNITS screen
static volatile bool s_dgGood = false;            // a USB Bluetooth dongle is there and hears devices
// AUTO units: which side first. Not chosen by hand: the dongle when it works, else the Tab5.
static bool prefer_relay(void) { return s_prefSet ? s_prefUser : s_dgGood; }
static int64_t s_boot_us = 0;
static int64_t s_heard[BLUETTI_MAX_UNITS][2];     // last advert per slot: [0] Tab5, [1] CoreS3
DRAM_ATTR static portMUX_TYPE s_claim_mux = portMUX_INITIALIZER_UNLOCKED;

// Free room for one more link on that side, for slot i. Units fixed to a side
// keep their place there even while they are not connected.
static bool route_room(int i, bool relay) {
  int cap = relay ? bluetti_relay_max_links() : DIRECT_MAX, used = 0;
  int fixed = relay ? BT_ROUTE_CORES3 : BT_ROUTE_TAB5;
  for (int k = 0; k < BLUETTI_MAX_UNITS; k++) {
    if (k == i) continue;
    if (L[k].in_use) used += L[k].relay == relay;
    else if (slots[k].valid && s_route[k] == fixed && s_route[i] != fixed) used++;
  }
  if (!relay) used += bluetti_obd_links();  // the OBD adapter (Prius page) holds one too
  if (!relay) used += bluetti_dpc_links();  // and each linked standalone CoreS3
  if (!relay) used += bluetti_tether_links();  // and the iPhone, for the seconds it answers the hotspot call
  return used < cap;
}
// Links still free on the Tab5's own radio (units, OBD adapter and CoreS3s share them).
int bluetti_ble_free_links(void) {
  int used = bluetti_obd_links() + bluetti_dpc_links() + bluetti_tether_links();
  for (int k = 0; k < BLUETTI_MAX_UNITS; k++)
    if (L[k].in_use && !L[k].relay) used++;
  return used < DIRECT_MAX ? DIRECT_MAX - used : 0;
}
// AORA300 (and any unit that went sticky: it advertises non-connectably / claims
// "taken") can only be reached by the Tab5's own C6. The USB dongle's BLE rejects
// the connect (status 13), and its failed tries make the unit believe it is already
// taken, which then blocks the C6 too. So such a unit never goes to the dongle.
// (nonchan 2026-12-26: "BLUETTI over the dongle" on -> AORA300 would not connect.)
static bool must_tab5(int i) {
  return s_sticky[i] == 1 || !strncmp(slots[i].name, "AORA300", 7);
}
static bool route_allows(int i, bool relay, int64_t now) {
  if (relay && !bluetti_relay_up()) return false;
  if (must_tab5(i)) return !relay && route_room(i, false);
  if (s_route[i] == BT_ROUTE_TAB5) return !relay && route_room(i, false);
  if (s_route[i] == BT_ROUTE_CORES3) return relay && route_room(i, true);
  if (!route_room(i, relay)) return false;
  const bool pref = prefer_relay();
  if (relay == pref) return true;
  // AUTO on the second choice: only when the first has no room or stays silent
  if (pref && !bluetti_relay_up()) return now - s_boot_us > ROUTE_WAIT_US;
  if (!route_room(i, pref)) return true;
  int64_t t = s_heard[i][pref];
  if (s_free_at[i] > t) t = s_free_at[i];
  if (s_boot_us > t) t = s_boot_us;
  return now - t > ROUTE_WAIT_US;
}
// Adverts come in on two tasks; only one of them may start a connection.
static bool route_claim(int i, bool relay) {
  portENTER_CRITICAL(&s_claim_mux);
  bool ok = !L[i].in_use;
  if (ok) {
    L[i].relay = relay;
    L[i].in_use = true;
  }
  portEXIT_CRITICAL(&s_claim_mux);
  return ok;
}
static void load_routes(void) {
  nvs_handle_t h;
  if (nvs_open("btroute", NVS_READONLY, &h) != ESP_OK) return;
  int32_t v = 0;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    char k[8];
    snprintf(k, sizeof(k), "r%d", i);
    if (nvs_get_i32(h, k, &v) == ESP_OK && v >= 0 && v <= 2) s_route[i] = (uint8_t)v;
  }
  if (nvs_get_i32(h, "pref", &v) == ESP_OK) { s_prefSet = true; s_prefUser = v == 1; }
  nvs_close(h);
}
static void save_route(const char *k, int v) {
  nvs_handle_t h;
  if (nvs_open("btroute", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_i32(h, k, v);
  nvs_commit(h);
  nvs_close(h);
}
// Models that use the old (V1) register layout, per bluetti-bt-lib's
// BaseDeviceV1 list: model name at R10, SOC R43, powers R36-39, AC/DC R3007/3008.
// The name is normalised (spaces dropped, upper-case) before comparing.
// "CHARGER 1..." / "Charger1..." -> 1, any other CHARGER -> 2, else 0.
static int charger_kind(const char *name) {
  const char *p = strcasestr(name, "CHARGER");
  if (!p) return 0;
  p += 7;
  while (*p == ' ' || *p == '_' || *p == '-') p++;
  return *p == '1' ? 1 : 2;
}
static bool is_v1_layout(const char *name) {
  static const char *const V1[] = {"AC200L", "AC200M", "AC200MAX", "AC200PL", "AC300",
                                   "AC500", "EB3A", "EP500", "EP500P",
                                   "AC240"};  // AC240: encrypted link, but old layout (REGDUMP 2026-12-16)
  char k[24];
  size_t o = 0;
  for (size_t i = 0; name && name[i] && o + 1 < sizeof(k); i++) {
    unsigned char c = (unsigned char)name[i];
    if (c == ' ' || c == '_' || c == '-') continue;
    k[o++] = (char)toupper(c);
  }
  k[o] = 0;
  for (const char *m : V1)
    if (strcmp(k, m) == 0) return true;
  return false;
}

// Connect registered slot i to the advertising address (L[i] serves slot i).
static int conn_gap_event(struct ble_gap_event *event, void *arg);
static void maybe_scan(void);
static void link_prepare(int i, const ble_addr_t *addr) {  // after route_claim()
  Link &lk = L[i];
  lk.addr = *addr;
  lk.conn = BLE_HS_CONN_HANDLE_NONE;
  lk.notify_h = lk.write_h = lk.cccd_h = lk.svc_start = lk.svc_end = 0;
  lk.notify3_h = lk.cccd3_h = 0;
  lk.handshake_done = false;
  lk.session_has_data = false;
  lk.encrypted = true;
  lk.plain_tried = false;
  lk.pw_miss = 0;
  s_pw_stat[i] = -1;
  lk.layout_v1 = is_v1_layout(slots[i].name);
  lk.charger = charger_kind(slots[i].name);
  lk.sub_us = 0;
  lk.rawlen = 0;
  xSemaphoreTake(lk.crypto_lock, portMAX_DELAY);
  lk.crypto->reset();
  xSemaphoreGive(lk.crypto_lock);
  xSemaphoreTake(lk.live_lock, portMAX_DELAY);
  memset(&lk.live, 0, sizeof(lk.live));
  lk.live.tempC = -100;
  xSemaphoreGive(lk.live_lock);
  set_live(lk, false, true);
}
// A connect that never reports back (seen with 13 units: the 5th Tab5 unit sat
// on CONNECTING and the Tab5 stopped scanning for good) blocks every later
// connect on the Tab5's own radio. Its own timeout is 8 s: past 15 s cancel it,
// past 20 s give up on it and start scanning again.
static void connect_watchdog(void) {
  if (!s_connecting) return;
  int64_t age = esp_timer_get_time() - s_connect_at;
  if (age < 15000000) return;
  static int64_t cancelled_for = -1;
  if (cancelled_for != s_connect_at) {
    cancelled_for = s_connect_at;
    int rc = ble_gap_conn_cancel();
    conn_log("connect slot %d: no answer in 15 s - cancel (rc=%d)", s_connect_slot, rc);
    return;
  }
  if (age < 20000000) return;
  int i = s_connect_slot;
  conn_log("connect slot %d: still no answer - dropped, scanning again", i);
  cfail_bump(i);
  if (i >= 0 && i < BLUETTI_MAX_UNITS && L[i].in_use && !L[i].relay && L[i].conn == BLE_HS_CONN_HANDLE_NONE)
    free_link(L[i]);
  s_connecting = false;
  maybe_scan();
}
static void connect_slot(int i, const ble_addr_t *addr) {
  Link &lk = L[i];
  link_prepare(i, addr);
  s_connect_at = esp_timer_get_time();
  s_connect_slot = i;
  s_connecting = true;
  ble_gap_disc_cancel();
  s_scanning = false;
  ble_addr_t a = *addr;
  const uint8_t *m = a.val;
  ESP_LOGI(T, "slot %d: connecting %02x:%02x:%02x:%02x:%02x:%02x", i, m[5], m[4], m[3], m[2], m[1], m[0]);
  conn_log("==== connect: slot %d [%s]  %02x:%02x:%02x:%02x:%02x:%02x", i, slots[i].name, m[5], m[4], m[3], m[2], m[1], m[0]);
  int rc = ble_gap_connect(s_own_addr_type, &a, 8000, NULL, conn_gap_event, &lk);
  if (rc != 0) {
    ESP_LOGE(T, "connect start failed rc=%d", rc);
    free_link(lk);
    s_connecting = false;
    maybe_scan();
  }
}

static int write_chr(Link &lk, const uint8_t *data, uint16_t len) {
  if (lk.conn == BLE_HS_CONN_HANDLE_NONE) return BLE_HS_ENOTCONN;
  if (lk.relay) {
    int c = relay_ch((int)(&lk - L));
    return c >= 0 && bluetti_relay_send(relay::H_WRITE, (uint8_t)c, data, len) ? 0 : BLE_HS_ENOTCONN;
  }
  if (!lk.write_h) return BLE_HS_ENOTCONN;
  return ble_gattc_write_no_rsp_flat(lk.conn, lk.write_h, data, len);
}

// ---- scan ----
static void fade_service();
static volatile int s_stickyNew = -1;
static bool sticky_io(int i, bool set) {
  char k[13], nm[8];
  uint8_t m[6], v = 0;
  xSemaphoreTake(s_reg_lock, portMAX_DELAY);
  memcpy(m, slots[i].mac, 6);
  snprintf(nm, sizeof(nm), "%s", slots[i].name);
  xSemaphoreGive(s_reg_lock);
  // Known for it, need not be learned: the AORA300 told everybody "taken" for 20 minutes after its link
  // to the Tab5 had broken off, with no link there (nRF Connect and the log, masapp 2026-12-26).
  if (!set && !strncmp(nm, "AORA300", 7)) return true;
  snprintf(k, sizeof(k), "%02x%02x%02x%02x%02x%02x", m[5], m[4], m[3], m[2], m[1], m[0]);
  nvs_handle_t h;
  if (nvs_open("btfade", set ? NVS_READWRITE : NVS_READONLY, &h) != ESP_OK) return false;
  if (set) { nvs_set_u8(h, k, 1); nvs_commit(h); v = 1; }
  else nvs_get_u8(h, k, &v);
  nvs_close(h);
  return v == 1;
}
static int scan_gap_event(struct ble_gap_event *event, void *arg);
static int conn_gap_event(struct ble_gap_event *event, void *arg);

static volatile bool s_scanFullUi = false, s_scanLight = false, s_scanWantLight = false;
void bluetti_ble_scan_full(bool on) { s_scanFullUi = on; }
bool bluetti_ble_scan_light(void) { return s_scanning && s_scanLight; }
bool bluetti_ble_scan_on(void) { return s_scanning; }
static void start_scan(void) {
  ble_hs_id_infer_auto(0, &s_own_addr_type);
  struct ble_gap_disc_params p;
  memset(&p, 0, sizeof(p));
  p.passive = 0;
  // no duplicate filter: a device registered after its first advert must still
  // get fresh adverts so connect_slot() can fire.
  p.filter_duplicates = 0;
  // 30 ms out of every 100 ms instead of nonstop: with 15+ stations around, a
  // nonstop active scan flooded the C6 link (NimBLE OOM drops, polls failing,
  // then "Unrecoverable host sdio state" and a restart) and left less radio
  // time for the connected units.
  bool light = s_scanWantLight;
  p.itvl = light ? 2048 : 160;  // 1.28 s / 100 ms (0.625 ms units)
  p.window = 48;                // 30 ms
  int rc = ble_gap_disc(s_own_addr_type, BLE_HS_FOREVER, &p, scan_gap_event, NULL);
  s_scanning = (rc == 0);
  s_scanLight = light;
  if (rc != 0) ESP_LOGE(T, "scan start failed rc=%d", rc);
}
static volatile bool s_scanRest = false;
static volatile int64_t s_scanHold = 0;  // no scan at all until then (speed test)
static volatile int64_t s_scanForce = 0; // scan in any case until then (speed test, to compare)
// Other devices use the net through us and the dongle serves every unit: no scan.
// Even the light one (30 ms of 1.28 s) cost more than half of the speed, the C6
// shares the air by time slices as long as a scan is on (nonchan 2026-12-24:
// 2.4 against 6.7 Mbps). The dongle hears the pocket remote meanwhile.
static volatile bool s_scanOff = false;
static void maybe_scan(void) {
  if (s_scanRest) return;  // the Wi-Fi is joining the phone: the air for it
  if (esp_timer_get_time() < s_scanHold || (s_scanOff && esp_timer_get_time() >= s_scanForce)) return;
  // keep scanning to refresh the nearby list and reconnect registered slots
  if (!s_scanning && !s_connecting && !s_quiet) start_scan();
}
void bluetti_ble_scan_hold(int sec) {  // > 0 none for so long, < 0 in any case for so long, 0 = as usual
  s_scanHold = sec > 0 ? esp_timer_get_time() + sec * 1000000LL : 0;
  s_scanForce = sec < 0 ? esp_timer_get_time() - sec * 1000000LL : 0;
  if (!s_ble_started) return;
  if ((sec > 0 || (sec == 0 && s_scanOff)) && s_scanning) {
    ble_gap_disc_cancel();
    s_scanning = false;
  } else if (sec <= 0) maybe_scan();
}
void bluetti_ble_scan_rest(bool on) {
  if (on == s_scanRest) return;
  s_scanRest = on;
  if (!s_ble_started) return;
  if (on && s_scanning) {
    ble_gap_disc_cancel();
    s_scanning = false;
  } else if (!on) maybe_scan();
}
bool bluetti_ble_is_quiet(void) { return s_quiet; }
void bluetti_ble_quiet(bool on) {
  if (!s_ble_started) {  // the radio was never started (update start-up): nothing to stop or resume
    s_quiet = on;
    return;
  }
  s_quiet = on;
  if (on && s_scanning) {
    ble_gap_disc_cancel();
    s_scanning = false;
  }
  // Firmware download: the C6 spends air time on every link's connection events,
  // keepalives or not. Let the Tab5's own links go (no scan = no reconnect); they
  // come back after the restart, or when quiet ends if the download failed.
  if (on)
    for (int i = 0; i < BLUETTI_MAX_UNITS; i++)
      if (L[i].in_use && !L[i].relay && L[i].conn != BLE_HS_CONN_HANDLE_NONE) link_terminate(L[i]);
}

// ---- a link for something other than a BLUETTI (the OBD-II adapter) ----
// Same one-connect-at-a-time rule as the stations, and only while the Tab5's
// own radio has room left after the registered stations: BLUETTI comes first.
bool bluetti_ble_ext_connect(const ble_addr_t *addr, ble_gap_event_fn *cb, void *arg) {
  if (s_connecting || s_shutdown) return false;
  int used = bluetti_tether_links(), waiting = 0;
  for (int k = 0; k < BLUETTI_MAX_UNITS; k++) {
    if (L[k].in_use && !L[k].relay) used++;
    else if (!L[k].in_use && slots[k].valid && s_route[k] == BT_ROUTE_TAB5) waiting++;  // keeps its place
  }
  if (used + waiting + 1 > DIRECT_MAX) return false;
  s_connecting = true;
  s_connect_at = esp_timer_get_time();
  s_connect_slot = -2;  // not a station: the watchdog only clears the flag
  ble_gap_disc_cancel();
  s_scanning = false;
  ble_addr_t a = *addr;
  int rc = ble_gap_connect(s_own_addr_type, &a, 8000, NULL, cb, arg);
  if (rc != 0) {
    s_connecting = false;
    maybe_scan();
    return false;
  }
  return true;
}
// The connect finished (either way), or that link went away: carry on scanning.
void bluetti_ble_ext_done(bool connecting_done) {
  if (connecting_done) s_connecting = false;
  maybe_scan();
}

static bool starts_ci(const char *s, const char *p) {
  for (; *p; s++, p++)
    if (std::tolower((unsigned char)*s) != std::tolower((unsigned char)*p)) return false;
  return true;
}

// Recognize a BLUETTI power station by its advertised name. BLUETTI names are a
// model code followed by a numeric serial (e.g. AC60xxxxxxxx, AC180xxxx, EB3Axxxx,
// EP500xxxx, PR30xxxx), plus the AORA series, the Elite / Apex lines and Handsfree.
static bool looks_like_bluetti(const char *n) {
  if (!n || !n[0]) return false;
  if (std::strstr(n, "AORA") || std::strstr(n, "BLUETTI")) return true;
  if (starts_ci(n, "ELITE") || starts_ci(n, "APEX")) return true;
  // Handsfree 1 / 2 advertise "Handsfree 1<serial>" with neither the FF00 service
  // nor the 0x424C maker data in the advert, so only the name gives them away.
  if (starts_ci(n, "HANDSFREE")) return true;
  if (starts_ci(n, "CHARGER")) return true;  // BLUETTI Charger 2 (DC charger), poll_one_charger
  static const char *pfx[] = {"AC", "EB", "EP", "PR"};
  for (const char *p : pfx) {
    size_t l = std::strlen(p);
    if (starts_ci(n, p) && std::isdigit((unsigned char)n[l])) return true;  // e.g. AC60, EB3A
  }
  return false;
}

// True if the advert is a BLUETTI; if so, copies its advertised name into out and,
// when the manufacturer data is present, reports whether the station already has a
// BLE client (advert prefix bit15: 0x82F0 connected, 0x02F0 free) via *inUse
// (-1 unknown, 0 free, 1 in use). Container after the 0x424C company id:
// prefix[2] device_id[2] record_type[1] nonce[2] key_0[1] data[16].
bool bluetti_ble_adv_check(const uint8_t *data, int len, char *out, int outn, int *inUse, uint16_t *devId) {
  if (out && outn > 0) out[0] = 0;
  if (inUse) *inUse = -1;
  if (devId) *devId = 0;
  AdvRead f;  // not NimBLE's own reader: this runs on two tasks (adv_read.h)
  if (!adv_read(data, len, &f)) return false;
  const char *n = f.name;
  bool is = f.ff00;
  if (!is && looks_like_bluetti(n)) is = true;
  // Manufacturer data company ID 0x424C ("BL") — every BLUETTI advertises it.
  bool hasMfg = f.mfg && f.mfgLen >= 2 && f.mfg[0] == 0x4C && f.mfg[1] == 0x42;
  if (!is && n[0] && hasMfg) is = true;
  // Container after the company id: prefix[2] device_id[2] record_type[1] ...
  // prefix low 15 bits are 0x02F0 for the known format (0x02F0 free / 0x82F0 in use);
  // only then are inUse (bit15) and device_id valid.
  if (is && hasMfg && f.mfgLen >= 6) {
    uint16_t prefix = (uint16_t)f.mfg[2] | ((uint16_t)f.mfg[3] << 8);
    if ((prefix & 0x7FFF) == 0x02F0) {
      if (inUse) *inUse = (prefix & 0x8000) ? 1 : 0;
      if (devId) *devId = (uint16_t)f.mfg[4] | ((uint16_t)f.mfg[5] << 8);
    }
  }
  // Newer ones (AORA300, AORA100V2) under company 0x060F: 0x4000 free, 0xC000 taken; the rest as above.
  if (is && f.mfg && f.mfgLen >= 6 && f.mfg[0] == 0x0F && f.mfg[1] == 0x06) {
    const uint16_t prefix = (uint16_t)f.mfg[2] | ((uint16_t)f.mfg[3] << 8);
    if ((prefix & 0x7FFF) == 0x4000 && inUse) *inUse = (prefix & 0x8000) ? 1 : 0;
  }
  if (is && out && outn > 0) snprintf(out, outn, "%s", n);
  return is;
}
static bool adv_bluetti_name(const struct ble_gap_disc_desc *d, char *out, int outn, int *inUse, uint16_t *devId) {
  return bluetti_ble_adv_check(d->data, d->length_data, out, outn, inUse, devId);
}

// ---- per-link GATT discovery ----
static int on_dsc3(uint16_t conn, const struct ble_gatt_error *err, uint16_t chr_val_handle,
                   const struct ble_gatt_dsc *dsc, void *arg);
static int on_subscribed3(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg) {
  conn_log("subscribed FF03 (self-report channel, status=%d)", err->status);
  return 0;
}
static int on_subscribed(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg) {
  ESP_LOGI(T, "[conn %u] subscribed (status=%d) — waiting for challenge", conn, err->status);
  conn_log("subscribed (status=%d) — waiting for crypto challenge", err->status);
  Link *lk = (Link *)arg;
  if (lk) {
    lk->sub_us = esp_timer_get_time();
    // Also subscribe to FF03 (self-report channel) so the 21000 list is received.
    if (lk->notify3_h && !lk->cccd3_h)
      ble_gattc_disc_all_dscs(conn, lk->notify3_h, lk->svc_end, on_dsc3, lk);
  }
  return 0;
}
static int on_dsc3(uint16_t conn, const struct ble_gatt_error *err, uint16_t chr_val_handle,
                   const struct ble_gatt_dsc *dsc, void *arg) {
  Link *lk = (Link *)arg;
  if (err->status == 0 && dsc && !lk->cccd3_h && ble_uuid_cmp(&dsc->uuid.u, &UUID_CCCD.u) == 0)
    lk->cccd3_h = dsc->handle;
  if (err->status == BLE_HS_EDONE && lk->cccd3_h) {
    uint8_t v[2] = {0x01, 0x00};
    ble_gattc_write_flat(conn, lk->cccd3_h, v, sizeof(v), on_subscribed3, lk);
  }
  return 0;
}
static int on_dsc(uint16_t conn, const struct ble_gatt_error *err, uint16_t chr_val_handle,
                  const struct ble_gatt_dsc *dsc, void *arg) {
  Link *lk = (Link *)arg;
  if (err->status == 0 && dsc && !lk->cccd_h && ble_uuid_cmp(&dsc->uuid.u, &UUID_CCCD.u) == 0)
    lk->cccd_h = dsc->handle;
  if (err->status == BLE_HS_EDONE) {
    if (lk->cccd_h) {
      uint8_t v[2] = {0x01, 0x00};
      ble_gattc_write_flat(conn, lk->cccd_h, v, sizeof(v), on_subscribed, lk);
    } else {
      ESP_LOGE(T, "[conn %u] no CCCD on FF01", conn);
      conn_log("ERROR: no CCCD (0x2902) on FF01 — cannot subscribe");
    }
  }
  return 0;
}
static int on_chr(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_chr *chr, void *arg) {
  Link *lk = (Link *)arg;
  if (err->status == 0 && chr) {
    if (ble_uuid_cmp(&chr->uuid.u, &UUID_NOTIFY.u) == 0) lk->notify_h = chr->val_handle;
    else if (ble_uuid_cmp(&chr->uuid.u, &UUID_WRITE.u) == 0) lk->write_h = chr->val_handle;
    else if (ble_uuid_cmp(&chr->uuid.u, &UUID_NOTIFY3.u) == 0) lk->notify3_h = chr->val_handle;
  }
  if (err->status == BLE_HS_EDONE) {
    if (lk->notify_h && lk->write_h) {
      uint16_t dend = (lk->write_h > lk->notify_h) ? (lk->write_h - 1) : lk->svc_end;
      conn_log("FF01(notify)+FF02(write) found — reading descriptors");
      ble_gattc_disc_all_dscs(conn, lk->notify_h, dend, on_dsc, lk);
    } else {
      ESP_LOGE(T, "[conn %u] FF01/FF02 not found", conn);
      conn_log("ERROR: FF01/FF02 characteristics not found (notify=%u write=%u) — AC60 may use different UUIDs", lk->notify_h, lk->write_h);
    }
  }
  return 0;
}
static int on_svc(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_svc *svc, void *arg) {
  Link *lk = (Link *)arg;
  if (err->status == 0 && svc) {  // svc is NULL on the final (EDONE) callback
    lk->svc_start = svc->start_handle;
    lk->svc_end = svc->end_handle;
  }
  if (err->status == BLE_HS_EDONE) {
    if (lk->svc_end) {
      conn_log("service FF00 found (handles %u-%u) — discovering characteristics", lk->svc_start, lk->svc_end);
      ble_gattc_disc_all_chrs(conn, lk->svc_start ? lk->svc_start : 1, lk->svc_end, on_chr, lk);
    } else {
      ESP_LOGE(T, "[conn %u] service FF00 not found", conn);
      conn_log("ERROR: service FF00 not found on this device");
    }
  }
  return 0;
}
static int on_mtu(uint16_t conn, const struct ble_gatt_error *err, uint16_t mtu, void *arg) {
  Link *lk = (Link *)arg;
  ESP_LOGI(T, "[conn %u] MTU=%u — discovering services", conn, mtu);
  conn_log("MTU=%u — discovering services", mtu);
  ble_gattc_disc_svc_by_uuid(conn, &UUID_SVC.u, on_svc, lk);
  return 0;
}

// ---- unsolicited-frame logger (beta diagnostic) ----
// Normal polling only ever reads (FC03) or writes single regs (FC06). A device
// that joins expansion packs / parallel units announces them by PUSHing an
// FC10 (write-multiple) report to register 21000 (the "networking" / sub-device
// list). transact() drops any frame that doesn't match its request, so those
// reports are invisible. When armed, we copy every non-poll frame (FC10 and
// anything that isn't FC03/FC06) to a queue; the poll task writes it to SD so
// we can see whether AC60P/Apex actually emit the 21000 list, and at what reg.
static QueueHandle_t s_flog_q = nullptr;        // host task -> poll task
static volatile int s_flog_slot = -1;           // slot being logged, -1 = off
static volatile int s_flog_n = 0;               // frames written so far
static volatile unsigned s_flog_seen = 0;       // ALL frames received (pre-filter), for the heartbeat
static volatile int s_flog_state = 0;           // 0 off, 1 armed/logging, 2 SD error
static const int FLOG_MAX = 300;                // write cap (protect SD/heap)
// s_req21000 (declared up top): >0 => poll_one writes R21000=1 that many more
// times. Set on connect (auto) and on FLOG start, to pull the sub-device list.

static void flog_note(int idx, const uint8_t *d, uint16_t len) {
  if (idx != s_flog_slot || !s_flog_q || len < 2) return;  // only the armed unit's frames
  s_flog_seen++;                           // count every frame so the heartbeat shows BLE traffic
  uint8_t fn = d[1] & 0x7f;
  if (fn == 0x03 || fn == 0x06) return;    // ordinary poll traffic: skip
  Frame f;
  f.len = len < sizeof(f.data) ? len : sizeof(f.data);
  memcpy(f.data, d, f.len);
  xQueueSend(s_flog_q, &f, 0);             // non-blocking; drop if full
}

// ---- 21000 node-list capacity (networked systems, e.g. Apex300 home storage) ----
// A 21000 report lists each networked node (SN + dev_type + online). Battery
// nodes (dev_type 4000-4999) give the EXACT expansion capacity by model, which
// beats the count x fixed-Wh estimate and handles mixed packs. Units that don't
// answer 21000 leave s_exp21000_wh at -1 and fall back to the usual method.
static int exp_wh_devtype(int dev) {
  switch (dev) {
    case 4016: return 5120;  // B500K
    case 4000: return 4960;  // B500
    case 4006: return 2765;  // B300K
    case 4005: return 3072;  // B300
    case 4007: return 3072;  // B300S
    case 4014: return 2048;  // B230
    case 4015: return 2150;  // B210
    default:   return 0;     // not a known battery pack
  }
}
static const char *pack_model_name(int dev) {
  switch (dev) {
    case 4016: return "B500K"; case 4000: return "B500"; case 4006: return "B300K";
    case 4005: return "B300";  case 4007: return "B300S"; case 4014: return "B230";
    case 4015: return "B210";  default: return "";
  }
}
// Parse a (decrypted/plaintext) FC10 write to reg 21000 and sum battery capacity.
static void parse_21000(int idx, const uint8_t *d, uint16_t len) {
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS) return;
  if (len < 11 || d[1] != 0x10 || ((d[2] << 8) | d[3]) != 21000) return;
  int bc = d[6];
  if (bc < 4 || len < 7 + bc) return;
  int func = (d[7] << 8) | d[8];
  if (func != 1 && func != 5) return;               // networked-points list only
  int nodes = (bc - 4) / 16, sumWh = 0, nbat = 0, stored = 0;
  for (int i = 0; i < nodes; i++) {
    const uint8_t *p = d + 11 + i * 16;
    int online = (((p[4] << 8) | p[5]) & 1);
    int dev = (p[14] << 8) | p[15];
    if (!(online && dev >= 4000 && dev <= 4999)) continue;  // batteries only
    int w = exp_wh_devtype(dev);
    if (w) sumWh += w;
    nbat++;
    if (s_packs && stored < BLUETTI_MAX_PACKS) {  // remember the node so poll can read its 6100-block
      bluetti_pack_t &pk = s_packs[idx][stored];
      if (pk.slave != p[1] || pk.devType != dev) {  // new/changed node: clear stale telemetry
        pk.soc = -1; pk.voltDV = 0; pk.currDA = 0; pk.tempC = -100;
      }
      pk.slave = p[1];                        // info0 low byte = Modbus slave addr
      pk.devType = dev;
      snprintf(pk.model, sizeof(pk.model), "%s", pack_model_name(dev));
      stored++;
    }
  }
  s_exp21000_wh[idx] = sumWh;   // >=0 means the unit answered 21000
  s_exp21000_n[idx] = nbat;
  s_packs_n[idx] = stored;
}

// Plaintext path only: the 21000 sub-device report starts with slave addr 0x00,
// which the 0x01-resync below would discard, so capture any raw notify that
// carries an FC10 (0x10) straight from the wire before reassembly.
static void flog_note_raw(int idx, const uint8_t *d, uint16_t len) {
  if (idx != s_flog_slot || !s_flog_q || len < 2 || d[1] != 0x10) return;  // only the armed unit
  Frame f;
  f.len = len < sizeof(f.data) ? len : sizeof(f.data);
  memcpy(f.data, d, f.len);
  xQueueSend(s_flog_q, &f, 0);
}

// FF03 is the device's self-report channel (21000 sub-device list, TLV, OTA
// status), added in BLUETTI firmware 2024-05-15. Log EVERY FF03 frame when FLOG
// is armed - this is the channel the 21000 report actually arrives on.
static void flog_note_ff03(int idx, const uint8_t *d, uint16_t len) {
  if (idx != s_flog_slot || !s_flog_q || len < 1) return;  // only the armed unit's FF03
  s_flog_seen++;
  Frame f;
  f.len = len < sizeof(f.data) ? len : sizeof(f.data);
  memcpy(f.data, d, f.len);
  xQueueSend(s_flog_q, &f, 0);
}

// Decrypt an FF03 self-report on an encrypted unit (same envelope as FF01) so
// the 21000 content is readable; plaintext units log the frame as-is.
static void handle_notify_ff03(Link &lk, const uint8_t *data, uint16_t len) {
  int idx = (int)(&lk - L);
  if (lk.encrypted && lk.handshake_done) {
    Bytes plain;
    xSemaphoreTake(lk.crypto_lock, portMAX_DELAY);
    BluettiCrypto::Result r = lk.crypto->decryptWhole(data, len, plain);
    xSemaphoreGive(lk.crypto_lock);
    if (r == BluettiCrypto::Result::Data) {
      parse_21000(idx, plain.data(), plain.size());            // capacity (always)
      flog_note_ff03(idx, plain.data(), plain.size());
      return;
    }
    // couldn't decrypt (e.g. before the secure key): log raw only
  }
  parse_21000(idx, data, len);                                 // plaintext unit
  flog_note_ff03(idx, data, len);
}

// ---- notifications ----
static void handle_notify(Link &lk, const uint8_t *data, uint16_t len) {
  int idx = (int)(&lk - L);
  if (!lk.encrypted) {  // V1 plaintext: reassemble raw Modbus frames into resp_q
    flog_note_raw(idx, data, len);  // catch a 0x00-addr 21000 report the resync would drop
    parse_21000(idx, data, len);  // AC200L etc.: 21000 may arrive plaintext on FF01
    // rawbuf/rawlen are shared with transact() (poll task); this runs in the
    // NimBLE host task. Without the lock a reset in transact() between the
    // length check and memmove() underflowed rawlen and crashed the Tab5
    // (seen as a reboot during the AC200L register survey).
    xSemaphoreTake(lk.crypto_lock, portMAX_DELAY);
    size_t have = lk.rawlen;
    if (len > sizeof(lk.rawbuf)) len = sizeof(lk.rawbuf);
    if (have + len > sizeof(lk.rawbuf)) have = 0;  // overflow: resync
    memcpy(lk.rawbuf + have, data, len);
    have += len;
    size_t skip = 0;
    while (skip < have && lk.rawbuf[skip] != 0x01) skip++;  // drop stray bytes before a frame start
    if (skip) { memmove(lk.rawbuf, lk.rawbuf + skip, have - skip); have -= skip; }
    for (;;) {
      if (have < 3) break;
      uint8_t fn = lk.rawbuf[1];
      size_t expected;
      if (fn & 0x80) expected = 5;                      // exception: addr fn code crc crc
      else if (fn == 0x06 || fn == 0x10) expected = 8;  // write echo: addr fn reg reg val val crc crc
      else expected = (size_t)3 + lk.rawbuf[2] + 2;     // read: addr fn count data... crc crc
      if (have < expected) break;
      Frame f;
      f.len = expected < sizeof(f.data) ? expected : sizeof(f.data);
      memcpy(f.data, lk.rawbuf, f.len);
      lk.session_has_data = true;
      flog_note(idx, f.data, f.len);
      xQueueSend(lk.resp_q, &f, 0);
      memmove(lk.rawbuf, lk.rawbuf + expected, have - expected);
      have -= expected;
    }
    lk.rawlen = (uint16_t)have;
    xSemaphoreGive(lk.crypto_lock);
    return;
  }
  Bytes out;
  xSemaphoreTake(lk.crypto_lock, portMAX_DELAY);
  BluettiCrypto::Result r = lk.crypto->feed(data, len, out);
  xSemaphoreGive(lk.crypto_lock);
  switch (r) {
    case BluettiCrypto::Result::Reply:
      write_chr(lk, out.data(), out.size());
      break;
    case BluettiCrypto::Result::Ready:
      ESP_LOGI(T, "[conn %u] handshake complete", lk.conn);
      conn_log("crypto handshake complete — session secured, polling");
      if (lk.crypto->repeats()) conn_log("the unit repeated a key message %d time(s) — answered with the same key", lk.crypto->repeats());
      lk.handshake_done = true;
      s_cfail[(int)(&lk - L)] = 0;
      lk.fail_count = 0;
      set_live(lk, true, false);
      break;
    case BluettiCrypto::Result::Data: {
      Frame f;
      f.len = out.size() < sizeof(f.data) ? out.size() : sizeof(f.data);
      memcpy(f.data, out.data(), f.len);
      lk.session_has_data = true;
      flog_note(idx, f.data, f.len);
      xQueueSend(lk.resp_q, &f, 0);
      break;
    }
    case BluettiCrypto::Result::Error:
      ESP_LOGW(T, "[conn %u] handshake/decrypt error", lk.conn);
      link_terminate(lk);
      break;
    default:
      break;
  }
}

// ---- one encrypted transaction ----
static uint32_t s_resp_ms = 3000;  // reply timeout; the register survey shortens it
static volatile int s_pw_slot = -1;      // slot with a pending password request
static volatile int s_dump_state = 0;    // 0 idle, 1 running, 2 done, 3 SD error, 4 stopped / link lost
// The two radios are read by their own poll task ([0] the Tab5 C6, [1] the CoreS3),
// so everything a request touches is kept per radio.
static inline int side_of(const Link &lk) { return lk.relay ? 1 : 0; }
static bool s_cmd_busy[2] = {false, false};  // inside cmd_service() for that radio
static void cmd_service(int sd, const Link *busy);
// Only the poll task calls this. Units are read one after another, so with eight
// of them a queued AC/DC tap used to wait for all the others: it now goes out
// before the next request, or even while another unit's reply is awaited.
static bool transact(Link &lk, const Bytes &req, Bytes &frame) {
  static Frame s_frame[2][2];  // static: the stack stays small when a command nests
  const int sd = side_of(lk);
  Frame &f = s_frame[sd][s_cmd_busy[sd] ? 1 : 0];
  cmd_service(sd, nullptr);
  while (xQueueReceive(lk.resp_q, &f, 0) == pdTRUE) {}
  Bytes tx;
  if (lk.encrypted) {
    xSemaphoreTake(lk.crypto_lock, portMAX_DELAY);
    lk.crypto->clearBuffer();
    tx = lk.crypto->encrypt(req);
    xSemaphoreGive(lk.crypto_lock);
  } else {
    xSemaphoreTake(lk.crypto_lock, portMAX_DELAY);
    lk.rawlen = 0;  // drop any stale partial frame before a new request
    xSemaphoreGive(lk.crypto_lock);
    tx = req;
  }
  const uint16_t bbreg = req.size() >= 4 ? (uint16_t)((req[2] << 8) | req[3]) : 0;
  const uint16_t bbu = (uint16_t)((&lk - L) + 1) * 10;  // code = unit*10 + step
  bb_mark(BB_BLE0 + sd, bbu + 1, bbreg);
  if (write_chr(lk, tx.data(), tx.size()) != 0) { bb_mark(BB_BLE0 + sd, bbu + 4, bbreg); return false; }
  bb_mark(BB_BLE0 + sd, bbu + 2, bbreg);

  TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(s_resp_ms);
  for (;;) {
    if (xQueueReceive(lk.resp_q, &f, pdMS_TO_TICKS(20)) != pdTRUE) {
      TickType_t now = xTaskGetTickCount();
      if (now >= deadline) { bb_mark(BB_BLE0 + sd, bbu + 4, bbreg); return false; }
      cmd_service(sd, &lk);
      deadline += xTaskGetTickCount() - now;  // that time was not this unit's
      continue;
    }
    frame.assign(f.data, f.data + f.len);
    if (frame.size() >= 5 && frame[0] == req[0] && (frame[1] & 0x7f) == req[1]) { bb_mark(BB_BLE0 + sd, bbu + 3, bbreg); return true; }
  }
}
static bool read_regs(Link &lk, uint16_t addr, uint16_t count, Bytes &payload) {
  Bytes frame;
  if (!transact(lk, bluetti::buildRead(addr, count), frame)) return false;
  return bluetti::parseRead(frame, count, payload);
}
static bool write_reg(Link &lk, uint16_t addr, uint16_t value) {
  Bytes frame;
  if (!transact(lk, bluetti::buildWrite(addr, value), frame)) return false;
  return bluetti::parseWrite(frame, value);
}
// ---- queued commands (AC, DC, light, settings) ----
static volatile bool s_recheck[BLUETTI_MAX_UNITS];  // a command was sent: read this unit next
static volatile bool s_force_full[BLUETTI_MAX_UNITS];  // that read takes the switches too (not the short poll)
// Chargers, register 15600: 2-bit switches, 1 = ON, 2 = OFF. bits 1-0 output
// (system) on/off, bits 3-2 silent charging; the other bits are left as they
// are. The four words bluetti-bt-lib saw on a Charger 2 (0x5529, 0xAA2A,
// 0xAA26, 0x5525) all fit this. Anything else in those bits (0x001E after a
// hard disconnect) is unknown and never written over.
static int cg_word_state(uint16_t w, bool *on, bool *silent) {
  int a = w & 3, b = (w >> 2) & 3;
  if ((a != 1 && a != 2) || (b != 1 && b != 2)) return 0;
  *on = a == 1;
  *silent = b == 1;
  return 1;
}
static uint16_t cg_word_set(uint16_t w, bool on, bool silent) {
  return (uint16_t)((w & ~0x000F) | (on ? 1 : 2) | ((silent ? 1 : 2) << 2));
}
static volatile int s_cg1_type = 0;
void bluetti_ble_cg1_type(int mask) { s_cg1_type = mask & 7; }
int bluetti_ble_cg1_type_get() { return s_cg1_type; }
static void cmd_run(Link &lk) {
  Cmd c;
  while (xQueueReceive(lk.cmd_q, &c, 0) == pdTRUE) {
    uint16_t reg = c.reg;
    uint16_t val = c.val;
    if (lk.charger) {
      if (c.reg == CMD_CG_REV || c.reg == CMD_CG_RMODE) {
        // R15626: high byte the mode (1 trickle, 2 pulse, 4 top-up), bits 1-0 the
        // switch (1 on, 2 off). Read-modify-write; other bits kept as they are.
        int ui = &lk - L;
        if (lk.charger != 2) continue;
        if (s_cgSetAt[ui] && esp_timer_get_time() - s_cgSetAt[ui] < 10000000) {
          conn_log("Charger 2: reverse change less than 10 s after the last one - not sent");
          continue;
        }
        Bytes w;
        if (!read_regs(lk, 15626, 1, w)) { conn_log("Charger 2: R15626 unreadable - not sent"); continue; }
        uint16_t old = bluetti::u16(w, 15626, 15626);
        int mode = old >> 8, sw = old & 3;
        if (!((mode == 1 || mode == 2 || mode == 4) && (sw == 1 || sw == 2))) {
          conn_log("Charger 2: R15626 reads 0x%04X (unknown) - not sent", old);
          continue;
        }
        if (c.reg == CMD_CG_REV) sw = c.val ? 1 : 2;
        else if (c.val == 1 || c.val == 2 || c.val == 4) mode = c.val;
        else continue;
        uint16_t nw = (uint16_t)((mode << 8) | (old & 0x00FC) | sw);
        write_reg(lk, 15626, nw);
        s_cgSetAt[ui] = esp_timer_get_time();
        Bytes b;
        uint16_t now = read_regs(lk, 15626, 1, b) ? bluetti::u16(b, 15626, 15626) : 0xFFFF;
        conn_log("Charger 2: R15626 0x%04X -> 0x%04X, reads back 0x%04X", old, nw, now);
        s_recheck[ui] = true;
        continue;
      }
      if (c.reg == CMD_CG_SETV || c.reg == CMD_CG_SETW || c.reg == CMD_CG_TOPW) {
        int ui = &lk - L;
        uint16_t r = c.reg == CMD_CG_SETV ? 15603 : c.reg == CMD_CG_SETW ? 15620 : 15631;
        bool okV = c.reg == CMD_CG_SETV ? (c.val >= CG2_V_MIN_DV && c.val <= CG2_V_MAX_DV)
                 : c.reg == CMD_CG_SETW ? (c.val >= CG2_W_MIN && c.val <= CG2_W_MAX)
                                        : (c.val >= CG2_TOP_MIN && c.val <= CG2_TOP_MAX);
        if (lk.charger != 2 || !okV) { conn_log("Charger 2: setting %u out of range - not sent", c.val); continue; }
        if (s_cgSetAt[ui] && esp_timer_get_time() - s_cgSetAt[ui] < 10000000) {
          conn_log("Charger 2: setting sent less than 10 s after the last one - not sent");
          continue;
        }
        Bytes w;
        if (!read_regs(lk, r, 1, w)) { conn_log("Charger 2: R%u unreadable - setting not sent", r); continue; }
        uint16_t old = bluetti::u16(w, r, r);
        bool sane = r == 15603 ? (old >= 100 && old <= 700) : old <= 3000;  // never overwrite a word we do not understand
        if (!sane) { conn_log("Charger 2: R%u reads %u (unexpected) - setting not sent", r, old); continue; }
        write_reg(lk, r, c.val);
        s_cgSetAt[ui] = esp_timer_get_time();
        Bytes b;
        uint16_t now = read_regs(lk, r, 1, b) ? bluetti::u16(b, r, r) : 0xFFFF;
        conn_log("Charger 2: R%u %u -> %u, reads back %u", r, old, c.val, now);
        s_recheck[ui] = true;
        continue;
      }
      if (c.reg != CMD_CG_POWER && c.reg != CMD_CG_SILENT) continue;  // nothing else is writable
      Bytes w;
      bool on, silent;
      if (!read_regs(lk, 15600, 1, w) || !cg_word_state(bluetti::u16(w, 15600, 15600), &on, &silent)) {
        conn_log("Charger 2: 15600 unreadable or unknown - switch not sent");
        continue;  // never write a guess over a word we do not understand
      }
      if (c.reg == CMD_CG_POWER) on = c.val; else silent = c.val;
      write_reg(lk, 15600, cg_word_set(bluetti::u16(w, 15600, 15600), on, silent));
      s_recheck[&lk - L] = true;
      continue;
    }
    if (lk.layout_v1) {
      if (c.reg == REG_LED) {
        // EB3A only (bluetti-bt-lib: R3034 1 low, 2 high, 3 SOS, 4 off; dump
        // showed 4 with the light off). Other V1 units: no light register known.
        if (strcmp(slots[&lk - L].name, "EB3A") != 0) continue;
        reg = 3034;
        val = c.val == 0 ? 4 : c.val > 3 ? 3 : c.val;  // off / cool->low / warm->high / SOS
      } else if (c.reg == REG_AC || c.reg == REG_DC) {
        reg = c.reg == REG_AC ? 3007 : 3008;
      } else {
        continue;
      }
    }
    write_reg(lk, reg, val);
    s_recheck[&lk - L] = true;
  }
}
// Send what is queued for this radio's units except `busy` (its reply is still awaited).
static void cmd_service(int sd, const Link *busy) {
  if (s_cmd_busy[sd] || s_dump_state == 1) return;
  s_cmd_busy[sd] = true;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    Link &lk = L[i];
    if (&lk == busy || side_of(lk) != sd || !lk.cmd_q || uxQueueMessagesWaiting(lk.cmd_q) == 0) continue;
    if (!lk.in_use || !lk.handshake_done || lk.conn == BLE_HS_CONN_HANDLE_NONE) continue;
    if (s_lock[i] || s_pw_slot == i) continue;
    cmd_run(lk);
  }
  s_cmd_busy[sd] = false;
}
// Read holding regs from a networked sub-device by its Modbus slave address.
static bool read_regs_slave(Link &lk, uint8_t slave, uint16_t addr, uint16_t count, Bytes &payload) {
  Bytes frame;
  if (!transact(lk, bluetti::buildReadSlave(slave, addr, count), frame)) return false;
  return bluetti::parseReadSlave(frame, slave, count, payload);
}
// Read each networked battery node's own 6100-block telemetry (6111 V, 6112 A,
// 6113 SOC, 6115 temp) over its slave address. Round-robin one node per poll so
// a big system doesn't stretch the poll cycle.
static void poll_packs(Link &lk, int idx) {
  int n = s_packs_n[idx];
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS || n <= 0) return;
  static int rr[BLUETTI_MAX_UNITS] = {0};
  int i = rr[idx] % n;
  rr[idx] = (rr[idx] + 1) % n;
  bluetti_pack_t &pk = s_packs[idx][i];
  if (pk.slave <= 0) return;
  Bytes p;
  if (!read_regs_slave(lk, (uint8_t)pk.slave, 6111, 5, p)) return;  // 6111..6115
  pk.voltDV = (int)bluetti::u16(p, 6111, 6111);
  pk.currDA = (int16_t)bluetti::u16(p, 6111, 6112);
  int soc = (int)bluetti::u16(p, 6111, 6113);
  pk.soc = (soc >= 0 && soc <= 100) ? soc : -1;
  int t = (int)bluetti::u16(p, 6111, 6115);
  pk.tempC = (t >= 1 && t <= 120) ? t - 41 : -100;  // same -41 rule as the main unit
}

// ---- temperature sampling log (old V1 layout units, e.g. AC200L) ----
// Appends candidate temperature registers to /sdcard/TEMPLOGn.CSV on every
// poll (~5 s) so the pack temperature can be told apart from the inverter
// temperature while the fan starts and stops. Opened/closed in the poll task.
static volatile int s_tlog_req = -1;     // slot to start logging, -1 = none
static volatile bool s_tlog_stop = false;
static volatile int s_tlog_slot = -1;    // slot being logged, -1 = off
static volatile int s_tlog_lines = 0;
static FILE *s_tlog_f = nullptr;
static const long TLOG_MAX_BYTES = 4L * 1024 * 1024;

static void tlog_service(void) {
  if (s_tlog_stop) {
    s_tlog_stop = false;
    s_tlog_req = -1;
    if (s_tlog_f) { fclose(s_tlog_f); s_tlog_f = nullptr; }
    s_tlog_slot = -1;
  }
  int r = s_tlog_req;
  if (r >= 0) {
    s_tlog_req = -1;
    if (s_tlog_f) { fclose(s_tlog_f); s_tlog_f = nullptr; }
    char fn[40];
    snprintf(fn, sizeof(fn), SD_DATA "/TEMPLOG%d.CSV", r + 1);
    s_tlog_f = fopen(fn, "a");
    if (s_tlog_f) {
      if (ftell(s_tlog_f) == 0) {
        if (L[r].layout_v1)
          fprintf(s_tlog_f, "time,uptime_s,soc,ac_out_w,ac_in_w,dc_in_w,pack_v,pack_a,"
                            "R41,R89,R91,R95,R97,R121,R122,R123\n");
        else
          fprintf(s_tlog_f, "time,uptime_s,soc,ac_out_w,ac_in_w,dc_in_w,pack_v,pack_a,"
                            "R6007,R6115,R6116,R6117,R6120,R6121,R6305\n");
      }
      s_tlog_slot = r;
      s_tlog_lines = 0;
    } else {
      ESP_LOGW(T, "[templog] cannot open %s (no SD card?)", fn);
      s_tlog_slot = -1;
    }
  }
}
bool bluetti_ble_templog_start(int idx) {
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS) return false;
  const Link &lk = L[idx];
  // old V1 layout (AC200L ...) or a plaintext AORA-layout unit (AC60 / AC60P)
  if (!lk.in_use || !lk.handshake_done || s_lock[idx] || (!lk.layout_v1 && lk.encrypted)) return false;
  s_tlog_stop = false;
  s_tlog_req = idx;
  wake_polls();
  return true;
}
void bluetti_ble_templog_stop(void) {
  s_tlog_stop = true;
  wake_polls();
}
int bluetti_ble_templog_state(int *lines) {
  if (lines) *lines = s_tlog_lines;
  return s_tlog_slot;
}

// Old (V1) register layout, e.g. AC200L. Only what bluetti-bt-lib documents is
// read; pack voltage/current, remaining time and temperature are not known yet
// for this layout and are left as "unknown".
static void poll_one_v1(Link &lk) {
  cmd_run(lk);
  // FLOG: request the 21000 networking / sub-device list (write R21000=1)
  { int fi = (int)(&lk - L);
    if (s_req21000[fi] > 0) { write_reg(lk, 21000, 1); s_req21000[fi]--; } }
  // Multi-pack: assert the chosen pack every poll (R3006), then the reads below
  // reflect that pack (R96, R98 pack V, R105-120 cells). The selection must be
  // re-sent each cycle - a one-shot write does not persist.
  int v1idx = (int)(&lk - L);
  // Pack scan: hold R3006 on one pack ~11s (the BMS takes ~10s to switch), then
  // read its model (R206). Spread across polls, non-blocking, so BLE stays alive.
  if (v1idx == s_scan_slot) {
    write_reg(lk, 3006, (uint16_t)s_scan_p);
    int64_t now = esp_timer_get_time();
    if (s_scan_t0 == 0) s_scan_t0 = now;
    if (now - s_scan_t0 >= 11000000) {  // held long enough -> this pack has switched in
      Bytes pv, pmn;
      bool okPv = read_regs(lk, 89, 11, pv);
      int packV = okPv ? (int)bluetti::u16(pv, 89, 98) : 0;  // R98 pack voltage
      // Units with more than 3 pack slots usually have empty ones: count a slot
      // only when R96 confirms the switch, so a stale pack is not added twice.
      if (okPv && s_scan_max > 3 && (int)bluetti::u16(pv, 89, 96) != s_scan_p) packV = 0;
      if (packV > 1000 && s_scan_n < V1_MAX_PACKS && read_regs(lk, 206, 6, pmn)) {  // present -> read model (R206)
        char nm[16] = "";
        int k = 0;
        for (size_t i = 0; i < pmn.size() && k < (int)sizeof(nm) - 1; i++) {
          unsigned char ch = pmn[i];
          if (ch >= 0x20 && ch < 0x7f) nm[k++] = (char)ch;
        }
        nm[k] = 0;
        snprintf(s_pack_models[s_scan_n], sizeof(s_pack_models[s_scan_n]), "%s", nm);
        s_scan_n++;
      }
      s_scan_p++;
      s_scan_t0 = 0;
      if (s_scan_p > s_scan_max) { s_pack_models_n = s_scan_n; s_scan_slot = -1; }  // done
    }
  } else if (v1idx >= 0 && v1idx < BLUETTI_MAX_UNITS && s_sel_pack[v1idx] > 0) {
    write_reg(lk, 3006, (uint16_t)s_sel_pack[v1idx]);
    vTaskDelay(pdMS_TO_TICKS(250));  // give the BMS a moment to switch before reading
  }
  Bytes a, e;
  bool okA = read_regs(lk, 10, 34, a);           // R10-43: model, serial, powers, SOC
  bool okE = okA && read_regs(lk, 3007, 2, e);   // R3007 AC, R3008 DC
  Bytes b, cv;
  bool okB = okA && read_regs(lk, 89, 11, b);    // R89-99: R92 pack V, R93 pack I, R95 temp (AC200L dump)
  // Same throttle as V2: cells live only on the CELL screen (else every ~6 s),
  // pack-model string at most every 30 s (it never changes mid-session).
  int64_t pnow1 = esp_timer_get_time();
  bool cellsDue1 = (s_focus == v1idx && s_focus_cells);  // per-cell data is used only on the CELL screen
  bool okC = okA && cellsDue1 && read_regs(lk, 105, 16, cv);  // R105-120: cell voltages, mV (AC200L / AC300)
  if (okC) lk.cells_us = pnow1;
  Bytes pm;
  bool pmDue = pnow1 - lk.pmodel_us > 30000000;
  bool okPm = okA && pmDue && read_regs(lk, 206, 6, pm);  // R206-211: pack model string, e.g. "B300K"
  if (okPm) lk.pmodel_us = pnow1;
  if (!okA) {
    ESP_LOGW(T, "[conn %u] poll (V1) failed", lk.conn);
    // Encrypted unit (AC240): same stale-session self-heal as poll_one.
    if (lk.encrypted && lk.handshake_done && ++lk.fail_count >= 5) {
      ESP_LOGW(T, "[conn %u] %d poll fails — forcing reconnect", lk.conn, lk.fail_count);
      lk.fail_count = 0;
      link_terminate(lk);
    }
    return;
  }
  lk.fail_count = 0;

  xSemaphoreTake(lk.live_lock, portMAX_DELAY);
  char m[13];
  size_t mn = 0;
  for (size_t i = 0; i < 12 && i < a.size(); i++) {  // plain ASCII, not byte-swapped
    unsigned char ch = a[i];
    if (ch == 0) break;
    if (ch >= 0x20 && ch < 0x7f) m[mn++] = (char)ch;
  }
  m[mn] = 0;
  while (mn > 0 && m[mn - 1] == ' ') m[--mn] = 0;
  if (mn > 0) snprintf(lk.live.model, sizeof(lk.live.model), "%s", m);
  int soc = bluetti::u16(a, 10, 43);
  lk.live.soc = (soc >= 0 && soc <= 100) ? soc : lk.live.soc;
  lk.live.dcIn = bluetti::u16(a, 10, 36);
  lk.live.acIn = bluetti::u16(a, 10, 37);
  lk.live.acOut = bluetti::u16(a, 10, 38);
  lk.live.dcOut = bluetti::u16(a, 10, 39);
  int in = lk.live.acIn + lk.live.dcIn, out = lk.live.acOut + lk.live.dcOut;
  lk.live.chgState = in > out ? 1 : out > 0 ? 2 : 0;
  // From one AC200L dump (790 W load, SOC 68%): R92 = 5122 (51.22 V),
  // R93 = 169 (16.9 A, ~865 W at the pack), R95 = 21 (deg C, = R121 - 41).
  // Sign of R93 while charging is not confirmed yet, so keep the magnitude and
  // let chgState give the direction.
  if (okB) {
    int v = bluetti::u16(b, 89, 92), cur = (int16_t)bluetti::u16(b, 89, 93), t = bluetti::u16(b, 89, 95);
    if (v >= 100 && v <= 700) v *= 10;  // AC240 reports R92 in 0.1 V (519), AC200L in 0.01 V (5122)
    lk.live.packV = (v >= 1000 && v < 7000) ? v : 0;  // 10-70 V plausible
    lk.live.packI = cur < 0 ? -cur : cur;
    lk.live.tempC = (t >= 1 && t <= 80) ? t : -100;
    // multi-pack: R91 = pack count (incl. internal), R96 = the pack R105-120
    // currently reflects. Write R3006 to switch packs (B300/B300K expansion).
    int pc = bluetti::u16(b, 89, 91), pn = bluetti::u16(b, 89, 96), ps = bluetti::u16(b, 89, 99);
    lk.live.packCount = (pc >= 1 && pc <= V1_MAX_PACKS) ? pc : 1;
    lk.live.packCur = (pn >= 1 && pn <= V1_MAX_PACKS) ? pn : 0;
    // R99 = SOC of the selected pack (confirmed in sidieje/bluetti-bt-lib ac300.py).
    lk.live.packSoc = (lk.live.packCount > 1 && ps >= 0 && ps <= 100) ? ps : -1;
  } else {
    lk.live.packV = 0;
    lk.live.packI = 0;
    lk.live.tempC = -100;
    lk.live.packCount = 0;
    lk.live.packCur = 0;
    lk.live.packSoc = -1;
  }
  // pack model string (R206+, plain ASCII, nulls between chars -> skip them):
  // "B300K" etc. Follows R3006, so it names whichever pack is selected. Only
  // meaningful when more than one pack is present.
  lk.live.packName[0] = 0;
  if (okPm && lk.live.packCount > 1) {
    int k = 0;
    for (size_t i = 0; i < pm.size() && k < (int)sizeof(lk.live.packName) - 1; i++) {
      unsigned char ch = pm[i];
      if (ch >= 0x20 && ch < 0x7f) lk.live.packName[k++] = (char)ch;
    }
    lk.live.packName[k] = 0;
  }
  lk.live.minFull = 0;   // not found yet for this layout
  lk.live.minEmpty = 0;
  if (okC) {
    int n = 0;
    for (int i = 0; i < 16; i++) {
      int mv = bluetti::u16(cv, 105, (uint16_t)(105 + i));
      if (mv < 2000 || mv > 4500) break;  // first implausible value ends the list
      lk.live.cellMv[n++] = mv;
    }
    lk.live.cellCount = n;
    lk.live.cellSeries = n;
    lk.live.cellMaxMv = lk.live.cellMinMv = 0;
    lk.live.cellMaxNo = lk.live.cellMinNo = 0;
    for (int i = 0; i < n; i++) {
      if (lk.live.cellMaxNo == 0 || lk.live.cellMv[i] > lk.live.cellMaxMv) { lk.live.cellMaxMv = lk.live.cellMv[i]; lk.live.cellMaxNo = i + 1; }
      if (lk.live.cellMinNo == 0 || lk.live.cellMv[i] < lk.live.cellMinMv) { lk.live.cellMinMv = lk.live.cellMv[i]; lk.live.cellMinNo = i + 1; }
    }
  }
  lk.live.ledMode = 0;
  lk.live.ledOn = false;
  Bytes led;
  if (okE && strcmp(slots[&lk - L].name, "EB3A") == 0 && read_regs(lk, 3034, 1, led)) {
    int m = bluetti::u16(led, 3034, 3034);  // 1 low, 2 high, 3 SOS, 4 off
    lk.live.ledMode = (m >= 1 && m <= 3) ? m : 0;
    lk.live.ledOn = lk.live.ledMode != 0;
  }
  if (okE) {
    lk.live.acOn = bluetti::u16(e, 3007, 3007) != 0;
    lk.live.dcOn = bluetti::u16(e, 3007, 3008) != 0;
  }
  int ai = lk.live.acIn, ao = lk.live.acOut, di = lk.live.dcIn, pv = lk.live.packV, pi = lk.live.packI;
  xSemaphoreGive(lk.live_lock);
  lk.dirty = true;
  ESP_LOGI(T, "[conn %u] poll ok (V1): SOC=%d%% AC in/out=%d/%d", lk.conn, soc, ai, ao);

  if (s_tlog_f && s_tlog_slot == (int)(&lk - L) && okB) {
    Bytes t3;
    bool okT = read_regs(lk, 121, 3, t3);
    char ts[24] = "";
    time_t now = time(nullptr);
    struct tm tmv;
    if (localtime_r(&now, &tmv) && tmv.tm_year + 1900 >= 2024) strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmv);
    fprintf(s_tlog_f, "%s,%lld,%d,%d,%d,%d,%.2f,%.1f,%u,%u,%u,%u,%u,",
            ts, (long long)(esp_timer_get_time() / 1000000), soc, ao, ai, di, pv / 100.0, pi / 10.0,
            (unsigned)bluetti::u16(a, 10, 41), (unsigned)bluetti::u16(b, 89, 89), (unsigned)bluetti::u16(b, 89, 91),
            (unsigned)bluetti::u16(b, 89, 95), (unsigned)bluetti::u16(b, 89, 97));
    if (okT)
      fprintf(s_tlog_f, "%u,%u,%u\n", (unsigned)bluetti::u16(t3, 121, 121), (unsigned)bluetti::u16(t3, 121, 122),
              (unsigned)bluetti::u16(t3, 121, 123));
    else
      fprintf(s_tlog_f, ",,\n");
    fflush(s_tlog_f);
    s_tlog_lines = s_tlog_lines + 1;
    if (ftell(s_tlog_f) > TLOG_MAX_BYTES) {  // keep the SD card from filling up
      fclose(s_tlog_f);
      s_tlog_f = nullptr;
      s_tlog_slot = -1;
    }
  }
}

// ---- Bluetooth password (R7-R9+) ----
static const uint16_t REG_PW = 7;

static void md5_of(const char *s, uint8_t out[16]) {
  mbedtls_md5((const unsigned char *)s, s ? strlen(s) : 0, out);
}
// Recovery password: only its MD5 is in the firmware, never the text itself, so
// the public repo does not carry it. Typed at a password prompt, it authorises
// the action without the unit's own password (and never changes the unit).
static const uint8_t RECOVERY_MD5[16] = {0xb3, 0x58, 0xd1, 0x29, 0x76, 0x77, 0xae, 0x4e, 0x2c, 0x21, 0xdf, 0x74, 0x4e, 0x43, 0x34, 0x03};
bool bluetti_ble_is_recovery(const char *s) {
  if (!s || !s[0]) return false;
  uint8_t h[16];
  md5_of(s, h);
  return memcmp(h, RECOVERY_MD5, 16) == 0;
}
// Common unit password (set in SETTINGS): one password for every registered
// unit. Only its MD5 is kept on the Tab5, never the text. When a newly
// registered unit's own password matches it, the unit unlocks with no prompt.
static uint8_t s_common_md5[16];
static bool s_common_set = false;
static void load_common(void) {
  nvs_handle_t h;
  s_common_set = false;
  if (nvs_open("btcpw", NVS_READONLY, &h) != ESP_OK) return;
  size_t sz = 16;
  s_common_set = nvs_get_blob(h, "h", s_common_md5, &sz) == ESP_OK && sz == 16;
  nvs_close(h);
}
void bluetti_ble_common_set(const char *pw) {
  if (bluetti_ble_is_recovery(pw)) return;  // keep the recovery password out of the common slot
  nvs_handle_t h;
  if (nvs_open("btcpw", NVS_READWRITE, &h) != ESP_OK) return;
  if (pw && pw[0]) {
    md5_of(pw, s_common_md5);
    s_common_set = true;
    nvs_set_blob(h, "h", s_common_md5, 16);
  } else {
    s_common_set = false;
    nvs_erase_key(h, "h");
  }
  nvs_commit(h);
  nvs_close(h);
}
bool bluetti_ble_common_is_set(void) { return s_common_set; }
// True if this unit's own password (either byte order) is the common one.
static bool pw_is_common(const Bytes &regs) {
  if (!s_common_set) return false;
  std::string a, b;
  uint8_t h[16];
  if (bluetti::pwDecode(regs, false, a) && !a.empty()) { md5_of(a.c_str(), h); if (memcmp(h, s_common_md5, 16) == 0) return true; }
  if (bluetti::pwDecode(regs, true, b) && !b.empty()) { md5_of(b.c_str(), h); if (memcmp(h, s_common_md5, 16) == 0) return true; }
  return false;
}
DRAM_ATTR static portMUX_TYPE s_pw_mux = portMUX_INITIALIZER_UNLOCKED;
static bt_pw_op_t s_pw_op;
static volatile bool s_pw_force;
static char s_pw_cur[24], s_pw_next[12];  // cur holds up to the recovery password
static volatile bt_pw_res_t s_pw_res = BT_PW_IDLE;
static int s_pw_wrong[BLUETTI_MAX_UNITS];
static int64_t s_pw_until[BLUETTI_MAX_UNITS];  // no more tries before this time

// 1 = password set, 0 = none, -1 = no such registers on this unit, -2 = no answer
static int pw_read(Link &lk, Bytes &regs) {
  Bytes frame;
  // The Bluetooth connection password is a fixed 6-byte field at R7-R9 on every
  // model (6 digits in the BLUETTI app). Read only those three registers.
  if (!transact(lk, bluetti::buildRead(REG_PW, 3), frame)) return -2;
  if (!bluetti::parseRead(frame, 3, regs)) return -1;
  std::string a, b;
  bool okA = bluetti::pwDecode(regs, false, a), okB = bluetti::pwDecode(regs, true, b);
  if (!okA && !okB) return -1;  // not text: something else lives here on this model
  return a.empty() && b.empty() ? 0 : 1;
}
// Does `pw` match? *plain reports the character order this unit uses.
static bool pw_match(const Bytes &regs, const char *pw, bool *plain) {
  std::string s;
  *plain = false;
  if (bluetti::pwDecode(regs, false, s) && s == pw) return true;
  *plain = true;
  if (bluetti::pwDecode(regs, true, s) && s == pw) return true;
  *plain = false;
  return false;
}
static void pw_unlock(Link &lk) {
  int i = (int)(&lk - L);
  lock_save(i, false);
  xSemaphoreTake(lk.live_lock, portMAX_DELAY);
  lk.live.locked = false;
  xSemaphoreGive(lk.live_lock);
  set_live(lk, true, false);
}
static bt_pw_res_t pw_run(Link &lk, bt_pw_op_t op, const char *cur, const char *next, bool force) {
  int i = (int)(&lk - L);
  if (!force && (op == BT_PW_UNLOCK || op == BT_PW_CHECK || op == BT_PW_SET) && esp_timer_get_time() < s_pw_until[i])
    return BT_PW_WAIT;
  Bytes regs;
  int st = pw_read(lk, regs);
  if (st == -2) return BT_PW_FAILED;
  s_pw_stat[i] = st;
  if (op == BT_PW_STATUS) return BT_PW_OK;
  bool plain = false;
  if (st == 1 && force) {
    // hidden mode: no current password. R7-R9 is readable, so decode the order
    // the unit uses (swapped on current firmware) and overwrite without a match.
    std::string s;
    plain = !(bluetti::pwDecode(regs, false, s) && !s.empty());
  } else if (st == 1 && !pw_match(regs, cur, &plain)) {
    if (++s_pw_wrong[i] >= 5) {
      s_pw_wrong[i] = 0;
      s_pw_until[i] = esp_timer_get_time() + 30000000LL;
      return BT_PW_WAIT;
    }
    return BT_PW_WRONG;
  }
  s_pw_wrong[i] = 0;
  if (st == 1) conn_log("password accepted (order %s)", plain ? "plain" : "swapped");
  if (op == BT_PW_UNLOCK) { pw_unlock(lk); return BT_PW_OK; }
  if (op == BT_PW_CHECK) return BT_PW_OK;
  if (st < 0) return BT_PW_FAILED;  // SET: never write where no password was recognised
  // The password is 6 characters, so it always fits the 3-register field.
  std::string oldpw;
  bluetti::pwDecode(regs, plain, oldpw);
  Bytes want = bluetti::pwEncode(next, plain, 3), frame, back;
  for (int t = 0; t < 2; t++) {
    bool ok = transact(lk, bluetti::buildWriteMulti(REG_PW, want), frame) && bluetti::parseWriteMulti(frame, REG_PW, 3);
    vTaskDelay(pdMS_TO_TICKS(300));  // the unit applies it in a background task
    if (read_regs(lk, REG_PW, 3, back) && back == want) {  // trust the read-back, not the echo
      s_pw_stat[i] = next[0] ? 1 : 0;
      conn_log("password %s%s", next[0] ? "changed" : "removed", force ? " (hidden mode)" : "");
      if (force && s_lock[i]) pw_unlock(lk);  // user proved control: let the unit in
      return BT_PW_OK;
    }
    if (frame.size() >= 2 && !ok && (frame[1] & 0x80)) break;  // refused: no point in repeating
  }
  Bytes restore = bluetti::pwEncode(oldpw, plain, 3);  // best-effort: put the old password back
  transact(lk, bluetti::buildWriteMulti(REG_PW, restore), frame);
  conn_log("password change was not taken by the unit");
  return BT_PW_FAILED;
}
static void pw_service(Link &lk) {
  if (s_pw_slot != (int)(&lk - L)) return;
  bt_pw_op_t op;
  char cur[24], next[12];
  portENTER_CRITICAL(&s_pw_mux);
  op = s_pw_op;
  memcpy(cur, s_pw_cur, sizeof(cur));
  memcpy(next, s_pw_next, sizeof(next));
  memset(s_pw_cur, 0, sizeof(s_pw_cur));
  memset(s_pw_next, 0, sizeof(s_pw_next));
  portEXIT_CRITICAL(&s_pw_mux);
  bt_pw_res_t r = pw_run(lk, op, cur, next, s_pw_force);
  s_pw_slot = -1;
  s_pw_res = r;
}
// A locked unit is only asked for its password registers (which also keeps the
// link alive); queued commands are dropped. True while it stays locked.
static bool pw_gate(Link &lk) {
  int i = (int)(&lk - L);
  if (!s_lock[i]) return false;
  Cmd c;
  while (xQueueReceive(lk.cmd_q, &c, 0) == pdTRUE) {}
  Bytes regs, p;
  int st = pw_read(lk, regs);
  if (st == -2) {
    if (++lk.pw_miss < 3) return true;
    lk.pw_miss = 0;
    // Silent on R7 but answering normal reads = a model without these registers.
    if (!read_regs(lk, lk.layout_v1 ? 10 : 100, 1, p)) {
      link_terminate(lk);  // stale session: reconnect
      return true;
    }
    st = -1;
  }
  lk.pw_miss = 0;
  s_pw_stat[i] = st;
  if (st <= 0) {
    conn_log(st == 0 ? "no Bluetooth password set" : "no Bluetooth password on this model");
    pw_unlock(lk);
    return false;
  }
  if (pw_is_common(regs)) {  // one common password set and this unit uses it: no prompt
    conn_log("unit password matches the common password — unlocking");
    pw_unlock(lk);
    return false;
  }
  xSemaphoreTake(lk.live_lock, portMAX_DELAY);
  bool first = !lk.live.locked;
  lk.live.locked = true;
  xSemaphoreGive(lk.live_lock);
  if (first) { lk.dirty = true; conn_log("Bluetooth password required"); }
  return true;
}
bool bluetti_ble_pw_request(int slot, bt_pw_op_t op, const char *cur, const char *next, bool force) {
  if (slot < 0 || slot >= BLUETTI_MAX_UNITS || s_pw_slot >= 0) return false;
  const Link &lk = L[slot];
  if (!lk.in_use || !lk.handshake_done || lk.conn == BLE_HS_CONN_HANDLE_NONE) return false;
  if (s_lock[slot] && op != BT_PW_UNLOCK && !force) return false;
  portENTER_CRITICAL(&s_pw_mux);
  s_pw_op = op;
  s_pw_force = force;
  memset(s_pw_cur, 0, sizeof(s_pw_cur));
  memset(s_pw_next, 0, sizeof(s_pw_next));
  strncpy(s_pw_cur, cur ? cur : "", sizeof(s_pw_cur) - 1);
  strncpy(s_pw_next, next ? next : "", sizeof(s_pw_next) - 1);
  portEXIT_CRITICAL(&s_pw_mux);
  s_pw_res = BT_PW_BUSY;
  s_pw_slot = slot;
  wake_polls();
  return true;
}
bt_pw_res_t bluetti_ble_pw_result(void) {
  int i = s_pw_slot;  // the link dropped while waiting: do not stay busy for ever
  if (i >= 0 && (!L[i].in_use || !L[i].handshake_done)) { s_pw_slot = -1; s_pw_res = BT_PW_FAILED; }
  return s_pw_res;
}
int bluetti_ble_pw_status(int slot) {
  return (slot >= 0 && slot < BLUETTI_MAX_UNITS) ? s_pw_stat[slot] : -1;
}
bool bluetti_ble_slot_locked(int slot) {
  return slot >= 0 && slot < BLUETTI_MAX_UNITS && s_lock[slot] && L[slot].live.locked;
}

// BLUETTI Charger 2 (DC charger: solar + car alternator in, power station and
// a battery port out). Everything sits at 15500-15631; the common V2 places
// (model 110, SOC 102) are not used. Reads per bluetti-bt-lib charger2.py:
// a read starting at 15599 is not answered, so the switch word is read from 15600.
// Charger 1: 15510-15530 (its own block), 15531-15546 ports DC1-DC4, 15553-15556
// energy, 15600 switches. Items the sources disagree on follow s_cg1_type.
static void poll_one_charger1(Link &lk) {
  Bytes a, p, en, c, mn;
  bool okA = read_regs(lk, 15510, 21, a);
  bool okP = okA && read_regs(lk, 15531, 16, p);
  bool okE = okA && read_regs(lk, 15553, 4, en);
  bool okC = okA && read_regs(lk, 15600, 1, c);
  bool okM = okA && !lk.live.model[0] && read_regs(lk, 15500, 6, mn);
  if (!okA) {
    if (lk.handshake_done && ++lk.fail_count >= 5) {
      lk.fail_count = 0;
      link_terminate(lk);
    }
    return;
  }
  lk.fail_count = 0;
  const int t = s_cg1_type;
  auto u = [&](uint16_t reg) { return (int)bluetti::u16(a, 15510, reg); };
  auto u32 = [&](uint16_t lo, uint16_t hi) {  // two words, order per type bit1
    return (t & 2) ? (int)(((uint32_t)lo << 16) | hi) : (int)(((uint32_t)hi << 16) | lo);
  };
  xSemaphoreTake(lk.live_lock, portMAX_DELAY);
  bluetti_live_t &v = lk.live;
  v.isCharger = true;
  v.cgKind = 1;
  if (okM) {
    std::string m = bluetti::swapString(mn, 0, 12);
    if (!m.empty()) snprintf(v.model, sizeof(v.model), "%s", m.c_str());
  }
  v.cgCarDV = u(15510);
  v.cgR511 = u(15511);
  v.cgR512 = u(15512);
  v.cgR513 = u(15513);
  v.cgFlow = u(15514);
  v.cgBatType = u(15515);
  v.cgFault = u(15516);
  v.cgState = u(15526);
  for (int k = 0; k < 4; k++) v.cgTot[k] = (uint16_t)u(15527 + k);
  for (int k = 0; k < 21; k++) v.cgBlk[k] = (uint16_t)u(15510 + k);
  if (okP)
    for (int k = 0; k < 4; k++) {
      uint16_t b = 15531 + 4 * k;
      v.cgPortDV[k] = (int16_t)bluetti::u16(p, 15531, b);
      v.cgPortCA[k] = (int16_t)bluetti::u16(p, 15531, b + 1);
      v.cgPortCA2[k] = (int16_t)bluetti::u16(p, 15531, b + 2);
      v.cgPortW[k] = (int16_t)bluetti::u16(p, 15531, b + 3);
    }
  if (okE) {
    v.cgEnIn = u32(bluetti::u16(en, 15553, 15553), bluetti::u16(en, 15553, 15554));
    v.cgEnOut = u32(bluetti::u16(en, 15553, 15555), bluetti::u16(en, 15553, 15556));
  }
  if (okC) {
    bool on, silent;
    if (cg_word_state(bluetti::u16(c, 15600, 15600), &on, &silent)) { v.cgOn = on; v.cgSilent = silent; }
    else { v.cgOn = v.cgSilent = -1; }
  }
  // what the screen shows, per the chosen reading
  int car = (t & 4) ? 2 : 0, st = (t & 4) ? 1 : 2;  // port index: A car DC1 / station DC3, B car DC3 / station DC2
  v.cgAltDV = v.cgCarDV;
  v.cgAltW = abs(v.cgPortW[car]);
  v.cgAltCA = abs(v.cgPortCA[car]) * 10;  // 0.1 A -> 0.01 A units used by the screen
  v.cgOutDV = v.cgR511;
  v.cgOutCA = v.cgR512 * 10;
  v.cgOutW = (t & 1) ? abs(v.cgPortW[st]) : v.cgR513;
  v.cgSolarW = v.cgBatW = 0;
  v.soc = -1;  // Charger 1 does not report the station's SOC
  v.dcIn = v.cgAltW;
  v.dcOut = v.cgOutW;
  v.acIn = v.acOut = 0;
  v.acOn = false;
  v.dcOn = v.cgOn == 1;
  v.ledOn = false;
  v.ledMode = 0;
  v.chgState = v.cgOutW > 5 ? 1 : 0;
  v.minFull = v.minEmpty = 0;
  v.tempC = -100;
  v.cellCount = 0;
  v.packCount = 0;
  v.cfgValid = 0;
  xSemaphoreGive(lk.live_lock);
}
static void poll_one_charger(Link &lk) {
  cmd_run(lk);
  if (lk.charger == 1) { poll_one_charger1(lk); return; }
  Bytes a, s, c, rv, mn;
  bool okA = read_regs(lk, 15531, 24, a);            // 15531-15554: DC1-DC6 (solar, station, alternator, battery port, DC5, DC6)
  bool okS = okA && read_regs(lk, 15584, 1, s);      // station SOC
  bool okC = okA && read_regs(lk, 15600, 4, c);      // 15600 switches, 15603 charging voltage
  bool okR = okA && read_regs(lk, 15620, 12, rv);    // 15620 charging power, 15626 reverse, 15631 top-up W
  bool okM = okA && !lk.live.model[0] && read_regs(lk, 15500, 6, mn);
  Bytes dps;
  bool okDp = okA && read_regs(lk, 15514, 1, dps);   // 15514 state: bit 5 = D+ seen (engine on), masapp 2026-12-22
  if (!okA) {
    if (lk.handshake_done && ++lk.fail_count >= 5) {
      ESP_LOGW(T, "[conn %u] %d Charger 2 poll fails — forcing reconnect", lk.conn, lk.fail_count);
      lk.fail_count = 0;
      link_terminate(lk);
    }
    return;
  }
  lk.fail_count = 0;
  auto sg = [&](uint16_t reg) { return -(int)(int16_t)bluetti::u16(a, 15531, reg); };  // lib: multiplier -1
  xSemaphoreTake(lk.live_lock, portMAX_DELAY);
  bluetti_live_t &v = lk.live;
  v.isCharger = true;
  v.cgKind = 2;
  if (okM) {
    std::string m = bluetti::swapString(mn, 0, 12);
    if (!m.empty()) snprintf(v.model, sizeof(v.model), "%s", m.c_str());
    if (charger_kind(v.model) == 1) lk.charger = 1;  // its own name says Charger 1
  }
  v.cgSolarDV = bluetti::u16(a, 15531, 15531);
  v.cgSolarCA = bluetti::u16(a, 15531, 15532);
  v.cgSolarW = bluetti::u16(a, 15531, 15534);
  v.cgOutDV = bluetti::u16(a, 15531, 15535);
  v.cgOutCA = sg(15536);
  v.cgOutW = sg(15538);
  v.cgAltDV = bluetti::u16(a, 15531, 15539);
  // The registers count what flows into the charger as positive: from the car +786 while
  // -727 went out to the station (masapp 2026-12-24). Here: positive = from the car.
  v.cgAltCA = -sg(15540);
  v.cgAltW = -sg(15542);
  v.cgBatDV = bluetti::u16(a, 15531, 15543);
  v.cgBatW = sg(15546);
  if (okDp) {  // what bit 5 really means: it was on with the engine off while the pack fed the station (masapp 2026-12-26)
    static int last[BLUETTI_MAX_UNITS];
    const int i = (int)(&lk - L), w = bluetti::u16(dps, 15514, 15514);
    if (last[i] != w + 1) {
      last[i] = w + 1;
      char m[120];
      snprintf(m, sizeof(m), "state word 0x%04X: car %.1f V %d W, solar %d W, station %d W, pack %d W", w, v.cgAltDV / 10.0f, v.cgAltW, v.cgSolarW, v.cgOutW, v.cgBatW);
      ui_event(i, m, "");
    }
  }
  v.cgDplus = okDp ? ((bluetti::u16(dps, 15514, 15514) & 0x20) ? 1 : 0) : -1;
  // Raw DC1-DC6 as the firmware notes lay them out (DC5 / DC6 are not in bluetti-bt-lib;
  // the DC HUB is expected on one of them). Shown small on the screen to find out which.
  for (int k = 0; k < 6; k++) {
    uint16_t b = 15531 + 4 * k;
    v.cgPortDV[k] = (int16_t)bluetti::u16(a, 15531, b);
    v.cgPortCA[k] = (int16_t)bluetti::u16(a, 15531, b + 1);
    v.cgPortCA2[k] = (int16_t)bluetti::u16(a, 15531, b + 2);
    v.cgPortW[k] = (int16_t)bluetti::u16(a, 15531, b + 3);
  }
  if (okS) {
    int soc = bluetti::u16(s, 15584, 15584);
    // It is the expansion battery on the BAT port, not the station on PPS (masapp 2026-12-25:
    // nothing there, 0 % in the BLUETTI app too). 0 with no pack voltage and no watts: none.
    v.soc = (soc > 0 && soc <= 100) || (soc == 0 && (v.cgBatDV >= 400 || abs(v.cgBatW) > 5)) ? soc : -1;
  }
  if (okC) {
    bool on, silent;
    if (cg_word_state(bluetti::u16(c, 15600, 15600), &on, &silent)) { v.cgOn = on; v.cgSilent = silent; }
    else { v.cgOn = v.cgSilent = -1; }
    v.cgSetDV = bluetti::u16(c, 15600, 15603);
  }
  if (okR) {
    v.cgSetW = bluetti::u16(rv, 15620, 15620);
    uint16_t w = bluetti::u16(rv, 15620, 15626);
    int mode = w >> 8, sw = w & 3;
    bool known = (mode == 1 || mode == 2 || mode == 4) && (sw == 1 || sw == 2);  // else a misplaced answer
    v.cgRev = known ? (sw == 1) : -1;
    v.cgRevMode = known ? mode : 0;
    v.cgTopUpW = bluetti::u16(rv, 15620, 15631);
  }
  // Shared fields, so the common parts of the UI (ALL UNITS, Siri) still read sensibly:
  // what goes into the station counts as charging.
  v.dcIn = v.cgSolarW + (v.cgAltW > 0 ? v.cgAltW : 0);
  v.dcOut = v.cgOutW > 0 ? v.cgOutW : 0;
  v.acIn = v.acOut = 0;
  v.acOn = false;
  v.dcOn = v.cgOn == 1;
  v.ledOn = false;
  v.ledMode = 0;
  v.chgState = v.cgOutW > 5 ? 1 : 0;
  v.minFull = v.minEmpty = 0;
  v.tempC = -100;
  v.cellCount = 0;
  v.packCount = 0;
  v.cfgValid = 0;
  xSemaphoreGive(lk.live_lock);
}
static void poll_one(Link &lk, TickType_t &pack_at) {
  pw_service(lk);
  if (pw_gate(lk)) return;
  if (lk.charger) { poll_one_charger(lk); return; }
  if (lk.layout_v1) { poll_one_v1(lk); return; }
  cmd_run(lk);
  // FLOG: request the 21000 networking / sub-device list (write R21000=1)
  { int fi = (int)(&lk - L);
    if (s_req21000[fi] > 0) { write_reg(lk, 21000, 1); s_req21000[fi]--; } }

  Bytes a, b, e, d;
  // R100-119 and R140-147 in one request (R120-139 come along, unused).
  bool okA = false, okB = false;
  if (lk.merge_a >= 0) {
    Bytes ab;
    if (read_regs(lk, 100, 48, ab) && ab.size() >= 96) {
      a.assign(ab.begin(), ab.begin() + 40);
      b.assign(ab.begin() + 80, ab.begin() + 96);
      okA = okB = true;
      lk.merge_a = 1;
      lk.mfail_a = 0;
    }
  }
  const bool mergedA = okA;
  if (!okA) {
    okA = read_regs(lk, 100, 20, a);
    if (okA && lk.merge_a >= 0 && ++lk.mfail_a >= 2) {  // the short read works, the long one does not
      lk.merge_a = -1;
      conn_log("R100-147 in one read refused — separate reads for this unit");
    }
  }
  // R102 is the SOC here, so > 100 means this is not the AORA layout (AC240 read
  // "396%"). If the old layout answers with a model name and a sane SOC, switch
  // to it for the rest of the connection.
  if (okA && bluetti::u16(a, 100, 102) > 100) {
    Bytes o;
    if (read_regs(lk, 10, 34, o)) {
      int n = 0;
      while (n < 12 && isalnum((unsigned char)o[n])) n++;
      if (n >= 4 && (n == 12 || o[n] == 0) && bluetti::u16(o, 10, 43) <= 100) {
        lk.layout_v1 = true;
        conn_log("old (V1) register layout detected — switching");
        poll_one_v1(lk);
      }
    }
    return;  // never show an impossible SOC
  }
  if (okA && !mergedA) okB = read_regs(lk, 140, 8, b);
  // V2 (AORA/Elite, encrypted) charge settings: R2020 mode, R2021 power lifting,
  // R2022 discharge floor %, R2023 charge limit %. Not read on AC60 (plaintext)
  // or V1 units, so the CONFIG screen stays hidden for those.
  Bytes cf;
  // Heavy, rarely-needed reads are throttled so the dashboard essentials
  // (R100/R140/LED) dominate each poll and the shown unit keeps up with the
  // station's ~1s updates. CONFIG rarely changes; cells only need to be live
  // while the CELL screen is open.
  int64_t pnow = esp_timer_get_time();
  int fidx = (int)(&lk - L);
  // A unit that is not on the screen gets the short poll (the values above: SOC,
  // W, pack V / A - all the CSV and the Wh sums need); its switches (LED / AC /
  // DC) and CONFIG come with every third poll, or at once after a command.
  bool full = s_focus == fidx || s_force_full[fidx] || !lk.live.model[0] || (lk.light_n++ % 3) == 0;
  s_force_full[fidx] = false;
  bool cfgDue   = pnow - lk.cfg_us   > 10000000;  // CONFIG block at most every 10 s
  bool cellsDue = (s_focus == fidx && s_focus_cells);  // per-cell data is used only on the CELL screen
  bool wantCf = okA && full && !lk.layout_v1 && lk.encrypted && cfgDue;
  bool okC = false, okCf = false;
  if (okA && full && wantCf && lk.merge_c >= 0) {  // R2007-2012 and R2014-2023 in one request
    Bytes ec;
    if (read_regs(lk, REG_LED, 17, ec) && ec.size() >= 34) {
      e.assign(ec.begin(), ec.begin() + 12);
      cf.assign(ec.begin() + 14, ec.begin() + 34);
      okC = okCf = true;
      lk.merge_c = 1;
      lk.mfail_c = 0;
    }
  }
  if (okA && full && !okC) {
    okC = read_regs(lk, REG_LED, 6, e);
    if (okC && wantCf && lk.merge_c >= 0 && ++lk.mfail_c >= 2) {
      lk.merge_c = -1;
      conn_log("R2007-2023 in one read refused — separate reads for this unit");
    }
    if (wantCf) okCf = read_regs(lk, 2014, 10, cf);  // R2014-2023
  }
  if (okCf) lk.cfg_us = pnow;
  // AC60 / AC60P (plaintext, AORA-style layout): R6115 temp, R6116 / R6117
  // lowest / highest cell (mV), R6120 / R6121 further temperatures.
  Bytes g;
  bool okG = okA && !lk.encrypted && read_regs(lk, 6115, 7, g);
  // Per-cell voltages (AORA family) from R6302 on, mV. R6300 is NOT the count
  // (AORA300: 3, AORA10: 0), so the cells are the run of plausible values from
  // R6302, accepted only when their sum matches the pack voltage R100:
  //   AORA300 R6302-6304 = 3248 3249 3250, sum 9.747 V = R100 9.75 V (3S)
  //   AORA10  R6302-6303 = 3320 3317,      sum 6.637 V = R100 6.63 V (2S)
  // AC60P has zeros there and falls back to R6116 / R6117 (lowest / highest).
  Bytes hc;
  bool okH = okA && cellsDue && read_regs(lk, 6300, 18, hc);
  if (okH) lk.cells_us = pnow;
  bool okD = false;
  if (okA && (pack_at == 0 || xTaskGetTickCount() - pack_at > pdMS_TO_TICKS(60000))) {
    pack_at = xTaskGetTickCount();
    okD = read_regs(lk, 6005, 5, d);
  }
  if (!okA && !lk.live.model[0]) {
    // A Charger 2 whose name did not give it away answers only in its own range.
    Bytes t;
    if (read_regs(lk, 15500, 6, t) && charger_kind(bluetti::swapString(t, 0, 12).c_str())) {
      lk.charger = charger_kind(bluetti::swapString(t, 0, 12).c_str());
      conn_log("Charger %d detected (15500) — switching", lk.charger);
      return;
    }
  }
  if (!okA) {
    ESP_LOGW(T, "[conn %u] poll failed", lk.conn);
    // Self-heal: a unit that kept a stale session across our reboot answers the
    // handshake but then never replies to polls. After several misses, drop the
    // link so it reconnects fresh instead of staying stuck.
    if (lk.handshake_done && ++lk.fail_count >= 5) {
      ESP_LOGW(T, "[conn %u] %d poll fails — forcing reconnect", lk.conn, lk.fail_count);
      lk.fail_count = 0;
      link_terminate(lk);
    }
    return;
  }
  lk.fail_count = 0;

  xSemaphoreTake(lk.live_lock, portMAX_DELAY);
  std::string m = bluetti::swapString(a, (110 - 100) * 2, 12);
  if (!m.empty()) snprintf(lk.live.model, sizeof(lk.live.model), "%s", m.c_str());
  lk.live.packV = bluetti::u16(a, 100, 100);
  lk.live.packI = (int16_t)bluetti::u16(a, 100, 101);
  // The AC2A reports R101 in 0.01 A, not 0.1 A (masapp, SCR008: 3.7 A / 98 W
  // shown with a < 1 W camera on DC, idle; one tenth fits). Round to 0.1 A.
  if (strncmp(lk.live.model, "AC2A", 4) == 0) {
    int c = lk.live.packI;
    lk.live.packI = c >= 0 ? (c + 5) / 10 : -((-c + 5) / 10);
  }
  lk.live.packCount = 0;  // AORA/plaintext units report a single aggregated pack here
  lk.live.packSoc = -1;
  lk.live.packName[0] = 0;
  lk.live.soc = bluetti::u16(a, 100, 102);
  lk.live.chgState = bluetti::u16(a, 100, 103);
  lk.live.minFull = bluetti::u16(a, 100, 104);
  lk.live.minEmpty = bluetti::u16(a, 100, 105);
  // The AC2A gives R104/R105 in 0.1 h, not minutes (masapp: 20 here while the
  // unit's own screen showed 2:00).
  if (strncmp(lk.live.model, "AC2A", 4) == 0) {
    if (lk.live.minFull > 0 && lk.live.minFull < 65535) lk.live.minFull = lk.live.minFull * 6 > 65534 ? 65534 : lk.live.minFull * 6;
    if (lk.live.minEmpty > 0 && lk.live.minEmpty < 65535) lk.live.minEmpty = lk.live.minEmpty * 6 > 65534 ? 65534 : lk.live.minEmpty * 6;
  }
  if (okB) {
    lk.live.dcOut = bluetti::u16(b, 140, 140);
    lk.live.acOut = bluetti::u16(b, 140, 142);
    lk.live.dcIn = bluetti::u16(b, 140, 144);
    lk.live.acIn = bluetti::u16(b, 140, 146);
  }
  if (okC) {
    int lm = (int)bluetti::u16(e, REG_LED, REG_LED);
    lk.live.ledMode = (lm >= 0 && lm <= 3) ? lm : 0;
    lk.live.ledOn = lk.live.ledMode != 0;
    lk.live.acOn = bluetti::u16(e, REG_LED, REG_AC) != 0;
    lk.live.dcOn = bluetti::u16(e, REG_LED, REG_DC) != 0;
  }
  if (okCf) {
    int mo = bluetti::u16(cf, 2014, 2020), lo = bluetti::u16(cf, 2014, 2022), hi = bluetti::u16(cf, 2014, 2023);
    lk.live.chargeMode = mo;
    lk.live.powerLift = bluetti::u16(cf, 2014, 2021) ? 1 : 0;
    if (lo <= 100) lk.live.socMin = lo;
    if (hi >= 1 && hi <= 100) lk.live.socMax = hi;
    lk.live.ecoDcOn = bluetti::u16(cf, 2014, 2014) ? 1 : 0;
    int dh = bluetti::u16(cf, 2014, 2015);
    lk.live.ecoDcHrs = (dh >= 1 && dh <= 4) ? dh : lk.live.ecoDcHrs;
    lk.live.ecoDcW = bluetti::u16(cf, 2014, 2016);
    lk.live.ecoAcOn = bluetti::u16(cf, 2014, 2017) ? 1 : 0;
    int ah = bluetti::u16(cf, 2014, 2018);
    lk.live.ecoAcHrs = (ah >= 1 && ah <= 4) ? ah : lk.live.ecoAcHrs;
    lk.live.ecoAcW = bluetti::u16(cf, 2014, 2019);
    Bytes dt;
    if (read_regs(lk, 2067, 1, dt)) {  // screen timeout (R2067)
      int v = bluetti::u16(dt, 2067, 2067);
      if (v >= 2 && v <= 5) lk.live.dispTimeout = v;
    }
    lk.live.cfgValid = 1;
  }
  if (okD) {
    int traw = bluetti::u16(d, 6005, 6007);
    if (traw < 1 || traw > 120) {  // AORA30mini (and others) report temp at 6305, not 6007
      Bytes t;
      if (read_regs(lk, 6300, 6, t)) traw = bluetti::u16(t, 6300, 6305);
    }
    // Units with a per-cell array (e.g. AC50B, 7S) put the pack-temp probe right
    // after the last cell in the R6300 block (AC50B: cells R6302-6308, temp
    // R6309). Prefer it before R6115: on these units R6115 is a non-temp value
    // that still lands in 1..120 (AC50B R6115=116 -> a false 75 C after -41).
    if ((traw < 1 || traw > 120) && okH) {
      int k = 0;
      while (k < 16) { int mv = bluetti::u16(hc, 6300, (uint16_t)(6302 + k)); if (mv < 2000 || mv > 4500) break; k++; }
      if (k >= 3 && k < 16) { int tc = bluetti::u16(hc, 6300, (uint16_t)(6302 + k)); if (tc >= 1 && tc <= 120) traw = tc; }
    }
    if (traw < 1 || traw > 120) {  // AC60/AC60P: pack temp at 6115; AORA10: 6115 is 0, temp at 6120
      Bytes t;
      if (read_regs(lk, 6115, 6, t)) {
        traw = bluetti::u16(t, 6115, 6115);
        if (traw < 1 || traw > 120) traw = bluetti::u16(t, 6115, 6120);
      }
    }
    lk.live.tempC = (traw >= 1 && traw <= 120) ? traw - 41 : -100;
  }
  if (okG) {
    int lo = bluetti::u16(g, 6115, 6116), hi = bluetti::u16(g, 6115, 6117);
    bool ok = lo >= 2000 && lo <= 4500 && hi >= lo && hi <= 4500;
    lk.live.cellCount = 0;  // only the extremes are known on this model
    lk.live.cellMinMv = ok ? lo : 0;
    lk.live.cellMaxMv = ok ? hi : 0;
    lk.live.cellMinNo = lk.live.cellMaxNo = 0;
    int avg = (lo + hi) / 2;
    lk.live.cellSeries = (ok && lk.live.packV > 0) ? (lk.live.packV * 10 + avg / 2) / avg : 0;
  }
  if (okH) {
    int n = 0;
    long sum = 0;
    for (int i = 0; i < 16; i++) {
      int mv = bluetti::u16(hc, 6300, (uint16_t)(6302 + i));
      if (mv < 2000 || mv > 4500) break;
      lk.live.cellMv[n++] = mv;
      sum += mv;
    }
    // Cross-check the sum against the pack voltage, but R100's scale varies:
    // multi-cell packs report 0.01 V (AORA10 663 = 6.63 V), while a 1S pack
    // reports 0.001 V (AORA100mini 3304 = 3.304 V). Accept either reading.
    long pcv = (long)lk.live.packV * 10;  // mV if R100 is in 0.01 V
    long pmv = (long)lk.live.packV;       // mV if R100 is in 0.001 V (1S)
    long lo = sum * 8 / 10, hi = sum * 12 / 10;  // within 20 %
    bool ok = n >= 1 && (lk.live.packV <= 0 || (pcv >= lo && pcv <= hi) || (pmv >= lo && pmv <= hi));
    if (ok) {
      lk.live.cellCount = n;
      lk.live.cellSeries = n;
      lk.live.cellMaxNo = lk.live.cellMinNo = 0;
      for (int i = 0; i < n; i++) {
        if (!lk.live.cellMaxNo || lk.live.cellMv[i] > lk.live.cellMaxMv) { lk.live.cellMaxMv = lk.live.cellMv[i]; lk.live.cellMaxNo = i + 1; }
        if (!lk.live.cellMinNo || lk.live.cellMv[i] < lk.live.cellMinMv) { lk.live.cellMinMv = lk.live.cellMv[i]; lk.live.cellMinNo = i + 1; }
      }
    } else if (!okG) {
      lk.live.cellCount = 0;
      lk.live.cellMaxMv = lk.live.cellMinMv = 0;
      lk.live.cellMaxNo = lk.live.cellMinNo = 0;
    }
  }
  int soc = lk.live.soc, ai = lk.live.acIn, ao = lk.live.acOut, di = lk.live.dcIn;
  int pv = lk.live.packV, pi = lk.live.packI;
  xSemaphoreGive(lk.live_lock);
  lk.dirty = true;
  ESP_LOGI(T, "[conn %u] poll ok: SOC=%d%% AC in/out=%d/%d", lk.conn, soc, ai, ao);

  // networked battery nodes (Apex-style home storage): read one node's own
  // 6100-block telemetry over its slave address each poll (round-robin).
  poll_packs(lk, (int)(&lk - L));

  // temperature sampling log for AC60-family units
  if (s_tlog_f && s_tlog_slot == (int)(&lk - L) && okG) {
    Bytes t1, t2;
    bool ok1 = read_regs(lk, 6007, 1, t1), ok2 = read_regs(lk, 6305, 1, t2);
    char ts[24] = "";
    time_t now = time(nullptr);
    struct tm tmv;
    if (localtime_r(&now, &tmv) && tmv.tm_year + 1900 >= 2024) strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmv);
    fprintf(s_tlog_f, "%s,%lld,%d,%d,%d,%d,%.2f,%.1f,", ts, (long long)(esp_timer_get_time() / 1000000), soc, ao, ai,
            di, pv / 100.0, pi / 10.0);
    if (ok1) fprintf(s_tlog_f, "%u", (unsigned)bluetti::u16(t1, 6007, 6007));
    fprintf(s_tlog_f, ",%u,%u,%u,%u,%u,", (unsigned)bluetti::u16(g, 6115, 6115), (unsigned)bluetti::u16(g, 6115, 6116),
            (unsigned)bluetti::u16(g, 6115, 6117), (unsigned)bluetti::u16(g, 6115, 6120),
            (unsigned)bluetti::u16(g, 6115, 6121));
    if (ok2) fprintf(s_tlog_f, "%u", (unsigned)bluetti::u16(t2, 6305, 6305));
    fprintf(s_tlog_f, "\n");
    fflush(s_tlog_f);
    s_tlog_lines = s_tlog_lines + 1;
    if (ftell(s_tlog_f) > TLOG_MAX_BYTES) {
      fclose(s_tlog_f);
      s_tlog_f = nullptr;
      s_tlog_slot = -1;
    }
  }
}

// ---- register survey (read-only) ----
// Reads every holding register 0-7999 of one station with function 0x03 and
// saves the ones that answer to /sdcard/REGDUMPn.TXT (n = unit number), so the
// register map of an unknown model can be collected without a PC: the file is
// then downloaded from http://bluetti.local/sd or taken off the card.
// Same line format as the CoreS3 serial dump: "R<first register>: v v v ...".
static const uint16_t DUMP_END = 8000, DUMP_BLOCK = 20, DUMP_SUB = 5;
static volatile int s_dump_req = -1;     // slot waiting to be surveyed, -1 = none
static volatile bool s_dump_wide = false;  // next V1 survey uses the wide range
static volatile bool s_dump_stop = false;
static volatile int s_dump_pct = 0;

static bool link_live(const Link &lk) {
  return lk.in_use && lk.handshake_done && lk.conn != BLE_HS_CONN_HANDLE_NONE;
}
static void dump_line(FILE *f, uint16_t addr, const Bytes &p) {
  fprintf(f, "R%u:", (unsigned)addr);
  for (size_t i = 0; i + 1 < p.size(); i += 2) {
    unsigned r = addr + i / 2, v = (unsigned)((p[i] << 8) | p[i + 1]);
    if (r >= 7 && r <= 9 && v) fprintf(f, " ***");  // Bluetooth password: never write it to a file
    else fprintf(f, " %u", v);
  }
  fprintf(f, "\n");
}
static void do_dump(int idx) {
  Link &lk = L[idx];
  char fn[40];
  snprintf(fn, sizeof(fn), SD_LOGS "/REGDUMP%d.TXT", idx + 1);
  FILE *f = fopen(fn, "w");
  if (!f) {
    ESP_LOGW(T, "[dump] cannot create %s (no SD card?)", fn);
    s_dump_state = 3;
    return;
  }
  char model[24];
  xSemaphoreTake(lk.live_lock, portMAX_DELAY);
  snprintf(model, sizeof(model), "%s", lk.live.model);
  xSemaphoreGive(lk.live_lock);
  fprintf(f, "==== DUMP No.%d %s ====\n", idx + 1, model);
  fprintf(f, "format: R<first register>: values (decimal) ...\n");
  // Old (V1) layout units keep their data in two small areas, so survey only
  // those (about 1/20 of the full range); everything else gets the full sweep.
  struct Range { uint32_t from, to; };
  static const Range FULL[] = {{0, DUMP_END}};
  static const Range V1R[] = {{0, 300}, {3000, 3100}};
  static const Range V1W[] = {{0, 3300}};  // wide V1 survey: also the R300-3000 gap (extra battery packs)
  static const Range CG[] = {{15500, 15700}};  // Charger 2 keeps everything here
  const Range *rg;
  int nrg;
  if (lk.charger) { rg = CG; nrg = 1; }
  else if (!lk.layout_v1) { rg = FULL; nrg = 1; }
  else if (s_dump_wide) { rg = V1W; nrg = (int)(sizeof(V1W) / sizeof(V1W[0])); }
  else { rg = V1R; nrg = (int)(sizeof(V1R) / sizeof(V1R[0])); }
  uint32_t total = 0;
  for (int r = 0; r < nrg; r++) total += rg[r].to - rg[r].from;
  fprintf(f, "ranges:");
  for (int r = 0; r < nrg; r++) fprintf(f, " R%u-R%u", (unsigned)rg[r].from, (unsigned)(rg[r].to - 1));
  fprintf(f, "%s\n", lk.layout_v1 ? (s_dump_wide ? " (old V1 layout, WIDE survey)" : " (old V1 layout, short survey)") : "");
  ESP_LOGI(T, "[dump] No.%d %s -> %s", idx + 1, model, fn);

  // Old V1-layout units answer some blocks slowly; with 800 ms a late reply
  // was taken as the NEXT block's answer (AC200L charging dump: R120.. shifted
  // by 20). Their short survey is only 16 blocks, so wait the full 3 s there.
  s_resp_ms = lk.layout_v1 ? 3000 : 800;
  int okBlocks = 0;
  bool stopped = false;
  TickType_t t0 = xTaskGetTickCount();
  uint32_t done = 0;
  for (int r = 0; r < nrg && !stopped; r++)
  for (uint32_t a = rg[r].from; a < rg[r].to; a += DUMP_BLOCK, done += DUMP_BLOCK) {
    s_dump_pct = (int)(done * 100 / total);
    if (s_dump_stop || !link_live(lk)) { stopped = true; break; }
    Bytes p;
    TickType_t t = xTaskGetTickCount();
    if (read_regs(lk, (uint16_t)a, DUMP_BLOCK, p)) {
      dump_line(f, (uint16_t)a, p);
      okBlocks++;
    } else if (xTaskGetTickCount() - t > pdMS_TO_TICKS(500)) {
      vTaskDelay(pdMS_TO_TICKS(150));  // no answer at all: skip the block, let a late reply drain
    } else {
      // a quick refusal (exception) may mean only part of the block is valid
      for (uint32_t b = a; b < a + DUMP_BLOCK; b += DUMP_SUB) {
        Bytes q;
        if (read_regs(lk, (uint16_t)b, DUMP_SUB, q)) dump_line(f, (uint16_t)b, q);
      }
    }
    if ((a / DUMP_BLOCK) % 10 == 9) fflush(f);
  }
  s_resp_ms = 3000;
  unsigned secs = (unsigned)((xTaskGetTickCount() - t0) / configTICK_RATE_HZ);
  fprintf(f, "==== DUMP END No.%d: %d blocks, %u s%s ====\n", idx + 1, okBlocks, secs,
          stopped ? " (stopped before the end)" : "");
  fclose(f);
  ESP_LOGI(T, "[dump] end: %d blocks, %u s%s", okBlocks, secs, stopped ? " (stopped)" : "");
  s_dump_pct = stopped ? s_dump_pct : 100;
  s_dump_state = stopped ? 4 : 2;
}

static bool dump_start_impl(int idx, bool wide) {
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS || s_dump_state == 1) return false;
  if (!link_live(L[idx]) || s_lock[idx]) return false;
  s_dump_wide = wide;
  s_dump_stop = false;
  s_dump_pct = 0;
  s_dump_state = 1;
  s_dump_req = idx;
  wake_polls();
  return true;
}
bool bluetti_ble_dump_start(int idx) { return dump_start_impl(idx, false); }
bool bluetti_ble_dump_start_wide(int idx) { return dump_start_impl(idx, true); }
void bluetti_ble_dump_stop(void) { s_dump_stop = true; }
int bluetti_ble_dump_state(int *pct) {
  if (pct) *pct = s_dump_pct;
  return s_dump_state;
}

// Appends the frame-logger queue to /sdcard/FLOGn.TXT. Runs in the poll task
// (SD I/O must stay off the NimBLE host task). Uses open-append-close per batch
// (like heaplog): a file left open never updates its FAT size, so pulling the
// card without STOP showed 0 bytes. FC10 frames get reg/qty decoded so
// "reg=21000" jumps out. A "# ... seen=.. logged=.." heartbeat every 2s proves
// BLE frames are arriving even when none match (so 0 logged = device sent none,
// not a dead logger).
static bool s_flog_fresh = false;        // next open truncates + writes the header
static int64_t s_flog_hb_us = 0;         // last heartbeat time
static void flog_service(void) {
  if (s_flog_slot < 0) return;           // off; nothing is held open
  int slot = s_flog_slot;
  bool hdr = s_flog_fresh;
  bool hb = (esp_timer_get_time() - s_flog_hb_us) > 2000000;  // heartbeat every 2 s
  bool have = s_flog_q && uxQueueMessagesWaiting(s_flog_q) > 0;
  if (!hdr && !hb && !have) return;      // nothing to do this poll: don't touch the SD
  char fn[40];
  snprintf(fn, sizeof(fn), SD_LOGS "/FLOG%d.TXT", slot + 1);  // 8.3 name (FATFS LFN off)
  FILE *f = fopen(fn, hdr ? "w" : "a");
  if (!f) { s_flog_state = 2; s_flog_slot = -1; return; }
  if (hdr) {
    fprintf(f, "==== FRAMELOG No.%d (unsolicited frames: FC10 reports etc.) ====\n", slot + 1);
    fprintf(f, "format: <ms> len=<n> fn=0x<hex> [reg=<n> qty=<n>] : <hex>   ('#'=heartbeat)\n");
    s_flog_fresh = false;
  }
  Frame fr;
  while (s_flog_q && xQueueReceive(s_flog_q, &fr, 0) == pdTRUE) {
    if (s_flog_n >= FLOG_MAX) continue;  // keep draining, stop writing past the cap
    unsigned ms = (unsigned)(esp_timer_get_time() / 1000);
    uint8_t fn2 = fr.len > 1 ? fr.data[1] : 0;
    fprintf(f, "%u len=%u fn=0x%02X", ms, (unsigned)fr.len, fn2);
    if ((fn2 & 0x7f) == 0x10 && fr.len >= 6)
      fprintf(f, " reg=%d qty=%d", (fr.data[2] << 8) | fr.data[3], (fr.data[4] << 8) | fr.data[5]);
    fprintf(f, " :");
    for (uint16_t i = 0; i < fr.len; i++) fprintf(f, " %02X", fr.data[i]);
    fprintf(f, "\n");
    s_flog_n++;
  }
  if (hb || hdr) {
    fprintf(f, "# t=%us seen=%u logged=%d\n",
            (unsigned)(esp_timer_get_time() / 1000000), s_flog_seen, s_flog_n);
    s_flog_hb_us = esp_timer_get_time();
  }
  fclose(f);                             // close every batch -> FAT size stays current
}

bool bluetti_ble_framelog_start(int idx) {
  if (idx < 0 || idx >= BLUETTI_MAX_UNITS || !s_flog_q || s_lock[idx]) return false;
  Frame junk;
  while (xQueueReceive(s_flog_q, &junk, 0) == pdTRUE) {}  // clear stale frames
  s_flog_n = 0;
  s_flog_seen = 0;
  s_flog_fresh = true;   // first flog_service truncates the file and writes the header
  s_flog_hb_us = 0;      // force an immediate first heartbeat
  s_req21000[idx] = 4;  // request the 21000 sub-device list on the next few polls
  s_flog_state = 1;
  s_flog_slot = idx;
  wake_polls();
  return true;
}
void bluetti_ble_framelog_stop(void) { s_flog_slot = -1; if (s_flog_state == 1) s_flog_state = 0; }  // each batch already closed the file
int bluetti_ble_framelog_state(int *count) {
  if (count) *count = s_flog_n;
  return s_flog_slot >= 0 ? 1 : s_flog_state;
}

// A crypto challenge never arrived: the unit may be an older V1 (plaintext
// Modbus) model such as AC60/AC70/EB3A. Switch to plaintext and probe once; a
// structurally valid reply (register data or a Modbus exception) proves the
// channel is unencrypted, after which polling runs without crypto.
static bool try_plain_v1(Link &lk) {
  lk.plain_tried = true;
  lk.encrypted = false;
  lk.rawlen = 0;
  conn_log("no crypto challenge in 3s — trying V1 plaintext Modbus read");
  Bytes frame;
  if (transact(lk, bluetti::buildRead(lk.layout_v1 ? 10 : 100, 1), frame)) {
    lk.handshake_done = true;
    s_cfail[(int)(&lk - L)] = 0;
    set_live(lk, true, false);
    conn_log("V1 plaintext reply (%u bytes) — unencrypted session open, polling", (unsigned)frame.size());
    return true;
  }
  lk.encrypted = true;  // no answer: revert so a late V2 challenge can still land
  xSemaphoreTake(lk.crypto_lock, portMAX_DELAY);
  lk.rawlen = 0;
  xSemaphoreGive(lk.crypto_lock);
  conn_log("no V1 plaintext reply — reverting to V2 handshake wait");
  return false;
}

// Every BLUETTI drops the link after ~5s without a Modbus exchange (the device
// firmware sets a 5s supervision timeout and an 11s no-Modbus timeout). Full-
// polling every connected unit in one pass and then sleeping 2s pushed that
// cycle toward 5s with 3+ units, and loaded the C6 radio, so the first units in
// the pass dropped. Instead: full-poll ONE unit per short tick (the most
// overdue, rotating), and send a light one-register "keepalive" to every other
// connected unit that has had no contact for KEEP_US. A keepalive is far cheaper
// than a full poll, so all units stay well inside the 5s window at low radio
// load. Units with a queued command, or still waiting on their password, are
// polled first so control and unlocking stay prompt.
// One of these runs per radio (arg 0 = the Tab5's own C6, 1 = the CoreS3 sub unit),
// so slow units on one radio (old AC200-type models) do not hold up the other.
DRAM_ATTR static portMUX_TYPE s_dump_mux = portMUX_INITIALIZER_UNLOCKED;
// How often a unit that is not shown gets read (the round time), averaged, to
// EVENTS: one line a minute after the number of connected units changed.
extern "C" void ui_event(int unit, const char *what, const char *src);
static void cycle_note(int sd, int64_t us) {
  static int64_t avg[2] = {0, 0}, changedAt = 0;
  static int lastN = -1;
  static bool told = true;
  if (us > 60000000LL) return;
  avg[sd] = avg[sd] ? (avg[sd] * 7 + us) / 8 : us;
  int n = 0;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++)
    if (L[i].in_use && L[i].handshake_done && L[i].conn != BLE_HS_CONN_HANDLE_NONE && !L[i].relay) n++;
  int64_t now = esp_timer_get_time();
  if (n != lastN) { lastN = n; changedAt = now; told = false; }
  if (!told && sd == 0 && now - changedAt > 60000000LL && n >= 2) {
    told = true;
    char m[96];
    snprintf(m, sizeof(m), "poll: %d units on the Tab5, each read every %d.%d s", n, (int)(avg[0] / 1000000), (int)(avg[0] / 100000 % 10));
    ui_event(-1, m, "");
  }
}
static volatile bool s_wifiFree = false;
static void scan_hold_end(void) {  // the page went away in the middle of the test
  const int64_t t = esp_timer_get_time();
  if ((s_scanHold && t >= s_scanHold) || (s_scanForce && t >= s_scanForce)) bluetti_ble_scan_hold(0);
}
// Every ~2 s: is the scan needed? A unit that drops off the dongle for a moment
// (it is taken back in seconds) does not bring it back: 30 s of grace.
static void scan_off_check(bool good) {
  static int64_t freeAt = 0, usedAt = 0;
  const int64_t t = esp_timer_get_time();
  if (s_wifiFree) freeAt = t;
  if (bluetti_share_clients() > 0) usedAt = t;  // an iPad goes and comes back within 2 s now and then
  const bool off = good && freeAt && t - freeAt < 30000000LL && usedAt && t - usedAt < 30000000LL && bluetti_share_running() && !s_scanFullUi && !bluetti_dpc_count() &&
                   !bluetti_tether_links() && !bluetti_obd_wanted() && !bluetti_obd_links() && bluetti_remote_pair_left() <= 0;
  if (off == s_scanOff) return;
  s_scanOff = off;
  ui_event(-1, off ? "bluetooth: the Tab5 stops listening, the dongle does it (sharing the net)" : "bluetooth: the Tab5 listens again", "");
  if (!s_ble_started || t < s_scanForce) return;
  if (off && s_scanning) {
    ble_gap_disc_cancel();
    s_scanning = false;
  } else if (!off) maybe_scan();
}
// The pocket remote heard by the dongle: handed to the Bluetooth host's own task,
// where the Tab5's adverts are looked at too (it writes to the flash). One place is
// enough, the stick repeats each press about 100 times.
static struct { uint8_t mac[6], type, n, d[31]; int8_t rssi; bool full; } s_rmt;
DRAM_ATTR static portMUX_TYPE s_rmt_mux = portMUX_INITIALIZER_UNLOCKED;
static struct ble_npl_event s_rmt_ev;
static void rmt_take(struct ble_npl_event *) {
  uint8_t d[31];
  struct ble_gap_disc_desc q;
  memset(&q, 0, sizeof(q));
  taskENTER_CRITICAL(&s_rmt_mux);
  const bool full = s_rmt.full;
  memcpy(d, s_rmt.d, sizeof(d));
  memcpy(q.addr.val, s_rmt.mac, 6);
  q.addr.type = s_rmt.type;
  q.length_data = s_rmt.n;
  q.rssi = s_rmt.rssi;
  s_rmt.full = false;
  taskEXIT_CRITICAL(&s_rmt_mux);
  q.data = d;
  if (full) bluetti_remote_on_adv(&q);
}
void bluetti_ble_remote_heard(const uint8_t *mac, uint8_t type, int rssi, const uint8_t *d, int n) {
  if (!s_ble_started || n <= 0 || n > 31) return;
  bool ours = false;
  for (int i = 0; i + 6 < n && d[i] && !ours; i += 1 + d[i]) ours = d[i + 1] == 0xFF && !memcmp(d + i + 2, "\xFF\xFF" "DPR", 5);
  if (!ours) return;
  taskENTER_CRITICAL(&s_rmt_mux);
  const bool was = s_rmt.full;
  if (!was) {
    memcpy(s_rmt.mac, mac, 6);
    s_rmt.type = type;
    s_rmt.rssi = (int8_t)rssi;
    s_rmt.n = (uint8_t)n;
    memcpy(s_rmt.d, d, n);
    s_rmt.full = true;
  }
  taskEXIT_CRITICAL(&s_rmt_mux);
  if (was) return;
  static bool init = false;
  if (!init) { ble_npl_event_init(&s_rmt_ev, rmt_take, nullptr); init = true; }
  ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &s_rmt_ev);
}
// Every ~2 s: a working dongle comes first for the AUTO units. One that is linked
// to the Tab5 itself is let go, one at a time, so that the dongle can take it; not
// taken within 10 s, the Tab5 takes it back, and it is left there for half an hour.
// The Tab5's own radio has no Bluetooth link to serve: every unit is linked over
// the dongle, no CoreS3, OBD adapter or phone. Then it is all for the Wi-Fi (the
// scan stops too while others use the net through us: scan_off_check()).
bool bluetti_ble_wifi_free(void) { return s_wifiFree; }
static void wifi_free_check(void) {
  bool f = s_dgGood && !bluetti_dpc_count() && !bluetti_peer_sticks() && !bluetti_obd_links() && !bluetti_tether_links();
  int n = 0;
  for (int i = 0; i < BLUETTI_MAX_UNITS && f; i++) {
    if (L[i].in_use && !L[i].relay) f = false;
    if (!slots[i].valid) continue;
    n++;
    // not linked: switched off or away. The dongle looks for it, unless it is set to the
    // Tab5's own link. (One unit that was off kept the Tab5's scan on all evening and
    // halved the shared net; nonchan 2026-12-24.)
    if (!L[i].in_use && (must_tab5(i) || !(s_route[i] == BT_ROUTE_CORES3 || (s_route[i] == BT_ROUTE_AUTO && prefer_relay())))) f = false;
  }
  f = f && n > 0;
  if (f != s_wifiFree) {
    s_wifiFree = f;
    conn_log("the Tab5's radio: %s", f ? "all for the Wi-Fi" : "shared by Wi-Fi and Bluetooth");
  }
}
static void dongle_prefer(void) {
  static int64_t at = 0, goodSince = 0, lastMove = 0, moved[BLUETTI_MAX_UNITS] = {0};
  const int64_t now = esp_timer_get_time();
  if (now - at < 2000000LL) return;
  at = now;
  dongle_info_t d;
  bluetti_dongle_info(&d);
  const bool good = bluetti_relay_up() && bluetti_relay_is_dongle() && d.leUp && !d.leErr && !d.leDeaf && d.leAdv > 0;
  if (good != s_dgGood) {
    s_dgGood = good;
    goodSince = now;
    if (!s_prefSet) conn_log("AUTO units: %s first", good ? "the dongle" : "the Tab5");
  }
  wifi_free_check();
  scan_off_check(good);
  if (!good || !prefer_relay() || now - goodSince < 5000000LL || now - lastMove < 15000000LL || s_connecting || s_quiet || s_shutdown) return;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    if (!slots[i].valid || s_route[i] != BT_ROUTE_AUTO || must_tab5(i) || !L[i].in_use || L[i].relay || L[i].conn == BLE_HS_CONN_HANDLE_NONE || !L[i].handshake_done) continue;
    if (moved[i] && now - moved[i] < 1800000000LL) continue;
    if (!route_room(i, true)) return;
    moved[i] = lastMove = now;
    conn_log("unit %d: from the Tab5 to the dongle", i + 1);
    bluetti_ble_disconnect(i);
    return;
  }
}
// Every ~2 s: should the scan listen hard (something to find) or lightly?
static void scan_tune(void) {
  static int64_t at = 0, missSince[BLUETTI_MAX_UNITS] = {0}, childMiss = 0;
  int64_t now = esp_timer_get_time();
  if (now - at < 2000000LL) return;
  at = now;
  // a unit gone for 5 min: probably switched off, stop listening hard. While other
  // devices use the net through us 30 s: a hard scan takes a third of the C6's air.
  const int64_t GIVE_UP = bluetti_share_clients() > 0 ? 30000000LL : 300000000LL;
  bool full = s_scanFullUi;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    if (!bluetti_ble_slot_valid(i) || (L[i].in_use && L[i].relay)) { missSince[i] = 0; continue; }  // the CoreS3 finds its own
    bluetti_live_t lv;
    bluetti_ble_get_live(i, &lv);
    if (lv.connected) { missSince[i] = 0; continue; }
    if (s_dgGood && !must_tab5(i) && (s_route[i] == BT_ROUTE_CORES3 || (s_route[i] == BT_ROUTE_AUTO && prefer_relay()))) { missSince[i] = 0; continue; }  // the dongle looks for it
    if (!missSince[i]) missSince[i] = now;
    if (now - missSince[i] < GIVE_UP) full = true;
  }
  if (bluetti_dpc_unlinked() > 0) {
    if (!childMiss) childMiss = now;
    if (now - childMiss < GIVE_UP) full = true;
  } else {
    childMiss = 0;
  }
  s_scanWantLight = !full;
  if (s_scanning && s_scanLight != s_scanWantLight && !s_connecting && !s_quiet) {
    ble_gap_disc_cancel();
    s_scanning = false;
    start_scan();
    ESP_LOGI(T, "scan: %s", s_scanLight ? "light" : "full");
  }
}
static void poll_task(void *arg) {
  const int sd = (int)(intptr_t)arg;
  ESP_LOGI(T, "poll task %d started", sd);
  TickType_t pack_at[BLUETTI_MAX_UNITS] = {0};
  static int64_t last_full[BLUETTI_MAX_UNITS] = {0};  // last full poll per unit
  static int64_t last_any[BLUETTI_MAX_UNITS] = {0};   // last contact (full or keepalive)
  const int64_t FULL_MIN_US = 1500000;  // do not full-poll one unit more often than ~1.5s
  const int64_t KEEP_US = 2500000;      // keepalive after 2.5s of no contact (well under 5s)
  const int64_t URGENT = 100000000;     // boost so command/locked units are chosen first
  const int64_t FOCUS_BOOST = 3000000;  // the displayed unit wins until a background unit is ~3s overdue
  for (;;) {
    int dq = -1;
    taskENTER_CRITICAL(&s_dump_mux);  // a survey runs on the radio that carries the unit
    if (s_dump_req >= 0 && ((L[s_dump_req].in_use && L[s_dump_req].relay) ? 1 : 0) == sd) {
      dq = s_dump_req;
      s_dump_req = -1;
    }
    taskEXIT_CRITICAL(&s_dump_mux);
    if (dq >= 0) do_dump(dq);  // run it before the normal polling
    if (sd == 0) scan_hold_end();
    if (sd == 0) dongle_prefer();
    if (sd == 0) scan_tune();  // hard or light scan, as needed
    if (sd == 0) {  // SD-card logs: one task is enough
      tlog_service();
      flog_service();
      connect_watchdog();
      fade_service();
    }
    cmd_service(sd, nullptr);

    int64_t now = esp_timer_get_time();
    bool any = false;
    int full_i = -1;
    int64_t best = s_quiet ? 10000000 : FULL_MIN_US;  // a unit is full-polled only once this overdue (urgent ones override)
    for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
      Link &lk = L[i];
      if (!lk.in_use || lk.conn == BLE_HS_CONN_HANDLE_NONE || side_of(lk) != sd) continue;
      if (!lk.handshake_done) {
        // No V2 challenge after 3s? Try an unencrypted (V1) Modbus read once.
        if (lk.encrypted && !lk.plain_tried && lk.sub_us != 0 && now - lk.sub_us > 3000000)
          try_plain_v1(lk);
        continue;
      }
      any = true;
      int64_t age = now - last_full[i];
      // Read a unit right after a command, so the screen confirms it, and serve a
      // password request at once. A unit still waiting for its password is asked
      // again only when due: it must not keep the others from being read.
      // Otherwise the displayed unit is boosted so it refreshes near the station's
      // own ~1s cadence, while background units still get a turn every ~3s.
      if (s_recheck[i] || s_pw_slot == i || (s_lock[i] && age >= FULL_MIN_US)) age += URGENT;
      else if (i == s_focus) age += FOCUS_BOOST;
      if (age >= best) { best = age; full_i = i; }
    }
    if (full_i >= 0) {  // one full poll this tick
      if (s_recheck[full_i]) s_force_full[full_i] = true;
      s_recheck[full_i] = false;
      poll_one(L[full_i], pack_at[full_i]);
      int64_t t = esp_timer_get_time();
      if (last_full[full_i] && full_i != s_focus) cycle_note(sd, t - last_full[full_i]);
      last_full[full_i] = t;
      last_any[full_i] = t;
    }
    for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {  // keepalive the rest
      if (i == full_i) continue;
      Link &lk = L[i];
      if (!lk.in_use || lk.conn == BLE_HS_CONN_HANDLE_NONE || !lk.handshake_done || side_of(lk) != sd) continue;
      if (now - last_any[i] >= KEEP_US) {
        Bytes tmp;
        read_regs(lk, lk.layout_v1 ? 10 : 100, 1, tmp);  // one-register keepalive
        last_any[i] = esp_timer_get_time();
      }
    }
    // 100 ms between units (was 300): with 8 units the round took 5-6 s
    if (s_wake[sd]) xSemaphoreTake(s_wake[sd], pdMS_TO_TICKS(any ? 100 : 500));
    else vTaskDelay(pdMS_TO_TICKS(any ? 100 : 500));
  }
}

// Called every second or so by the task that reads the units
static void fade_service() {
  const int n = s_stickyNew;
  if (n >= 0) {
    s_stickyNew = -1;
    if (s_sticky[n] != 1) {
      s_sticky[n] = 1;
      sticky_io(n, true);
      ui_event(n, "takes no link although it is near: from now on its link is closed in order when the signal fades", "");
    }
  }
  static int64_t at = 0;
  static uint8_t weak[BLUETTI_MAX_UNITS];
  const int64_t now = esp_timer_get_time();
  if (now - at < 1000000) return;
  at = now;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    Link &lk = L[i];
    if (!lk.in_use || lk.relay || lk.conn == BLE_HS_CONN_HANDLE_NONE || !lk.handshake_done) { weak[i] = 0; if (!bluetti_ble_slot_valid(i)) s_sticky[i] = 0; else if (!s_sticky[i]) s_sticky[i] = sticky_io(i, false) ? 1 : -1; continue; }
    if (!s_sticky[i]) s_sticky[i] = sticky_io(i, false) ? 1 : -1;
    if (s_sticky[i] != 1) continue;
    int8_t r = 0;
    if (ble_gap_conn_rssi(lk.conn, &r) != 0 || r >= 0 || r > -86) { weak[i] = 0; continue; }
    if (++weak[i] < 3) continue;
    weak[i] = 0;
    s_left[i] = now;
    char m[80];
    snprintf(m, sizeof(m), "the signal fades (%d dBm): link closed in order", r);
    ui_event(i, m, "");
    link_terminate(lk);
  }
}
// ---- GAP events ----
static int conn_gap_event(struct ble_gap_event *event, void *arg) {
  Link *lk = (Link *)arg;
  switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
      s_connecting = false;
      if (event->connect.status == 0) {
        lk->conn = event->connect.conn_handle;
        s_adv[(int)(lk - L)] = AdvKind();
        set_live(*lk, false, true);
        ESP_LOGI(T, "[conn %u] connected — exchanging MTU", lk->conn);
        conn_log("connected — exchanging MTU");
        ble_gattc_exchange_mtu(lk->conn, on_mtu, lk);
      } else {
        ESP_LOGW(T, "connect failed status=%d", event->connect.status);
        conn_log("ERROR: GAP connect failed (status=%d)", event->connect.status);
        cfail_bump((int)(lk - L));
        {
          const int i = (int)(lk - L);
          AdvKind &a = s_adv[i];
          if (++a.failTold == 3 || a.failTold % 50 == 0) {
            char m[150];
            snprintf(m, sizeof(m), "%d connects failed (%d), heard at %d dBm, adverts %lu connectable / %lu not", a.failTold, event->connect.status, a.rssi,
                     (unsigned long)a.yes, (unsigned long)a.no);
            ui_event(i, m, "");
          }
          if (a.failTold == 8 && a.rssi > -70) s_stickyNew = i;
        }
        free_link(*lk);
      }
      maybe_scan();
      return 0;
    case BLE_GAP_EVENT_DISCONNECT: {
      Link *dl = link_for_conn(event->disconnect.conn.conn_handle);
      if (dl) {
        ESP_LOGW(T, "[conn %u] disconnected (reason=%d)", dl->conn, event->disconnect.reason);
        conn_log("DISCONNECTED (reason=0x%02x=%d)%s", event->disconnect.reason, event->disconnect.reason,
                 dl->handshake_done ? "" : " — before handshake completed");
        if (!dl->handshake_done && !dl->relay) cfail_bump((int)(dl - L));
        if (dl->handshake_done && !dl->session_has_data) {  // to EVENTS: a key that does not fit looks like this
          char m[96];
          snprintf(m, sizeof m, "link ended before the first answer (reason %d, key message repeated %d)", event->disconnect.reason,
                   dl->crypto ? dl->crypto->repeats() : 0);
          ui_event((int)(dl - L), m, "");
        }
        free_link(*dl);
      } else if (s_connecting && s_connect_slot >= 0 && lk == &L[s_connect_slot] && lk->conn == BLE_HS_CONN_HANDLE_NONE && !lk->relay) {
        // The link broke before the library reported it as made (weak signal): only this event comes.
        // Without this the radio waited for the 20 s watchdog each time and no unit was looked for.
        conn_log("the link broke while it was being made (reason=%d)", event->disconnect.reason);
        s_connecting = false;
        cfail_bump(s_connect_slot);
        free_link(*lk);
      }
      maybe_scan();
      return 0;
    }
    case BLE_GAP_EVENT_NOTIFY_RX: {
      Link *nl = link_for_conn(event->notify_rx.conn_handle);
      if (!nl) return 0;
      bool isFF01 = event->notify_rx.attr_handle == nl->notify_h;
      bool isFF03 = nl->notify3_h && event->notify_rx.attr_handle == nl->notify3_h;
      if (!isFF01 && !isFF03) return 0;
      uint8_t buf[300];
      uint16_t len = 0;
      if (ble_hs_mbuf_to_flat(event->notify_rx.om, buf, sizeof(buf), &len) != 0) return 0;
      if (isFF03) { handle_notify_ff03(*nl, buf, len); return 0; }  // self-report channel -> decrypt/capture, not the poll path
      handle_notify(*nl, buf, len);
      return 0;
    }
    default:
      return 0;
  }
}

// ---- other brands, recorded only (never connected): EcoFlow ----
// EcoFlow units advertise "EF-xx####" / "Ecoflow-dev" and manufacturer data
// with company id 0xB5B5 that holds the serial number; its first characters
// name the model. Kept: name, address, signal, the serial's first 4 characters
// (the model part only), last heard. For NEARBY.TXT, to learn what a DELTA 2
// Max etc. send.
struct OtherAdv {
  uint8_t mac[6];
  char name[24];
  char sn4[8];
  int8_t snLen;  // how many characters the serial has
  int8_t rssi;
  int64_t seen;
};
#define OTHER_MAX 12
static OtherAdv s_other[OTHER_MAX];
static int s_other_n = 0;
DRAM_ATTR static portMUX_TYPE s_other_mux = portMUX_INITIALIZER_UNLOCKED;
static void other_adv(const struct ble_gap_disc_desc *d) {
  struct ble_hs_adv_fields f;
  if (ble_hs_adv_parse_fields(&f, d->data, d->length_data) != 0) return;
  char n[24] = {0};
  if (f.name && f.name_len > 0) memcpy(n, f.name, f.name_len < 23 ? f.name_len : 23);
  bool ef = (f.mfg_data && f.mfg_data_len >= 2 && f.mfg_data[0] == 0xB5 && f.mfg_data[1] == 0xB5) ||
            strncmp(n, "EF-", 3) == 0 || strncasecmp(n, "ecoflow", 7) == 0;
  if (!ef) return;
  char sn4[8] = "";
  int snLen = 0;
  if (f.mfg_data && f.mfg_data_len > 2) {  // the first run of 8+ letters/digits is the serial
    int run = 0, start = 0;
    for (int i = 2; i <= f.mfg_data_len; i++) {
      uint8_t c = i < f.mfg_data_len ? f.mfg_data[i] : 0;
      if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z')) {
        if (run++ == 0) start = i;
      } else {
        if (run >= 8) {
          memcpy(sn4, &f.mfg_data[start], 4);
          sn4[4] = 0;
          snLen = run;
          break;
        }
        run = 0;
      }
    }
  }
  int64_t now = esp_timer_get_time();
  taskENTER_CRITICAL(&s_other_mux);
  int k = -1;
  for (int i = 0; i < s_other_n; i++)
    if (memcmp(s_other[i].mac, d->addr.val, 6) == 0) { k = i; break; }
  if (k < 0) {
    if (s_other_n < OTHER_MAX) k = s_other_n++;
    else {
      k = 0;
      for (int i = 1; i < OTHER_MAX; i++)
        if (s_other[i].seen < s_other[k].seen) k = i;
    }
    memset(&s_other[k], 0, sizeof(OtherAdv));
    memcpy(s_other[k].mac, d->addr.val, 6);
  }
  OtherAdv &o = s_other[k];
  if (n[0]) memcpy(o.name, n, sizeof(o.name));
  if (sn4[0]) { memcpy(o.sn4, sn4, sizeof(o.sn4)); o.snLen = (int8_t)snLen; }
  o.rssi = d->rssi;
  o.seen = now;
  taskEXIT_CRITICAL(&s_other_mux);
}
int bluetti_ble_other_count(void) { return s_other_n; }
bool bluetti_ble_other_get(int i, char *line, int n) {
  if (i < 0 || i >= s_other_n) return false;
  taskENTER_CRITICAL(&s_other_mux);
  OtherAdv o = s_other[i];
  taskEXIT_CRITICAL(&s_other_mux);
  const uint8_t *m = o.mac;
  snprintf(line, n, "  EcoFlow  %-18s %02X:%02X:%02X:%02X:%02X:%02X  %4d dBm  serial %s... (%d characters)  %ds ago\n",
           o.name[0] ? o.name : "?", m[5], m[4], m[3], m[2], m[1], m[0], o.rssi, o.sn4[0] ? o.sn4 : "?", o.snLen,
           (int)((esp_timer_get_time() - o.seen) / 1000000));
  return true;
}

static int scan_gap_event(struct ble_gap_event *event, void *arg) {
  // The host stopped the scan itself (it does so while it stores a paired
  // phone's keys): start it again, or no unit would ever be found again.
  if (event->type == BLE_GAP_EVENT_DISC_COMPLETE) {
    s_scanning = false;
    maybe_scan();
    return 0;
  }
  if (event->type != BLE_GAP_EVENT_DISC) return 0;
  if (bluetti_remote_on_adv(&event->disc)) return 0;  // the pocket remote (StickS3)
  if (bluetti_obd_on_adv(&event->disc)) return 0;  // an OBD-II adapter, not a BLUETTI
  if (bluetti_dpc_on_adv(&event->disc)) return 0;  // a standalone CoreS3 offering pairing
  // The kind is counted before the name is looked for: the AORA300 has its name in the scan answer
  // only, so its adverts proper never came further (masapp 2026-12-26: "0 connectable / 0 not").
  if (event->disc.event_type <= BLE_HCI_ADV_RPT_EVTYPE_NONCONN_IND) {
    xSemaphoreTake(s_reg_lock, portMAX_DELAY);
    const int k = slot_of(event->disc.addr.val);
    xSemaphoreGive(s_reg_lock);
    if (k >= 0) {
      AdvKind &a = s_adv[k];
      const int64_t now = esp_timer_get_time();
      if (event->disc.event_type <= BLE_HCI_ADV_RPT_EVTYPE_DIR_IND) { a.yes++; a.yesAt = now; a.firstNo = 0; }
      else { a.no++; a.noAt = now; if (!a.firstNo) a.firstNo = now; }
    }
  }
  char name[32] = {0};
  int inUse = -1;
  uint16_t devId = 0;
  if (!adv_bluetti_name(&event->disc, name, sizeof(name), &inUse, &devId)) {
    other_adv(&event->disc);  // EcoFlow etc.: only noted for NEARBY.TXT
    return 0;
  }

  const uint8_t *mac = event->disc.addr.val;
  xSemaphoreTake(s_reg_lock, portMAX_DELAY);
  nearby_update(mac, event->disc.addr.type, name, event->disc.rssi, inUse, devId, 0);
  int si = slot_of(mac);
  xSemaphoreGive(s_reg_lock);
  int64_t now = esp_timer_get_time();
  if (si >= 0) {
    s_heard[si][0] = now;
    AdvKind &a = s_adv[si];
    const uint8_t k = event->disc.event_type;
    a.rssi = event->disc.rssi;
    if (!L[si].in_use && a.firstNo && adv_shut(si, now) && now - a.firstNo > 20000000) {
      if (!a.told || now - a.told > 600000000) {
        a.told = now;
        char m[150];
        snprintf(m, sizeof(m), "is heard (%d dBm) but offers no connection (kind %d): another device has its link, or it thinks so", a.rssi, k);
        ui_event(si, m, "");
      }
      if (s_cfail[si] < 10) s_cfail[si] = 10;  // the screens say BUSY?
      if (now - a.tryAt < 60000000) return 0;  // no use: the others get the radio; still one try a minute
      a.tryAt = now;
    }
  }

  if (si >= 0 && s_left[si]) {  // let go because the signal was going: not again at the edge
    if (event->disc.rssi < -80 && now - s_left[si] < 600000000) return 0;
    s_left[si] = 0;
  }
  // At the edge of the range a link breaks while it is being made, and that too may leave such a unit shut.
  if (si >= 0 && s_sticky[si] == 1 && event->disc.rssi < -84) return 0;
  // only registered slots connect; skip if already connected/connecting
  if (si >= 0 && !L[si].in_use && !s_connecting && !s_shutdown && route_allows(si, false, now) &&
      route_claim(si, false))
    connect_slot(si, &event->disc.addr);
  return 0;
}

// ---- units behind the CoreS3 sub unit (called from the relay task) ----
static int s_rconn = -1;         // slot the CoreS3 is connecting right now
static int64_t s_rconn_at = 0;
static const char *via_name(void) { return bluetti_relay_is_dongle() ? "the dongle" : "CoreS3"; }
static void relay_frame(uint8_t type, uint8_t ch, const uint8_t *d, size_t len) {
  int64_t now = esp_timer_get_time();
  if (s_rconn >= 0 && now - s_rconn_at > 30000000) {  // no answer: give up on it
    int i = s_rconn;
    s_rconn = -1;
    int c = relay_ch(i);
    if (c >= 0) bluetti_relay_send(relay::H_DISCONNECT, (uint8_t)c, nullptr, 0);
    if (L[i].in_use && L[i].relay && L[i].conn == BLE_HS_CONN_HANDLE_NONE) free_link(L[i]);
  }
  if (type == relay::R_ADV) {
    if (len < 11) return;
    char name[32] = {0};
    size_t nl = len - 11 < sizeof(name) - 1 ? len - 11 : sizeof(name) - 1;
    memcpy(name, d + 11, nl);
    xSemaphoreTake(s_reg_lock, portMAX_DELAY);
    nearby_update(d, d[6], name, (int8_t)d[7], (int8_t)d[8], (uint16_t)(d[9] | (d[10] << 8)), 1);
    int si = slot_of(d);
    xSemaphoreGive(s_reg_lock);
    if (si < 0) return;
    s_heard[si][1] = now;
    if (L[si].in_use || s_rconn >= 0 || s_shutdown || !route_allows(si, true, now) || !route_claim(si, true)) return;
    ble_addr_t a;
    a.type = d[6];
    memcpy(a.val, d, 6);
    link_prepare(si, &a);
    conn_log("==== connect via %s: slot %d [%s]", via_name(), si, slots[si].name);
    int c = relay_ch_take(si);
    s_rconn = si;
    s_rconn_at = now;
    if (c < 0 || !bluetti_relay_send(relay::H_CONNECT, (uint8_t)c, d, 7)) {
      s_rconn = -1;
      free_link(L[si]);
    }
    return;
  }
  if (ch >= RELAY_CH) return;
  const int si = s_ch2slot[ch];  // the slot that holds this channel now
  if (si < 0) {
    if (type == relay::R_CONNECTED) bluetti_relay_send(relay::H_DISCONNECT, ch, nullptr, 0);  // nobody wants it
    return;
  }
  Link &lk = L[si];
  bool mine = lk.in_use && lk.relay;
  switch (type) {
    case relay::R_CONNECTED:
      if (s_rconn == si) s_rconn = -1;
      if (len < 8) return;
      if (!mine || lk.conn != BLE_HS_CONN_HANDLE_NONE || memcmp(lk.addr.val, d, 6) != 0) {  // forgotten meanwhile
        bluetti_relay_send(relay::H_DISCONNECT, ch, nullptr, 0);
        return;
      }
      conn_log("%s: connected, MTU=%u — waiting for crypto challenge", via_name(), (unsigned)(d[6] | (d[7] << 8)));
      lk.sub_us = now;
      lk.conn = RELAY_CONN + si;
      set_live(lk, false, true);
      break;
    case relay::R_CONNECT_FAIL:
    case relay::R_DISCONNECTED:
      if (s_rconn == si) s_rconn = -1;
      conn_log("%s: slot %d (ch %d) %s (reason=%d)", via_name(), si, ch, type == relay::R_DISCONNECTED ? "disconnected" : "connect failed",
               len ? d[0] : 0);
      if (mine) free_link(lk);
      break;
    case relay::R_NOTIFY1:
      if (mine && lk.conn != BLE_HS_CONN_HANDLE_NONE) handle_notify(lk, d, (uint16_t)len);
      break;
    case relay::R_NOTIFY3:
      if (mine && lk.conn != BLE_HS_CONN_HANDLE_NONE) handle_notify_ff03(lk, d, (uint16_t)len);
      break;
    default:
      break;
  }
}
static void relay_state(bool up) {
  s_rconn = -1;
  conn_log("%s %s", bluetti_relay_is_dongle() ? "USB Bluetooth dongle" : "sub unit", up ? "ready" : "gone");
  if (!up)
    for (int i = 0; i < BLUETTI_MAX_UNITS; i++)
      if (L[i].in_use && L[i].relay) free_link(L[i]);
}

bt_route_t bluetti_ble_slot_route(int slot) {
  return slot >= 0 && slot < BLUETTI_MAX_UNITS ? (bt_route_t)s_route[slot] : BT_ROUTE_AUTO;
}
void bluetti_ble_slot_set_route(int slot, bt_route_t r) {
  if (slot < 0 || slot >= BLUETTI_MAX_UNITS) return;
  char k[8];
  snprintf(k, sizeof(k), "r%d", slot);
  s_route[slot] = (uint8_t)r;
  save_route(k, r);
  if (L[slot].in_use && r != BT_ROUTE_AUTO && L[slot].relay != (r == BT_ROUTE_CORES3)) bluetti_ble_disconnect(slot);
}
bool bluetti_ble_prefer_relay(void) { return prefer_relay(); }
void bluetti_ble_set_prefer_relay(bool on) {
  s_prefUser = on;
  s_prefSet = true;
  save_route("pref", on ? 1 : 0);
}
int bluetti_ble_slot_via(int slot) {
  if (slot < 0 || slot >= BLUETTI_MAX_UNITS || !L[slot].in_use) return 0;
  return L[slot].relay ? 2 : 1;
}
int bluetti_ble_relay_links(void) {
  int n = 0;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) n += L[i].in_use && L[i].relay;
  return n;
}
int bluetti_ble_nearby_via(int i) {
  int v = 0;
  if (!s_reg_lock) return 0;
  int64_t now = esp_timer_get_time();
  xSemaphoreTake(s_reg_lock, portMAX_DELAY);
  if (i >= 0 && i < nearby_n)
    for (int k = 0; k < 2; k++)
      if (nearby[i].seenBy[k] && now - nearby[i].seenBy[k] < 15000000) v |= 1 << k;
  xSemaphoreGive(s_reg_lock);
  return v;
}

static void on_sync(void) {
  ble_hs_util_ensure_addr(0);
  ble_att_set_preferred_mtu(256);
  ESP_LOGI(T, "NimBLE synced with controller (C6 link OK)");
  bluetti_c6_probe();  // how many links the C6 firmware holds (3 factory, 8 our build)
  bluetti_tether_synced();
  if (!s_quiet) start_scan();  // an update start-up keeps the radio quiet
}
static void on_reset(int reason) {
  ESP_LOGW(T, "NimBLE reset, reason=%d", reason);
  // No answer from the controller (BLE_HS_ETIMEOUT_HCI): a C6 with esp-hosted
  // 2.5.2+ (our 2.13 build) starts with Bluetooth off. Ask it once to switch on;
  // NimBLE keeps retrying the sync every 2 s and gets through after that.
  // The factory C6 firmware answers at once, so it never comes here.
  // Asked again every 5th try (~10 s): right after a C6 firmware update the C6
  // may still be restarting when the first request goes out.
  static int misses = 0;
  if (reason == BLE_HS_ETIMEOUT_HCI && misses++ % 5 == 0) bluetti_c6_bt_on();
}

static void host_task(void *param) {
  ESP_LOGI(T, "NimBLE host task running");
  nimble_port_run();
  nimble_port_freertos_deinit();
}

// ---- registered-slot & nearby API ----
int bluetti_ble_nearby_count(void) {
  if (!s_reg_lock) return 0;
  xSemaphoreTake(s_reg_lock, portMAX_DELAY);
  int n = nearby_n;
  xSemaphoreGive(s_reg_lock);
  return n;
}
bool bluetti_ble_nearby_get(int i, char *mac, int macn, char *name, int namen, int *rssi, bool *registered,
                            int *inUse) {
  if (!s_reg_lock) return false;
  xSemaphoreTake(s_reg_lock, portMAX_DELAY);
  if (i < 0 || i >= nearby_n) { xSemaphoreGive(s_reg_lock); return false; }
  const Nearby &x = nearby[i];
  if (mac) snprintf(mac, macn, "%02X:%02X:%02X:%02X:%02X:%02X", x.mac[5], x.mac[4], x.mac[3], x.mac[2], x.mac[1], x.mac[0]);
  if (name) resolve_model(x.name, x.devId, name, namen);
  if (rssi) *rssi = x.rssi;
  if (registered) *registered = slot_of(x.mac) >= 0;
  if (inUse) {
    const int s = slot_of(x.mac);
    *inUse = x.inUse;
    if (s >= 0 && !L[s].in_use && adv_shut(s, esp_timer_get_time())) *inUse = 1;
  }
  xSemaphoreGive(s_reg_lock);
  return true;
}
int bluetti_ble_nearby_slot(int i) {  // which registered unit this is (-1: none)
  if (!s_reg_lock) return -1;
  xSemaphoreTake(s_reg_lock, portMAX_DELAY);
  int r = (i >= 0 && i < nearby_n) ? slot_of(nearby[i].mac) : -1;
  xSemaphoreGive(s_reg_lock);
  return r;
}
int bluetti_ble_nearby_age_s(int i) {  // seconds since its last advert (-1: unknown)
  if (!s_reg_lock) return -1;
  xSemaphoreTake(s_reg_lock, portMAX_DELAY);
  int r = -1;
  if (i >= 0 && i < nearby_n) {
    int64_t last = nearby[i].seen;
    for (int k = 0; k < 2; k++) if (nearby[i].seenBy[k] > last) last = nearby[i].seenBy[k];
    if (last) r = (int)((esp_timer_get_time() - last) / 1000000);
  }
  xSemaphoreGive(s_reg_lock);
  return r;
}
int bluetti_ble_register_nearby(int i) {
  if (!s_reg_lock) return -1;
  xSemaphoreTake(s_reg_lock, portMAX_DELAY);
  if (i < 0 || i >= nearby_n) { xSemaphoreGive(s_reg_lock); return -1; }
  int ex = slot_of(nearby[i].mac);
  if (ex >= 0) { xSemaphoreGive(s_reg_lock); return ex; }
  int s = -1;
  if (bluetti_ble_unit_count() < DIRECT_MAX + bluetti_relay_max_links())  // no sub unit: 3 units (8 with our C6 firmware)
    for (int k = 0; k < BLUETTI_MAX_UNITS; k++)
      if (!slots[k].valid) { s = k; break; }
  if (s < 0) { xSemaphoreGive(s_reg_lock); return -1; }
  lock_save(s, true);  // before the slot becomes valid: ask for the password, if it has one
  slots[s].valid = true;
  memcpy(slots[s].mac, nearby[i].mac, 6);
  slots[s].type = nearby[i].type;
  resolve_model(nearby[i].name, nearby[i].devId, slots[s].name, sizeof(slots[s].name));
  slots[s].capWh = 0;
  slots[s].expWh = 0;
  slots[s].sbAC = 10;
  slots[s].sbDC = 5;
  save_slots();
  xSemaphoreGive(s_reg_lock);
  ESP_LOGI(T, "registered slot %d (%s)", s, slots[s].name);
  maybe_scan();  // picks the device up and connects it
  return s;
}
void bluetti_ble_unregister(int slot) {
  if (!s_reg_lock || slot < 0 || slot >= BLUETTI_MAX_UNITS) return;
  xSemaphoreTake(s_reg_lock, portMAX_DELAY);
  slots[slot].valid = false;
  slots[slot].name[0] = 0;
  memset(slots[slot].mac, 0, 6);
  save_slots();
  lock_save(slot, false);
  xSemaphoreGive(s_reg_lock);
  bluetti_ble_slot_set_route(slot, BT_ROUTE_AUTO);
  if (L[slot].in_use && L[slot].conn != BLE_HS_CONN_HANDLE_NONE)
    link_terminate(L[slot]);
  else if (L[slot].in_use)
    free_link(L[slot]);
}
bool bluetti_ble_slot_valid(int slot) {
  return slot >= 0 && slot < BLUETTI_MAX_UNITS && slots[slot].valid;
}
// 21000 node-list capacity: -1 = unit didn't answer 21000 (use the usual method),
// >=0 = summed battery Wh (0 = answered but no expansion packs). count = packs.
int bluetti_ble_exp21000_wh(int slot) {
  return (slot >= 0 && slot < BLUETTI_MAX_UNITS) ? s_exp21000_wh[slot] : -1;
}
int bluetti_ble_exp21000_count(int slot) {
  return (slot >= 0 && slot < BLUETTI_MAX_UNITS) ? s_exp21000_n[slot] : 0;
}
int bluetti_ble_pack_count(int slot) {
  return (slot >= 0 && slot < BLUETTI_MAX_UNITS) ? s_packs_n[slot] : 0;
}
bool bluetti_ble_pack_info(int slot, int i, bluetti_pack_t *out) {
  if (!out || !s_packs || slot < 0 || slot >= BLUETTI_MAX_UNITS || i < 0 || i >= s_packs_n[slot] || i >= BLUETTI_MAX_PACKS)
    return false;
  *out = s_packs[slot][i];
  return true;
}
bool bluetti_ble_slot_name(int slot, char *name, int n) {
  if (slot < 0 || slot >= BLUETTI_MAX_UNITS || !slots[slot].valid) { if (n > 0) name[0] = 0; return false; }
  snprintf(name, n, "%s", slots[slot].name);
  return true;
}
int bluetti_ble_slot_cap_wh(int slot) {
  return (slot >= 0 && slot < BLUETTI_MAX_UNITS && slots[slot].valid) ? slots[slot].capWh : 0;
}
void bluetti_ble_slot_set_cap_wh(int slot, int wh) {
  if (slot < 0 || slot >= BLUETTI_MAX_UNITS || !slots[slot].valid) return;
  if (wh < 0) wh = 0;
  slots[slot].capWh = wh;
  save_slots();
}
int bluetti_ble_slot_exp_wh(int slot) {
  return (slot >= 0 && slot < BLUETTI_MAX_UNITS && slots[slot].valid) ? slots[slot].expWh : 0;
}
void bluetti_ble_slot_set_exp_wh(int slot, int wh) {
  if (slot < 0 || slot >= BLUETTI_MAX_UNITS || !slots[slot].valid) return;
  if (wh < 0) wh = 0;
  slots[slot].expWh = wh;
  save_slots();
}
int bluetti_ble_slot_sb_ac(int slot) {
  return (slot >= 0 && slot < BLUETTI_MAX_UNITS && slots[slot].valid) ? slots[slot].sbAC : 0;
}
int bluetti_ble_slot_sb_dc(int slot) {
  return (slot >= 0 && slot < BLUETTI_MAX_UNITS && slots[slot].valid) ? slots[slot].sbDC : 0;
}
void bluetti_ble_slot_set_standby(int slot, int ac, int dc) {
  if (slot < 0 || slot >= BLUETTI_MAX_UNITS || !slots[slot].valid) return;
  slots[slot].sbAC = ac < 0 ? 0 : ac;
  slots[slot].sbDC = dc < 0 ? 0 : dc;
  save_slots();
}

void bluetti_ble_start(void) {
  s_ble_started = true;
  if (!s_clog_mtx) s_clog_mtx = xSemaphoreCreateMutex();
  esp_log_level_set("NimBLE", ESP_LOG_WARN);
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    L[i].in_use = false;
    L[i].conn = BLE_HS_CONN_HANDLE_NONE;
    s_exp21000_wh[i] = -1;
    s_exp21000_n[i] = 0;
    L[i].crypto = new BluettiCrypto();
    L[i].crypto_lock = xSemaphoreCreateMutex();
    L[i].live_lock = xSemaphoreCreateMutex();
    // the P4's internal RAM is tight: reply queues live in PSRAM
    L[i].resp_q = xQueueCreateWithCaps(8, sizeof(Frame), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    // reply queue (8 x 302 bytes per unit) in PSRAM: fast internal RAM is short
    if (!L[i].resp_q) L[i].resp_q = xQueueCreateWithCaps(8, sizeof(Frame), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!L[i].resp_q) L[i].resp_q = xQueueCreate(8, sizeof(Frame));
    L[i].cmd_q = xQueueCreate(8, sizeof(Cmd));
    memset(&L[i].live, 0, sizeof(L[i].live));
    L[i].live.tempC = -100;
    L[i].dirty = false;
  }
  s_wake[0] = xSemaphoreCreateBinary();
  s_wake[1] = xSemaphoreCreateBinary();
  s_reg_lock = xSemaphoreCreateMutex();
  s_packs = (bluetti_pack_t(*)[BLUETTI_MAX_PACKS])heap_caps_calloc(BLUETTI_MAX_UNITS, sizeof(*s_packs), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!s_packs) s_packs = (bluetti_pack_t(*)[BLUETTI_MAX_PACKS])calloc(BLUETTI_MAX_UNITS, sizeof(*s_packs));
  nearby = (Nearby *)heap_caps_calloc(NEARBY_MAX, sizeof(Nearby), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!nearby) nearby = (Nearby *)calloc(NEARBY_MAX, sizeof(Nearby));
  s_flog_q = xQueueCreate(16, sizeof(Frame));
  load_slots();  // registered stations from flash
  load_locks();
  load_routes();
  s_boot_us = esp_timer_get_time();
  load_common();
  {
    int rc = 0;
    for (int i = 0; i < BLUETTI_MAX_UNITS; i++) rc += slots[i].valid ? 1 : 0;
    ESP_LOGI(T, "%d registered slot(s) loaded", rc);
  }

  bluetti_obd_start();  // OBD-II adapter (Prius page): its task and buffers, before the host runs
  bluetti_remote_start();  // pocket remote: the paired sticks (NVS)
  esp_err_t e = nimble_port_init();
  if (e != ESP_OK) {
    ESP_LOGE(T, "nimble_port_init failed (%d) — is Hosted BT enabled and the C6 link up?", (int)e);
    return;
  }
  ble_hs_cfg.sync_cb = on_sync;
  ble_hs_cfg.reset_cb = on_reset;
  bluetti_tether_setup();  // iPhone hotspot helper: only if it is switched on
  bluetti_peer_setup();    // the service another Tab5 asks
  nimble_port_freertos_init(host_task);
  // priority 1 == the LVGL/UI task: polling never preempts the UI, so touch and
  // screen transitions stay responsive while BLE runs in the background.
  xTaskCreate(poll_task, "bluetti_poll", 6144, (void *)0, 1, nullptr);
  // CoreS3 side: stack in PSRAM (fast internal RAM is short), like the relay task
  xTaskCreateWithCaps(poll_task, "bluetti_poll_s3", 6144, (void *)1, 1, nullptr, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  bluetti_relay_start(relay_frame, relay_state);  // CoreS3 sub unit on USB-A, if there is one
  ESP_LOGI(T, "BLE client started (max %d units)", BLUETTI_MAX_UNITS);
}
