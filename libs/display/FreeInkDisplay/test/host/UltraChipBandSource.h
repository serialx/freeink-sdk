#pragma once
#include <xp_display.h>

#include <cassert>
#include <cstring>

// Inject the frozen scene at the host ABI. The real band renderer asks for a
// base or mask by row and owns the only 8000 bytes of panel scratch.
inline const uint8_t* scenePlanes[3];
inline int failBand = -1;
inline uint32_t renderRows(void*, uint8_t* out, uint16_t y, uint16_t rows, uint8_t plane) {
  assert(plane < 3 && rows <= 80 && y + rows <= 480 && scenePlanes[plane]);
  if (failBand > 0 && --failBand == 0) return XP_DISPLAY_INVALID;
  std::memcpy(out, scenePlanes[plane] + y * 100, rows * 100);
  return XP_DISPLAY_OK;
}
inline uint32_t runBandRequest(void* state, const XpDisplayBus* bus, const XpDisplayRequest* input, uint32_t* result) {
  auto r = *input;
  r.flags |= XP_DISPLAY_FLAG_RESIDENT_SOURCE;
  uint8_t scratch[8000];
  XpDisplayPlaneSource source{
      {sizeof(source), nullptr, scratch, sizeof(scratch), 80, 800,
       [](void* p, uint8_t* out, uint16_t y, uint16_t rows) { return renderRows(p, out, y, rows, 0); }},
      renderRows};
  r.data = nullptr;
  auto status = xp_display_execute_source(state, bus, &r, &source.source, result);
  assert(status == XP_DISPLAY_OK);
  return status;
}
#define xp_display_execute runBandRequest
