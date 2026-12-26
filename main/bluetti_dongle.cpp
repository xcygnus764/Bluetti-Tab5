#include "bluetti_dongle.h"

#include "bluetti_ble.h"
#include "bluetti_relay.h"
#include "bluetti_web.h"
#include "bluetti_wifi.h"
#include "bt_le.h"
#include "ch_pick.h"
#include "bt_pan.h"
#include "bt_hfp.h"
#include "bt_sco.h"
#include "bluetti_voice.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <new>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_ip_addr.h"
#include "esp_pm.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mdns.h"
#include "nvs.h"
#include "usb/usb_helpers.h"
#include "usb/usb_host.h"

extern "C" void ui_event(int unit, const char *text, const char *src);

DRAM_ATTR static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static dongle_info_t s_i;
static volatile bool s_started = false;
static volatile bool s_reqPair = false, s_reqForget = false;
static volatile int s_reqPick = -1;
static volatile int s_reqAnswer = 0;  // 1 yes, 2 no
static volatile bool s_hfree = false;  // a hands-free device: only to call Siri
static volatile bool s_hello = false;  // just paired: greet once, so that the iPhone knows what we are
static volatile bool s_on = true;     // the iPhone's net over the dongle: on unless switched off
static volatile int64_t s_forceUntil = 0;
static volatile int s_phOrder = 0;  // the iPhone on the cable: 0 cable only, 1 its Wi-Fi first and the cable waits, 2 the cable first and the Wi-Fi waits
static volatile int s_varTest = -1, s_varKept = BV_QUIET;  // BV_...: how the link is run
static volatile bool s_leCalm = false, s_leStill = false;
static bt_link_t s_lk = {};
static volatile bool s_homeOff = false;  // the owner's choice
static volatile bool s_bye = false, s_leRest = false;
static volatile int s_calm = 0;           // speed test: 1 the phone's link rests, 2 it is cut, 3 the stations slower too
static volatile int64_t s_calmUntil = 0;
static volatile int s_sniffIv = 0, s_sniffErr = 0;
static volatile int64_t s_quietUntil = 0;  // speed test: neither the phone's link nor listening
static volatile int64_t s_pauseUntil = 0;
static PanCore *s_pan = nullptr;      // in PSRAM; only the dongle task touches it
static LeCore *s_le = nullptr;        // the BLE side, the same way
static volatile bool s_netOnly = false;  // an update start: the net alone, no units
static volatile bool s_leOn = true;  // BLUETTI over the dongle: on unless switched off
static bool s_run = false;            // the set-up is through: events go to s_pan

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

static void evlog(const char *fmt, ...) {
  char b[140];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof(b), fmt, ap);
  va_end(ap);
  ESP_LOGI("dongle", "%s", b);
  ui_event(-1, b, "");
}
template <typename F> static void put(F f) {
  taskENTER_CRITICAL(&s_mux);
  f(s_i);
  s_i.sig++;
  taskEXIT_CRITICAL(&s_mux);
}
static void state(dongle_state_t st) {
  if (s_i.state != st) put([&](dongle_info_t &i) { i.state = st; });
}
static void failed(const char *what, int code) {
  char t[sizeof(s_i.err)];  // no text formatting inside the critical section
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
  if (s_run) { s_pan->onEvent(e); s_le->onEvent(e); }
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
    if (s_run) { s_pan->onAcl(s_acl, l); s_le->onAcl(s_acl, l); }  // each takes its own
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
static struct Pend { uint8_t n, d[43]; } s_pq[24];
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
// ---------------- the sound link: isochronous transfers on the dongle's second interface ----------------
#define SCO_PK 30   // ms in one transfer
#define SCO_OUT 6
#define SCO_IN 4
extern const uint8_t siri8_start[] asm("_binary_siri_cmd8_bin_start");
extern const uint8_t siri8_end[] asm("_binary_siri_cmd8_bin_end");
extern const uint8_t siriOff_start[] asm("_binary_siri_off8_bin_start");
extern const uint8_t siriOff_end[] asm("_binary_siri_off8_bin_end");
extern const uint8_t siriRing_start[] asm("_binary_siri_ring8_bin_start");
extern const uint8_t siriRing_end[] asm("_binary_siri_ring8_bin_end");
static volatile bool s_ring = false;  // the last call was for a lost iPhone, not for its hotspot
static volatile bool s_sayOff = false, s_selfOff = false;  // "... off" instead of "... on"; by itself: never aloud
static ScoTalk s_sco;
static usb_transfer_t *s_scoT[SCO_OUT + SCO_IN];
static volatile int s_scoBusy = 0;
static volatile bool s_scoOn = false;
static uint8_t s_scoOutEp = 0, s_scoInEp = 0;
static int s_scoIf = -1;
static uint32_t s_scoSkip = 0;
static bool set_if(uint8_t ifn, uint8_t alt) {
  for (int k = 0; k < 25 && s_ctlBusy; k++) pump(20);
  if (s_ctlBusy || s_gone) return false;
  const uint8_t r[8] = {0x01, 0x0B, alt, 0, ifn, 0, 0, 0};
  memcpy(s_ctl->data_buffer, r, 8);
  s_ctl->device_handle = s_dev;
  s_ctl->bEndpointAddress = 0;
  s_ctl->callback = ctl_cb;
  s_ctl->num_bytes = 8;
  s_ctlOk = false;
  s_ctlBusy = true;
  if (usb_host_transfer_submit_control(s_cl, s_ctl) != ESP_OK) { s_ctlBusy = false; return false; }
  for (int k = 0; k < 25 && s_ctlBusy && !s_gone; k++) pump(20);
  return !s_ctlBusy && s_ctlOk;
}
static void sco_cb(usb_transfer_t *t) {
  s_scoBusy = s_scoBusy - 1;
  const bool in = t->bEndpointAddress & 0x80;
  for (int k = 0; k < t->num_isoc_packets; k++) {
    const usb_isoc_packet_desc_t &p = t->isoc_packet_desc[k];
    if (p.status != USB_TRANSFER_STATUS_COMPLETED) { if (s_scoOn) s_scoSkip++; }
    else if (in && p.actual_num_bytes > 0) s_sco.take(t->data_buffer + k * 17, p.actual_num_bytes);
  }
  if (!s_scoOn || s_gone || t->status != USB_TRANSFER_STATUS_COMPLETED) return;
  if (!in) s_sco.fill(t->data_buffer, SCO_PK * 17);
  if (usb_host_transfer_submit(t) == ESP_OK) s_scoBusy = s_scoBusy + 1;
}
static void sco_stop() {
  s_scoOn = false;
  if (s_scoIf < 0) return;
  if (!s_gone) {
    const uint8_t ep[2] = {s_scoOutEp, s_scoInEp};
    for (uint8_t x : ep) { usb_host_endpoint_halt(s_dev, x); usb_host_endpoint_flush(s_dev, x); }
  }
  for (int k = 0; k < 100 && s_scoBusy > 0; k++) pump(20);
  usb_host_interface_release(s_cl, s_dev, (uint8_t)s_scoIf);
  if (!s_gone) set_if((uint8_t)s_scoIf, 0);
  s_scoIf = -1;
}
static bool sco_start(uint16_t handle) {
  if (s_scoIf >= 0 || s_gone || !s_claimed) return false;
  const usb_config_desc_t *cd = nullptr;
  if (usb_host_get_active_config_descriptor(s_dev, &cd) != ESP_OK) return false;
  int alt = -1;
  const uint8_t ifn = s_ifn + 1;
  for (int a = 1; a < 8 && alt < 0; a++) {
    int off = 0;
    const usb_intf_desc_t *q = usb_parse_interface_descriptor(cd, ifn, a, &off);
    if (!q) break;
    s_scoOutEp = s_scoInEp = 0;
    for (int k = 0; k < q->bNumEndpoints; k++) {
      int o2 = off;
      const usb_ep_desc_t *ep = usb_parse_endpoint_descriptor_by_index(q, k, cd->wTotalLength, &o2);
      if (ep && (ep->bmAttributes & 3) == 1 && (ep->wMaxPacketSize & 0x7FF) == 17) (ep->bEndpointAddress & 0x80 ? s_scoInEp : s_scoOutEp) = ep->bEndpointAddress;
    }
    if (s_scoOutEp && s_scoInEp) alt = a;
  }
  if (alt < 0) { evlog("siri: the dongle has no fitting sound port"); return false; }
  for (int k = 0; k < SCO_OUT + SCO_IN; k++) {
    if (!s_scoT[k] && usb_host_transfer_alloc(SCO_PK * 17, SCO_PK, &s_scoT[k]) != ESP_OK) { s_scoT[k] = nullptr; evlog("siri: no memory for the sound"); return false; }
  }
  esp_err_t e = usb_host_interface_claim(s_cl, s_dev, ifn, (uint8_t)alt);
  if (e != ESP_OK) { evlog("siri: the sound port was not taken (%d)", e); return false; }
  s_scoIf = ifn;
  if (!set_if(ifn, (uint8_t)alt)) { evlog("siri: the sound port was not switched on"); sco_stop(); return false; }
  if (s_ring) s_sco.begin(handle, siriRing_start, (int)(siriRing_end - siriRing_start), 1000);
  else if (s_sayOff) s_sco.begin(handle, siriOff_start, (int)(siriOff_end - siriOff_start), 1000);
  else s_sco.begin(handle, siri8_start, (int)(siri8_end - siri8_start), 1000);
  s_scoSkip = 0;
  s_scoBusy = 0;
  s_scoOn = true;
  int ok = 0;
  for (int k = 0; k < SCO_OUT + SCO_IN; k++) {
    usb_transfer_t *t = s_scoT[k];
    t->device_handle = s_dev;
    t->bEndpointAddress = k < SCO_OUT ? s_scoOutEp : s_scoInEp;
    t->callback = sco_cb;
    t->context = nullptr;
    t->num_bytes = SCO_PK * 17;
    for (int p = 0; p < SCO_PK; p++) t->isoc_packet_desc[p].num_bytes = 17;
    if (k < SCO_OUT) s_sco.fill(t->data_buffer, SCO_PK * 17);
    e = usb_host_transfer_submit(t);
    if (e == ESP_OK) { s_scoBusy = s_scoBusy + 1; ok++; }
    else evlog("siri: sound transfer %d refused (%d)", k, e);
  }
  evlog("siri: sound port %d open, %d transfers run", alt, ok);
  if (!ok) { sco_stop(); return false; }
  return true;
}
static void close_dev() {
  if (!s_dev) return;
  s_run = false;
  sco_stop();
  s_claimed = false;  // the callbacks stop asking for more
  if (!s_gone) {
    const uint8_t ep[3] = {s_evEp, s_inEp, s_outEp};
    for (uint8_t x : ep) if (x) { usb_host_endpoint_halt(s_dev, x); usb_host_endpoint_flush(s_dev, x); }
  }
  for (int k = 0; k < 100 && (s_evBusy || s_ctlBusy || s_inBusy || s_outBusy); k++) pump(20);
  usb_host_interface_release(s_cl, s_dev, s_ifn);  // not claimed: an error, nothing else
  usb_host_device_close(s_cl, s_dev);
  s_dev = nullptr;
}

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
  if (vid == 0x05AC && (pid & 0xFF00) == 0x1200) {  // an iPhone: bluetti_iphone.h
    put([&](dongle_info_t &i) { i.state = DG_PHONE; i.phone = PH_TALK; i.vid = vid; i.pid = pid; i.pan = 0; i.pairing = i.ask = i.leUp = false; });
    s_evEp = s_inEp = s_outEp = 0;
    return true;
  }
  const uint8_t dcl = dd->bDeviceClass, icl = cd->bNumInterfaces;
  if (!in || !s_evEp || !s_inEp || !s_outEp || s_evMps < 1 || s_evMps > 64) {
    put([&](dongle_info_t &i) { i.state = DG_OTHER; i.vid = vid; i.pid = pid; });
    evlog("dongle: %04X:%04X on USB-A is no Bluetooth dongle (class %02X, %d interfaces)", vid, pid, dcl, icl);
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
  static const uint8_t HFCOD[3] = {0x08, 0x04, 0x20};  // sound, "hands-free"
  static const uint8_t COD[3] = {0x0C, 0x01, 0x2A};  // a computer, as a notebook says it: the iPhone lists those
  static const uint8_t ONE = 1;
  static const uint8_t PAGE[2] = {0x00, 0x20};       // call for 5 s
  static const uint8_t POLICY[2] = {0x05, 0x00};     // role switch and sniff allowed
  const bool hf = s_hfree;
  const uint8_t SCAN = hf ? 0 : 2;  // hands-free: the iPhone never links by itself, so its calls stay with it
  bool ok = set1("event mask", 0x0C01, MASK, 8) & set1("simple pairing", 0x0C56, &ONE, 1);
  if (!ok) return false;
  uint8_t big[248];
  memset(big, 0, sizeof(big));
  const char *me = bluetti_tab_name();
  const int ml = (int)strlen(me);
  memcpy(big, me, ml);
  set1("name", 0x0C13, big, 248);
  memset(big, 0, sizeof(big));
  const uint8_t PANU[4] = {3, 0x03, (uint8_t)(hf ? 0x1E : 0x15), 0x11};
  big[1] = (uint8_t)(ml + 1);
  big[2] = 0x09;
  memcpy(big + 3, me, ml);
  memcpy(big + 3 + ml, PANU, 4);
  set1("name in the answer", 0x0C52, big, 241);
  set1("class", 0x0C24, hf ? HFCOD : COD, 3);
  if (hf) evlog("dongle: a hands-free device for the iPhone, only to call Siri");
  set1("page time", 0x0C18, PAGE, 2);
  set1("link policy", 0x080F, POLICY, 2);
  static const uint8_t VOICE[2] = {0x60, 0x00};  // 16 bit from us, CVSD on the air
  set1("voice setting", 0x0C26, VOICE, 2);
  static const uint8_t LEMASK[8] = {0x1F, 0, 0, 0, 0, 0, 0, 0};
  if (s_i.le) set1("BLE events", 0x2001, LEMASK, 8);
  return set1("connectable", 0x0C1A, &SCAN, 1);
}
// ---------------- the network interface: lwIP <-> the link ----------------
static esp_netif_t *s_nif = nullptr;
static QueueHandle_t s_txq = nullptr;  // frames from lwIP, each its own block in PSRAM
struct TxF { uint8_t *d; int n; };
static bool s_nifUp = false, s_mdnsOn = false, s_mdnsBad = false;
static struct { esp_netif_driver_base_t base; } s_drv;
static uint32_t s_txN = 0, s_rxN = 0, s_rxB = 0;

static esp_err_t nif_tx(void *, void *buf, size_t len) {  // on lwIP's task
  if (!s_nifUp || len < 14 || len > 1514) return ESP_OK;
  TxF t = {(uint8_t *)heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), (int)len};
  if (!t.d) return ESP_ERR_NO_MEM;
  memcpy(t.d, buf, len);
  if (xQueueSend(s_txq, &t, 0) != pdTRUE) { heap_caps_free(t.d); return ESP_ERR_NO_MEM; }
  usb_host_client_unblock(s_cl);  // the dongle task may be waiting for USB
  return ESP_OK;
}
static esp_err_t nif_tx_wrap(void *h, void *buf, size_t len, void *) { return nif_tx(h, buf, len); }
static void nif_free(void *, void *buf) { heap_caps_free(buf); }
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
  if (proto != 0x0800 && proto != 0x0806) return;  // IPv4 only for now
  uint8_t *b = (uint8_t *)heap_caps_malloc(n + 14, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!b) return;
  memcpy(b, e, 14);
  memcpy(b + 14, d, n);
  s_rxN++;
  s_rxB += n;
  if (esp_netif_receive(s_nif, b, n + 14, b) != ESP_OK) { /* freed by the stack */ }
}
static void nif_dns() {
  if (bluetti_wifi_real()) {
    char g[16];
    snprintf(g, sizeof(g), "%d.%d.%d.%d", s_pan->gw[0], s_pan->gw[1], s_pan->gw[2], s_pan->gw[3]);
    bluetti_wifi_dns(g);
    return;
  }
  esp_netif_dns_info_t dns = {};
  dns.ip.type = ESP_IPADDR_TYPE_V4;
  memcpy(&dns.ip.u_addr.ip4.addr, s_pan->gw, 4);
  esp_netif_set_dns_info(s_nif, ESP_NETIF_DNS_MAIN, &dns);
}
static bool nif_up() {
  if (!s_txq) s_txq = xQueueCreate(24, sizeof(TxF));
  if (!s_txq) return false;
  if (!s_nif) {
    esp_netif_inherent_config_t ic = ESP_NETIF_INHERENT_DEFAULT_ETH();
    ic.if_key = "BT_PAN";
    ic.if_desc = "btpan";
    ic.get_ip_event = 100;  // numbers nobody listens to: as "Ethernet got an address" mDNS set up a port that is not there
    ic.lost_ip_event = 101;  // (0 would be "the Wi-Fi got an address")
    ic.route_prio = 40;  // below the Wi-Fi (100): used when that is not there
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
  nif_dns();
  char t[16];
  snprintf(t, sizeof(t), "%d.%d.%d.%d", s_pan->ip[0], s_pan->ip[1], s_pan->ip[2], s_pan->ip[3]);
  bluetti_wifi_bt_net(t);
  s_txN = s_rxN = 0;
  evlog("dongle: network over Bluetooth up, ip %s", t);
  return true;
}
static void nif_down() {
  if (!s_nifUp) return;
  s_nifUp = false;
  bluetti_wifi_bt_net(nullptr);
  esp_netif_action_disconnected(s_nif, nullptr, 0, nullptr);
  esp_netif_action_stop(s_nif, nullptr, 0, nullptr);
  s_mdnsOn = false;
  TxF t;
  while (xQueueReceive(s_txq, &t, 0) == pdTRUE) heap_caps_free(t.d);
  evlog("dongle: network over Bluetooth down (%u frames out, %u in)", (unsigned)s_txN, (unsigned)s_rxN);
}
static void nif_pump() {  // frames from lwIP to the link, as far as there is room
  static TxF t = {nullptr, 0};
  if (!s_nifUp && t.d) { heap_caps_free(t.d); t.d = nullptr; }
  while (s_nifUp) {
    if (!t.d && xQueueReceive(s_txq, &t, 0) != pdTRUE) return;
    if (!s_pan->sendFrame(t.d, t.n)) return;
    heap_caps_free(t.d);
    t.d = nullptr;
    s_txN++;
  }
}

// ---------------- BLUETTI units over the dongle's BLE ----------------
// The dongle stands in for the CoreS3 sub unit (bluetti_relay_alt): the same
// frames, only not over a cable. Two queues: the Tab5's tasks -> the dongle task,
// and the dongle task -> a slow task of its own (the key exchange takes a while
// and must hold up neither the USB traffic nor the touch screen).
struct Fr { uint8_t type, ch; uint16_t n; uint8_t d[]; };
static QueueHandle_t s_leTx = nullptr, s_leRx = nullptr;
static const uint8_t F_UP = 0x01, F_DOWN = 0x02;
static bool fr_put(QueueHandle_t q, uint8_t type, uint8_t ch, const uint8_t *d, size_t n) {
  if (!q || n > relay::MAX_PAYLOAD) return false;
  Fr *f = (Fr *)heap_caps_malloc(sizeof(Fr) + n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!f) return false;
  f->type = type;
  f->ch = ch;
  f->n = (uint16_t)n;
  if (n) memcpy(f->d, d, n);
  if (xQueueSend(q, &f, 0) != pdTRUE) { heap_caps_free(f); return false; }
  return true;
}
static bool le_send(uint8_t type, uint8_t ch, const uint8_t *d, size_t n) {  // any task
  if (!s_run || !fr_put(s_leTx, type, ch, d, n)) return false;
  usb_host_client_unblock(s_cl);
  return true;
}
static void le_task(void *) {
  Fr *f;
  for (;;) {
    if (xQueueReceive(s_leRx, &f, portMAX_DELAY) != pdTRUE) continue;
    if (f->type == F_UP) {
      if (!bluetti_relay_alt(le_send, LeCore::MAXL)) evlog("dongle: a CoreS3 is there, no BLUETTI over the dongle");
    } else if (f->type == F_DOWN) bluetti_relay_alt(nullptr, 0);
    else bluetti_relay_alt_frame(f->type, f->ch, f->d, f->n);
    heap_caps_free(f);
  }
}
static uint32_t s_leMine = 0;     // adverts of BLUETTI stations
static void le_adv(const uint8_t *mac, uint8_t type, int rssi, const uint8_t *d, int n) {
  char name[32];
  int inUse;
  uint16_t dev;
  bluetti_ble_remote_heard(mac, type, rssi, d, n);
  if (!bluetti_ble_adv_check(d, n, name, sizeof(name), &inUse, &dev)) return;
  s_leMine++;
  // each station once a second is enough (a report with a name goes through at once)
  static struct { uint8_t mac[6]; int64_t at[2]; } T[24];
  const int64_t now = esp_timer_get_time();
  int k = -1, old = 0;
  for (int i = 0; i < 24 && k < 0; i++) {
    if (!memcmp(T[i].mac, mac, 6)) k = i;
    if (T[i].at[0] + T[i].at[1] < T[old].at[0] + T[old].at[1]) old = i;
  }
  if (k < 0) { k = old; memset(&T[k], 0, sizeof(T[k])); memcpy(T[k].mac, mac, 6); }
  int64_t &at = T[k].at[name[0] ? 1 : 0];
  if (at && now - at < 1000000) return;
  at = now;
  uint8_t b[11 + 32];
  memcpy(b, mac, 6);
  b[6] = type;
  b[7] = (uint8_t)(int8_t)rssi;
  b[8] = (uint8_t)(int8_t)inUse;
  b[9] = (uint8_t)dev;
  b[10] = (uint8_t)(dev >> 8);
  const size_t l = strlen(name);
  memcpy(b + 11, name, l);
  if (uxQueueMessagesWaiting(s_leRx) < 40) fr_put(s_leRx, relay::R_ADV, 0, b, 11 + l);
}
static bool s_deaf = false;        // for the screen
static bool s_again = false;       // set the dongle up from the start
static void le_watch(int64_t ms, bool on) {  // how listening goes, for the log
  static int64_t onAt = 0;
  static int told = 0, resets = 0;
  static uint32_t a0 = 0, m0 = 0;
  LeCore &e = *s_le;
  if (!on) { onAt = 0; return; }
  if (!onAt) { onAt = ms; told = 0; a0 = e.advs; m0 = s_leMine; return; }
  static const int AT[3] = {10000, 60000, 600000};
  if (told < 3 && ms - onAt > AT[told]) {
    told++;
    evlog("dongle: BLE after %d s: %u adverts heard, %u of BLUETTI, %d links, deaf %d, refused %d", (int)((ms - onAt) / 1000),
          (unsigned)(e.advs - a0), (unsigned)(s_leMine - m0), e.links(), e.deaf, e.scanErr);
  }
  if (e.advs && !e.deaf) resets = 0;
  s_deaf = resets >= 2 && e.deaf >= 2;
  if (e.deaf >= 2 && resets < 2 && !e.busy() && s_pan->st == PAN_IDLE && !s_pan->pairing) {
    resets++;
    a0 = 0;  // the count starts anew with it
    s_again = true;
    evlog("dongle: hears nothing at all - setting it up again (%d)", resets);
  }
}
static void le_pump(int64_t ms, bool on) {
  static bool up = false;
  static int max = 0;
  LeCore &e = *s_le;
  Fr *f;
  while (xQueueReceive(s_leTx, &f, 0) == pdTRUE) {
    if (s_run) e.frame(f->type, f->ch, f->d, f->n);
    heap_caps_free(f);
  }
  if (on != up && fr_put(s_leRx, on ? F_UP : F_DOWN, 0, nullptr, 0)) {
    up = on;
    max = LeCore::MAXL;
    if (!on && s_run) for (int c = 0; c < LeCore::MAXL; c++) e.frame(relay::H_DISCONNECT, (uint8_t)c, nullptr, 0);
    evlog("dongle: BLUETTI over the dongle %s", on ? "on" : "off");
  }
  if (!s_run) return;
  e.setOn(on && !s_bye && !s_leRest && ms >= s_quietUntil && !s_leStill);
  e.setCalm(s_leCalm || (ms < s_calmUntil && s_calm == 3));
  e.tick(ms);
  if (up && e.limit != max) { max = e.limit; bluetti_relay_alt_max(max); }
}

// Siri as a headset's button calls it: only linked for those seconds (bt_hfp.h)
static HfpCore s_hf;
static volatile int s_awayN = 0;  // tries in a row by itself without the iPhone near
static bool away_hush() { return s_awayN >= 2 && s_awayN % 180; }  // the log keeps the first two and then one an hour
static volatile bool s_selfWait = false;  // only looks whether the iPhone is near, by itself: a wish by hand goes first
static volatile int64_t s_siriUntil = 0;  // asked for: waits that long for the iPhone's link
static volatile int s_siriSt = 0;         // 0 nothing, 1 waits for the link, 2 on it, 3 called, 4 did not work
static volatile int s_scoErr = 0;
static volatile bool s_scoEnd = false;
static bool s_mute = false;  // it could not be asked at all
static volatile bool s_keep = false;     // between the first and the second try: still busy
static bool s_second = false;
static bool s_noSnd = false;             // Siri came, but its sound went to another hands-free device (the car)
static volatile bool s_elsewhere = false;  // ... and the second try went the same way
static void siri_aloud() {
  // A hands-free device: the car audio has the iPhone's sound then. From the speaker it only disturbed
  // and Siri heard nothing of it (nonchan 2026-12-26).
  if (s_hfree) { s_mute = s_noSnd = true; s_keep = !s_second; evlog("siri: its sound goes to another device (car audio?)"); s_hf.stop(); return; }
  if (s_selfOff) { s_mute = true; evlog("siri: no sound link, not asked aloud"); }
  else bluetti_voice_ask(s_sayOff);
}
static void siri_step(PanCore &c, int64_t ms) {
  static bool was = false;
  static int ph = 0, tries = 0;  // ph: 0 nothing, 1 the iPhone may open the sound link, 2 and 3 we ask for it, 4 it is there, 5 we talk, 9 no more to do
  static int64_t at = 0;
  c.setHold(s_siriUntil || s_hf.busy());
  c.scoTake = s_hf.st >= HfpCore::SIRI;
  if (s_siriUntil && !s_hf.busy()) {
    if ((c.st == PAN_UP && ms - c.upSince > 1500) || c.sideReady()) {
      s_siriSt = 2;
      s_selfWait = false;
      s_siriUntil = 0;
      c.scoYes = true;
      s_scoErr = 0;
      s_scoEnd = false;
      ph = 0;
      s_noSnd = s_mute = false;
      s_hf.waitMs = s_second ? 6000 : 1500;  // the iPhone gives its sound to the newest device, but not at once
      if (s_awayN) evlog("siri: the iPhone is near again, after %d tries without it", s_awayN);
      s_awayN = 0;
      evlog("siri: pressing the button over Bluetooth, %s", c.st == PAN_UP ? "beside the net" : "without the net");
      s_hf.start(ms, !s_hello);
      s_hello = false;
      was = true;
    } else if (ms > s_siriUntil) {
      s_siriUntil = 0;
      s_siriSt = s_hello ? 0 : 5;
      s_second = false;
      s_hello = false;
      tries = 0;
      if (!away_hush()) evlog("siri: no Bluetooth link to the iPhone (step %d, %d)%s", (int)c.st, c.lastErr, s_awayN ? ", looked for on and on" : "");
      s_awayN = s_awayN + 1;
    }
  }
  if (!c.linked() && s_hf.busy()) s_hf.lost();
  s_hf.tick(ms);
  if (s_hf.busy() && s_hf.result == 1 && s_siriSt == 2) {  // Siri is there; the search for the iPhone's Wi-Fi begins now
    s_siriSt = 3;
    tries = 0;
    ph = 1;
    at = ms;
    if (!s_sayOff && !s_ring) bluetti_voice_mark();
  }
  if (s_hf.busy() && ph >= 1 && ph <= 3) {
    if (s_hf.audio) ph = 4;
    else if (ph == 1 ? ms - at > 1000 : s_scoErr || ms - at > 4000) {
      s_scoErr = 0;
      at = ms;
      if (ph < 3) {
        evlog("siri: asking for the sound link (%d)", ph);
        c.scoOpen(ph - 1);
        ph++;
      } else {  // it listens with its own microphone: the speaker
        ph = 9;
        siri_aloud();
      }
    }
  }
  if (ph == 4) {
    ph = 5;
    if (c.scoHandle() == 0xFFFF || !sco_start(c.scoHandle())) { ph = 9; c.scoShut(); siri_aloud(); }
  }
  if (ph == 5) {
    static bool told = false;
    if (!s_sco.said()) told = false;
    else if (!told) { told = true; evlog("siri: asked over Bluetooth: %s", s_ring ? "a timer, to find the iPhone" : s_sayOff ? "hotspot off" : "hotspot on"); if (!s_sayOff && !s_ring) bluetti_voice_mark(); }
    if (s_scoEnd || !s_hf.busy()) {
      ph = 9;
      sco_stop();
      evlog("siri: sound out %u, in %u packets, lost %u, out of step %u, its voice: %d packets, loudest %d", (unsigned)s_sco.outN, (unsigned)s_sco.inN,
            (unsigned)s_scoSkip, (unsigned)s_sco.bad, s_sco.loud, s_sco.peak);
    }
  }
  if (was && !s_hf.busy()) {
    was = false;
    ph = 0;
    c.scoShut();
    c.scoYes = false;
    s_siriSt = s_hf.result == 1 && !s_mute ? 3 : s_hf.result == 2 ? 0 : s_hf.result == -12 ? 6 : 4;
    evlog("siri: over, result %d, sound link %s", s_hf.result, s_hf.audio ? "came" : "did not come");
    const char *t = s_hf.trace;
    for (int k = 0, l = (int)strlen(t); k < l; k += 110) evlog("siri: frames %.110s", t + k);
    if (s_hf.result == -3 && tries < 2) {  // the link broke before Siri was there: once more
      tries++;
      s_siriSt = 1;
      s_siriUntil = ms + 20000;
    } else if (s_noSnd && !s_second) {  // linked anew and longer before Siri is called
      s_second = true;
      s_siriSt = 1;
      s_siriUntil = ms + 20000;
      evlog("siri: once more, linked 6 s before");
    } else {
      tries = 0;
      s_elsewhere = s_noSnd;
      s_second = false;
    }
    s_keep = false;
  }
}
void bluetti_dongle_siri(bool byItself, bool off) {
  if (bluetti_dongle_siri_busy()) return;
  s_ring = false;
  if (!byItself) s_awayN = 0;
  s_selfWait = byItself && !off;
  s_sayOff = off;
  s_selfOff = byItself && (off || (s_hfree && bluetti_voice_quiet()));  // over Bluetooth at any hour, from the speaker not at night
  s_mute = false;
  s_elsewhere = false;
  s_siriSt = 1;
  s_hello = false;
  s_siriUntil = esp_timer_get_time() / 1000 + (byItself && s_hfree ? 15000 : 40000);
  if (!s_hfree && s_i.pan != PAN_UP) bluetti_dongle_now();
}
bool bluetti_dongle_siri_busy(void) { return (s_siriUntil && !s_selfWait) || s_hf.busy() || s_keep; }
bool bluetti_dongle_siri_elsewhere(void) { return s_elsewhere; }
int bluetti_dongle_siri_shown(void) { const int s = bluetti_dongle_siri_state(); return s == 1 && s_selfWait && s_awayN ? 5 : s; }
int bluetti_dongle_siri_state(void) { return s_ring ? 0 : s_siriSt; }
int bluetti_dongle_ring_state(void) { return s_ring ? s_siriSt : 0; }
void bluetti_dongle_ring(void) {
  if (bluetti_dongle_siri_busy()) return;
  bluetti_dongle_siri(false, false);
  s_ring = true;
  s_selfOff = true;  // never from the speaker: it would only call the hotspot
}

static volatile bool s_prReq = false, s_prKnown = false;
static volatile int s_prRes = 3;
static void probe_known(bool on) {
  if (s_prKnown == on) return;
  s_prKnown = on;
  nvs_handle_t h;
  if (nvs_open("dongle", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_i32(h, "prknown", on ? 1 : 0);
  nvs_commit(h);
  nvs_close(h);
}
static void probe_step(PanCore &c, int64_t ms) {
  static int64_t t0 = 0;
  const bool siri = s_siriUntil || s_hf.busy();
  if (s_prReq && !c.probe && !siri && c.st == PAN_IDLE && !c.pairing) {
    s_prReq = false;
    t0 = ms;
    c.setProbe(true);
  }
  if (!c.probe) return;
  int r = 0;
  if (siri || c.pairing || !c.noNet) r = 3;
  else if (c.st == PAN_UP && c.ip[0]) r = 1;
  else if (c.st == PAN_IDLE && c.lastErr == 0x2FFF && c.ups > PanCore::CLOSES) r = 2;
  else if ((c.st == PAN_IDLE && c.lastErr >= 0x1000 && c.lastErr != 0x3000) || ms - t0 > 45000) r = 3;
  if (!r) return;
  evlog("sharing check: over Bluetooth %s (closed %d times, %d s, error %d)", r == 1 ? "the net was given" : r == 2 ? "the net was refused every time" : "no clear answer",
        r == 1 ? c.ups - 1 : c.ups, (int)((ms - t0) / 1000), c.lastErr);
  if (r == 1) probe_known(true);
  c.setProbe(false);
  s_prRes = r;
}
bool bluetti_dongle_probe(void) {
  if (!bluetti_dongle_hfree_ready()) { s_prRes = 3; return false; }
  s_prRes = 0;
  s_prReq = true;
  return true;
}
int bluetti_dongle_probe_result(void) { return s_run ? (int)s_prRes : 3; }
bool bluetti_dongle_probe_known(void) { return s_prKnown; }

static void run_link() {
  PanCore &c = *s_pan;
  c.reset();
  c.aclLen = s_i.aclLen;
  c.aclNum = s_i.aclNum;
  LeCore &le = *s_le;
  le.aclLen = s_i.leLen;
  le.aclNum = s_i.leNum;
  if (!le.aclLen || !le.aclNum) {  // one lot of buffers for both sides: share it
    le.aclLen = s_i.aclLen < 27 ? 27 : s_i.aclLen;
    le.aclNum = s_i.aclNum > 3 ? s_i.aclNum / 2 : 1;
    c.aclNum = s_i.aclNum > 1 ? s_i.aclNum - le.aclNum : 1;
  }
  c.credits = c.aclNum;
  le.reset();
  for (int k = 0; k < 6; k++) c.own[k] = s_i.mac[5 - k];
  c.extReady = [](uint16_t p) { s_hf.ready(p); };
  c.extData = [](uint16_t p, const uint8_t *d, int n) { s_hf.data(p, d, n); };
  c.extClosed = [](uint16_t p) { s_hf.closed(p); };
  c.onSco = [](int st, uint16_t, uint8_t air) {
    if (st == 0) s_hf.audio = true; else if (st > 0) s_scoErr = st; else s_scoEnd = true;
    if (st < 0) evlog("siri: the sound link ended"); else evlog("siri: sound link, status %d, coding %d", st, air);
  };
  s_hf.open = [](uint16_t p) { return s_pan->extOpen(p); };
  s_hf.send = [](uint16_t p, const uint8_t *d, int n) { s_pan->extSend(p, d, n); };
  s_hf.shut = [](uint16_t p) { s_pan->extShut(p); };
  s_hf.log = [](const char *w, int v) { evlog("siri: %s (%d)", w, v); };
  c.scoYes = false;
  c.noNet = s_hfree;
  s_run = true;
  s_reqPair = s_reqForget = false;
  s_reqAnswer = 0;
  s_reqPick = -1;
  unsigned phSig = 0;
  bool hadLink = false;
  int64_t dnsAt = 0;
  uint8_t nifIp[4] = {0};
  s_pan->onFrame = nif_rx;
  int64_t pairEnd = 0, at = 0;
  s_again = false;
  int apartFrom = -1;
  int64_t apartAt = 0, loadAt = 0, busyTill = 0;
  uint32_t loadB = s_rxB;
  int asks = 0, lastVar = 0;
  while (!s_gone && !s_again) {
    pump(20);
    ctl_send();
    const int64_t ms = esp_timer_get_time() / 1000;
    // the way the link is run: chosen by the test, only while the net goes over it
    const int var = s_varTest >= 0 ? (int)s_varTest : bluetti_net_is_bt() ? (int)s_varKept : 0;
    if (ms - loadAt >= 1000) {
      if (s_rxB - loadB > 6000) busyTill = ms + 10000;  // something is being loaded
      loadB = s_rxB;
      loadAt = ms;
      if (++asks % 3 == 0) c.askLink();
      s_lk = {c.st == PAN_UP, c.role, c.rssi, c.lq, c.ptype, c.sniffIv};
    }
    const bool load = s_varTest >= 0 || ms < busyTill;
    s_leCalm = s_leStill = var >= BV_QUIET && load;  // the BLUETTI units slower, and no looking for more of them meanwhile
    if (ms - apartAt > (var == lastVar ? 3000 : 0)) {
      lastVar = var;  // Bluetooth keeps off the channel the Tab5's Wi-Fi is on
      apartAt = ms;
      const int w = var == BV_ALLCH ? 0 : bluetti_wifi_channel();
      if (w != apartFrom) {
        uint8_t mp[10], lm[5];
        ch_bt_map(w, mp);
        ch_le_map(w, lm);
        send_cmd(0x0C3F, mp, 10);
        if (s_i.le) send_cmd(0x2014, lm, 5);
        apartFrom = w;
        evlog("dongle: keeps off Wi-Fi channel %d", w);
      }
    }
    if (s_reqPair) {
      s_reqPair = false;
      c.setWant(false);
      c.setPairing(true);
      pairEnd = ms + 120000;
      evlog("dongle: pairing open");
    }
    if (c.pairing && ms > pairEnd && c.st == PAN_IDLE) c.setPairing(false);
    if (s_reqPick >= 0) { c.pick(s_reqPick); s_reqPick = -1; }
    if (s_reqAnswer) { c.answer(s_reqAnswer == 1); s_reqAnswer = 0; }
    if (s_reqForget) {
      s_reqForget = false;
      c.setWant(false);
      c.have = c.keyLost = false;
      probe_known(false);
      save_all();
      evlog("dongle: iPhone forgotten");
    }
    const int calm = ms < s_calmUntil ? (int)s_calm : 0;
    c.setSniff(calm == 1 && bluetti_wifi_real());
    c.tick(ms);
    siri_step(c, ms);
    probe_step(c, ms);
    s_sniffIv = c.st == PAN_UP ? c.sniffIv : -1;
    s_sniffErr = c.sniffErr;
    c.kick();
    le_pump(ms, s_leOn && !s_netOnly && s_i.le);
    le_watch(ms, s_leOn && !s_netOnly && s_i.le && !s_bye);
    {
      const bool net = c.st == PAN_UP && c.ip[0] && !c.noNet;
      if (s_nifUp && (!net || memcmp(nifIp, c.ip, 4))) nif_down();
      if (net && !s_nifUp && ms >= dnsAt) {
        memcpy(nifIp, c.ip, 4);
        if (!nif_up()) { evlog("dongle: network not started"); dnsAt = ms + 10000; }
      }
      nif_pump();
      if (s_nifUp && ms >= dnsAt) {
        dnsAt = ms + 5000;
        nif_dns();  // the Wi-Fi may have left its own behind
        if (!s_mdnsOn) {                      // bluetti.local for the iPhone, once the web page is up
          esp_err_t e = mdns_register_netif(s_nif);
          if (e == ESP_OK || (e == ESP_ERR_INVALID_STATE && mdns_netif_action(s_nif, MDNS_EVENT_ENABLE_IP4) == ESP_OK)) {
            mdns_netif_action(s_nif, (mdns_event_actions_t)(MDNS_EVENT_ENABLE_IP4 | MDNS_EVENT_ANNOUNCE_IP4));
            s_mdnsOn = true;
            esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");  // say the name on the Wi-Fi again too
            if (sta && bluetti_wifi_real()) mdns_netif_action(sta, MDNS_EVENT_ANNOUNCE_IP4);
            evlog("dongle: %s.local is told over Bluetooth too", bluetti_web_host());
          } else if (!s_mdnsBad && bluetti_web_host()[0]) {
            s_mdnsBad = true;
            evlog("dongle: the .local name is not told over Bluetooth (%s)", esp_err_to_name(e));
          }
        }
      }
    }
    if (ms - at < 300) continue;
    at = ms;
    // On the home Wi-Fi the iPhone is left alone.
    const int wm = bluetti_wifi_mode();  // "phone only" / "phone first" / "hybrid": the iPhone also at home
    // The owner's choice for "multihoming" too: off once the home Wi-Fi has held for 20 s,
    // back at once when it is lost.
    static int64_t homeAt = 0;
    if (!bluetti_wifi_real() || bluetti_wifi_slot() != 0) homeAt = 0; else if (!homeAt) homeAt = ms;
    const bool mayRest = (wm != 1 && wm != 3 && wm != 5) || (wm == 5 && s_homeOff && homeAt && ms - homeAt > 20000);
    const bool home = mayRest && bluetti_wifi_real() && strncmp(bluetti_wifi_ip(), "172.20.10.", 10) != 0 && ms > s_forceUntil;
    if (s_bye) { c.setWant(false); continue; }
    if (s_hfree) { if (!c.pairing) c.setWant(c.have && (s_siriUntil || s_hf.busy() || c.probe)); }
    else if (!c.pairing) c.setWant((s_on || ms < s_forceUntil) && c.have && !home && ms >= s_pauseUntil && ms >= s_quietUntil && !(calm >= 2 && bluetti_wifi_real()));
    const bool linkNow = c.st != PAN_IDLE;
    const int up = c.st == PAN_UP ? (int)((ms - c.upSince) / 1000) : 0;
    const dongle_info_t &o = s_i;
    if (hadLink && !linkNow && s_pan->trace[0] && !away_hush()) {  // the story of the link that just ended, in two lines
      const char *t = s_pan->trace;
      const size_t l = strlen(t);
      evlog("dongle: %.110s", t);
      if (l > 110) evlog("dongle: %.110s", t + 110);
      if (l > 220) evlog("dongle: %.110s", t + 220);
    }
    hadLink = linkNow;
    if (phSig != c.phSig || memcmp(o.ip, c.ip, 4) || o.pan != c.st || o.panErr != c.lastErr || o.paired != c.have || o.pairing != c.pairing || o.ask != c.ask || o.number != c.number ||
        o.hfree != s_hfree || o.leOn != s_leOn || o.leUp != (s_leOn && !s_netOnly && o.le) || o.leLinks != le.links() || o.leMax != le.limit || o.leErr != le.scanErr || (o.leAdv > 0) != (le.advs > 0) || o.leDeaf != s_deaf ||
        o.keyLost != c.keyLost || o.home != home || o.on != s_on || o.homeOff != s_homeOff || o.upSec / 10 != up / 10)
      put([&](dongle_info_t &i) {
        i.leOn = s_leOn;
        i.hfree = s_hfree;
        i.leUp = s_leOn && !s_netOnly && i.le;
        i.leLinks = le.links();
        i.leMax = le.limit;
        i.leErr = le.scanErr;
        i.leAdv = le.advs;
        i.leDeaf = s_deaf;
        i.pan = c.st;
        i.panErr = c.lastErr;
        i.paired = c.have;
        i.pairing = c.pairing;
        i.ask = c.ask;
        i.number = c.number;
        i.keyLost = c.keyLost;
        i.home = home;
        i.on = s_on;
        i.homeOff = s_homeOff;
        i.upSec = up;
        i.nph = c.nph;
        for (int k = 0; k < c.nph; k++) memcpy(i.ph[k], c.ph[k].name, 32);
        i.answers = (int)c.pongs;
        i.lastUpSec = c.lastUpSec;
        memcpy(i.ip, c.ip, 4);
        memcpy(i.trace, c.trace, sizeof(i.trace));
      });
    phSig = c.phSig;
  }
  s_hf.lost();
  sco_stop();
  nif_down();
  s_run = false;
  le_pump(0, false);
}

#include "bluetti_iphone.h"
static void task(void *) {
  esp_pm_lock_handle_t pm = nullptr;  // steady bus clock while the dongle is in use
  esp_pm_lock_create(ESP_PM_APB_FREQ_MAX, 0, "dongle", &pm);
  uint8_t list[8];
  int n = 0;
  if (usb_host_device_addr_list_fill(8, list, &n) == ESP_OK && n > 0) s_newAddr = list[0];  // plugged in before
  state(DG_WAIT);
  evlog("dongle: looking on USB-A (%d devices there)", n);
  for (;;) {
    pump(100);
    if (s_newAddr && !s_dev) {
      const uint8_t a = s_newAddr;
      s_newAddr = 0;
      s_seenAt = 0;
      vTaskDelay(pdMS_TO_TICKS(100));
      if (open_dev(a)) {
        if (pm) esp_pm_lock_acquire(pm);
        if (s_i.state == DG_ASKING) ask();
        if (s_i.state == DG_PHONE) run_phone();
        if (s_i.state == DG_READY && !s_gone) {
          do {
            if (!setup_radio()) { if (!s_gone) failed("the dongle was not set up", 0); break; }
            run_link();
            if (s_gone) break;
            for (int k = 0; k < 50 && s_ctlBusy; k++) pump(20);
            s_pqh = s_pqt = 0;
            s_cmdOut = false;
            ask();  // resets it
          } while (s_i.state == DG_READY && !s_gone);
        }
        while (!s_gone) pump(100);
        close_dev();
        if (pm) esp_pm_lock_release(pm);
        evlog("dongle: unplugged");
        state(DG_WAIT);
      }
    } else if (!s_dev && s_seenAt && esp_timer_get_time() / 1000 - s_seenAt > 5000 && s_phTry < 4) {
      s_seenAt = 0;  // an iPhone told its name and got stuck: the port anew, another configuration
      s_phTry = s_phTry + 1;
      evlog("iPhone: got stuck, try %d", s_phTry + 1);
      usb_host_lib_set_root_port_power(false);
      vTaskDelay(pdMS_TO_TICKS(1000));
      usb_host_lib_set_root_port_power(true);
    } else if (s_i.state == DG_OTHER) {  // that other device may be gone by now
      if (usb_host_device_addr_list_fill(8, list, &n) == ESP_OK && n == 0) state(DG_WAIT);
    }
  }
}

static void load_on() {
  nvs_handle_t h;
  int32_t v = 0;
  if (nvs_open("dongle", NVS_READONLY, &h) != ESP_OK) return;
  if (nvs_get_i32(h, "on", &v) == ESP_OK) s_on = v == 1;
  if (nvs_get_i32(h, "ble", &v) == ESP_OK) s_leOn = v == 1;
  if (nvs_get_i32(h, "prknown", &v) == ESP_OK) s_prKnown = v == 1;
  if (nvs_get_i32(h, "hfree", &v) == ESP_OK) s_hfree = v == 1;
  if (nvs_get_i32(h, "hoff", &v) == ESP_OK) s_homeOff = v == 1;
  if (nvs_get_i32(h, "btway", &v) == ESP_OK && v >= 0 && v < BV_N) s_varKept = v;
  if (nvs_get_i32(h, "phwf", &v) == ESP_OK && v >= 0 && v <= 2) s_phOrder = v;
  nvs_close(h);
}
static void nousb(esp_err_t e) {
  char t[sizeof(s_i.err)];
  snprintf(t, sizeof(t), "%s", esp_err_to_name(e));
  put([&](dongle_info_t &i) { i.state = DG_NOUSB; memcpy(i.err, t, sizeof(t)); });
}
void bluetti_dongle_start(void) {
  if (s_started) return;
  s_i.rom = -1;
  if (!s_pan) {
    const uint32_t caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    void *m = heap_caps_calloc(1, sizeof(PanCore), caps);
    if (!s_acl) s_acl = (uint8_t *)heap_caps_malloc(ACL_BUF, caps);
    void *m2 = heap_caps_calloc(1, sizeof(LeCore), caps);
    if (!s_leTx) s_leTx = xQueueCreate(32, sizeof(Fr *));
    if (!s_leRx) s_leRx = xQueueCreate(64, sizeof(Fr *));
    if (!m || !m2 || !s_acl || !s_leTx || !s_leRx) { heap_caps_free(m); heap_caps_free(m2); return; }
    s_le = new (m2) LeCore();
    s_le->sendCmd = send_cmd;
    s_le->sendAcl = send_acl;
    s_le->emit = [](uint8_t t, uint8_t ch, const uint8_t *d, int n) { fr_put(s_leRx, t, ch, d, n); };
    s_le->adv = le_adv;
    s_le->log = [](const char *w, int ch, int v) { evlog("dongle: BLE %d: %s (%d)", ch, w, v); };
    s_pan = new (m) PanCore();
    s_pan->sendCmd = send_cmd;
    s_pan->sendAcl = send_acl;
    s_pan->saveKey = [](const uint8_t *, const uint8_t *) {
      save_all();
      probe_known(false);  // a new pairing: it has shown nothing yet
      if (s_hfree) { s_hello = true; s_selfWait = false; s_siriUntil = esp_timer_get_time() / 1000 + 20000; return; }
      bluetti_dongle_now();  // show at once that it links, also at home
    };
    s_pan->log = [](const char *w, int v) { if (!away_hush()) evlog("dongle: %s (%d)", w, v); };
    load_all();
    load_on();
  }
  usb_host_client_config_t c = {};
  c.is_synchronous = false;
  c.max_num_event_msg = 5;
  c.async.client_event_callback = client_cb;
  esp_err_t e = usb_host_client_register(&c, &s_cl);
  if (e != ESP_OK) {  // the USB port never started: try again the next time the screen opens
    nousb(e);
    return;
  }
  if (!s_ctl) e = usb_host_transfer_alloc(8 + 3 + 255, 0, &s_ctl);
  if (e == ESP_OK && !s_ev) e = usb_host_transfer_alloc(64, 0, &s_ev);
  if (e == ESP_OK && !s_in) e = usb_host_transfer_alloc(IN_LEN, 0, &s_in);
  if (e == ESP_OK && !s_out) e = usb_host_transfer_alloc(IN_LEN, 0, &s_out);
  if (e != ESP_OK) {
    usb_host_client_deregister(s_cl);
    nousb(e);
    return;
  }
  s_started = true;
  xTaskCreateWithCaps(le_task, "dongle_ble", 8192, nullptr, 1, nullptr, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  xTaskCreateWithCaps(task, "dongle", 16384, nullptr, 2, nullptr, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
void bluetti_dongle_boot(void) {
  load_on();
  if (!s_on && !s_leOn && !s_hfree) return;
  // At once (the BLUETTI units wait for it). Only when the last start did not live 40 s it is
  // late: should the dongle ever crash the Tab5, there is time to switch it off.
  xTaskCreateWithCaps([](void *) {
    auto mark = [](int v) -> int {  // v < 0: read
      nvs_handle_t h;
      int32_t o = 0;
      if (nvs_open("dongle", NVS_READWRITE, &h) != ESP_OK) return 0;
      nvs_get_i32(h, "starting", &o);
      if (v >= 0 && o != v) { nvs_set_i32(h, "starting", v); nvs_commit(h); }
      nvs_close(h);
      return (int)o;
    };
    const bool careful = mark(-1) == 1;
    mark(1);
    if (careful) evlog("dongle: the last start was cut short - 12 s later this time");
    vTaskDelay(pdMS_TO_TICKS(careful ? 12000 : 500));
    bluetti_dongle_start();
    vTaskDelay(pdMS_TO_TICKS(40000));
    mark(0);
    vTaskDeleteWithCaps(nullptr);
  }, "dongle_boot", 4096, nullptr, 1, nullptr, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
bool bluetti_dongle_start_net(void) {  // the update start found no Wi-Fi: the iPhone over Bluetooth, if it is set up
  load_on();
  if (!s_on || s_hfree) return false;
  s_netOnly = true;
  bluetti_dongle_start();
  bluetti_dongle_now();
  return true;
}
void bluetti_dongle_bye(void) {
  if (!s_run) return;
  s_bye = true;
  vTaskDelay(pdMS_TO_TICKS(700));
}
bool bluetti_dongle_is_on(void) { return s_on; }
bool bluetti_dongle_le_is_on(void) { return s_leOn; }
void bluetti_dongle_set_on(bool on) {
  s_on = on;
  if (!on) s_forceUntil = 0;
  nvs_handle_t h;
  if (nvs_open("dongle", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_i32(h, "on", on ? 1 : 0);
  nvs_commit(h);
  nvs_close(h);
}
void bluetti_dongle_set_home_off(bool on) {
  s_homeOff = on;
  if (on) s_forceUntil = 0;
  evlog("dongle: off on the home Wi-Fi: %s", on ? "yes" : "no");
  nvs_handle_t h;
  if (nvs_open("dongle", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_i32(h, "hoff", on ? 1 : 0);
  nvs_commit(h);
  nvs_close(h);
}
void bluetti_dongle_var_test(int v) { s_varTest = v; }
int bluetti_dongle_var(void) { return s_varKept; }
void bluetti_dongle_var_keep(int v) {
  s_varKept = v;
  nvs_handle_t h;
  if (nvs_open("dongle", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_i32(h, "btway", v);
  nvs_commit(h);
  nvs_close(h);
}
void bluetti_dongle_link(bt_link_t *o) { *o = s_lk; }
int bluetti_dongle_phone_order(void) { return s_phOrder; }
esp_netif_t *bluetti_dongle_netif(void) { return bluetti_dongle_usb() ? s_pnif : s_nif; }
void bluetti_dongle_set_phone_order(int k) {
  s_phOrder = k = k < 0 || k > 2 ? 0 : k;
  evlog("iPhone: choice %s", k == 1 ? "its Wi-Fi first, the cable waits" : k == 2 ? "the cable first, its Wi-Fi waits" : "the cable only");
  nvs_handle_t h;
  if (nvs_open("dongle", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_i32(h, "phwf", k);
  nvs_commit(h);
  nvs_close(h);
}
bool bluetti_dongle_usb(void) { return s_i.state == DG_PHONE; }
void bluetti_dongle_phone_again(void) { s_phAgain = true; }
bool bluetti_dongle_way(void) { return bluetti_dongle_usb() ? s_pnUp : s_claimed && s_run && s_on && !s_hfree && s_i.paired; }
bool bluetti_dongle_hfree(void) { return s_hfree; }
bool bluetti_dongle_wakes(void) { return s_hfree && s_i.paired && bluetti_voice_auto() && bluetti_wifi_mode() != 0 && bluetti_wifi_saved(1)[0]; }
bool bluetti_dongle_hfree_ready(void) { return s_hfree && s_claimed && s_run && s_i.state == DG_READY && s_i.paired && !s_i.keyLost; }
void bluetti_dongle_set_hfree(bool on) {
  if (s_hfree == on) return;
  s_hfree = on;
  s_siriSt = 0;
  nvs_handle_t h;
  if (nvs_open("dongle", NVS_READWRITE, &h) == ESP_OK) {
    nvs_set_i32(h, "hfree", on ? 1 : 0);
    nvs_commit(h);
    nvs_close(h);
  }
  s_again = true;  // the dongle says anew what it is
}
void bluetti_dongle_scan_rest(bool on) { s_leRest = on; }
void bluetti_dongle_pause(int sec) { s_pauseUntil = sec ? esp_timer_get_time() / 1000 + sec * 1000 : 0; }
void bluetti_dongle_calm(int mode, int sec) {
  s_calm = mode;
  s_calmUntil = mode ? esp_timer_get_time() / 1000 + sec * 1000 : 0;
}
void bluetti_dongle_calm_text(char *o, int n) {
  if (!s_run) snprintf(o, n, "ドングルなし");
  else if (s_sniffIv < 0) snprintf(o, n, "BT 切断中");
  else if (s_sniffIv) snprintf(o, n, "BT 待機 %d ms ごと", s_sniffIv * 5 / 8);
  else if (s_sniffErr) snprintf(o, n, "BT 接続中（待機は断られた %d）", s_sniffErr);
  else snprintf(o, n, "BT 接続中");
}
void bluetti_dongle_quiet(int sec) { s_quietUntil = sec > 0 ? esp_timer_get_time() / 1000 + sec * 1000 : 0; }
bool bluetti_dongle_present(void) { return s_claimed; }
void bluetti_dongle_le_set_on(bool on) {
  s_leOn = on;
  nvs_handle_t h;
  if (nvs_open("dongle", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_i32(h, "ble", on ? 1 : 0);
  nvs_commit(h);
  nvs_close(h);
}
void bluetti_dongle_pair(void) { s_reqPair = true; }
void bluetti_dongle_pick(int k) { s_reqPick = k; }
void bluetti_dongle_answer(bool yes) { s_reqAnswer = yes ? 1 : 2; }
void bluetti_dongle_forget(void) { s_reqForget = true; }
void bluetti_dongle_now(void) { s_forceUntil = esp_timer_get_time() / 1000 + 900000; }
void bluetti_dongle_info(dongle_info_t *out) {
  taskENTER_CRITICAL(&s_mux);
  *out = s_i;
  taskEXIT_CRITICAL(&s_mux);
}
