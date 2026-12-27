#pragma once
// Host stub: the I2C test mutes the ESP log while it scans the bus.
enum esp_log_level_t { ESP_LOG_NONE, ESP_LOG_ERROR, ESP_LOG_WARN, ESP_LOG_INFO };
inline esp_log_level_t esp_log_level_get(const char*) { return ESP_LOG_INFO; }
inline void esp_log_level_set(const char*, esp_log_level_t) {}
