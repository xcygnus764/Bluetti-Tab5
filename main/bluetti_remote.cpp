// Pocket remote (M5Stack StickS3) - see bluetti_remote.h for the format.
#include "bluetti_remote.h"
#include "bluetti_obd.h"

#include <cstring>
#include <cstdio>
#include <cstdarg>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "nvs.h"
#include "mbedtls/md.h"
#include "host/ble_gap.h"
#include "host/ble_hs_adv.h"

static const char *T = "remote";
static const int MAXR = 2;

struct Remote {
  bool used;
  uint8_t id[4];
  uint8_t key[16];
  uint32_t counter;  // last accepted
};
static Remote s_r[MAXR];
DRAM_ATTR static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static int64_t s_pair_until = 0;
static char s_last[64] = "";
static int64_t s_last_us = 0;

static void note(const char *fmt, ...) {
  char b[64];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof(b), fmt, ap);
  va_end(ap);
  portENTER_CRITICAL(&s_mux);
  memcpy(s_last, b, sizeof(s_last));
  s_last_us = esp_timer_get_time();
  portEXIT_CRITICAL(&s_mux);
  bluetti_obd_note("remote: %s", b);
}

static void save(int i) {
  nvs_handle_t h;
  if (nvs_open("remote", NVS_READWRITE, &h) != ESP_OK) return;
  char k[8];
  snprintf(k, sizeof(k), "r%d", i);
  Remote r;
  portENTER_CRITICAL(&s_mux);
  r = s_r[i];
  portEXIT_CRITICAL(&s_mux);
  if (r.used) nvs_set_blob(h, k, &r, sizeof(r));
  else nvs_erase_key(h, k);
  nvs_commit(h);
  nvs_close(h);
}

void bluetti_remote_start(void) {
  nvs_handle_t h;
  if (nvs_open("remote", NVS_READONLY, &h) != ESP_OK) return;
  for (int i = 0; i < MAXR; i++) {
    char k[8];
    snprintf(k, sizeof(k), "r%d", i);
    size_t n = sizeof(Remote);
    Remote r;
    if (nvs_get_blob(h, k, &r, &n) == ESP_OK && n == sizeof(Remote) && r.used) s_r[i] = r;
  }
  nvs_close(h);
  ESP_LOGI(T, "%d remote(s) paired", bluetti_remote_count());
}

void bluetti_remote_pair_start(void) { s_pair_until = esp_timer_get_time() + 30000000LL; }
int bluetti_remote_pair_left(void) {
  int64_t l = s_pair_until - esp_timer_get_time();
  return l > 0 ? (int)(l / 1000000) + 1 : 0;
}
int bluetti_remote_count(void) {
  int n = 0;
  for (auto &r : s_r) n += r.used ? 1 : 0;
  return n;
}
void bluetti_remote_forget_all(void) {
  portENTER_CRITICAL(&s_mux);
  memset(s_r, 0, sizeof(s_r));
  portEXIT_CRITICAL(&s_mux);
  for (int i = 0; i < MAXR; i++) save(i);
  note("all remotes forgotten");
}
int bluetti_remote_last(char *out, int n) {
  portENTER_CRITICAL(&s_mux);
  snprintf(out, n, "%s", s_last);
  int64_t t = s_last_us;
  portEXIT_CRITICAL(&s_mux);
  return t ? (int)((esp_timer_get_time() - t) / 1000000) : -1;
}

// The manufacturer data of an advert, or null.
static const uint8_t *mfg(const uint8_t *d, int len, int *mlen) {
  int i = 0;
  while (i + 1 < len) {
    int l = d[i];
    if (l == 0 || i + 1 + l > len) break;
    if (d[i + 1] == BLE_HS_ADV_TYPE_MFG_DATA) {
      *mlen = l - 1;
      return d + i + 2;
    }
    i += 1 + l;
  }
  return nullptr;
}

static bool mac_ok(const uint8_t key[16], const uint8_t *msg, int n, const uint8_t mac[8]) {
  uint8_t full[32];
  const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
  if (!md || mbedtls_md_hmac(md, key, 16, msg, n, full) != 0) return false;
  uint8_t diff = 0;  // constant time
  for (int i = 0; i < 8; i++) diff |= full[i] ^ mac[i];
  return diff == 0;
}

bool bluetti_remote_on_adv(const struct ble_gap_disc_desc *d) {
  if (!bluetti_obd_enabled()) return false;  // hidden mode off
  int ml = 0;
  const uint8_t *m = mfg(d->data, d->length_data, &ml);
  if (!m || ml < 7 || m[0] != 0xFF || m[1] != 0xFF || m[2] != 'D' || m[3] != 'P' || m[4] != 'R') return false;
  if (m[5] != 1) return true;  // ours, but another version
  int type = m[6];
  const uint8_t *p = m + 7;
  int pl = ml - 7;

  if (type == 2 && pl >= 20) {  // pairing
    if (bluetti_remote_pair_left() <= 0) return true;
    int slot = -1;
    portENTER_CRITICAL(&s_mux);
    for (int i = 0; i < MAXR && slot < 0; i++)
      if (s_r[i].used && memcmp(s_r[i].id, p, 4) == 0) slot = i;  // the same stick again: new key
    for (int i = 0; i < MAXR && slot < 0; i++)
      if (!s_r[i].used) slot = i;
    if (slot < 0) slot = 0;  // full: replace the first
    s_r[slot].used = true;
    memcpy(s_r[slot].id, p, 4);
    memcpy(s_r[slot].key, p + 4, 16);
    s_r[slot].counter = 0;
    portEXIT_CRITICAL(&s_mux);
    s_pair_until = 0;
    save(slot);
    note("paired %02X%02X%02X%02X", p[0], p[1], p[2], p[3]);
    return true;
  }

  if (type == 1 && pl >= 17) {  // command
    uint32_t ctr = p[4] | (p[5] << 8) | (p[6] << 16) | ((uint32_t)p[7] << 24);
    int cmd = p[8];
    int slot = -1;
    Remote r;
    portENTER_CRITICAL(&s_mux);
    for (int i = 0; i < MAXR && slot < 0; i++)
      if (s_r[i].used && memcmp(s_r[i].id, p, 4) == 0) { slot = i; r = s_r[i]; }
    portEXIT_CRITICAL(&s_mux);
    if (slot < 0) return true;           // not paired here
    if (ctr <= r.counter) return true;   // seen already (the same press repeats ~100 times) or a replay
    if (!mac_ok(r.key, p, 9, p + 9)) {
      note("bad signature (ignored)");
      return true;
    }
    portENTER_CRITICAL(&s_mux);
    s_r[slot].counter = ctr;
    portEXIT_CRITICAL(&s_mux);
    save(slot);
    if (cmd == BLUETTI_REMOTE_LOCK || cmd == BLUETTI_REMOTE_UNLOCK) {
      // the Tab5 no longer sends door commands: the stick does it itself
      bluetti_obd_release(20);
      note("%s: adapter handed over (20 s)", cmd == BLUETTI_REMOTE_LOCK ? "LOCK" : "UNLOCK");
    } else if (cmd == BLUETTI_REMOTE_STICK_LOCK || cmd == BLUETTI_REMOTE_STICK_UNLOCK) {
      bluetti_obd_release(20);
      note("stick %s: adapter handed over (20 s)", cmd == BLUETTI_REMOTE_STICK_LOCK ? "LOCK" : "UNLOCK");
    } else {
      note("command %d (not used yet)", cmd);
    }
    return true;
  }
  return true;
}
