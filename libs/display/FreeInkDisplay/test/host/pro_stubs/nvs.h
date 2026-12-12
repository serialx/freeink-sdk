#pragma once
#include <cassert>
#include <cstring>
#include <cstdint>
using nvs_handle_t = unsigned;
constexpr int ESP_OK = 0, NVS_READONLY = 0, NVS_READWRITE = 1;
namespace fakeNvs {
inline uint8_t blob[4]{}, pending[4]{};
inline size_t size = 0;
inline bool failWrite = false, failCommit = false;
inline unsigned reads = 0, commits = 0;
}
inline int nvs_open(const char* name, int, nvs_handle_t* handle) {
  assert(!std::strcmp(name, "freeink_epd"));
  *handle = 1;
  return ESP_OK;
}
inline int nvs_get_blob(nvs_handle_t, const char* key, void* data, size_t* size) {
  assert(!std::strcmp(key, "vcom_hist") && *size == 4);
  ++fakeNvs::reads;
  std::memcpy(data, fakeNvs::blob, fakeNvs::size);
  *size = fakeNvs::size;
  return ESP_OK;
}
inline int nvs_set_blob(nvs_handle_t, const char* key, const void* data, size_t size) {
  assert(!std::strcmp(key, "vcom_hist") && size == 4);
  std::memcpy(fakeNvs::pending, data, size);
  return fakeNvs::failWrite ? -1 : ESP_OK;
}
inline int nvs_commit(nvs_handle_t) {
  if (fakeNvs::failCommit) return -1;
  ++fakeNvs::commits;
  fakeNvs::size = 4;
  std::memcpy(fakeNvs::blob, fakeNvs::pending, 4);
  return ESP_OK;
}
inline void nvs_close(nvs_handle_t) {}
