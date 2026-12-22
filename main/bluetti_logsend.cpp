#include "bluetti_power.h"
#include <time.h>
// Logs to Discord: the same ZIP as the web page /logs.zip, posted to a channel
// webhook with a short line saying who sent it (nickname), the firmware version,
// the registered units and why it was sent.
//
// The webhook address is not in the source: it comes from main/secret_webhook.h
// (not in git), so builds without that file simply have no Discord sending.
#include "bluetti_camhold.h"
#include "bluetti_logsend.h"

#include <cstdio>
#include <cstring>
#include <string>

#include "esp_attr.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

#include "bluetti_ble.h"
#include "bluetti_ota.h"
#include "bluetti_wifi.h"
#include "bluetti_zip.h"

#if __has_include("secret_webhook.h")
#include "secret_webhook.h"  // #define LOGSEND_WEBHOOK "https://discord.com/api/webhooks/..."
#endif
#ifndef LOGSEND_WEBHOOK
#define LOGSEND_WEBHOOK ""
#endif

static const char *T = "logsend";
static TaskHandle_t s_task = nullptr;
static volatile int s_state = 0;
static char s_msg[96] = "";
static volatile bool s_want = false;
static char s_why[48] = "";

// Set while a send is running; kept over a crash restart (no-init RAM, no flash
// writes from this PSRAM-stack task). Found set at boot = the last send itself
// crashed: no automatic send (that would loop), and the next send is stored
// (no compression), the simplest path.
#define INFLIGHT_MAGIC 0x4C4F4753u
static __NOINIT_ATTR uint32_t s_inflight;
static bool s_lastCrashed = false;
bool bluetti_logsend_last_crashed(void) { return s_lastCrashed; }

bool bluetti_logsend_configured(void) { return LOGSEND_WEBHOOK[0] != 0; }

// Nickname and the auto switch are kept in RAM: the sender task (stack in PSRAM)
// must not read flash. NVS is read / written only from the caller (screen task).
static char s_nick[24] = "";
static bool s_auto = true;
static void load(void) {
  nvs_handle_t h;
  if (nvs_open("logsend", NVS_READONLY, &h) != ESP_OK) return;
  size_t L = sizeof(s_nick);
  if (nvs_get_str(h, "nick", s_nick, &L) != ESP_OK) s_nick[0] = 0;
  uint8_t v = 1;
  nvs_get_u8(h, "auto", &v);
  s_auto = v != 0;
  nvs_close(h);
}
void bluetti_logsend_nick(char *out, int n) { snprintf(out, n, "%s", s_nick); }
void bluetti_logsend_set_nick(const char *nick) {
  snprintf(s_nick, sizeof(s_nick), "%s", nick ? nick : "");
  nvs_handle_t h;
  if (nvs_open("logsend", NVS_READWRITE, &h) != ESP_OK) return;
  if (s_nick[0]) nvs_set_str(h, "nick", s_nick);
  else nvs_erase_key(h, "nick");
  nvs_commit(h);
  nvs_close(h);
}
bool bluetti_logsend_auto(void) { return s_auto; }
void bluetti_logsend_set_auto(bool on) {
  s_auto = on;
  nvs_handle_t h;
  if (nvs_open("logsend", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_u8(h, "auto", on ? 1 : 0);
  nvs_commit(h);
  nvs_close(h);
}

int bluetti_logsend_state(char *msg, int n) {
  if (msg && n > 0) snprintf(msg, n, "%s", s_msg);
  return s_state;
}

bool bluetti_logsend_now(void) {
  char nick[24];
  bluetti_logsend_nick(nick, sizeof(nick));
  if (!bluetti_logsend_configured() || !nick[0] || s_state == 1 || !s_task) return false;
  snprintf(s_why, sizeof(s_why), "sent by hand");
  s_want = true;
  xTaskNotifyGive(s_task);
  return true;
}

// ---- the ZIP into PSRAM ----
struct MemBuf { uint8_t *p; size_t n, cap; };
static bool zipToMem(void *ctx, const void *p, size_t n) {
  MemBuf *m = (MemBuf *)ctx;
  if (m->n + n > m->cap) return false;
  memcpy(m->p + m->n, p, n);
  m->n += n;
  return true;
}
static void jsonEsc(std::string &o, const char *s) {
  for (; *s; s++) {
    if (*s == '"' || *s == '\\') { o += '\\'; o += *s; }
    else if (*s == '\n') o += "\\n";
    else if ((unsigned char)*s >= 32) o += *s;
  }
}

static bool send_once(const char *why) {
  char nick[24];
  bluetti_logsend_nick(nick, sizeof(nick));
  if (!nick[0]) { snprintf(s_msg, sizeof(s_msg), "no nickname"); return false; }
  const size_t CAP = 8u * 1024 * 1024;  // Discord takes up to 10 MB a file
  MemBuf mb = {(uint8_t *)heap_caps_malloc(CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), 0, CAP};
  if (!mb.p) { snprintf(s_msg, sizeof(s_msg), "no memory"); return false; }
  ZipW z;
  z.useDeflate = !s_lastCrashed;
  z.sink = zipToMem;
  z.ctx = &mb;
  char *cl = (char *)heap_caps_malloc(4096, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  int cn = cl ? bluetti_ble_conn_log(cl, 4096) : 0;
  bluetti_log_zip(z, cl, cn);
  free(cl);
  if (!z.ok) { free(mb.p); snprintf(s_msg, sizeof(s_msg), "logs too large"); return false; }

  // the message: who, version, units, why
  std::string units;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    if (!bluetti_ble_slot_valid(i)) continue;
    char nm[24];
    bluetti_ble_slot_name(i, nm, sizeof(nm));
    if (!units.empty()) units += ", ";
    units += std::to_string(i + 1) + ":" + (nm[0] ? nm : "?");
  }
  char head[256];
  snprintf(head, sizeof(head), "**%s**  v%s (%s)  -  %s\nunits: %s  -  up %lld min", nick, bluetti_ota_version(),
           bluetti_ota_channel(), why, units.empty() ? "none" : units.c_str(), esp_timer_get_time() / 60000000LL);
  std::string json = "{\"content\":\"";
  jsonEsc(json, head);
  json += "\"}";
  char fname[64];
  time_t now = time(nullptr);
  struct tm tn;
  char stamp[20] = "logs";
  if (localtime_r(&now, &tn) && tn.tm_year > 100) strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M", &tn);
  snprintf(fname, sizeof(fname), "%.20s-%s.zip", nick, stamp);
  for (char *c = fname; *c; c++)
    if (*c == ' ' || *c == '"' || *c == '/' || *c == '\\') *c = '_';

  const char *B = "----displayplus7f3a9c";
  std::string p1 = std::string("--") + B + "\r\nContent-Disposition: form-data; name=\"payload_json\"\r\n"
                   "Content-Type: application/json\r\n\r\n" + json + "\r\n--" + B +
                   "\r\nContent-Disposition: form-data; name=\"files[0]\"; filename=\"" + fname +
                   "\"\r\nContent-Type: application/zip\r\n\r\n";
  std::string p2 = std::string("\r\n--") + B + "--\r\n";

  std::string url = std::string(LOGSEND_WEBHOOK) + "?wait=true";
  esp_http_client_config_t cfg = {};
  cfg.url = url.c_str();
  cfg.method = HTTP_METHOD_POST;
  cfg.timeout_ms = 30000;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.buffer_size = 2048;
  cfg.buffer_size_tx = 2048;
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  bool ok = false;
  if (c) {
    std::string ct = std::string("multipart/form-data; boundary=") + B;
    esp_http_client_set_header(c, "Content-Type", ct.c_str());
    int total = (int)(p1.size() + mb.n + p2.size());
    if (esp_http_client_open(c, total) == ESP_OK) {
      bool w = esp_http_client_write(c, p1.data(), p1.size()) == (int)p1.size();
      for (size_t o = 0; w && o < mb.n; o += 4096) {
        int k = (int)(mb.n - o < 4096 ? mb.n - o : 4096);
        w = esp_http_client_write(c, (const char *)mb.p + o, k) == k;
      }
      if (w) w = esp_http_client_write(c, p2.data(), p2.size()) == (int)p2.size();
      if (w && esp_http_client_fetch_headers(c) >= 0) {
        int st = esp_http_client_get_status_code(c);
        ok = st == 200 || st == 204;
        if (!ok) snprintf(s_msg, sizeof(s_msg), "Discord answered %d", st);
      } else {
        snprintf(s_msg, sizeof(s_msg), "sending broke off");
      }
    } else {
      snprintf(s_msg, sizeof(s_msg), "no connection to Discord");
    }
    esp_http_client_cleanup(c);
  }
  if (ok) {  // with the time, so a fresh send is told from an old one
    time_t now = time(nullptr);
    struct tm tmv;
    localtime_r(&now, &tmv);
    snprintf(s_msg, sizeof(s_msg), "sent at %02d:%02d (%u KB)", tmv.tm_hour, tmv.tm_min, (unsigned)(mb.n / 1024));
  }
  ESP_LOGI(T, "%s: %s", why, s_msg);
  free(mb.p);
  return ok;
}

static const char *abnormal_reason(void) {
  switch (esp_reset_reason()) {
    case ESP_RST_PANIC: return "after a crash (PANIC)";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "after a freeze (watchdog)";
    case ESP_RST_BROWNOUT: return "after a power dip (BROWNOUT)";
    default: return nullptr;
  }
}

static void task(void *) {
  // automatic: once after an abnormal restart, when Wi-Fi is there (wait up to 30 min)
  const char *ab = abnormal_reason();
  if (s_lastCrashed) {
    s_state = 3;
    snprintf(s_msg, sizeof(s_msg), "restarted while sending - auto send skipped");
  } else if (ab && bluetti_logsend_auto() && bluetti_logsend_configured()) {
    snprintf(s_why, sizeof(s_why), "%s", ab);
    s_want = true;
  }
  int64_t waitSince = esp_timer_get_time();
  for (;;) {
    if (!s_want) {
      ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10000));
      continue;
    }
    if (bluetti_wifi_state() != BW_CONNECTED) {
      s_state = 4;
      snprintf(s_msg, sizeof(s_msg), "waiting for Wi-Fi");
      if (esp_timer_get_time() - waitSince > 30LL * 60 * 1000000) { s_want = false; s_state = 3; snprintf(s_msg, sizeof(s_msg), "no Wi-Fi"); }
      ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000));
      continue;
    }
    vTaskDelay(pdMS_TO_TICKS(3000));  // let the link settle
    s_state = 1;
    snprintf(s_msg, sizeof(s_msg), "sending...");
    s_inflight = INFLIGHT_MAGIC;
    bluetti_power_job(true);  // full speed for the ZIP and the upload
    bool ok = send_once(s_why);
    bluetti_power_job(false);
    s_inflight = 0;
    s_state = ok ? 2 : 3;
    s_want = false;
    waitSince = esp_timer_get_time();
  }
}

void bluetti_logsend_begin(void) {
  if (s_task) return;
  load();
  s_lastCrashed = s_inflight == INFLIGHT_MAGIC && esp_reset_reason() != ESP_RST_POWERON;
  s_inflight = 0;
  // a big stack in PSRAM: TLS, the multipart text and the deflate code
  xTaskCreatePinnedToCoreWithCaps(task, "logsend", 32768, nullptr, 2, &s_task, tskNO_AFFINITY,
                                  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
