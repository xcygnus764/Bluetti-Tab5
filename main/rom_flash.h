// Writes firmware to an ESP32-S3 through its built-in ROM bootloader, the same
// way esptool does with --no-stub. Plain C++ without ESP-IDF, so it can be
// tested on a PC: the caller supplies the serial port as an Io object.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace romflash {

struct Io {
  virtual bool write(const uint8_t *d, size_t n) = 0;
  virtual size_t read(uint8_t *d, size_t n, uint32_t ms) = 0;  // up to n bytes, 0 = nothing within ms
  virtual void lines(bool dtr, bool rts) = 0;
  virtual void delay(uint32_t ms) = 0;
  virtual uint32_t now() = 0;                  // ms
  virtual void drop_input() = 0;
  virtual void stage(int st, int pct) = 0;     // ST_*, progress
  virtual ~Io() {}
};

enum { ST_CONNECT, ST_ERASE, ST_WRITE, ST_VERIFY };
enum Result { OK = 0, NO_CONNECT, WRONG_CHIP, WRITE_FAILED, BAD_MD5 };

struct Part { uint32_t off, len; char md5[33]; };

class Flasher {
 public:
  explicit Flasher(Io &io) : io_(io) {}
  int last_error() const { return err_; }  // command << 8 | ROM reason (0xFF = no answer)

  // The parts of img (offset in img = flash address, 4 KB steps) that are written;
  // what lies between them stays as it is. len: multiple of 4, md5 = 32 hex digits.
  Result run(const uint8_t *img, const Part *parts, int nparts) {
    io_.stage(ST_CONNECT, 0);
    if (!connect()) return NO_CONNECT;
    uint32_t magic = 0;
    if (!read_reg(0x40001000, &magic)) return NO_CONNECT;
    if (magic != 9) return WRONG_CHIP;  // 9 = ESP32-S3
    // The watchdogs survive the USB reset and would restart the chip midway.
    bool ok = write_reg(0x600080B0, 0x50D83AA1) && write_reg(0x60008098, 0) && write_reg(0x600080B0, 0);
    uint32_t swd = 0;
    ok = ok && write_reg(0x600080B8, 0x8F1D312A) && read_reg(0x600080B4, &swd) &&
         write_reg(0x600080B4, swd | (1u << 31)) && write_reg(0x600080B8, 0);
    if (!ok) return WRITE_FAILED;

    uint8_t attach[8] = {0};
    const uint32_t spi[6] = {0, 16u << 20, 64 << 10, 4 << 10, 256, 0xFFFF};
    if (!cmd(0x0D, attach, 8, 0, 3000)) return WRITE_FAILED;
    if (!cmd32(0x0B, spi, 6, 3000)) return WRITE_FAILED;

    static_assert(sizeof(pl_) >= 16 + BLOCK, "payload buffer");
    size_t total = 0, done = 0;
    for (int p = 0; p < nparts; p++) total += parts[p].len;
    for (int p = 0; p < nparts; p++) {
      const uint32_t off = parts[p].off, len = parts[p].len;
      if (p == 0) io_.stage(ST_ERASE, 0);
      const uint32_t blocks = (len + BLOCK - 1) / BLOCK;
      const uint32_t begin[5] = {len, blocks, BLOCK, off, 0};
      if (!cmd32(0x02, begin, 5, 15000 + len / 25)) return WRITE_FAILED;  // erases this part first
      for (uint32_t i = 0; i < blocks; i++) {
        io_.stage(ST_WRITE, (int)((uint64_t)done * 100 / total));
        size_t at = (size_t)i * BLOCK, n = len - at < BLOCK ? len - at : BLOCK;
        memset(pl_, 0, 16);
        put32(pl_, BLOCK);
        put32(pl_ + 4, i);
        memcpy(pl_ + 16, img + off + at, n);
        memset(pl_ + 16 + n, 0xFF, BLOCK - n);
        uint8_t chk = 0xEF;
        for (size_t k = 0; k < BLOCK; k++) chk ^= pl_[16 + k];
        int t = 0;
        while (!cmd(0x03, pl_, 16 + BLOCK, chk, 3000))
          if (++t == 3) return WRITE_FAILED;
        done += n;
      }
    }
    io_.stage(ST_VERIFY, 0);
    for (int p = 0; p < nparts; p++) {
      const uint32_t m[4] = {parts[p].off, parts[p].len, 0, 0};
      if (!cmd32(0x13, m, 4, 10000 + parts[p].len / 100)) return WRITE_FAILED;
      if (rlen_ < 32 || memcmp(rd_, parts[p].md5, 32) != 0) return BAD_MD5;
    }
    write_reg(0x6000812C, 0, 1);  // do not come back in download mode
    restart();
    return OK;
  }
  void restart() {
    io_.lines(false, true);
    io_.delay(200);
    io_.lines(false, false);
  }

 private:
  static const uint32_t BLOCK = 1024;
  Io &io_;
  int err_ = 0;
  uint8_t pl_[16 + BLOCK];
  uint8_t out_[256];
  size_t on_ = 0;
  bool wok_ = true;
  uint8_t f_[128];  // one reply frame
  uint8_t in_[64];
  size_t in_n_ = 0, in_at_ = 0;
  const uint8_t *rd_ = nullptr;
  size_t rlen_ = 0;
  uint32_t rval_ = 0;

  static void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = v >> (8 * i);
  }
  void out(uint8_t b) {
    out_[on_++] = b;
    if (on_ == sizeof(out_)) flush();
  }
  void flush() {
    if (on_ && wok_) wok_ = io_.write(out_, on_);
    on_ = 0;
  }
  void esc(const uint8_t *d, size_t n) {
    while (n--) {
      uint8_t b = *d++;
      if (b == 0xC0) { out(0xDB); out(0xDC); }
      else if (b == 0xDB) { out(0xDB); out(0xDD); }
      else out(b);
    }
  }
  int get(uint32_t until) {
    if (in_at_ == in_n_) {
      int32_t left = (int32_t)(until - io_.now());
      if (left <= 0) return -1;
      in_at_ = 0;
      in_n_ = io_.read(in_, sizeof(in_), left);
      if (!in_n_) return -1;
    }
    return in_[in_at_++];
  }
  // Next non-empty frame between two 0xC0; text printed by the ROM is skipped.
  int frame(uint32_t until) {
    size_t n = 0;
    bool in = false;
    for (;;) {
      int b = get(until);
      if (b < 0) return -1;
      if (b == 0xC0) {
        if (in && n) return (int)n;
        in = true;
        n = 0;
        continue;
      }
      if (!in) continue;
      if (b == 0xDB) {
        b = get(until);
        if (b < 0) return -1;
        b = b == 0xDC ? 0xC0 : 0xDB;
      }
      if (n < sizeof(f_)) f_[n++] = (uint8_t)b;
    }
  }
  bool cmd(uint8_t op, const uint8_t *d, size_t n, uint32_t chk, uint32_t ms) {
    uint8_t h[8] = {0, op, (uint8_t)n, (uint8_t)(n >> 8)};
    put32(h + 4, chk);
    wok_ = true;
    on_ = 0;
    out(0xC0);
    esc(h, 8);
    esc(d, n);
    out(0xC0);
    flush();
    err_ = op << 8 | 0xFF;
    if (!wok_) return false;
    uint32_t until = io_.now() + ms;
    for (;;) {
      int k = frame(until);
      if (k < 0) return false;
      if (k < 12 || f_[0] != 1 || f_[1] != op) continue;  // e.g. the extra SYNC replies
      rval_ = f_[4] | f_[5] << 8 | f_[6] << 16 | (uint32_t)f_[7] << 24;
      rd_ = f_ + 8;
      rlen_ = k - 12;  // the last four bytes are the status
      const uint8_t *st = f_ + k - 4;
      err_ = op << 8 | st[1];
      return st[0] == 0;
    }
  }
  bool cmd32(uint8_t op, const uint32_t *v, int cnt, uint32_t ms) {
    uint8_t b[32];
    for (int i = 0; i < cnt; i++) put32(b + 4 * i, v[i]);
    return cmd(op, b, 4 * cnt, 0, ms);
  }
  bool read_reg(uint32_t a, uint32_t *v) {
    if (!cmd32(0x0A, &a, 1, 3000)) return false;
    *v = rval_;
    return true;
  }
  bool write_reg(uint32_t a, uint32_t v, uint32_t mask = 0xFFFFFFFF) {
    const uint32_t w[4] = {a, v, mask, 0};
    return cmd32(0x09, w, 4, 3000);
  }
  bool sync() {
    uint8_t s[36];
    memset(s, 0x55, sizeof(s));
    memcpy(s, "\x07\x07\x12\x20", 4);
    in_n_ = in_at_ = 0;
    io_.drop_input();
    return cmd(0x08, s, sizeof(s), 0, 150);
  }
  bool connect() {
    for (int t = 0; t < 2; t++)
      if (sync()) return true;  // already in download mode (reset button held)
    for (int r = 0; r < 3; r++) {
      // USB Serial/JTAG reset into download mode: DTR = BOOT pin, RTS = reset
      io_.lines(false, false);
      io_.delay(100);
      io_.lines(true, false);
      io_.delay(100);
      io_.lines(true, true);
      io_.lines(false, true);
      io_.delay(100);
      io_.lines(false, false);
      io_.delay(50);
      for (int t = 0; t < 6; t++) {
        if (sync()) return true;
        io_.delay(50);
      }
    }
    return false;
  }
};

}  // namespace romflash
