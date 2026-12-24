// Stick Relay - M5Stack StickS3 as a small Wi-Fi relay, nothing else.
//
//   iPhone's hotspot  ->  StickS3  ->  iPad, Display Plus (Tab5), ...
//
// One radio does both sides in turns, on the hotspot's channel. Made to find out
// how much a chip that has nothing else to do can pass on (the Tab5: 6-7 Mbps).
// No Bluetooth at all: even a light scan costs half of the speed.
//
// Set up without a computer: join the network on the screen (QR code), open
// http://192.168.5.1, choose the iPhone, type its hotspot password.
// The name and password of the stick's own network are random, made on the stick.
// Neither network's name nor password goes into the log.
#include <M5Unified.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>

#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "mbedtls/md5.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_netif_net_stack.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *HOST = "192.168.5.1";  // not 192.168.4.x: that is the Tab5's own shared net
#define NOW() (esp_timer_get_time() / 1000)

// ---------------- log (RAM, http://192.168.5.1/log) ----------------
static char (*s_log)[112];  // [80], in the PSRAM
static unsigned s_logN = 0;
static portMUX_TYPE s_logMux = portMUX_INITIALIZER_UNLOCKED;
static void ev(const char *fmt, ...) {
  if (!s_log) return;
  char b[112];
  const int s = (int)(NOW() / 1000);
  int k = snprintf(b, sizeof(b), "%d:%02d:%02d ", s / 3600, s / 60 % 60, s % 60);
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b + k, sizeof(b) - k, fmt, ap);
  va_end(ap);
  portENTER_CRITICAL(&s_logMux);
  memcpy(s_log[s_logN % 80], b, sizeof(b));
  s_logN++;
  portEXIT_CRITICAL(&s_logMux);
}

// ---------------- settings ----------------
static char s_up[33] = "", s_upPass[65] = "";       // the iPhone's hotspot
static char s_ap[33] = "", s_apPass[17] = "";       // the stick's own network
static uint8_t s_ch = 6;                             // where the hotspot was last
static void nv_get(nvs_handle_t h, const char *k, char *v, size_t n) { if (nvs_get_str(h, k, v, &n) != ESP_OK) v[0] = 0; }
static void load() {
  nvs_handle_t h;
  if (nvs_open("relay", NVS_READWRITE, &h) != ESP_OK) return;
  nv_get(h, "up", s_up, sizeof(s_up));
  nv_get(h, "upp", s_upPass, sizeof(s_upPass));
  nv_get(h, "ap", s_ap, sizeof(s_ap));
  nv_get(h, "app", s_apPass, sizeof(s_apPass));
  nvs_get_u8(h, "ch", &s_ch);
  if (s_ch < 1 || s_ch > 13) s_ch = 6;
  if (!s_ap[0] || strlen(s_apPass) < 8) {  // the radio is on: true random numbers
    static const char C[] = "abcdefghjkmnpqrstuvwxyz23456789";  // 31 of them, none that look alike
    auto rnd = [&](char *p, int n) { for (int i = 0; i < n;) { uint8_t r; esp_fill_random(&r, 1); if (r < 248) p[i++] = C[r % 31]; } p[n] = 0; };
    char t[5];
    rnd(t, 4);
    snprintf(s_ap, sizeof(s_ap), "Relay-%s", t);
    rnd(s_apPass, 10);
    nvs_set_str(h, "ap", s_ap);
    nvs_set_str(h, "app", s_apPass);
  }
  nvs_commit(h);
  nvs_close(h);
}
static void save_up() {
  nvs_handle_t h;
  if (nvs_open("relay", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_str(h, "up", s_up);
  nvs_set_str(h, "upp", s_upPass);
  nvs_commit(h);
  nvs_close(h);
}
static void save_ch() {
  nvs_handle_t h;
  if (nvs_open("relay", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_u8(h, "ch", s_ch);
  nvs_commit(h);
  nvs_close(h);
}

// ---------------- counting, and waiting instead of dropping ----------------
// Both interfaces hand their packets to these. When the radio's buffers are full
// the packet waits a little (the queue then fills back towards the sender)
// instead of being dropped, which would slow the sender down far more.
static volatile uint32_t s_down = 0, s_upB = 0, s_waits = 0, s_drops = 0;
static netif_linkoutput_fn s_apOut = nullptr, s_staOut = nullptr;
static err_t IRAM_ATTR out_wait(netif_linkoutput_fn f, struct netif *n, struct pbuf *p) {
  err_t e = f(n, p);
  if (e == ERR_MEM) {
    s_waits = s_waits + 1;
    for (int i = 0; i < 25 && e == ERR_MEM; i++) { vTaskDelay(1); e = f(n, p); }
    if (e != ERR_OK) s_drops = s_drops + 1;
  }
  return e;
}
static err_t IRAM_ATTR ap_out(struct netif *n, struct pbuf *p) {
  const uint32_t l = p->tot_len;
  const err_t e = out_wait(s_apOut, n, p);
  if (e == ERR_OK) s_down = s_down + l;
  return e;
}
static err_t IRAM_ATTR sta_out(struct netif *n, struct pbuf *p) {
  const uint32_t l = p->tot_len;
  const err_t e = out_wait(s_staOut, n, p);
  if (e == ERR_OK) s_upB = s_upB + l;
  return e;
}

// ---------------- Wi-Fi ----------------
static esp_netif_t *s_apIf, *s_staIf;
static volatile bool s_joined = false, s_net = false, s_scanning = false, s_busy = false;
static volatile int s_clients = 0, s_tries = 0, s_reason = 0, s_rtt = -1;
static volatile int64_t s_nextTry = 0, s_apIn = 0;
static char s_ip[16] = "";
static wifi_ap_record_t s_aps[20];
static uint16_t s_apsN = 0;

static void ap_ready() {  // after every start of the access point its interface is new
  struct netif *n = (struct netif *)esp_netif_get_netif_impl(s_apIf);
  if (!n || !netif_is_up(n)) return;
  if (!n->napt) ev("passing on: %s", esp_err_to_name(esp_netif_napt_enable(s_apIf)));
  if (n->linkoutput != ap_out) { s_apOut = n->linkoutput; n->linkoutput = ap_out; }
}
static void sta_ready() {
  struct netif *n = (struct netif *)esp_netif_get_netif_impl(s_staIf);
  if (n && n->linkoutput != sta_out) { s_staOut = n->linkoutput; n->linkoutput = sta_out; }
}
// First a look for the hotspot, on the known channel only: a look at all channels
// throws our own devices out. Now and then at all of them, the hotspot moves.
static volatile bool s_look = false, s_found = false, s_full = false;
static void look() {
  if (!s_up[0]) return;
  const int every = s_clients > 0 ? 8 : 3;
  wifi_scan_config_t sc = {};
  sc.ssid = (uint8_t *)s_up;
  sc.channel = s_full || s_tries % every == every - 1 ? 0 : s_ch;
  sc.scan_time.active.min = 60;
  sc.scan_time.active.max = 100;
  s_full = false;
  s_tries = s_tries + 1;
  s_nextTry = NOW() + 6000;
  s_look = s_scanning = true;
  if (esp_wifi_scan_start(&sc, false) != ESP_OK) s_look = s_scanning = false;
}
static void join() {
  wifi_config_t c = {};
  strncpy((char *)c.sta.ssid, s_up, sizeof(c.sta.ssid));
  strncpy((char *)c.sta.password, s_upPass, sizeof(c.sta.password));
  c.sta.threshold.authmode = s_upPass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
  c.sta.pmf_cfg.capable = true;
  c.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
  c.sta.scan_method = WIFI_FAST_SCAN;
  c.sta.channel = s_ch;  // where it was just seen
  s_busy = true;
  s_nextTry = NOW() + 15000;
  esp_wifi_set_config(WIFI_IF_STA, &c);
  if (esp_wifi_connect() != ESP_OK) { s_busy = false; s_nextTry = NOW() + 3000; }
}
static void on_event(void *, esp_event_base_t base, int32_t id, void *data) {
  if (base == IP_EVENT) {
    if (id == IP_EVENT_STA_GOT_IP) {
      auto *e = (ip_event_got_ip_t *)data;
      snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&e->ip_info.ip));
      s_joined = true;
      s_busy = false;
      s_tries = 0;
      wifi_ap_record_t a;
      if (esp_wifi_sta_get_ap_info(&a) == ESP_OK) {
        if (a.primary != s_ch) { s_ch = a.primary; save_ch(); }
        ev("hotspot joined: ch %d, %d dBm", a.primary, a.rssi);
      }
    }
    return;
  }
  switch (id) {
    case WIFI_EVENT_STA_DISCONNECTED: {
      auto *d = (wifi_event_sta_disconnected_t *)data;
      if (s_joined || d->reason != s_reason) ev("hotspot %s (reason %d, %d dBm)", s_joined ? "lost" : "not joined", d->reason, d->rssi);
      s_reason = d->reason;
      s_joined = s_net = s_busy = false;
      s_ip[0] = 0;
      s_nextTry = NOW() + (s_tries < 6 ? 1000 : 4000);
      break;
    }
    case WIFI_EVENT_AP_START: s_clients = 0; break;
    case WIFI_EVENT_AP_STACONNECTED:
      s_clients = s_clients + 1;
      s_apIn = NOW();
      ev("a device joined (%d now)", (int)s_clients);
      break;
    case WIFI_EVENT_AP_STADISCONNECTED: {
      auto *d = (wifi_event_ap_stadisconnected_t *)data;
      if (s_clients > 0) s_clients = s_clients - 1;
      ev("a device left (reason %d) after %d s, %d now", d->reason, (int)((NOW() - s_apIn) / 1000), (int)s_clients);
      break;
    }
    case WIFI_EVENT_SCAN_DONE: {
      if (s_look) {
        wifi_ap_record_t a[4];
        uint16_t n = 4;
        s_look = false;
        if (esp_wifi_scan_get_ap_records(&n, a) == ESP_OK && n > 0) {  // the strongest comes first
          if (a[0].primary != s_ch) { s_ch = a[0].primary; save_ch(); }
          s_found = true;
        } else s_nextTry = NOW() + (s_tries < 10 ? 1500 : 4000);
        s_scanning = false;
        break;
      }
      uint16_t n = 20;
      s_apsN = esp_wifi_scan_get_ap_records(&n, s_aps) == ESP_OK ? n : 0;
      s_scanning = false;
      break;
    }
    default: break;
  }
}
static void wifi_begin() {
  s_apIf = esp_netif_create_default_wifi_ap();
  s_staIf = esp_netif_create_default_wifi_sta();
  wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&ic));
  esp_wifi_set_storage(WIFI_STORAGE_RAM);
  esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, nullptr);
  esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, nullptr);
  wifi_country_t jp = {};
  memcpy(jp.cc, "JP", 3);
  jp.schan = 1;
  jp.nchan = 13;
  jp.policy = WIFI_COUNTRY_POLICY_MANUAL;
  esp_wifi_set_country(&jp);
  esp_wifi_set_mode(WIFI_MODE_APSTA);
  // our own address and the name server the devices get
  esp_netif_dhcps_stop(s_apIf);
  esp_netif_ip_info_t ip = {};
  ip.ip.addr = ip.gw.addr = esp_ip4addr_aton(HOST);
  ip.netmask.addr = esp_ip4addr_aton("255.255.255.0");
  esp_netif_set_ip_info(s_apIf, &ip);
  uint8_t offer = 1;
  esp_netif_dhcps_option(s_apIf, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &offer, sizeof(offer));
  esp_netif_dns_info_t d = {};
  d.ip.type = ESP_IPADDR_TYPE_V4;
  d.ip.u_addr.ip4.addr = esp_ip4addr_aton("8.8.8.8");
  esp_netif_set_dns_info(s_apIf, ESP_NETIF_DNS_MAIN, &d);
  esp_netif_dhcps_start(s_apIf);
  ESP_ERROR_CHECK(esp_wifi_start());
  load();
  wifi_config_t a = {};
  strncpy((char *)a.ap.ssid, s_ap, sizeof(a.ap.ssid));
  a.ap.ssid_len = strlen(s_ap);
  strncpy((char *)a.ap.password, s_apPass, sizeof(a.ap.password));
  a.ap.channel = s_ch;
  a.ap.authmode = WIFI_AUTH_WPA2_PSK;
  a.ap.pairwise_cipher = WIFI_CIPHER_TYPE_CCMP;
  a.ap.max_connection = 6;
  a.ap.beacon_interval = 100;
  esp_wifi_set_config(WIFI_IF_AP, &a);
  // 20 MHz on both: that is what the iPhone's hotspot and iPads use on 2.4 GHz
  esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20);
  esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT20);
  esp_wifi_set_ps(WIFI_PS_NONE);
  s_nextTry = NOW() + 500;
}
// Is the internet there? A small question to a name server every 10 s. It also
// keeps the hotspot from going to sleep for want of anybody using it.
static void net_task(void *) {
  static const uint8_t Q[] = {0x12, 0x34, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 5, 'a', 'p', 'p', 'l', 'e', 3, 'c', 'o', 'm', 0, 0, 1, 0, 1};
  int miss = 0;
  for (;;) {
    if (!s_joined) { miss = 0; vTaskDelay(500); continue; }
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s >= 0) {
      struct timeval tv = {3, 0};
      setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
      struct sockaddr_in to = {};
      to.sin_family = AF_INET;
      to.sin_port = htons(53);
      to.sin_addr.s_addr = esp_ip4addr_aton("8.8.8.8");
      uint8_t b[256];
      const int64_t t = esp_timer_get_time();
      sendto(s, Q, sizeof(Q), 0, (struct sockaddr *)&to, sizeof(to));
      const int n = recv(s, b, sizeof(b), 0);
      close(s);
      if (n > 12 && b[0] == 0x12 && b[1] == 0x34) {
        miss = 0;
        s_rtt = (int)((esp_timer_get_time() - t) / 1000);
        if (!s_net && s_joined) { s_net = true; ev("internet: there (%d ms)", (int)s_rtt); }
      } else if (++miss >= 3 && s_net) {
        s_net = false;
        ev("internet: no answer");
      }
    }
    vTaskDelay(s_net ? 10000 : 1500);
  }
}

// ---------------- web page (only for devices on the stick's own network) ----------------
static bool from_ap(httpd_req_t *r) {
  struct sockaddr_in a = {};
  socklen_t l = sizeof(a);
  if (getsockname(httpd_req_to_sockfd(r), (struct sockaddr *)&a, &l) == 0 && a.sin_addr.s_addr == esp_ip4addr_aton(HOST)) return true;
  httpd_resp_send_err(r, HTTPD_403_FORBIDDEN, "no");
  return false;
}
static std::string esc(const char *s) {  // for JSON; the page puts it in as text, never as HTML
  std::string o;
  for (; *s; s++) {
    const unsigned char c = *s;
    if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
    else if (c < 32) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
    else o += (char)c;
  }
  return o;
}
static const char PAGE[] = R"H(<!doctype html><html lang=ja><meta charset=utf-8><meta name=viewport content="width=device-width,initial-scale=1"><title>Stick Relay</title>
<style>body{font-family:system-ui,sans-serif;background:#0b0f17;color:#e6f2f0;max-width:640px;margin:20px auto;padding:0 16px;line-height:1.7}h1{color:#f5b53a;font-size:1.4rem}h2{font-size:1.1rem;color:#9fd4df;margin-top:28px}
button,input{font-size:1rem;padding:12px;border-radius:10px;border:1px solid #3a5565;background:#111826;color:#e6f2f0;box-sizing:border-box}input{width:100%;margin:6px 0}button.go{border-color:#f5b53a;color:#f5b53a}
.n{display:block;width:100%;text-align:left;margin:6px 0}.n.on{border-color:#5fd38a}pre{white-space:pre-wrap;font-size:12px;background:#111826;padding:10px;border-radius:8px}a{color:#9fd4df}small{color:#8aa}</style>
<h1>スティック中継器</h1><p id=st>...</p>
<h2>1. iPhone をえらぶ</h2><p><small>iPhone の「設定 → インターネット共有」を開いたままにして、「互換性を優先」をオンにしてください。</small></p>
<button onclick=scan()>さがす</button><div id=l></div>
<input id=s placeholder="ネットワーク名（iPhone の名前）" autocapitalize=off autocorrect=off><input id=p type=password placeholder="インターネット共有のパスワード" autocapitalize=off autocorrect=off autocomplete=off>
<label><input type=checkbox style="width:auto" onchange="$('p').type=this.checked?'text':'password'"> パスワードを見る</label><br><button class=go onclick=save()>つなぐ</button> <span id=m></span>
<h2>2. 速度テスト</h2><button class=go id=go onclick=test()>はじめる</button><p>スティック → この機器：<b id=b>-</b></p><p>インターネット → この機器：<b id=c>-</b></p>
<h2>記録</h2><button onclick=log()>見る</button><pre id=g></pre>
<h2>プログラムの更新</h2><button class=go id=nb onclick=net()>ネットから更新</button> <span id=nu></span><p><small>ファイルから更新（パソコン向け）</small></p><input type=file id=f><button onclick=up()>更新する</button> <span id=u></span>
<script>
const $=i=>document.getElementById(i),nap=t=>new Promise(r=>setTimeout(r,t)),mb=x=>x?(x/1000).toFixed(1)+' Mbps':'測れませんでした';
async function st(){try{const j=await(await fetch('/st')).json();$('st').textContent=(j.joined?(j.net?'インターネットに出られます':'iPhone につながりました。インターネットを確かめています'):(j.set?'iPhone をさがしています':'iPhone がまだ決まっていません'))+(j.joined?'（ch '+j.ch+'、'+j.rssi+' dBm）':'')+'　つないだ機器 '+j.n+' 台　版 '+j.ver}catch(e){}}
async function scan(){$('l').textContent='さがしています…';try{await fetch('/scan?go=1')}catch(e){}for(let i=0;i<12;i++){await nap(1500);try{const j=await(await fetch('/scan')).json();if(j.busy)continue;$('l').textContent=j.l.length?'':'見つかりませんでした';
for(const a of j.l){const b=document.createElement('button');b.className='n';b.textContent=a.s+'　'+a.r+' dBm';b.onclick=()=>{$('s').value=a.s;document.querySelectorAll('.n').forEach(x=>x.classList.remove('on'));b.classList.add('on');$('p').focus()};$('l').appendChild(b)}return}catch(e){}}$('l').textContent='見つかりませんでした。もう一度お試しください'}
async function save(){if(!$('s').value){$('m').textContent='iPhone をえらんでください';return}if($('p').value&&$('p').value.length<8){$('m').textContent='パスワードは 8 文字以上です';return}$('m').textContent='つないでいます…';try{const r=await fetch('/save',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({s:$('s').value,p:$('p').value})});if(r.ok)$('p').value='';$('m').textContent=r.ok?'保存しました。一度 Wi-Fi が切れることがあります':'保存できませんでした'}catch(e){$('m').textContent='つなぎなおしています'}}
async function dl(u,n,ms){const ac=new AbortController();let got=0,base=0,t0=0;const s=performance.now();const stop=setTimeout(()=>ac.abort(),ms);
const one=async()=>{try{while(performance.now()-s<ms){const r=await fetch(u+'?x='+Math.random(),{signal:ac.signal,cache:'no-store'});if(!r.ok)return;const d=r.body.getReader();for(;;){const v=await d.read();if(v.done)break;got+=v.value.length;const t=performance.now();if(!t0&&t-s>1500){t0=t;base=got}}}}catch(e){}};
await Promise.all(Array.from({length:n},one));clearTimeout(stop);const e=performance.now();return t0&&e>t0?(got-base)*8/(e-t0):0}
async function test(){$('go').disabled=true;$('b').textContent='測定中…';$('c').textContent='-';const b=await dl('/data',1,8000);$('b').textContent=mb(b);await nap(1000);$('c').textContent='測定中…';const c=await dl('https://raw.githubusercontent.com/xcygnus764/Bluetti-Tab5/main/ota/beta/bluetti-tab5.bin',3,10000);$('c').textContent=mb(c);try{await fetch('/st?b='+Math.round(b)+'&c='+Math.round(c))}catch(e){}$('go').disabled=false}
async function log(){try{$('g').textContent=await(await fetch('/log')).text()}catch(e){}}
async function net(){$('nb').disabled=true;$('nu').textContent='確かめています…';try{await fetch('/net',{method:'POST',headers:{'Content-Type':'application/json'},body:'{}'})}catch(e){}
for(let i=0;i<200;i++){await nap(1000);try{const j=await(await fetch('/net')).json();if(j.st==1){$('nu').textContent='ダウンロード中 '+j.pct+'%';continue}$('nu').textContent=j.st==2?'もう最新です':j.st==3?'できました。再起動します。1 分ほどで Wi-Fi が戻ります':'更新できませんでした：'+j.why;break}catch(e){}}$('nb').disabled=false}
async function up(){const f=$('f').files[0];if(!f)return;$('u').textContent='送っています…';try{const r=await fetch('/update',{method:'POST',headers:{'Content-Type':'application/octet-stream'},body:f});$('u').textContent=r.ok?'できました。再起動します':'書き込めませんでした：'+await r.text()}catch(e){$('u').textContent='途中で切れました'}}
st();setInterval(st,3000)</script>)H";
static esp_err_t h_root(httpd_req_t *r) {
  if (!from_ap(r)) return ESP_OK;
  httpd_resp_set_type(r, "text/html; charset=utf-8");
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  return httpd_resp_send(r, PAGE, sizeof(PAGE) - 1);
}
static esp_err_t json(httpd_req_t *r, const std::string &s) {
  httpd_resp_set_type(r, "application/json");
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  return httpd_resp_send(r, s.data(), s.size());
}
static esp_err_t h_st(httpd_req_t *r) {
  if (!from_ap(r)) return ESP_OK;
  char q[48] = "", v[12];
  httpd_req_get_url_query_str(r, q, sizeof(q));
  if (httpd_query_key_value(q, "b", v, sizeof(v)) == ESP_OK) {
    const int b = atoi(v), c = httpd_query_key_value(q, "c", v, sizeof(v)) == ESP_OK ? atoi(v) : 0;
    ev("speed: stick to device %d.%d, internet to device %d.%d Mbps (waits %u, drops %u, RAM low %u)", b / 1000, b / 100 % 10, c / 1000, c / 100 % 10,
       (unsigned)s_waits, (unsigned)s_drops, (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
  }
  wifi_ap_record_t a = {};
  if (s_joined) esp_wifi_sta_get_ap_info(&a);
  char b[200];
  snprintf(b, sizeof(b), "{\"joined\":%d,\"net\":%d,\"set\":%d,\"ch\":%d,\"rssi\":%d,\"n\":%d,\"ver\":\"%s\"}", s_joined, s_net, s_up[0] ? 1 : 0, a.primary, a.rssi, (int)s_clients, FW_VER);
  return json(r, b);
}
static volatile bool s_wantScan = false;
static esp_err_t h_scan(httpd_req_t *r) {
  if (!from_ap(r)) return ESP_OK;
  char q[16] = "";
  httpd_req_get_url_query_str(r, q, sizeof(q));
  if (strstr(q, "go=1")) { s_wantScan = true; return json(r, "{\"busy\":1,\"l\":[]}"); }
  if (s_scanning || s_wantScan) return json(r, "{\"busy\":1,\"l\":[]}");
  std::string o = "{\"busy\":0,\"l\":[";
  bool first = true;
  for (int i = 0; i < s_apsN; i++) {
    const char *n = (const char *)s_aps[i].ssid;
    if (!n[0] || !strcmp(n, s_ap)) continue;
    bool dup = false;
    for (int k = 0; k < i; k++) dup |= !strcmp((const char *)s_aps[k].ssid, n);
    if (dup) continue;
    if (!first) o += ',';
    first = false;
    o += "{\"s\":\"" + esc(n) + "\",\"r\":" + std::to_string(s_aps[i].rssi) + "}";
  }
  return json(r, o + "]}");
}
// {"s":"...","p":"..."} as JSON.stringify writes it
static bool jstr(const char *b, const char *key, char *out, size_t n) {
  char k[8];
  snprintf(k, sizeof(k), "\"%s\":\"", key);
  const char *p = strstr(b, k);
  if (!p) return false;
  p += strlen(k);
  size_t o = 0;
  while (*p && *p != '"') {
    unsigned c = (unsigned char)*p++;
    if (c == '\\') {
      c = (unsigned char)*p;
      if (!c) return false;
      p++;
      if (c == 'u') return false;  // control characters: not in a Wi-Fi name
      if (c != '"' && c != '\\' && c != '/') return false;
    }
    if (o + 1 >= n) return false;
    out[o++] = (char)c;
  }
  out[o] = 0;
  return *p == '"';
}
static volatile bool s_newUp = false;
static esp_err_t h_save(httpd_req_t *r) {
  if (!from_ap(r)) return ESP_OK;
  char ct[40] = "", b[512];
  // a foreign web page cannot send this type without asking first, and is not allowed to
  if (httpd_req_get_hdr_value_str(r, "Content-Type", ct, sizeof(ct)) != ESP_OK || strncmp(ct, "application/json", 16)) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "type");
  int n = 0;
  while (n < (int)r->content_len && n < (int)sizeof(b) - 1) {
    const int k = httpd_req_recv(r, b + n, sizeof(b) - 1 - n);
    if (k <= 0) return ESP_FAIL;
    n += k;
  }
  b[n] = 0;
  char s[33], p[65];
  // the password comes second: looked for behind the name, so a name cannot pose as one
  if (!jstr(b, "s", s, sizeof(s)) || !s[0]) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "name");
  const char *t = nullptr;
  for (const char *x = b; (x = strstr(x, "\",\"p\":\"")); x++) t = x;
  if (!t || !jstr(t, "p", p, sizeof(p)) || (p[0] && strlen(p) < 8)) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "password");
  strcpy(s_up, s);
  strcpy(s_upPass, p);
  save_up();
  ev("a hotspot was chosen");
  httpd_resp_sendstr(r, "ok");
  s_newUp = true;
  return ESP_OK;
}
static esp_err_t h_data(httpd_req_t *r) {  // as fast as it goes, 9 s at most
  if (!from_ap(r)) return ESP_OK;
  static char *buf = nullptr;
  const int N = 8192;
  if (!buf) {
    buf = (char *)heap_caps_malloc(N, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!buf) return ESP_FAIL;
    for (int i = 0; i < N; i++) buf[i] = (char)(i * 31 + (i >> 5));
  }
  httpd_resp_set_type(r, "application/octet-stream");
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  const int64_t t0 = NOW();
  esp_err_t e = ESP_OK;
  while (e == ESP_OK && NOW() - t0 < 9000) e = httpd_resp_send_chunk(r, buf, N);
  if (e == ESP_OK) httpd_resp_send_chunk(r, nullptr, 0);
  return e;
}
static esp_err_t h_log(httpd_req_t *r) {
  if (!from_ap(r)) return ESP_OK;
  std::string o = std::string("Stick Relay ") + FW_VER;
  char b[160];
  snprintf(b, sizeof(b), "\nstart reason %d, free %u (lowest %u), PSRAM %u, waits %u, drops %u, answer %d ms\n\n", (int)esp_reset_reason(), (unsigned)esp_get_free_internal_heap_size(),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)s_waits, (unsigned)s_drops, (int)s_rtt);
  o += b;
  const unsigned n = s_logN, from = n > 80 ? n - 80 : 0;
  for (unsigned i = from; i < n; i++) {
    char l[112];
    portENTER_CRITICAL(&s_logMux);
    memcpy(l, s_log[i % 80], sizeof(l));
    portEXIT_CRITICAL(&s_logMux);
    o += l;
    o += '\n';
  }
  httpd_resp_set_type(r, "text/plain; charset=utf-8");
  return httpd_resp_send(r, o.data(), o.size());
}
static volatile int64_t s_rebootAt = 0;
static esp_err_t h_update(httpd_req_t *r) {
  if (!from_ap(r)) return ESP_OK;
  char ct[40] = "";
  if (httpd_req_get_hdr_value_str(r, "Content-Type", ct, sizeof(ct)) != ESP_OK || strncmp(ct, "application/octet-stream", 24)) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "type");
  const esp_partition_t *p = esp_ota_get_next_update_partition(nullptr);
  esp_ota_handle_t h = 0;
  const char *why = nullptr;
  if (!p || r->content_len < 100000 || r->content_len > p->size) why = "size";
  else if (esp_ota_begin(p, OTA_WITH_SEQUENTIAL_WRITES, &h) != ESP_OK) why = "begin";
  static char b[2048];
  int left = r->content_len, slow = 0;
  while (!why && left > 0) {
    const int k = httpd_req_recv(r, b, left < (int)sizeof(b) ? left : (int)sizeof(b));
    if (k == HTTPD_SOCK_ERR_TIMEOUT && ++slow < 5) continue;
    if (k <= 0) { esp_ota_abort(h); return ESP_FAIL; }
    if (esp_ota_write(h, b, k) != ESP_OK) why = "write";
    left -= k;
  }
  esp_app_desc_t d;
  if (!why && esp_ota_end(h) != ESP_OK) why = "not a program for this stick";
  else if (!why && (esp_ota_get_partition_description(p, &d) != ESP_OK || strcmp(d.project_name, "stick-relay"))) why = "another program";
  if (!why && esp_ota_set_boot_partition(p) != ESP_OK) why = "boot";
  if (why) { ev("update: %s", why); return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, why); }
  httpd_resp_sendstr(r, "ok");
  s_rebootAt = NOW() + 1500;
  return ESP_OK;
}
// From GitHub, over the hotspot: app.txt = "<version> <size> <md5>" of stick-relay.bin
#define OTA_BASE "https://raw.githubusercontent.com/xcygnus764/Bluetti-Tab5/main/ota/stick/"
static volatile int s_upSt = 0, s_upPct = 0;  // 0 idle, 1 busy, 2 up to date, 3 written, 4 failed
static char s_upWhy[64] = "";
static esp_http_client_handle_t gh_open(const char *leaf) {
  char u[160];
  snprintf(u, sizeof(u), OTA_BASE "%s?cb=%u", leaf, (unsigned)NOW());
  esp_http_client_config_t c = {};
  c.url = u;
  c.crt_bundle_attach = esp_crt_bundle_attach;
  c.timeout_ms = 15000;
  esp_http_client_handle_t h = esp_http_client_init(&c);
  if (h && esp_http_client_open(h, 0) == ESP_OK) {
    esp_http_client_fetch_headers(h);
    if (esp_http_client_get_status_code(h) == 200) return h;
  }
  if (h) esp_http_client_cleanup(h);
  return nullptr;
}
static const char *net_update() {  // nullptr = written
  char l[96] = "", ver[24] = "", md[33] = "";
  int size = 0;
  esp_http_client_handle_t h = gh_open("app.txt");
  if (!h) return "GitHub につながりません";
  int n = esp_http_client_read_response(h, l, sizeof(l) - 1);
  esp_http_client_cleanup(h);
  if (n < 0) n = 0;
  l[n] = 0;
  const esp_partition_t *p = esp_ota_get_next_update_partition(nullptr);
  if (!p || sscanf(l, "%23s %d %32[0-9a-f]", ver, &size, md) != 3 || strlen(md) != 32 || size < 100000 || size > (int)p->size) return "版のファイルが読めません";
  if (!strcmp(ver, FW_VER)) { s_upSt = 2; return nullptr; }
  h = gh_open("stick-relay.bin");
  if (!h) return "ダウンロードできません";
  esp_ota_handle_t o = 0;
  char *b = (char *)malloc(4096);
  const char *why = !b || esp_ota_begin(p, OTA_WITH_SEQUENTIAL_WRITES, &o) != ESP_OK ? "書き込みを始められません" : nullptr;
  const bool begun = !why;
  mbedtls_md5_context m;
  mbedtls_md5_init(&m);
  mbedtls_md5_starts(&m);
  int got = 0;
  while (!why && got < size) {
    const int k = esp_http_client_read(h, b, 4096);
    if (k <= 0) { why = "途中で切れました"; break; }
    mbedtls_md5_update(&m, (uint8_t *)b, k);
    if (esp_ota_write(o, b, k) != ESP_OK) why = "書き込めません";
    got += k;
    s_upPct = (int)((int64_t)got * 100 / size);
  }
  uint8_t d[16];
  char x[33];
  mbedtls_md5_finish(&m, d);
  mbedtls_md5_free(&m);
  for (int i = 0; i < 16; i++) snprintf(x + 2 * i, 3, "%02x", d[i]);
  free(b);
  esp_http_client_cleanup(h);
  if (!why && (got != size || strcmp(x, md))) why = "中身が合いません";
  if (why) { if (begun) esp_ota_abort(o); return why; }
  esp_app_desc_t a;
  if (esp_ota_end(o) != ESP_OK || esp_ota_get_partition_description(p, &a) != ESP_OK || strcmp(a.project_name, "stick-relay")) return "このスティック用ではありません";
  if (esp_ota_set_boot_partition(p) != ESP_OK) return "切り替えられません";
  s_upSt = 3;
  return nullptr;
}
static esp_err_t h_net(httpd_req_t *r) {  // POST: start, GET: how it goes
  if (!from_ap(r)) return ESP_OK;
  if (r->method == HTTP_POST) {
    char ct[40] = "";
    if (httpd_req_get_hdr_value_str(r, "Content-Type", ct, sizeof(ct)) != ESP_OK || strncmp(ct, "application/json", 16)) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "type");
    if (s_upSt != 1 && s_upSt != 3) {
      s_upPct = 0;
      s_upWhy[0] = 0;
      s_upSt = 1;
      if (xTaskCreatePinnedToCore([](void *) {
            const char *w = net_update();
            if (w) { snprintf(s_upWhy, sizeof(s_upWhy), "%s", w); s_upSt = 4; ev("update from the net failed"); }
            else if (s_upSt == 3) { ev("update written"); s_rebootAt = NOW() + 4000; }
            vTaskDelete(nullptr);
          }, "netup", 8192, nullptr, 3, nullptr, 1) != pdPASS) { s_upSt = 4; snprintf(s_upWhy, sizeof(s_upWhy), "メモリが足りません"); }
    }
  }
  char b[120];
  snprintf(b, sizeof(b), "{\"st\":%d,\"pct\":%d,\"why\":\"%s\"}", (int)s_upSt, (int)s_upPct, s_upWhy);
  return json(r, b);
}
static void web_begin() {
  httpd_config_t c = HTTPD_DEFAULT_CONFIG();
  c.stack_size = 8192;
  c.max_uri_handlers = 12;
  c.lru_purge_enable = true;
  c.recv_wait_timeout = 8;
  httpd_handle_t h = nullptr;
  if (httpd_start(&h, &c) != ESP_OK) { ev("web page did not start"); return; }
  auto on = [&](const char *u, httpd_method_t m, esp_err_t (*f)(httpd_req_t *)) {
    httpd_uri_t x = {};
    x.uri = u; x.method = m; x.handler = f;
    httpd_register_uri_handler(h, &x);
  };
  on("/", HTTP_GET, h_root);
  on("/st", HTTP_GET, h_st);
  on("/scan", HTTP_GET, h_scan);
  on("/save", HTTP_POST, h_save);
  on("/data", HTTP_GET, h_data);
  on("/log", HTTP_GET, h_log);
  on("/update", HTTP_POST, h_update);
  on("/net", HTTP_POST, h_net);
  on("/net", HTTP_GET, h_net);
}

// ---------------- screen ----------------
static M5Canvas s_cv(&M5.Display);
static int s_page = 0;  // 0 state, 1 join (QR), 2 address (QR)
static float s_mbD = 0, s_mbU = 0, s_mbMax = 0;
#include "screen.h"
static void draw() {
  View v = {};
  v.page = s_page;
  v.set = s_up[0];
  v.joined = s_joined;
  v.net = s_net;
  v.clients = s_clients;
  v.d = s_mbD; v.u = s_mbU; v.max = s_mbMax;
  v.bat = M5.Power.getBatteryLevel();
  wifi_ap_record_t a;
  if (s_joined && esp_wifi_sta_get_ap_info(&a) == ESP_OK) { v.ch = a.primary; v.rssi = a.rssi; }
  v.ap = s_ap; v.pass = s_apPass; v.host = HOST;
  v.badPass = !s_joined && (s_reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT || s_reason == WIFI_REASON_HANDSHAKE_TIMEOUT || s_reason == WIFI_REASON_AUTH_FAIL);
  paint(s_cv, v);
  s_cv.pushSprite(0, 0);
}

extern "C" void app_main(void) {
  s_log = (char (*)[112])heap_caps_calloc_prefer(80, 112, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_8BIT);
  esp_err_t e = nvs_flash_init();
  if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) { nvs_flash_erase(); nvs_flash_init(); }
  auto cfg = M5.config();
  cfg.internal_spk = false;
  cfg.internal_mic = false;
  cfg.internal_imu = false;
  M5.begin(cfg);
  M5.Display.setRotation(1);
  M5.Display.setBrightness(110);
  s_cv.setColorDepth(16);
  s_cv.setPsram(true);
  if (!s_cv.createSprite(M5.Display.width(), M5.Display.height())) { s_cv.setPsram(false); s_cv.createSprite(M5.Display.width(), M5.Display.height()); }
  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  wifi_begin();
  web_begin();
  xTaskCreatePinnedToCore(net_task, "net", 4096, nullptr, 3, nullptr, 1);
  if (!s_up[0]) s_page = 1;
  ev("started, version %s, reason %d", FW_VER, (int)esp_reset_reason());

  int64_t sec = NOW(), touched = NOW();
  uint32_t d0 = s_down, u0 = s_upB;
  bool dim = false, dark = false, okd = false, redraw = true;
  for (;;) {
    vTaskDelay(20);
    const int64_t t = NOW();
    M5.update();
    // A: next page. B: screen off / on. B held 5 s: forget the iPhone.
    const bool any = M5.BtnA.wasPressed() || M5.BtnB.wasPressed();
    if (any) touched = t;
    if (M5.BtnA.wasClicked()) {
      if (dark) dark = false; else s_page = (s_page + 1) % 3;
      redraw = true;
    }
    if (M5.BtnB.wasClicked()) { dark = !dark; redraw = true; }
    if (M5.BtnB.pressedFor(5000) && s_up[0]) {
      s_up[0] = s_upPass[0] = 0;
      save_up();
      ev("the hotspot was forgotten");
      esp_wifi_disconnect();
      s_page = 1;
      dark = false;
      redraw = true;
    }
    const bool nd = t - touched > 60000;
    static int lit = -1;
    dim = nd;
    const int want = dark ? 0 : dim ? 30 : 110;
    if (want != lit) { lit = want; M5.Display.setBrightness(want); }

    if (s_newUp) {
      s_newUp = false;
      s_tries = 0;
      s_full = true;  // its channel is not known: a look at all of them first
      s_reason = 0;
      s_busy = false;
      esp_wifi_disconnect();
      s_nextTry = t + 800;
      s_page = 0;
      redraw = true;
    }
    if (s_wantScan && !s_scanning) {
      if (s_busy) { esp_wifi_disconnect(); s_busy = false; vTaskDelay(100); }
      s_nextTry = t + 6000;
      s_apsN = 0;
      wifi_scan_config_t sc = {};
      sc.scan_time.active.min = 60;
      sc.scan_time.active.max = 100;
      s_scanning = true;
      s_wantScan = false;
      if (esp_wifi_scan_start(&sc, false) != ESP_OK) s_scanning = false;
    }
    if (s_found) { s_found = false; if (!s_joined && s_up[0]) join(); }
    else if (!s_joined && s_up[0] && !s_scanning && !s_wantScan && t >= s_nextTry) look();
    if (s_rebootAt && t >= s_rebootAt) esp_restart();

    if (t - sec >= 1000) {
      const float ms = (float)(t - sec);
      const uint32_t d = s_down, u = s_upB;
      s_mbD = (d - d0) * 8 / ms / 1000;
      s_mbU = (u - u0) * 8 / ms / 1000;
      if (s_mbD > s_mbMax) s_mbMax = s_mbD;
      d0 = d; u0 = u; sec = t;
      ap_ready();
      sta_ready();
      if (!okd && t > 30000) { okd = true; esp_ota_mark_app_valid_cancel_rollback(); }
      redraw = true;
    }
    if (redraw && !dark) { redraw = false; draw(); }
  }
}
