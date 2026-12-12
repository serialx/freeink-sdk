#pragma once
constexpr int ESP_RST_DEEPSLEEP = 1;
inline int esp_reset_reason() { return ESP_RST_DEEPSLEEP; }
