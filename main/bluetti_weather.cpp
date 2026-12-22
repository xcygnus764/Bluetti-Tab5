// Outside temperature from Open-Meteo at the saved home spot. See bluetti_weather.h.
#include "esp_attr.h"
#include "bluetti_camhold.h"
#include "bluetti_weather.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

#include "bluetti_wifi.h"

static const char *T = "weather";
static const int64_t EVERY_US = 15LL * 60 * 1000000;  // one request per 15 min at most
static const int64_t RETRY_US = 2LL * 60 * 1000000;   // after a failed request

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static bool s_has_home = false;
static int s_lat = 0, s_lon = 0;  // 1/100000 degrees
static char s_ssid[33] = "";      // home Wi-Fi ("" = any)
static char s_place[160] = "";    // area name when set by postal code
static int s_t10 = 0;
static int64_t s_t_us = 0;        // when s_t10 was fetched (0 = never)
static volatile bool s_kick = false;  // home just changed: fetch now

static void load(void) {
  nvs_handle_t h;
  if (nvs_open("wx", NVS_READONLY, &h) != ESP_OK) return;
  int32_t la = 0, lo = 0;
  size_t n = sizeof(s_ssid);
  if (nvs_get_i32(h, "lat", &la) == ESP_OK && nvs_get_i32(h, "lon", &lo) == ESP_OK) {
    s_lat = la;
    s_lon = lo;
    s_has_home = true;
    if (nvs_get_str(h, "ssid", s_ssid, &n) != ESP_OK) s_ssid[0] = 0;
    n = sizeof(s_place);
    if (nvs_get_str(h, "place", s_place, &n) != ESP_OK) s_place[0] = 0;
  }
  nvs_close(h);
}

bool bluetti_weather_home(int *lat_e5, int *lon_e5, char *ssid, int ssid_n) {
  portENTER_CRITICAL(&s_mux);
  bool has = s_has_home;
  if (lat_e5) *lat_e5 = s_lat;
  if (lon_e5) *lon_e5 = s_lon;
  portEXIT_CRITICAL(&s_mux);
  if (ssid && ssid_n > 0) snprintf(ssid, ssid_n, "%s", s_ssid);
  return has;
}
const char *bluetti_weather_place(void) { return s_place;
}

void bluetti_weather_set_home(int lat_e5, int lon_e5) {
  const char *ss = bluetti_wifi_state() == BW_CONNECTED ? bluetti_wifi_ssid() : "";
  nvs_handle_t h;
  if (nvs_open("wx", NVS_READWRITE, &h) == ESP_OK) {
    nvs_set_i32(h, "lat", lat_e5);
    nvs_set_i32(h, "lon", lon_e5);
    nvs_set_str(h, "ssid", ss ? ss : "");
    nvs_erase_key(h, "place");
    nvs_commit(h);
    nvs_close(h);
  }
  portENTER_CRITICAL(&s_mux);
  s_lat = lat_e5;
  s_lon = lon_e5;
  s_has_home = true;
  s_t_us = 0;  // the old temperature was for another spot
  portEXIT_CRITICAL(&s_mux);
  snprintf(s_ssid, sizeof(s_ssid), "%s", ss ? ss : "");
  s_place[0] = 0;
  s_kick = true;
  ESP_LOGI(T, "home set (%s)", s_ssid[0] ? "home Wi-Fi only" : "any Wi-Fi");  // no spot, no network name
}

void bluetti_weather_set_any(bool any) {
  const char *ss = (!any && bluetti_wifi_state() == BW_CONNECTED) ? bluetti_wifi_ssid() : "";
  nvs_handle_t h;
  if (nvs_open("wx", NVS_READWRITE, &h) == ESP_OK) {
    nvs_set_str(h, "ssid", ss ? ss : "");
    nvs_commit(h);
    nvs_close(h);
  }
  snprintf(s_ssid, sizeof(s_ssid), "%s", ss ? ss : "");
  s_kick = true;
}

bool bluetti_weather_away(void) {
  return s_has_home && s_ssid[0] && bluetti_wifi_state() == BW_CONNECTED && strcmp(bluetti_wifi_ssid(), s_ssid) != 0;
}

void bluetti_weather_clear(void) {
  nvs_handle_t h;
  if (nvs_open("wx", NVS_READWRITE, &h) == ESP_OK) {
    nvs_erase_all(h);
    nvs_commit(h);
    nvs_close(h);
  }
  portENTER_CRITICAL(&s_mux);
  s_has_home = false;
  s_t_us = 0;
  portEXIT_CRITICAL(&s_mux);
  s_ssid[0] = 0;
  s_place[0] = 0;
}

bool bluetti_weather_temp(int *t10, int *age_s) {
  portENTER_CRITICAL(&s_mux);
  int64_t t = s_t_us;
  int v = s_t10;
  portEXIT_CRITICAL(&s_mux);
  if (!t) return false;
  if (t10) *t10 = v;
  if (age_s) *age_s = (int)((esp_timer_get_time() - t) / 1000000);
  return true;
}

// GET an https URL into body (NUL-terminated). False unless 200 with a body.
static bool get(const char *url, char *body, int n) {
  esp_http_client_config_t cfg = {};
  cfg.url = url;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.timeout_ms = 15000;
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  if (!c) return false;
  bool ok = false;
  body[0] = 0;
  if (esp_http_client_open(c, 0) == ESP_OK) {
    esp_http_client_fetch_headers(c);
    int st = esp_http_client_get_status_code(c);
    int got = 0, r;
    while (got < n - 1 && (r = esp_http_client_read(c, body + got, n - 1 - got)) > 0) got += r;
    body[got] = 0;
    ok = st == 200 && got > 0;
    if (!ok) ESP_LOGW(T, "server %d", st);
  } else {
    ESP_LOGW(T, "no connection");
  }
  esp_http_client_close(c);
  esp_http_client_cleanup(c);
  return ok;
}

// ---- postal code -> home spot (HeartRails Geo API, no key) ----
// {"response":{"location":[{"city":"\u5343...","town":"..","x":"139.753336","y":"35.684473","prefecture":"..",..}]}}
static char s_zip[8] = "";
static volatile int s_lk_state = 0;  // see bluetti_weather_lookup_state
static int s_lk_lat = 0, s_lk_lon = 0;
static char s_lk_place[160] = "";

// The string value of "key" (JSON \uXXXX escapes decoded to UTF-8), "" if none.
static void jstr(const char *js, const char *key, char *out, int n) {
  out[0] = 0;
  char k[24];
  snprintf(k, sizeof(k), "\"%s\":\"", key);
  const char *p = strstr(js, k);
  if (!p) return;
  p += strlen(k);
  int o = 0;
  while (*p && *p != '"' && o < n - 4) {
    if (p[0] == '\\' && p[1] == 'u') {
      unsigned cp = (unsigned)strtoul(std::string(p + 2, 4).c_str(), nullptr, 16);
      p += 6;
      if (cp < 0x80) out[o++] = (char)cp;
      else if (cp < 0x800) { out[o++] = (char)(0xC0 | cp >> 6); out[o++] = (char)(0x80 | (cp & 0x3F)); }
      else { out[o++] = (char)(0xE0 | cp >> 12); out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[o++] = (char)(0x80 | (cp & 0x3F)); }
    } else {
      out[o++] = *p++;
    }
  }
  out[o] = 0;
}

static void postal_lookup(void) {
  char url[120];
  snprintf(url, sizeof(url), "https://geoapi.heartrails.com/api/json?method=searchByPostal&postal=%s", s_zip);
  EXT_RAM_BSS_ATTR static char body[2048];
  char x[24], y[24], pref[32], city[48], town[64];
  if (get(url, body, sizeof(body)) && strstr(body, "\"location\"")) {
    jstr(body, "x", x, sizeof(x));
    jstr(body, "y", y, sizeof(y));
    double lo = atof(x), la = atof(y);
    if (la > 20 && la < 50 && lo > 120 && lo < 155) {  // Japan
      jstr(body, "prefecture", pref, sizeof(pref));
      jstr(body, "city", city, sizeof(city));
      jstr(body, "town", town, sizeof(town));
      snprintf(s_lk_place, sizeof(s_lk_place), "%s%s%s", pref, city, town);
      s_lk_lat = (int)(la * 100000 + 0.5);
      s_lk_lon = (int)(lo * 100000 + 0.5);
      s_lk_state = 2;
      ESP_LOGI(T, "postal code found");
      return;
    }
  }
  s_lk_state = 3;
}

bool bluetti_weather_lookup(const char *zip7) {
  if (!zip7 || strlen(zip7) != 7) return false;
  for (int i = 0; i < 7; i++)
    if (zip7[i] < '0' || zip7[i] > '9') return false;
  memcpy(s_zip, zip7, 8);
  s_lk_place[0] = 0;
  s_lk_state = 1;
  return true;
}

int bluetti_weather_lookup_state(char *place, int n) {
  int st = s_lk_state;
  if (st == 2) {  // found: set home here (the caller's task writes NVS), once
    s_lk_state = 4;
    bluetti_weather_set_home(s_lk_lat, s_lk_lon);
    snprintf(s_place, sizeof(s_place), "%s", s_lk_place);
    nvs_handle_t h;
    if (nvs_open("wx", NVS_READWRITE, &h) == ESP_OK) {
      nvs_set_str(h, "place", s_place);
      nvs_commit(h);
      nvs_close(h);
    }
  }
  if (place && n > 0) snprintf(place, n, "%s", s_lk_place);
  return st == 4 ? 2 : st;
}

// {"latitude":..,"current_units":{..},"current":{"time":"..","interval":900,"temperature_2m":12.3}}
static bool fetch(int lat, int lon, int *t10) {
  char url[160];
  snprintf(url, sizeof(url),
           "https://api.open-meteo.com/v1/forecast?latitude=%.5f&longitude=%.5f&current=temperature_2m",
           lat / 100000.0, lon / 100000.0);
  char body[640];
  if (!get(url, body, sizeof(body))) return false;
  const char *cur = strstr(body, "\"current\":");
  const char *k = cur ? strstr(cur, "\"temperature_2m\":") : nullptr;
  if (!k) {
    ESP_LOGW(T, "unexpected answer: %.120s", body);
    return false;
  }
  float v = strtof(k + strlen("\"temperature_2m\":"), nullptr);
  if (v <= -60 || v >= 70) return false;
  *t10 = (int)(v * 10 + (v >= 0 ? 0.5f : -0.5f));
  return true;
}

static void task(void *) {
  int64_t next = 0;
  for (;;) {
    for (int i = 0; i < 10 && s_lk_state != 1; i++) vTaskDelay(pdMS_TO_TICKS(500));  // 5 s, or a lookup asked for
    if (s_lk_state == 1) {
      if (bluetti_wifi_state() == BW_CONNECTED) postal_lookup();
      else s_lk_state = 3;
      continue;
    }
    if (!s_has_home) continue;  // nothing set: no requests at all
    if (bluetti_wifi_state() != BW_CONNECTED) continue;
    if (s_ssid[0] && strcmp(bluetti_wifi_ssid(), s_ssid) != 0) continue;  // not at home
    int64_t now = esp_timer_get_time();
    if (!s_kick && now < next) continue;
    s_kick = false;
    int lat, lon, t10 = 0;
    bluetti_weather_home(&lat, &lon, nullptr, 0);
    if (fetch(lat, lon, &t10)) {
      portENTER_CRITICAL(&s_mux);
      s_t10 = t10;
      s_t_us = esp_timer_get_time();
      portEXIT_CRITICAL(&s_mux);
      ESP_LOGI(T, "outside %.1f C (weather)", t10 / 10.0);
      next = now + EVERY_US;
    } else {
      next = now + RETRY_US;
    }
  }
}

void bluetti_weather_start(void) {
  load();
  xTaskCreateWithCaps(task, "weather", 8192, nullptr, 2, nullptr, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
