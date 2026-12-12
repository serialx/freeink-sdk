#include <BoardConfig.h>

#include <algorithm>
#include <cassert>
#include <vector>

#include "driver/Ed2208M5Driver.h"
#include "driver/It8951Driver.h"

using namespace freeink;

static void forcedComplete() {
  EpdBus bus;
  auto& driver = ed2208M5Driver();
  std::vector<uint8_t> page(driver.geometry().bufferSize, 0x5a);
  driver.begin(bus);
  driver.display(bus, page.data(), nullptr, RefreshMode::Fast, false);
  bus.clear();
  auto repeat = [&] { driver.display(bus, page.data(), page.data(), RefreshMode::Fast, false); };
  repeat();
  assert(bus.writes.empty());
  driver.requestCompleteWaveformNextRefresh();
  repeat();
  assert(std::count_if(bus.writes.begin(), bus.writes.end(), [](const auto& w) { return w.command == 0x12; }) == 1);
  assert(std::any_of(bus.writes.begin(), bus.writes.end(),
                     [](const auto& w) { return w.command == 0x10 && w.bytes.size() == 120000; }));
  bus.clear();
  repeat();
  assert(bus.writes.empty());
}

static void grayMode() {
  BoardConfig::ACTIVE.displayWidth = 960;
  BoardConfig::ACTIVE.displayHeight = 540;
  EpdBus bus;
  It8951Driver driver;
  driver.begin(bus);
  std::vector<uint8_t> page(driver.geometry().bufferSize, 0xaa);
  driver.copyGrayscaleLsb(bus, page.data());
  driver.copyGrayscaleMsb(bus, page.data());
  auto gray = [&](uint8_t mode) {
    const auto start = SPI.frames.size();
    driver.displayGray(bus, page.data(), false, nullptr, false);
    unsigned refreshes = 0;
    for (size_t i = start; i < SPI.frames.size(); ++i) {
      if (SPI.frames[i] != std::vector<uint8_t>({0x60, 0, 0, 0x34})) continue;
      ++refreshes;
      assert(SPI.frames.at(i + 5) == std::vector<uint8_t>({0, 0, 0, mode}));
    }
    assert(refreshes == 1);
  };
  gray(2);
  driver.display(bus, page.data(), nullptr, RefreshMode::Full, false);
  gray(2);
  driver.display(bus, page.data(), nullptr, RefreshMode::Fast, false);
  gray(7);
  assert(!SPI.active);
  // Preserve each SPI transaction boundary in the recording.
  for (const auto& frame : SPI.frames) bus.writes.push_back({frame.front(), frame, 1});
}

int main() {
  forcedComplete();
  grayMode();
}
