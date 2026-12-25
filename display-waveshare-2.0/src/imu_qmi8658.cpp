#include "imu_qmi8658.h"

#include <Wire.h>
#include <cmath>

static constexpr uint8_t kRegWhoAmI = 0x00;
static constexpr uint8_t kRegCtrl1  = 0x02;
static constexpr uint8_t kRegCtrl2  = 0x03;
static constexpr uint8_t kRegCtrl3  = 0x04;
static constexpr uint8_t kRegCtrl7  = 0x08;
static constexpr uint8_t kRegAxL    = 0x35;
static constexpr uint8_t kWhoAmIVal = 0x05;

static constexpr float kAccelScaleG   = 1.0f / 8192.0f;  // ±4g full scale
static constexpr float kGyroScaleDps  = 1.0f / 64.0f;    // ±512 dps full scale
static constexpr uint32_t kPollMs     = 50;
static constexpr uint32_t kLockHoldMs = 500;

static constexpr float kSustainedGyroDps = 30.0f;
static constexpr float kSustainedAccelG  = 0.08f;
static constexpr float kFastGyroDps      = 80.0f;
static constexpr float kStrongAccelG     = 0.45f;
static constexpr float kBiasAlpha        = 0.15f;
static constexpr uint8_t kWarmupSamples  = 10;  // 500 ms @ 50 ms poll for gyro spin-up
static constexpr uint8_t kCalibSamples   = 5;   // average samples 10..14

static uint8_t  s_addr           = 0;
static bool     s_online         = false;
static uint32_t s_last_poll_ms   = 0;
static uint32_t s_lock_until_ms  = 0;
static bool     s_locked         = false;
static uint8_t  s_warmup_count   = 0;
static uint8_t  s_calib_count    = 0;
static bool     s_calibrated     = false;

static float s_ax0 = 0.0f, s_ay0 = 0.0f, s_az0 = 0.0f;
static float s_gx0 = 0.0f, s_gy0 = 0.0f, s_gz0 = 0.0f;

static bool writeReg(uint8_t addr, uint8_t reg, uint8_t val) {
    Wire.beginTransmission(addr);
    Wire.write(reg);
    Wire.write(val);
    return Wire.endTransmission() == 0;
}

static bool readRegs(uint8_t addr, uint8_t reg, uint8_t* dst, uint8_t len) {
    Wire.beginTransmission(addr);
    Wire.write(reg);
    if (Wire.endTransmission(true) != 0) return false;
    const uint8_t got = Wire.requestFrom(addr, len, (uint8_t)true);
    if (got != len) {
        while (Wire.available()) Wire.read();
        return false;
    }
    for (uint8_t i = 0; i < len; ++i) {
        dst[i] = Wire.read();
    }
    return true;
}

static bool probeImu(uint8_t addr) {
    uint8_t id = 0;
    if (!readRegs(addr, kRegWhoAmI, &id, 1)) return false;
    return id == kWhoAmIVal;
}

bool imuInit() {
    s_online = false;
    s_addr = 0;
    s_locked = false;
    s_lock_until_ms = 0;
    s_warmup_count = 0;
    s_calib_count = 0;
    s_calibrated = false;
    s_ax0 = s_ay0 = s_az0 = 0.0f;
    s_gx0 = s_gy0 = s_gz0 = 0.0f;

    const uint8_t candidates[2] = {0x6B, 0x6A};
    for (uint8_t addr : candidates) {
        if (probeImu(addr)) {
            s_addr = addr;
            break;
        }
    }
    if (s_addr == 0) {
        Serial.println("[IMU] QMI8658C not found at 0x6B/0x6A; motion lock disabled.");
        return false;
    }

    // CTRL1: address auto-increment (bit 6), little-endian (bit 5 = 0)
    bool ok = true;
    ok &= writeReg(s_addr, kRegCtrl1, 0x40);
    ok &= writeReg(s_addr, kRegCtrl2, 0x15);  // Accel ±4g, 250 Hz
    ok &= writeReg(s_addr, kRegCtrl3, 0x55);  // Gyro ±512 dps, 250 Hz
    ok &= writeReg(s_addr, kRegCtrl7, 0x03);  // Enable Accel + Gyro
    if (!ok) {
        Serial.printf("[IMU] QMI8658C at 0x%02X failed configuration.\n", s_addr);
        return false;
    }

    s_online = true;
    s_last_poll_ms = millis();
    Serial.printf("[IMU] QMI8658C online at 0x%02X (WHO_AM_I=0x05, motion lock enabled).\n", s_addr);
    return true;
}

void imuTick(uint32_t now_ms) {
    if (!s_online) return;
    if ((uint32_t)(now_ms - s_last_poll_ms) < kPollMs) return;
    s_last_poll_ms = now_ms;

    uint8_t raw[12];
    if (!readRegs(s_addr, kRegAxL, raw, sizeof(raw))) {
        return;
    }

    const int16_t raw_ax = (int16_t)((raw[1] << 8) | raw[0]);
    const int16_t raw_ay = (int16_t)((raw[3] << 8) | raw[2]);
    const int16_t raw_az = (int16_t)((raw[5] << 8) | raw[4]);
    const int16_t raw_gx = (int16_t)((raw[7] << 8) | raw[6]);
    const int16_t raw_gy = (int16_t)((raw[9] << 8) | raw[8]);
    const int16_t raw_gz = (int16_t)((raw[11] << 8) | raw[10]);

    const float ax = raw_ax * kAccelScaleG;
    const float ay = raw_ay * kAccelScaleG;
    const float az = raw_az * kAccelScaleG;
    const float gx = raw_gx * kGyroScaleDps;
    const float gy = raw_gy * kGyroScaleDps;
    const float gz = raw_gz * kGyroScaleDps;

    // Discard first 10 samples (500 ms) so MEMS gyro finishes spinning up,
    // then average 5 samples to seed the resting baseline.
    if (!s_calibrated) {
        if (s_warmup_count < kWarmupSamples) {
            s_warmup_count++;
            return;
        }
        s_ax0 += ax;
        s_ay0 += ay;
        s_az0 += az;
        s_gx0 += gx;
        s_gy0 += gy;
        s_gz0 += gz;
        if (++s_calib_count >= kCalibSamples) {
            const float inv = 1.0f / (float)kCalibSamples;
            s_ax0 *= inv;
            s_ay0 *= inv;
            s_az0 *= inv;
            s_gx0 *= inv;
            s_gy0 *= inv;
            s_gz0 *= inv;
            s_calibrated = true;
            Serial.printf("[IMU] Resting baseline ready (a=%.2f,%.2f,%.2fg, g=%.1f,%.1f,%.1fdps).\n",
                          s_ax0, s_ay0, s_az0, s_gx0, s_gy0, s_gz0);
        }
        return;
    }

    const float dgx = gx - s_gx0;
    const float dgy = gy - s_gy0;
    const float dgz = gz - s_gz0;
    const float dax = ax - s_ax0;
    const float day = ay - s_ay0;
    const float daz = az - s_az0;

    const float gyro_dps = std::sqrt(dgx * dgx + dgy * dgy + dgz * dgz);
    const float accel_g  = std::sqrt(dax * dax + day * day + daz * daz);

    // Unconditional high-pass EMA tracker updated on EVERY sample (even while locked)
    // so any constant DC gyro drift or new resting tilt decays to zero in ~300 ms —
    // mathematically impossible to deadlock!
    s_ax0 += (ax - s_ax0) * kBiasAlpha;
    s_ay0 += (ay - s_ay0) * kBiasAlpha;
    s_az0 += (az - s_az0) * kBiasAlpha;
    s_gx0 += (gx - s_gx0) * kBiasAlpha;
    s_gy0 += (gy - s_gy0) * kBiasAlpha;
    s_gz0 += (gz - s_gz0) * kBiasAlpha;

    const bool moving =
        (gyro_dps > kSustainedGyroDps && accel_g > kSustainedAccelG) ||
        (gyro_dps > kFastGyroDps) ||
        (accel_g > kStrongAccelG);

    if (moving) {
        s_lock_until_ms = now_ms + kLockHoldMs;
        if (!s_locked) {
            s_locked = true;
            Serial.printf("[IMU] Motion lock ON (gyro=%.1f dps, accel=%.2fg).\n", gyro_dps, accel_g);
        }
    } else if (s_locked && (int32_t)(now_ms - s_lock_until_ms) >= 0) {
        s_locked = false;
        Serial.println("[IMU] Motion lock OFF.");
    }
}

bool imuIsMotionLocked() {
    return s_online && s_locked;
}

bool imuIsOnline() {
    return s_online;
}
