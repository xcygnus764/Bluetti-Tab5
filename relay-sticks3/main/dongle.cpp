// The Bluetooth dongle on the CoreS3's own USB-C socket (dongle.h).
// The USB and HCI part and the network interface are those of the Tab5
// (bluetti_dongle.cpp), the protocol is bt_pan.h, the same file. The link to the
// iPhone is kept all the time: resting (it meets the phone twice a second) while the
// Wi-Fi brings the net, awake when the net goes over it.
#include "dongle.h"

#include <M5Unified.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <new>

#include "bt_pan.h"
#include "ch_pick.h"
#include "driver/usb_serial_jtag.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "freertos/idf_additions.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "usb/usb_helpers.h"
#include "usb/usb_host.h"

static void (*s_say)(const char *) = nullptr;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static dongle_info_t s_i;
static volatile bool s_retry = false;
static PanCore *s_pan = nullptr;  // in the PSRAM; only the dongle task touches it
static volatile bool s_busOut = false;  // the 5 V on DC socket and Grove are ours
static bool s_run = false;        // the set-up is through: events go to s_pan
static volatile bool s_reqPair = false, s_reqStop = false, s_reqForget = false, s_rest = false, s_bye = false;
static volatile int s_reqPick = -1, s_reqAnswer = 0;  // 1 yes, 2 no

static usb_host_client_handle_t s_cl;
static usb_device_handle_t s_dev;
static bool s_claimed = false;
static uint8_t s_ifn = 0, s_evEp = 0, s_inEp = 0, s_outEp = 0;
static int s_evMps = 16;
static usb_transfer_t *s_ctl, *s_ev, *s_in, *s_out;
#define IN_LEN 1088  // whole packets: 17 x 64
static volatile bool s_inBusy = false, s_outBusy = false;
static volatile bool s_ctlBusy = false, s_evBusy = false, s_gone = false, s_ctlOk = false;
static volatile uint8_t s_newAddr = 0;

static bool s_hush = false;
static void evlog(const char *fmt, ...) {
  if (s_hush) return;
  char b[100];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof(b), fmt, ap);
  va_end(ap);
  if (s_say) s_say(b);
}
template <typename F> static void put(F f) {
  taskENTER_CRITICAL(&s_mux);
  f(s_i);
  taskEXIT_CRITICAL(&s_mux);
}
static void state(dongle_state_t st) { put([&](dongle_info_t &i) { i.state = st; }); }
static void failed(const char *what, int code) {
  char t[sizeof(s_i.err)];
  snprintf(t, sizeof(t), "%s (%d)", what, code);
  put([&](dongle_info_t &i) {
    i.state = DG_FAILED;
    memcpy(i.err, t, sizeof(t));
  });
  evlog("dongle: %s (%d)", what, code);
}

// ---------------- HCI events ----------------
static bool s_cmdOut = false;  // a command of the cores is not answered yet
static int64_t s_cmdAt = 0;
static uint8_t s_rx[260];
static int s_rxn = 0;
static volatile uint16_t s_waitOp = 0;
static volatile bool s_done = false;
static uint8_t s_rep[256];
static int s_repn = 0;
static void on_event(const uint8_t *e, int n) {  // code, length, parameters
  const uint8_t code = e[0], len = e[1];
  const uint8_t *p = e + 2;
  (void)n;
  if (code == 0x0E && len >= 3) {  // command complete
    uint16_t op = (uint16_t)(p[1] | p[2] << 8);
    if (op == s_waitOp && !s_done) {
      s_repn = len - 3;
      memcpy(s_rep, p + 3, s_repn);
      s_done = true;
    }
  } else if (code == 0x0F && len >= 4) {  // command status
    uint16_t op = (uint16_t)(p[2] | p[3] << 8);
    if (op == s_waitOp && !s_done) {
      s_rep[0] = p[0];
      s_repn = 1;
      s_done = true;
    }
  }
  if ((code == 0x0E && len >= 1 && p[0]) || (code == 0x0F && len >= 2 && p[1])) s_cmdOut = false;  // room for the next command
  if (s_run) s_pan->onEvent(e);
}
static void rx(const uint8_t *d, int n) {
  while (n > 0) {
    int room = (int)sizeof(s_rx) - s_rxn, c = n < room ? n : room;
    memcpy(s_rx + s_rxn, d, c);
    s_rxn += c;
    d += c;
    n -= c;
    while (s_rxn >= 2 && s_rxn >= 2 + s_rx[1]) {
      const int l = 2 + s_rx[1];
      on_event(s_rx, l);
      memmove(s_rx, s_rx + l, s_rxn - l);
      s_rxn -= l;
    }
    if (s_rxn >= (int)sizeof(s_rx)) s_rxn = 0;  // cannot happen with whole events
  }
}

// ---------------- USB ----------------
static void ev_cb(usb_transfer_t *t) {
  s_evBusy = false;
  if (t->status == USB_TRANSFER_STATUS_COMPLETED) {
    rx(t->data_buffer, t->actual_num_bytes);
    if (!s_gone && s_claimed && usb_host_transfer_submit(t) == ESP_OK) s_evBusy = true;
  }
}
// data from the iPhone: HCI packets, one after the other
static uint8_t *s_acl = nullptr;  // 1100 bytes + room for one transfer
#define ACL_BUF 2300
static int s_acln = 0;
static void in_cb(usb_transfer_t *t) {
  s_inBusy = false;
  if (t->status != USB_TRANSFER_STATUS_COMPLETED) return;
  const int n = t->actual_num_bytes;
  if (s_acln + n > ACL_BUF) s_acln = 0;
  memcpy(s_acl + s_acln, t->data_buffer, n);
  s_acln += n;
  while (s_acln >= 4) {
    const int l = 4 + (s_acl[2] | s_acl[3] << 8);
    if (l > 1100) { s_acln = 0; break; }  // out of step
    if (s_acln < l) break;
    if (s_run) s_pan->onAcl(s_acl, l);
    memmove(s_acl, s_acl + l, s_acln - l);
    s_acln -= l;
  }
  if (!s_gone && s_claimed && usb_host_transfer_submit(t) == ESP_OK) s_inBusy = true;
}
static void out_cb(usb_transfer_t *) { s_outBusy = false; }
static bool send_acl(const uint8_t *d, int n) {
  if (s_outBusy || s_gone || !s_claimed || n > IN_LEN) return false;
  memcpy(s_out->data_buffer, d, n);
  s_out->num_bytes = n;
  s_outBusy = true;
  if (usb_host_transfer_submit(s_out) != ESP_OK) { s_outBusy = false; return false; }
  return true;
}
static void ctl_cb(usb_transfer_t *t) {
  s_ctlOk = t->status == USB_TRANSFER_STATUS_COMPLETED;
  s_ctlBusy = false;
}
static void client_cb(const usb_host_client_event_msg_t *m, void *) {
  if (m->event == USB_HOST_CLIENT_EVENT_NEW_DEV) s_newAddr = m->new_dev.address;
  else if (m->event == USB_HOST_CLIENT_EVENT_DEV_GONE) s_gone = true;
}
static void pump(int ms) { usb_host_client_handle_events(s_cl, pdMS_TO_TICKS(ms)); }

// One HCI command and its answer. Returns the number of answer bytes (first
// one = status), -1 on no answer.
static int hci(uint16_t op, const uint8_t *par, int n, int ms) {
  if (s_gone || s_ctlBusy) return -1;
  uint8_t *b = s_ctl->data_buffer;
  const int total = 3 + n;
  b[0] = 0x20;  // class request to the device
  b[1] = b[2] = b[3] = b[4] = b[5] = 0;
  b[6] = (uint8_t)total;
  b[7] = 0;
  b[8] = (uint8_t)op;
  b[9] = (uint8_t)(op >> 8);
  b[10] = (uint8_t)n;
  if (n) memcpy(b + 11, par, n);
  s_ctl->device_handle = s_dev;
  s_ctl->bEndpointAddress = 0;
  s_ctl->callback = ctl_cb;
  s_ctl->context = nullptr;
  s_ctl->num_bytes = 8 + total;
  s_waitOp = op;
  s_done = false;
  s_ctlBusy = true;
  if (usb_host_transfer_submit_control(s_cl, s_ctl) != ESP_OK) {
    s_ctlBusy = false;
    return -1;
  }
  const int64_t end = esp_timer_get_time() + (int64_t)ms * 1000;
  while (!s_gone && esp_timer_get_time() < end) {
    pump(20);
    if (!s_ctlBusy && !s_ctlOk) return -1;
    if (s_done && !s_ctlBusy) return s_repn;
  }
  return -1;
}
// The cores' commands, one after the other: the answers come as events, nobody waits here.
static struct Pend { uint8_t n, d[252]; } s_pq[24];
static int s_pqh = 0, s_pqt = 0;
static void ctl_send() {
  if (s_ctlBusy || s_pqh == s_pqt || s_gone) return;
  if (s_cmdOut && esp_timer_get_time() - s_cmdAt < 2000000) return;
  const Pend &c = s_pq[s_pqh];
  uint8_t *b = s_ctl->data_buffer;
  b[0] = 0x20;
  b[1] = b[2] = b[3] = b[4] = b[5] = b[7] = 0;
  b[6] = c.n;
  memcpy(b + 8, c.d, c.n);
  s_ctl->device_handle = s_dev;
  s_ctl->bEndpointAddress = 0;
  s_ctl->callback = ctl_cb;
  s_ctl->num_bytes = 8 + c.n;
  s_pqh = (s_pqh + 1) % 24;
  s_cmdOut = true;
  s_cmdAt = esp_timer_get_time();
  s_ctlBusy = true;
  if (usb_host_transfer_submit_control(s_cl, s_ctl) != ESP_OK) s_ctlBusy = false;
}
static void send_cmd(uint16_t op, const uint8_t *p, int n) {
  Pend &c = s_pq[s_pqt];
  if (n > (int)sizeof(c.d) - 3 || (s_pqt + 1) % 24 == s_pqh) return;
  c.d[0] = (uint8_t)op;
  c.d[1] = (uint8_t)(op >> 8);
  c.d[2] = (uint8_t)n;
  if (n) memcpy(c.d + 3, p, n);
  c.n = (uint8_t)(3 + n);
  s_pqt = (s_pqt + 1) % 24;
  ctl_send();
}
static uint8_t s_netIf = 0xFF;      // the iPhone's network interface, while taken
static bool s_phNoDc = false;
static void close_dev() {
  if (!s_dev) return;
  s_run = false;
  s_claimed = false;  // the callbacks stop asking for more
  if (!s_gone) {
    const uint8_t ep[3] = {s_evEp, s_inEp, s_outEp};
    for (uint8_t x : ep) if (x) { usb_host_endpoint_halt(s_dev, x); usb_host_endpoint_flush(s_dev, x); }
  }
  for (int k = 0; k < 100 && (s_evBusy || s_ctlBusy || s_inBusy || s_outBusy); k++) pump(20);
  if (s_netIf != 0xFF) { usb_host_interface_release(s_cl, s_dev, s_netIf); s_netIf = 0xFF; }
  usb_host_interface_release(s_cl, s_dev, s_ifn);  // not claimed: an error, nothing else
  usb_host_device_close(s_cl, s_dev);
  s_dev = nullptr;
}

struct TxF { uint8_t *d; int n; };  // a frame from lwIP, in the PSRAM
static volatile uint32_t s_upBytes = 0;
static void nif_free(void *, void *buf) { heap_caps_free(buf); }
#include "iphone_link.h"

static bool open_dev(uint8_t addr) {
  s_gone = false;
  s_rxn = 0;
  if (usb_host_device_open(s_cl, addr, &s_dev) != ESP_OK) { s_dev = nullptr; return false; }
  const usb_device_desc_t *dd = nullptr;
  const usb_config_desc_t *cd = nullptr;
  if (usb_host_get_device_descriptor(s_dev, &dd) != ESP_OK || usb_host_get_active_config_descriptor(s_dev, &cd) != ESP_OK) {
    usb_host_device_close(s_cl, s_dev);
    s_dev = nullptr;
    return false;
  }
  // the Bluetooth interface with its event endpoint
  int off = 0;
  const usb_intf_desc_t *in = nullptr;
  for (int k = 0; k < cd->bNumInterfaces && !in; k++) {
    off = 0;
    const usb_intf_desc_t *q = usb_parse_interface_descriptor(cd, k, 0, &off);
    if (q && q->bInterfaceClass == 0xE0 && q->bInterfaceSubClass == 0x01 && q->bInterfaceProtocol == 0x01) in = q;
  }
  s_evEp = s_inEp = s_outEp = 0;
  if (in)
    for (int k = 0; k < in->bNumEndpoints; k++) {
      int o2 = off;
      const usb_ep_desc_t *ep = usb_parse_endpoint_descriptor_by_index(in, k, cd->wTotalLength, &o2);
      if (ep && (ep->bmAttributes & 3) == 3 && (ep->bEndpointAddress & 0x80)) {
        s_evEp = ep->bEndpointAddress;
        s_evMps = ep->wMaxPacketSize & 0x7FF;
      }
      if (ep && (ep->bmAttributes & 3) == 2) (ep->bEndpointAddress & 0x80 ? s_inEp : s_outEp) = ep->bEndpointAddress;
    }
  const uint16_t vid = dd->idVendor, pid = dd->idProduct;
  if (is_iphone(vid, pid)) {
    put([&](dongle_info_t &i) { i.state = DG_PHONE; i.vid = vid; i.pid = pid; i.net = i.pairing = i.ask = false; });
    if (s_busOut) {  // the small battery is not there to charge a phone
      evlog("iPhone: found, but it needs power on the DC socket");
      words("DC 端子の電源が必要です");
      s_phNoDc = true;
      return true;
    }
    s_evEp = 0;
    run_phone(cd, pid);
    return true;
  }
  const uint8_t dcl = dd->bDeviceClass, icl = cd->bNumInterfaces;
  if (!in || !s_evEp || !s_inEp || !s_outEp || s_evMps < 1 || s_evMps > 64) {
    put([&](dongle_info_t &i) { i.state = DG_OTHER; i.vid = vid; i.pid = pid; });
    evlog("dongle: %04X:%04X is no Bluetooth dongle (class %02X, %d interfaces)", vid, pid, dcl, icl);
    usb_host_device_close(s_cl, s_dev);
    s_dev = nullptr;
    return false;
  }
  s_ifn = in->bInterfaceNumber;
  put([&](dongle_info_t &i) {
    const unsigned sig = i.sig;
    memset(&i, 0, sizeof(i));
    i.sig = sig;
    i.state = DG_ASKING;
    i.vid = vid;
    i.pid = pid;
    i.rom = -1;
  });
  esp_err_t e = usb_host_interface_claim(s_cl, s_dev, s_ifn, 0);
  if (e != ESP_OK) { failed("the dongle's interface was not taken", e); return true; }
  s_claimed = true;
  s_ev->device_handle = s_dev;
  s_ev->bEndpointAddress = s_evEp;
  s_ev->callback = ev_cb;
  s_ev->context = nullptr;
  s_ev->num_bytes = s_evMps;
  s_evBusy = true;
  e = usb_host_transfer_submit(s_ev);
  if (e != ESP_OK) { s_evBusy = false; failed("the dongle's events did not start", e); return true; }
  s_acln = s_pqh = s_pqt = 0;
  s_cmdOut = false;
  s_in->device_handle = s_out->device_handle = s_dev;
  s_in->bEndpointAddress = s_inEp;
  s_in->callback = in_cb;
  s_in->num_bytes = IN_LEN;
  s_out->bEndpointAddress = s_outEp;
  s_out->callback = out_cb;
  s_inBusy = true;
  e = usb_host_transfer_submit(s_in);
  if (e != ESP_OK) { s_inBusy = false; failed("the dongle's data did not start", e); }
  return true;
}
static void ask() {
  int n = hci(0x0C03, nullptr, 0, 3000);  // reset
  if (n < 1 || s_rep[0]) { if (!s_gone) failed("no answer to the reset", n < 1 ? -1 : s_rep[0]); return; }
  n = hci(0x1001, nullptr, 0, 1000);  // version
  if (n < 9 || s_rep[0]) { if (!s_gone) failed("no version", n < 1 ? -1 : s_rep[0]); return; }
  uint8_t v[9];
  memcpy(v, s_rep, 9);
  const uint16_t maker = (uint16_t)(v[5] | v[6] << 8);
  n = hci(0x1009, nullptr, 0, 1000);  // address
  uint8_t mac[6] = {0};
  if (n >= 7 && !s_rep[0]) for (int k = 0; k < 6; k++) mac[k] = s_rep[6 - k];
  n = hci(0x1003, nullptr, 0, 1000);  // features: bit 37 = "no BR/EDR"
  const bool classic = n >= 9 && !s_rep[0] && !(s_rep[1 + 4] & 0x20);
  const bool le = n >= 9 && !s_rep[0] && (s_rep[1 + 4] & 0x40);
  n = hci(0x1005, nullptr, 0, 1000);  // buffers
  uint16_t al = 0, an = 0;
  if (n >= 8 && !s_rep[0]) { al = (uint16_t)(s_rep[1] | s_rep[2] << 8); an = (uint16_t)(s_rep[4] | s_rep[5] << 8); }
  uint16_t ll = 0, ln = 0;
  if (le) {
    n = hci(0x2002, nullptr, 0, 1000);
    if (n >= 4 && !s_rep[0]) { ll = (uint16_t)(s_rep[1] | s_rep[2] << 8); ln = s_rep[3]; }
  }
  int rom = -1;
  if (maker == 0x005D) {  // Realtek: which ROM (tells which patch file fits)
    n = hci(0xFC6D, nullptr, 0, 1000);
    if (n >= 2 && !s_rep[0]) rom = s_rep[1];
  }
  if (s_gone) return;
  put([&](dongle_info_t &i) {
    i.hci = v[1];
    i.hciRev = (uint16_t)(v[2] | v[3] << 8);
    i.lmp = v[4];
    i.maker = maker;
    i.lmpSub = (uint16_t)(v[7] | v[8] << 8);
    memcpy(i.mac, mac, 6);
    i.classic = classic;
    i.le = le;
    i.leLen = ll;
    i.leNum = ln;
    i.aclLen = al;
    i.aclNum = an;
    i.rom = rom;
    i.haveInfo = true;
    i.state = DG_READY;
  });
  evlog("dongle: %04X:%04X maker %u hci %u.%04X lmp %u.%04X rom %d %s acl %ux%u le %ux%u", s_i.vid, s_i.pid, maker, v[1], s_i.hciRev,
        v[4], s_i.lmpSub, rom, classic ? le ? "BR/EDR + BLE" : "BR/EDR" : "BLE only", al, an, ll, ln);
}
// ---------------- pairing and the link ----------------
static void save_all() {
  nvs_handle_t h;
  if (nvs_open("dongle", NVS_READWRITE, &h) != ESP_OK) return;
  if (s_pan->have) {
    nvs_set_blob(h, "peer", s_pan->peer, 6);
    nvs_set_blob(h, "key", s_pan->key, 16);
  } else {
    nvs_erase_key(h, "peer");
    nvs_erase_key(h, "key");
  }
  nvs_commit(h);
  nvs_close(h);
}
static void load_all() {
  nvs_handle_t h;
  if (nvs_open("dongle", NVS_READONLY, &h) != ESP_OK) return;
  size_t a = 6, b = 16;
  s_pan->have = nvs_get_blob(h, "peer", s_pan->peer, &a) == ESP_OK && a == 6 && nvs_get_blob(h, "key", s_pan->key, &b) == ESP_OK && b == 16;
  nvs_close(h);
}
static bool set1(const char *what, uint16_t op, const uint8_t *p, int n) {
  int r = hci(op, p, n, 1500);
  if (r >= 1 && s_rep[0] == 0) return true;
  if (!s_gone) evlog("dongle: %s refused (%d)", what, r < 1 ? -1 : s_rep[0]);
  return false;
}
static bool setup_radio() {
  static const uint8_t MASK[8] = {0xFF, 0xFF, 0xFB, 0xFF, 0x07, 0xF8, 0xBF, 0x3D};  // also the pairing events
  static const uint8_t COD[3] = {0x0C, 0x01, 0x2A};  // a computer, as a notebook says it: the iPhone lists those
  static const uint8_t ONE = 1;
  static const uint8_t PAGE[2] = {0x00, 0x20};       // call for 5 s
  static const uint8_t POLICY[2] = {0x05, 0x00};     // role switch and sniff allowed
  static const uint8_t SCAN = 2;
  bool ok = set1("event mask", 0x0C01, MASK, 8) & set1("simple pairing", 0x0C56, &ONE, 1);
  if (!ok) return false;
  uint8_t big[248];
  memset(big, 0, sizeof(big));
  memcpy(big, "CoreS3 Relay", 12);
  set1("name", 0x0C13, big, 248);
  memset(big, 0, sizeof(big));
  static const uint8_t EIR[] = {0, 13, 0x09, 'C', 'o', 'r', 'e', 'S', '3', ' ', 'R', 'e', 'l', 'a', 'y', 3, 0x03, 0x15, 0x11};
  memcpy(big, EIR, sizeof(EIR));
  set1("name in the answer", 0x0C52, big, 241);
  set1("class", 0x0C24, COD, 3);
  set1("page time", 0x0C18, PAGE, 2);
  set1("link policy", 0x080F, POLICY, 2);
  return set1("connectable", 0x0C1A, &SCAN, 1);
}
// ---------------- the network interface: lwIP <-> the link ----------------
static esp_netif_t *s_nif = nullptr;
static QueueHandle_t s_txq = nullptr;  // frames from lwIP, each its own block in PSRAM
static volatile bool s_nifUp = false;
static struct { esp_netif_driver_base_t base; } s_drv;
static volatile uint32_t s_txN = 0, s_rxN = 0, s_txDrop = 0;

static esp_err_t nif_tx(void *, void *buf, size_t len) {  // on lwIP's task
  if (!s_nifUp || len < 14 || len > 1514) return ESP_OK;
  TxF t = {(uint8_t *)heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), (int)len};
  if (!t.d) return ESP_ERR_NO_MEM;
  memcpy(t.d, buf, len);
  s_upBytes = s_upBytes + len;
  if (xQueueSend(s_txq, &t, 0) != pdTRUE) { heap_caps_free(t.d); s_txDrop = s_txDrop + 1; return ESP_ERR_NO_MEM; }
  usb_host_client_unblock(s_cl);  // the dongle task may be waiting for USB
  return ESP_OK;
}
static esp_err_t nif_tx_wrap(void *h, void *buf, size_t len, void *) { return nif_tx(h, buf, len); }
static esp_err_t nif_attach(esp_netif_t *n, void *args) {
  s_drv.base.netif = n;
  esp_netif_driver_ifconfig_t c = {};
  c.handle = args;
  c.transmit = nif_tx;
  c.transmit_wrap = nif_tx_wrap;
  c.driver_free_rx_buffer = nif_free;
  return esp_netif_set_driver_config(n, &c);
}
static void nif_rx(const uint8_t *e, const uint8_t *d, int n) {
  if (!s_nifUp) return;
  const uint16_t proto = (uint16_t)(e[12] << 8 | e[13]);
  if (proto != 0x0800 && proto != 0x0806) return;
  uint8_t *b = (uint8_t *)heap_caps_malloc(n + 14, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!b) return;
  memcpy(b, e, 14);
  memcpy(b + 14, d, n);
  s_rxN = s_rxN + 1;
  esp_netif_receive(s_nif, b, n + 14, b);  // freed by the stack, also when it does not take it
}
static bool nif_up() {
  if (!s_txq) s_txq = xQueueCreate(24, sizeof(TxF));
  if (!s_txq) return false;
  if (!s_nif) {
    esp_netif_inherent_config_t ic = ESP_NETIF_INHERENT_DEFAULT_ETH();
    ic.if_key = "BT_PAN";
    ic.if_desc = "btpan";
    ic.get_ip_event = 100;   // numbers nobody listens to
    ic.lost_ip_event = 101;
    ic.route_prio = 40;      // below the Wi-Fi (100); main.cpp chooses
    esp_netif_config_t c = {};
    c.base = &ic;
    c.stack = ESP_NETIF_NETSTACK_DEFAULT_ETH;
    s_nif = esp_netif_new(&c);
    if (!s_nif) return false;
    s_drv.base.post_attach = nif_attach;
    if (esp_netif_attach(s_nif, &s_drv) != ESP_OK) { esp_netif_destroy(s_nif); s_nif = nullptr; return false; }
  }
  uint8_t mac[6];
  memcpy(mac, s_i.mac, 6);
  esp_netif_set_mac(s_nif, mac);
  esp_netif_action_start(s_nif, nullptr, 0, nullptr);
  esp_netif_dhcpc_stop(s_nif);  // the address is already there (bt_pan.h asked for it)
  esp_netif_ip_info_t ip = {};
  memcpy(&ip.ip.addr, s_pan->ip, 4);
  memcpy(&ip.gw.addr, s_pan->gw, 4);
  ip.netmask.addr = ESP_IP4TOADDR(255, 255, 255, 240);
  if (esp_netif_set_ip_info(s_nif, &ip) != ESP_OK) return false;
  s_nifUp = true;
  esp_netif_action_connected(s_nif, nullptr, 0, nullptr);
  s_txN = s_rxN = s_txDrop = 0;
  evlog("dongle: Bluetooth tethering up");
  return true;
}
static void nif_down() {
  if (!s_nifUp) return;
  s_nifUp = false;
  esp_netif_action_disconnected(s_nif, nullptr, 0, nullptr);
  esp_netif_action_stop(s_nif, nullptr, 0, nullptr);
  TxF t;
  while (xQueueReceive(s_txq, &t, 0) == pdTRUE) heap_caps_free(t.d);
  evlog("dongle: Bluetooth tethering down (%u out, %u in, %u dropped)", (unsigned)s_txN, (unsigned)s_rxN, (unsigned)s_txDrop);
}
static void nif_pump() {  // frames from lwIP to the link, as far as there is room
  static TxF t = {nullptr, 0};
  if (!s_nifUp && t.d) { heap_caps_free(t.d); t.d = nullptr; }
  while (s_nifUp) {
    if (!t.d && xQueueReceive(s_txq, &t, 0) != pdTRUE) return;
    if (!s_pan->sendFrame(t.d, t.n)) return;
    heap_caps_free(t.d);
    t.d = nullptr;
    s_txN = s_txN + 1;
  }
}
static void run_link() {
  PanCore &c = *s_pan;
  c.reset();
  c.aclLen = s_i.aclLen;
  c.aclNum = s_i.aclNum;
  c.credits = c.aclNum;
  for (int k = 0; k < 6; k++) c.own[k] = s_i.mac[5 - k];
  c.onFrame = nif_rx;
  s_run = true;
  s_reqPair = s_reqStop = s_reqForget = false;
  s_reqAnswer = 0;
  s_reqPick = -1;
  uint8_t nifIp[4] = {0};
  int64_t pairEnd = 0, at = 0, retry = 0, chAt = 0;
  int apart = -1, seenCh = -1;
  bool hadLink = false;
  const int64_t feedAt = esp_timer_get_time() / 1000;
  while (!s_gone) {
    pump(20);
    ctl_send();
    const int64_t ms = esp_timer_get_time() / 1000;
    if (ms - chAt > 3000) {  // Bluetooth keeps off the channel of our Wi-Fi
      chAt = ms;
      uint8_t w = 0;
      wifi_second_chan_t w2;
      esp_wifi_get_channel(&w, &w2);
      if (w && w == seenCh && w != apart) {  // twice the same: not in the middle of a look around
        uint8_t mp[10];
        ch_bt_map(w, mp);
        send_cmd(0x0C3F, mp, 10);
        apart = w;
        evlog("dongle: keeps off Wi-Fi channel %d", w);
      }
      seenCh = w;
    }
    if (s_reqPair) {
      s_reqPair = false;
      c.setWant(false);
      c.setPairing(true);
      pairEnd = ms + 120000;
      evlog("dongle: pairing open");
    }
    if (s_reqStop || (c.pairing && ms > pairEnd && c.st == PAN_IDLE)) { s_reqStop = false; c.setPairing(false); }
    if (s_reqPick >= 0) { c.pick(s_reqPick); s_reqPick = -1; }
    if (s_reqAnswer) { c.answer(s_reqAnswer == 1); s_reqAnswer = 0; }
    if (s_reqForget) {
      s_reqForget = false;
      c.setWant(false);
      c.have = c.keyLost = false;
      save_all();
      evlog("dongle: iPhone forgotten");
    }
    if (!c.pairing) c.setWant(c.have && !s_bye);
    c.setSniff(s_rest);
    c.tick(ms);
    c.kick();
    const bool net = c.st == PAN_UP && c.ip[0];
    if (s_nifUp && (!net || memcmp(nifIp, c.ip, 4))) nif_down();
    if (net && !s_nifUp && ms >= retry) {
      memcpy(nifIp, c.ip, 4);
      if (!nif_up()) { evlog("dongle: network not started"); retry = ms + 10000; }
    }
    nif_pump();
    if (s_busOut && s_rest && !c.pairing && ms - feedAt > 600000) break;  // is there power from outside now? Seen only with ours off
    if (ms - at < 300) continue;
    at = ms;
    const bool link = c.st != PAN_IDLE;
    if (hadLink && !link && c.trace[0]) evlog("dongle: %.95s", c.trace);
    hadLink = link;
    put([&](dongle_info_t &i) {
      i.pan = c.st;
      i.panErr = c.lastErr;
      i.paired = c.have;
      i.keyLost = c.keyLost;
      i.pairing = c.pairing;
      i.ask = c.ask;
      i.number = c.number;
      i.nph = c.nph;
      for (int k = 0; k < c.nph; k++) memcpy(i.ph[k], c.ph[k].name, 32);
      i.net = s_nifUp;
      i.restMs = c.st == PAN_UP ? c.sniffIv * 5 / 8 : 0;
    });
  }
  nif_down();
  s_run = false;
  put([](dongle_info_t &i) { i.net = i.pairing = i.ask = false; i.pan = i.nph = 0; });
}
// ---------------- the 5 V of the USB-C socket ----------------
// We feed the socket only while a dongle is there, or for 8 s to look for one. Never
// when something else may be feeding it: a computer / the Tab5 (it talks to the serial
// port, asked before the port becomes a host) or a charger (USB has 5 V while neither
// the Grove port nor the DC jack brings any).
static bool s_out5 = false;
static void volts(int *usb, int *bus) {
  *usb = M5.Power.getVBUSVoltage();
  *bus = (int)(M5.Power.Axp2101.getTSVoltage() * 1000);
}
// Fed from the DC socket or Grove (5 V on the bus): BUS_OUT_EN off, the 5 V go on to the
// USB-C socket. On the battery alone the booster's 5 V reach the socket only by way of the
// bus: BUS_OUT_EN on too, seen on the first hardware test (0 V without it). The bus is
// measured before, so ours never meets somebody else's 5 V when it is switched on.
static void power(bool on) {
  if (on == s_out5) return;
  int u, b;
  bool ok = true;
  if (on) {
    volts(&u, &b);
    if (b < 2000) { ok = M5.Power.setExtOutput(true); s_busOut = ok; }
    ok = M5.Power.setUsbOutput(true) && ok;
  } else {
    ok = M5.Power.setUsbOutput(false);
    if (s_busOut) { ok = M5.Power.setExtOutput(false) && ok; s_busOut = false; }
  }
  s_out5 = on;
  vTaskDelay(pdMS_TO_TICKS(300));
  volts(&u, &b);
  evlog("dongle: 5 V of the USB-C socket %s%s%s (USB %d mV, bus %d mV)", on ? "on" : "off", !on ? "" : s_busOut ? " from the battery" : " from outside", ok ? "" : " - REFUSED", u, b);
}
static bool may_feed() {
  int u, b;
  volts(&u, &b);
  if (u < 3000 || b > 2000) return true;  // the bus is measured through a divider: 5 V read as 2.8
  evlog("dongle: something else feeds the USB-C socket (USB %d mV, bus %d mV)", u, b);
  return false;
}
static void lib_task(void *) {
  for (;;) {
    uint32_t f = 0;
    usb_host_lib_handle_events(portMAX_DELAY, &f);
    if (f & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) usb_host_device_free_all();
  }
}
static bool begin_host() {
  esp_log_set_vprintf(usb_says);
  usb_host_config_t hc = {};
  hc.intr_flags = ESP_INTR_FLAG_LEVEL1;
  hc.enum_filter_cb = pick_config;
  esp_err_t e = usb_host_install(&hc);
  if (e == ESP_OK) {
    xTaskCreatePinnedToCore(lib_task, "usb_lib", 4096, nullptr, 5, nullptr, 1);
    usb_host_client_config_t c = {};
    c.is_synchronous = false;
    c.max_num_event_msg = 5;
    c.async.client_event_callback = client_cb;
    e = usb_host_client_register(&c, &s_cl);
  }
  if (e == ESP_OK) e = usb_host_transfer_alloc(8 + 3 + 255, 0, &s_ctl);
  if (e == ESP_OK) e = usb_host_transfer_alloc(64, 0, &s_ev);
  if (e == ESP_OK) e = usb_host_transfer_alloc(IN_LEN, 0, &s_in);
  if (e == ESP_OK) e = usb_host_transfer_alloc(IN_LEN, 0, &s_out);
  if (e == ESP_OK) return true;
  put([&](dongle_info_t &i) { i.state = DG_NOUSB; });
  evlog("dongle: the USB host did not start (%s)", esp_err_to_name(e));
  return false;
}
static void task(void *) {
  s_acl = (uint8_t *)heap_caps_malloc(ACL_BUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  void *m = heap_caps_calloc(1, sizeof(PanCore), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!m || !s_acl) { evlog("dongle: no memory"); vTaskDelete(nullptr); }
  s_pan = new (m) PanCore();
  s_pan->sendCmd = send_cmd;
  s_pan->sendAcl = send_acl;
  s_pan->saveKey = [](const uint8_t *, const uint8_t *) { save_all(); };
  s_pan->log = [](const char *w, int v) { if (!strncmp(w, "resting", 7) || !strcmp(w, "awake")) return; evlog("dongle: %s (%d)", w, v); };
  load_all();
  vTaskDelay(pdMS_TO_TICKS(3000));
  // Written from the Tab5 (or a computer) the cable is still in: wait until it is out,
  // then look by itself. While the host runs, that can not be asked any more.
  for (int quiet = 0; quiet < 50;) {
    if (usb_serial_jtag_is_connected()) {
      quiet = 0;
      if (s_i.state != DG_COMPUTER) {
        evlog("dongle: a computer is on the USB-C socket, waiting until it is unplugged");
        state(DG_COMPUTER);
      }
    } else quiet++;
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  bool host = false;
  int64_t until = 0;  // looking until then
  s_retry = true;
  int looks = 0;
  for (;;) {
    if (host) pump(100); else vTaskDelay(pdMS_TO_TICKS(100));
    const int64_t ms = esp_timer_get_time() / 1000;
    if (!s_dev && !s_out5 && ms > until + 60000 && (s_i.state == DG_NONE || s_i.state == DG_FED || s_i.state == DG_PHONE)) {  // it may have been put in later
      until = ms;
      looks++;
      s_retry = true;
    }
    s_hush = looks > 2;  // these looks do not fill the log
    if (s_retry) {
      s_retry = false;
      if (!s_dev) {
        if (!s_out5 && !may_feed()) state(DG_FED);
        else {
          if (!host && !(host = begin_host())) vTaskDelete(nullptr);
          state(DG_LOOKING);
          power(true);
          until = ms + 15000;
        }
      }
    }
    if (s_newAddr && !s_dev) {
      const uint8_t a = s_newAddr;
      s_newAddr = 0;
      s_seenAt = 0;
      vTaskDelay(pdMS_TO_TICKS(100));
      s_hush = false;
      looks = 0;
      if (open_dev(a)) {
        if (s_i.state == DG_ASKING) ask();
        if (s_i.state == DG_READY && !s_gone) {
          if (setup_radio()) run_link();
          else if (!s_gone) failed("the dongle was not set up", 0);
        }
        if (s_i.state == DG_READY && !s_gone && s_busOut) power(false);  // the look for outside power
        if (s_phNoDc) power(false);
        while (!s_gone) pump(100);
        close_dev();
        power(false);  // measure anew where the 5 V come from: DC may have come or gone
        evlog("dongle: unplugged");
        if (s_phNoDc) {}  // the words stay; a look every minute, or by the button
        else { s_retry = true; state(DG_LOOKING); }
        s_phNoDc = false;
      }
      until = esp_timer_get_time() / 1000 + 8000;
    } else if (!s_dev && s_out5 && s_seenAt && ms - s_seenAt > 5000) {  // seen, but it got stuck: once more, another configuration
      s_seenAt = 0;
      s_phTry = s_phTry + 1;
      evlog("USB: it got stuck, try %d", s_phTry + 1);
      power(false);
      if (s_phTry < 5) { vTaskDelay(pdMS_TO_TICKS(1500)); s_retry = true; }
      else { s_phTry = 0; state(DG_NONE); }
    } else if (!s_dev && s_out5 && ms > until) {
      power(false);
      if (s_i.state == DG_LOOKING) { state(DG_NONE); evlog("dongle: none found"); }
    }
  }
}
void dongle_begin(void (*say)(const char *)) {
  s_say = say;
  xTaskCreatePinnedToCore(task, "dongle", 12288, nullptr, 2, nullptr, 1);
}
void dongle_look(void) { s_retry = true; }
void dongle_info(dongle_info_t *o) {
  taskENTER_CRITICAL(&s_mux);
  *o = s_i;
  taskEXIT_CRITICAL(&s_mux);
}
void dongle_rest(bool on) { s_rest = on; }
void dongle_pair(bool on) { if (on) s_reqPair = true; else s_reqStop = true; }
uint32_t dongle_up(void) { return s_upBytes; }
void dongle_pick(int k) { s_reqPick = k; }
void dongle_answer(bool yes) { s_reqAnswer = yes ? 1 : 2; }
void dongle_forget(void) { s_reqForget = true; }
void dongle_bye(void) {
  if (!s_run) return;
  s_bye = true;
  vTaskDelay(pdMS_TO_TICKS(700));
}
esp_netif_t *dongle_netif(void) { return s_nifUp ? s_nif : pn_ip(nullptr) ? s_pnif : nullptr; }
void dongle_counts(uint32_t *all, uint32_t *none) { *all = s_pnAll; *none = s_pnNone; }
bool dongle_usb(void) { return s_i.state == DG_PHONE; }
bool dongle_bus_out(void) { return s_busOut; }
