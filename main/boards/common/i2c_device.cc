#include "i2c_device.h"

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <stdlib.h>
#include <string.h>

#define TAG "I2cDevice"

namespace {
constexpr int kMaxAttempts = 5;

}  // namespace

// A single disturbed transfer on a shared bus must not restart the device
template <typename Transfer>
esp_err_t I2cDevice::Retry(Transfer transfer) {
    esp_err_t err = ESP_FAIL;
    for (int attempt = 0; attempt < kMaxAttempts; attempt++) {
        err = transfer();
        if (err == ESP_OK) {
            break;
        }
        ++failures_;
        ESP_LOGW(TAG, "I2C transfer failed (%s), attempt %d", esp_err_to_name(err), attempt + 1);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return err;
}

I2cDevice::I2cDevice(i2c_master_bus_handle_t i2c_bus, uint8_t addr)
    : i2c_bus_(i2c_bus), device_address_(addr) {
    i2c_device_config_t i2c_device_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 400 * 1000,
        .scl_wait_us = 0,
        .flags =
            {
                .disable_ack_check = 0,
            },
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(i2c_bus, &i2c_device_cfg, &i2c_device_));
    assert(i2c_device_ != NULL);
}

void I2cDevice::WriteReg(uint8_t reg, uint8_t value) {
    uint8_t buffer[2] = {reg, value};
    ESP_ERROR_CHECK(Retry([&] { return i2c_master_transmit(i2c_device_, buffer, 2, 100); }));
}

void I2cDevice::WriteRegs(uint8_t reg, const uint8_t* buffer, size_t length) {
    uint8_t* tx = (uint8_t*)malloc(length + 1);
    if (tx == nullptr) {
        return;
    }
    tx[0] = reg;
    memcpy(tx + 1, buffer, length);
    ESP_ERROR_CHECK(Retry([&] { return i2c_master_transmit(i2c_device_, tx, length + 1, 100); }));
    free(tx);
}

uint8_t I2cDevice::ReadReg(uint8_t reg) {
    uint8_t buffer[1];
    ESP_ERROR_CHECK(Retry([&] { return i2c_master_transmit_receive(i2c_device_, &reg, 1, buffer, 1, 100); }));
    return buffer[0];
}

bool I2cDevice::TryReadReg(uint8_t reg, uint8_t& value) {
    uint8_t buffer = 0;
    if (Retry([&] { return i2c_master_transmit_receive(i2c_device_, &reg, 1, &buffer, 1, 50); }) !=
        ESP_OK) {
        return false;
    }
    value = buffer;
    return true;
}

void I2cDevice::ReadRegs(uint8_t reg, uint8_t* buffer, size_t length) {
    ESP_ERROR_CHECK(Retry([&] { return i2c_master_transmit_receive(i2c_device_, &reg, 1, buffer, length, 100); }));
}

esp_err_t I2cDevice::ResetBus(const char* reason) {
    ESP_LOGW(TAG, "Resetting I2C bus: %s", reason ? reason : "unspecified");
    return i2c_master_bus_reset(i2c_bus_);
}
