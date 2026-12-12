// Exercise the same public interface in the native SDK and the Rust adapter.
#include <esp_heap_caps.h>

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

#include "src/driver/Ssd1677Driver.h"
#include "src/driver/Ssd2677Driver.h"

using namespace freeink;
using Bytes = std::vector<uint8_t>;
constexpr auto fast = RefreshMode::Fast;

static void number(size_t value) {
  for (unsigned n = 0; n < 8; ++n) std::putchar((static_cast<uint64_t>(value) >> (8 * n)) & 255);
}
template <class T>
static void values(const std::vector<T>& data) {
  number(data.size());
  for (auto value : data) number(value);
}

static void trace(const EpdBus& bus) {
  assert(!bus.transaction);
  number(bus.writes.size());
  for (const auto& w : bus.writes) {
    number(w.command);
    number(w.transactions);
    number(w.elapsedMs);
    number(w.bytes.size());
    if (!w.bytes.empty()) std::fwrite(w.bytes.data(), 1, w.bytes.size(), stdout);
  }
  values(bus.frames);
  values(bus.resets);
  values(bus.busyWaitWriteCounts);
  values(bus.busyWaitElapsedMs);
  values(bus.refreshWaitWriteCounts);
  values(bus.refreshWaitElapsedMs);
  number(fakeDelayMs);
}

int main(int argc, char** argv) {
  assert(argc == 3);
  failPanelPsram = !strcmp(argv[2], "oom");
  [[maybe_unused]] const bool packed = !strcmp(argv[1], "2677");
#if FREEINK_DEVICE_PICCO
  const uint8_t yrd[] = {0xca, 0xfe, 0, 0x16, 0x77, 2, 0x10, 1, 0, 0x91};
  memcpy(fakePanelId, yrd, 10);
  if (!strcmp(argv[1], "depg")) fakePanelId[5] = 0;
  if (!strcmp(argv[1], "opm")) memcpy(fakePanelId, "W040B3\0\0\0", 10);
  if (packed || !strcmp(argv[1], "unknown")) memset(fakePanelId, 255, 10);
  if (packed) memcpy(fakePanelRev, "\x07\x01\x01", 3);
  number(piccoProbePanel());
#endif
#if FREEINK_DEVICE_PICCO || FREEINK_DEVICE_STICKY
  auto& driver = packed ? ssd2677Driver() : ssd1677Driver();
#else
  auto& driver = ssd1677Driver();
#endif
  EpdBus bus;
  driver.begin(bus);
  number(static_cast<unsigned>(driver.busyPolarity()));
  uint8_t levels[4];
  driver.imageGrayLevels(levels);
  for (auto level : levels) number(level);
  number(driver.grayscaleWhileInverted());
  const auto g = driver.geometry();
  Bytes page(g.bufferSize, 255), low(g.bufferSize), high(g.bufferSize);
  for (size_t i = 0; i < page.size(); i++) {
    low[i] = static_cast<uint8_t>(i * 37 + 5);
    high[i] = static_cast<uint8_t>(i * 13 + 7);
  }
  auto mono = [&](RefreshMode mode, bool off = false) { driver.display(bus, page.data(), nullptr, mode, off); };
  auto gray = [&](GrayscaleMode mode, bool strips = false) {
    const bool image = mode == GrayscaleMode::Absolute;
    const auto caps = driver.grayscaleCapabilities(mode);
    number(static_cast<unsigned>(caps.encoding));
    number(static_cast<unsigned>(caps.base));
    number(caps.stripUploads);
    number(caps.asyncBase);
    driver.beginGrayscale(bus, page.data(), mode, fast, false);
    if (strips && caps.stripUploads) {
      for (auto plane : {GrayPlane::Lsb, GrayPlane::Msb}) {
        const auto* data = plane == GrayPlane::Lsb ? low.data() : high.data();
        driver.writeGrayscalePlaneStrip(bus, plane, data, 0, 11);
        driver.writeGrayscalePlaneStrip(bus, plane, data + 11 * g.widthBytes, 11, g.height - 11);
      }
    } else {
      driver.copyGrayscaleLsb(bus, low.data());
      driver.copyGrayscaleMsb(bus, high.data());
    }
    driver.displayGray(bus, page.data(), false, nullptr, image);
  };
  // D11, D14. Cross the redraw threshold in both directions and change intent.
  mono(fast);
  std::fill_n(page.begin(), page.size() / 8, 0x3c);
  mono(fast, true);
  std::fill_n(page.begin(), page.size() / 8 + 1, 0x81);
  mono(fast);
  mono(RefreshMode::Half);
  mono(RefreshMode::Full, true);
  driver.setBackgroundHint(true);
  mono(fast);
  driver.setBackgroundHint(false);
  driver.setReaderRefresh(true);
  mono(fast);
  driver.setReaderRefresh(false);
  mono(fast);
  mono(fast);
  if (driver.displayStart(bus, page.data(), nullptr, fast, true)) driver.displayFinish(bus, page.data());
  // D12, D15. Repeated text, an unaligned overlay, cleanup, then a mono window.
  driver.setReaderRefresh(true);
  gray(GrayscaleMode::Overlay);
  driver.cleanupGrayscaleBuffers(bus, page.data());
  page[0] ^= 15;
  gray(GrayscaleMode::Overlay, true);
  number(driver.canUpdateGrayscaleWindow());
  number(driver.displayGrayscaleWindow(bus, page.data(), 3, 2, 11, 3));
  driver.cleanupGrayscaleBuffers(bus, page.data());
  driver.displayWindow(bus, page.data(), nullptr, 8, 5, 24, 7, false);
  gray(GrayscaleMode::Overlay);
  driver.cleanupGrayscaleBuffers(bus, page.data());
  mono(fast);
  gray(GrayscaleMode::Overlay);
  driver.cleanupGrayscaleBuffers(bus, page.data());
  driver.setReaderRefresh(false);
  mono(fast);
  // D13, D15. Ordinary overlay masks, full image, patch and restore.
  gray(GrayscaleMode::Overlay);
  mono(fast);
  gray(GrayscaleMode::Absolute, true);
  number(driver.displayRetainedGrayscaleOverlay(bus, page.data(), 3, 2, 11, 3));
  number(driver.displayRetainedGrayscaleOverlay(bus, nullptr, 3, 2, 11, 3));
  number(driver.displayRetainedGrayscaleOverlay(bus, nullptr, 799, 2, 11, 3));
  mono(fast);
  number(driver.displayRetainedGrayscaleOverlay(bus, nullptr, 3, 2, 11, 3));
  driver.setReaderRefresh(true);
  if (driver.grayscaleCapabilities().base == GrayscaleBase::Combined) {
    gray(GrayscaleMode::Overlay);
    driver.cleanupGrayscaleBuffers(bus, page.data());
    driver.beginGrayscale(bus, page.data(), GrayscaleMode::Overlay, fast, false);
    driver.copyGrayscaleLsb(bus, low.data());
    driver.displayGray(bus, page.data(), false, nullptr, false);
    mono(fast);
    driver.beginGrayscale(bus, page.data(), GrayscaleMode::Overlay, fast, false);
    driver.cleanupGrayscaleBuffers(bus, nullptr);
  }
  driver.deepSleep(bus);
  driver.begin(bus);
  mono(fast);
  trace(bus);
}
