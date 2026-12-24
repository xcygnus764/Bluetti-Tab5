// Display Plus 2.13.83: what is the C6 busy with while the net is passed on?
// The Tab5's speed test asks (c6_stat.h). Nothing is sent by itself.
#include <string.h>
#include "sdkconfig.h"
#include "c6_stat.h"
#include "dp_stat.h"
#include "esp_heap_caps.h"
#include "esp_hosted_peer_data.h"
#include "esp_log.h"
#include "esp_private/esp_wifi_he_private.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_wifi_he.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

volatile uint32_t dp_ap_pk, dp_sta_pk, dp_up_pk, dp_bytes, dp_wait_us, dp_waited, dp_dropped;
static wifi_init_config_t s_cfg;
void dp_stat_cfg(const wifi_init_config_t *c) { s_cfg = *c; }

enum { G_IDLE, G_WIFI, G_RECV, G_SEND, G_SDIO, G_OTHER, G_N };
static int64_t s_t0;
static uint32_t s_c0[G_N];
static void cpu(uint32_t *g) {
	static TaskStatus_t t[40];
	memset(g, 0, G_N * sizeof(*g));
	const UBaseType_t n = uxTaskGetSystemState(t, 40, NULL);
	for (UBaseType_t i = 0; i < n; i++) {
		const char *w = t[i].pcTaskName;
		const int k = !strncmp(w, "IDLE", 4) ? G_IDLE : !strcmp(w, "wifi") ? G_WIFI : !strcmp(w, "recv_task") ? G_RECV
			: !strcmp(w, "send_task") ? G_SEND : !strncmp(w, "sdio", 4) ? G_SDIO : G_OTHER;
		g[k] += (uint32_t)t[i].ulRunTimeCounter;
	}
}
static void start_over(void) {
	esp_wifi_enable_tx_statistics(ESP_WIFI_ACI_BE, true);
	esp_wifi_clr_tx_statistics(ESP_WIFI_ACI_BE);
	dp_ap_pk = dp_sta_pk = dp_up_pk = dp_bytes = dp_wait_us = dp_waited = dp_dropped = 0;
	cpu(s_c0);
	s_t0 = esp_timer_get_time();
}
static uint32_t phy(uint32_t b, uint32_t g, uint32_t n, uint32_t ax) { return (b ? 1 : 0) | (g ? 2 : 0) | (n ? 4 : 0) | (ax ? 8 : 0); }
static void tell(void) {
	static c6stat_t o;
	static esp_test_tx_statistics_t x;
	static esp_test_tx_fail_statistics_t f[TEST_TX_FAIL_MAX];
	uint32_t c[G_N];
	memset(&o, 0, sizeof(o));
	const int64_t us = esp_timer_get_time() - s_t0;
	cpu(c);
	o.ver = C6STAT_VER;
	o.ms = (uint32_t)(us / 1000);
	o.ap_pk = dp_ap_pk; o.sta_pk = dp_sta_pk; o.up_pk = dp_up_pk;
	o.bytes_kb = dp_bytes / 1024;
	o.wait_ms = dp_wait_us / 1000; o.waited = dp_waited; o.dropped = dp_dropped;
	uint32_t p[G_N];
	for (int i = 0; i < G_N; i++) p[i] = us > 0 ? (uint32_t)((uint64_t)(uint32_t)(c[i] - s_c0[i]) * 1000 / us) : 0;
	o.idle = p[G_IDLE]; o.wifi = p[G_WIFI]; o.recv = p[G_RECV]; o.send = p[G_SEND]; o.sdio = p[G_SDIO]; o.other = p[G_OTHER];
	memset(&x, 0, sizeof(x));
	memset(f, 0, sizeof(f));
	if (esp_wifi_get_tx_statistics(ESP_WIFI_ACI_BE, &x, f) == ESP_OK) {
		o.ppdu = x.tx_enable; o.mpdu = x.tx_succ; o.retry = x.retry_edca + x.retry_tb;
		o.ack = x.rx_ack; o.ba = x.rx_ba + x.tb_rx_ba; o.ba_bits = x.rx_tot_bitmap; o.rtt_ms = x.tx_tot_rtt / 1000;
		o.fail_cts = f[TEST_TX_WAIT_CTS].count; o.fail_ack = f[TEST_TX_WAIT_ACK].count;
	}
	wifi_mode_t m = WIFI_MODE_NULL;
	esp_wifi_get_mode(&m);
	wifi_bandwidth_t bw;
	wifi_sta_list_t l;
	if ((m & WIFI_MODE_AP) && esp_wifi_ap_get_sta_list(&l) == ESP_OK && l.num > 0) {
		o.ap_rssi = l.sta[0].rssi;
		o.ap_phy = phy(l.sta[0].phy_11b, l.sta[0].phy_11g, l.sta[0].phy_11n, l.sta[0].phy_11ax);
	}
	if ((m & WIFI_MODE_AP) && esp_wifi_get_bandwidth(WIFI_IF_AP, &bw) == ESP_OK) o.ap_bw = bw == WIFI_BW_HT40 ? 40 : 20;
	wifi_ap_record_t a;
	if ((m & WIFI_MODE_STA) && esp_wifi_sta_get_ap_info(&a) == ESP_OK) {
		o.sta_rssi = a.rssi;
		o.sta_phy = phy(a.phy_11b, a.phy_11g, a.phy_11n, a.phy_11ax);
		if (esp_wifi_get_bandwidth(WIFI_IF_STA, &bw) == ESP_OK) o.sta_bw = bw == WIFI_BW_HT40 ? 40 : 20;
	}
	o.free_b = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
	o.min_b = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
	o.large_b = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
	o.tx_type = s_cfg.tx_buf_type;
	o.tx_num = s_cfg.tx_buf_type ? s_cfg.dynamic_tx_buf_num : s_cfg.static_tx_buf_num;
	o.rx_num = s_cfg.dynamic_rx_buf_num;
	o.ba_win = s_cfg.rx_ba_win;
	esp_hosted_send_custom_data(C6STAT_ANSWER, (const uint8_t *)&o, sizeof(o));
}
static void on_ask(uint32_t id, const uint8_t *d, size_t n, void *ctx) {
	(void)id; (void)ctx;
	if (n < 1) return;
	if (d[0] == 1) start_over();
	else if (d[0] == 2) tell();
}
void dp_stat_init(void) { esp_hosted_register_custom_callback(C6STAT_ASK, on_ask, NULL); }
