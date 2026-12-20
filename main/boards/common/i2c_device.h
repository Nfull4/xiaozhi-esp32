#ifndef I2C_DEVICE_H
#define I2C_DEVICE_H

#include <driver/i2c_master.h>

#include <atomic>
#include <cstdint>

class I2cDevice {
public:
    I2cDevice(i2c_master_bus_handle_t i2c_bus, uint8_t addr);

    // Transfers that failed since the start, including those that a retry rescued
    static uint32_t failures() { return failures_; }

protected:
    i2c_master_bus_handle_t i2c_bus_;
    i2c_master_dev_handle_t i2c_device_;
    uint8_t device_address_;

    void WriteReg(uint8_t reg, uint8_t value);
    void WriteRegs(uint8_t reg, const uint8_t* buffer, size_t length);
    uint8_t ReadReg(uint8_t reg);
    // Never restarts the device: returns false and leaves value untouched if the chip does not
    // answer. For readings that repeat anyway.
    bool TryReadReg(uint8_t reg, uint8_t& value);
    void ReadRegs(uint8_t reg, uint8_t* buffer, size_t length);
    esp_err_t ResetBus(const char* reason);

private:
    template <typename Transfer>
    static esp_err_t Retry(Transfer transfer);
    static inline std::atomic<uint32_t> failures_ = 0;
};

#endif  // I2C_DEVICE_H
