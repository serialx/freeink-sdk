// Onyx Picco: panel-ID probe picks the stock per-panel SSD1677 tables.
// Run once per panel (the driver is a process-wide singleton): yrd | depg | opm | unknown.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
#define private public
#include "FreeInkDisplay.h"
#include "golden_luts/Ssd1677Luts.h"
#include "golden_luts/Ssd2677Luts.h"
#include "src/driver/Ssd1677Driver.h"
#include "src/driver/Ssd2677Driver.h"
#undef private

using namespace freeink;
using Bytes = std::vector<uint8_t>;

static uint8_t lastRegister(const EpdBus& bus, uint8_t command) {
  for (auto i = bus.writes.rbegin(); i != bus.writes.rend(); ++i)
    if (i->command == command && !i->bytes.empty()) return i->bytes[0];
  assert(false);
  return 0;
}

static void expectSe0400PowerCycle(const EpdBus& bus, bool seed = false) {
  assert(bus.writes.size() >= 3);
  const size_t end = bus.writes.size();
  assert(bus.writes[end - 3].command == 0x04 && bus.writes[end - 3].bytes.empty());
  assert(bus.writes[end - 2].command == 0x12 && bus.writes[end - 2].bytes == Bytes({0}));
  assert(bus.writes[end - 1].command == 0x02 && bus.writes[end - 1].bytes == Bytes({0}));
  if (seed) {
    assert(bus.busyWaitWriteCounts == std::vector<size_t>({3, 5, 8, 10}));
    assert(bus.refreshWaitWriteCounts == std::vector<size_t>({4, 9}));
    assert(bus.waits == 6 && bus.writes[0].bytes == Bytes(96000, 0x55));
    return;
  }
  assert(bus.busyWaitWriteCounts == std::vector<size_t>({end - 2, end}));
  assert(bus.refreshWaitWriteCounts == std::vector<size_t>({end - 1}));
  assert(bus.waits == 3);  // PON completion, refresh completion and POF completion
}

static void expectIdleShutdown(const EpdBus& bus, uint8_t border) {
  const size_t end = bus.writes.size();
  assert(end >= 3);
  assert(bus.writes[end - 3].command == 0x3c && bus.writes[end - 3].bytes == Bytes({border}));
  assert(bus.writes[end - 2].command == 0x22 && bus.writes[end - 2].bytes == Bytes({3}));
  assert(bus.writes[end - 1].command == 0x20 && bus.writes[end - 1].bytes.empty());
  assert(bus.busyWaitWriteCounts == std::vector<size_t>({end}));
  assert(bus.busyWaitElapsedMs == std::vector<unsigned long>({bus.writes.back().elapsedMs + 1}));
}

static const Bytes* lastPlane(const EpdBus& bus, uint8_t command) {
  for (auto i = bus.writes.rbegin(); i != bus.writes.rend(); ++i)
    if (i->command == command) return &i->bytes;
  return nullptr;
}

static void expectIdlePower() {
  FreeInkDisplay frame(1, 2, 3, 4, 5, 6);
  frame.begin();
  auto& bus = frame._bus;
  const auto border = BoardConfig::ACTIVE.displayControllerVariant == PiccoOpm040b3 ? 3 : 1;
  frame.clearScreen(0xaa);
  frame.displayBuffer(FreeInkDisplay::FULL_REFRESH, false);
  bus.clear();
  frame.clearScreen(0x55);
  frame.displayBufferAsyncNoShadow();
  assert(frame._refreshPending && bus.waits == 0);
  const auto fastSeq = lastRegister(bus, 0x22);
  const auto before = bus.writes.size();
  fakeDelayMs = 0;
  frame.powerOffBetweenFrames();
  assert(!frame._refreshPending);
  assert(bus.refreshWaitWriteCounts == std::vector<size_t>({before}));
  if ((fastSeq & 3) == 0) {
    assert(bus.writes.size() >= before + 3);
    expectIdleShutdown(bus, border);
    assert(bus.waits == 2 && fakeDelayMs == 1);
  } else {
    assert(bus.busyWaitWriteCounts.empty());
    assert(bus.waits == 1 && fakeDelayMs == 0);
  }
  bus.clear();
  frame.powerOffBetweenFrames();
  assert(bus.writes.empty() && bus.waits == 0);
  frame.clearScreen(0xaa);
  frame.displayBufferAsyncNoShadow();
  assert(lastRegister(bus, 0x22) == (fastSeq | 0xc0));
  frame.waitRefreshComplete();

  const Bytes gray(48000, 0x55), baseline(48000, 0xaa), next(48000, 0x3c);
  bus.clear();
  frame._driver->copyGrayscaleLsb(bus, gray.data());
  frame._driver->copyGrayscaleMsb(bus, gray.data());
  frame._driver->displayGray(bus, gray.data(), false, nullptr, false);
  assert(lastPlane(bus, 0x26) && *lastPlane(bus, 0x26) == gray);
  frame._driver->cleanupGrayscaleBuffers(bus, baseline.data());
  assert(lastPlane(bus, 0x26) && *lastPlane(bus, 0x26) == baseline);
  bus.clear();
  fakeDelayMs = 0;
  frame.powerOffBetweenFrames();
  assert(bus.writes.size() == 3 && bus.waits == 1 && fakeDelayMs == 1);
  assert(bus.refreshWaitWriteCounts.empty());
  expectIdleShutdown(bus, border);
  bus.clear();
  // Picco replays its corrected old plane even without a facade shadow.
  assert(frame._driver->displayStart(bus, next.data(), nullptr, RefreshMode::Fast, false));
  assert(lastRegister(bus, 0x22) == (fastSeq | 0xc0));
  assert(lastPlane(bus, 0x24) && *lastPlane(bus, 0x24) == next);
  auto corrected = baseline;
  for (auto& b : corrected) b = (b & ~0x55) | (~0x3c & 0x55);
  assert(lastPlane(bus, 0x26) && *lastPlane(bus, 0x26) == corrected);
  assert(bus.writes.back().command == 0x20 && bus.waits == 0);
  const auto nextActivation = bus.writes.size();
  frame._driver->displayFinish(bus, next.data());
  assert(bus.refreshWaitWriteCounts == std::vector<size_t>({nextActivation}));
}

static const Bytes* lastLut(const EpdBus& bus) {
  for (auto i = bus.writes.rbegin(); i != bus.writes.rend(); ++i)
    if (i->command == 0x32) return &i->bytes;
  return nullptr;
}

static void expectRefresh(PanelDriver& d, RefreshMode mode, uint8_t ctrl2, const unsigned char* lut) {
  EpdBus bus;
  const Bytes fb(48000, 0xAA);
  d.display(bus, fb.data(), fb.data(), mode, false);
  assert(lastRegister(bus, 0x22) == ctrl2);
  const Bytes* sent = lastLut(bus);
  if (lut) {
    assert(sent && *sent == Bytes(lut, lut + 105));
    assert(lastRegister(bus, 0x2C) == lut[109]);
  } else {
    assert(!sent);
  }
}

// AA follows the Sticky overlay path (its LUT + voltages, border parked at VCOM,
// power-up first, 0xCC). Absolute uses the default X4 factory LUT.
static void expectStickyGray(PanelDriver& d, bool depg = false) {
  const unsigned char* lut = lut_grayscale_sticky;
  assert(d.grayscaleCapabilities(GrayscaleMode::Overlay).supported());
  assert(d.grayscaleCapabilities(GrayscaleMode::Absolute).supported());
  EpdBus bus;
  const Bytes fb(48000, 0xFF);
  d.displayGray(bus, fb.data(), false, nullptr, false);
  const Bytes* sent = lastLut(bus);
  Bytes expected(lut, lut + 105);
  if (depg)
    for (int i : {12, 22, 32}) expected[i] |= 1;
  assert(sent && *sent == expected);
  assert(lastRegister(bus, 0x2C) == lut[109] && lastRegister(bus, 0x3C) == 0x80);
  assert(lastRegister(bus, 0x22) == 0xCC);

  bus.clear();
  d.displayGray(bus, fb.data(), false, nullptr, true);
  const Bytes* factory = lastLut(bus);
  assert(factory && *factory == Bytes(lut_factory_quality, lut_factory_quality + 105));
  assert(lastRegister(bus, 0x2C) == lut_factory_quality[109] && lastRegister(bus, 0x22) == 0xCC);
}

int main(int argc, char** argv) {
  const char* which = argc > 1 ? argv[1] : "yrd";
  static const uint8_t yrd[10] = {0xCA, 0xFE, 0x00, 0x16, 0x77, 0x02, 0x10, 0x01, 0x00, 0x91};
  static const uint8_t depg[10] = {0xCA, 0xFE, 0x00, 0x16, 0x77, 0x00, 0x08, 0x01, 0x00, 0x4E};
  static const uint8_t opm[10] = {'W', '0', '4', '0', 'B', '3', 0, 0, 0, 0};
  static const uint8_t none[10] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
  const uint8_t* id = !strcmp(which, "depg")      ? depg
                      : !strcmp(which, "opm")     ? opm
                      : !strcmp(which, "unknown") ? none
                                                  : yrd;
  memcpy(fakePanelId, id, 10);
  if (!strcmp(which, "se0400")) {
    static const uint8_t rev[3] = {0x07, 0x01, 0x01};
    memcpy(fakePanelId, none, 10);
    memcpy(fakePanelRev, rev, 3);
    assert(piccoProbePanel() == PiccoSe0400nqw47);
    auto& s = ssd2677Driver();
    EpdBus bus;
    s.begin(bus);
    assert(s.busyPolarity() == BusyPolarity::ActiveLow);
    assert(bus.busyWaitWriteCounts == std::vector<size_t>({0, 12}));
    assert(bus.busyWaitPolarities == std::vector<BusyPolarity>(2, BusyPolarity::ActiveLow));
    assert(lastRegister(bus, 0x00) == 0x27 && lastRegister(bus, 0xE9) == 0x01);
    Bytes oldFb(48000, 0xFF), newFb(48000, 0xFF);
    newFb[0] = 0x0F;  // left 4 px black, right 4 px white; old all white
    bus.clear();
    s.display(bus, newFb.data(), oldFb.data(), RefreshMode::Fast, false);
    // First paint is forced FULL; data is old(hi)/new(lo) pairs, MSB first.
    const Bytes* data = nullptr;
    for (const auto& w : bus.writes)
      if (w.command == 0x10) data = &w.bytes;
    assert(data && data->size() == 96000);
    assert((*data)[0] == 0xAA && (*data)[1] == 0xFF);  // (1,0)x4 then (1,1)x4
    const Bytes* lut = nullptr;
    for (const auto& w : bus.writes)
      if (w.command == 0x20) lut = &w.bytes;
    assert(lut && *lut == Bytes(lut_picco_se0400_full, lut_picco_se0400_full + 535));
    assert(lastRegister(bus, 0x12) == 0x00);
    expectSe0400PowerCycle(bus, true);
    bus.clear();
    s.display(bus, newFb.data(), oldFb.data(), RefreshMode::Fast, true);
    for (const auto& w : bus.writes)
      if (w.command == 0x20) lut = &w.bytes;
    assert(*lut == Bytes(lut_picco_se0400_mode3, lut_picco_se0400_mode3 + 535));
    assert(bus.writes.back().command == 0x12 && bus.waits == 2);
    s.powerOffBetweenFrames(bus);

    // Regression (single-buffer ghosting): the host builds with
    // EINK_DISPLAY_SINGLE_BUFFER_MODE, so `prev` is ALWAYS null. The driver must
    // use its OWN retained old plane — seeded white in begin (stock's 0xFF
    // obj+0x1020 fill, FUN_4200b07c), then updated to each displayed frame — or
    // every incremental update sees old==new and moves nothing (the whole screen
    // ghosts). Paint black (full), then white (fast), both with prev=null: the
    // fast frame's old plane must be the RETAINED black, giving (old=0,new=1)=0b01
    // => 0x55 bytes. The old==new bug produced 0xFF.
    s.begin(bus);  // re-seeds _old = white, arms the forced initial full
    Bytes black(48000, 0x00), white(48000, 0xFF);
    s.display(bus, black.data(), nullptr, RefreshMode::Full, false);  // _old := black
    bus.clear();
    s.display(bus, white.data(), nullptr, RefreshMode::Fast, false);  // old must = retained black
    data = nullptr;
    for (const auto& w : bus.writes)
      if (w.command == 0x10) data = &w.bytes;
    assert(data && data->size() == 96000);
    assert((*data)[0] == 0x55 && (*data)[100] == 0x55 && (*data)[95999] == 0x55);
    expectSe0400PowerCycle(bus);
    // Overlay AA: LSB mask -> low bit, MSB mask -> high bit, slot-5 LUT.
    assert(s.grayscaleCapabilities(GrayscaleMode::Overlay).supported());
    assert(s.grayscaleCapabilities(GrayscaleMode::Absolute).supported());
    Bytes lsb(48000, 0x00), msb(48000, 0x00);
    lsb[0] = 0xF0;  // px 0-3 LSB
    msb[0] = 0xCC;  // px 0,1,4,5 MSB
    bus.clear();
    s.copyGrayscaleLsb(bus, lsb.data());
    s.copyGrayscaleMsb(bus, msb.data());
    const Bytes* g = nullptr;
    for (const auto& w : bus.writes)
      if (w.command == 0x10) g = &w.bytes;
    // px: (msb,lsb) = 01 01 01 01 | 10 10 00 00
    assert(g && g->size() == 96000 && (*g)[0] == 0x55 && (*g)[1] == 0xA0);
    s.displayGray(bus, newFb.data(), false, nullptr, false);
    for (const auto& w : bus.writes)
      if (w.command == 0x20) lut = &w.bytes;
    assert(*lut == Bytes(lut_picco_se0400_gray, lut_picco_se0400_gray + 535));
    assert(bus.writes.front().command == 4 && bus.writes.back().command == 2);
    assert(bus.refreshWaitWriteCounts == std::vector<size_t>({4}) && bus.waits == 3);
    FreeInkDisplay frame(1, 2, 3, 4, 5, 6);
    frame.selectDriver();
    frame.powerOffBetweenFrames();
    assert(frame._bus.writes.empty());  // Already off after the gray refresh.
    s.deepSleep(bus);
    assert(lastRegister(bus, 0x07) == 0xA5);
    std::printf("Picco se0400: probe, init, packing and refresh passed\n");
    return 0;
  }
  if (strcmp(which, "unknown")) expectIdlePower();

  auto& d = ssd1677Driver();
  // Sleep latches the display pins; the probe must release them before driving RESET.
  assert(fakeHoldReleased[BoardConfig::ACTIVE.display.rst]);
  // The probe issued Read User ID; an unrecognized ID goes on to CMD 0x70.
  assert(fakePanelCommand == (strcmp(which, "unknown") ? 0x2E : 0x70));
  const uint8_t variant = BoardConfig::ACTIVE.displayControllerVariant;
  EpdBus bus;
  d.begin(bus);
  // First paint is the absolute FULL; then exercise each mode.
  if (!strcmp(which, "yrd") || !strcmp(which, "opm")) {
    assert(variant == (!strcmp(which, "yrd") ? 1 : 3));
    assert(lastRegister(bus, 0x3C) == (!strcmp(which, "yrd") ? 0x01 : 0x80));
    expectRefresh(d, RefreshMode::Full, 0xF4, nullptr);
    expectRefresh(d, RefreshMode::Half, 0x14, nullptr);
    expectRefresh(d, RefreshMode::Fast, 0x0C, lut_picco_fast);
    bus.clear();
    d.displayGray(bus, nullptr, false, nullptr, false);
    assert(*lastLut(bus) == Bytes(lut_picco_yrd_opm_gray, lut_picco_yrd_opm_gray + 105));
    assert(lastRegister(bus, 0x22) == 4);
  } else if (!strcmp(which, "depg")) {
    assert(variant == 2);
    expectRefresh(d, RefreshMode::Full, 0xE4, lut_picco_depg_full);
    expectRefresh(d, RefreshMode::Half, 0x04, lut_picco_depg_full);
    expectRefresh(d, RefreshMode::Fast, 0x0C, lut_picco_depg_custom_fast);
    expectStickyGray(d, true);
  } else {
    assert(variant == 0);
    expectRefresh(d, RefreshMode::Full, 0xF7, nullptr);
    expectRefresh(d, RefreshMode::Fast, 0xFF, nullptr);
    expectStickyGray(d);
  }
  std::printf("Picco %s: probe, config and refresh sequences passed\n", which);
  return 0;
}
