#pragma once

#include <PanelDrivers.h>
#if defined(ESP_PLATFORM)
#include <sdkconfig.h>
#endif

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include <esp_intr_alloc.h>
#include <xp_display.h>

#include "EpdBus.h"

namespace freeink {
// One active UC8253 render. The caller owns the Arduino SPI transaction through drain().
class X3BandTransfer {
 public:
  explicit X3BandTransfer(XpDisplaySource* pixels) : source(pixels) {}
  XpDisplaySource* source;
  void prepare();
  void release();
  bool write(EpdBus& bus, const uint8_t* rows, size_t bytes, size_t first = 0, size_t columns = 99);
  void drain();
  void finishGray();
  EpdBus::Transaction grayTransaction;
  EpdBus* grayBus = nullptr;
  uint8_t trailingCommand = 0;
  bool trailingPending = false;
  [[noreturn]] void abortSource();

 private:
  uint8_t* buffer = nullptr;
  static void IRAM_ATTR completed(void* context);
  void IRAM_ATTR launch();
  bool writePolled(const uint8_t* rows, size_t bytes, size_t first, size_t columns);
  void waitForBurst();
  void waitUntilClear(uint32_t mask);
  intr_handle_t interrupt = nullptr;
  const uint32_t* volatile next = nullptr;
  volatile uint16_t remaining = 0;
  volatile bool active = false;
  volatile bool pendingUpdate = false;
  int8_t panelCs = -1;
};
}  // namespace freeink
#endif
