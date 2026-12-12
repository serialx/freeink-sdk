#pragma once
#include <cassert>
#include <cstdint>
#include <vector>
constexpr int MSBFIRST = 1, SPI_MODE0 = 0;
struct SPISettings {
  SPISettings(uint32_t, int, int) {}
};
struct SPIClass {
  std::vector<std::vector<uint8_t>> frames;
  bool active = false;
  void begin(int, int, int, int) {}
  void beginTransaction(SPISettings) {
    assert(!active);
    active = true;
    frames.emplace_back();
  }
  void endTransaction() {
    assert(active);
    active = false;
  }
  uint16_t transfer16(uint16_t word) {
    assert(active);
    frames.back().push_back(word >> 8);
    frames.back().push_back(word & 255);
    return 0;  // Idle status and fallback geometry.
  }
  void writeBytes(const uint8_t* bytes, size_t n) {
    assert(active);
    frames.back().insert(frames.back().end(), bytes, bytes + n);
  }
};
inline SPIClass SPI;
