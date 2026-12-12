#include <BoardConfig.h>
#include <cassert>
#include <cstdio>
#include <vector>

#ifdef NATIVE_X3
#include "src/driver/Uc8253X3Driver.h"
#include "src/driver/Uc8279Driver.h"
using Older = freeink::Uc8253X3Driver;
using Newer = freeink::Uc8279Driver;
#else
#include "RustPanels.h"
#include "src/bus/X3BandTransfer.h"

// The host Rust bus reverses bands directly through the recording transaction.
void freeink::X3BandTransfer::prepare() {}
void freeink::X3BandTransfer::release() {}
void freeink::X3BandTransfer::finishGray() {}
void freeink::X3BandTransfer::abortSource() { std::abort(); }
bool freeink::X3BandTransfer::write(EpdBus&, const uint8_t*, size_t, size_t, size_t) { std::abort(); }

using Older = TestUc8253;
using Newer = TestPanel<XP_DISPLAY_UC8279_X3>;
#endif

using namespace freeink;

static void trace(EpdBus& bus, const char* label, bool older) {
  printf("%s\n", label);
  size_t waits = 0;
  for (size_t i = 0; i < bus.writes.size(); ++i) {
    const auto& w = bus.writes[i];
    printf("%02x %zu %u %d %lu\n", w.command, w.bytes.size(), w.transactions, w.combined, w.elapsedMs);
    for (auto byte : w.bytes) printf("%02x", byte);
    puts("");
    for (auto end : bus.busyWaitWriteCounts) {
      if (end == i + 1) {
        puts("busy");
        ++waits;
      }
    }
    for (auto end : bus.refreshWaitWriteCounts) {
      if (end == i + 1) {
        assert(w.command == 0x12);
        // UC8253 splits the same wait at START/FINISH.
        puts(older ? "busy" : "finish");
        ++waits;
      }
    }
  }
  assert(waits == bus.waits);
  bus.clear();
  fakeBusyHighSamples = 0;
}

template <class Driver>
static void exercise(bool older) {
  EpdBus bus;
  Driver d;
  std::vector<uint8_t> fb(99 * 528);
  for (size_t i = 0; i < fb.size(); ++i) fb[i] = i * 17 + i / 99;
#ifndef NATIVE_X3
  uint8_t scratch[99 * 80];
  XpDisplaySource source{sizeof(source), fb.data(), scratch, sizeof(scratch), 80, 792,
                         [](void* ctx, uint8_t* out, uint16_t y, uint16_t rows) -> uint32_t {
                           memcpy(out, static_cast<uint8_t*>(ctx) + y * 99, rows * 99);
                           return 0;
                         }};
  assert(d.setResidentTextSource(bus, &source));
#endif
  d.begin(bus);
  trace(bus, "init", older);
  auto paint = [&](const char* label, RefreshMode mode, unsigned count, bool off = false) {
    fb[99]++;
    const auto before = bus.refreshes;
    d.display(bus, fb.data(), nullptr, mode, off);
    assert(bus.refreshes == before + count);
    trace(bus, label, older);
  };
  paint("boot", RefreshMode::Fast, older ? 2 : 1);
  paint("content", RefreshMode::Fast, older ? 3 : 1);
  paint("warm", RefreshMode::Fast, 1);
  d.requestResync(2);
  paint("resync", RefreshMode::Full, older ? 4 : 1, true);
  for (auto mode : {GrayscaleMode::Overlay, GrayscaleMode::Absolute, GrayscaleMode::Direct}) {
    d.beginGrayscale(bus, fb.data(), mode, RefreshMode::Fast, false);
    d.copyGrayscaleLsb(bus, fb.data());
    d.copyGrayscaleMsb(bus, fb.data());
    d.displayGray(bus, fb.data(), false, nullptr, mode != GrayscaleMode::Overlay);
    if (!older) {
      const std::vector<uint8_t> order = mode == GrayscaleMode::Overlay
          ? std::vector<uint8_t>{0x20, 0x23, 0x22, 0x21, 0x24}
          : std::vector<uint8_t>{0x20, 0x24, 0x22, 0x23, 0x21};
      assert(bus.rawRegisters == order);
      if (mode != GrayscaleMode::Overlay) {
        unsigned rows = 0;
        for (const auto& w : bus.writes) {
          if (w.bytes.size() != 49) continue;
          assert(w.bytes[28] == 1 && w.bytes[33] == 1 && w.bytes[34] == 1);
          ++rows;
        }
        assert(rows == 5);
      }
    }
    trace(bus, "gray", older);
    if (mode != GrayscaleMode::Direct) d.cleanupGrayscaleBuffers(bus, fb.data());
    if (older && mode == GrayscaleMode::Overlay) {
      d.beginGrayscale(bus, fb.data(), GrayscaleMode::Absolute, RefreshMode::Half, false);
      trace(bus, "half-after-cleanup", older);
    }
    paint("return", RefreshMode::Fast, older && mode == GrayscaleMode::Direct ? 3 : 1);
  }
#ifndef NATIVE_X3
  assert(d.clearResidentTextSource(bus));
#endif
  d.deepSleep(bus);
  trace(bus, "sleep", older);
}

int main() {
  BoardConfig::ACTIVE.displayWidth = 792;
  BoardConfig::ACTIVE.displayHeight = 528;
  exercise<Older>(true);
  exercise<Newer>(false);
}
