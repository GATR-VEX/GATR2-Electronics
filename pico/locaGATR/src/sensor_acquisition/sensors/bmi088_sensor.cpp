// bmi088_sensor.cpp

#include "sensor_acquisition/sensors/bmi088_sensor.h"

#include <Arduino.h>
#include <Wire.h>
#include <hardware/gpio.h>
#include <stdio.h>
#include <string.h>

namespace sensor_acquisition
{
namespace
{

// Addresses with SDO1 and SDO2 on GND, IMU v2.
constexpr uint8_t kGyroAddress  = 0x68;
constexpr uint8_t kAccelAddress = 0x18;

// Registers, BMI088 data sheet.
constexpr uint8_t kChipId       = 0x00; // both dies
constexpr uint8_t kGyroId       = 0x0F;
constexpr uint8_t kAccelId      = 0x1E;
constexpr uint8_t kGyroRate     = 0x02; // x, y, z, i16 LSB first
constexpr uint8_t kAccelData    = 0x12; // x, y, z, i16 LSB first
constexpr uint8_t kAccelPwrConf = 0x7C;
constexpr uint8_t kAccelPwrCtrl = 0x7D;
constexpr uint8_t kAccelActive  = 0x00;
constexpr uint8_t kAccelOn      = 0x04;

// Power-on ranges: gyro +-2000 deg/s, accel +-6 g.
constexpr float kGyroDegPerLsb = 2000.0f / 32768.0f;
constexpr float kAccelGPerLsb  = 6.0f / 32768.0f;

constexpr uint32_t kPollUs    = 10000;   // 100 Hz
constexpr uint32_t kWakeUs    = 50000;
constexpr uint32_t kRetryUs   = 1000000;
constexpr uint32_t kTimeoutMs = 5;

// Every address a BMI088 can have, either SDO strap.
constexpr uint8_t kBmi088Addresses[] = {0x18, 0x19, 0x68, 0x69};

TwoWire& bus() { return Wire1; } // I2C1: GP6, GP7

bool readRegisters(uint8_t address, uint8_t reg, uint8_t* out, size_t count) {
    bus().beginTransmission(address);
    bus().write(reg);
    if (bus().endTransmission(false) != 0) {
        return false;
    }
    if (bus().requestFrom(address, count) != count) {
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        out[i] = static_cast<uint8_t>(bus().read());
    }
    return true;
}

bool writeRegister(uint8_t address, uint8_t reg, uint8_t value) {
    bus().beginTransmission(address);
    bus().write(reg);
    bus().write(value);
    return bus().endTransmission() == 0;
}

// 0 when it does not answer.
uint8_t readChipId(uint8_t address) {
    uint8_t id = 0;
    return readRegisters(address, kChipId, &id, 1) ? id : 0;
}

bool readAxes(uint8_t address, uint8_t reg, float scale, float (&out)[3]) {
    uint8_t raw[6];
    if (!readRegisters(address, reg, raw, sizeof(raw))) {
        return false;
    }
    for (int i = 0; i < 3; ++i) {
        out[i] = static_cast<int16_t>(raw[2 * i] | (raw[2 * i + 1] << 8)) * scale;
    }
    return true;
}

// High against the Pico's weak pull-down: the IMU board's pull-up is there
// and powered.
bool pulledUp(uint8_t pin) {
    gpio_pull_down(pin);
    delayMicroseconds(200);
    const bool high = digitalRead(pin) == HIGH;
    gpio_pull_up(pin);
    return high;
}

// One die for the status line: ok, no answer, or the wrong chip id.
void dieStatus(uint8_t id, uint8_t expected, char* out, size_t capacity) {
    if (id == expected) {
        snprintf(out, capacity, "ok");
    } else if (id == 0) {
        snprintf(out, capacity, "no answer");
    } else {
        snprintf(out, capacity, "id 0x%02X", id);
    }
}

} // namespace

Bmi088Sensor::Bmi088Sensor(const Config& config)
    : Sensor(0, config.port.id, config.port.name), config_(config) {}

void Bmi088Sensor::begin() {
    bus().setSDA(config_.port.sda);
    bus().setSCL(config_.port.scl);
    bus().setClock(config_.clock_hz);
    bus().setTimeout(kTimeoutMs);
    bus().begin();
}

void Bmi088Sensor::update(uint64_t now_us) {
    if (now_us < next_us_) {
        return;
    }
    switch (state_) {
    case State::kProbing:
    case State::kMissing:
        probe(now_us);
        break;
    case State::kWaking:
        state_   = State::kReading;
        next_us_ = now_us;
        break;
    case State::kReading:
        if (read()) {
            ++reads_;
            next_us_ = now_us + kPollUs;
        } else {
            state_   = State::kMissing;
            next_us_ = now_us + kRetryUs;
        }
        break;
    }
}

void Bmi088Sensor::probe(uint64_t now_us) {
    gyro_id_  = readChipId(kGyroAddress);
    accel_id_ = readChipId(kAccelAddress);
    if (gyro_id_ != kGyroId || accel_id_ != kAccelId) {
        checkBus();
        state_   = State::kMissing;
        next_us_ = now_us + kRetryUs;
        return;
    }
    // Accel powers up suspended.
    const bool on = writeRegister(kAccelAddress, kAccelPwrConf, kAccelActive) &&
                    writeRegister(kAccelAddress, kAccelPwrCtrl, kAccelOn);
    state_   = on ? State::kWaking : State::kMissing;
    next_us_ = now_us + (on ? kWakeUs : kRetryUs);
}

void Bmi088Sensor::checkBus() {
    sda_pulled_up_ = pulledUp(config_.port.sda);
    scl_pulled_up_ = pulledUp(config_.port.scl);
    found_count_   = 0;
    for (const uint8_t address : kBmi088Addresses) {
        // One-byte read: the hardware does it, unlike an empty write.
        if (bus().requestFrom(address, size_t{1}) == 1) {
            bus().read();
            if (found_count_ < kMaxFound) {
                found_[found_count_++] = address;
            }
        }
    }
}

bool Bmi088Sensor::read() {
    return readAxes(kGyroAddress, kGyroRate, kGyroDegPerLsb, sample_.gyro) &&
           readAxes(kAccelAddress, kAccelData, kAccelGPerLsb, sample_.accel);
}

Health Bmi088Sensor::health() const {
    switch (state_) {
    case State::kReading:
        return Health::kOk;
    case State::kMissing:
        return Health::kRetrying;
    default:
        return Health::kStarting;
    }
}

void Bmi088Sensor::describe(char* out, size_t capacity) const {
    switch (state_) {
    case State::kReading: {
        const auto& g = sample_.gyro;
        const auto& a = sample_.accel;
        snprintf(out, capacity, "%s ok %lu reads gyro %+.1f %+.1f %+.1f dps accel %+.2f %+.2f %+.2f g",
                 name(), static_cast<unsigned long>(reads_), g[0], g[1], g[2], a[0], a[1], a[2]);
        break;
    }
    case State::kMissing: {
        char gyro[16];
        char accel[16];
        dieStatus(gyro_id_, kGyroId, gyro, sizeof(gyro));
        dieStatus(accel_id_, kAccelId, accel, sizeof(accel));
        char found[24] = "none";
        for (uint8_t i = 0; i < found_count_; ++i) {
            const size_t used = i == 0 ? 0 : strlen(found);
            snprintf(found + used, sizeof(found) - used, "%s0x%02X", i == 0 ? "" : " ", found_[i]);
        }
        snprintf(out, capacity,
                 "%s NOT READING gyro 0x%02X %s, accel 0x%02X %s, IMU pull-ups SDA %s SCL %s, bus: %s",
                 name(), kGyroAddress, gyro, kAccelAddress, accel, sda_pulled_up_ ? "yes" : "NO",
                 scl_pulled_up_ ? "yes" : "NO", found);
        break;
    }
    default:
        snprintf(out, capacity, "%s starting", name());
        break;
    }
}

} // namespace sensor_acquisition
