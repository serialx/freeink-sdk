#include "X3BandTransfer.h"

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include <esp_heap_caps.h>
#include <esp_rom_sys.h>
#include <soc/interrupts.h>
#include <soc/spi_reg.h>
#include <soc/spi_struct.h>

#include <algorithm>
#include <cstdlib>

namespace freeink {
void X3BandTransfer::prepare() {
  if (buffer) return;
#if FREEINK_DEVICE_X4
  const size_t capacity = source->width / 8u * source->rows;
#else
  constexpr size_t capacity = 7920;
#endif
  buffer = static_cast<uint8_t*>(heap_caps_malloc(capacity, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  if (!buffer) return;
  if (esp_intr_alloc(ETS_SPI2_INTR_SOURCE, ESP_INTR_FLAG_IRAM, completed, this, &interrupt) != ESP_OK) {
    heap_caps_free(buffer);
    buffer = nullptr;
  }
}

void X3BandTransfer::release() {
  if (interrupt) {
    esp_intr_free(interrupt);
    interrupt = nullptr;
  }
  heap_caps_free(buffer);
  buffer = nullptr;
}

void X3BandTransfer::launch() {
  const uint16_t bytes = remaining > 64 ? 64 : remaining;
  const unsigned words = (bytes + 3) / 4;
  for (unsigned i = 0; i < words; ++i) GPSPI2.data_buf[i] = next[i];
  next += words;
  remaining -= bytes;
  GPSPI2.ms_dlen.ms_data_bitlen = bytes * 8 - 1;
  GPSPI2.cmd.update = 1;
  // Defer a slow UPDATE to the task. Never spend the hardware deadline in the ISR.
  unsigned spins = 4096;
  while (GPSPI2.cmd.update) {
    if (--spins == 0) {
      pendingUpdate = true;
      GPSPI2.dma_int_ena.trans_done = 0;
      return;
    }
  }
  GPSPI2.cmd.usr = 1;
}

void X3BandTransfer::completed(void* context) {
  auto& transfer = *static_cast<X3BandTransfer*>(context);
  GPSPI2.dma_int_clr.trans_done = 1;
  if (transfer.active && transfer.remaining) {
    transfer.launch();
  } else {
    GPSPI2.dma_int_ena.trans_done = 0;
    transfer.active = false;
  }
}

void X3BandTransfer::drain() {
  if (!active) return;
  const uint32_t start = millis();
  // Sleep while more than about one tick of bytes is left, then poll: the next band starts when the
  // last burst ends instead of at the next scheduler tick.
  constexpr uint16_t tickBytes = 1024;
  while (active && !pendingUpdate && remaining > tickBytes && millis() - start < 200) delay(1);
  while (active && !pendingUpdate && millis() - start < 200) {
  }
  if (!active) return;
  // Drain a completed FIFO even when the notification was delayed or lost.
  esp_intr_disable(interrupt);
  GPSPI2.dma_int_ena.trans_done = 0;
  while (active) {
    waitForBurst();
    completed(this);
  }
  GPSPI2.dma_int_clr.trans_done = 1;
  esp_intr_enable(interrupt);
}

void X3BandTransfer::waitUntilClear(uint32_t mask) {
  if (!(GPSPI2.cmd.val & mask)) return;
  const uint32_t start = micros();
  // Only the shifter can keep its own bit set. Recheck after sampling wall time.
  while (GPSPI2.cmd.val & mask) {
    if (micros() - start >= 1000000 && (GPSPI2.cmd.val & mask)) {
      digitalWrite(panelCs, HIGH);
      abort();
    }
  }
}

void X3BandTransfer::waitForBurst() {
  if (pendingUpdate) {
    waitUntilClear(SPI_UPDATE);
    pendingUpdate = false;
    GPSPI2.cmd.usr = 1;
  }
  waitUntilClear(SPI_USR);
}

bool X3BandTransfer::writePolled(const uint8_t* rows, size_t bytes, size_t first, size_t columns) {
  alignas(4) uint32_t words[16]{};
  for (size_t end = bytes; end; end -= 99) {
    for (size_t offset = 0; offset < columns; offset += sizeof(words)) {
      const size_t count = std::min(sizeof(words), columns - offset);
      memcpy(words, rows + end - 99 + first + offset, count);
      next = words;
      remaining = count;
      launch();
      waitForBurst();
    }
  }
  return true;
}

bool X3BandTransfer::write(EpdBus& bus, const uint8_t* rows, size_t bytes, size_t first, size_t columns) {
  drain();
  if (!bytes) return true;
#if FREEINK_DEVICE_X4
  const bool forward = source->width == 800;
  if (forward ? bytes > 8000 : (bytes > 7920 || bytes % 99)) return false;
#else
  constexpr bool forward = false;
  if (bytes > 7920 || bytes % 99) return false;
#endif
  if (columns == 0 || columns > 99 || first > 99 - columns || (forward && (first || columns != 99))) return false;
  panelCs = bus.pins().cs;
  digitalWrite(bus.pins().dc, HIGH);
  // A rejected interrupt registration/enable precedes this band's first byte.
  if (!buffer || esp_intr_enable(interrupt) != ESP_OK) {
    if (!forward) return writePolled(rows, bytes, first, columns);
    SPI.writeBytes(rows, bytes);
    return true;
  }
  const size_t packed = forward ? bytes : bytes / 99 * columns;
  if (packed % 4) memset(buffer + packed, 0, 4 - packed % 4);
  if (forward) {
    memcpy(buffer, rows, bytes);
  } else {
    for (size_t end = bytes, out = 0; end; end -= 99, out += columns) {
      memcpy(buffer + out, rows + end - 99 + first, columns);
    }
  }
  next = reinterpret_cast<uint32_t*>(buffer);
  remaining = packed;
  active = true;
  GPSPI2.dma_int_clr.trans_done = 1;
  launch();
  if (!pendingUpdate) GPSPI2.dma_int_ena.trans_done = 1;
  return true;
}

void X3BandTransfer::abortSource() {
  // Isolate the panel before logging. An earlier burst may still be clocking.
  if (panelCs >= 0) digitalWrite(panelCs, HIGH);
  GPSPI2.dma_int_ena.trans_done = 0;
  esp_rom_printf("[EPD] resident font presentation invalidated\n");
  abort();
}

void X3BandTransfer::finishGray() {
  if (!grayBus) return;
  drain();
  grayTransaction.end();
  if (trailingPending) grayBus->cmd(trailingCommand);
  trailingPending = false;
  grayBus = nullptr;
}
}  // namespace freeink
#endif
