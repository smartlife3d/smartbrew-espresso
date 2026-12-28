// =================================================================================================
//  hal_pressure.cpp - see hal_pressure.h
// =================================================================================================

#include "hal_pressure.h"
#include "hal_psm.h"
#include "brew_controller.h"
#include "network/ota_service.h"
#include "logger.h"
#include "pins.h"

#include <Wire.h>
#include <esp_task_wdt.h>

// -------------------------------------------------------------------------------------------------
// ADS1115 register map (only what we need)
// -------------------------------------------------------------------------------------------------
namespace {
constexpr uint8_t ADS_REG_CONV   = 0x00;   // conversion result (16-bit, MSB first)
constexpr uint8_t ADS_REG_CONFIG = 0x01;
constexpr uint8_t ADS_REG_LOHI   = 0x02;   // Lo/Hi threshold
constexpr uint8_t ADS_REG_STATUS = 0x03;   // bit0 OS = single conversion active
}  // namespace

// -------------------------------------------------------------------------------------------------
// Lifecycle
// -------------------------------------------------------------------------------------------------
void PressureSensor::begin() {
    if (!_i2cMutex) {
        _i2cMutex = xSemaphoreCreateMutex();
    }
    const SystemConfig& c = g_config.cfg();

    // Pressure source selection:
    //   0 = auto-detect  - probe the ADS1115, fall back to the internal ADC1 if it is not present
    //   1 = force ADS1115 - do not fall back
    //   2 = force ADC1   - never touch I2C; the real-time loop stays free of I2C transactions
    // The default (0) used to behave exactly like 2, which made the "Auto-Detect" label a lie and
    // left the 16-bit ADC unused on installations that had one fitted.
    if (c.useAds1115 != 2) {
        probeAds1115();
    }

    if (_adsOk && !configureAdsForFastReads()) {
        SB_LOGE("ADS1115 config write failed - treating ADS1115 initialization as failed");
        _adsOk = false;
    }

    if (_adsOk) {
        _source = PressureSource::ADS1115;
        _adsLastGoodMs = millis();
        _adsLastGoodValid = true;
        SB_LOGI("Pressure source: ADS1115 @0x%02X (continuous mode, GAIN_ONE +/-4.096V)",
                _adsAddr);
        // Firmware before 1.4.1 scaled ADS1115 codes at 0.25 mV instead of 0.125 mV, so a zero
        // calibration taken with it stored roughly twice the real node voltage (~667 mV instead of
        // ~333 mV). With the corrected scale such a zero makes the pressure read low: up to about
        // 1.7 bar below 2 bar, 0.4 bar at 9 bar. A real 0.5 V transducer never sits that high at
        // rest, so flag it.
        if (c.sensorZeroMv > 500.0f) {
            SB_LOGW("Stored pressure zero is %.0f mV - above any 0.5 V transducer at rest. If it was "
                    "calibrated with an older firmware, run the zero calibration again (Settings -> "
                    "Tools) with the line at atmospheric pressure.", c.sensorZeroMv);
        }
    } else if (c.useAds1115 == 1) {
        _source = PressureSource::NONE;
        SB_LOGE("ADS1115 forced (useAds1115=1) but not found on I2C - not falling back to internal ADC");
    } else {
        analogSetPinAttenuation(PIN_ADC_FALLBACK, ADC_11db);   // full 0..3100 mV range on the S3
        _source = PressureSource::ADC1_INTERNAL;
        SB_LOGI("Pressure source: internal ADC, oversampled");
    }

    if (_source != PressureSource::NONE) {
        // Seed the filter with the real resting pressure so the UI does not ramp from 0 on boot.
        for (int i = 0; i < 16; ++i) {
            serviceFast();
            delay(2);
        }
        _filteredBar  = mvToBar(_lastMv);
        _filterPrimed = true;
        SB_LOGI("Pressure baseline: %.3f V -> %.2f bar (zero=%.1f mV, fs=%.1f mV)",
                _lastMv / 1000.0f, _filteredBar, c.sensorZeroMv, c.sensorFsMv);
    }
}

const char* PressureSensor::sourceName() const {
    switch (_source) {
        case PressureSource::ADS1115:      return "ADS1115";
        case PressureSource::ADC1_INTERNAL:return "INTERNAL";
        case PressureSource::SIMULATED:    return "SIM";
        default:                           return "NONE";
    }
}

// -------------------------------------------------------------------------------------------------
// ADS1115 discovery
// -------------------------------------------------------------------------------------------------
namespace {
// Reads one 16-bit ADS1115 register. Returns false on any bus error.
bool adsReadReg(uint8_t addr, uint8_t reg, uint16_t& out) {
    Wire.beginTransmission(addr);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom(addr, (uint8_t)2) != 2) return false;
    out = ((uint16_t)Wire.read() << 8) | Wire.read();
    return true;
}
}  // namespace

bool PressureSensor::probeAds1115() {
    // Probe at 100 kHz. The breakout's own pull-ups (often 10 kOhm) and the wire length decide how
    // fast the bus can go; 400 kHz failed on a real build where 100 kHz worked.
    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, 100000);
    Wire.setTimeOut(ADS_I2C_TIMEOUT_MS);
    // Try every legal ADS1115 address so the user can straddle ADDR high or low.
    // ADDR pin -> GND = 0x48, VDD = 0x49, SDA = 0x4A, SCL = 0x4B
    const uint8_t candidates[4] = {0x48, 0x49, 0x4A, 0x4B};
    for (uint8_t addr : candidates) {
        Wire.beginTransmission(addr);
        if (Wire.endTransmission() != 0) continue;

        // Something answers. Make sure it is an ADS1x15 and not another 0x48 part (TMP102,
        // PCF8591, LM75). Its threshold registers reset to Lo = 0x8000, Hi = 0x7FFF and this
        // firmware never writes them. The config register's top bit is no proof: it reads 0 while
        // the chip converts, i.e. in continuous mode, which a breakout that kept power across an
        // ESP32 restart is still in.
        uint16_t cfg = 0, lo = 0, hi = 0;
        if (!adsReadReg(addr, ADS_REG_CONFIG, cfg) || !adsReadReg(addr, 0x02, lo) ||
            !adsReadReg(addr, 0x03, hi)) {
            SB_LOGW("I2C device at 0x%02X answers but its registers cannot be read", addr);
            continue;
        }
        const bool thresholdsMatch = (lo == 0x8000 && hi == 0x7FFF);
        const bool idleConfig      = (cfg & 0x8000) != 0;
        if (!thresholdsMatch && !idleConfig) {
            SB_LOGW("I2C device at 0x%02X is not an ADS1115 (CONFIG=0x%04X LO=0x%04X HI=0x%04X)",
                    addr, cfg, lo, hi);
            continue;
        }
        _adsOk   = true;
        _adsAddr = addr;

        // Step up to 400 kHz only if a read works there; otherwise stay at 100 kHz. One 2-byte
        // conversion read takes ~0.4 ms at 100 kHz, which the 100 Hz control loop absorbs easily.
        Wire.setClock(400000);
        uint16_t check = 0;
        const bool fast = adsReadReg(addr, ADS_REG_CONFIG, check) && check == cfg;
        if (!fast) Wire.setClock(100000);
        SB_LOGI("ADS1115 probe OK at 0x%02X (CONFIG=0x%04X), bus %s", addr, cfg,
                fast ? "400 kHz" : "100 kHz (400 kHz read failed - check pull-ups / wire length)");
        return true;
    }
    SB_LOGW("ADS1115 not found on I2C (SDA GPIO %d, SCL GPIO %d) - falling back to the internal "
            "ADC. Run `i2c` on the console to check the bus.", PIN_I2C_SDA, PIN_I2C_SCL);
    return false;
}
bool PressureSensor::configureAdsForFastReads() {
    // Continuous mode, AIN0 vs GND, GAIN_ONE (+/-4.096 V), DR=111, COMP_QUE = 00.
    const uint16_t cfg = 0x42E0;
    _adsConfig = cfg;

    Wire.beginTransmission(_adsAddr);
    Wire.write(ADS_REG_CONFIG);
    Wire.write((uint8_t)(cfg >> 8));
    Wire.write((uint8_t)(cfg & 0xFF));
    if (Wire.endTransmission() != 0) {
        SB_LOGE("ADS1115 config write failed");
        return false;
    }
    return true;
}

// -------------------------------------------------------------------------------------------------
// Fast read path (called at 100 Hz from control task or on-demand)
// -------------------------------------------------------------------------------------------------
void PressureSensor::serviceFast() {
    if (_simEnabled) {
        const float jitter = (rand() % 2001 - 1000) / 1000.0f * _simNoise;   // +/- _simNoise mV
        const float bar    = _simBar;
        _lastMv     = barToMv(bar) + jitter;
        _lastMvAtomic.store(_lastMv, std::memory_order_relaxed);
        _lastRawBar = mvToBar(_lastMv);
        _rawSampleCount.fetch_add(1, std::memory_order_release);
        return;
    }

    switch (_source) {
        case PressureSource::ADS1115: {
            bool ok = false;
            if (_i2cMutex && xSemaphoreTake(_i2cMutex, pdMS_TO_TICKS(5)) == pdTRUE) {
                Wire.beginTransmission(_adsAddr);
                Wire.write(ADS_REG_CONV);
                if (Wire.endTransmission(false) == 0 && Wire.requestFrom(_adsAddr, (uint8_t)2) == 2) {
                    const int16_t code = (int16_t)(((uint16_t)Wire.read() << 8) | Wire.read());
                    _lastMv = (float)code * _adsMvPerCode;   // GAIN_ONE: 4096 mV / 32768 = 0.125 mV/LSB
                    _lastMvAtomic.store(_lastMv, std::memory_order_relaxed);
                    _rawSampleCount.fetch_add(1, std::memory_order_release);
                    ok = true;
                }
                xSemaphoreGive(_i2cMutex);
            }
            const uint32_t nowMs = millis();
            if (ok) {
                if (_adsFault.load(std::memory_order_relaxed)) {
                    SB_LOGI("ADS1115 I2C communication recovered");
                    _filterPrimed = false;
                }
                _adsConsecFails   = 0;
                _adsLastGoodMs    = nowMs;
                _adsLastGoodValid = true;
                _adsFault.store(false, std::memory_order_relaxed);
            } else {
                if (_adsConsecFails < ADS_FAIL_LIMIT) {
                    _adsConsecFails++;
                }
                const bool timedOut = _adsLastGoodValid &&
                                      ((uint32_t)(nowMs - _adsLastGoodMs) >= ADS_TIMEOUT_MS);
                if ((_adsConsecFails >= ADS_FAIL_LIMIT || timedOut) &&
                    !_adsFault.load(std::memory_order_relaxed)) {
                    _adsFault.store(true, std::memory_order_relaxed);
                    _lastMv = 0.0f;
                    _lastMvAtomic.store(0.0f, std::memory_order_relaxed);
                    _lastRawBar = 0.0f;
                    _filteredBar = 0.0f;
                    SB_LOGE("ADS1115 I2C dropout (%u consecutive fails, %lu ms since last sample) - "
                            "pressure invalidated",
                            (unsigned)_adsConsecFails,
                            (unsigned long)(_adsLastGoodValid ? (uint32_t)(nowMs - _adsLastGoodMs) : 0UL));
                }
                return;
            }
            break;
        }
        case PressureSource::ADC1_INTERNAL: {
            // Oversample 32x (~300 us total) across ~6 PWM/ripple periods to integrate out carrier ripple
            uint32_t sum = 0;
            for (int i = 0; i < 32; ++i) {
                sum += analogReadMilliVolts(PIN_ADC_FALLBACK);
            }
            const float rawMv = (float)sum * (1.0f / 32.0f);
            if (!_filterPrimed) {
                _lastMv = rawMv;
            } else {
                // Alpha = 0.15 gives ~65 ms time constant at 100 Hz, removing remaining ripple
                _lastMv = 0.15f * rawMv + 0.85f * _lastMv;
            }
            _lastMvAtomic.store(_lastMv, std::memory_order_relaxed);
            _rawSampleCount.fetch_add(1, std::memory_order_release);
            break;
        }
        default:
            return;
    }
    _lastRawBar = mvToBar(_lastMv);
}

float PressureSensor::readAdsRawMv()   { serviceFast(); return _lastMv; }
float PressureSensor::readAdc1Mv()     { serviceFast(); return _lastMv; }

// -------------------------------------------------------------------------------------------------
// 100 Hz decimated + EMA-filtered sample (docs/Architecture.md)
// -------------------------------------------------------------------------------------------------
float PressureSensor::sampleBar() {
    if (_reprimeRequested.exchange(false, std::memory_order_acquire)) {
        _filterPrimed = false;
    }
    serviceFast();
    if (isCommFault()) {
        _filteredBar = 0.0f;
        return 0.0f;
    }

    const SystemConfig& c = g_config.cfg();
    const float alpha = c.emaAlpha;
    if (!_filterPrimed) {
        _filteredBar  = _lastRawBar;
        _filterPrimed = true;
    } else {
        _filteredBar = alpha * _lastRawBar + (1.0f - alpha) * _filteredBar;
        if (_filteredBar < 0.0f) _filteredBar = 0.0f;
    }
    return _filteredBar;
}

// -------------------------------------------------------------------------------------------------
// Conversion helpers
// -------------------------------------------------------------------------------------------------
float PressureSensor::mvToBar(float nodeMv) const {
    const SystemConfig& c = g_config.cfg();
    const float span = c.sensorFsMv - c.sensorZeroMv;
    if (!isfinite(span) || span < 1.0f) return 0.0f;
    const float bar = (nodeMv - c.sensorZeroMv) / span * g_config.pressureFsBar();
    return bar > 0.0f ? bar : 0.0f;
}

float PressureSensor::barToMv(float bar) const {
    const SystemConfig& c = g_config.cfg();
    const float span = c.sensorFsMv - c.sensorZeroMv;
    const float fsBar = g_config.pressureFsBar();
    const float b   = bar < 0.0f ? 0.0f : (bar > fsBar ? fsBar : bar);
    return c.sensorZeroMv + (b / fsBar) * span;
}

// -------------------------------------------------------------------------------------------------
// Simulator
// -------------------------------------------------------------------------------------------------
void PressureSensor::setSimulator(bool enable) {
    if (enable && (!g_brew.simulationMode() || !g_psm.isGateForcedOff() || g_ota.isBusy())) {
        SB_LOGW("Pressure simulator refused: controller simulation not active or gate not inhibited");
        return;
    }
    _simEnabled = enable;
    if (enable) {
        _simNoise = 25.0f;    // +/- 25 mV of synthetic breadboard-style noise
        _simBar   = _filteredBar;
        SB_LOGI("Pressure SIMULATOR engaged (software-only testing). Real sensor ignored.");
    } else {
        SB_LOGI("Pressure SIMULATOR disengaged, hardware source = %s", sourceName());
        _filterPrimed = false;
    }
}

bool PressureSensor::setSimBar(float bar) {
    if (!_simEnabled || !g_brew.simulationMode() || g_ota.isBusy() || !isfinite(bar)) {
        SB_LOGW("Simulated pressure injection refused: controller simulation not active");
        return false;
    }
    _simBar = bar < 0.0f ? 0.0f : bar;
    return true;
}

// -------------------------------------------------------------------------------------------------
// Zero-pressure calibration (docs/API.md `POST /api/v1/calibrate/zero`)
// -------------------------------------------------------------------------------------------------
bool PressureSensor::tryLockForConfigUpdate() {
    portENTER_CRITICAL(&_calMux);
    if (_calState.load(std::memory_order_acquire) == CalState::RUNNING || _configEditActive) {
        portEXIT_CRITICAL(&_calMux);
        return false;
    }
    _configEditActive = true;
    portEXIT_CRITICAL(&_calMux);
    return true;
}

void PressureSensor::unlockAfterConfigUpdate() {
    portENTER_CRITICAL(&_calMux);
    _configEditActive = false;
    portEXIT_CRITICAL(&_calMux);
}

bool PressureSensor::applyPressureConfigSync(const PressureConfigUpdate& upd, uint32_t timeoutMs) {
    // Caller must hold tryLockForConfigUpdate() so only one staged update exists at a time
    // and zero calibration is excluded.
    if (!sbSensorCalValid(upd.sensorZeroMv, upd.sensorFsMv, upd.sensorRange, upd.maxSafetyPressureBar)) {
        return false;
    }
    uint8_t expectedIdle = 0U;
    if (!_pendingCfgStatus.compare_exchange_strong(expectedIdle, 4U, std::memory_order_acq_rel)) {
        return false;
    }
    _pendingCfg = upd;
    _pendingCfgStatus.store(1U, std::memory_order_release);

    const uint32_t startMs = millis();
    uint8_t status = 1U;
    while (((status = _pendingCfgStatus.load(std::memory_order_acquire)) == 1U || status == 4U) &&
           (uint32_t)(millis() - startMs) < timeoutMs) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    if (status == 1U) {
        uint8_t expected = 1U;
        if (_pendingCfgStatus.compare_exchange_strong(expected, 0U, std::memory_order_acq_rel)) {
            status = 0U;
        } else {
            while ((status = _pendingCfgStatus.load(std::memory_order_acquire)) == 4U) {
                vTaskDelay(pdMS_TO_TICKS(1));
            }
            _pendingCfgStatus.store(0U, std::memory_order_release);
        }
    } else {
        while (status == 4U) {
            vTaskDelay(pdMS_TO_TICKS(1));
            status = _pendingCfgStatus.load(std::memory_order_acquire);
        }
        _pendingCfgStatus.store(0U, std::memory_order_release);
    }
    return status == 2U;
}

void PressureSensor::commitPendingConfigUpdate(bool allowCommit) {
    uint8_t expected = 1U;
    if (!_pendingCfgStatus.compare_exchange_strong(expected, 4U, std::memory_order_acq_rel)) {
        return;
    }
    if (!allowCommit) {
        _pendingCfgStatus.store(3U, std::memory_order_release);
        return;
    }
    const PressureConfigUpdate upd = _pendingCfg;
    const uint8_t range = (upd.sensorRange < SENSOR_RANGE_COUNT) ? upd.sensorRange : (uint8_t)SENSOR_1_2MPA;
    const float maxSafety = SB_PRESSURE_SAFETY[range];
    const float safety = (!isfinite(upd.maxSafetyPressureBar) || upd.maxSafetyPressureBar <= 0.05f)
                       ? maxSafety
                       : constrain(upd.maxSafetyPressureBar, 1.0f, maxSafety);
    if (!sbSensorCalValid(upd.sensorZeroMv, upd.sensorFsMv, range, safety)) {
        _pendingCfgStatus.store(3U, std::memory_order_release);
        return;
    }
    SystemConfig& cur = g_config.cfg();
    const bool calChanged = (cur.sensorRange != range) ||
                            (cur.sensorZeroMv != upd.sensorZeroMv) ||
                            (cur.sensorFsMv != upd.sensorFsMv);
    cur.sensorRange          = range;
    cur.sensorZeroMv         = upd.sensorZeroMv;
    cur.sensorFsMv           = upd.sensorFsMv;
    cur.maxSafetyPressureBar = safety;
    if (isfinite(upd.emaAlpha)) {
        cur.emaAlpha = constrain(upd.emaAlpha, 0.01f, 1.0f);
    }
    const float maxOpenWireMv = (cur.sensorZeroMv > 70.0f) ? (cur.sensorZeroMv - 20.0f) : 50.0f;
    if (isfinite(upd.minSensorMv)) {
        cur.minSensorMv = constrain(upd.minSensorMv, 50.0f, maxOpenWireMv);
    } else if (!isfinite(cur.minSensorMv) || cur.minSensorMv < 50.0f || cur.minSensorMv > maxOpenWireMv) {
        cur.minSensorMv = (200.0f / 1.5f) <= maxOpenWireMv ? (200.0f / 1.5f) : maxOpenWireMv;
    }
    if (calChanged) {
        _filterPrimed = false;
    }
    _pendingCfgStatus.store(2U, std::memory_order_release);
}

void PressureSensor::commitPendingZeroCal(bool allowCommit) {
    // Atomically claim the pending handoff (1=PENDING -> 4=COMMITTING) so Core 0's timeout path
    // can never race or overwrite an in-flight Core 1 commit.
    uint8_t expected = 1U;
    if (!_pendingZeroStatus.compare_exchange_strong(expected, 4U, std::memory_order_acq_rel)) {
        return;
    }
    if (!allowCommit) {
        _pendingZeroStatus.store(3U, std::memory_order_release);
        return;
    }
    const float avgMv = _pendingZeroMv.load(std::memory_order_relaxed);
    SystemConfig& cur = g_config.cfg();
    if (!sbSensorCalValid(avgMv, cur.sensorFsMv, cur.sensorRange, cur.maxSafetyPressureBar)) {
        _pendingZeroStatus.store(3U, std::memory_order_release);
        return;
    }
    cur.sensorZeroMv = avgMv;
    // Keep open-wire threshold strictly below the newly calibrated zero so a previously valid
    // minSensorMv cannot reclassify a healthy resting sensor as open-wire.
    const float maxOpenWireMv = (avgMv > 70.0f) ? (avgMv - 20.0f) : 50.0f;
    if (!isfinite(cur.minSensorMv) || cur.minSensorMv < 50.0f || cur.minSensorMv > maxOpenWireMv) {
        cur.minSensorMv = isfinite(cur.minSensorMv)
                        ? constrain(cur.minSensorMv, 50.0f, maxOpenWireMv)
                        : ((200.0f / 1.5f) <= maxOpenWireMv ? (200.0f / 1.5f) : maxOpenWireMv);
    }
    _filterPrimed = false;
    _pendingZeroStatus.store(2U, std::memory_order_release);
}

bool PressureSensor::calibrateZero(uint8_t n) {
    if (_source == PressureSource::NONE) {
        SB_LOGE("Zero calibration impossible: no pressure source");
        strlcpy(_calMsg, "no pressure source", sizeof(_calMsg));
        _calState.store(CalState::FAILED, std::memory_order_release);
        return false;
    }
    if (_simEnabled || g_brew.simulationMode()) {
        strlcpy(_calMsg, "simulation active", sizeof(_calMsg));
        _calState.store(CalState::FAILED, std::memory_order_release);
        SB_LOGW("Zero calibration rejected: simulation mode is active");
        return false;
    }
    if (g_brew.state() != BrewState::IDLE || g_psm.acPowerPresent() || g_ota.isBusy()) {
        strlcpy(_calMsg, "machine busy or pump active", sizeof(_calMsg));
        _calState.store(CalState::FAILED, std::memory_order_release);
        SB_LOGW("Zero calibration rejected: machine not idle, mains AC active, or OTA busy");
        return false;
    }
    if (n < 8)   n = 8;
    if (n > 200) n = 200;

    // Ensure RUNNING state is held under _calMux (handles direct calls as well as startZeroCalibration).
    portENTER_CRITICAL(&_calMux);
    if (_configEditActive) {
        portEXIT_CRITICAL(&_calMux);
        strlcpy(_calMsg, "config update in progress", sizeof(_calMsg));
        _calState.store(CalState::FAILED, std::memory_order_release);
        return false;
    }
    _calState.store(CalState::RUNNING, std::memory_order_release);
    portEXIT_CRITICAL(&_calMux);
    strlcpy(_calMsg, "calibrating", sizeof(_calMsg));

    // Consume samples published by Core 1's 100 Hz control loop rather than calling serviceFast()
    // from Core 0, avoiding concurrent ADC1/state mutations across cores.
    double sum = 0.0;
    uint32_t got = 0;
    uint32_t lastSeq = _rawSampleCount.load(std::memory_order_acquire);
    const uint32_t startMs = millis();
    const uint32_t maxWaitMs = (uint32_t)n * 40UL + 1000UL;
    while (got < n) {
        esp_task_wdt_reset();
        if (isCommFault()) {
            strlcpy(_calMsg, "sensor comm fault", sizeof(_calMsg));
            _calState.store(CalState::FAILED, std::memory_order_release);
            SB_LOGE("Zero calibration aborted: ADS1115 I2C comm fault");
            return false;
        }
        if (g_brew.state() != BrewState::IDLE || g_psm.acPowerPresent() ||
            _simEnabled || g_brew.simulationMode() || g_ota.isBusy()) {
            strlcpy(_calMsg, "aborted: machine busy or AC active", sizeof(_calMsg));
            _calState.store(CalState::FAILED, std::memory_order_release);
            SB_LOGW("Zero calibration aborted: machine state changed, AC appeared, SIM or OTA started");
            return false;
        }
        const uint32_t seq = _rawSampleCount.load(std::memory_order_acquire);
        if (seq != lastSeq) {
            lastSeq = seq;
            sum += _lastMvAtomic.load(std::memory_order_relaxed);
            got++;
        } else {
            if ((uint32_t)(millis() - startMs) > maxWaitMs) break;
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
    if (got < 8) {
        strlcpy(_calMsg, "no fresh samples", sizeof(_calMsg));
        _calState.store(CalState::FAILED, std::memory_order_release);
        return false;
    }

    const float avgMv = (float)(sum / (double)got);
    const SystemConfig& cur = g_config.cfg();
    if (!sbSensorCalValid(avgMv, cur.sensorFsMv, cur.sensorRange, cur.maxSafetyPressureBar)) {
        snprintf(_calMsg, sizeof(_calMsg), "out of range (%.1f mV)", avgMv);
        _calState.store(CalState::FAILED, std::memory_order_release);
        SB_LOGE("Zero-pressure calibration rejected: %.1f mV outside hardware bounds [%.0f..%.0f mV] "
                "or invalid span (fs=%.1f mV)",
                avgMv, SB_SENSOR_ZERO_MIN_MV, SB_SENSOR_ZERO_MAX_MV, cur.sensorFsMv);
        return false;
    }
    const float oldZero = cur.sensorZeroMv;

    // Commit live config update exclusively through Core 1's control tick so it can never race
    // a concurrent brew start or pressure conversion.
    _pendingZeroMv.store(avgMv, std::memory_order_relaxed);
    _pendingZeroStatus.store(1U, std::memory_order_release);
    const uint32_t commitStartMs = millis();
    uint8_t status = 1U;
    while (((status = _pendingZeroStatus.load(std::memory_order_acquire)) == 1U || status == 4U) &&
           (uint32_t)(millis() - commitStartMs) < 300UL) {
        esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    if (status == 1U) {
        // Atomic cancellation: only cancel if Core 1 has not already claimed (1 -> 4).
        uint8_t expected = 1U;
        if (_pendingZeroStatus.compare_exchange_strong(expected, 0U, std::memory_order_acq_rel)) {
            status = 0U;
        } else {
            while ((status = _pendingZeroStatus.load(std::memory_order_acquire)) == 4U) {
                esp_task_wdt_reset();
                vTaskDelay(pdMS_TO_TICKS(1));
            }
            _pendingZeroStatus.store(0U, std::memory_order_release);
        }
    } else {
        while (status == 4U) {
            esp_task_wdt_reset();
            vTaskDelay(pdMS_TO_TICKS(1));
            status = _pendingZeroStatus.load(std::memory_order_acquire);
        }
        _pendingZeroStatus.store(0U, std::memory_order_release);
    }

    if (status != 2U) {
        strlcpy(_calMsg, "commit rejected (machine busy)", sizeof(_calMsg));
        _calState.store(CalState::FAILED, std::memory_order_release);
        SB_LOGW("Zero calibration commit rejected by control task (status=%u)", (unsigned)status);
        return false;
    }

    g_config.save();

    snprintf(_calMsg, sizeof(_calMsg), "%.1f mV", avgMv);
    _calState.store(CalState::SUCCESS, std::memory_order_release);

    SB_LOGI("Zero-pressure calibration: averaged %u samples -> %.2f mV (was %.2f mV) = 0.00 bar",
            got, avgMv, oldZero);
    return true;
}

bool PressureSensor::startZeroCalibration(uint8_t n) {
    if (_simEnabled || g_brew.simulationMode() ||
        g_brew.state() != BrewState::IDLE || g_psm.acPowerPresent() || g_ota.isBusy()) {
        SB_LOGW("Zero calibration refused: machine not idle, AC active, SIM or OTA busy");
        return false;
    }
    portENTER_CRITICAL(&_calMux);
    if (_configEditActive) {
        portEXIT_CRITICAL(&_calMux);
        SB_LOGW("Zero calibration refused: configuration update in progress");
        return false;
    }
    if (_calState.load(std::memory_order_acquire) == CalState::RUNNING) {
        portEXIT_CRITICAL(&_calMux);
        SB_LOGW("Zero calibration already running");
        return false;
    }
    _calState.store(CalState::RUNNING, std::memory_order_release);
    portEXIT_CRITICAL(&_calMux);
    strlcpy(_calMsg, "running", sizeof(_calMsg));

    BaseType_t ret = xTaskCreatePinnedToCore([](void* arg) {
        uint32_t count = (uint32_t)(uintptr_t)arg;
        esp_task_wdt_add(NULL);
        g_pressure.calibrateZero((uint8_t)count);
        esp_task_wdt_delete(NULL);
        vTaskDelete(NULL);
    }, "cal_zero", 4096, (void*)(uintptr_t)n, 1, nullptr, 0);

    if (ret != pdPASS) {
        strlcpy(_calMsg, "task spawn failed", sizeof(_calMsg));
        _calState.store(CalState::FAILED, std::memory_order_release);
        return false;
    }
    return true;
}

PressureSensor g_pressure;