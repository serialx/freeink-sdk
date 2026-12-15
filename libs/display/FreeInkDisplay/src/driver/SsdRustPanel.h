#pragma once

#if !CONFIG_IDF_TARGET_ESP32C3 && (FREEINK_DRIVER_SSD1677 || FREEINK_DRIVER_SSD2677)
// Only the buffered profiles can own an SDK charge map. Rust owns panel RAM,
// waveform selection, power, and both Picco history planes.
class BufferedSsd final : public RustPanelDriver {
 public:
  BufferedSsd(uint32_t controller, void* state, uint32_t bytes, uint32_t variant, const void* config, uint32_t size)
      : RustPanelDriver(controller, state, bytes, variant, config, size), packed(controller == XP_DISPLAY_SSD2677) {}

  void begin(EpdBus& bus) override {
    const auto g = geometry();
    const auto board = BoardConfig::ACTIVE.board;
    const bool classic = BoardConfig::isX4Classic();
    bool enabled = packed || classic || board == BoardConfig::Board::XteinkX4Pro ||
                   board == BoardConfig::Board::Sticky || board == BoardConfig::Board::MetalioEInk4;
#if FREEINK_DEVICE_PICCO
    enabled |= BoardConfig::ACTIVE.displayControllerVariant == PiccoDepg0397;
#endif
    // Match native allocation priority. The charge map gets PSRAM before the old plane.
    if (packed) invoke(&bus, XP_DISPLAY_OP_SSD2677_INIT);
    text.allocate(enabled, g.widthBytes, g.height);
    text.setHoldGray(!packed && classic);
#if FREEINK_DEVICE_X4PRO
    stockText = !packed && BoardConfig::isX4Pro();
#ifdef FREEINK_SSD1677_CONFIG
    stockText &= !FREEINK_SSD1677_CONFIG().textAaLut;
#endif
    text.setPassHoldsGray(stockText);
    policy.reset();
#endif
    image = restoreOwed = false;
    if (packed) {
      invoke(&bus, XP_DISPLAY_OP_SSD2677_HISTORY);
    } else {
      RustPanelDriver::begin(bus);
    }
  }

  void setReaderRefresh(bool reading) override {
    reader = reading;
    RustPanelDriver::setReaderRefresh(reading);
  }

  bool grayscaleWhileInverted() const override {
#if FREEINK_DEVICE_PICCO
    const auto variant = BoardConfig::ACTIVE.displayControllerVariant;
    return packed || variant == PiccoYrd0426 || variant == PiccoOpm040b3;
#else
    return false;
#endif
  }

  GrayscaleCapabilities grayscaleCapabilities(GrayscaleMode mode) const override {
    if (mode == GrayscaleMode::Overlay && reader && text.ready())
      return {GrayscaleEncoding::OverlayMasks, GrayscaleBase::Combined, !packed, false, false};
    return RustPanelDriver::grayscaleCapabilities(mode);
  }

  void display(EpdBus& bus, const uint8_t* fb, const uint8_t* prev, RefreshMode mode, bool off) override {
    prepareMono(bus, prev, mode);
    RustPanelDriver::display(bus, fb, prev, mode, off);
  }

  bool displayStart(EpdBus& bus, const uint8_t* fb, const uint8_t* prev, RefreshMode mode, bool off) override {
    prepareMono(bus, prev, mode);
    return RustPanelDriver::displayStart(bus, fb, prev, mode, off);
  }

  void displayWindow(EpdBus& bus, const uint8_t* fb, const uint8_t* prev, uint16_t x, uint16_t y, uint16_t w,
                     uint16_t h, bool off) override {
    if (!packed && (!fb || !valid(x, y, w, h) || (x | w) % 8)) return;
    image = false;
    restore(bus, true);
    text.invalidate();
    RustPanelDriver::displayWindow(bus, fb, prev, x, y, w, h, off);
  }

  void displayGrayscaleBase(EpdBus& bus, const uint8_t* fb, RefreshMode fallback, bool off) override {
    display(bus, fb, nullptr, fallback, off);
  }

  void beginGrayscale(EpdBus& bus, const uint8_t* fb, GrayscaleMode mode, RefreshMode fallback, bool off) override {
    image = mode == GrayscaleMode::Absolute;
    staged[0] = staged[1] = 0;
    if (mode == GrayscaleMode::Overlay && reader && text.ready() && fb) {
      auto r = request(XP_DISPLAY_OP_SSD_TEXT_BEGIN);
      r.data = fb;
      r.arg = static_cast<uint32_t>(fallback);
#if FREEINK_DEVICE_X4PRO
      r.mode = stockText && text.onPanel();
      if (r.mode && fallback != RefreshMode::Fast) policy.requestClean();
#endif
      if (invoke(&bus, r)) {
#if FREEINK_DEVICE_X4PRO
        if (stockText) policy.gcDone();
#endif
        text.invalidate();
        restoreOwed = false;
      }
      text.begin(fb);
      return;
    }
    restore(bus, mode != GrayscaleMode::Absolute && readsRed(fallback));
    text.invalidate();
    RustPanelDriver::beginGrayscale(bus, fb, mode, fallback, off);
  }

  void copyGrayscaleLsb(EpdBus& bus, const uint8_t* fb) override {
    if (text.active()) return text.stage(0, fb, 0, geometry().height);
    if (image) staged[0] = fb ? geometry().height : 0;
    RustPanelDriver::copyGrayscaleLsb(bus, fb);
  }
  void copyGrayscaleMsb(EpdBus& bus, const uint8_t* fb) override {
    if (text.active()) return text.stage(1, fb, 0, geometry().height);
    if (image) staged[1] = fb ? geometry().height : 0;
    RustPanelDriver::copyGrayscaleMsb(bus, fb);
  }
  void writeGrayscalePlaneStrip(EpdBus& bus, GrayPlane plane, const uint8_t* rows, uint16_t y,
                                uint16_t count) override {
    if (text.active() && !packed) return text.stage(plane == GrayPlane::Msb, rows, y, count);
    if (image && !packed) {
      auto& next = staged[plane == GrayPlane::Msb];
      if (!rows || !count || y != next || y >= geometry().height || count > geometry().height - y)
        image = false;
      else
        next += count;
    }
    RustPanelDriver::writeGrayscalePlaneStrip(bus, plane, rows, y, count);
  }

  void displayGray(EpdBus& bus, const uint8_t* fb, bool off, const unsigned char* lut, bool factory) override {
    if (!text.active()) return RustPanelDriver::displayGray(bus, fb, off, lut, factory);
    TextPass pass = TextPass::Normal;
#if FREEINK_DEVICE_X4PRO
    const bool window = text.windowActive();
    const auto page = window ? TextPagePolicy::Page::Normal : policy.next();
    if (stockText) pass = TextPagePolicy::pass(page);
#endif
    if (!text.compose(pass)) {
      restore(bus, true, true);
      text.invalidate();
      invoke(&bus, XP_DISPLAY_OP_SSD_TEXT_FAILED);
      return;
    }
    XpDisplaySsdText source{&text,
                            geometry().bufferSize,
                            text.high(),
                            text.low(),
                            text.base(),
                            [](void* ctx, int32_t black, int32_t gray, int32_t hold, int32_t white) {
                              static_cast<X4ProTextAa*>(ctx)->finish(black, gray, hold, white);
                            },
                            [](void* ctx, uint8_t* mask) { static_cast<X4ProTextAa*>(ctx)->writeGrayMask(mask); }};
    auto r = request(XP_DISPLAY_OP_SSD_TEXT);
    r.data = reinterpret_cast<const uint8_t*>(&source);
    r.data_len = sizeof(source);
    r.flags = off;
    r.arg = text.holdsGray() || text.windowActive();
#if FREEINK_DEVICE_X4PRO
    if (stockText) {
      static constexpr const uint8_t* tables[] = {kTextSsd1677Normal, kTextSsd1677First, kTextSsd1677Periodic,
                                                 kTextSsd1677Clean};
      r.lut = tables[static_cast<unsigned>(page)];
      r.lut_len = 110;
      source.finish = [](void* ctx, int32_t, int32_t, int32_t, int32_t) {
        auto& self = *static_cast<BufferedSsd*>(ctx);
        const auto page = self.text.windowActive() ? TextPagePolicy::Page::Normal : self.policy.next();
        int doses[4];
        textProfileDoses(ultrachip::profiles[static_cast<unsigned>(page)], doses);
        self.text.finish(doses[0], doses[1], doses[2], doses[3]);
      };
      source.context = this;
      source.mask = [](void* ctx, uint8_t* mask) { static_cast<BufferedSsd*>(ctx)->text.writeGrayMask(mask); };
    }
#endif
    restoreOwed = false;
    if (!invoke(&bus, r)) {
      text.invalidate();
      return;
    }
#if FREEINK_DEVICE_X4PRO
    if (stockText && !window) policy.shown(page);
#endif
  }

  bool canUpdateGrayscaleWindow() const override {
    return text.canUpdateWindow() && (!packed || invoke(nullptr, XP_DISPLAY_OP_SSD_GRAY_PENDING));
  }
  bool displayGrayscaleWindow(EpdBus& bus, const uint8_t* fb, uint16_t x, uint16_t y, uint16_t w, uint16_t h) override {
    if (!valid(x, y, w, h) || !canUpdateGrayscaleWindow() || !text.beginWindow(fb, x, y, w, h)) return false;
    displayGray(bus, fb, true, nullptr, false);
    return text.onPanel();
  }
  bool displayRetainedGrayscaleOverlay(EpdBus& bus, const uint8_t* fb, uint16_t x, uint16_t y, uint16_t w,
                                       uint16_t h) override {
    // Retained restoration requires two complete planes from this paint.
    if (!image || staged[0] != geometry().height || staged[1] != geometry().height) return false;
    auto r = request(XP_DISPLAY_OP_SSD_OVERLAY);
    r.data = fb;
    r.x = x;
    r.y = y;
    r.width = w;
    r.height = h;
    return invoke(&bus, r) != 0;
  }
  void cleanupGrayscaleBuffers(EpdBus& bus, const uint8_t* bw) override {
    if (text.active()) return display(bus, bw ? bw : text.base(), nullptr, RefreshMode::Fast, true);
    if (!packed && text.onPanel()) {
      restoreOwed = true;
      invoke(&bus, XP_DISPLAY_OP_SSD_TEXT_CLEANUP);
      return;
    }
    RustPanelDriver::cleanupGrayscaleBuffers(bus, bw);
  }
  void requestResync(uint8_t passes) override {
    text.invalidate();
    restoreOwed = false;
    RustPanelDriver::requestResync(passes);
  }
  void seedPreviousFrame(EpdBus& bus, const uint8_t* fb) override {
    if (fb) restoreOwed = false;
    RustPanelDriver::seedPreviousFrame(bus, fb);
  }
  void deepSleep(EpdBus& bus) override {
    text.invalidate();
    restoreOwed = false;
    RustPanelDriver::deepSleep(bus);
  }

 private:
  bool valid(uint16_t x, uint16_t y, uint16_t w, uint16_t h) const {
    const auto g = geometry();
    return w && h && x < g.width && y < g.height && w <= g.width - x && h <= g.height - y;
  }
  bool readsRed(RefreshMode mode) const { return mode == RefreshMode::Fast || BoardConfig::isMetalioEInk4(); }
  void restore(EpdBus& bus, bool needed, bool force = false) {
    if (!restoreOwed) return;
    restoreOwed = false;
    if (!needed) return;
    auto r = request(XP_DISPLAY_OP_SSD_RESTORE_INK);
    r.data = text.ink();
    r.arg = force;
    invoke(&bus, r);
  }
  void prepareMono(EpdBus& bus, const uint8_t* prev, RefreshMode& mode) {
    if (mode == RefreshMode::Fast && restoreOwed && !reader && !prev &&
        (BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX4Pro || BoardConfig::isX4Classic()))
      mode = RefreshMode::Half;
    image = false;
    restore(bus, !prev && readsRed(mode));
    text.invalidate();
  }
#if FREEINK_DEVICE_X4PRO
  TextPagePolicy policy;
  bool stockText = false;
#endif
  X4ProTextAa text;
  const bool packed;
  bool reader = false;
  bool restoreOwed = false;
  bool image = false;
  uint16_t staged[2] = {};
};
#else
using BufferedSsd = RustPanelDriver;
#endif

#if FREEINK_DRIVER_SSD2677
PanelDriver& ssd2677Driver() {
  alignas(XP_DISPLAY_STATE_ALIGN) static uint8_t state[XP_DISPLAY_SSD2677_STATE_BYTES];
  static uint8_t scratch[1024];
  static const XpDisplayRetainedConfig config{scratch, sizeof(scratch), 0};
  static BufferedSsd driver(XP_DISPLAY_SSD2677, state, sizeof(state),
                            BoardConfig::ACTIVE.board == BoardConfig::Board::Sticky ? 1 : 0, &config, sizeof(config));
  return driver;
}
#endif
#if FREEINK_DRIVER_SSD1677
PanelDriver& ssd1677Driver() {
  alignas(void*) static uint8_t state[XP_DISPLAY_SSD1677_STATE_BYTES];
  static BufferedSsd instance(XP_DISPLAY_SSD1677, state, sizeof(state), 0, nullptr, 0);
  return instance;
}
#endif

static void ssdImageGrayLevels(uint32_t controller, BoardConfig::Board board, uint8_t levels[4]) {
  if (controller == XP_DISPLAY_SSD1677 && board == BoardConfig::Board::XteinkX4Pro) {
    levels[1] = 89;
    levels[2] = 204;
  }
#if FREEINK_DEVICE_PICCO
  if (controller == XP_DISPLAY_SSD2677 && board == BoardConfig::Board::Picco) {
    levels[1] = 92;
    levels[2] = 199;
  }
#endif
}
