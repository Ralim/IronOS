#include "Supply.hpp"
#include "BSP.h"
#include "HeaterFrame.hpp"
#include "Pins.h"
#include "QC3.h"
#include "Settings.h"
#include "UsbControl.hpp"
#include "cmsis_os.h"
#include "esp_log.h"
#include <atomic>
#include <initializer_list>

namespace {
using namespace PTS200;
static_assert(USB_PD_MODE_MAX + 1 == pdProfileCount);
static_assert(QC_VOLTAGE_MAX == qcStorageOffset + qcMaxX10);
constexpr char        tag[] = "PTS200 power";
std::atomic<uint16_t> acceptedMillivolts{0};
std::atomic<bool>     usingQC{false};

enum class DataLevel { Low, Divider, High };

void setDataLine(gpio_num_t pin, DataLevel level) {
  // The reference PTS200 circuit uses the external divider for 0.6 V.
  if (level == DataLevel::Divider) {
    gpio_set_direction(pin, GPIO_MODE_INPUT);
  } else {
    gpio_set_level(pin, level == DataLevel::High);
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
  }
}

void requestPD(const PDProfile *profile) {
  gpio_set_level(pdCfg0, 1); // Select 5 V while establishing CFG2/CFG3.
  gpio_set_level(pdCfg1, profile && profile->cfg2);
  gpio_set_level(pdCfg2, profile && profile->cfg3);
  if (profile) {
    gpio_set_level(pdCfg0, 0);
  }
}

bool waitForVoltage(uint16_t targetMv, unsigned attempts = 10) {
  for (unsigned i = 0; i < attempts && !usbHostSeen(); ++i) {
    vTaskDelay(pdMS_TO_TICKS(120));
    if (voltageMatches(measuredInputMillivolts(), targetMv)) {
      return true;
    }
  }
  return false;
}

void selectQC3Mode() {
  setDataLine(qcMinusPin, DataLevel::High);
  setDataLine(qcPlusPin, DataLevel::Divider);
  vTaskDelay(pdMS_TO_TICKS(65));
}

uint16_t incrementQC3() {
  setDataLine(qcPlusPin, DataLevel::High);
  vTaskDelay(pdMS_TO_TICKS(2));
  setDataLine(qcPlusPin, DataLevel::Divider);
  vTaskDelay(pdMS_TO_TICKS(122));
  return measuredInputMillivolts();
}

bool startQuickCharge(uint16_t targetMv) {
  setDataLine(qcPlusPin, DataLevel::Divider);
  setDataLine(qcMinusPin, DataLevel::Divider);
  vTaskDelay(pdMS_TO_TICKS(1600));
  setDataLine(qcMinusPin, DataLevel::Low);
  vTaskDelay(pdMS_TO_TICKS(4));
  setDataLine(qcMinusPin, DataLevel::Divider);

  // 9 V and 12 V use fixed requests, supported by QC2 and QC3 chargers.
  if (targetMv == 12000) {
    return waitForVoltage(targetMv);
  }
  setDataLine(qcPlusPin, DataLevel::High);
  const bool reachedNineVolts = waitForVoltage(9000);
  if (!reachedNineVolts || targetMv == 9000) {
    return reachedNineVolts;
  }

  // QC3 continuous mode starts at the confirmed 9 V level. Stop sending
  // increments if the charger does not respond or if VBUS leaves the range.
  selectQC3Mode();
  const uint32_t startMv = measuredInputMillivolts();
  if (!voltageMatches(startMv, 9000)) {
    return false;
  }
  for (uint16_t requested = 9000; requested < targetMv; requested += 200) {
    const uint32_t currentMv  = incrementQC3();
    const uint32_t expectedMv = startMv + requested + 200 - 9000;
    if (currentMv + 400 < expectedMv || currentMv > expectedMv + 600 || currentMv > 13000) {
      return false;
    }
  }
  const uint32_t finalMv = measuredInputMillivolts();
  return finalMv >= startMv + 100 && voltageMatches(finalMv, targetMv);
}

void releaseQuickCharge() {
  setDataLine(qcPlusPin, DataLevel::Divider);
  setDataLine(qcMinusPin, DataLevel::Low); // Request 5 V after a failed negotiation.
  vTaskDelay(pdMS_TO_TICKS(65));
  setDataLine(qcMinusPin, DataLevel::Divider);
}
} // namespace

void PTS200::initSupply() {
  gpio_set_level(pdCfg0, 1);
  for (const auto pin : {pdCfg0, pdCfg1, pdCfg2}) {
    ESP_ERROR_CHECK(gpio_set_direction(pin, GPIO_MODE_OUTPUT));
  }
  requestPD(nullptr);
  for (const auto pin : {qcPlusPin, qcMinusPin}) {
    ESP_ERROR_CHECK(gpio_set_direction(pin, GPIO_MODE_INPUT));
    ESP_ERROR_CHECK(gpio_set_pull_mode(pin, GPIO_FLOATING));
  }
}

namespace {
SemaphoreHandle_t supplyLock;
SupplySelection   appliedSelection{};
bool              allowSettingsNegotiation = false;

SupplySelection readSupplySelection() { return selectSupply(getSettingValue(SettingsOptions::USBPDMode), getSettingValue(SettingsOptions::QCIdealVoltage)); }

void negotiate(const SupplySelection &selection) {
  const bool     qc       = selection.qc;
  const auto    &profile  = pdProfiles[selection.pdIndex];
  const uint16_t targetMv = selection.targetMv;

  bool ok = false;
  if (qc) {
    vTaskDelay(pdMS_TO_TICKS(500));
    const uint32_t initialMv = measuredInputMillivolts();
    if (!usbHostSeen() && initialMv >= 4400 && initialMv <= 5600) {
      ok = startQuickCharge(targetMv);
      if (!ok) {
        releaseQuickCharge();
      }
    }
  } else if (!usbHostSeen()) {
    requestPD(&profile);
    ok = waitForVoltage(targetMv);
  }

  if (usbHostSeen()) {
    ok = false;
  }
  if (!ok) {
    initSupply();
  }
  usingQC.store(qc && ok);
  acceptedMillivolts.store(ok ? targetMv : 0);
  ESP_LOGI(tag, "%s target %u mV, measured %lu mV, %s", qc ? "QC" : "CH224K", unsigned(targetMv), static_cast<unsigned long>(measuredInputMillivolts()), ok ? "ready" : "no matching supply");
}

} // namespace

void PTS200::initSupplyChanges() {
  supplyLock = xSemaphoreCreateMutex();
  ESP_ERROR_CHECK(supplyLock ? ESP_OK : ESP_ERR_NO_MEM);
}

void PTS200::finishSupplyStartup(bool onDataHost, bool coldBoot) {
  xSemaphoreTake(supplyLock, portMAX_DELAY);
  appliedSelection         = readSupplySelection();
  allowSettingsNegotiation = !onDataHost;
  if (allowSettingsNegotiation && coldBoot) {
    negotiate(appliedSelection);
  }
  xSemaphoreGive(supplyLock);
}

void PTS200::applySupplySettings() {
  xSemaphoreTake(supplyLock, portMAX_DELAY);
  const auto selection = readSupplySelection();
  if (allowSettingsNegotiation && !usbHostSeen() && !(selection == appliedSelection)) {
    appliedSelection      = selection;
    const auto previousMv = acceptedMillivolts.exchange(0);
    const bool previousQC = usingQC.exchange(false);
    if (previousMv) {
      // The settings screen stops heating, but a hardware waveform may still be finishing.
      vTaskDelay(pdMS_TO_TICKS(frameUs / 1000) + 1);
    }
    if (previousQC) {
      releaseQuickCharge();
    }
    initSupply();
    if (previousQC || selection.qc) {
      vTaskDelay(pdMS_TO_TICKS(350));
    }
    negotiate(selection);
  }
  xSemaphoreGive(supplyLock);
}

uint16_t PTS200::activeSupplyMillivolts() { return usbHostSeen() ? 0 : acceptedMillivolts.load(); }

bool hasQCNegotiated() { return usingQC.load() && voltageMatches(measuredInputMillivolts(), activeSupplyMillivolts()); }
bool getIsPoweredByDCIN() { return !hasQCNegotiated(); }
