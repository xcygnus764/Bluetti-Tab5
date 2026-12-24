// Part of dongle.cpp: an iPhone instead of the Bluetooth dongle, for its USB tethering.
// Trial, step 1: get "Trust this computer" (ph_mux.h, ph_cert.h), then ask the iPhone's
// network interface whether it is there. No traffic yet.
#include "ph_cert.h"
#include "ph_mux.h"

static bool is_iphone(uint16_t vid, uint16_t pid) { return vid == 0x05AC && (pid & 0xFF00) == 0x1200; }
static volatile int s_phTry = 0;        // configurations that did not work
static volatile int64_t s_seenAt = 0;   // something told its name, and is not ready yet
static bool pick_config(const usb_device_desc_t *d, uint8_t *v) {  // an iPhone's last configuration has the network
  const int n = d->bNumConfigurations;
  if (is_iphone(d->idVendor, d->idProduct) && n > 1) *v = (uint8_t)(n - s_phTry % n);
  s_seenAt = esp_timer_get_time() / 1000;
  evlog("USB: %04X:%04X with %d configurations, taking %d", d->idVendor, d->idProduct, n, *v);
  return true;
}
// What the USB host itself complains about goes into the log too: without a console
// nobody would see it.
static int usb_says(const char *f, va_list a) {
  char b[160];
  const int n = vsnprintf(b, sizeof(b), f, a);
  const char *p = nullptr;
  for (const char *t : {"ENUM", "HUB", "USBH", "USB HOST", "HCD"}) if (!p) p = strstr(b, t);
  if (p) {
    char c[90];
    snprintf(c, sizeof(c), "%s", p);
    for (char *q = c; *q; q++) if (*q < 32) { *q = 0; break; }
    evlog("USB: %s", c);
  }
  return n;
}
static void words(const char *w) { put([&](dongle_info_t &i) { snprintf(i.phone, sizeof(i.phone), "%s", w); }); }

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
  nvs_s(h, "rk", s_pc->rootKey);
  nvs_s(h, "hk", s_pc->hostKey);
  nvs_s(h, "hid", *s_phHid);
  nvs_s(h, "buid", *s_phBuid);
  uint8_t ok = 0;
  nvs_get_u8(h, "ok", &ok);
  s_phOk = ok == 1 && s_phHid->size() == 36;
  nvs_close(h);
}
static void ph_save() {
  nvs_handle_t h;
  if (nvs_open("iphone", NVS_READWRITE, &h) != ESP_OK) return;
  esp_err_t e = nvs_set_blob(h, "rk", s_pc->rootKey.data(), s_pc->rootKey.size());
  if (e == ESP_OK) e = nvs_set_blob(h, "hk", s_pc->hostKey.data(), s_pc->hostKey.size());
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
  if (s_phOff == p.size() && n % 64) s_phOff++;  // a short one ends it already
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
    if (ep && (ep->bmAttributes & 3) == 2) *(ep->bEndpointAddress & 0x80 ? i : o) = ep->bEndpointAddress;
  }
  return *i && *o;
}
static void run_phone(const usb_config_desc_t *cd, uint16_t pid) {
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
  uint8_t ni, no;
  for (int k = 0; k < cd->bNumInterfaces; k++)
    for (int alt = 0; alt < 3; alt++) {
      int off = 0;
      const usb_intf_desc_t *q = usb_parse_interface_descriptor(cd, k, alt, &off);
      if (!q || q->bInterfaceClass != 0xFF) continue;
      if (q->bInterfaceSubClass == 0xFE && q->bInterfaceProtocol == 2 && muxIf < 0 && eps(cd, q, off, &s_inEp, &s_outEp)) muxIf = k;
      if (q->bInterfaceSubClass == 0xFD && q->bInterfaceProtocol == 1 && s_netIf == 0xFF && eps(cd, q, off, &ni, &no)) { s_netIf = (uint8_t)k; netAlt = alt; }
    }
  evlog("iPhone: %04X, configuration %d with %d interfaces, usbmux %d, network %d/%d", pid, cd->bConfigurationValue, cd->bNumInterfaces, muxIf, s_netIf == 0xFF ? -1 : s_netIf, netAlt);
  if (muxIf < 0) { words("想定外の iPhone です"); return; }
  s_ifn = (uint8_t)muxIf;
  esp_err_t e = usb_host_interface_claim(s_cl, s_dev, s_ifn, 0);
  if (e != ESP_OK) { evlog("iPhone: usbmux not taken (%s)", esp_err_to_name(e)); words("つなげません"); return; }
  s_claimed = true;
  s_in->device_handle = s_out->device_handle = s_dev;
  s_in->bEndpointAddress = s_inEp;
  s_in->callback = ph_in_cb;
  s_in->num_bytes = IN_LEN;
  s_out->bEndpointAddress = s_outEp;
  s_out->callback = out_cb;
  s_phOff = 0;
  s_ph->begin();
  s_inBusy = usb_host_transfer_submit(s_in) == ESP_OK;
  words("話しかけています");

  enum { HI, SESSION, PUBKEY, CERTS, BUID, PAIR, TRUSTED, STOP } step = HI;
  bool asked = false, netOn = false;
  int carrier = -2, opens = 0;
  int64_t at = 0, sent = 0, begun = esp_timer_get_time() / 1000;
  std::string lastErr;
  s_retry = false;
  while (!s_gone) {
    pump(10);
    ph_out();
    PhMux &m = *s_ph;
    const int64_t ms = esp_timer_get_time() / 1000;
    if (s_retry) {  // the button: once more from the start
      s_retry = false;
      if (step == STOP) { step = PUBKEY; asked = false; at = 0; opens = 0; }
    }
    if (m.st == PhMux::HELLO) {
      if (ms - begun > 4000) { evlog("iPhone: no answer on usbmux"); words("返事がありません"); begun = ms; m.begin(); s_phOff = 0; }
      continue;
    }
    if (ms < at) continue;
    if (step == TRUSTED) {
      at = ms + 2000;
      if (s_netIf == 0xFF) { words("信頼 OK。ネットの口がありません"); continue; }
      if (!netOn) {
        netOn = true;
        e = usb_host_interface_claim(s_cl, s_dev, s_netIf, (uint8_t)netAlt);
        const int a = ph_ctl(0x01, 11, (uint16_t)netAlt, s_netIf, 0);
        const int k = ph_ctl(0xC0, 0x00, 0, s_netIf, 64);
        evlog("iPhone: network interface: claim %s, switched on %s, address %d bytes", esp_err_to_name(e), a < 0 ? "NO" : "yes", k);
      }
      const int k = ph_ctl(0xC0, 0x45, 0, s_netIf, 64);
      const uint8_t *d = s_ctl->data_buffer + 8;
      const int c = k < 0 ? -1 : k == 1 ? d[0] : k >= 2 ? d[1] : -1;
      if (c != carrier) {
        carrier = c;
        evlog("iPhone: network interface says %d (4 = there)", c);
        words(c == 4 ? "信頼 OK、ネットも OK" : "信頼 OK。共有をオンにしてください");
      }
      continue;
    }
    if (step == STOP) continue;
    if (step == CERTS) {
      if (s_phJob == 1) { at = ms + 200; continue; }
      if (s_phJob == 3) { evlog("iPhone: no certificates (-0x%x)", -s_pc->err); words("準備に失敗しました"); step = STOP; continue; }
      evlog("iPhone: certificates ready after %d s", (int)((ms - sent) / 1000));
      if (s_phHid->size() != 36) *s_phHid = uuid();
      if (s_phBuid->size() != 36) *s_phBuid = uuid();
      ph_save();
      step = BUID;
      asked = false;
    }
    if (m.st == PhMux::CLOSED) {
      if (++opens > 40) { evlog("iPhone: it keeps hanging up"); words("つながりません"); step = STOP; continue; }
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
        evlog("iPhone: trusted already, encrypted session wanted: %s", PhMux::val(m.msg, "EnableSessionSSL").c_str());
        step = TRUSTED;
      } else if (err == "PasswordProtected") { words("iPhone のロックを解除して"); at = ms + 2000; }
      else { s_phOk = false; step = PUBKEY; }
    } else if (step == PUBKEY) {
      const std::string k = PhMux::unb64(PhMux::val(m.msg, "Value"));
      if (k.find("PUBLIC KEY") == std::string::npos) { evlog("iPhone: no public key (%d bytes)", (int)k.size()); at = ms + 2000; words("iPhone のロックを解除して"); continue; }
      *s_phPub = k;
      words(s_pc->hostKey.empty() ? "鍵を作っています（1分ほど）" : "準備しています");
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
        words("信頼 OK");
        step = TRUSTED;
      } else if (err == "PairingDialogResponsePending") { words("iPhone で「信頼」を押して"); at = ms + 1500; }
      else if (err == "PasswordProtected") { words("iPhone のロックを解除して"); at = ms + 2000; }
      else if (err == "UserDeniedPairing") { words("「信頼しない」でした"); step = STOP; }
      else { words("断られました"); step = STOP; }
    }
  }
}
