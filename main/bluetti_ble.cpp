// BLE scan bring-up — see bluetti_ble.h.
#include "bluetti_ble.h"

#include <cstring>
#include <cstdio>

#include "esp_log.h"

#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "host/ble_gap.h"
#include "host/ble_uuid.h"

static const char *T = "bluetti_ble";

static int gap_event(struct ble_gap_event *event, void *arg);

static void start_scan(void) {
  uint8_t own_addr_type = 0;
  int rc = ble_hs_id_infer_auto(0, &own_addr_type);
  if (rc != 0) {
    ESP_LOGE(T, "infer addr rc=%d", rc);
    return;
  }
  struct ble_gap_disc_params p;
  memset(&p, 0, sizeof(p));
  p.passive = 0;             // active scan (ask for scan response = names)
  p.filter_duplicates = 1;   // one log line per device
  p.itvl = 0;
  p.window = 0;
  rc = ble_gap_disc(own_addr_type, BLE_HS_FOREVER, &p, gap_event, NULL);
  if (rc != 0)
    ESP_LOGE(T, "ble_gap_disc rc=%d", rc);
  else
    ESP_LOGI(T, "scanning for BLE devices...");
}

static void on_sync(void) {
  ble_hs_util_ensure_addr(0);
  ESP_LOGI(T, "NimBLE host synced with controller (C6 link OK) — starting scan");
  start_scan();
}

static void on_reset(int reason) { ESP_LOGW(T, "NimBLE host reset, reason=%d", reason); }

static void host_task(void *param) {
  ESP_LOGI(T, "NimBLE host task running");
  nimble_port_run();  // returns only on nimble_port_stop()
  nimble_port_freertos_deinit();
}

static int gap_event(struct ble_gap_event *event, void *arg) {
  if (event->type != BLE_GAP_EVENT_DISC) return 0;

  struct ble_hs_adv_fields f;
  if (ble_hs_adv_parse_fields(&f, event->disc.data, event->disc.length_data) != 0) return 0;

  char name[32] = {0};
  if (f.name != NULL && f.name_len > 0) {
    int n = f.name_len < 31 ? f.name_len : 31;
    memcpy(name, f.name, n);
    name[n] = 0;
  }

  const uint8_t *a = event->disc.addr.val;  // little-endian
  char addr[18];
  snprintf(addr, sizeof(addr), "%02x:%02x:%02x:%02x:%02x:%02x", a[5], a[4], a[3], a[2], a[1], a[0]);

  bool ff00 = false;
  for (int i = 0; i < f.num_uuids16; i++) {
    if (f.uuids16[i].value == 0xFF00) ff00 = true;
  }
  bool looksBluetti = ff00 || (name[0] && (strstr(name, "AORA") || strstr(name, "BLUETTI")));

  ESP_LOGI(T, "%s  rssi=%d  name='%s'%s", addr, event->disc.rssi, name,
           looksBluetti ? "   <<< looks like BLUETTI" : "");
  return 0;
}

void bluetti_ble_start(void) {
  esp_err_t e = nimble_port_init();
  if (e != ESP_OK) {
    ESP_LOGE(T, "nimble_port_init failed (%d) — is Hosted BT enabled and the C6 link up?", (int)e);
    return;
  }
  ble_hs_cfg.sync_cb = on_sync;
  ble_hs_cfg.reset_cb = on_reset;
  nimble_port_freertos_init(host_task);
  ESP_LOGI(T, "BLE host start requested (waiting for C6 sync)");
}
