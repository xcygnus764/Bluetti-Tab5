#include "bluetti_crash.h"

#include <cstdio>
#include <cstring>

#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_private/panic_internal.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "riscv/rvruntime-frames.h"

extern "C" {
extern bool g_panic_abort;
extern char *g_panic_abort_details;
void __real_esp_panic_handler(panic_info_t *info);
void __wrap_esp_panic_handler(panic_info_t *info);
}

struct crash_t {
  uint32_t magic, pc, ra, val;
  uint32_t trace[20];
  uint8_t n, core;
  char task[16], what[120];
};
static RTC_NOINIT_ATTR crash_t s_c;
static const uint32_t MAGIC = 0xC4A54E01;

// The program runs from PSRAM (0x48000000...), which ESP-IDF's own address
// checks do not count as code.
extern "C" char _instruction_reserved_end, _iram_text_start, _iram_text_end;
static bool readable(const void *p) {
  const uint32_t a = (uint32_t)p;
  return (a >= 0x48000000 && a < 0x4A000000) || (a >= 0x4FF00000 && a < 0x4FFC0000);
}
static bool code(uint32_t a) {
  return (a >= 0x48000100 && a < (uint32_t)&_instruction_reserved_end) || (a >= (uint32_t)&_iram_text_start && a < (uint32_t)&_iram_text_end);
}
static void copy(char *d, size_t n, const char *s) {
  size_t k = 0;
  while (k + 1 < n && readable(s + k) && s[k]) { d[k] = s[k] >= 32 && s[k] < 127 ? s[k] : ' '; k++; }
  d[k] = 0;
}
void __wrap_esp_panic_handler(panic_info_t *info) {
  if (s_c.magic != MAGIC) {  // the first one counts
    memset(&s_c, 0, sizeof(s_c));
    s_c.core = (uint8_t)info->core;
    s_c.pc = (uint32_t)info->addr;
    copy(s_c.what, sizeof(s_c.what), g_panic_abort ? g_panic_abort_details : info->reason);
    s_c.magic = MAGIC;  // from here on it is worth reading, whatever happens below
    TaskHandle_t t = xTaskGetCurrentTaskHandleForCore(info->core);
    if (t) copy(s_c.task, sizeof(s_c.task), pcTaskGetName(t));
    const RvExcFrame *f = (const RvExcFrame *)info->frame;
    if (f && readable(f)) {
      s_c.ra = (uint32_t)f->ra;
      s_c.val = (uint32_t)f->mtval;
      const uint32_t *sp = (const uint32_t *)((uint32_t)f->sp & ~3u);
      for (int k = 0; k < 700 && s_c.n < 20; k++) {  // whatever looks like a return address
        if (!readable(sp + k)) break;
        const uint32_t v = sp[k];
        if (!(v & 1) && code(v)) s_c.trace[s_c.n++] = v;
      }
    }
  }
  __real_esp_panic_handler(info);
}

void bluetti_crash_report(void (*line)(const char *)) {
  if (s_c.magic == MAGIC) {
    char b[200];
    s_c.task[sizeof(s_c.task) - 1] = s_c.what[sizeof(s_c.what) - 1] = 0;
    snprintf(b, sizeof(b), "crash: task %s core %u: %s", s_c.task, s_c.core, s_c.what);
    line(b);
    int n = snprintf(b, sizeof(b), "crash: pc %08lx ra %08lx val %08lx", (unsigned long)s_c.pc, (unsigned long)s_c.ra, (unsigned long)s_c.val);
    line(b);
    for (int k = 0; k < s_c.n && k < 20;) {
      n = snprintf(b, sizeof(b), "crash:");
      for (int i = 0; i < 10 && k < s_c.n && k < 20; i++, k++) n += snprintf(b + n, sizeof(b) - n, " %08lx", (unsigned long)s_c.trace[k]);
      line(b);
    }
  }
  memset(&s_c, 0, sizeof(s_c));
}
