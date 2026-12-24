// Part of bluetti_dongle.cpp: an iPhone on the USB-A jack instead of the Bluetooth dongle,
// for its USB tethering. First tried on the CoreS3 (relay-sticks3/main/iphone_link.h, 7 Mbps
// at 12 Mbps USB); here the jack does 480 Mbps. First "Trust this computer" (ph_mux.h,
// ph_cert.h, ph_tls.h), then the iPhone's own network interface: one Ethernet frame per
// transfer, 2 bytes in front of those from the iPhone.
#include "ph_cert.h"
#include "ph_mux.h"
#include "ph_tls.h"

static uint8_t s_netIf = 0xFF;
static volatile bool s_phAgain = false;
static bool is_iphone(uint16_t vid, uint16_t pid) { return vid == 0x05AC && (pid & 0xFF00) == 0x1200; }
static volatile int s_phTry = 0;        // configurations that did not work
static volatile int64_t s_seenAt = 0;   // something told its name, and is not ready yet
bool bluetti_iphone_config(const usb_device_desc_t *d, uint8_t *v) {  // an iPhone's last configuration has the network
  const int n = d->bNumConfigurations;
  if (is_iphone(d->idVendor, d->idProduct) && n > 1) *v = (uint8_t)(n - s_phTry % n);
  s_seenAt = esp_timer_get_time() / 1000;
  if (is_iphone(d->idVendor, d->idProduct)) evlog("iPhone: on USB-A, %d configurations, taking %d", n, *v);
  else s_seenAt = 0;
  return true;
}
static void words(phone_say_t w) { if (s_i.phone != w) put([&](dongle_info_t &i) { i.phone = w; }); }

static PhMux *s_ph = nullptr;
static PhCert *s_pc = nullptr;
static std::string *s_phPub = nullptr, *s_phHid = nullptr, *s_phBuid = nullptr;
static bool s_phOk = false;  // was trusted before
static volatile int s_phJob = 0;  // 1 at work, 2 done, 3 failed

static std::string uuid() {
  uint8_t r[16];
  esp_fill_random(r, 16);
  r[6] = (r[6] & 15) | 0x40;
  r[8] = (r[8] & 63) | 0x80;
  char b[40];
  int n = 0;
  for (int k = 0; k < 16; k++) n += snprintf(b + n, sizeof(b) - n, k == 4 || k == 6 || k == 8 || k == 10 ? "-%02X" : "%02X", r[k]);
  return b;
}
static bool nvs_s(nvs_handle_t h, const char *k, std::string &o) {
  size_t n = 0;
  if (nvs_get_blob(h, k, nullptr, &n) != ESP_OK || !n || n > 4000) return false;
  o.resize(n);
  return nvs_get_blob(h, k, &o[0], &n) == ESP_OK;
}
static void ph_load() {
  nvs_handle_t h;
  if (nvs_open("iphone", NVS_READONLY, &h) != ESP_OK) return;
  nvs_s(h, "hk", s_pc->hostKey);
  nvs_s(h, "hc", s_pc->host);  // the host certificate it trusts
  nvs_s(h, "hid", *s_phHid);
  nvs_s(h, "buid", *s_phBuid);
  uint8_t ok = 0;
  nvs_get_u8(h, "ok", &ok);
  s_phOk = ok == 1 && s_phHid->size() == 36 && !s_pc->host.empty();
  nvs_close(h);
}
static void ph_save() {
  nvs_handle_t h;
  if (nvs_open("iphone", NVS_READWRITE, &h) != ESP_OK) return;
  if (!s_phOk) { nvs_erase_all(h); nvs_commit(h); nvs_close(h); return; }  // the root key is not kept: a new pairing makes all new
  esp_err_t e = nvs_set_blob(h, "hk", s_pc->hostKey.data(), s_pc->hostKey.size());
  if (e == ESP_OK && !s_pc->host.empty()) e = nvs_set_blob(h, "hc", s_pc->host.data(), s_pc->host.size());
  if (e == ESP_OK) e = nvs_set_blob(h, "hid", s_phHid->data(), s_phHid->size());
  if (e == ESP_OK) e = nvs_set_blob(h, "buid", s_phBuid->data(), s_phBuid->size());
  if (e == ESP_OK) e = nvs_set_u8(h, "ok", s_phOk ? 1 : 0);
  if (e == ESP_OK) e = nvs_commit(h);
  nvs_close(h);
  if (e != ESP_OK) evlog("iPhone: not saved (%s)", esp_err_to_name(e));
}
static void ph_work(void *) {  // keys and certificates, on a task of its own: it takes long
  const bool ok = (!s_pc->rootKey.empty() && !s_pc->hostKey.empty()) || s_pc->keys();
  s_phJob = ok && s_pc->certs(*s_phPub) ? 2 : 3;
  vTaskDeleteWithCaps(nullptr);
}
static void ph_in_cb(usb_transfer_t *t) {
  s_inBusy = false;
  if (t->status != USB_TRANSFER_STATUS_COMPLETED) return;
  s_ph->feed(t->data_buffer, t->actual_num_bytes);
  if (!s_gone && s_claimed && usb_host_transfer_submit(t) == ESP_OK) s_inBusy = true;
}
static size_t s_phOff = 0;
static int s_phMps = 64;  // 512 at 480 Mbps
static void ph_out() {  // the next portion of the oldest packet; a last full portion is followed by an empty one
  PhMux &m = *s_ph;
  if (s_outBusy || s_gone || !m.outN) return;
  const std::string &p = m.out[0];
  if (s_phOff > p.size()) {  // the empty one went too
    for (int k = 1; k < m.outN; k++) m.out[k - 1].swap(m.out[k]);
    m.outN--;
    s_phOff = 0;
    return ph_out();
  }
  size_t n = p.size() - s_phOff;
  if (n > 1024) n = 1024;
  memcpy(s_out->data_buffer, p.data() + s_phOff, n);
  s_phOff += n;
  if (s_phOff == p.size() && n % s_phMps) s_phOff++;  // a short one ends it already
  else if (n == 0) s_phOff++;
  s_out->num_bytes = (int)n;
  s_outBusy = true;
  if (usb_host_transfer_submit(s_out) != ESP_OK) s_outBusy = false;
}
static int ph_ctl(uint8_t type, uint8_t req, uint16_t val, uint16_t idx, int len) {  // -1 = refused; else bytes, in s_ctl's buffer from 8 on
  if (s_gone || s_ctlBusy) return -1;
  uint8_t *b = s_ctl->data_buffer;
  const uint8_t h[8] = {type, req, (uint8_t)val, (uint8_t)(val >> 8), (uint8_t)idx, (uint8_t)(idx >> 8), (uint8_t)len, 0};
  memcpy(b, h, 8);
  s_ctl->device_handle = s_dev;
  s_ctl->bEndpointAddress = 0;
  s_ctl->callback = ctl_cb;
  s_ctl->context = nullptr;
  s_ctl->num_bytes = 8 + len;
  s_ctlBusy = true;
  if (usb_host_transfer_submit_control(s_cl, s_ctl) != ESP_OK) { s_ctlBusy = false; return -1; }
  for (int k = 0; k < 150 && s_ctlBusy && !s_gone; k++) pump(20);
  return s_ctlBusy || !s_ctlOk ? -1 : s_ctl->actual_num_bytes - 8;
}
static bool eps(const usb_config_desc_t *cd, const usb_intf_desc_t *in, int off, uint8_t *i, uint8_t *o) {
  *i = *o = 0;
  for (int k = 0; k < in->bNumEndpoints; k++) {
    int o2 = off;
    const usb_ep_desc_t *ep = usb_parse_endpoint_descriptor_by_index(in, k, cd->wTotalLength, &o2);
    if (ep && (ep->bmAttributes & 3) == 2) { *(ep->bEndpointAddress & 0x80 ? i : o) = ep->bEndpointAddress; s_phMps = ep->wMaxPacketSize & 0x7FF; }
  }
  return *i && *o;
}
// ---------------- the net over the cable ----------------
#define PN_IN 1536  // 3 x 512: 2 + 1514 fits
#define PN_N 6
#define PN_O 4
static usb_transfer_t *s_pnIn[PN_N], *s_pnOut[PN_O];
static volatile bool s_pnInBusy[PN_N], s_pnOutBusy[PN_O], s_pnOn = false, s_pnUp = false;
static bool pn_busy(volatile bool *b, int n) { for (int k = 0; k < n; k++) if (b[k]) return true; return false; }
static esp_netif_t *s_pnif = nullptr;
static bool s_pnMdns = false, s_pnMdnsBad = false;
static QueueHandle_t s_pnq = nullptr;
static struct { esp_netif_driver_base_t base; } s_pnDrv;
static volatile bool s_pnRest[PN_N];      // brought nothing: asked again a little later, not at once
static volatile uint32_t s_pnAll = 0, s_pnNone = 0;
static volatile uint32_t s_pnRx = 0, s_pnTx = 0, s_pnDrop = 0;
static uint8_t s_pnMac[6];
static esp_err_t pn_tx(void *, void *buf, size_t n) {  // on lwIP's task
  if (!s_pnUp || n < 14 || n > 1514) return ESP_OK;
  TxF t = {(uint8_t *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), (int)n};
  if (!t.d) return ESP_ERR_NO_MEM;
  memcpy(t.d, buf, n);
  if (xQueueSend(s_pnq, &t, 0) != pdTRUE) { heap_caps_free(t.d); s_pnDrop = s_pnDrop + 1; return ESP_ERR_NO_MEM; }
  usb_host_client_unblock(s_cl);
  return ESP_OK;
}
static esp_err_t pn_tx_wrap(void *h, void *buf, size_t n, void *) { return pn_tx(h, buf, n); }
static esp_err_t pn_attach(esp_netif_t *n, void *args) {
  s_pnDrv.base.netif = n;
  esp_netif_driver_ifconfig_t c = {};
  c.handle = args;
  c.transmit = pn_tx;
  c.transmit_wrap = pn_tx_wrap;
  c.driver_free_rx_buffer = nif_free;
  return esp_netif_set_driver_config(n, &c);
}
static volatile int s_pnBad = 0;  // a transfer ended with an error: the endpoint stands still until it is cleared
static uint8_t s_pnInEp = 0, s_pnOutEp = 0;
static void pn_in_cb(usb_transfer_t *t) {
  const int k = (int)(intptr_t)t->context;
  s_pnInBusy[k] = false;
  if (t->status != USB_TRANSFER_STATUS_COMPLETED) {
    if (t->status != USB_TRANSFER_STATUS_CANCELED && t->status != USB_TRANSFER_STATUS_NO_DEVICE) s_pnBad = t->status;
    s_pnRest[k] = true;
    return;
  }
  s_pnAll = s_pnAll + 1;
  const int n = t->actual_num_bytes - 2;
  if (n >= 14 && n <= 1514) {
    s_pnRx = s_pnRx + 1;
    uint8_t *b = s_pnUp ? (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : nullptr;
    if (b) { memcpy(b, t->data_buffer + 2, n); esp_netif_receive(s_pnif, b, n, b); }  // the stack frees it
  }
  if (n <= 2) { s_pnNone = s_pnNone + 1; s_pnRest[k] = true; return; }  // empty, or a note of 4 bytes
  if (s_pnOn && !s_gone && usb_host_transfer_submit(t) == ESP_OK) s_pnInBusy[k] = true;
}
static volatile int s_pnBadOut = 0;
static void pn_out_cb(usb_transfer_t *t) {
  s_pnOutBusy[(int)(intptr_t)t->context] = false;
  if (t->status != USB_TRANSFER_STATUS_COMPLETED && t->status != USB_TRANSFER_STATUS_CANCELED && t->status != USB_TRANSFER_STATUS_NO_DEVICE) s_pnBadOut = t->status;
}
static void pn_clear() {  // set an endpoint going again after an error
  static int told = 0;
  for (int o = 0; o < 2; o++) {
    volatile int &bad = o ? s_pnBadOut : s_pnBad;
    if (!bad || s_gone || !s_pnOn) continue;
    const int why = bad;
    const uint8_t ep = o ? s_pnOutEp : s_pnInEp;
    usb_host_endpoint_halt(s_dev, ep);
    usb_host_endpoint_flush(s_dev, ep);
    for (int k = 0; k < 25 && (o ? pn_busy(s_pnOutBusy, PN_O) : pn_busy(s_pnInBusy, PN_N)); k++) pump(10);
    const esp_err_t e = usb_host_endpoint_clear(s_dev, ep);
    ph_ctl(0x02, 1, 0, ep, 0);  // "clear halt" for the phone: both start counting at 0 again
    if (told < 12) { told++; evlog("iPhone: net %s stood still (%d: 1 broken, 4 stall, 5 too long), going again: %s", o ? "out" : "in", why, esp_err_to_name(e)); }
    bad = 0;
  }
}
static void pn_pump() {
  if (s_pnBad || s_pnBadOut) pn_clear();
  static int64_t at = 0;
  if (s_pnOn && !s_gone && esp_timer_get_time() - at > 5000) {
    at = esp_timer_get_time();
    for (int k = 0; k < PN_N; k++) if (s_pnRest[k]) { s_pnRest[k] = false; if (usb_host_transfer_submit(s_pnIn[k]) == ESP_OK) s_pnInBusy[k] = true; }
  }
  for (int k = 0; k < PN_O && s_pnOn; k++) {
    TxF t;
    if (s_pnOutBusy[k]) continue;
    if (xQueueReceive(s_pnq, &t, 0) != pdTRUE) return;
    memcpy(s_pnOut[k]->data_buffer, t.d, t.n);
    s_pnOut[k]->num_bytes = t.n;
    heap_caps_free(t.d);
    s_pnOutBusy[k] = true;
    if (usb_host_transfer_submit(s_pnOut[k]) != ESP_OK) s_pnOutBusy[k] = false; else s_pnTx = s_pnTx + 1;
  }
}
static bool pn_ip(char *o) {
  esp_netif_ip_info_t ip;
  if (!s_pnUp || esp_netif_get_ip_info(s_pnif, &ip) != ESP_OK || !ip.ip.addr) return false;
  if (o) snprintf(o, 16, IPSTR, IP2STR(&ip.ip));
  return true;
}
static bool pn_start(uint8_t in, uint8_t out) {  // the interface is taken and switched on: listen
  esp_err_t e = ESP_OK;
  for (int k = 0; k < PN_N && e == ESP_OK; k++) if (!s_pnIn[k]) e = usb_host_transfer_alloc(PN_IN, 0, &s_pnIn[k]);
  for (int k = 0; k < PN_O && e == ESP_OK; k++) if (!s_pnOut[k]) e = usb_host_transfer_alloc(PN_IN, 0, &s_pnOut[k]);
  if (!s_pnq) s_pnq = xQueueCreate(64, sizeof(TxF));
  if (!s_pnif && e == ESP_OK) {
    esp_netif_inherent_config_t ic = ESP_NETIF_INHERENT_DEFAULT_ETH();
    ic.if_key = "USB_PHONE";
    ic.if_desc = "usbphone";
    ic.get_ip_event = 104;  // numbers nobody listens to
    ic.lost_ip_event = 105;
    ic.route_prio = 41;     // below the Wi-Fi; main.cpp chooses
    esp_netif_config_t c = {};
    c.base = &ic;
    c.stack = ESP_NETIF_NETSTACK_DEFAULT_ETH;
    s_pnif = esp_netif_new(&c);
    s_pnDrv.base.post_attach = pn_attach;
    if (!s_pnif || esp_netif_attach(s_pnif, &s_pnDrv) != ESP_OK) e = ESP_FAIL;
  }
  if (e != ESP_OK || !s_pnq) { evlog("iPhone: no memory for the net"); return false; }
  s_pnOn = true;
  s_pnInEp = in;
  s_pnOutEp = out;
  s_pnBad = s_pnBadOut = 0;
  s_pnRx = s_pnTx = s_pnDrop = 0;
  for (int k = 0; k < PN_N; k++) s_pnRest[k] = false;
  for (int k = 0; k < PN_O; k++) {
    s_pnOut[k]->device_handle = s_dev;
    s_pnOut[k]->bEndpointAddress = out;
    s_pnOut[k]->callback = pn_out_cb;
    s_pnOut[k]->context = (void *)(intptr_t)k;
    s_pnOut[k]->flags = USB_TRANSFER_FLAG_ZERO_PACK;
  }
  for (int k = 0; k < PN_N; k++) {
    s_pnIn[k]->device_handle = s_dev;
    s_pnIn[k]->bEndpointAddress = in;
    s_pnIn[k]->callback = pn_in_cb;
    s_pnIn[k]->context = (void *)(intptr_t)k;
    s_pnIn[k]->num_bytes = PN_IN;
    s_pnInBusy[k] = true;
    e = usb_host_transfer_submit(s_pnIn[k]);
    if (e != ESP_OK) { s_pnInBusy[k] = false; evlog("iPhone: the net does not listen (%s)", esp_err_to_name(e)); return false; }
  }
  return true;
}
static void pn_link(bool on) {
  if (on == s_pnUp) return;
  if (on) {
    esp_netif_set_mac(s_pnif, s_pnMac);
    s_pnUp = true;
    esp_netif_action_start(s_pnif, nullptr, 0, nullptr);
    esp_netif_action_connected(s_pnif, nullptr, 0, nullptr);  // asks for an address
  } else {
    s_pnUp = false;
    s_pnMdns = false;
    bluetti_wifi_bt_net(nullptr);
    esp_netif_action_disconnected(s_pnif, nullptr, 0, nullptr);
    esp_netif_action_stop(s_pnif, nullptr, 0, nullptr);
    TxF t;
    while (xQueueReceive(s_pnq, &t, 0) == pdTRUE) heap_caps_free(t.d);
    evlog("iPhone: net over the cable down (%u in, %u out, %u dropped)", (unsigned)s_pnRx, (unsigned)s_pnTx, (unsigned)s_pnDrop);
  }
}
static void pn_stop(uint8_t in, uint8_t out) {
  if (s_pnUp) pn_link(false);
  s_pnOn = false;
  if (!s_gone && in) { usb_host_endpoint_halt(s_dev, in); usb_host_endpoint_flush(s_dev, in); usb_host_endpoint_halt(s_dev, out); usb_host_endpoint_flush(s_dev, out); }
  for (int k = 0; k < 100 && (pn_busy(s_pnInBusy, PN_N) || pn_busy(s_pnOutBusy, PN_O)); k++) pump(20);
}

static void pn_dns() {  // the Wi-Fi's own name servers stay first while it is there
  if (bluetti_wifi_real()) { bluetti_wifi_dns("172.20.10.1"); return; }
  esp_netif_dns_info_t d = {};
  d.ip.type = ESP_IPADDR_TYPE_V4;
  d.ip.u_addr.ip4.addr = esp_ip4addr_aton("172.20.10.1");
  esp_netif_set_dns_info(s_pnif, ESP_NETIF_DNS_MAIN, &d);
}
static void run_phone() {
  const usb_config_desc_t *cd = nullptr;
  if (usb_host_get_active_config_descriptor(s_dev, &cd) != ESP_OK) return;
  const uint16_t pid = s_i.pid;
  if (!s_ph) {
    s_ph = new PhMux();
    s_pc = new PhCert();
    s_phPub = new std::string();
    s_phHid = new std::string();
    s_phBuid = new std::string();
    s_ph->log = [](const char *w, int v) { evlog("iPhone: %s (%d)", w, v); };
    ph_load();
  }
  int muxIf = -1, netAlt = 0;
  s_netIf = 0xFF;
  uint8_t ni = 0, no = 0;
  for (int k = 0; k < cd->bNumInterfaces; k++)
    for (int alt = 0; alt < 3; alt++) {
      int off = 0;
      const usb_intf_desc_t *q = usb_parse_interface_descriptor(cd, k, alt, &off);
      if (!q || q->bInterfaceClass != 0xFF) continue;
      if (q->bInterfaceSubClass == 0xFE && q->bInterfaceProtocol == 2 && muxIf < 0 && eps(cd, q, off, &s_inEp, &s_outEp)) muxIf = k;
      if (q->bInterfaceSubClass == 0xFD && q->bInterfaceProtocol == 1 && s_netIf == 0xFF && eps(cd, q, off, &ni, &no)) { s_netIf = (uint8_t)k; netAlt = alt; }
    }
  evlog("iPhone: %04X, configuration %d with %d interfaces, usbmux %d, network %d/%d", pid, cd->bConfigurationValue, cd->bNumInterfaces, muxIf, s_netIf == 0xFF ? -1 : s_netIf, netAlt);
  if (muxIf < 0) { words(PH_ODD); return; }
  s_ifn = (uint8_t)muxIf;
  esp_err_t e = usb_host_interface_claim(s_cl, s_dev, s_ifn, 0);
  if (e != ESP_OK) { evlog("iPhone: usbmux not taken (%s)", esp_err_to_name(e)); words(PH_NOLINK); return; }
  s_claimed = true;
  s_in->device_handle = s_out->device_handle = s_dev;
  s_in->bEndpointAddress = s_inEp;
  s_in->callback = ph_in_cb;
  s_in->num_bytes = 1024;  // 2 x 512 or 16 x 64
  s_out->bEndpointAddress = s_outEp;
  s_out->callback = out_cb;
  s_phOff = 0;
  s_ph->begin();
  s_inBusy = usb_host_transfer_submit(s_in) == ESP_OK;
  words(PH_TALK);

  enum { HI, SESSION, PUBKEY, CERTS, BUID, PAIR, TRUSTED, STOP, TLS } step = HI;
  static PhTls tls;
  bool fresh = false;  // paired just now
  evlog("iPhone: %s", s_phOk ? "it trusted us before" : "not known yet");
  bool asked = false, netOn = false;
  bool netRuns = false, hadIp = false;
  int carrier = -2, opens = 0, tells = 0;
  int64_t tellAt = 0;
  int64_t at = 0, sent = 0, begun = esp_timer_get_time() / 1000;
  std::string lastErr;
  s_phAgain = false;
  int64_t dnsAt = 0;
  while (!s_gone) {
    pump(10);
    ph_out();
    pn_pump();
    PhMux &m = *s_ph;
    const int64_t ms = esp_timer_get_time() / 1000;
    if (s_phAgain) {  // the button: once more from the start
      s_phAgain = false;
      if (step == STOP) { step = PUBKEY; asked = false; at = 0; opens = 0; }
    }
    if (m.st == PhMux::HELLO) {
      if (ms - begun > 4000) { evlog("iPhone: no answer on usbmux"); words(PH_SILENT); begun = ms; m.begin(); s_phOff = 0; }
      continue;
    }
    if (ms < at) continue;
    if (step == TRUSTED) {
      at = ms + (carrier == 4 && hadIp ? 5000 : 2000);
      if (!m.outN) m.trim();  // some 30 KB; the connection itself stays open
      for (std::string *x : {&s_pc->root, &s_pc->dev, s_phPub}) if (!x->empty()) std::string().swap(*x);
      if (s_netIf == 0xFF) { words(PH_ODD); continue; }
      if (!netOn) {
        netOn = true;
        e = usb_host_interface_claim(s_cl, s_dev, s_netIf, (uint8_t)netAlt);
        const int a = ph_ctl(0x01, 11, (uint16_t)netAlt, s_netIf, 0);
        const int k = ph_ctl(0xC0, 0x00, 0, s_netIf, 64);
        evlog("iPhone: network interface: claim %s, switched on %s, address %d bytes", esp_err_to_name(e), a < 0 ? "NO" : "yes", k);
        if (k >= 6) memcpy(s_pnMac, s_ctl->data_buffer + 8, 6);
        if (e == ESP_OK && k >= 6) netRuns = pn_start(ni, no);
      }
      const int k = ph_ctl(0xC0, 0x45, 0, s_netIf, 64);
      const uint8_t *d = s_ctl->data_buffer + 8;
      const int c = k < 0 ? -1 : k == 1 ? d[0] : k >= 2 ? d[1] : -1;
      if (c != carrier) {
        carrier = c;
        evlog("iPhone: network interface says %d (4 = there)", c);
        if (netRuns) pn_link(c == 4);
        if (c != 4) words(PH_SHARE);
        else if (!netRuns) words(PH_ODD);
        tells = 0;
        tellAt = ms + 6000;
      }
      const bool ip = pn_ip(nullptr);
      if (ip != hadIp) {
        hadIp = ip;
        char a[16] = "";
        if (pn_ip(a)) { pn_dns(); bluetti_wifi_bt_net(a); evlog("iPhone: USB tethering up, ip %s", a); }
        else bluetti_wifi_bt_net(nullptr);
      }
      if (ip && ms > dnsAt) {
        dnsAt = ms + 5000;
        pn_dns();
        if (!s_pnMdns && bluetti_web_host()[0]) {  // bluetti.local for Siri over the cable, once the web page is up
          const esp_err_t me = mdns_register_netif(s_pnif);
          if (me == ESP_OK || (me == ESP_ERR_INVALID_STATE && mdns_netif_action(s_pnif, MDNS_EVENT_ENABLE_IP4) == ESP_OK)) {
            mdns_netif_action(s_pnif, (mdns_event_actions_t)(MDNS_EVENT_ENABLE_IP4 | MDNS_EVENT_ANNOUNCE_IP4));
            s_pnMdns = true;
            esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
            if (sta && bluetti_wifi_real()) mdns_netif_action(sta, MDNS_EVENT_ANNOUNCE_IP4);
            evlog("iPhone: %s.local is told over USB too", bluetti_web_host());
          } else if (!s_pnMdnsBad) {
            s_pnMdnsBad = true;
            evlog("iPhone: the .local name is not told over USB (%s)", esp_err_to_name(me));
          }
        }
      }
      if (c == 4 && netRuns) words(ip ? PH_UP : PH_ADDRESS);
      if (c == 4 && !ip && ms > tellAt && tells < 4) { tells++; tellAt = ms + 15000; evlog("iPhone: no address yet (%u in, %u out)", (unsigned)s_pnRx, (unsigned)s_pnTx); if (tells >= 2) { pn_link(false); ph_ctl(0x01, 11, (uint16_t)netAlt, s_netIf, 0); pn_link(true); } }
      continue;
    }
    if (step == STOP) continue;
    if (step == TLS) {
      const int k = tls.step();
      if (!k && ms - sent < 10000) continue;
      if (k == 1) evlog("iPhone: encrypted session up");
      else evlog("iPhone: encrypted session failed (-0x%x)", -tls.err);
      step = TRUSTED;
      continue;
    }
    if (step == CERTS) {
      if (s_phJob == 1) { at = ms + 200; continue; }
      if (s_phJob == 3) { evlog("iPhone: no certificates (-0x%x)", -s_pc->err); words(PH_FAILED); step = STOP; continue; }
      evlog("iPhone: certificates ready after %d s", (int)((ms - sent) / 1000));
      if (s_phHid->size() != 36) *s_phHid = uuid();
      if (s_phBuid->size() != 36) *s_phBuid = uuid();
      ph_save();
      step = BUID;
      asked = false;
    }
    if (m.st == PhMux::CLOSED) {
      if (++opens > 40) { evlog("iPhone: it keeps hanging up"); words(PH_NOLINK); step = STOP; continue; }
      m.open(62078);
      asked = false;
      sent = ms;
      continue;
    }
    if (m.st == PhMux::OPENING) { if (ms - sent > 5000) m.close(); continue; }
    if (!asked) {
      std::string x;
      if (step == HI) x = PhMux::req("QueryType");
      else if (step == SESSION) x = PhMux::req("StartSession", PhMux::str("HostID", *s_phHid) + PhMux::str("SystemBUID", *s_phBuid));
      else if (step == PUBKEY) x = PhMux::req("GetValue", PhMux::str("Key", "DevicePublicKey"));
      else if (step == BUID) x = PhMux::req("SetValue", PhMux::str("Key", "UntrustedHostBUID") + PhMux::str("Value", *s_phBuid));
      else x = PhMux::req("Pair", "<key>PairRecord</key><dict>" + PhMux::data("DeviceCertificate", s_pc->dev) + PhMux::data("HostCertificate", s_pc->host) + PhMux::data("RootCertificate", s_pc->root) +
                                      PhMux::str("HostID", *s_phHid) + PhMux::str("SystemBUID", *s_phBuid) + "</dict><key>PairingOptions</key><dict><key>ExtendedPairingErrors</key><true/></dict>");
      m.send(x);
      asked = true;
      sent = ms;
      continue;
    }
    if (!m.got) { if (ms - sent > 10000) { evlog("iPhone: no answer in step %d", (int)step); m.close(); } continue; }
    m.got = asked = false;
    const std::string err = PhMux::val(m.msg, "Error");
    if (err != lastErr) { lastErr = err; if (!err.empty()) evlog("iPhone: step %d: %s", (int)step, err.c_str()); }
    if (step == HI) {
      evlog("iPhone: it speaks (%s)", PhMux::val(m.msg, "Type").c_str());
      step = s_phOk ? SESSION : PUBKEY;
    } else if (step == SESSION) {
      if (err.empty()) {
        evlog("iPhone: session begun, encrypted session wanted: %s", PhMux::val(m.msg, "EnableSessionSSL").c_str());
        if (PhMux::val(m.msg, "EnableSessionSSL") == "true" && tls.start(&m, s_pc->host, s_pc->hostKey)) { step = TLS; sent = ms; }
        else step = TRUSTED;
      } else if (err == "PasswordProtected") { words(PH_UNLOCK); at = ms + 2000; }
      else if (fresh) step = TRUSTED;  // trusted a moment ago: go on without
      else { s_phOk = false; step = PUBKEY; }
    } else if (step == PUBKEY) {
      const std::string k = PhMux::unb64(PhMux::val(m.msg, "Value"));
      if (k.find("PUBLIC KEY") == std::string::npos) { evlog("iPhone: no public key (%d bytes)", (int)k.size()); at = ms + 2000; words(PH_UNLOCK); continue; }
      *s_phPub = k;
      words(PH_KEYS);
      s_phJob = 1;
      sent = ms;
      step = CERTS;
      if (xTaskCreatePinnedToCoreWithCaps(ph_work, "phkeys", 16384, nullptr, 1, nullptr, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) s_phJob = 3;
    } else if (step == BUID) {
      step = PAIR;
    } else if (step == PAIR) {
      if (err.empty()) {
        s_phOk = true;
        ph_save();
        evlog("iPhone: TRUSTED (escrow %d characters)", (int)PhMux::val(m.msg, "EscrowBag").size());
        words(PH_OK);
        fresh = true;
        step = SESSION;
      } else if (err == "PairingDialogResponsePending") { words(PH_TRUST); at = ms + 1500; }
      else if (err == "PasswordProtected") { words(PH_UNLOCK); at = ms + 2000; }
      else if (err == "UserDeniedPairing") { words(PH_DENIED); step = STOP; }
      else { words(PH_DENIED); step = STOP; }
    }
  }
  tls.stop();
  if (netRuns || s_pnOn) pn_stop(ni, no);
  if (s_netIf != 0xFF) usb_host_interface_release(s_cl, s_dev, s_netIf);
  s_netIf = 0xFF;
}
