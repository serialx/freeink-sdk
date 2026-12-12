#include <esp_heap_caps.h>

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <type_traits>
#include <utility>
#include <vector>
// Inspect private state without adding test-only methods to the SDK API.
#define private public
#include "FreeInkDisplay.h"
#include "RustPanels.h"
#include "golden_luts/Ssd1677Luts.h"
#include "src/driver/Ssd1677Driver.h"
#include "src/driver/Uc8179Driver.h"
#include "src/driver/Uc8279X4Driver.h"
#undef private

using namespace freeink;
using Bytes = std::vector<uint8_t>;

static uint8_t lastRegister(const EpdBus& bus, uint8_t command) {
  for (auto i = bus.writes.rbegin(); i != bus.writes.rend(); ++i)
    if (i->command == command && !i->bytes.empty()) return i->bytes[0];
  assert(false);
  return 0;
}

static const Bytes& lastPlane(const EpdBus& bus, uint8_t command) {
  for (auto i = bus.writes.rbegin(); i != bus.writes.rend(); ++i)
    if (i->command == command) return i->bytes;
  assert(false);
  static const Bytes empty;
  return empty;
}

static Bytes frame(unsigned seed) {
  Bytes b(48000);
  for (size_t i = 0; i < b.size(); ++i) b[i] = uint8_t((i * 37 + i / 100 * 11 + seed) ^ (i >> 8));
  return b;
}

static void testUc8279X4Window() {
  TestUc8279X4 driver;
  EpdBus bus;
  const auto first = frame(3);
  auto next = first;
  for (size_t y = 154; y < 172; ++y)
    for (size_t x = 33; x < 36; ++x) next[y * 100 + x] ^= 0xff;
  const auto padded = [](const Bytes& frame) {
    Bytes bytes(12000, 0xff);
    bytes.insert(bytes.end(), frame.begin(), frame.end());
    return bytes;
  };
  const Bytes regional{0x01, 0x08, 0x01, 0x1f, 0x01, 0x12, 0x01, 0x23, 0x01};
  const Bytes whole{0x00, 0x00, 0x03, 0x1f, 0x00, 0x78, 0x02, 0x57, 0x01};
  const auto checkRegion = [&](const Bytes& expected) {
    unsigned windows = 0;
    for (const auto& write : bus.writes) {
      if (write.command != 0x90) continue;
      assert(write.bytes == expected && write.transactions == 9);
      ++windows;
    }
    assert(windows == (expected.empty() ? 0u : 1u));
  };
  driver.begin(bus);
  bus.clear();
  driver.displayWindow(bus, first.data(), nullptr, 264, 154, 24, 18, false);
  checkRegion({});  // Cold start must establish OLD with a full refresh.

  bus.clear();
  const auto warm = fakeDelayMs;
  const auto warmPolls = fakeOneMsDelays;
  fakeBusyHighSamples = 2;
  driver.displayWindow(bus, next.data(), nullptr, 264, 154, 24, 18, true);
  checkRegion(regional);
  // Upstream ebbd3f59: full NEW, regional DRF, full OLD, then analog power-off.
  Bytes commands;
  for (const auto& write : bus.writes) commands.push_back(write.command);
  assert(commands == Bytes({0x13, 0x50, 0xe0, 0xe5, 0x03, 0xe1, 0x91, 0x90, 0x00, 0x12, 0x92, 0x10, 0x02}));
  assert(bus.writes[1].bytes == Bytes({0xd7}) && bus.writes[2].bytes == Bytes({0x02}));
  assert(bus.writes[3].bytes == Bytes({0x5a}) && bus.writes[4].bytes == Bytes({0x00}));
  assert(bus.writes[5].bytes == Bytes({0x02}) && bus.writes[8].bytes == Bytes({0x17, 0x48}));
  assert(bus.refreshWaitWriteCounts == std::vector<size_t>{10});
  assert(bus.refreshWaitElapsedMs == std::vector<unsigned long>{warm + 2});
  assert(bus.busyWaitWriteCounts == std::vector<size_t>{13});
  assert(bus.writes[9].elapsedMs == warm && bus.writes[10].elapsedMs == warm + 2);
  assert(fakeOneMsDelays == warmPolls + 2 && fakeBusyHighSamples == 0);
  assert(bus.newAtRefresh == padded(next) && bus.oldPlane == padded(next));
  assert(bus.oldAtRefresh == padded(first));

  // Follow with one byte at the bottom right. The previous region still describes the glass.
  const auto prior = next;
  next.back() ^= 0xff;
  bus.clear();
  const auto cold = fakeDelayMs;
  const auto coldPolls = fakeOneMsDelays;
  fakeBusyHighSamples = 2;
  driver.displayWindow(bus, next.data(), nullptr, 792, 479, 8, 1, false);
  checkRegion(Bytes({0x03, 0x18, 0x03, 0x1f, 0x02, 0x57, 0x02, 0x57, 0x01}));
  assert(bus.busyWaitWriteCounts == std::vector<size_t>{7});
  assert(bus.busyWaitElapsedMs == std::vector<unsigned long>{cold});
  assert(bus.writes[6].command == 0x04 && bus.writes[7].command == 0x82 && bus.writes[8].command == 0x91);
  assert(bus.refreshWaitWriteCounts == std::vector<size_t>{12});
  assert(bus.refreshWaitElapsedMs == std::vector<unsigned long>{cold + 2});
  assert(bus.writes[11].command == 0x12 && bus.writes[11].elapsedMs == cold);
  assert(bus.writes[12].command == 0x92 && bus.writes[12].elapsedMs == cold + 2);
  assert(fakeOneMsDelays == coldPolls + 2 && fakeBusyHighSamples == 0);
  assert(bus.oldAtRefresh == padded(prior) && bus.newAtRefresh == padded(next) && bus.oldPlane == padded(next));

  bus.clear();
  driver.displayWindow(bus, next.data(), nullptr, 0, 0, 800, 480, false);
  checkRegion(whole);

  for (const auto& xw :
       {std::pair{265, 24}, std::pair{264, 25}, std::pair{792, 16}, std::pair{65528, 24}, std::pair{264, 0}}) {
    bus.clear();
    driver.displayWindow(bus, next.data(), nullptr, xw.first, 154, xw.second, 18, false);
    checkRegion(whole);
  }
  for (const auto& yh : {std::pair{479, 2}, std::pair{154, 0}, std::pair{65535, 18}}) {
    bus.clear();
    driver.displayWindow(bus, next.data(), nullptr, 264, yh.first, 24, yh.second, false);
    checkRegion(whole);
  }

  driver.beginGrayscale(bus, next.data(), GrayscaleMode::Overlay, RefreshMode::Half, false);
  driver.copyGrayscaleLsb(bus, first.data());
  driver.copyGrayscaleMsb(bus, next.data());
  driver.displayGray(bus, next.data(), false, nullptr, false);
  driver.cleanupGrayscaleBuffers(bus, next.data());
  bus.clear();
  driver.displayWindow(bus, next.data(), nullptr, 264, 154, 24, 18, false);
  checkRegion(whole);  // Post-gray re-drive must reach the whole panel.
  commands.clear();
  for (const auto& write : bus.writes) commands.push_back(write.command);
  assert(commands == Bytes({0x13, 0x91, 0x90, 0x00, 0x03, 0xe1, 0x50, 0xe0, 0xe5, 0x20, 0x21, 0x22, 0x23, 0x24, 0x82,
                            0x12, 0x92, 0x10}));
  assert(bus.writes[3].bytes == Bytes({0x37, 0x48}));  // REG LUTs, not OTP DU.
  assert(bus.busyWaitWriteCounts == std::vector<size_t>({0, 1, 16}));
  assert(bus.refreshWaitWriteCounts.empty());
  assert(bus.oldAtRefresh == padded(next) && bus.newAtRefresh == padded(next) && bus.oldPlane == padded(next));

  driver.requestResync(0);
  bus.clear();
  driver.displayWindow(bus, next.data(), nullptr, 264, 154, 24, 18, false);
  checkRegion({});
  bus.clear();
  driver.displayWindow(bus, next.data(), nullptr, 264, 154, 24, 18, false);
  checkRegion(regional);
  bus.clear();
  driver.display(bus, next.data(), nullptr, RefreshMode::Fast, false);
  checkRegion(whole);  // A regional request never leaks into the next refresh.
}

template <class Driver>
static void testStream(bool reverse, unsigned gateOffset) {
  Driver d;
  EpdBus bus;
  const auto a = frame(3), b = frame(89);
  d.begin(bus);
  d.display(bus, a.data(), nullptr, RefreshMode::Full, false);
  for (const auto& w : bus.writes)
    if (w.command == 0x10 || w.command == 0x13) assert(w.transactions == 1);
  const auto& plane = lastPlane(bus, 0x13);
  assert(plane.size() == 60000);
  for (unsigned y = 0; y < 600; ++y)
    for (unsigned x = 0; x < 100; ++x) {
      uint8_t expected = 0xff;
      if (y >= gateOffset && y < gateOffset + 480) {
        unsigned row = y - gateOffset;
        if (reverse) row = 479 - row;
        expected = a[row * 100 + x];
      }
      assert(plane[y * 100 + x] == expected);
    }
  d.beginGrayscale(bus, a.data(), GrayscaleMode::Overlay, RefreshMode::Half, false);
  d.copyGrayscaleLsb(bus, a.data());
  d.copyGrayscaleMsb(bus, b.data());
  for (const auto& w : bus.writes)
    if (w.command == 0x10 || w.command == 0x13) assert(w.transactions == 1);
  const auto& xorPlane = lastPlane(bus, 0x13);
  assert(xorPlane.size() == 60000);
  for (unsigned y = 0; y < 600; ++y)
    for (unsigned x = 0; x < 100; ++x) {
      uint8_t expected = 0xff;
      if (y >= gateOffset && y < gateOffset + 480) {
        unsigned row = reverse ? 479 - (y - gateOffset) : y - gateOffset;
        expected = a[row * 100 + x] ^ b[row * 100 + x];
        if (!reverse) expected = uint8_t(~expected);
      }
      assert(xorPlane[y * 100 + x] == expected);
    }
  d.displayGray(bus, a.data(), false, nullptr, false);
  bus.clear();
  d.displayGrayscaleBase(bus, a.data(), RefreshMode::Full, false);
  assert(lastRegister(bus, 0xe5) == 0x1e);
  for (const auto& w : bus.writes)
    if (w.command == 0x10 || w.command == 0x13) assert(w.transactions == 1);
}

static void testSsd() {
  const auto b = frame(33);
  for (auto mode : {RefreshMode::Full, RefreshMode::Half, RefreshMode::Fast}) {
    EpdBus bus;
    TestSsd1677 d;
    d.begin(bus);
    bus.clear();
    d.display(bus, b.data(), nullptr, mode, false);
    assert(lastRegister(bus, 0x22) == (mode == RefreshMode::Full ? 0xf7 : 0xd7));
    bus.clear();
    d.display(bus, b.data(), nullptr, RefreshMode::Fast, false);
    assert(lastRegister(bus, 0x22) == 0xfc);
  }
  // The first-paint-after-boot/wake promotion must survive turnOff. A caller that powers
  // the panel down on every refresh (CrossPoint's sunlight fading fix) otherwise never
  // consumes the one-shot, and its differential FAST cannot clear the sleep screen.
  {
    EpdBus bus;
    TestSsd1677 d;
    d.begin(bus);
    // The activation value is not the LAST 0x22 write here: 0xfc does not self-power-off,
    // so the driver follows it with the separate 0x22=0x03 power-down sequence.
    const auto activated = [&bus](uint8_t seq) {
      for (const auto& w : bus.writes)
        if (w.command == 0x22 && !w.bytes.empty() && w.bytes[0] == seq) return true;
      return false;
    };
    bus.clear();
    d.display(bus, b.data(), nullptr, RefreshMode::Fast, true);
    assert(activated(0xd7) && !activated(0xfc));
    bus.clear();
    d.display(bus, b.data(), nullptr, RefreshMode::Fast, true);
    assert(activated(0xfc) && !activated(0xd7));
  }
  EpdBus bus;
  TestSsd1677 d;
  d.begin(bus);
  bus.clear();
  d.displayGray(bus, b.data(), false, nullptr, false);
  assert(lastRegister(bus, 0x22) == 0xcc);
  d.deepSleep(bus);
  assert(lastRegister(bus, 0x22) == 3);
  bus.clear();
  d.displayGray(bus, b.data(), true, nullptr, false);
  assert(lastRegister(bus, 0x22) == 0xcf);
}

template <class Driver>
static void testAsyncFrame() {
  Driver driver;
  FreeInkDisplay display(12, 11, 13, 18, 14, 6);
  display.begin();
  display._driver = &driver;
  driver.begin(display._bus);
  const auto submitted = frame(27), redrawn = frame(94);
  std::memcpy(display.getFrameBuffer(), submitted.data(), submitted.size());
  display.displayBufferAsync(FreeInkDisplay::FAST_REFRESH);
  assert(display.isRefreshPending());
  std::memcpy(display.getFrameBuffer(), redrawn.data(), redrawn.size());
  display.completeDisplay();
  // Finish must sync the frame actually submitted, even after the caller draws.
  const auto& old = display._bus.writes.back();
  assert(old.command == 0x10 && old.bytes.size() == 60000);
  for (unsigned y = 0; y < 480; ++y) {
    unsigned dst;
    if constexpr (std::is_same<Driver, TestUc8179>::value)
      dst = 479 - y;
    else
      dst = 120 + y;
    assert(std::equal(submitted.begin() + y * 100, submitted.begin() + (y + 1) * 100, old.bytes.begin() + dst * 100));
  }
  assert(!display.isRefreshPending());
  // Shadow-free entry points require the live frame to survive until finish.
  std::memcpy(display.getFrameBuffer(), redrawn.data(), redrawn.size());
  display.triggerDisplay(FreeInkDisplay::FAST_REFRESH, false);
  display.completeDisplay();
  const auto& next = display._bus.writes.back();
  unsigned firstRow = std::is_same<Driver, TestUc8179>::value ? 479 : 0;
  unsigned offset = std::is_same<Driver, TestUc8179>::value ? 0 : 12000;
  assert(std::equal(redrawn.begin() + firstRow * 100, redrawn.begin() + (firstRow + 1) * 100,
                    next.bytes.begin() + offset));
#ifdef EINK_DISPLAY_SINGLE_BUFFER_MODE
  std::memcpy(display.getFrameBuffer(), submitted.data(), submitted.size());
  display.displayAsyncImpl(FreeInkDisplay::FAST_REFRESH, false, true);
  display.completeDisplay();
  const auto& noShadow = display._bus.writes.back();
  assert(std::equal(submitted.begin() + firstRow * 100, submitted.begin() + (firstRow + 1) * 100,
                    noShadow.bytes.begin() + offset));
#else
  std::memcpy(display.getFrameBuffer(), submitted.data(), submitted.size());
  display.displayBufferAsync(FreeInkDisplay::FAST_REFRESH);
  assert(display.isRefreshPending());
  std::memcpy(display.getFrameBuffer(), redrawn.data(), redrawn.size());
  assert(display.releaseSecondaryBuffer());
  assert(!display.isRefreshPending());
  const auto& released = display._bus.writes.back();
  assert(released.command == 0x10 && released.bytes.size() == 60000);
  assert(std::equal(submitted.begin() + firstRow * 100, submitted.begin() + (firstRow + 1) * 100,
                    released.bytes.begin() + offset));
#endif
  display.releaseBuffers();
}

#ifndef EINK_DISPLAY_SINGLE_BUFFER_MODE
static void testGrayCleanupBaseline() {
  const auto page = frame(51), plane = frame(77);
  enum class Secondary { Resident, Released, Lent };
  for (auto secondary : {Secondary::Resident, Secondary::Released, Secondary::Lent}) {
    TestUc8279X4 driver;
    FreeInkDisplay display(12, 11, 13, 18, 14, 6);
    display.begin();
    display._driver = &driver;
    driver.begin(display._bus);
    std::copy(page.begin(), page.end(), display.getFrameBuffer());
    display.displayBuffer(FreeInkDisplay::FAST_REFRESH);
    if (secondary == Secondary::Released) assert(display.releaseSecondaryBuffer());
    if (secondary == Secondary::Lent) assert(display.borrowSecondaryBuffer(nullptr));
    std::copy(plane.begin(), plane.end(), display.getFrameBuffer());
    display._bus.clear();
    display.cleanupGrayscaleWithPreviousBuffer();
    if (secondary == Secondary::Resident) {
      assert(std::count_if(display._bus.writes.begin(), display._bus.writes.end(),
                           [](const auto& w) { return w.command == 0x10; }) == 1);
      assert(std::equal(page.begin(), page.end(), display.getFrameBuffer()));
    } else {
      for (const auto& w : display._bus.writes) assert(w.command != 0x10 && w.command != 0x13);
      assert(std::equal(plane.begin(), plane.end(), display.getFrameBuffer()));
    }
    if (secondary == Secondary::Lent) assert(display.returnSecondaryBuffer());
    display.releaseBuffers();
  }
}
#endif

// A driver with no grayscale implementation must never advertise support.
class BwOnlyDriver : public PanelDriver {
 public:
  uint32_t spiHz() const override { return 10000000; }
  BusyPolarity busyPolarity() const override { return BusyPolarity::ActiveHigh; }
  PanelGeometry geometry() const override { return {800, 480, 100, 48000}; }
  void begin(EpdBus&) override {}
  void deepSleep(EpdBus&) override {}
  void display(EpdBus&, const uint8_t*, const uint8_t*, RefreshMode, bool) override {}
};

class CombinedGrayDriver : public BwOnlyDriver {
 public:
  GrayscaleCapabilities grayscaleCapabilities(GrayscaleMode mode = GrayscaleMode::Overlay) const override {
    if (mode != GrayscaleMode::Overlay) return {};
    return {GrayscaleEncoding::OverlayMasks, GrayscaleBase::Combined, true, false, true};
  }
};

static void testGrayLifetime() {
  struct RecordingDriver : CombinedGrayDriver {
    bool armed = false;
    bool pending = false;
    bool cleaned = false;
    unsigned finishes = 0;
    void setRefreshIdleHook(void (*hook)(void*), void*) override { armed = hook != nullptr; }
    void beginGrayscale(EpdBus&, const uint8_t*, GrayscaleMode, RefreshMode mode, bool) override {
      assert(mode == RefreshMode::Half);
    }
    void displayGray(EpdBus&, const uint8_t*, bool, const unsigned char*, bool) override { pending = true; }
    bool grayRefreshInFlight() const override { return pending; }
    void cleanupGrayscaleBuffers(EpdBus&, const uint8_t*) override {
      assert(pending);
      cleaned = true;
    }
    void displayFinish(EpdBus&, const uint8_t*) override {
      assert(pending);
      pending = false;
      ++finishes;
    }
    void deepSleep(EpdBus&) override { assert(!pending); }
    void grayscaleRevert(EpdBus&, const uint8_t*) override { assert(!pending); }
    void setCustomLut(EpdBus&, bool, const unsigned char*) override { assert(!pending); }
  } driver;
  FreeInkDisplay display(1, 2, 3, 4, 5, 6);
  display._driver = &driver;
  display._inverted = true;
  display.setRefreshIdleHook([](void*) {}, nullptr);
  assert(driver.armed);
  display.displayGrayBuffer();
  assert(!driver.armed && !driver.pending);
  display._inverted = false;
  display._inversionDirty = true;
  assert(display.displayGrayscaleBase(GrayscaleMode::Overlay, FreeInkDisplay::FAST_REFRESH));
  assert(!display._inversionDirty);
  display.displayGrayBuffer();
  display.cleanupGrayscaleBuffers(nullptr);
  assert(driver.cleaned && display.isRefreshPending());
  display.grayscaleRevert();
  display.displayGrayBuffer();
  display.setCustomLUT(false);
  display.displayGrayBuffer();
  display.deepSleep();
  assert(driver.finishes == 3 && !display.isRefreshPending());
}

static void testCapabilities() {
  FreeInkDisplay display(1, 2, 3, 4, 5, 6);
  assert(!display.grayscaleCapabilities().supported());
  BwOnlyDriver bw;
  display._driver = &bw;
  assert(!display.grayscaleCapabilities().supported());
  assert(!display.supportsStripGrayscale());

  TestSsd1677 ssd;
  display._driver = &ssd;
  auto caps = display.grayscaleCapabilities();
  assert(caps.supported() && caps.encoding == GrayscaleEncoding::OverlayMasks);
  assert(caps.stripUploads && caps.asyncBase && !caps.stagingWhileBusy);
  assert(caps.base == GrayscaleBase::Separate);
  assert(display.supportsStripGrayscale() == caps.stripUploads);
  assert(display.supportsAsyncGrayscaleBase() == caps.asyncBase);
  assert(display.grayscaleCapabilities(GrayscaleMode::Absolute).supported());
  assert(!display.grayscaleCapabilities(static_cast<GrayscaleMode>(255)).supported());
  display._inversionDirty = true;
  assert(!display.grayscaleCapabilities().asyncBase);
  assert(display.grayscaleCapabilities().stripUploads);
  assert(!display.supportsAsyncGrayscaleBase());
  display._inversionDirty = false;

  CombinedGrayDriver combined;
  display._driver = &combined;
  assert(display.combinesGrayscaleBase());
  assert(display.supportsBusyGrayscaleStaging());
  assert(!display.supportsAsyncGrayscaleBase());
  display._inverted = true;
  caps = display.grayscaleCapabilities();
  assert(!caps.supported() && !caps.stripUploads && !caps.asyncBase && !caps.stagingWhileBusy);
  assert(!display.combinesGrayscaleBase() && !display.supportsBusyGrayscaleStaging());
  assert(!display.supportsStripGrayscale());
  display._inverted = false;

  TestUc8179 uc8179;
  TestUc8279X4 uc8279;
  for (PanelDriver* driver : {static_cast<PanelDriver*>(&uc8179), static_cast<PanelDriver*>(&uc8279)}) {
    display._driver = driver;
    caps = display.grayscaleCapabilities();
    assert(caps.supported() && !caps.stripUploads && !caps.asyncBase && !caps.stagingWhileBusy);
    assert(display.grayscaleCapabilities(GrayscaleMode::Absolute).supported());
    assert(!display.grayscaleCapabilities(GrayscaleMode::Absolute).stripUploads);
  }
  // Queries must neither start a refresh nor write the panel bus.
  assert(display._bus.writes.empty() && !display.isRefreshPending());
}

static void testAbsolutePipeline() {
  TestSsd1677 driver;
  FreeInkDisplay display(1, 2, 3, 4, 5, 6);
  display.begin();
  display._driver = &driver;
  driver.begin(display._bus);
  const auto bw = frame(33), lsb = frame(14), msb = frame(29);
  std::memcpy(display.getFrameBuffer(), bw.data(), bw.size());
  const auto absolute = GrayscaleMode::Absolute;
  assert(display.grayscaleCapabilities(absolute).base == GrayscaleBase::Combined);
  for (bool strips : {false, true}) {
    display._bus.clear();
    assert(display.displayGrayscaleBase(absolute));
    assert(display._bus.writes.empty());
    if (strips) {
      for (unsigned y = 0; y < 480; y += 80) {
        display.writeGrayscalePlaneStrip(FreeInkDisplay::GRAY_PLANE_LSB, lsb.data() + y * 100, y, 80);
        display.writeGrayscalePlaneStrip(FreeInkDisplay::GRAY_PLANE_MSB, msb.data() + y * 100, y, 80);
      }
    } else
      display.copyGrayscaleBuffers(lsb.data(), msb.data());
    Bytes plane0, plane1;
    for (const auto& w : display._bus.writes) {
      if (w.command == 0x24) plane0.insert(plane0.end(), w.bytes.begin(), w.bytes.end());
      if (w.command == 0x26) plane1.insert(plane1.end(), w.bytes.begin(), w.bytes.end());
    }
    assert(plane0.size() == lsb.size() && plane1.size() == msb.size());
    for (size_t i = 0; i < lsb.size(); ++i) {
      assert(plane0[i] == uint8_t(~lsb[i]) && plane1[i] == uint8_t(~msb[i]));
    }
    for (const auto& w : display._bus.writes) assert(w.command != 0x20);
    display.displayGrayBuffer(false);
    assert(std::count_if(display._bus.writes.begin(), display._bus.writes.end(),
                         [](const auto& w) { return w.command == 0x20; }) == 1);
    assert(lastRegister(display._bus, 0x22) == 0xCC);

    display.cleanupGrayscaleBuffers(bw.data());

    display._bus.clear();
    display.displayBufferAsync(FreeInkDisplay::FAST_REFRESH);
    assert(lastRegister(display._bus, 0x22) == 0xD7);
    display.waitRefreshComplete();
  }
  // Explicit shutdown must use its own activation after the gray refresh wait.
  assert(display.displayGrayscaleBase(absolute));
  display.copyGrayscaleBuffers(lsb.data(), msb.data());
  display._bus.clear();
  display.displayGrayBuffer(true);
  std::vector<uint8_t> activations;
  for (const auto& w : display._bus.writes) {
    if (w.command == 0x22) activations.push_back(w.bytes.at(0));
  }
  assert((activations == std::vector<uint8_t>{0xCC, 0x03}));

  for (unsigned failure = 0; failure < 6; ++failure) {
    assert(display.displayGrayscaleBase(absolute));
    display._bus.clear();
    if (failure == 0) display.copyGrayscaleLsbBuffers(lsb.data());  // missing MSB
    if (failure == 1) display.writeGrayscalePlaneStrip(FreeInkDisplay::GRAY_PLANE_LSB, lsb.data(), 80, 80);
    if (failure == 2) display.writeGrayscalePlaneStrip(FreeInkDisplay::GRAY_PLANE_LSB, lsb.data(), 0, 481);
    if (failure == 3) display.copyGrayscaleLsbBuffers(nullptr);
    if (failure == 4) {
      display.copyGrayscaleBuffers(lsb.data(), msb.data());
      display.copyGrayscaleLsbBuffers(lsb.data());  // duplicate plane
    }
    if (failure == 5) {
      display.copyGrayscaleMsbBuffers(msb.data());
      display.copyGrayscaleLsbBuffers(lsb.data());
    }
    display.displayGrayBuffer();
    for (const auto& w : display._bus.writes) assert(w.command != 0x20);
    display.cleanupGrayscaleBuffers(nullptr);
    display._bus.clear();
    display.displayBuffer(FreeInkDisplay::FAST_REFRESH, true);
    assert(lastRegister(display._bus, 0x22) == 0xD7);
  }
  assert(display.displayGrayscaleBase(absolute));
  display.copyGrayscaleLsbBuffers(lsb.data());
  display.setInverted(true);
  assert(display._grayscaleMode == GrayscaleMode::Overlay);
  assert(!display.displayGrayscaleBase(absolute));
  display.setInverted(false);
  display._bus.clear();
  assert(display.displayGrayscaleBase(absolute));
  assert(display._bus.writes.empty() && display._inversionDirty);
  display.copyGrayscaleBuffers(lsb.data(), msb.data());
  display.displayGrayBuffer();
  assert(!display._inversionDirty);
  assert(display.displayGrayscaleBase(absolute));
  display.deepSleep();
  assert(display._grayscaleMode == GrayscaleMode::Overlay);
  display.releaseBuffers();

  XpDisplaySsd1677Config unsupported{};
  assert(xp_display_ssd1677_default_config(&unsupported) == XP_DISPLAY_OK);
  unsupported.absolute = 0;
  TestSsd1677 other(&unsupported, sizeof(unsupported));
  FreeInkDisplay noAbsolute(1, 2, 3, 4, 5, 6);
  noAbsolute._driver = &other;
  assert(!noAbsolute.displayGrayscaleBase(absolute));
  assert(noAbsolute._bus.writes.empty());
}

template <class Driver>
static void testUltraChipAbsolute(bool reverse, unsigned gateOffset, bool inverted) {
  for (bool snapshot : {false, true})
    for (bool turnOff : {false, true}) {
      Driver driver;
      FreeInkDisplay display(1, 2, 3, 4, 5, 6);
      display.begin();
      display._driver = &driver;
      failPanelPsram = !snapshot;
      driver.begin(display._bus);
      failPanelPsram = false;
      const auto bw = frame(91), lsb = frame(13), msb = frame(29);
      memcpy(display.getFrameBuffer(), bw.data(), bw.size());
      assert(display.displayGrayscaleBase(GrayscaleMode::Absolute));
      display._bus.clear();
      display.copyGrayscaleBuffers(lsb.data(), msb.data());
      for (unsigned p = 0; p < 2; ++p) {
        const auto& input = p ? msb : lsb;
        const auto command = p ? 0x13 : 0x10;
        const auto it = std::find_if(display._bus.writes.begin(), display._bus.writes.end(),
                                     [command](const auto& w) { return w.command == command; });
        assert(it != display._bus.writes.end() && it->bytes.size() == 60000);
        for (unsigned y = 0; y < 600; ++y)
          for (unsigned x = 0; x < 100; ++x) {
            uint8_t expected = 0xff;
            if (y >= gateOffset && y < gateOffset + 480) {
              unsigned row = y - gateOffset;
              if (reverse) row = 479 - row;
              expected = input[row * 100 + x];
              if (inverted) expected = uint8_t(~expected);
            }
            assert(it->bytes[y * 100 + x] == expected);
          }
      }

      display.displayGrayBuffer(turnOff);

      display.cleanupGrayscaleBuffers(bw.data());

      display.displayBuffer(FreeInkDisplay::FAST_REFRESH);

      // Incomplete uploads are canceled without a gray activation and still force a clean.
      assert(display.displayGrayscaleBase(GrayscaleMode::Absolute));
      display.copyGrayscaleLsbBuffers(lsb.data());
      display._bus.clear();
      display.displayGrayBuffer();
      for (const auto& w : display._bus.writes) assert(w.command != 0x12);
      display.cleanupGrayscaleBuffers(bw.data());

      display.displayGrayscaleBase(FreeInkDisplay::HALF_REFRESH);

      display.releaseBuffers();
    }
}

static void testUc8179GrayShadeSplit() {
  TestUc8179 driver;
  freeink::EpdBus bus;
  driver.begin(bus);
  const auto bw = frame(91), lsb = frame(13), msb = frame(29);
  for (auto mode : {GrayscaleMode::Absolute, GrayscaleMode::Overlay}) {
    driver.beginGrayscale(bus, bw.data(), mode, RefreshMode::Half, false);
    driver.copyGrayscaleLsb(bus, lsb.data());
    driver.copyGrayscaleMsb(bus, msb.data());
    bus.clear();
    driver.displayGray(bus, bw.data(), false, nullptr, mode == GrayscaleMode::Absolute);
    const auto light =
        std::find_if(bus.writes.begin(), bus.writes.end(), [](const auto& w) { return w.command == 0x22; });
    const auto dark =
        std::find_if(bus.writes.begin(), bus.writes.end(), [](const auto& w) { return w.command == 0x23; });
    assert(light != bus.writes.end() && dark != bus.writes.end());
    assert(light->bytes.size() == 42 && dark->bytes.size() == 42);
    assert(light->bytes[0] == 0x20 && light->bytes[1] == 2 && light->bytes[2] == 2);
    auto expected = light->bytes;
    expected[2] = 1;
    expected[3] = 2;
    assert(dark->bytes == expected);
    std::vector<size_t> pllWrites;
    size_t refresh = bus.writes.size();
    for (size_t i = 0; i < bus.writes.size(); ++i) {
      if (bus.writes[i].command == 0x30 && bus.writes[i].bytes.size() == 1) pllWrites.push_back(i);
      if (bus.writes[i].command == 0x12) refresh = i;
    }
    if (mode == GrayscaleMode::Absolute) {
      assert(pllWrites.size() == 2);
      assert(bus.writes[pllWrites[0]].bytes[0] == 0x05 && bus.writes[pllWrites[1]].bytes[0] == 0x06);
      assert(pllWrites[0] < refresh && refresh < pllWrites[1]);
    } else {
      assert(pllWrites.empty());
    }
  }
}

template <class Driver>
static void testDirectSleep() {
  Driver driver;
  FreeInkDisplay display(1, 2, 3, 4, 5, 6);
  display.begin();
  display._driver = &driver;
  driver.begin(display._bus);
  const auto bw = frame(11), lsb = frame(17), msb = frame(29);
  std::memcpy(display.getFrameBuffer(), bw.data(), bw.size());
  const auto activations = [&]() {
    return std::count_if(display._bus.writes.begin(), display._bus.writes.end(),
                         [](const auto& w) { return w.command == 0x12; });
  };
  assert(display.grayscaleCapabilities(GrayscaleMode::Direct).base == GrayscaleBase::Combined);
  for (auto fallback : {FreeInkDisplay::HALF_REFRESH, FreeInkDisplay::FAST_REFRESH}) {
    display._bus.clear();
    assert(display.displayGrayscaleBase(GrayscaleMode::Direct, fallback));
    assert(activations() == 0);
    display.copyGrayscaleBuffers(lsb.data(), msb.data());
    assert(activations() == 0);
    display.displayGrayBuffer(false);
    assert(activations() == 1);
    display.cleanupGrayscaleBuffers(bw.data());
    display.displayBuffer(FreeInkDisplay::FAST_REFRESH, false);
    assert(activations() > 1);
  }
  display._bus.clear();
  assert(display.displayGrayscaleBase(GrayscaleMode::Direct));
  display.copyGrayscaleLsbBuffers(lsb.data());
  display.displayGrayBuffer(false);
  assert(activations() == 0);
  display.deepSleep();
}

static void testUc8279X4WaveformSelection() {
  for (uint8_t variant : {0x02, 0x68, 0x69}) {
    BoardConfig::ACTIVE.displayControllerVariant = variant;
    TestUc8279X4 driver;
    EpdBus bus;
    driver.begin(bus);
    const auto bw = frame(11);
    Bytes lsb(48000, 0), msb(48000, 0);
    const auto bank = [&]() {
      std::vector<Bytes> rows(5);
      for (const auto& w : bus.writes)
        if (w.command >= 0x20 && w.command <= 0x24 && w.bytes.size() == 49) rows[w.command - 0x20] = w.bytes;
      for (const auto& row : rows) assert(row.size() == 49);
      return rows;
    };
    const auto render = [&](GrayscaleMode mode, uint8_t mask, bool factory) {
      std::fill(msb.begin(), msb.end(), mask);
      driver.beginGrayscale(bus, bw.data(), mode, RefreshMode::Half, false);
      driver.copyGrayscaleLsb(bus, lsb.data());
      driver.copyGrayscaleMsb(bus, msb.data());
      bus.clear();
      driver.displayGray(bus, bw.data(), false, nullptr, factory);
      return bank();
    };
    const auto quality = render(GrayscaleMode::Direct, 0, false);
    assert(quality[2] != quality[3]);
    assert(render(GrayscaleMode::Absolute, 0, false) == quality);

    for (uint8_t mask : {0x00, 0x01, 0x03}) {
      const auto text = render(GrayscaleMode::Overlay, mask, false);
      assert(text != quality);
      assert(text[2] == text[3]);
      const uint8_t timing = variant == 0x02 ? 2 : 3;
      for (unsigned t = 0; t < 5; ++t) {
        Bytes expected = {1, 2, timing, 1, 1, 1, 1, 0, 0, 0, 0, 0, 1, 1};
        expected.resize(49, 0);
        if (t == 1) expected[3] |= 0x40;
        if (t == 2 || t == 3) expected[2] |= 0x80;
        if (t == 4) expected[3] |= 0x80;
        assert(text[t] == expected);
      }
    }
    assert(render(GrayscaleMode::Overlay, 0x07, false) == quality);
    assert(render(GrayscaleMode::Overlay, 0, true) == quality);
    // An image pass must not leave the next sparse page on the quality bank.
    assert(render(GrayscaleMode::Overlay, 0x01, false) != quality);
  }
  BoardConfig::ACTIVE.displayControllerVariant = 0x68;
}

static void testStickyAbsolute() {
  BoardConfig::ACTIVE.board = BoardConfig::Board::Sticky;
  auto& driver = ssd1677Driver();

  assert(driver.grayscaleCapabilities(GrayscaleMode::Absolute).supported());
  FreeInkDisplay display(1, 2, 3, 4, 5, 6);
  display.begin();
  display._driver = &driver;
  driver.begin(display._bus);
  const auto bw = frame(33), lsb = frame(14), msb = frame(29);
  std::memcpy(display.getFrameBuffer(), bw.data(), bw.size());
  display._bus.clear();
  assert(display.displayGrayscaleBase(GrayscaleMode::Absolute));
  assert(display._bus.writes.empty());
  display.copyGrayscaleBuffers(lsb.data(), msb.data());
  display.displayGrayBuffer(false);
  assert(lastRegister(display._bus, 0x22) == 0xCC);

  display.cleanupGrayscaleBuffers(bw.data());
  display._bus.clear();
  display.displayBuffer(FreeInkDisplay::FAST_REFRESH);
  assert(lastRegister(display._bus, 0x22) == 0xF7);
  display.releaseBuffers();
}

static void testMetalio() {
  BoardConfig::ACTIVE.board = BoardConfig::Board::MetalioEInk4;
  auto& driver = ssd1677Driver();
  EpdBus bus;
  driver.begin(bus);
  assert(lastRegister(bus, 0x3C) == 0x01);
  assert(driver.grayscaleCapabilities(GrayscaleMode::Absolute).supported());
  assert(driver.grayscaleCapabilities().supported());
  const auto bw = frame(42);
  bus.clear();
  // Cold FAST uses the demo's two-partial black pulse, never OTP D7. Both
  // phases run the vendor B/W fast LUT (0xCC activation, no OTP 0xFC).
  driver.display(bus, bw.data(), nullptr, RefreshMode::Fast, false);
  assert(lastRegister(bus, 0x22) == 0xCC);
  unsigned activations = 0;
  std::vector<Bytes> oldPlanes;
  for (const auto& w : bus.writes) {
    if (w.command == 0x20) ++activations;
    if (w.command == 0x26) oldPlanes.push_back(w.bytes);
    if (w.command == 0x22) assert(w.bytes == Bytes({0xCC}));
    if (w.command == 0x32) assert(w.bytes == Bytes(lut_fast_metalio, lut_fast_metalio + 105));
    assert(w.command != 0x1A);
  }
  assert(activations == 2 && bus.waits == 2);
  assert(oldPlanes.size() == 3);
  assert(oldPlanes[0] == Bytes(bw.size(), 0xFF));
  assert(oldPlanes[1] == Bytes(bw.size(), 0x00));
  assert(oldPlanes[2] == bw);

  bus.clear();
  driver.display(bus, bw.data(), nullptr, RefreshMode::Fast, false);
  assert(lastRegister(bus, 0x22) == 0xCC);
  assert(lastRegister(bus, 0x18) == 0x80);
  assert(lastRegister(bus, 0x3C) == 0x80);
  assert(lastRegister(bus, 0x2C) == 0x10);
  for (const auto& w : bus.writes)
    if (w.command == 0x21) assert(w.bytes == Bytes({0, 0}));

  bus.clear();
  driver.displayGray(bus, bw.data(), false, nullptr, false);
  // X4 external-LUT AA path: LUT + voltage tail written, border parked at 0xC0,
  // absolute 0xCC activation.
  assert(lastRegister(bus, 0x22) == 0xCC);
  assert(lastRegister(bus, 0x3C) == 0xC0);
  bool lutWritten = false;
  for (const auto& w : bus.writes)
    if (w.command == 0x32) lutWritten = true;
  assert(lutWritten);
  // Exit grayscale the way the facade does so the next FAST isn't promoted.
  driver.cleanupGrayscaleBuffers(bus, bw.data());
  bus.clear();
  driver.displayStart(bus, bw.data(), bw.data(), RefreshMode::Fast, true);
  assert(lastRegister(bus, 0x22) == 0xCF);  // LUT paint, then analog/clock off
  driver.displayFinish(bus, bw.data());
  assert(lastRegister(bus, 0x22) == 0xCF);

  // Deferred FAST must resync both planes from the frame retained by the facade.
  assert(lastPlane(bus, 0x24) == bw && lastPlane(bus, 0x26) == bw);
  bus.clear();
  driver.displayStart(bus, bw.data(), nullptr, RefreshMode::Half, true);
  assert(bus.waits == 1);  // black pulse done; target waveform still pending
  unsigned pulses = 0;
  for (const auto& w : bus.writes)
    if (w.command == 0x20) ++pulses;
  assert(pulses == 2);
  assert(lastPlane(bus, 0x26) == Bytes(bw.size(), 0));
  driver.displayFinish(bus, bw.data());
  assert(lastPlane(bus, 0x26) == bw && lastPlane(bus, 0x24) == bw);
  assert(lastRegister(bus, 0x22) == 0xCF);
  driver.deepSleep(bus);
  assert(lastRegister(bus, 0x10) == 0x03);
}

int main(int argc, char** argv) {
  if (argc > 1 && std::strcmp(argv[1], "window") == 0) {
    testUc8279X4Window();
    return 0;
  }
  if (argc > 1 && std::strcmp(argv[1], "metalio") == 0) {
    testMetalio();
    std::puts("Metalio refresh, temperature, grayscale fallback and async power-down passed");
    return 0;
  }
  if (argc > 1) {
    testStickyAbsolute();
    std::puts("Sticky absolute capability, activation, power-down and B/W recovery passed");
    return 0;
  }
  testUc8179GrayShadeSplit();
  testUc8279X4WaveformSelection();
  testDirectSleep<TestUc8179>();
  testDirectSleep<TestUc8279X4>();
  testUltraChipAbsolute<TestUc8179>(true, 0, false);
  for (uint8_t variant : {0x02, 0x68, 0x69}) {
    BoardConfig::ACTIVE.displayControllerVariant = variant;
    testUltraChipAbsolute<TestUc8279X4>(false, 120, true);
  }
  testAbsolutePipeline();
  testCapabilities();
  testGrayLifetime();
  testStream<TestUc8179>(true, 0);
  testStream<TestUc8279X4>(false, 120);
  testSsd();
  testAsyncFrame<TestUc8179>();
  testAsyncFrame<TestUc8279X4>();
#ifndef EINK_DISPLAY_SINGLE_BUFFER_MODE
  testGrayCleanupBaseline();
#endif
  std::puts("Pro plane bytes, transaction counts, clean refreshes, power state and async frame ownership passed");
}
