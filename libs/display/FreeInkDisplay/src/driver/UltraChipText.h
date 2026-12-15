#pragma once

#include <BoardConfig.h>

#include <array>

#include "../lut/X4ProImageLuts.h"
#include "../lut/X4ProTextAaLuts.h"
#include "X4ProTextAa.h"

namespace freeink {
// Version 1 of the X4 composer passed to xp_display_extra. The SDK owns the
// workspace and profile bytes. Rust owns all controller state and transfers.
struct UltraChipSelectors {
  const uint8_t* low;
  const uint8_t* high;
  const uint8_t* profile;
  uint8_t voltage;
  bool clean;
};

struct UltraChipText {
  void* context;
  bool (*allocate)(void*);
  void (*invalidate)(void*);
  void (*begin)(void*, const uint8_t*, bool, bool);
  const uint8_t* (*stage)(void*, uint8_t, const uint8_t*, uint16_t, uint16_t);
  bool (*compose)(void*, uint8_t, UltraChipSelectors*);
  void (*finish)(void*);
  const uint8_t* (*base)(void*);
  const uint8_t* (*ink)(void*);
  const uint8_t* image;
};

namespace ultrachip {
using Page = TextPagePolicy::Page;
struct Workspace {
  X4ProTextAa aa;
  TextPagePolicy policy;
};

inline constexpr const uint8_t* profiles[] = {kTextUc8279Normal, kTextUc8279First, kTextUc8279Periodic,
                                              kTextUc8279Clean};

struct TextWaveform {
  uint8_t timing[12];
  uint8_t level[4][2];
};
// Normal page, 19 frames: white W18, hold idle, gray B6 W2, black B18.
constexpr TextWaveform kTextNormal = {{0x00, 0x06, 0x02, 0x06, 0x04, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01},
                                      {{0xAA, 0x00}, {0x00, 0x00}, {0x60, 0x00}, {0x55, 0x00}}};
// First page after a full GC, 21 frames: gray B6 W3.
constexpr TextWaveform kTextFirst = {{0x00, 0x06, 0x03, 0x06, 0x04, 0x01, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01},
                                     {{0xAA, 0x00}, {0x00, 0x00}, {0x60, 0x00}, {0x55, 0x00}}};
// Every fourth page and the page after a clean pass, 20 frames: held white
// gets two white frames.
constexpr TextWaveform kTextPeriodic = {{0x00, 0x06, 0x02, 0x06, 0x04, 0x01, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01},
                                        {{0xAA, 0x00}, {0x20, 0x00}, {0x60, 0x00}, {0x55, 0x00}}};
// Clean pass, 38 frames, in place of a full GC inside the reader: white goes
// B18 then W18, black W18 then B18, gray and hold B18 then a short swing.
constexpr TextWaveform kTextClean = {{0x00, 0x06, 0x02, 0x06, 0x04, 0x01, 0x00, 0x06, 0x02, 0x06, 0x02, 0x01},
                                     {{0x55, 0xAA}, {0x55, 0x12}, {0x55, 0x12}, {0xAA, 0x55}}};

#if FREEINK_DEVICE_X4PRO
// Let new strokes start one frame before erasing the previous page.
// Gray B5 W1 limits the transient dark edge. White and black still get
// 18 drive frames each, and gray's net dose remains +4 in 19 frames.
constexpr TextWaveform kProNormal = {{0x00, 0x01, 0x04, 0x01, 0x0C, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01},
                                     {{0x2A, 0x80}, {0x00, 0x00}, {0x58, 0x00}, {0x55, 0x00}}};
// Same shift on periodic turns. Held white still gets W2 at frames 7-8.
constexpr TextWaveform kProPeriodic = {{0x00, 0x01, 0x04, 0x01, 0x02, 0x01, 0x00, 0x0A, 0x01, 0x01, 0x00, 0x01},
                                       {{0x2A, 0xA0}, {0x02, 0x00}, {0x58, 0x00}, {0x55, 0x40}}};
#endif

constexpr auto convert8179(const TextWaveform& waveform) {
  std::array<uint8_t, 5 * 42> rows{};
  for (unsigned row = 0; row < 5; ++row) {
    auto* dest = rows.data() + row * 42;
    for (unsigned i = 0; i < 12; ++i) dest[i] = waveform.timing[i];
    if (row) {
      dest[0] = waveform.level[row - 1][0];
      dest[6] = waveform.level[row - 1][1];
    }
  }
  return rows;
}
inline constexpr auto rows8179 =
    std::array{convert8179(kTextNormal), convert8179(kTextFirst), convert8179(kTextPeriodic), convert8179(kTextClean)};

template <bool is8179>
Page nextPage(Workspace& w) {
  const Page page = w.policy.next();
  if (!is8179 && BoardConfig::ACTIVE.displayControllerVariant == 0x68) {
    return !w.aa.onPanel() || page == Page::Clean || page == Page::First ? Page::Clean : Page::Normal;
  }
  return page;
}

inline Workspace& workspace(void* ctx) { return *static_cast<Workspace*>(ctx); }

template <bool is8179>
const UltraChipText& composer() {
  static Workspace storage;
  static const UltraChipText table{
      &storage,
      [](void* ctx) {
        auto& w = workspace(ctx);
        w.aa.allocate(true, 100, 480);
        w.policy.reset();
        return w.aa.ready();
      },
      [](void* ctx) { workspace(ctx).aa.invalidate(); },
      [](void* ctx, const uint8_t* base, bool clean, bool gc) {
        auto& w = workspace(ctx);
        if (clean) w.policy.requestClean();
        if (gc) w.policy.gcDone();
        w.aa.begin(base);
      },
      [](void* ctx, uint8_t plane, const uint8_t* data, uint16_t y, uint16_t rows) -> const uint8_t* {
        auto& aa = workspace(ctx).aa;
        aa.stage(plane, data, y, rows);
        if (aa.active() || !aa.ready() || !aa.planeComplete(plane)) return nullptr;
        return plane ? aa.high() : aa.low();
      },
      [](void* ctx, uint8_t voltage, UltraChipSelectors* out) {
        auto& w = workspace(ctx);
        const Page page = nextPage<is8179>(w);
        if (!w.aa.compose(TextPagePolicy::pass(page))) return false;
        const auto index = static_cast<unsigned>(page);
        *out = {w.aa.low(), w.aa.high(), is8179 ? rows8179[index].data() : profiles[index],
                TextPagePolicy::defaultVcom(page) ? voltage : TextPagePolicy::textVcom(voltage), page == Page::Clean};
#if FREEINK_DEVICE_X4PRO
        if (is8179 && BoardConfig::isX4Pro()) {
          static constexpr auto normal = convert8179(kProNormal);
          static constexpr auto periodic = convert8179(kProPeriodic);
          if (page == Page::Normal) out->profile = normal.data();
          if (page == Page::Periodic) out->profile = periodic.data();
        }
#endif
        return true;
      },
      [](void* ctx) {
        auto& w = workspace(ctx);
        const Page page = nextPage<is8179>(w);
        int doses[4];
        textProfileDoses(profiles[static_cast<unsigned>(page)], doses);
        w.aa.finish(doses[0], doses[1], doses[2], doses[3]);
        w.policy.shown(page);
      },
      [](void* ctx) { return workspace(ctx).aa.base(); },
      [](void* ctx) { return workspace(ctx).aa.ink(); },
      is8179 || BoardConfig::isX4Classic() ? nullptr : kX4ProImage};
  return table;
}
}  // namespace ultrachip
}  // namespace freeink
