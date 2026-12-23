#include "bluetti_dongle.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "usb/usb_helpers.h"
#include "usb/usb_host.h"

extern "C" void ui_event(int unit, const char *text, const char *src);

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static dongle_info_t s_i;
static volatile bool s_started = false, s_wantSearch = false;

static usb_host_client_handle_t s_cl;
static usb_device_handle_t s_dev;
static bool s_claimed = false;
static uint8_t s_ifn = 0, s_evEp = 0;
static int s_evMps = 16;
static usb_transfer_t *s_ctl, *s_ev;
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
static uint8_t s_rx[260];
static int s_rxn = 0;
static volatile uint16_t s_waitOp = 0;
static volatile bool s_done = false;
static uint8_t s_rep[256];
static int s_repn = 0;
static volatile bool s_inqDone = false;
static uint8_t s_seen[40][6];
static int s_nseen = 0, s_nphone = 0;

static void found(const uint8_t *addr, const uint8_t *cod) {
  for (int k = 0; k < s_nseen; k++)
    if (memcmp(s_seen[k], addr, 6) == 0) return;
  if (s_nseen >= 40) return;
  memcpy(s_seen[s_nseen++], addr, 6);
  if ((cod[1] & 0x1F) == 2) s_nphone++;  // major device class: phone
}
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
  } else if (code == 0x02 && len >= 1) {  // inquiry result: arrays, one after the other
    const int c = p[0];
    if (len >= 1 + c * 14)
      for (int k = 0; k < c; k++) found(p + 1 + k * 6, p + 1 + c * 9 + k * 3);
  } else if (code == 0x22 && len >= 1) {  // with RSSI
    const int c = p[0];
    if (len >= 1 + c * 14)
      for (int k = 0; k < c; k++) found(p + 1 + k * 6, p + 1 + c * 8 + k * 3);
  } else if (code == 0x2F && len >= 15) {  // extended: always one
    found(p + 1, p + 9);
  } else if (code == 0x01) {
    s_inqDone = true;
  }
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
static void close_dev() {
  if (!s_dev) return;
  s_claimed = false;  // ev_cb stops asking for more
  if (s_evBusy && !s_gone) {
    usb_host_endpoint_halt(s_dev, s_evEp);
    usb_host_endpoint_flush(s_dev, s_evEp);
  }
  for (int k = 0; k < 50 && (s_evBusy || s_ctlBusy); k++) pump(20);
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
  s_evEp = 0;
  if (in)
    for (int k = 0; k < in->bNumEndpoints; k++) {
      int o2 = off;
      const usb_ep_desc_t *ep = usb_parse_endpoint_descriptor_by_index(in, k, cd->wTotalLength, &o2);
      if (ep && (ep->bmAttributes & 3) == 3 && (ep->bEndpointAddress & 0x80)) {
        s_evEp = ep->bEndpointAddress;
        s_evMps = ep->wMaxPacketSize & 0x7FF;
      }
    }
  const uint16_t vid = dd->idVendor, pid = dd->idProduct;
  if (!in || !s_evEp || s_evMps < 1 || s_evMps > 64) {
    put([&](dongle_info_t &i) { i.state = DG_OTHER; i.vid = vid; i.pid = pid; });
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
    i.rom = i.found = i.phones = -1;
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
  if (e != ESP_OK) { s_evBusy = false; failed("the dongle's events did not start", e); }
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
  n = hci(0x1005, nullptr, 0, 1000);  // buffers
  uint16_t al = 0, an = 0;
  if (n >= 8 && !s_rep[0]) { al = (uint16_t)(s_rep[1] | s_rep[2] << 8); an = (uint16_t)(s_rep[4] | s_rep[5] << 8); }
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
    i.aclLen = al;
    i.aclNum = an;
    i.rom = rom;
    i.haveInfo = true;
    i.state = DG_READY;
  });
  evlog("dongle: %04X:%04X maker %u hci %u.%04X lmp %u.%04X rom %d %s acl %ux%u", s_i.vid, s_i.pid, maker, v[1], s_i.hciRev,
        v[4], s_i.lmpSub, rom, classic ? "BR/EDR" : "BLE only", al, an);
}
static void search() {
  s_nseen = s_nphone = 0;
  s_inqDone = false;
  state(DG_SEARCHING);
  const uint8_t p[5] = {0x33, 0x8B, 0x9E, 5, 0};  // everybody, 5 x 1.28 s, no limit
  int n = hci(0x0401, p, 5, 1000);
  if (n < 1 || s_rep[0]) { if (!s_gone) failed("the search did not start", n < 1 ? -1 : s_rep[0]); return; }
  const int64_t end = esp_timer_get_time() + 9000000;
  while (!s_gone && !s_inqDone && esp_timer_get_time() < end) pump(50);
  if (s_gone) return;
  put([&](dongle_info_t &i) { i.found = s_nseen; i.phones = s_nphone; i.state = DG_READY; });
  evlog("dongle: search %s - %d devices, %d phones", s_inqDone ? "done" : "without an end", s_nseen, s_nphone);  // no names or addresses
}

static void task(void *) {
  esp_pm_lock_handle_t pm = nullptr;  // steady bus clock while the dongle is in use
  esp_pm_lock_create(ESP_PM_APB_FREQ_MAX, 0, "dongle", &pm);
  uint8_t list[8];
  int n = 0;
  if (usb_host_device_addr_list_fill(8, list, &n) == ESP_OK && n > 0) s_newAddr = list[0];  // plugged in before
  state(DG_WAIT);
  for (;;) {
    pump(100);
    if (s_newAddr && !s_dev) {
      const uint8_t a = s_newAddr;
      s_newAddr = 0;
      vTaskDelay(pdMS_TO_TICKS(100));
      if (open_dev(a)) {
        if (pm) esp_pm_lock_acquire(pm);
        if (s_i.state == DG_ASKING) ask();
        s_wantSearch = false;
        while (!s_gone) {
          pump(100);
          if (s_wantSearch) {
            s_wantSearch = false;
            if (s_i.state == DG_READY) search();
          }
        }
        close_dev();
        if (pm) esp_pm_lock_release(pm);
        evlog("dongle: unplugged");
        state(DG_WAIT);
      }
    } else if (s_i.state == DG_OTHER) {  // that other device may be gone by now
      if (usb_host_device_addr_list_fill(8, list, &n) == ESP_OK && n == 0) state(DG_WAIT);
    }
  }
}

static void nousb(esp_err_t e) {
  char t[sizeof(s_i.err)];
  snprintf(t, sizeof(t), "%s", esp_err_to_name(e));
  put([&](dongle_info_t &i) { i.state = DG_NOUSB; memcpy(i.err, t, sizeof(t)); });
}
void bluetti_dongle_start(void) {
  if (s_started) return;
  s_i.rom = s_i.found = s_i.phones = -1;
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
  if (e != ESP_OK) {
    usb_host_client_deregister(s_cl);
    nousb(e);
    return;
  }
  s_started = true;
  xTaskCreateWithCaps(task, "dongle", 6144, nullptr, 2, nullptr, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
void bluetti_dongle_search(void) { s_wantSearch = true; }
void bluetti_dongle_info(dongle_info_t *out) {
  taskENTER_CRITICAL(&s_mux);
  *out = s_i;
  taskEXIT_CRITICAL(&s_mux);
}
