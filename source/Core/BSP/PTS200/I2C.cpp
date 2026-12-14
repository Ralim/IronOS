#include "BSP.h"
#include "I2C_Wrapper.hpp"
#include "Pins.h"
#include "driver/i2c_master.h"

namespace {
constexpr int           timeoutMs    = 30;
constexpr uint16_t      oledAddress  = 0x3C;
constexpr uint16_t      accelAddress = 0x19;
i2c_master_bus_handle_t bus;
i2c_master_dev_handle_t oled;
i2c_master_dev_handle_t accel;

i2c_master_dev_handle_t device(uint16_t shiftedAddress) {
  switch (shiftedAddress >> 1) {
  case oledAddress:
    return oled;
  case accelAddress:
    return accel;
  default:
    return nullptr;
  }
}

void addDevice(uint16_t address, i2c_master_dev_handle_t &handle) {
  i2c_device_config_t config{};
  config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  config.device_address  = address;
  config.scl_speed_hz    = 400000;
  ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &config, &handle));
}
} // namespace

void PTS200::initI2C() {
  i2c_master_bus_config_t config{};
  config.i2c_port                     = I2C_NUM_0;
  config.sda_io_num                   = sda;
  config.scl_io_num                   = scl;
  config.clk_source                   = I2C_CLK_SRC_DEFAULT;
  config.glitch_ignore_cnt            = 7;
  config.flags.enable_internal_pullup = true;
  ESP_ERROR_CHECK(i2c_new_master_bus(&config, &bus));
  addDevice(oledAddress, oled);
  addDevice(accelAddress, accel);
}

esp_err_t PTS200::readDisplayStatus(uint8_t &status) {
  // Control byte selects the command/status register for the subsequent read.
  const uint8_t selectStatus[] = {0, 0xAE};
  esp_err_t     result         = i2c_master_transmit(oled, selectStatus, sizeof(selectStatus), timeoutMs);
  return result == ESP_OK ? i2c_master_receive(oled, &status, 1, timeoutMs) : result;
}

bool FRToSI2C::probe(uint16_t address) { return device(address) && i2c_master_probe(bus, address >> 1, timeoutMs) == ESP_OK; }

bool FRToSI2C::Mem_Read(uint16_t address, uint16_t reg, uint8_t *data, uint16_t size) {
  const uint8_t reg8 = reg;
  auto          dev  = device(address);
  return dev && i2c_master_transmit_receive(dev, &reg8, 1, data, size, timeoutMs) == ESP_OK;
}

bool FRToSI2C::Mem_Write(uint16_t address, uint16_t reg, uint8_t *data, uint16_t size) {
  const uint8_t                           reg8      = reg;
  i2c_master_transmit_multi_buffer_info_t buffers[] = {
      {&reg8,    1},
      { data, size}
  };
  auto dev = device(address);
  return dev && i2c_master_multi_buffer_transmit(dev, buffers, 2, timeoutMs) == ESP_OK;
}

bool FRToSI2C::Transmit(uint16_t address, uint8_t *data, uint16_t size) {
  auto dev = device(address);
  return dev && i2c_master_transmit(dev, data, size, timeoutMs) == ESP_OK;
}

bool FRToSI2C::I2C_RegisterWrite(uint8_t address, uint8_t reg, uint8_t data) { return Mem_Write(address, reg, &data, 1); }

uint8_t FRToSI2C::I2C_RegisterRead(uint8_t address, uint8_t reg) {
  uint8_t data = 0;
  Mem_Read(address, reg, &data, 1);
  return data;
}

bool FRToSI2C::writeRegistersBulk(uint8_t address, const I2C_REG *registers, uint8_t length) {
  for (uint8_t i = 0; i < length; i++) {
    const auto &entry = registers[i];
    if (!I2C_RegisterWrite(address, entry.reg, entry.val)) {
      return false;
    }
    if (entry.pause_ms) {
      vTaskDelay(pdMS_TO_TICKS(entry.pause_ms));
    }
  }
  return true;
}

void unstick_I2C() { i2c_master_bus_reset(bus); }
