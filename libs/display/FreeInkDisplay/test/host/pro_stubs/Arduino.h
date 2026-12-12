#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#define HIGH 1
#define PROGMEM
#define pgm_read_byte(p) (*(p))
inline unsigned long measurementMs;
inline unsigned long& fakeMillis() {
  static unsigned long t;
  return t;
}
inline unsigned long millis() { return ++fakeMillis() + measurementMs; }
inline unsigned long fakeDelayMs;
#ifdef FREEINK_TEST_X4_TRACE
inline bool textReady = false;
inline int digitalRead(int) {
  const bool ready = textReady;
  textReady = false;
  return ready ? HIGH : 0;
}
inline void delay(unsigned long ms) { fakeDelayMs += ms; }
#elif defined(FREEINK_TEST_C3_TIMING)
inline unsigned fakeOneMsDelays;
inline void delay(unsigned long ms) {
  fakeDelayMs += ms;
  if (ms == 1) ++fakeOneMsDelays;
}
inline unsigned fakeBusyHighSamples;
inline int digitalRead(int) {
  if (!fakeBusyHighSamples) return 0;
  --fakeBusyHighSamples;
  return HIGH;
}
#else
inline void delay(unsigned long ms) { fakeDelayMs += ms; }
#ifdef FREEINK_TEST_M5
#define OUTPUT 1
#define INPUT 0
inline void pinMode(int, int) {}
inline unsigned readyPolls = 0;
inline int digitalRead(int) {
  ++readyPolls;
  return HIGH;
}
#else
inline int digitalRead(int) { return 0; }
#endif
#endif

#define LOW 0
#define DRAM_ATTR
inline void delayMicroseconds(unsigned) {}
inline void digitalWrite(int, int) {}
struct FakeSerial {
  explicit operator bool() const { return false; }
  template <class... T>
  void printf(const char*, T...) {}
};
inline FakeSerial Serial;
