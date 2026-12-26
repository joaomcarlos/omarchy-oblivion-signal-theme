// c++ tab5/test_mijia.cpp -o /tmp/test_mijia && /tmp/test_mijia
#undef NDEBUG
#include <cassert>
#include "Oblivion/mijia.h"

int main() {
  uint8_t p[18] = {0x50, 0x20, 0xaa, 0x01, 7, 1, 2, 3, 4, 5, 6, 0x0d, 0x10, 4, 0xdb, 0, 0x30, 2};
  int t = 0, h = 0;
  assert(mijiaDecode(p, 18, t, h) && t == 219 && h == 560);
  assert(!mijiaDecode(p, 17, t, h));  // truncated value
  p[11] = 0x04; p[13] = 2; p[14] = 0xf1; p[15] = 0xff;
  assert(mijiaDecode(p, 16, t, h) && t == -15 && h == 560);
  p[11] = 0x06; p[14] = 0xf4; p[15] = 1;
  assert(mijiaDecode(p, 16, t, h) && t == -15 && h == 500);
  p[11] = 0x0a; p[13] = 1;
  assert(!mijiaDecode(p, 15, t, h));  // battery
  p[2] = 0;
  assert(!mijiaDecode(p, 16, t, h));  // another product
}
