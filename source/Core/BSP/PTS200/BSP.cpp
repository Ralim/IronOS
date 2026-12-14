#include "BSP.h"
#include "HeatTrace.hpp"
#include "I2C_Wrapper.hpp"
#include "LIS2DH12_defines.hpp"
#include "OLED_BSP.hpp"
#include "Pins.h"
#include "Settings.h"
#include "Supply.hpp"
#include "TipThermoModel.h"
#include "UsbControl.hpp"
#include "driver/ledc.h"
#include "driver/rmt_tx.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "main.hpp"
#include "soc/soc_caps.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <utility>

using namespace PTS200;

static_assert(configTICK_RATE_HZ == 1000);

const uint16_t powerPWM = maxDuty;
uint16_t       totalPWM = fullFrameDuty;

namespace {
constexpr char tag[]        = "PTS200";
constexpr auto tipChannel   = ADC_CHANNEL_0;
constexpr auto inputChannel = ADC_CHANNEL_5;
// The ESP32-S2 RTC ADC used by the oneshot driver only supports 13 bits.
constexpr auto adcBitWidth = ADC_BITWIDTH_13;
static_assert(adcBitWidth >= SOC_ADC_RTC_MIN_BITWIDTH && adcBitWidth <= SOC_ADC_RTC_MAX_BITWIDTH);
constexpr int             adcRawMax     = (1 << adcBitWidth) - 1;
constexpr uint16_t        invalidTip    = noTipMv;
constexpr auto            buzzerMode    = LEDC_LOW_SPEED_MODE;
constexpr auto            buzzerChannel = LEDC_CHANNEL_0;
adc_oneshot_unit_handle_t adc;
adc_cali_handle_t         calibration;
int                       adcFloorMv = -1;
std::atomic<int>          songguoUnits{-1};
std::atomic<int16_t>      handleTemp{fallbackHandleTempX10};
std::atomic<uint32_t>     readings{invalidTip}; // Tip millivolts below VBUS millivolts
std::atomic<uint32_t>     voltageReadout{0};    // Rounded tenths below the divisor used to calculate them

uint32_t scaleInputMillivolts(uint32_t millivolts, uint16_t divisor) { return divisor ? millivolts * VOLTAGE_DIV / divisor : 0; }

rmt_channel_handle_t heater;
rmt_encoder_handle_t heaterEncoder;
rmt_symbol_word_t    heaterWaveform[pulseSlices];
portMUX_TYPE         frameLock = portMUX_INITIALIZER_UNLOCKED;
HeaterFrame          frame;

void initHeater() {
  rmt_tx_channel_config_t tx{};
  tx.gpio_num          = heaterPin;
  tx.clk_src           = RMT_CLK_SRC_APB;
  tx.resolution_hz     = rmtResolutionHz;
  tx.mem_block_symbols = 128;
  tx.trans_queue_depth = 1;
  ESP_ERROR_CHECK(rmt_new_tx_channel(&tx, &heater));
  rmt_copy_encoder_config_t copy{};
  ESP_ERROR_CHECK(rmt_new_copy_encoder(&copy, &heaterEncoder));
  ESP_ERROR_CHECK(rmt_enable(heater));
}

void initAdc() {
  adc_oneshot_unit_init_cfg_t unit{};
  unit.unit_id = ADC_UNIT_1;
  ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit, &adc));
  for (const auto &pinAndChannel : {
           std::pair{  tipAdcPin,   tipChannel},
           std::pair{inputAdcPin, inputChannel}
  }) {
    adc_unit_t    unitId;
    adc_channel_t channel;
    ESP_ERROR_CHECK(adc_oneshot_io_to_channel(pinAndChannel.first, &unitId, &channel));
    ESP_ERROR_CHECK(unitId == unit.unit_id && channel == pinAndChannel.second ? ESP_OK : ESP_ERR_INVALID_STATE);
    adc_oneshot_chan_cfg_t config{};
    config.atten    = ADC_ATTEN_DB_12;
    config.bitwidth = adcBitWidth;
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc, channel, &config));
  }
  adc_cali_line_fitting_config_t fit{};
  fit.unit_id            = unit.unit_id;
  fit.atten              = ADC_ATTEN_DB_12;
  fit.bitwidth           = adcBitWidth;
  const esp_err_t result = adc_cali_create_scheme_line_fitting(&fit, &calibration);
  if (result != ESP_OK) {
    ESP_LOGE(tag, "Factory ADC calibration unavailable: %s", esp_err_to_name(result));
  }
  if (result == ESP_OK) {
    ESP_ERROR_CHECK(adc_cali_raw_to_voltage(calibration, 0, &adcFloorMv));
  }
  ESP_ERROR_CHECK(gpio_pullup_en(tipAdcPin));
}

struct AdcReading {
  int raw        = -1;
  int millivolts = -1;
  int units      = -1;

  bool valid(bool allowFloor = false) const { return (raw > 0 || (allowFloor && raw == 0)) && raw < adcRawMax && millivolts >= 0; }
};

AdcReading readAdc(adc_channel_t channel) {
  if (!calibration) {
    return {};
  }
  std::array<int, 8> values;
  for (auto &value : values) {
    if (adc_oneshot_read(adc, channel, &value) != ESP_OK) {
      return {};
    }
  }
  std::sort(values.begin(), values.end());
  int rawSum   = 0;
  int mvSum    = 0;
  int unitsSum = 0;
  for (size_t i = 2; i < 6; ++i) {
    int mv = -1;
    if (adc_cali_raw_to_voltage(calibration, values[i], &mv) != ESP_OK || mv < 0 || mv >= ADC_MAX_READING) {
      return {};
    }
    rawSum += values[i];
    mvSum += mv;
    unitsSum += songguoTipUnits(mv);
  }
  return {rawSum / 4, mvSum / 4, unitsSum / 4};
}

void sampleHandleTemperature() {
  if (DetectedAccelerometerVersion != AccelType::LIS) {
    return;
  }
  uint8_t raw[2];
  if (FRToSI2C::Mem_Read(LIS2DH_I2C_ADDRESS, 0x8C, raw, sizeof(raw))) {
    handleTemp.store(lisTemperatureX10(raw[1]));
  }
}

uint64_t heaterTicks = 0; // Protected by frameLock.

void sampleInputs(void *) {
  unsigned         samples        = 0;
  uint16_t         readoutDivisor = 0;
  VoltageReadout   readout;
  int              filteredTipX100 = -1;
  static HeatTrace trace{};
  uint16_t         savedLimitX10       = 0;
  int64_t          nextTraceSample     = 0;
  int64_t          previousTraceSample = 0;
  uint64_t         previousTraceTicks  = 0;
  int64_t          traceStart          = 0;
  int64_t          lastTraceSave       = 0;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(frameUs / 1000 - settlingMs));
    const bool idle = rmt_tx_wait_all_done(heater, 0) == ESP_OK;
    vTaskDelay(pdMS_TO_TICKS(settlingMs) + 1);
    const AdcReading tip      = idle ? readAdc(tipChannel) : AdcReading{};
    const AdcReading input    = idle ? readAdc(inputChannel) : AdcReading{};
    const bool       tipValid = tip.valid(true);
    if (tipValid && tipConnected(tip.millivolts)) {
      const auto offsetMv   = (int(getSettingValue(SettingsOptions::CalibrationOffset)) - CALIBRATION_OFFSET) / 10;
      const int  sampleX100 = 100 * tip.units - 44 * offsetMv;
      filteredTipX100       = filteredTipX100 < 0 ? sampleX100 : (95 * filteredTipX100 + 5 * sampleX100 + 50) / 100;
    } else {
      filteredTipX100 = -1;
    }
    songguoUnits.store(filteredTipX100 < 0 ? -1 : filteredTipX100 / 100);
    const bool     inputValid = input.valid();
    const uint16_t tipMv      = tipValid ? tip.millivolts : invalidTip;
    const uint16_t inputAdcMv = inputValid ? input.millivolts : 0;
    const uint32_t inputMv    = inputMillivolts(inputAdcMv);
    readings.store((std::min(inputMv, uint32_t{65535}) << 16) | tipMv);
    const bool    displayOK      = OLEDBSP::ready();
    const int64_t now            = esp_timer_get_time();
    const auto    requestedWatts = getSettingValue(SettingsOptions::PowerLimit);
    const auto    supplyMv       = activeSupplyMillivolts();
    taskENTER_CRITICAL(&frameLock);
    const auto previousFault = frame.fault();
    frame.sample(tipValid && inputValid && handleTemp.load() < maxHandleTempX10, tipMv, inputMv, supplyMv, displayOK, now, requestedWatts, tip.raw > 0 && tip.millivolts >= adcFloorMv + 5);
    const auto currentFault     = frame.fault();
    const auto filteredC        = filteredTipX100 < 0 ? -1 : songguoTipC(filteredTipX100 / 100);
    const auto accumulatedTicks = heaterTicks;
    const auto nextLimitX10     = frame.nextLimitX10();
    taskEXIT_CRITICAL(&frameLock);
    const bool     logging = heatLoggingEnabled();
    const uint16_t divisor = getSettingValue(SettingsOptions::VoltageDiv);
    if (divisor != readoutDivisor) {
      readout        = {};
      readoutDivisor = divisor;
    }
    const uint16_t reportedX10 = readout.update(scaleInputMillivolts(inputMv, divisor));
    voltageReadout.store((uint32_t(divisor) << 16) | reportedX10);
    const bool tracing = logging && currentTempTargetDegC > 0 && supplyMv != 0;
    if (tracing) {
      const bool firstTraceSample = !traceStart;
      if (firstTraceSample) {
        trace.run         = latestHeatRun() + 1;
        trace.resetReason = esp_reset_reason();
        trace.completed   = 0;
        trace.count       = 0;
        savedLimitX10     = 0;
        nextTraceSample = previousTraceSample = now;
        previousTraceTicks                    = accumulatedTicks;
        traceStart = lastTraceSave = now;
      }
      const bool newFault     = previousFault == HeatFault::None && currentFault != HeatFault::None;
      const bool raisingLimit = nextLimitX10 > savedLimitX10;
      if (now >= nextTraceSample || newFault || raisingLimit) {
        nextTraceSample           = now + 500000;
        constexpr size_t capacity = std::size(trace.samples);
        if (trace.count == capacity) {
          std::memmove(trace.samples, trace.samples + 1, (capacity - 1) * sizeof(HeatSample));
          --trace.count;
        }
        const uint64_t onTicks       = accumulatedTicks >= previousTraceTicks ? accumulatedTicks - previousTraceTicks : 0;
        const auto     wattsX10      = estimatedHeaterWattsX10(inputMv, onTicks, now - previousTraceSample);
        trace.samples[trace.count++] = {uint32_t((now - traceStart) / 1000), int16_t(tip.raw), int16_t(tip.millivolts), int16_t(filteredC), wattsX10, nextLimitX10};
        previousTraceSample          = now;
        previousTraceTicks           = accumulatedTicks;
      }
      if (firstTraceSample || now - lastTraceSave >= 5000000 || newFault || raisingLimit) {
        const bool saved = saveHeatTrace(trace);
        taskENTER_CRITICAL(&frameLock);
        if (!saved && raisingLimit) {
          frame.inhibit();
        } else {
          frame.refreshStart(esp_timer_get_time());
        }
        taskEXIT_CRITICAL(&frameLock);
        if (saved) {
          savedLimitX10 = nextLimitX10;
          lastTraceSave = now;
        }
      }
    } else if (traceStart) {
      if (logging) {
        trace.completed = currentTempTargetDegC == 0;
        saveHeatTrace(trace);
      }
      traceStart = 0;
    }
    if (pidTaskNotification) {
      xTaskNotifyGive(pidTaskNotification);
    }
    if (++samples == 5) {
      samples = 0;
      sampleHandleTemperature();
    }
  }
}

void initBuzzer() {
  ledc_timer_config_t timer{};
  timer.speed_mode      = buzzerMode;
  timer.duty_resolution = LEDC_TIMER_8_BIT;
  timer.timer_num       = LEDC_TIMER_0;
  timer.freq_hz         = 4000;
  timer.clk_cfg         = LEDC_AUTO_CLK;
  ESP_ERROR_CHECK(ledc_timer_config(&timer));
  ledc_channel_config_t channel{};
  channel.gpio_num   = buzzerPin;
  channel.speed_mode = buzzerMode;
  channel.channel    = buzzerChannel;
  channel.timer_sel  = timer.timer_num;
  ESP_ERROR_CHECK(ledc_channel_config(&channel));
}
} // namespace

void PTS200::initBoard() {
  // GPIO5 is active high at the MCU. Assert off before attaching any peripheral.
  ESP_ERROR_CHECK(gpio_set_level(heaterPin, 0));
  gpio_config_t outputs{};
  outputs.pin_bit_mask = (1ULL << heaterPin);
  outputs.mode         = GPIO_MODE_OUTPUT;
  outputs.pull_down_en = GPIO_PULLDOWN_ENABLE;
  ESP_ERROR_CHECK(gpio_config(&outputs));

  initSupply();
  gpio_config_t buttons{};
  buttons.pin_bit_mask = (1ULL << plusPin) | (1ULL << minusPin) | (1ULL << centerPin);
  buttons.mode         = GPIO_MODE_INPUT;
  buttons.pull_up_en   = GPIO_PULLUP_ENABLE;
  ESP_ERROR_CHECK(gpio_config(&buttons));

  initAdc();
  initI2C();
  initBuzzer();
}

void PTS200::startSampling() {
  initHeater();
  ESP_ERROR_CHECK(xTaskCreate(sampleInputs, "ADC", 4096, nullptr, 8, nullptr) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}

// Read by power.cpp on the same PID task, immediately after setTipPWM.
static uint16_t appliedWattsX10;
uint16_t        getPTS200AppliedWattsX10() { return appliedWattsX10; }

void setTipPWM(uint8_t duty, bool) {
  appliedWattsX10    = 0;
  const bool    heat = currentTempTargetDegC > 0 && !usbHostSeen();
  const int64_t now  = esp_timer_get_time();
  taskENTER_CRITICAL(&frameLock);
  if (!heat) {
    heaterTicks = 0;
  }
  const uint32_t ticks = frame.takePulse(duty, heat, now);
  taskEXIT_CRITICAL(&frameLock);
  if (ticks) {
    const auto supplyMv = activeSupplyMillivolts();
    if (!supplyMv) {
      return;
    }
    for (unsigned i = 0; i < pulseSlices; i++) {
      const uint16_t on     = sliceOnTicks(ticks, i);
      auto          &symbol = heaterWaveform[i];
      symbol.level0         = on != 0;
      symbol.duration0      = on ? on : 1;
      symbol.level1         = 0;
      symbol.duration1      = sliceTicks - symbol.duration0;
    }
    rmt_transmit_config_t tx{};
    tx.flags.eot_level         = 0;
    tx.flags.queue_nonblocking = true;
    const esp_err_t result     = rmt_transmit(heater, heaterEncoder, heaterWaveform, sizeof(heaterWaveform), &tx);
    if (result != ESP_OK) {
      ESP_LOGE(tag, "Heater pulse rejected: %s", esp_err_to_name(result));
    } else {
      taskENTER_CRITICAL(&frameLock);
      heaterTicks += ticks;
      appliedWattsX10 = estimatedHeaterWattsX10(measuredInputMillivolts(), ticks, frameUs);
      taskEXIT_CRITICAL(&frameLock);
    }
  }
}

uint16_t getPTS200PowerFrameDuty() { return fullFrameDuty; }

uint16_t          getTipRawTemp(uint8_t) { return static_cast<uint16_t>(readings.load()); }
int16_t           getHandleTemperature(uint8_t) { return handleTemp.load(); }
TemperatureType_t TipThermoModel::convertuVToDegC(uint32_t microvolts) { return tipDeltaC(microvolts); }
#ifdef BSP_TIP_TEMPERATURE
TemperatureType_t TipThermoModel::getTipInC(bool) {
  const int units = songguoUnits.load();
  return units >= 0 ? songguoTipC(units) : getHandleTemperature(0) / 10;
}
#endif
uint32_t PTS200::measuredInputMillivolts() { return readings.load() >> 16; }
uint16_t getInputVoltageX10(uint16_t divisor, uint8_t sample) {
  const uint32_t readout = voltageReadout.load();
  if (!sample && (readout >> 16) == divisor) {
    return uint16_t(readout);
  }
  return roundedVoltageX10(scaleInputMillivolts(measuredInputMillivolts(), divisor));
}

namespace {
uint8_t buttonMask() {
  if (gpio_get_level(centerPin) == 0) {
    return 3;
  }
  const uint8_t physical = (gpio_get_level(plusPin) == 0 ? 1 : 0) | (gpio_get_level(minusPin) == 0 ? 2 : 0);
  return physical ? physical : remoteButtons();
}
} // namespace

uint8_t  getButtonA() { return buttonMask() & 1; }
uint8_t  getButtonB() { return (buttonMask() >> 1) & 1; }
uint8_t  preStartChecks() { return 1; }
uint8_t  preStartChecksDone() { return 1; }
uint8_t  getTipResistanceX10() { return TIP_RESISTANCE; }
uint16_t getTipThermalMass() { return TIP_THERMAL_MASS; }
uint16_t getTipInertia() { return TIP_THERMAL_INERTIA; }
bool     isTipDisconnected() { return !tipConnected(getTipRawTemp(0)); }
bool     isTipShorted() { return false; }
void     setStatusLED(enum StatusLED) {}
void     resetWatchdog() {} // ESP-IDF manages its own interrupt and idle-task watchdogs.
void     reboot() { esp_restart(); }

void setBuzzer(bool on) {
  // Only the GUI task changes the buzzer. A fixed duty cycle needs no fade service.
  if (ledc_set_duty(buzzerMode, buzzerChannel, on ? 128 : 0) == ESP_OK) {
    ledc_update_duty(buzzerMode, buzzerChannel);
  }
}

uint64_t getDeviceID() {
  uint8_t mac[6]{};
  esp_efuse_mac_get_default(mac);
  uint64_t id = 0;
  for (uint8_t octet : mac) {
    id = (id << 8) | octet;
  }
  return id;
}

void showBootLogo() {}
