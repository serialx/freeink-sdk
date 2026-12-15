#pragma once
#include <Arduino.h>

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>
namespace freeink {
enum class BusyPolarity : uint8_t { ActiveHigh, ActiveLow, X3TwoPhase, UcIdleHigh, ActiveLowReady };
struct EpdPins {
  int8_t sclk, mosi, cs, dc, rst, busy, powerEnable = -1;
};
class X3BandTransfer;
class EpdBus {
#if CONFIG_IDF_TARGET_ESP32C3
  friend class RustPanelDriver;
  X3BandTransfer* _textTransfer = nullptr;
#endif
 public:
  struct Write {
    uint8_t command;
    std::vector<uint8_t> bytes;
    unsigned transactions = 0;
    unsigned long elapsedMs = fakeDelayMs;
    bool combined = false;
  };
  class Transaction {
   public:
    Transaction() : _bus(nullptr) {}
    Transaction& operator=(Transaction&& other) noexcept {
      end();
      _bus = other._bus;
      other._bus = nullptr;
      return *this;
    }
    explicit Transaction(EpdBus& bus) : _bus(&bus) {
      assert(!_bus->transaction);
      _bus->transaction = true;
      if (!_bus->writes.empty()) ++_bus->writes.back().transactions;
    }
    ~Transaction() { end(); }
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    Transaction(Transaction&& other) noexcept : _bus(other._bus) { other._bus = nullptr; }
    void end() {
      if (_bus) {
        assert(_bus->transaction);
        _bus->capture();
#ifdef FREEINK_SSD_ORACLE
        _bus->frames.push_back(_bus->writes.back().bytes.size());
#endif
        _bus->transaction = false;
        _bus = nullptr;
      }
    }
    void cmd(uint8_t c) { _bus->writes.push_back({c, {}, 1}); }
    void data(uint8_t d) { writeBytes(&d, 1); }
    void writeBytes(const uint8_t* p, uint16_t n) {
      assert(_bus && _bus->transaction && !_bus->writes.empty());
      _bus->writes.back().bytes.insert(_bus->writes.back().bytes.end(), p, p + n);
    }

   private:
    EpdBus* _bus;
  };
  std::vector<Write> writes;
  std::vector<size_t> busyWaitWriteCounts;
  std::vector<size_t> refreshWaitWriteCounts;
  std::vector<unsigned long> busyWaitElapsedMs;
  std::vector<unsigned long> refreshWaitElapsedMs;
  std::vector<BusyPolarity> busyWaitPolarities;
  bool transaction = false;
  unsigned waits = 0, refreshes = 0, powerOns = 0;
  uint8_t interval = 0;
#ifdef FREEINK_DEVICE_EEGO_A4
  unsigned busyPollsPerRefresh = 0, powerOffs = 0, deepSleeps = 0, panelSettings = 0;
  mutable unsigned busyPolls = 0;
  uint8_t vcom = 0;
  std::vector<uint8_t> oldAtPrevRefresh, newAtPrevRefresh, lut21, lut22, lut23, lut24;
  std::vector<std::vector<uint8_t>> lut20s;
#endif
  size_t lutBytes = 0;
  std::vector<uint8_t> oldPlane, newPlane, oldAtRefresh, newAtRefresh, lastBank, lastBwBank, rawRegisters;
  void capture() {
    if (writes.empty()) return;
    const auto& w = writes.back();
    if (w.command == 0x10) oldPlane = w.bytes;
    if (w.command == 0x13) newPlane = w.bytes;
    if (w.command == 0x50 && !w.bytes.empty()) interval = w.bytes[0];
    if (w.command == 0x20) {
      lutBytes = w.bytes.size();
      if (w.bytes.size() == 42) {
        lastBwBank = w.bytes;
        lastBank = w.bytes;
      }
      if (w.bytes.size() == 49) {
        lastBank = w.bytes;
        rawRegisters.clear();
      }
    }
    if (w.bytes.size() == 49 && w.command >= 0x20 && w.command <= 0x24 &&
        (rawRegisters.empty() || rawRegisters.back() != w.command))
      rawRegisters.push_back(w.command);
  }
  ~EpdBus() { recordTrace(); }
  void clear() {
    assert(!transaction);
    recordTrace();
    writes.clear();
    waits = 0;
    busyWaitWriteCounts.clear();
    busyWaitPolarities.clear();
    refreshWaitWriteCounts.clear();
    busyWaitElapsedMs.clear();
    refreshWaitElapsedMs.clear();
  }
  void begin(const EpdPins&, uint32_t, BusyPolarity, int8_t = -1, int8_t = -1) {}
  void cmd(uint8_t c) {
    assert(!transaction);
    capture();
#ifdef FREEINK_DEVICE_EEGO_A4
    if (c == 0x00) ++panelSettings;
    if (c == 0x02) ++powerOffs;
    if (c == 0x07) ++deepSleeps;
    if (c == 0x12) {
      oldAtPrevRefresh = oldAtRefresh;
      newAtPrevRefresh = newAtRefresh;
      busyPolls = busyPollsPerRefresh;
    }
#endif
    if (c == 0x04) ++powerOns;
    if (c == 0x12) {
      ++refreshes;
      oldAtRefresh = oldPlane;
      newAtRefresh = newPlane;
    }
    writes.push_back({c, {}});
  }
  void data(uint8_t b) { data(&b, 1); }
  void data(const uint8_t* p, uint16_t n) {
    assert(!transaction);
    ++writes.back().transactions;
#ifdef FREEINK_SSD_ORACLE
    frames.push_back(writes.back().bytes.size() + n);
#endif
    writes.back().bytes.insert(writes.back().bytes.end(), p, p + n);
    capture();
  }
  Transaction beginTxn() { return Transaction(*this); }
  void fillPlane(uint8_t c, uint8_t v, uint16_t h, uint16_t wb) {
    cmd(c);
    auto txn = beginTxn();
    writes.back().bytes.assign(size_t(h) * wb, v);
  }
  void sendPlaneFlipped(uint8_t c, const uint8_t* p, uint16_t h, uint16_t wb) {
    cmd(c);
    auto txn = beginTxn();
    while (h) txn.writeBytes(p + --h * wb, wb);
  }
  void cmdData2(uint8_t c, uint8_t a, uint8_t b) {
    const uint8_t bytes[] = {a, b};
    cmdData(c, bytes, 2);
  }
  void cmdData(uint8_t c, const uint8_t* p, uint16_t n) {
#ifdef FREEINK_DEVICE_EEGO_A4
    if (c == 0x82) vcom = p[0];
    if (c == 0x21) lut21.assign(p, p + n);
    if (c == 0x22) lut22.assign(p, p + n);
    if (c == 0x23) lut23.assign(p, p + n);
    if (c == 0x24) lut24.assign(p, p + n);
    if (c == 0x20) lut20s.emplace_back(p, p + n);
#endif
    cmd(c);
    data(p, n);
    writes.back().combined = true;
  }
#ifdef FREEINK_SSD_ORACLE
  std::vector<size_t> frames, resets;
  bool busy = false;
  void reset(uint16_t = 0) { resets.push_back(writes.size()); }
#else
  void reset(uint16_t ms = 0) { delay(ms); }
#endif
  void waitBusy(BusyPolarity polarity, const char* tag) {
    busyWaitPolarities.push_back(polarity);
    waitBusy(tag);
  }
  enum class WaitResult { Complete, Missing, Stuck };
  WaitResult result = WaitResult::Complete;
  unsigned reads = 0, failAt = 0;
  WaitResult waitActiveLow(const char* tag, uint16_t missing, uint16_t timeout) {
    assert(timeout > missing);
    waitBusy(BusyPolarity::ActiveLow, tag);
    if (result == WaitResult::Missing) fakeMillis() += missing;
    return result;
  }
  uint8_t reading = 0;
  unsigned long runMs = 9400;
  void readHalfDuplex(uint8_t command, uint8_t* data, uint16_t length) {
    assert(command == 0x81 && length == 1);
    *data = ++reads == failAt ? 0 : reading;
    writes.push_back({command, {reading}, 1});
    writes.back().combined = true;
  }
  void waitBusy(const char* = nullptr) {
    if (!writes.empty() && writes.back().command == 0x80) measurementMs += runMs;
    assert(!transaction);
    busyWaitWriteCounts.push_back(writes.size());
    busyWaitElapsedMs.push_back(fakeDelayMs);
    ++waits;
  }
  void waitRefreshComplete(const char* = nullptr) {
#ifdef FREEINK_TEST_X4_TRACE
    textReady = !stuck;
#endif
    assert(!transaction);
#ifdef FREEINK_TEST_X3_ORACLE
    fakeBusyHighSamples = 1;
#endif
    refreshWaitWriteCounts.push_back(writes.size());
    refreshWaitElapsedMs.push_back(fakeDelayMs);
    ++waits;
  }
#ifdef FREEINK_SSD_ORACLE
  bool isBusy() const { return busy; }
#else
  bool stuck = false;
  bool isBusy() const {
#ifdef FREEINK_DEVICE_EEGO_A4
    if (busyPolls) {
      --busyPolls;
      return true;
    }
#endif
    return stuck || (!writes.empty() && writes.back().command == 0x80);
  }
#endif
  EpdPins pins() const { return {}; }
  void setBusyWaitHooks(void (*)(), void (*)()) {}
  void setBusyWaitSliceHook(bool (*)(int8_t, uint8_t)) {}

 private:
  static void traceLength(std::FILE* file, uint64_t size) {
    for (unsigned byte = 0; byte < 8; ++byte) std::fputc((size >> (byte * 8)) & 0xff, file);
  }
  void recordTrace() const {
    const char* path = std::getenv("FREEINK_RECORD_TRACE");
    if (!path) return;
    auto* file = std::fopen(path, "ab");
    assert(file);
    // Each batch begins with a LE u64 count, then command/u64 length/data records.
    traceLength(file, writes.size());
    for (const auto& write : writes) {
      std::fputc(write.command, file);
      traceLength(file, write.bytes.size());
      if (!write.bytes.empty()) std::fwrite(write.bytes.data(), 1, write.bytes.size(), file);
    }
    if (std::getenv("FREEINK_TRACE_TIMING")) {
      for (const auto& write : writes) {
        traceLength(file, write.transactions);
        traceLength(file, write.elapsedMs);
      }
      traceLength(file, busyWaitWriteCounts.size());
      for (auto count : busyWaitWriteCounts) traceLength(file, count);
      for (auto ms : busyWaitElapsedMs) traceLength(file, ms);
      traceLength(file, fakeDelayMs);
#ifdef FREEINK_TEST_M5
      traceLength(file, readyPolls);
#endif
    }
    std::fclose(file);
  }
};
}  // namespace freeink
