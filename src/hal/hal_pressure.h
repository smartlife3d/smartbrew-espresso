// =================================================================================================
//  hal_pressure.h - Pressure acquisition with internal-ADC1 and optional ADS1115 support,
//                    100 Hz decimation and EMA filtering.  docs/Hardware.md and docs/Architecture.md.
//
//  Signal chain (docs/Hardware.md):
//      transducer 0.5 - 4.5 V  ->[ R_TOP 10k / R_BOT 20k, 1/1.5 ]  ->  0.333 - 3.000 V
//      -> ADS1115 AIN0 (GAIN_ONE, +/-4.096 V FSR)  and/or  -> GPIO1 ADC1_CH0
//
//  Conversion (docs/Architecture.md):
//      P_bar = max(0, (V_sensor_mV - V_zero_mV) / (V_fs_mV - V_zero_mV) * P_fs)
// =================================================================================================
#pragma once

#include <Arduino.h>
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include "config_schema.h"

enum class PressureSource : uint8_t {
    NONE = 0,
    ADS1115,
    ADC1_INTERNAL,
    SIMULATED
};

enum class CalState : uint8_t {
    IDLE = 0,
    RUNNING,
    SUCCESS,
    FAILED
};

// Staged pressure-related configuration update committed atomically on Core 1 while IDLE.
struct PressureConfigUpdate {
    uint8_t sensorRange          = SENSOR_1_2MPA;
    float   sensorZeroMv         = 0.0f;
    float   sensorFsMv           = 0.0f;
    float   emaAlpha             = 0.25f;
    float   maxSafetyPressureBar = 0.0f;
    float   minSensorMv          = 0.0f;
};

class PressureSensor {
public:
    void begin();

    // Called from the 100 Hz control task (Core 1). For ADS1115 this reads the conversion register;
    // for ADC1 it performs oversampled analogReadMilliVolts.
    void serviceFast();

    // Called from the 100 Hz control loop. Decimates everything accumulated since the previous
    // call, converts to bar and applies the EMA (docs/Architecture.md). Returns the filtered bar value.
    float sampleBar();

    // Latest filtered value without advancing the filter (for UI / telemetry).
    float lastBar() const   { return _filteredBar; }
    float rawBar() const     { return _lastRawBar; }
    float lastMv() const     { return _lastMvAtomic.load(std::memory_order_relaxed); }       // ADC-node millivolts
    uint32_t fresh() const   { return _rawSampleCount.load(std::memory_order_relaxed); }

    PressureSource source() const { return _source; }
    const char*    sourceName() const;
    bool           adsPresent() const { return _source == PressureSource::ADS1115; }
    bool           isCommFault() const {
        return !_simEnabled && _source == PressureSource::ADS1115 &&
               _adsFault.load(std::memory_order_relaxed);
    }
    bool           isOverRange() const { return !_simEnabled && !isCommFault() && lastMv() > SB_SENSOR_OVERRANGE_MV; }
    bool           isOpenWire() const  { return !_simEnabled && (isCommFault() || lastMv() < g_config.cfg().minSensorMv); }

    // ---- software-only test injection (docs/Testing.md, Stage 3) --------------------------
    void setSimulator(bool enable);
    bool simulator() const  { return _simEnabled; }
    bool setSimBar(float bar);   // drives the "measured" reading only while controller SIM is active

    // ---- calibration --------------------------------------------------------------------------
    // Averages `n` samples taken at atmospheric pressure and commits the node voltage as zero bar
    // through Core 1 (commitPendingZeroCal) so live config is never mutated asynchronously mid-shot.
    bool calibrateZero(uint8_t n = 60);
    bool startZeroCalibration(uint8_t n = 60);
    void commitPendingZeroCal(bool allowCommit);
    // Staged pressure-configuration commit on Core 1 so POST /api/v1/config can never race
    // brew admission or live pressure conversion. Caller must hold tryLockForConfigUpdate().
    bool applyPressureConfigSync(const PressureConfigUpdate& upd, uint32_t timeoutMs = 300);
    void commitPendingConfigUpdate(bool allowCommit);
    // Mutual exclusion between live pressure-config edits (POST /api/v1/config) and zero calibration.
    bool tryLockForConfigUpdate();
    void unlockAfterConfigUpdate();
    void requestFilterReprime() { _reprimeRequested.store(true, std::memory_order_release); }
    bool isCalibrating() const { return _calState.load(std::memory_order_acquire) == CalState::RUNNING; }
    CalState calState() const { return _calState.load(std::memory_order_acquire); }
    const char* calMessage() const { return _calMsg; }

    // Convert a raw ADC reading to bar using the live config.
    float mvToBar(float nodeMv) const;
    float barToMv(float bar) const;

private:
    bool probeAds1115();
    bool configureAdsForFastReads();
    float readAdsRawMv();
    float readAdc1Mv();

    PressureSource _source = PressureSource::NONE;

    // --- ADS1115 --------------------------------------------------------------------------------
    static constexpr uint8_t  ADS_FAIL_LIMIT     = 8;     // ~80 ms at 100 Hz
    static constexpr uint32_t ADS_TIMEOUT_MS     = 80UL;  // elapsed-time ceiling even if I2C stalls
    static constexpr uint16_t ADS_I2C_TIMEOUT_MS = 10U;   // bound per-transaction Wire timeout
    bool     _adsOk            = false;
    uint8_t  _adsAddr          = 0x48;
    uint8_t  _adsConsecFails   = 0;
    bool     _adsLastGoodValid = false;
    uint32_t _adsLastGoodMs    = 0;
    std::atomic<bool> _adsFault{false};
    uint16_t _adsConfig    = 0x42E0;   // MUX=100(AIN0-GND), PGA=001(+/-4.096V), MODE=0(continuous), DR=111
    // GAIN_ONE (PGA=001): +/-4.096 V. The signed 16-bit result has 32768 codes per side, so one
    // code is 4096 mV / 32768 = 0.125 mV (ADS1115 datasheet, FSR table). Dividing the full
    // 8.192 V span by 32768 instead would double every reading.
    float    _adsMvPerCode = 4096.0f / 32768.0f;   // 0.125 mV/LSB

    // --- decimation accumulator ----------------------------------------------------------------
    double   _accumMv      = 0.0;
    std::atomic<uint32_t> _rawSampleCount{0};
    float    _lastRawBar   = 0.0f;
    float    _lastMv       = 0.0f;
    std::atomic<float>    _lastMvAtomic{0.0f};

    // --- filtering -----------------------------------------------------------------------------
    float    _filteredBar  = 0.0f;
    bool     _filterPrimed = false;
    std::atomic<bool> _reprimeRequested{false};

    // --- simulator -----------------------------------------------------------------------------
    volatile bool _simEnabled = false;
    volatile float _simBar    = 0.0f;
    volatile float _simNoise  = 0.0f;

    uint32_t _sampleWindowRaw = 0;   // diagnostics

    // --- calibration & concurrency -------------------------------------------------------------
    mutable portMUX_TYPE  _calMux = portMUX_INITIALIZER_UNLOCKED;
    bool                  _configEditActive = false;
    std::atomic<CalState> _calState{CalState::IDLE};
    std::atomic<float>    _pendingZeroMv{0.0f};
    std::atomic<uint8_t>  _pendingZeroStatus{0};   // 0=none, 1=pending, 2=applied, 3=rejected, 4=committing
    PressureConfigUpdate  _pendingCfg{};
    std::atomic<uint8_t>  _pendingCfgStatus{0};    // 0=none, 1=pending, 2=applied, 3=rejected, 4=committing
    char                  _calMsg[64] = {0};
    SemaphoreHandle_t     _i2cMutex = nullptr;
};

extern PressureSensor g_pressure;