#include "BSP.h"
#include "HeatTrace.hpp"
#include "Pins.h"
#include "Settings.h"
#include "Setup.h"
#include "Supply.hpp"
#include "Translation.h"
#include "UsbControl.hpp"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_tinyuf2.h"
#include "main.hpp"

AccelType  DetectedAccelerometerVersion = AccelType::Scanning;
bool       settingsWereReset            = false;
osThreadId GUITaskHandle;
osThreadId PIDTaskHandle;
osThreadId MOVTaskHandle;

namespace {
void startUsbUpdate() {
  PTS200::selectUsbUpdateMode();
  auto config            = tinyuf2_ota_config_t{};
  config.subtype         = ESP_PARTITION_SUBTYPE_ANY;
  config.if_restart      = true;
  const esp_err_t result = esp_tinyuf2_install(&config, nullptr);
  if (result != ESP_OK) {
    ESP_LOGE("PTS200 update", "USB update unavailable: %s", esp_err_to_name(result));
    return;
  }
  prepareTranslations();
  OLED::initialize();
  const uint8_t usbLabel[] = {0x3F, 0x40, 0x40, 0x40, 0x3F, 0, 0x26, 0x49, 0x49, 0x49, 0x32, 0, 0x7F, 0x49, 0x49, 0x49, 0x36};
  OLED::drawArea((OLED_WIDTH - sizeof(usbLabel)) / 2, OLED_HEIGHT / 2 - 8, sizeof(usbLabel), 8, usbLabel);
  OLED::refresh();
}

template <void (*Entry)(const void *)> void runThread(void *arg) { Entry(arg); }
} // namespace

extern "C" void app_main() {
  // ESP-IDF has already started its own FreeRTOS scheduler.
  PTS200::initBoard();
  ESP_LOGI("PTS200 boot", "Loading settings");
  settingsWereReset = loadSettings();
  PTS200::loadHeatLogging();
  const auto savedPowerLimit = getSettingValue(SettingsOptions::PowerLimit);
  if (savedPowerLimit >= 88 && savedPowerLimit <= 92) {
    // Migrate saved fine steps without raising the requested heater power.
    setSettingValue(SettingsOptions::PowerLimit, savedPowerLimit - savedPowerLimit % POWER_LIMIT_STEPS);
    saveSettings();
  }
  if (gpio_get_level(PTS200::plusPin) == 0 && gpio_get_level(PTS200::minusPin) == 0) {
    startUsbUpdate();
    return; // Stay cold in update mode, including if USB initialization fails.
  }
  PTS200::initSupplyChanges();
  ESP_LOGI("PTS200 boot", "Starting IronOS tasks");
  ESP_ERROR_CHECK(xTaskCreate(runThread<startPIDTask>, "PID", 4096, nullptr, 9, &PIDTaskHandle) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
  PTS200::startSampling();
  ESP_ERROR_CHECK(xTaskCreate(runThread<startMOVTask>, "Motion", 4096, nullptr, 5, &MOVTaskHandle) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
  ESP_ERROR_CHECK(xTaskCreate(runThread<startGUITask>, "GUI", 6144, nullptr, 4, &GUITaskHandle) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
  // TinyUF2 reboots while the cable can still be connected to the computer.
  // Leave the CH224K at 5 V and the QC data lines undriven after a software reset.
  const bool usbStarted = PTS200::startUsbControl();
  vTaskDelay(pdMS_TO_TICKS(1000));
  PTS200::finishSupplyStartup(!usbStarted || PTS200::usbHostSeen(), esp_reset_reason() == ESP_RST_POWERON);
}
