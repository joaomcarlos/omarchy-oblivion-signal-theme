#pragma once
#include <stddef.h>
#include <stdint.h>

// Xiaomi MJ_HT_V1 broadcast (BLE service data 0xFE95, unencrypted):
// 5020 aa01 counter mac[6 reversed] type[2] length value. Tenths, little-endian.
// Returns true when the packet carried a temperature or humidity value.
inline bool mijiaDecode(const uint8_t *p, size_t n, int &temp, int &humidity) {
  if (n < 14 || p[0] != 0x50 || p[1] != 0x20 || p[2] != 0xaa || p[3] != 0x01) return false;
  const int type = p[11] | p[12] << 8;
  const size_t length = p[13];
  if (n < 14 + length) return false;
  auto tenths = [&](int at) { return (int16_t)(p[at] | p[at+1] << 8); };
  if (type == 0x100d && length == 4) {
    temp = tenths(14);
    humidity = tenths(16);
  } else if (type == 0x1004 && length == 2) temp = tenths(14);
  else if (type == 0x1006 && length == 2) humidity = tenths(14);
  else return false;
  return true;
}
