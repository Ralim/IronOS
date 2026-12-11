#include "UsbControl.hpp"
#include "BSP.h"
#include "HeatTrace.hpp"
#include "LIS2DH12.hpp"
#include "OLED_BSP.hpp"
#include "Settings.h"
#include "Supply.hpp"
#include "TipThermoModel.h"
#include "UsbProtocol.hpp"
#include "cJSON.h"
#include "device/dcd.h"
#include "esp32s2/rom/usb/chip_usb_dw_wrapper.h"
#include "esp_err.h"
#include "esp_private/periph_ctrl.h"
#include "esp_private/usb_phy.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "main.hpp"
#include "soc/rtc_cntl_reg.h"
#include "soc/soc.h"
#include "tusb.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <iterator>

namespace {
// TinyUSB's CDC example VID/PID for development firmware.
constexpr tusb_desc_device_t usbDevice{
    sizeof(tusb_desc_device_t), TUSB_DESC_DEVICE, 0x0200, TUSB_CLASS_MISC, MISC_SUBCLASS_COMMON, MISC_PROTOCOL_IAD, CFG_TUD_ENDPOINT0_SIZE, 0xCAFE, 0x4001, 0x0100, 1, 2, 0, 1};
constexpr uint8_t     usbConfiguration[]{TUD_CONFIG_DESCRIPTOR(1, 2, 0, TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN, 0, 100), TUD_CDC_DESCRIPTOR(0, 0, 0x81, 8, 0x02, 0x82, 64)};
constexpr const char *usbStrings[]{nullptr, "IronOS", "PTS200 Control"};
bool                  updating = false;
} // namespace

// TinyUF2 provides the ROM-independent mass-storage update descriptors.
// The linker routes TinyUSB's requests here so both modes share one stack.
extern "C" const uint8_t  *__real_tud_descriptor_device_cb();
extern "C" const uint8_t  *__real_tud_descriptor_configuration_cb(uint8_t index);
extern "C" const uint16_t *__real_tud_descriptor_string_cb(uint8_t index, uint16_t language);

extern "C" const uint8_t  *__wrap_tud_descriptor_device_cb() { return updating ? __real_tud_descriptor_device_cb() : reinterpret_cast<const uint8_t *>(&usbDevice); }
extern "C" const uint8_t  *__wrap_tud_descriptor_configuration_cb(uint8_t index) { return updating ? __real_tud_descriptor_configuration_cb(index) : usbConfiguration; }
extern "C" const uint16_t *__wrap_tud_descriptor_string_cb(uint8_t index, uint16_t language) {
  if (updating) {
    return __real_tud_descriptor_string_cb(index, language);
  }
  static uint16_t descriptor[24];
  if (index >= std::size(usbStrings)) {
    return nullptr;
  }
  size_t count = 0;
  if (index == 0) {
    descriptor[1] = 0x0409;
    count         = 1;
  } else {
    for (const char *c = usbStrings[index]; *c; ++c) {
      descriptor[++count] = uint8_t(*c);
    }
  }
  descriptor[0] = (TUSB_DESC_STRING << 8) | (2 * count + 2);
  return descriptor;
}

namespace {
using namespace PTS200;
using Usb::Command;
std::atomic<uint8_t>  virtualButtons{0};
std::atomic<uint32_t> connectionEpoch{0};
std::atomic<bool>     hostSeen{false};
std::atomic<bool>     stopUsbTask{false};
std::atomic<bool>     usbTaskStopped{false};
usb_phy_handle_t      controlPhy = nullptr;

const char *jsonBool(bool value) { return value ? "true" : "false"; }

bool writeUsb(const char *line, size_t length) {
  const int64_t deadline = esp_timer_get_time() + 200000;
  size_t        sent     = 0;
  while (sent < length && tud_cdc_connected() && esp_timer_get_time() < deadline) {
    const uint32_t count = tud_cdc_write(line + sent, length - sent);
    sent += count;
    tud_cdc_write_flush();
    if (!count) {
      vTaskDelay(pdMS_TO_TICKS(5));
    }
  }
  return sent == length;
}

const cJSON *rpcId     = nullptr;
bool         rpcActive = false;
cJSON       *rpcChunks = nullptr;

bool sendRpc(const cJSON *id, cJSON *result, int error, const char *message) {
  auto *response = cJSON_CreateObject();
  cJSON_AddStringToObject(response, "jsonrpc", "2.0");
  cJSON_AddItemToObject(response, "id", id ? cJSON_Duplicate(id, false) : cJSON_CreateNull());
  if (result) {
    cJSON_AddItemToObject(response, "result", result);
  } else {
    auto *details = cJSON_AddObjectToObject(response, "error");
    cJSON_AddNumberToObject(details, "code", error);
    cJSON_AddStringToObject(details, "message", message);
  }
  char      *encoded = cJSON_PrintUnformatted(response);
  const bool sent    = encoded && writeUsb(encoded, std::strlen(encoded)) && writeUsb("\n", 1);
  cJSON_free(encoded);
  cJSON_Delete(response);
  return sent;
}

bool reply(uint32_t id, const char *type, const char *payload) {
  if (rpcActive) {
    if (std::strcmp(type, "DATA") == 0) {
      if (!rpcChunks) {
        rpcChunks = cJSON_CreateArray();
      }
      return rpcChunks && cJSON_AddItemToArray(rpcChunks, cJSON_CreateString(payload));
    }
    const bool success = std::strcmp(type, "OK") == 0;
    cJSON     *result  = success ? cJSON_Parse(payload) : nullptr;
    if (result && rpcChunks) {
      cJSON_AddItemToObject(result, "chunks", rpcChunks);
      rpcChunks = nullptr;
    }
    if (!rpcId) {
      cJSON_Delete(result);
      return false; // Reboot and bootloader require a request with an ID.
    }
    return sendRpc(rpcId, result, -32000, success ? "Invalid method response" : payload);
  }
  char line[512];
  // Begin on a new line if a previous reply was interrupted by a disconnect.
  const int length = std::snprintf(line, sizeof(line), "\n@PTS200 %lu %s %s\n", static_cast<unsigned long>(id), type, payload);
  if (length <= 0 || size_t(length) >= sizeof(line)) {
    return false;
  }

  return writeUsb(line, length);
}

void sendStatus(uint32_t id) {
  const uint16_t tipMv     = getTipRawTemp(0);
  const bool     connected = tipConnected(tipMv);
  char           tipC[16]  = "null";
  if (connected) {
    std::snprintf(tipC, sizeof(tipC), "%d", std::max(0, int(TipThermoModel::getTipInC())));
  }
  const auto     supply   = selectSupply(getSettingValue(SettingsOptions::USBPDMode), getSettingValue(SettingsOptions::QCIdealVoltage));
  const uint16_t activeMv = activeSupplyMillivolts();
  char           payload[352];
  std::snprintf(payload, sizeof(payload),
                "{\"tip_connected\":%s,\"tip_c\":%s,\"tip_adc_mv\":%u,\"handle_c_x10\":%d,"
                "\"vbus_mv\":%lu,\"supply_mv\":%u,\"requested_supply_mv\":%u,\"qc_selected\":%s,"
                "\"power_limit_w\":%u,\"display_ready\":%s,\"heater_allowed\":%s,\"reset_reason\":%u}",
                jsonBool(connected), tipC, unsigned(tipMv), int(getHandleTemperature(0)), static_cast<unsigned long>(measuredInputMillivolts()), unsigned(activeMv), unsigned(supply.targetMv),
                jsonBool(supply.qc), unsigned(getSettingValue(SettingsOptions::PowerLimit)), jsonBool(OLEDBSP::ready()), jsonBool(activeMv != 0), unsigned(esp_reset_reason()));
  reply(id, "OK", payload);
}

void sendScreen(uint32_t id) {
  OLEDBSP::ScreenSnapshot snapshot;
  if (!OLEDBSP::readScreen(snapshot)) {
    reply(id, "ERR", "screen_unavailable");
    return;
  }

  constexpr size_t chunkSize = 48;
  constexpr char   hex[]     = "0123456789abcdef";
  for (size_t offset = 0; offset < snapshot.pixels.size(); offset += chunkSize) {
    char         payload[16 + 2 * chunkSize];
    const int    headerLength = std::snprintf(payload, sizeof(payload), "%u ", unsigned(offset));
    const size_t count        = std::min(chunkSize, snapshot.pixels.size() - offset);
    for (size_t i = 0; i < count; ++i) {
      const uint8_t byte                = snapshot.pixels[offset + i];
      payload[headerLength + 2 * i]     = hex[byte >> 4];
      payload[headerLength + 2 * i + 1] = hex[byte & 0x0F];
    }
    payload[headerLength + 2 * count] = '\0';
    if (!reply(id, "DATA", payload)) {
      return;
    }
  }

  char payload[132];
  std::snprintf(payload, sizeof(payload), "{\"width\":%d,\"height\":%d,\"format\":\"mono-page-lsb\",\"enabled\":%s,\"flipped\":%s,\"inverted\":%s}", uiWidth, uiHeight, jsonBool(snapshot.enabled),
                jsonBool(snapshot.flipped), jsonBool(snapshot.inverted));
  reply(id, "OK", payload);
}

void sendMotion(uint32_t id) {
  int16_t x, y, z;
  if (!LIS2DH12::detect() || !LIS2DH12::getAxisReadings(x, y, z)) {
    reply(id, "ERR", "accelerometer_unavailable");
    return;
  }
  char payload[135];
  std::snprintf(payload, sizeof(payload), "{\"sensor\":\"LIS2DH12\",\"x_raw\":%d,\"y_raw\":%d,\"z_raw\":%d,\"orientation_mode\":%u}", int(x), int(y), int(z),
                unsigned(getSettingValue(SettingsOptions::OrientationMode)));
  reply(id, "OK", payload);
}

// Match Espressif's ESP32-S2 TinyUSB-to-ROM CDC handoff. Leave the USB
// clock enabled and set the force-download flag in the shutdown handler.
void prepareRomDownload() {
  chip_usb_set_persist_flags(0);
  periph_module_reset(PERIPH_USB_MODULE);
  periph_module_enable(PERIPH_USB_MODULE);
  REG_WRITE(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
}

void handleRequest(const Usb::Request &request) {
  if (!request.id) {
    return;
  }
  switch (request.command) {
  case Command::Info: {
    char payload[76];
    std::snprintf(payload, sizeof(payload), "{\"device\":\"PTS200\",\"protocol\":%u,\"heater_enabled\":%s}", Usb::protocolVersion, jsonBool(true));
    reply(request.id, "OK", payload);
    break;
  }
  case Command::Status:
    sendStatus(request.id);
    break;
  case Command::Settings: {
    const auto pd = getSettingValue(SettingsOptions::USBPDMode);
    char       payload[135];
    std::snprintf(payload, sizeof(payload), "{\"pd_volts\":%u,\"power_limit_w\":%u,\"heat_logging\":%s}", unsigned(pdProfiles[pd < pdProfileCount ? pd : 0].millivolts / 1000),
                  unsigned(getSettingValue(SettingsOptions::PowerLimit)), jsonBool(heatLoggingEnabled()));
    reply(request.id, "OK", payload);
    break;
  }
  case Command::Set: {
    if (!usbHostSeen() || currentTempTargetDegC > 0) {
      reply(request.id, "ERR", "idle_usb_host_required");
      break;
    }
    const auto value = request.value;
    if (request.setting == "heat_logging" && value <= 1) {
      if (!setHeatLogging(value != 0)) {
        reply(request.id, "ERR", "settings_write_failed");
        break;
      }
    } else if (request.setting == "power_limit_w" && value <= MAX_POWER_LIMIT && value % POWER_LIMIT_STEPS == 0) {
      setSettingValue(SettingsOptions::PowerLimit, value);
      saveSettings();
    } else if (request.setting == "pd_volts") {
      uint8_t index = 0;
      while (index < pdProfileCount && pdProfiles[index].millivolts / 1000 != value) {
        ++index;
      }
      if (index == pdProfileCount) {
        reply(request.id, "ERR", "invalid_setting");
        break;
      }
      setSettingValue(SettingsOptions::USBPDMode, index);
      saveSettings();
    } else {
      reply(request.id, "ERR", "invalid_setting");
      break;
    }
    reply(request.id, "OK", "{}");
    break;
  }
  case Command::HeatTrace: {
    static HeatTrace trace{};
    if (readHeatTrace(trace) && trace.count <= std::size(trace.samples)) {
      for (uint32_t i = 0; i < trace.count; ++i) {
        const auto &sample = trace.samples[i];
        char        row[100];
        std::snprintf(row, sizeof(row), "%lu %d %d %d", static_cast<unsigned long>(sample.elapsedMs), int(sample.raw), int(sample.tipMv), int(sample.filteredC));
        if (!reply(request.id, "SAMPLE", row)) {
          break;
        }
      }
    }
    reply(request.id, "OK", "{}");
    break;
  }

  case Command::Motion:
    sendMotion(request.id);
    break;
  case Command::Screen:
    sendScreen(request.id);
    break;
  case Command::Press:
    if (!usbHostSeen() || measuredInputMillivolts() < 4500 || measuredInputMillivolts() > 6100) {
      reply(request.id, "ERR", "usb_host_required");
      break;
    }
    virtualButtons.store(request.buttons);
    vTaskDelay(pdMS_TO_TICKS(request.hold ? 550 : 150));
    virtualButtons.store(0);
    vTaskDelay(pdMS_TO_TICKS(150));
    reply(request.id, "OK", "{}");
    break;
  case Command::Reboot:
  case Command::Bootloader:
    if (currentTempTargetDegC > 0) {
      reply(request.id, "ERR", "leave_soldering_mode_first");
      break;
    }
    if (request.command == Command::Bootloader && esp_register_shutdown_handler(prepareRomDownload) != ESP_OK) {
      reply(request.id, "ERR", "cannot_prepare_rom_download");
      break;
    }
    if (reply(request.id, "OK", request.command == Command::Bootloader ? "{\"boot\":\"rom\"}" : "{\"boot\":\"application\"}")) {
      vTaskDelay(pdMS_TO_TICKS(100));
      tud_disconnect();
      stopUsbTask.store(true);
      for (unsigned attempt = 0; attempt < 30 && !usbTaskStopped.load(); ++attempt) {
        vTaskDelay(pdMS_TO_TICKS(10));
      }
      if (usbTaskStopped.load()) {
        tud_deinit(0);
        usb_del_phy(controlPhy);
      }
      // Let the host observe the detach before the ROM attaches as a new device.
      vTaskDelay(pdMS_TO_TICKS(350));
      chip_usb_set_persist_flags(0);
      esp_restart();
    } else if (request.command == Command::Bootloader) {
      esp_unregister_shutdown_handler(prepareRomDownload);
    }
    break;
  case Command::Invalid:
    reply(request.id, "ERR", "invalid_command");
    break;
  }
}

void usbDeviceTask(void *) {
  while (!stopUsbTask.load()) {
    tud_task_ext(20, false);
  }
  usbTaskStopped.store(true);
  vTaskDelete(nullptr);
}

void handleRpc(char *line) {
  cJSON       *request = cJSON_ParseWithOpts(line, nullptr, true);
  const cJSON *id      = cJSON_GetObjectItemCaseSensitive(request, "id");
  const cJSON *version = cJSON_GetObjectItemCaseSensitive(request, "jsonrpc");
  const cJSON *method  = cJSON_GetObjectItemCaseSensitive(request, "method");
  const cJSON *params  = cJSON_GetObjectItemCaseSensitive(request, "params");
  const bool   validId = cJSON_IsNumber(id) || cJSON_IsString(id) || cJSON_IsNull(id);
  const bool   valid   = cJSON_IsString(version) && std::strcmp(version->valuestring, "2.0") == 0 && cJSON_IsString(method) && (!id || validId);
  int          error   = request ? -32600 : -32700;
  const char  *message = request ? "Invalid Request" : "Parse error";
  cJSON       *result  = nullptr;
  if (valid) {
    const bool  read  = std::strcmp(method->valuestring, "settings.get") == 0;
    const bool  write = std::strcmp(method->valuestring, "settings.set") == 0;
    const auto *index = cJSON_GetObjectItemCaseSensitive(params, "index");
    const auto *value = cJSON_GetObjectItemCaseSensitive(params, "value");
    if (!read && !write) {
      const std::string_view name(method->valuestring);
      if (name == "heat-runs") {
        result                  = cJSON_CreateObject();
        auto            *runs   = cJSON_AddArrayToObject(result, "runs");
        const auto       latest = latestHeatRun();
        static HeatTrace summary{};
        for (uint32_t age = 0; age < heatRunSlots && age < latest; ++age) {
          if (readHeatTrace(summary, latest - age)) {
            auto *entry = cJSON_CreateObject();
            cJSON_AddNumberToObject(entry, "run", summary.run);
            cJSON_AddNumberToObject(entry, "boot_reset_reason", summary.resetReason);
            cJSON_AddBoolToObject(entry, "completed", summary.completed);
            cJSON_AddNumberToObject(entry, "samples", summary.count);
            cJSON_AddItemToArray(runs, entry);
          }
        }
      } else if (name == "heat-trace") {
        const auto *run    = cJSON_GetObjectItemCaseSensitive(params, "run");
        const auto *offset = cJSON_GetObjectItemCaseSensitive(params, "offset");
        if (run && (!cJSON_IsNumber(run) || run->valuedouble != run->valueint || run->valueint <= 0)) {
          error   = -32602;
          message = "Invalid run ID";
        } else if (offset && (!cJSON_IsNumber(offset) || offset->valuedouble != offset->valueint || offset->valueint < 0 || offset->valueint > 640)) {
          error   = -32602;
          message = "Invalid trace offset";
        } else {
          static HeatTrace trace{};
          const uint32_t   first = offset ? offset->valueint : 0;
          if (first == 0) {
            trace.count = 0;
            if (!readHeatTrace(trace, run ? run->valueint : 0) || trace.count > std::size(trace.samples)) {
              trace.count = 0;
            }
          }
          result              = cJSON_CreateObject();
          auto          *rows = cJSON_AddArrayToObject(result, "samples");
          const uint32_t end  = std::min(first + 32, trace.count);
          for (uint32_t i = first; i < end; ++i) {
            const auto &sample = trace.samples[i];
            auto       *row    = cJSON_CreateObject();
            cJSON_AddNumberToObject(row, "elapsed_ms", sample.elapsedMs);
            cJSON_AddNumberToObject(row, "tip_adc_raw", sample.raw);
            cJSON_AddNumberToObject(row, "tip_adc_mv", sample.tipMv);
            cJSON_AddNumberToObject(row, "filtered_tip_c", sample.filteredC);
            cJSON_AddNumberToObject(row, "heater_w", sample.heaterWattsX10 / 10.0);
            cJSON_AddNumberToObject(row, "next_limit_w", sample.nextLimitX10 / 10.0);
            cJSON_AddItemToArray(rows, row);
          }
          cJSON_AddNumberToObject(result, "total", trace.count);
          cJSON_AddNumberToObject(result, "next", end);
        }
      } else {
        constexpr std::string_view simple[]{"info", "status", "motion", "screen", "settings", "reboot", "bootloader"};
        constexpr std::string_view settings[]{"pd_volts", "power_limit_w", "heat_logging"};
        const auto                *nameParam = cJSON_GetObjectItemCaseSensitive(params, "name");
        const auto                *button    = cJSON_GetObjectItemCaseSensitive(params, "button");
        const auto                *hold      = cJSON_GetObjectItemCaseSensitive(params, "hold");
        char                       command[96]{};
        if (std::find(std::begin(simple), std::end(simple), name) != std::end(simple)) {
          std::snprintf(command, sizeof(command), "@PTS200 1 %s", method->valuestring);
        } else if (name == "set" && cJSON_IsString(nameParam) && cJSON_IsNumber(value) && value->valuedouble == value->valueint && value->valueint >= 0 && value->valueint <= 65535 &&
                   std::find(std::begin(settings), std::end(settings), std::string_view(nameParam->valuestring)) != std::end(settings)) {
          std::snprintf(command, sizeof(command), "@PTS200 1 set %s %d", nameParam->valuestring, value->valueint);
        } else if (name == "press" && cJSON_IsString(button) && (!hold || cJSON_IsBool(hold))) {
          std::snprintf(command, sizeof(command), "@PTS200 1 press %.8s%s", button->valuestring, cJSON_IsTrue(hold) ? " hold" : "");
        }
        const auto decoded = Usb::parseRequest(command);
        if (decoded.command != Usb::Command::Invalid) {
          rpcActive = true;
          rpcId     = id;
          handleRequest(decoded);
          rpcActive = false;
          rpcId     = nullptr;
          cJSON_Delete(rpcChunks);
          rpcChunks = nullptr;
          cJSON_Delete(request);
          return;
        }
        const bool known = name == "set" || name == "press";
        error            = known ? -32602 : -32601;
        message          = known ? "Invalid params" : "Method not found";
      }
    } else if (!cJSON_IsNumber(index) || index->valuedouble != index->valueint || index->valueint < 0 || index->valueint >= SettingsOptions::SettingsOptionsLength) {
      error   = -32602;
      message = "Invalid settings index";
    } else {
      const auto option              = static_cast<SettingsOptions>(index->valueint);
      const auto bounds              = settingsConstants[index->valueint];
      const bool absoluteTemperature = option == SettingsOptions::SolderingTemp || option == SettingsOptions::SleepTemp;
      const bool fahrenheit          = getSettingValue(SettingsOptions::TemperatureInF);
      const auto minimum             = absoluteTemperature && fahrenheit ? MIN_TEMP_F : bounds.min;
      const auto maximum             = absoluteTemperature && !fahrenheit ? MAX_TEMP_C : bounds.max;
      if (write && (!usbHostSeen() || currentTempTargetDegC > 0)) {
        error   = -32000;
        message = "Idle USB host required";
      } else if (write && (!cJSON_IsNumber(value) || value->valuedouble != value->valueint || value->valueint < minimum || value->valueint > maximum)) {
        error   = -32602;
        message = "Invalid settings value";
      } else {
        if (write) {
          setSettingValue(option, value->valueint);
          saveSettings();
        }
        result = cJSON_CreateObject();
        cJSON_AddNumberToObject(result, "index", index->valueint);
        cJSON_AddNumberToObject(result, "value", getSettingValue(option));
        cJSON_AddNumberToObject(result, "min", minimum);
        cJSON_AddNumberToObject(result, "max", maximum);
      }
    }
  }
  if (!valid || id) {
    sendRpc(valid && validId ? id : nullptr, result, error, message);
  } else {
    cJSON_Delete(result);
  }
  cJSON_Delete(request);
}

void usbControlTask(void *) {
  char     line[256];
  size_t   used     = 0;
  bool     overflow = false;
  uint32_t epoch    = 0;
  for (;;) {
    const uint32_t currentEpoch = connectionEpoch.load();
    if (epoch != currentEpoch) {
      used     = 0;
      overflow = false;
      epoch    = currentEpoch;
    }
    char           input[64];
    const uint32_t read = tud_cdc_read(input, sizeof(input));
    for (uint32_t i = 0; i < read; ++i) {
      if (input[i] == '\n') {
        if (!overflow) {
          if (used && line[0] == '{') {
            line[used] = '\0';
            handleRpc(line);
          } else {
            handleRequest(Usb::parseRequest(std::string_view(line, used)));
          }
        }
        used     = 0;
        overflow = false;
      } else if (used < sizeof(line) - 1) {
        line[used++] = input[i];
      } else {
        overflow = true;
      }
    }
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}
} // namespace

extern "C" void tud_event_hook_cb(uint8_t, uint32_t eventId, bool) {
  if (eventId == DCD_EVENT_SETUP_RECEIVED) {
    hostSeen.store(true);
  }
}

bool PTS200::usbHostSeen() { return hostSeen.load(); }
void PTS200::selectUsbUpdateMode() { updating = true; }

extern "C" void tud_cdc_line_state_cb(uint8_t, bool dtr, bool) {
  if (!dtr) {
    tud_cdc_read_flush();
    tud_cdc_write_clear();
    connectionEpoch.fetch_add(1);
  }
}

uint8_t PTS200::remoteButtons() { return virtualButtons.load(); }

bool PTS200::startUsbControl() {
  usb_phy_config_t phyConfig{};
  phyConfig.controller = USB_PHY_CTRL_OTG;
  phyConfig.target     = USB_PHY_TARGET_INT;
  phyConfig.otg_mode   = USB_OTG_MODE_DEVICE;
  phyConfig.otg_speed  = USB_PHY_SPEED_FULL;
  if (usb_new_phy(&phyConfig, &controlPhy) != ESP_OK) {
    return false;
  }
  tusb_rhport_init_t usbConfig{};
  usbConfig.role  = TUSB_ROLE_DEVICE;
  usbConfig.speed = TUSB_SPEED_FULL;
  if (!tusb_init(0, &usbConfig)) {
    usb_del_phy(controlPhy);
    return false;
  }
  ESP_ERROR_CHECK(xTaskCreate(usbDeviceTask, "USB device", 4096, nullptr, 5, nullptr) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
  return xTaskCreate(usbControlTask, "USB control", 8192, nullptr, 3, nullptr) == pdPASS;
}
