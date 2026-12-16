// Platform-independent Modbus helpers for the BLUETTI V2 protocol.
//
// Ported verbatim (same byte layout and checks) from the CoreS3 firmware's
// main.cpp. These build request frames and validate/parse response frames;
// the actual transport (BLE write/notify) lives in the platform layer.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bluetti {

using Bytes = std::vector<uint8_t>;

// Modbus CRC-16 (poly 0xA001), as the station expects.
uint16_t crc16(const uint8_t *p, size_t n);

// Append the little-endian CRC to a frame body.
Bytes withCrc(Bytes r);

// Build a "read holding registers" request (function 0x03):
//   01 03 addrHi addrLo cntHi cntLo crcLo crcHi
Bytes buildRead(uint16_t addr, uint16_t count);

// Build a "write single register" request (function 0x06):
//   01 06 addrHi addrLo valHi valLo crcLo crcHi
Bytes buildWrite(uint16_t addr, uint16_t value);
Bytes buildReadSlave(uint8_t slave, uint16_t addr, uint16_t count);
bool parseReadSlave(const Bytes &frame, uint8_t slave, uint16_t count, Bytes &payload);

// Validate a decrypted read response against the request that produced it.
// On success fills `payload` with the register bytes only (count*2 bytes).
bool parseRead(const Bytes &frame, uint16_t count, Bytes &payload);

// Validate a write-single response; true when the station echoed `value`.
bool parseWrite(const Bytes &frame, uint16_t value);

// Big-endian register read from a payload whose first register is `base`.
uint16_t u16(const Bytes &p, uint16_t base, uint16_t reg);

// Swapped-ASCII string (model name field): bytes come high/low swapped.
std::string swapString(const Bytes &p, size_t off, size_t n);

// "Write multiple registers" (function 0x10); data = register bytes as sent.
Bytes buildWriteMulti(uint16_t addr, const Bytes &data);
bool parseWriteMulti(const Bytes &frame, uint16_t addr, uint16_t count);

// Bluetooth password, R7-R9: up to 6 ASCII characters, two per register, zero
// padded. Current firmware sends each pair swapped; `plain` selects unswapped.
// Decode handles any whole number of registers (6-char field = 3, 9-char = 5).
// Gives "" for "no password", and false when the bytes are not text.
bool pwDecode(const Bytes &regs, bool plain, std::string &out);
Bytes pwEncode(const std::string &pw, bool plain, size_t nregs);  // nregs registers, zero padded

}  // namespace bluetti
