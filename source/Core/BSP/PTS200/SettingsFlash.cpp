#include "BSP_Flash.h"
#include "HeatTrace.hpp"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>

namespace {
std::atomic<bool> loggingEnabled{false};
constexpr char    partition[]         = "ironcfg";
constexpr char    settingsNamespace[] = "ironos";
constexpr char    key[]               = "settings";
constexpr char    tag[]               = "PTS200 settings";

esp_err_t openSettings(nvs_open_mode_t mode, nvs_handle_t &handle) {
  esp_err_t result = nvs_flash_init_partition(partition);
  if (result == ESP_ERR_NVS_NO_FREE_PAGES || result == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    // Only the dedicated IronOS partition is reinitialised on a layout mismatch.
    result = nvs_flash_erase_partition(partition);
    if (result == ESP_OK) {
      result = nvs_flash_init_partition(partition);
    }
  }
  if (result == ESP_OK) {
    result = nvs_open_from_partition(partition, settingsNamespace, mode, &handle);
  }
  return result;
}
} // namespace

void flash_read_buffer(uint8_t *buffer, uint16_t length) {
  nvs_handle_t handle;
  size_t       actualLength = length;
  esp_err_t    result       = openSettings(NVS_READONLY, handle);
  if (result == ESP_OK) {
    result = nvs_get_blob(handle, key, buffer, &actualLength);
    nvs_close(handle);
  }
  if (result != ESP_OK || actualLength != length) {
    memset(buffer, 0xFF, length);
    if (result != ESP_ERR_NVS_NOT_FOUND) {
      ESP_LOGW(tag, "Settings unavailable (%s, %u bytes)", esp_err_to_name(result), unsigned(actualLength));
    }
  }
}

void flash_save_buffer(const uint8_t *buffer, uint16_t length) {
  nvs_handle_t handle;
  esp_err_t    result = openSettings(NVS_READWRITE, handle);
  if (result == ESP_OK) {
    result = nvs_set_blob(handle, key, buffer, length);
    if (result == ESP_OK) {
      result = nvs_commit(handle);
    }
    nvs_close(handle);
  }
  if (result != ESP_OK) {
    ESP_LOGE(tag, "Saving settings failed: %s", esp_err_to_name(result));
  }
}

namespace {
void traceKey(char (&key)[12], uint32_t slot) { std::snprintf(key, sizeof(key), "heat_run%lu", static_cast<unsigned long>(slot)); }
} // namespace

uint32_t PTS200::latestHeatRun() {
  nvs_handle_t handle;
  if (nvs_open_from_partition("heatlog", settingsNamespace, NVS_READONLY, &handle) != ESP_OK) {
    return 0;
  }
  uint32_t                         latest = 0;
  const std::unique_ptr<HeatTrace> candidate(new (std::nothrow) HeatTrace);
  if (!candidate) {
    nvs_close(handle);
    return 0;
  }
  for (uint32_t slot = 0; slot < heatRunSlots; ++slot) {
    char key[12];
    traceKey(key, slot);
    // The slot IDs are recovered from their committed blobs, so no separate index can go stale.
    size_t size = sizeof(*candidate);
    if (nvs_get_blob(handle, key, candidate.get(), &size) == ESP_OK && size >= offsetof(HeatTrace, samples) && candidate->run > latest) {
      latest = candidate->run;
    }
  }
  nvs_close(handle);
  return latest;
}

bool PTS200::saveHeatTrace(const HeatTrace &trace) {
  nvs_handle_t handle;
  auto         error = nvs_open_from_partition("heatlog", settingsNamespace, NVS_READWRITE, &handle);
  if (error == ESP_OK) {
    const size_t size = offsetof(HeatTrace, samples) + trace.count * sizeof(HeatSample);
    char         key[12];
    traceKey(key, trace.run % heatRunSlots);
    error = nvs_set_blob(handle, key, &trace, size);
    if (error == ESP_OK) {
      error = nvs_commit(handle);
    }
    nvs_close(handle);
  }
  if (error != ESP_OK) {
    ESP_LOGE(tag, "Saving heat trace failed: %s", esp_err_to_name(error));
  }
  return error == ESP_OK;
}

bool PTS200::readHeatTrace(HeatTrace &trace, uint32_t run) {
  if (!run) {
    run = latestHeatRun();
  }
  if (!run) {
    return false;
  }
  nvs_handle_t handle;
  if (nvs_open_from_partition("heatlog", settingsNamespace, NVS_READONLY, &handle) != ESP_OK) {
    return false;
  }
  size_t size = sizeof(trace);
  char   key[12];
  traceKey(key, run % heatRunSlots);
  const auto error = nvs_get_blob(handle, key, &trace, &size);
  nvs_close(handle);
  return error == ESP_OK && trace.run == run && trace.count <= sizeof(trace.samples) / sizeof(HeatSample) && size == offsetof(HeatTrace, samples) + trace.count * sizeof(HeatSample);
}

bool PTS200::heatLoggingEnabled() { return loggingEnabled.load(); }

void PTS200::loadHeatLogging() {
  const auto traceError = nvs_flash_init_partition("heatlog");
  if (traceError != ESP_OK) {
    ESP_LOGE(tag, "Heat trace partition unavailable: %s", esp_err_to_name(traceError));
  }
  nvs_handle_t handle;
  uint8_t      enabled = 0;
  if (nvs_open_from_partition(partition, settingsNamespace, NVS_READONLY, &handle) == ESP_OK) {
    nvs_get_u8(handle, "heat_logging", &enabled);
    nvs_close(handle);
  }
  loggingEnabled.store(enabled != 0);
}

bool PTS200::setHeatLogging(bool enabled) {
  nvs_handle_t handle;
  if (nvs_open_from_partition(partition, settingsNamespace, NVS_READWRITE, &handle) != ESP_OK) {
    return false;
  }
  auto error = nvs_set_u8(handle, "heat_logging", enabled);
  if (error == ESP_OK) {
    error = nvs_commit(handle);
  }
  nvs_close(handle);
  if (error == ESP_OK) {
    loggingEnabled.store(enabled);
  }
  return error == ESP_OK;
}
