#include "bluetti_modbus.h"

namespace bluetti {

uint16_t crc16(const uint8_t *p, size_t n) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < n; i++) {
    crc ^= p[i];
    for (int j = 0; j < 8; j++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
  }
  return crc;
}

Bytes withCrc(Bytes r) {
  uint16_t c = crc16(r.data(), r.size());
  r.push_back(c & 0xFF);
  r.push_back(c >> 8);
  return r;
}

Bytes buildRead(uint16_t addr, uint16_t count) {
  return withCrc({0x01, 0x03, (uint8_t)(addr >> 8), (uint8_t)addr, (uint8_t)(count >> 8), (uint8_t)count});
}

Bytes buildWrite(uint16_t addr, uint16_t value) {
  return withCrc({0x01, 0x06, (uint8_t)(addr >> 8), (uint8_t)addr, (uint8_t)(value >> 8), (uint8_t)value});
}

// Read holding regs from a specific Modbus slave (networked sub-device).
Bytes buildReadSlave(uint8_t slave, uint16_t addr, uint16_t count) {
  return withCrc({slave, 0x03, (uint8_t)(addr >> 8), (uint8_t)addr, (uint8_t)(count >> 8), (uint8_t)count});
}
bool parseReadSlave(const Bytes &frame, uint8_t slave, uint16_t count, Bytes &payload) {
  if (frame.size() < 5) return false;
  if (frame[0] != slave || (frame[1] & 0x7f) != 0x03 || (frame[1] & 0x80)) return false;
  uint16_t want = frame[frame.size() - 2] | (frame[frame.size() - 1] << 8);
  if (crc16(frame.data(), frame.size() - 2) != want) return false;
  payload.assign(frame.begin() + 3, frame.end() - 2);
  return payload.size() == (size_t)count * 2u;
}

bool parseRead(const Bytes &frame, uint16_t count, Bytes &payload) {
  // Must be our slave (0x01), function 0x03, CRC-correct, not an exception.
  if (frame.size() < 5) return false;
  if (frame[0] != 0x01 || (frame[1] & 0x7f) != 0x03) return false;
  if (frame[1] & 0x80) return false;  // Modbus exception response
  uint16_t want = frame[frame.size() - 2] | (frame[frame.size() - 1] << 8);
  if (crc16(frame.data(), frame.size() - 2) != want) return false;
  payload.assign(frame.begin() + 3, frame.end() - 2);
  return payload.size() == (size_t)count * 2u;
}

bool parseWrite(const Bytes &frame, uint16_t value) {
  if (frame.size() != 8 || frame[1] != 0x06) return false;
  uint16_t want = frame[6] | (frame[7] << 8);
  if (crc16(frame.data(), 6) != want) return false;
  return ((frame[4] << 8) | frame[5]) == value;
}

uint16_t u16(const Bytes &p, uint16_t base, uint16_t reg) {
  size_t i = (size_t)(reg - base) * 2;
  return (p[i] << 8) | p[i + 1];
}

std::string swapString(const Bytes &p, size_t off, size_t n) {
  std::string s;
  for (size_t i = off; i + 1 < off + n; i += 2) {
    if (p[i + 1]) s += (char)p[i + 1];
    if (p[i]) s += (char)p[i];
  }
  // trim whitespace both ends
  size_t a = s.find_first_not_of(" \t\r\n");
  size_t b = s.find_last_not_of(" \t\r\n");
  if (a == std::string::npos) return "";
  return s.substr(a, b - a + 1);
}

Bytes buildWriteMulti(uint16_t addr, const Bytes &data) {
  uint16_t n = (uint16_t)(data.size() / 2);
  Bytes r = {0x01, 0x10, (uint8_t)(addr >> 8), (uint8_t)addr, (uint8_t)(n >> 8), (uint8_t)n, (uint8_t)data.size()};
  r.insert(r.end(), data.begin(), data.end());
  return withCrc(r);
}
bool parseWriteMulti(const Bytes &frame, uint16_t addr, uint16_t count) {
  if (frame.size() != 8 || frame[0] != 0x01 || frame[1] != 0x10) return false;
  uint16_t want = frame[6] | (frame[7] << 8);
  if (crc16(frame.data(), 6) != want) return false;
  return ((frame[2] << 8) | frame[3]) == addr && ((frame[4] << 8) | frame[5]) == count;
}

bool pwDecode(const Bytes &regs, bool plain, std::string &out) {
  out.clear();
  if (regs.empty() || regs.size() % 2) return false;  // any whole number of registers
  bool ended = false;
  for (size_t i = 0; i < regs.size(); i++) {
    uint8_t c = regs[plain ? i : (i ^ 1)];
    if (c == 0) { ended = true; continue; }
    if (ended || c < 0x21 || c > 0x7e) { out.clear(); return false; }  // gap or not text
    out += (char)c;
  }
  return true;
}
Bytes pwEncode(const std::string &pw, bool plain, size_t nregs) {
  Bytes r(nregs * 2, 0);
  for (size_t i = 0; i < pw.size() && i < nregs * 2; i++) r[plain ? i : (i ^ 1)] = (uint8_t)pw[i];
  return r;
}

}  // namespace bluetti
