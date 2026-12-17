// bmi088_sensor.h
// BMI088 on the IMU connector, I2C. Gyro rate and accel, for the status line
// only: no record type yet, nothing sent to the Brain. Arduino only.

#pragma once
#include <stdint.h>

#include "ports.h"
#include "sensor_acquisition/sensor_acquisition.h"

namespace sensor_acquisition
{

class Bmi088Sensor : public Sensor {
  public:
    struct Config {
        ports::I2c port;
        uint32_t   clock_hz = 100000; // 400000 once the 10 k edges are checked
    };

    // deg/s and g, sensor axes.
    struct Sample {
        float gyro[3]  = {};
        float accel[3] = {};
    };

    explicit Bmi088Sensor(const Config& config);

    void   begin() override;
    void   update(uint64_t now_us) override;
    bool   write(Reading& /*out*/) const override { return false; }
    Health health() const override;
    void   describe(char* out, size_t capacity) const override;

  private:
    enum class State : uint8_t {
        kProbing, // chip ids not read yet
        kMissing, // no answer, probed again every kRetryUs
        kWaking,  // accel powered on, settling
        kReading,
    };

    void probe(uint64_t now_us);
    void checkBus(); // IMU pull-ups and every address that answers
    bool read();

    static constexpr uint8_t kMaxFound = 4;

    Config   config_;
    State    state_    = State::kProbing;
    uint64_t next_us_  = 0;
    uint8_t  gyro_id_  = 0; // 0: no answer
    uint8_t  accel_id_ = 0;
    uint32_t reads_    = 0; // since boot
    bool     sda_pulled_up_ = false;
    bool     scl_pulled_up_ = false;
    uint8_t  found_[kMaxFound] = {};
    uint8_t  found_count_      = 0;
    Sample   sample_;
};

} // namespace sensor_acquisition
