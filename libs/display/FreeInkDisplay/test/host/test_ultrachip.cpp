#include <BoardConfig.h>
#include <esp_heap_caps.h>
#include <nvs.h>

#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

#include "src/driver/Uc8179Driver.h"
#include "src/driver/Uc8279X4Driver.h"
#include "src/driver/Uc8279cA4Driver.h"
#include "src/driver/UcVcom.h"
#include "src/driver/X4ProTextAa.h"

using namespace freeink;
using Bytes = std::vector<uint8_t>;

static void trace(EpdBus& bus) {
  for (const auto& w : bus.writes) {
    std::printf("%02x %u %d %zu ", w.command, w.transactions, w.combined, w.bytes.size());
    if (!w.bytes.empty()) std::fwrite(w.bytes.data(), 1, w.bytes.size(), stdout);
    std::putchar('\n');
  }
  for (auto n : bus.busyWaitWriteCounts) std::printf("busy %zu\n", n);
  for (auto n : bus.refreshWaitWriteCounts) std::printf("refresh %zu\n", n);
  std::puts("end");
  bus.clear();
}

static void history(EpdBus& bus, bool a4) {
  const auto window = a4 ? ucvcom::A4_WINDOW : ucvcom::X4_WINDOW;
  assert(ucvcom::validReading(window.minReading, 8000, window));
  assert(ucvcom::validReading(window.maxReading, 11000, window));
  assert(!ucvcom::validReading(window.minReading - 1, 9000, window));
  assert(!ucvcom::validReading(window.maxReading, 7999, window));
  assert(!ucvcom::validReading(window.minReading, 11001, window));
  const uint8_t first = window.minReading + 1;
  fakeNvs::size = 4;
  fakeNvs::blob[0] = 4;
  assert(ucVcomFromHistory(7) == 7);
  fakeNvs::blob[0] = 3;
  fakeNvs::size = 3;
  assert(ucVcomFromHistory(7) == 7);
  bus.reading = first;
  for (auto ms : {7900, 11100}) {
    bus.runMs = ms;
    assert(!ucRecordVcomReading(bus, window));
  }
  bus.runMs = 9400;
  bus.reading = window.maxReading + 1;
  assert(!ucRecordVcomReading(bus, window));
  bus.reading = first;
  fakeNvs::failWrite = true;
  assert(!ucRecordVcomReading(bus, window));
  fakeNvs::failWrite = false;
  fakeNvs::failCommit = true;
  assert(!ucRecordVcomReading(bus, window));
  fakeNvs::failCommit = false;
  assert(fakeNvs::commits == 0);
  for (auto n : {0, 4, 2, 3}) {
    bus.reading = first + n;
    assert(ucRecordVcomReading(bus, window));
    assert(ucVcomFromHistory(7) == (fakeNvs::commits < 3 ? 7 : first + n));
  }
  trace(bus);
}

int main(int argc, char** argv) {
  assert(argc == 3);
  const bool a4 = !std::strcmp(argv[1], "a4");
  const bool is8179 = !std::strcmp(argv[1], "8179");
  const bool classic = !std::strcmp(argv[2], "classic");
  const bool c3 = !std::strcmp(argv[2], "c3");
  failPanelPsram = !std::strcmp(argv[2], "failed");
  if (classic) BoardConfig::ACTIVE.board = BoardConfig::Board::XteinkX4Classic;
  if (c3) BoardConfig::ACTIVE.board = BoardConfig::Board::XteinkX4;
  if (a4) {
    BoardConfig::ACTIVE.displayWidth = 768;
    BoardConfig::ACTIVE.displayHeight = 552;
  }
  if (!is8179 && !a4) BoardConfig::ACTIVE.displayControllerVariant = std::strtoul(argv[1], nullptr, 16);
  EpdBus bus;
  if (!c3) history(bus, a4);
#ifdef TEST_A4
  auto& driver = uc8279cA4Driver();
#else
  auto& driver = is8179 ? uc8179Driver() : uc8279X4Driver();
#endif
  driver.begin(bus);
  trace(bus);
  driver.refreshVcom(bus);
  if (c3)
    assert(bus.writes.empty() && fakeNvs::reads == 0);
  else
    assert(fakeNvs::commits == 5);
  trace(bus);
  if (a4) return 0;
  uint8_t levels[4];
  driver.imageGrayLevels(levels);
  assert(levels[0] == 0 && levels[1] == (is8179 ? 60 : 43) && levels[2] == (is8179 ? 179 : 125) && levels[3] == 255);
  Bytes bw(48000), low(48000), high(48000);
#ifdef FREEINK_TEST_BANDS
  scenePlanes[0] = bw.data();
  scenePlanes[1] = low.data();
  scenePlanes[2] = high.data();
#endif
  auto page = [&](unsigned seed) {
    for (size_t i = 0; i < bw.size(); ++i) {
      bw[i] = uint8_t(i * 71 + i / 100 + seed);
      high[i] = uint8_t((1 << ((i + seed) % 8)) & ~bw[i]);
      low[i] = uint8_t(high[i] & 0xaa);
    }
  };
  page(7);
  if (c3) {
    auto window = [&](uint16_t x, uint16_t y, uint16_t w, uint16_t h) {
      auto before = bus.refreshes;
      driver.displayWindow(bus, bw.data(), nullptr, x, y, w, h, false);
      assert(bus.refreshes == before + 1);
      trace(bus);
    };
    window(8, 9, 80, 20);  // No valid OLD yet.
    driver.display(bus, bw.data(), nullptr, RefreshMode::Half, false);
    trace(bus);
    bw[401 * 100 + 95] ^= 0xff;
    window(744, 399, 56, 81);
    window(3, 0, 8, 1);
    window(8, 0, 7, 1);
    window(8, 0, 0, 1);
    window(792, 479, 16, 1);
    window(0, 479, 8, 2);
    driver.requestResync(1);
    window(8, 0, 8, 1);
    for (auto& b : bw) b = ~b;
    driver.display(bus, bw.data(), nullptr, RefreshMode::Half, false);
    trace(bus);
    bw[99] ^= 1;
    window(792, 0, 8, 1);
  }
  assert(TextPagePolicy::textVcom(0x10) == 0);
  assert(TextPagePolicy::textVcom(0x14) == 4);
  assert(TextPagePolicy::textVcom(0x28) == 0x18);
  assert(TextPagePolicy::textVcom(0x29) == 9);
  assert(driver.grayscaleCapabilities().base == GrayscaleBase::Separate);
  driver.setReaderRefresh(true);
  const auto caps = driver.grayscaleCapabilities(GrayscaleMode::Overlay);
  assert((caps.base == GrayscaleBase::Combined) == (!c3 && !failPanelPsram));
  if (is8179) assert(driver.supportsDeferredGrayscaleBase() == (c3 || failPanelPsram));
  if (failPanelPsram) return 0;
  auto gray = [&](GrayscaleMode mode, RefreshMode fallback, bool off, bool strips) {
    driver.beginGrayscale(bus, bw.data(), mode, fallback, false);
    if (strips) {
      for (int y = 0; y < 480; y += 80) {
        driver.writeGrayscalePlaneStrip(bus, GrayPlane::Lsb, low.data() + y * 100, y, 80);
        driver.writeGrayscalePlaneStrip(bus, GrayPlane::Msb, high.data() + y * 100, y, 80);
      }
    } else {
      driver.copyGrayscaleLsb(bus, low.data());
      driver.copyGrayscaleMsb(bus, high.data());
    }
    driver.displayGray(bus, bw.data(), off, nullptr, mode != GrayscaleMode::Overlay);
    assert(driver.grayRefreshInFlight() == (!c3 && !off && mode == GrayscaleMode::Overlay));
    trace(bus);
    driver.cleanupGrayscaleBuffers(bus, bw.data());
    trace(bus);
    driver.displayFinish(bus, bw.data());
    trace(bus);
  };
  for (unsigned i = 0; i < 7; ++i) {
    page(i);
    gray(GrayscaleMode::Overlay, i == 5 ? RefreshMode::Full : RefreshMode::Fast, i == 3, !c3 && i % 2);
  }
  driver.display(bus, bw.data(), nullptr, RefreshMode::Fast, false);
  trace(bus);
  gray(GrayscaleMode::Overlay, RefreshMode::Fast, false, false);
  gray(GrayscaleMode::Direct, RefreshMode::Half, true, false);
  gray(GrayscaleMode::Overlay, RefreshMode::Fast, false, false);
  driver.setReaderRefresh(false);
  driver.displayWindow(bus, bw.data(), nullptr, 8, 9, 80, 20, false);
  trace(bus);
  gray(GrayscaleMode::Absolute, RefreshMode::Half, false, false);
  if (is8179) {
    assert(driver.supportsDeferredGrayscaleBase());
    assert(driver.displayGrayscaleBaseStart(bus, bw.data(), RefreshMode::Fast, false));
    trace(bus);
    driver.displayFinish(bus, bw.data());
    trace(bus);
  }
  if (c3) {
    gray(GrayscaleMode::Direct, RefreshMode::Half, false, false);
    driver.displayWindow(bus, bw.data(), nullptr, 8, 9, 80, 20, false);
    trace(bus);
#ifdef FREEINK_TEST_BANDS
    if (!is8179) {
      // Interrupt NEW, then OLD. Only the latter has already driven a window.
      for (int failure : {3, 9}) {
        failBand = failure;
        auto before = bus.refreshes;
        driver.displayWindow(bus, bw.data(), nullptr, 8, 9, 80, 20, false);
        assert(!failBand && bus.refreshes == before + (failure == 3 ? 1 : 2));
        assert(bus.writes.back().command == 0x10 && bus.writes.back().bytes.size() == 60000);
        assert(!std::memcmp(bus.writes.back().bytes.data() + 12000, bw.data(), bw.size()));
        bus.clear();
      }
    }
#endif
    return 0;
  }
  driver.setReaderRefresh(true);
  driver.beginGrayscale(bus, bw.data(), GrayscaleMode::Overlay, RefreshMode::Fast, false);
  driver.writeGrayscalePlaneStrip(bus, GrayPlane::Lsb, low.data(), 0, 80);
  auto count = bus.refreshes;
  driver.displayGray(bus, bw.data(), false, nullptr, false);
  assert(bus.refreshes == count && !driver.grayRefreshInFlight());
  trace(bus);
  driver.beginGrayscale(bus, bw.data(), GrayscaleMode::Overlay, RefreshMode::Fast, false);
  driver.cleanupGrayscaleBuffers(bus, nullptr);
  trace(bus);
  driver.beginGrayscale(bus, bw.data(), GrayscaleMode::Overlay, RefreshMode::Fast, false);
  driver.copyGrayscaleLsb(bus, low.data());
  driver.copyGrayscaleMsb(bus, high.data());
  driver.displayGray(bus, bw.data(), false, nullptr, false);
  bus.stuck = true;
  driver.displayFinish(bus, nullptr);
  bus.stuck = false;
  driver.display(bus, bw.data(), nullptr, RefreshMode::Fast, false);
  trace(bus);
}
