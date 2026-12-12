#pragma once

#if FREEINK_DRIVER_SSD2677
PanelDriver& ssd2677Driver() {
  alignas(XP_DISPLAY_STATE_ALIGN) static uint8_t state[XP_DISPLAY_SSD2677_STATE_BYTES];
  static uint8_t scratch[1024];
  static const XpDisplayRetainedConfig config{scratch, sizeof(scratch), 0};
  static RustPanelDriver driver(XP_DISPLAY_SSD2677, state, sizeof(state),
                                BoardConfig::ACTIVE.board == BoardConfig::Board::Sticky ? 1 : 0, &config,
                                sizeof(config));
  return driver;
}
#endif
#if FREEINK_DRIVER_SSD1677
PanelDriver& ssd1677Driver() {
  alignas(void*) static uint8_t state[XP_DISPLAY_SSD1677_STATE_BYTES];
  static RustPanelDriver instance(XP_DISPLAY_SSD1677, state, sizeof(state), 0, nullptr, 0);
  return instance;
}
#endif

static void ssdImageGrayLevels(uint32_t, BoardConfig::Board, uint8_t[4]) {}
