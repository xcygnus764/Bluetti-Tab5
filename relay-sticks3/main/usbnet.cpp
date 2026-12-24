// The stick as a USB network adapter (CDC-ECM) for an iPhone. An iPhone knows such
// adapters; usually it gets the net from them. With "Personal Hotspot" on it may also
// share its own net into them - reports differ, this is the trial. So the stick only
// asks for an address (DHCP client, no server) and tells what the iPhone does.
#include "usbnet.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "esp_heap_caps.h"
#include "esp_mac.h"
#include "esp_private/usb_phy.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "tusb.h"
#include "device/usbd_pvt.h"

#define MS() (esp_timer_get_time() / 1000)
static void (*s_say)(const char *) = nullptr;
static void say(const char *f, ...) {
  char b[100];
  va_list a;
  va_start(a, f);
  vsnprintf(b, sizeof(b), f, a);
  va_end(a);
  if (s_say) s_say(b);
}

// ---------------- what the USB side is told ----------------
uint8_t tud_network_mac_address[6];  // the address of the other end (TinyUSB wants this name)
static char s_macStr[13];
enum { ITF_NET, ITF_NET_DATA, ITF_N };
#define EP_NOTE 0x81
#define EP_OUT 0x02
#define EP_IN 0x82
#define CFG_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_ECM_DESC_LEN)
extern "C" uint8_t const *tud_descriptor_device_cb(void) {
  static const tusb_desc_device_t D = {
      sizeof(tusb_desc_device_t), TUSB_DESC_DEVICE, 0x0200, TUSB_CLASS_MISC, MISC_SUBCLASS_COMMON, MISC_PROTOCOL_IAD,
      CFG_TUD_ENDPOINT0_SIZE, 0x303A, 0x4002, 0x0100, 1, 2, 3, 1};
  return (const uint8_t *)&D;
}
extern "C" uint8_t const *tud_descriptor_configuration_cb(uint8_t) {
  static const uint8_t C[] = {
      TUD_CONFIG_DESCRIPTOR(1, ITF_N, 0, CFG_LEN, 0, 100),
      TUD_CDC_ECM_DESCRIPTOR(ITF_NET, 4, 5, EP_NOTE, 64, EP_OUT, EP_IN, 64, CFG_TUD_NET_MTU)};
  static_assert(sizeof(C) == CFG_LEN);
  return C;
}
extern "C" uint16_t const *tud_descriptor_string_cb(uint8_t i, uint16_t) {
  static uint16_t o[33];
  const char *const T[] = {nullptr, "M5Stack", "Stick Relay LAN", s_macStr + 6, "Stick Relay LAN", s_macStr};
  int n = 0;
  if (i == 0) o[++n] = 0x0409;
  else if (i < 6) for (const char *p = T[i]; *p && n < 31; p++) o[++n] = (uint8_t)*p;
  else return nullptr;
  o[0] = (uint16_t)(TUSB_DESC_STRING << 8 | (2 * n + 2));
  return o;
}

// ---------------- state ----------------
static volatile bool s_mount = false, s_filter = false, s_asks = false, s_up = false;
static volatile uint32_t s_in = 0, s_out = 0, s_outB = 0, s_drop = 0;
extern "C" void tud_mount_cb(void) { s_mount = true; }
extern "C" void tud_umount_cb(void) { s_mount = s_filter = s_asks = false; }
extern "C" void tud_suspend_cb(bool) { s_mount = s_filter = false; }
extern "C" void tud_resume_cb(void) { s_mount = tud_mounted(); s_filter = s_mount; }
extern "C" void tud_network_set_packet_filter_cb(uint16_t f) { s_filter = f != 0; }
extern "C" void tud_network_init_cb(void) {}

// ---------------- lwIP <-> USB ----------------
static esp_netif_t *s_nif = nullptr;
static QueueHandle_t s_q = nullptr;
struct F { uint8_t *d; int n; };
static F s_tx = {nullptr, 0};
static void pump(void *) {  // on the USB task only
  while (true) {
    if (!s_tx.d && xQueueReceive(s_q, &s_tx, 0) != pdTRUE) return;
    if (!tud_ready() || !s_filter) { heap_caps_free(s_tx.d); s_tx.d = nullptr; continue; }
    if (!tud_network_can_xmit(s_tx.n)) return;
    tud_network_xmit(s_tx.d, (uint16_t)s_tx.n);
    s_out = s_out + 1;
    s_outB = s_outB + s_tx.n;
    heap_caps_free(s_tx.d);
    s_tx.d = nullptr;
  }
}
extern "C" uint16_t tud_network_xmit_cb(uint8_t *dst, void *ref, uint16_t n) { memcpy(dst, ref, n); return n; }
extern "C" bool tud_network_recv_cb(const uint8_t *p, uint16_t n) {
  if (n >= 14) {
    s_in = s_in + 1;
    // a DHCP question from the other side? Then it wants to get the net from us
    if (n > 42 && p[12] == 8 && p[13] == 0 && p[23] == 17 && p[34] == 0 && p[35] == 68 && p[37] == 67) s_asks = true;
    uint8_t *b = s_up ? (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : nullptr;
    if (b) { memcpy(b, p, n); esp_netif_receive(s_nif, b, n, b); }  // the stack frees it
  }
  tud_network_recv_renew();
  return true;
}
static struct { esp_netif_driver_base_t base; } s_drv;
static esp_err_t tx(void *, void *buf, size_t n) {
  if (!s_up || n < 14 || n > 1514) return ESP_OK;
  F f = {(uint8_t *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), (int)n};
  if (!f.d) return ESP_ERR_NO_MEM;
  memcpy(f.d, buf, n);
  if (xQueueSend(s_q, &f, 0) != pdTRUE) { heap_caps_free(f.d); s_drop = s_drop + 1; return ESP_ERR_NO_MEM; }
  if (uxQueueMessagesWaiting(s_q) == 1) usbd_defer_func(pump, nullptr, false);
  return ESP_OK;
}
static esp_err_t tx_wrap(void *h, void *buf, size_t n, void *) { return tx(h, buf, n); }
static void rx_free(void *, void *b) { heap_caps_free(b); }
static esp_err_t attach(esp_netif_t *n, void *args) {
  s_drv.base.netif = n;
  esp_netif_driver_ifconfig_t c = {};
  c.handle = args;
  c.transmit = tx;
  c.transmit_wrap = tx_wrap;
  c.driver_free_rx_buffer = rx_free;
  return esp_netif_set_driver_config(n, &c);
}
static bool address(char *o) {
  esp_netif_ip_info_t ip;
  if (!s_up || esp_netif_get_ip_info(s_nif, &ip) != ESP_OK || !ip.ip.addr) return false;
  if (o) snprintf(o, 16, IPSTR, IP2STR(&ip.ip));
  return true;
}
static usbnet_state_t now_state() {
  if (!s_mount) return UN_OFF;
  if (address(nullptr)) return UN_ADDRESS;
  return s_asks ? UN_CLIENT : s_filter ? UN_LAN : UN_SEEN;
}
static void watch(void *) {  // link up and down, and the story for the log
  usbnet_state_t was = UN_OFF;
  int64_t tell = 0;
  int told = 0;
  int64_t altAt = 0;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(200));
    // some hosts never tell a filter: the data interface switched on is enough, then the
    // "cable is in" message has to be sent on our own
    if (s_mount && !s_filter && tud_network_can_xmit(0)) {
      if (!altAt) altAt = MS();
      else if (MS() - altAt > 1500) {
        s_filter = true;
        say("USB: switched on without a filter");
        usbd_defer_func([](void *) { tud_network_link_state(0, true); }, nullptr, false);
      }
    } else altAt = 0;
    const bool want = s_mount && s_filter;
    if (want && !s_up) {
      s_up = true;
      esp_netif_action_start(s_nif, nullptr, 0, nullptr);
      esp_netif_action_connected(s_nif, nullptr, 0, nullptr);  // starts asking for an address
      tell = MS() + 10000;
      told = 0;
    } else if (!want && s_up) {
      s_up = false;
      esp_netif_action_disconnected(s_nif, nullptr, 0, nullptr);
      esp_netif_action_stop(s_nif, nullptr, 0, nullptr);
    }
    const usbnet_state_t st = now_state();
    if (st != was) {
      static const char *const W[] = {"nobody behind the cable", "taken by the other side", "switched on as a network adapter", "the other side asks us for an address (it wants to GET the net)", "the other side GAVE an address: it shares its net"};
      say("USB: %s", W[st]);
      was = st;
    }
    if (s_up && MS() > tell && told < 4) {
      told++;
      tell = MS() + (told < 3 ? 10000 : 60000);
      say("USB: %u frames in, %u out, %u dropped", (unsigned)s_in, (unsigned)s_out, (unsigned)s_drop);
    }
  }
}
static void usb_task(void *) {
  tusb_rhport_init_t in = {};
  in.role = TUSB_ROLE_DEVICE;
  in.speed = TUSB_SPEED_FULL;
  if (!tusb_init(0, &in)) { say("USB: the stack did not start"); vTaskDelete(nullptr); }
  for (;;) {
    tud_task_ext(20, false);
    pump(nullptr);
  }
}
void usbnet_begin(void (*sayf)(const char *)) {
  s_say = sayf;
  uint8_t m[6];
  esp_read_mac(m, ESP_MAC_ETH);
  m[0] = (m[0] & 0xFE) | 2;
  memcpy(tud_network_mac_address, m, 6);
  tud_network_mac_address[5] ^= 1;
  const uint8_t *h = tud_network_mac_address;
  snprintf(s_macStr, sizeof(s_macStr), "%02X%02X%02X%02X%02X%02X", h[0], h[1], h[2], h[3], h[4], h[5]);
  s_q = xQueueCreate(32, sizeof(F));
  esp_netif_inherent_config_t ic = ESP_NETIF_INHERENT_DEFAULT_ETH();
  ic.if_key = "USB_NET";
  ic.if_desc = "usbnet";
  ic.get_ip_event = 102;  // numbers nobody listens to
  ic.lost_ip_event = 103;
  ic.route_prio = 40;     // below the Wi-Fi (100); main.cpp chooses
  esp_netif_config_t c = {};
  c.base = &ic;
  c.stack = ESP_NETIF_NETSTACK_DEFAULT_ETH;
  s_nif = esp_netif_new(&c);
  s_drv.base.post_attach = attach;
  usb_phy_config_t pc = {};
  pc.controller = USB_PHY_CTRL_OTG;
  pc.target = USB_PHY_TARGET_INT;
  pc.otg_mode = USB_OTG_MODE_DEVICE;
  pc.otg_speed = USB_PHY_SPEED_FULL;
  static usb_phy_handle_t phy;
  if (!s_q || !s_nif || esp_netif_attach(s_nif, &s_drv) != ESP_OK || esp_netif_set_mac(s_nif, m) != ESP_OK) { say("USB: no memory"); return; }
  const esp_err_t e = usb_new_phy(&pc, &phy);
  if (e != ESP_OK) { say("USB: the plug was not taken over (%s)", esp_err_to_name(e)); return; }
  xTaskCreatePinnedToCore(usb_task, "usb", 4096, nullptr, 6, nullptr, 0);
  xTaskCreatePinnedToCore(watch, "usbwatch", 4096, nullptr, 2, nullptr, 1);
}
void usbnet_info(usbnet_info_t *o) {
  memset(o, 0, sizeof(*o));
  o->state = now_state();
  o->in = s_in;
  o->out = s_out;
  address(o->ip);
}
esp_netif_t *usbnet_netif(void) { return address(nullptr) ? s_nif : nullptr; }
uint32_t usbnet_up(void) { return s_outB; }
