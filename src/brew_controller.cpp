// =================================================================================================
//  brew_controller.cpp - Single-owner brew controller implementation
// =================================================================================================

#include "brew_controller.h"

#include "hal/hal_psm.h"
#include "hal/hal_pressure.h"
#include "hal/hal_button.h"
#include "control/pid_controller.h"
#include "control/profile_engine.h"
#include "control/shot_history.h"
#include "control/shot_tail.h"
#include "scale/scale_manager.h"
#include "network/ota_service.h"
#include "logger.h"

#include <ArduinoJson.h>
#include <LittleFS.h>
#include <esp_timer.h>
#include <memory>
#include <new>

// Mains gap that ends a running shot or flush (see the tick). 300 ms = 15 half-cycles at 50 Hz,
// short enough that a button release still feels immediate.
#ifndef SB_AC_LOSS_STOP_MS
#define SB_AC_LOSS_STOP_MS 300UL
#endif
namespace {
// How often the passthrough open-wire notice may be written to the log. The condition is usually
// permanent (no transducer fitted), so repeating it every control tick would drown the log.
constexpr uint32_t OPEN_WIRE_WARN_INTERVAL_MS = 60000UL;
// How long the signal must be good before the notice is considered over. An unconnected input
// floats across the open-wire threshold, so a single good sample proves nothing.
constexpr uint32_t OPEN_WIRE_CLEAR_MS = 5000UL;
// ---- startup pressure blanking (see BrewController::_pBlankActive) -----------------------------
// The control path reads 0 bar from the moment the shot reaches BREWING until the transducer falls
// below the release level, begins rising after an initial vent window, or for this long at most.
constexpr float    SB_PBLANK_RELEASE_BAR  = 0.5f;
constexpr uint32_t SB_PBLANK_MIN_VENT_MS  = 200UL;
constexpr uint32_t SB_PBLANK_MAX_MS       = 600UL;
// Minimum time a non-latched FAULT stays visible before auto-clearing once AC is gone.
constexpr uint32_t FAULT_AUTO_CLEAR_MS    = 1000UL;
constexpr uint32_t FAULT_BTN_HOLD_MS      = 5000UL;

// ---- pre-brew gate ------------------------------------------------------------------------------
// The settle delay between "every hardware check passed" and "the brew actually starts". It gives
// the scale a moment to settle at zero and lets the operator see the pending start on the display
// before water moves.
constexpr uint32_t PREPARE_SETTLE_MS = 500UL;
// How long the controller waits for the scale to produce a fresh reading that confirms the tare.
constexpr uint32_t PREPARE_TARE_TIMEOUT_MS = 2000UL;
// How close to zero the net weight has to be for the tare to count as confirmed. Real scales sit
// within a few tenths of a gram after a tare, so this is generous enough not to trip on jitter.
constexpr float PREPARE_TARE_TOLERANCE_G = 1.0f;
// How many times the tare is attempted before the start is refused outright.
constexpr uint8_t PREPARE_TARE_MAX_ATTEMPTS = 2;
// How long a faulty pressure transducer must stay faulty before the start is refused. A single
// noisy sample must not block a brew, so the condition has to persist before it is believed.
constexpr uint32_t PREPARE_SENSOR_CONFIRM_MS = 200;
}  // namespace

const char* brewStateName(BrewState s) {
    switch (s) {
        case BrewState::IDLE:      return "IDLE";
        case BrewState::PREPARING: return "PREPARING";
        case BrewState::STARTING:  return "STARTING";
        case BrewState::BREWING:   return "BREWING";
        case BrewState::FLUSHING:  return "FLUSHING";
        case BrewState::STOPPING:  return "STOPPING";
        case BrewState::FAULT:     return "FAULT";
    }
    return "IDLE";
}

const char* pumpOwnerName(PumpOwner o) {
    switch (o) {
        case PumpOwner::PASSIVE:  return "PASSIVE";
        case PumpOwner::PROFILE:  return "PROFILE";
        case PumpOwner::STOPPING: return "STOPPING";
        case PumpOwner::FAULT:    return "FAULT";
    }
    return "PASSIVE";
}

PumpOwner BrewController::pumpOwner() const {
    switch (_state) {
        case BrewState::IDLE:
            return g_pid.isManual() ? PumpOwner::PROFILE : PumpOwner::PASSIVE;
        case BrewState::PREPARING:
            // The machine has not been asked to pump yet - the controller still only observes.
            return PumpOwner::PASSIVE;
        case BrewState::STARTING:
        case BrewState::BREWING:
        case BrewState::FLUSHING:
            return PumpOwner::PROFILE;
        case BrewState::STOPPING:
            return PumpOwner::STOPPING;
        case BrewState::FAULT:
            return PumpOwner::FAULT;
    }
    return PumpOwner::PASSIVE;
}

void BrewController::begin() {
    if (!_cmdQueue)   _cmdQueue   = xQueueCreate(16, sizeof(BrewCommand));
    if (!_eventQueue) _eventQueue = xQueueCreate(16, sizeof(BrewEvent));

    _state = BrewState::IDLE;
    _faults.store(FAULT_NONE, std::memory_order_release);
    _bootMs = millis();
    _lastTickMs = millis();
    _idleAcActive = false;
    _idleAcSinceMs = 0;
    _idleStartMs = 0;
    g_psm.setMode(PsmMode::PASSIVE);
    SB_LOGI("Brew controller initialized in %s (single-owner model, 100%% passthrough)", brewStateName(_state));
}

void BrewController::reset() {
    BrewCommand cmd{CmdType::RESET};
    xQueueSend(_cmdQueue, &cmd, 0);
}

void BrewController::clearFaults() {
    BrewCommand cmd{CmdType::CLEAR_FAULTS};
    xQueueSend(_cmdQueue, &cmd, 0);
}

void BrewController::setSimulationMode(bool enable) {
    if (_cmdQueue) {
        BrewCommand cmd{CmdType::SET_SIM, enable ? 1.0f : 0.0f};
        if (xQueueSend(_cmdQueue, &cmd, 0) != pdTRUE) {
            SB_LOGW("Command queue full - SET_SIM dropped");
            return;
        }
    } else {
        if (_state != BrewState::IDLE || g_ota.isBusy() || g_pressure.isCalibrating()) {
            SB_LOGW("SET_SIM refused: machine busy, OTA active, or calibrating");
            return;
        }
        if (enable && (_faults.load(std::memory_order_acquire) != FAULT_NONE || g_psm.acPowerPresent())) {
            SB_LOGW("SET_SIM(true) refused: faulted or mains AC active");
            return;
        }
        if (enable) {
            g_psm.forceGateOff();
            _simMode.store(true, std::memory_order_release);
            g_pressure.setSimulator(true);
        } else {
            _simMode.store(false, std::memory_order_release);
            _simWeightOverride.store(false, std::memory_order_release);
            _simWeightG = 0.0f;
            _simPressOverride = false;
            _simPressBar = 0.0f;
            g_pressure.setSimulator(false);
            g_psm.releaseGate();
            if (!g_pid.isManual()) {
                g_psm.setMode(PsmMode::PASSIVE);
            }
        }
    }
    SB_LOGI("Controller simulation mode -> %s", enable ? "ENABLED" : "DISABLED");
}

bool BrewController::setSimWeight(float g) {
    if (!_simMode.load(std::memory_order_acquire) || g_ota.isBusy() || !isfinite(g) || g < 0.0f) {
        SB_LOGW("Simulated weight injection refused: controller simulation not active");
        return false;
    }
    if (!_cmdQueue) return false;
    BrewCommand cmd{CmdType::SET_SIM_WEIGHT, g};
    return xQueueSend(_cmdQueue, &cmd, 0) == pdTRUE;
}

void BrewController::clearSimWeight() {
    if (!_cmdQueue) return;
    BrewCommand cmd{CmdType::CLEAR_SIM_WEIGHT};
    xQueueSend(_cmdQueue, &cmd, 0);
}

bool BrewController::setSimPressure(float bar) {
    if (!_simMode.load(std::memory_order_acquire) || g_ota.isBusy() || !isfinite(bar)) {
        SB_LOGW("Simulated pressure injection refused: controller simulation not active");
        return false;
    }
    if (!_cmdQueue) return false;
    const float clamped = bar < 0.0f ? 0.0f : bar;
    BrewCommand cmd{CmdType::SET_SIM_PRESSURE, clamped};
    return xQueueSend(_cmdQueue, &cmd, 0) == pdTRUE;
}

void BrewController::clearSimPressure() {
    if (!_cmdQueue) return;
    BrewCommand cmd{CmdType::CLEAR_SIM_PRESSURE};
    xQueueSend(_cmdQueue, &cmd, 0);
}

bool BrewController::requestArm() {
    if (g_ota.isBusy()) return false;
    const BrewState st = _state.load(std::memory_order_acquire);
    if (st != BrewState::IDLE && st != BrewState::FAULT) return false;
    if (!_cmdQueue) return false;
    BrewCommand cmd{CmdType::ARM};
    return xQueueSend(_cmdQueue, &cmd, 0) == pdTRUE;
}

bool BrewController::acquireOtaMaintenance(uint32_t timeoutMs) {
    uint8_t expected = 0U;
    if (!_otaMaintReq.compare_exchange_strong(expected, 1U, std::memory_order_acq_rel)) {
        return false;
    }
    const uint32_t startMs = millis();
    uint8_t st = 1U;
    while ((st = _otaMaintReq.load(std::memory_order_acquire)) == 1U &&
           (uint32_t)(millis() - startMs) < timeoutMs) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    if (st == 2U) {
        _otaMaintReq.store(0U, std::memory_order_release);
        return true;
    }
    // Atomically cancel if Core 1 has not yet claimed the request.
    expected = 1U;
    if (_otaMaintReq.compare_exchange_strong(expected, 0U, std::memory_order_acq_rel)) {
        return false;
    }
    while ((st = _otaMaintReq.load(std::memory_order_acquire)) == 4U) {
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    _otaMaintReq.store(0U, std::memory_order_release);
    if (st == 2U) {
        // Core 1 granted right at timeout expiry: cleanly release so Core 1 is not left wedged.
        releaseOtaMaintenance(true);
    }
    return false;
}

void BrewController::releaseOtaMaintenance(bool rearmHardware) {
    _otaReleaseRearm.store(rearmHardware, std::memory_order_release);
    _otaReleasePending.store(true, std::memory_order_release);
    const uint32_t startMs = millis();
    // Core 1 ticks every 10 ms but has been seen stalling 150-180 ms while flash is busy, so wait
    // long enough to cover that. If it still has not run, the request stays pending and Core 1
    // processes it on its next tick (the self-heal in tick() also covers a lost request).
    while (_otaReleasePending.load(std::memory_order_acquire) &&
           (uint32_t)(millis() - startMs) < 1000UL) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    if (_otaReleasePending.load(std::memory_order_acquire)) {
        SB_LOGW("OTA maintenance release not yet processed by Core 1 after 1 s - left pending");
    }
}

void BrewController::notifyOtaEnded() {
    releaseOtaMaintenance(false);
}

bool BrewController::canReleaseSafetyHolds(uint32_t now) const {
    // Require live ZC monitoring (acObservationValid) AND sustained observed AC absence so
    // disarming / rearming can never fabricate apparent AC absence to clear a safety hold.
    const bool acGoneSustained = g_psm.acObservationValid() && !g_psm.acPowerPresent() &&
                                 _acLostSinceValid &&
                                 (uint32_t)(now - _acLostSinceMs) >= SB_AC_LOSS_STOP_MS;
    if (_failedStopHold && !acGoneSustained) {
        return false;
    }
    if (_passthroughHold) {
        if (!acGoneSustained) return false;
        if (g_pressure.isOverRange() || g_pressure.lastBar() >= g_config.safetyPressureBar()) {
            return false;
        }
    }
    return true;
}

void BrewController::emitProfileActivated(const char* id) {
    if (!id || !*id) return;
    // Coalesce all profile activation persistence through one authoritative Core 1 -> Core 0 slot
    // so rapid switches or a full _eventQueue can never persist an obsolete profile out of order.
    portENTER_CRITICAL(&_extStopMux);
    strlcpy(_profilePersistId, id, sizeof(_profilePersistId));
    _profilePersistPending.store(true, std::memory_order_release);
    portEXIT_CRITICAL(&_extStopMux);
}

bool BrewController::requestStart(char* errBuf, size_t errBufLen) {
    if (g_ota.isBusy()) {
        if (errBuf && errBufLen > 0) snprintf(errBuf, errBufLen, "OTA update in progress");
        return false;
    }
    if (g_pressure.isCalibrating()) {
        if (errBuf && errBufLen > 0) snprintf(errBuf, errBufLen, "zero calibration in progress");
        return false;
    }
    if (_state != BrewState::IDLE) {
        if (errBuf && errBufLen > 0) snprintf(errBuf, errBufLen, "machine not idle (%s)", brewStateName(_state));
        return false;
    }
    if (!_simMode && g_psm.acPowerPresent()) {
        if (errBuf && errBufLen > 0) snprintf(errBuf, errBufLen, "machine pump active (autofill or manual)");
        return false;
    }
    if (!g_profile.loaded()) {
        if (errBuf && errBufLen > 0) snprintf(errBuf, errBufLen, "no profile loaded");
        return false;
    }
    if (!_cmdQueue) return false;
    BrewCommand cmd{CmdType::START};
    return xQueueSend(_cmdQueue, &cmd, 0) == pdTRUE;
}

bool BrewController::requestStop(const char* reason) {
    // A4: Allow STOP in BREWING, STARTING, and in IDLE if machine pump is active (or in sim mode)
    if (_state == BrewState::STOPPING) {
        return false;
    }
    if (!_simMode && _state == BrewState::IDLE && !g_psm.acPowerPresent()) {
        return false;
    }
    if (!_cmdQueue) return false;
    BrewCommand cmd{CmdType::STOP};
    if (reason) strlcpy(cmd.strArg, reason, sizeof(cmd.strArg));
    if (xQueueSend(_cmdQueue, &cmd, 0) == pdTRUE) {
        return true;
    }
    // Queue full: latch stop via priority flag so Core 1 never drops a stop request.
    portENTER_CRITICAL(&_extStopMux);
    strlcpy(_extStopReason, (reason && *reason) ? reason : "stop command", sizeof(_extStopReason));
    portEXIT_CRITICAL(&_extStopMux);
    _extStopPending.store(true, std::memory_order_release);
    SB_LOGW("Command queue full - STOP latched via priority flag");
    return true;
}

bool BrewController::requestFlush(float seconds, char* errBuf, size_t errBufLen) {
    if (g_ota.isBusy()) {
        if (errBuf && errBufLen > 0) snprintf(errBuf, errBufLen, "OTA update in progress");
        return false;
    }
    if (g_pressure.isCalibrating()) {
        if (errBuf && errBufLen > 0) snprintf(errBuf, errBufLen, "zero calibration in progress");
        return false;
    }
    if (!_simMode && (!g_psm.isArmed() || !g_button.isArmed())) {
        if (errBuf && errBufLen > 0) snprintf(errBuf, errBufLen, "power stage or button disarmed");
        return false;
    }
    if (_state != BrewState::IDLE && _state != BrewState::PREPARING) {
        if (errBuf && errBufLen > 0) snprintf(errBuf, errBufLen, "machine busy (%s)", brewStateName(_state));
        return false;
    }
    if (!_simMode && g_psm.acPowerPresent()) {
        if (errBuf && errBufLen > 0) snprintf(errBuf, errBufLen, "machine pump active (autofill or manual)");
        return false;
    }
    if (seconds < 1.0f)   seconds = 1.0f;
    if (seconds > 60.0f)  seconds = 60.0f;
    if (!_cmdQueue) return false;
    BrewCommand cmd{CmdType::FLUSH, seconds};
    return xQueueSend(_cmdQueue, &cmd, 0) == pdTRUE;
}

bool BrewController::requestTare(char* errBuf, size_t errBufLen) {
    const BrewState st = _state.load(std::memory_order_acquire);
    if (st != BrewState::IDLE && st != BrewState::PREPARING) {
        if (errBuf && errBufLen > 0) snprintf(errBuf, errBufLen, "machine busy (%s)", brewStateName(st));
        return false;
    }
    if (!_cmdQueue) return false;
    BrewCommand cmd{CmdType::TARE};
    return xQueueSend(_cmdQueue, &cmd, 0) == pdTRUE;
}

bool BrewController::requestNextPhase() {
    BrewCommand cmd{CmdType::NEXT_PHASE};
    return xQueueSend(_cmdQueue, &cmd, 0) == pdTRUE;
}

bool BrewController::setPressureOverride(float bar) {
    BrewCommand cmd{CmdType::OVERRIDE_PRESSURE, bar};
    return xQueueSend(_cmdQueue, &cmd, 0) == pdTRUE;
}

bool BrewController::clearPressureOverride() {
    BrewCommand cmd{CmdType::CLEAR_OVERRIDE};
    return xQueueSend(_cmdQueue, &cmd, 0) == pdTRUE;
}

bool BrewController::setManualPower(float pct) {
    BrewCommand cmd{CmdType::MANUAL_POWER, pct};
    return xQueueSend(_cmdQueue, &cmd, 0) == pdTRUE;
}

bool BrewController::clearManualPower() {
    BrewCommand cmd{CmdType::CLEAR_MANUAL};
    return xQueueSend(_cmdQueue, &cmd, 0) == pdTRUE;
}

bool BrewController::loadProfile(const char* id) {
    if (!id || !*id) return false;
    BrewCommand cmd{CmdType::LOAD_PROFILE};
    strlcpy(cmd.strArg, id, sizeof(cmd.strArg));
    return xQueueSend(_cmdQueue, &cmd, 0) == pdTRUE;
}

void BrewController::setFault(uint32_t bit, const char* why) {
    const uint32_t prev = _faults.fetch_or(bit, std::memory_order_acq_rel);
    if (prev & bit) return;
    const uint32_t cur = prev | bit;
    SB_LOGE("FAULT 0x%04X set: %s", (unsigned)bit, why);
    if (_eventQueue) {
        BrewEvent evt{EventType::FAULT_SET, _state.load(std::memory_order_relaxed), cur, 0, _peakBar, 0.0f, ""};
        strlcpy(evt.reason, why ? why : "fault", sizeof(evt.reason));
        xQueueSend(_eventQueue, &evt, 0);
    }
}

// -------------------------------------------------------------------------------------------------
// Passthrough safety hold
//
// The ESP32 is not driving the pump here - the machine is (boiler autofill or the physical brew
// switch). Most interlocks therefore only report, because the machine's own logic board owns the
// pump and the ESP32 must not fight it. A measured over-pressure or a saturated sensor node is
// different: those are genuine faults (dead-head, stuck valve, shorted transducer) and the pump
// must stop.
//
// The hold is LATCHED. Releasing it as soon as the reading dips would make the gate chatter on
// and off at the interlock threshold, re-running a dead-headed pump every cycle. It is released
// when the machine drops the AC (the FAULT -> IDLE path) or when the operator clears the fault
// and the condition is genuinely gone.
// -------------------------------------------------------------------------------------------------
void BrewController::engagePassthroughHold(uint32_t faultBit, const char* why) {
    if (_passthroughHold) return;
    // Cut the gate FIRST before logging or queuing events.
    g_psm.forceGateOff();
    _passthroughHold = true;
    _passthroughHoldFault = faultBit;

    setFault(faultBit, why);

    // The passive-observation window is over: the machine is no longer pumping normally.
    _idleAcActive = false;
    _idleAcSinceMs = 0;
    _shotStopMs = _nowMs ? _nowMs : millis();   // the tick's clock (N1)

    enterState(BrewState::FAULT, why);

    SB_LOGE("PASSTHROUGH SAFETY HOLD: pump gate forced LOW (%s). "
            "It stays closed until the machine releases the AC.", why ? why : "safety condition");
}

void BrewController::enterStopNow(uint32_t now, const char* reason,
                                  uint32_t faultBit, const char* faultWhy) {
    // Safety-triggered stops inhibit the gate BEFORE any fault logging or queue sends,
    // without duplicating forceGateOff().
    if (faultBit != FAULT_NONE) {
        g_psm.forceGateOff();
        setFault(faultBit, faultWhy ? faultWhy : reason);
    }
    if (_state == BrewState::STOPPING) {
        return;
    }
    if (_state == BrewState::PREPARING) {
        // The brew has not started yet: there is nothing to stop on the machine, so
        // cancel the pending start instead of pulsing the machine's stop button.
        abortPreBrew((reason && *reason) ? reason : "cancelled by the operator");
        return;
    }
    if (!_simMode && _state == BrewState::IDLE && !g_psm.acPowerPresent()) {
        return;
    }
    const char* why = (reason && *reason) ? reason : (_simMode ? "simulation stop" : "stop command");
    // 1. Cut water immediately (if not already cut above)
    if (faultBit == FAULT_NONE) {
        g_psm.forceGateOff();
    }
    g_pid.clearManual();
    SB_LOGI("[STOP] Stop requested - %s", why);

    if (!_simMode) {
        // 2. Pulse stop button if machine was active or in IDLE with AC present (A4)
        g_button.requestPulse(ButtonPurpose::STOP);
    }
    if (!_flushingSession) _shotStopMs = now;
    _stopPulseRetried = false;
    enterState(BrewState::STOPPING, why);
}

void BrewController::enterState(BrewState s, const char* why) {
    if (_state == s) {
        if (s == BrewState::IDLE) {
            g_button.cancelPending();
            // Gate release depends only on Core 1's granted _otaMaintOwned (not pending OTA
            // admission g_ota.isBusy()), so a rejected OTA request cannot strand the gate off.
            if (!_otaMaintOwned && !_simMode && !_passthroughHold && !_failedStopHold) {
                g_psm.releaseGate();
                if (!g_pid.isManual()) {
                    g_psm.setMode(PsmMode::PASSIVE);
                }
            }
        }
        return;
    }
    SB_LOGI("State %s -> %s (%s)", brewStateName(_state), brewStateName(s), why);
    if (s == BrewState::STOPPING) {
        _stopRequestMs    = _nowMs;
        _stopRequestValid = true;
        // The pump is about to stop, and the last of the coffee is still draining out of the
        // grouphead. Open the settling window now - while the state still says BREWING, so the
        // window knows this was a real shot and not a rinse.
        //
        // The tick's clock is used, not a fresh millis(): the settling window compares its own
        // timestamps against the ones the updates carry, and two different clocks would let a
        // few milliseconds of skew read as "the window has already expired".
        openWeightSettle(_nowMs);
        // Remember why the shot is ending so the final summary can report it.
        strlcpy(_stopReason, (why && *why) ? why : "stopped", sizeof(_stopReason));
    } else if (s == BrewState::FAULT) {
        _stopRequestValid = false;
        _stopRequestMs    = 0;
        _faultEnteredMs   = _nowMs;
    } else {
        _stopRequestValid = false;
        _stopRequestMs    = 0;
    }
    _state = s;
    if (_state == BrewState::IDLE) {
        _flushingSession = false;
        _flushPending = false;
        g_button.cancelPending(); // A3: cancel any queued pulse when leaving STOPPING
        _passthroughHold = false; // the hold is over once normal gate control resumes
        _passthroughHoldFault = FAULT_NONE;
        _failedStopHold = false;
        _prepActive = false;      // a pending pre-brew start does not survive an idle transition
        _prepTareIssued = false;
        _prepTareVerified = false;
        _prepSensorFaultSinceMs = 0;
        _prepReadyMs = 0;
        _prepLaunchAtMs = 0;
        if (!_otaMaintOwned && !_simMode) {
            g_psm.releaseGate();  // R2-01: clear force-off latch when returning to real IDLE
            if (!g_pid.isManual()) {
                g_psm.setMode(PsmMode::PASSIVE); // A1: passive 100% passthrough
            }
        }
        // Apply a profile activation that was requested while the machine was busy. This is the
        // only place the phase table is ever swapped, and it happens with no shot running.
        if (_pendingProfileId[0]) {
            char want[sizeof(_pendingProfileId)];
            strlcpy(want, _pendingProfileId, sizeof(want));
            _pendingProfileId[0] = '\0';   // clear first: loadById() must not be able to re-enter
            if (g_profile.loadById(want)) {
                SB_LOGI("Deferred profile '%s' loaded on return to IDLE", want);
                emitProfileActivated(want);
            } else {
                SB_LOGW("Deferred profile '%s' failed to load", want);
            }
        }
    } else if (_state == BrewState::STARTING || _state == BrewState::BREWING ||
               _state == BrewState::FLUSHING) {
        if (_simMode || _otaMaintOwned) {
            g_psm.forceGateOff();
        } else {
            g_psm.releaseGate();
        }
        g_psm.setMode(PsmMode::PROFILE);
        if (_state == BrewState::BREWING) {
            _historyDecimate = 0; // R3-08: clean 100 ms alignment from shot start
        }
    } else if (_state == BrewState::PREPARING) {
        // The pre-brew gate only observes: the power stage stays in passive passthrough until the
        // shot is actually launched, so nothing is driven while the checks run.
        g_psm.setMode(PsmMode::PASSIVE);
    } else if (_state == BrewState::STOPPING || _state == BrewState::FAULT) {
        g_psm.setMode(PsmMode::PROFILE); // R2-01: switch out of PASSIVE
        g_psm.forceGateOff();
    }
    if (_eventQueue) {
        BrewEvent evt{EventType::STATE_CHANGED, s, _faults.load(std::memory_order_relaxed), 0, _peakBar, 0.0f, ""};
        strlcpy(evt.reason, why ? why : "", sizeof(evt.reason));
        xQueueSend(_eventQueue, &evt, 0);
    }
}

bool BrewController::pollEvent(BrewEvent& evt) {
    if (_profilePersistPending.load(std::memory_order_acquire)) {
        bool pending = false;
        portENTER_CRITICAL(&_extStopMux);
        if (_profilePersistPending.load(std::memory_order_relaxed)) {
            _profilePersistPending.store(false, std::memory_order_relaxed);
            pending = true;
            evt = BrewEvent{EventType::PROFILE_ACTIVATED, _state.load(std::memory_order_relaxed),
                            _faults.load(std::memory_order_relaxed), 0, _peakBar, 0.0f, ""};
            strlcpy(evt.reason, _profilePersistId, sizeof(evt.reason));
        }
        portEXIT_CRITICAL(&_extStopMux);
        if (pending) return true;
    }
    if (_eventQueue && xQueueReceive(_eventQueue, &evt, 0) == pdTRUE) {
        return true;
    }
    return false;
}

void BrewController::snapshot(Telemetry& out) const {
    out = _telemetryBuf[0];
    uint32_t s1 = 0, s2 = 0;
    int retries = 0;
    do {
        s1 = _telemetrySeq.load(std::memory_order_acquire);
        if ((s1 & 1U) != 0U) {
            if (++retries > 100) break;
            continue;
        }
        out = _telemetryBuf[(s1 >> 1) & 1U];
        std::atomic_thread_fence(std::memory_order_acquire);
        s2 = _telemetrySeq.load(std::memory_order_acquire);
    } while (s1 != s2 && ++retries < 100);
}

// -------------------------------------------------------------------------------------------------
// Binary telemetry frame.
//
// Replaces the ~350 byte JSON object that used to go out at 20 Hz. The layout lives in
// include/telemetry_wire.h and is shared with every WebSocket client. The numeric fields are
// scaled integers that reproduce the decimal places the JSON printed, so a client sees exactly
// the same numbers it saw before.
// -------------------------------------------------------------------------------------------------
bool BrewController::telemetryBin(uint8_t* out, size_t cap, size_t* outLen) {
    if (!out || !outLen || cap < SB_TELEMETRY_MIN_LEN) return false;

    Telemetry t;
    snapshot(t);

    SbTelemetryHead h;
    memset(&h, 0, sizeof(h));
    h.magic   = SB_TELEMETRY_MAGIC;
    h.version = SB_TELEMETRY_VERSION;
    h.seq     = (uint16_t)_frameSeq.fetch_add(1, std::memory_order_relaxed);
    h.t_ms    = t.tMs;

    switch (t.state) {
        case BrewState::IDLE:     h.state = SB_STATE_IDLE;     break;
        // The pre-brew gate rides on the existing STARTING state on the wire: a client that does
        // not know about the gate still sees "the shot is starting", and no client has to learn a
        // new state code to stay compatible.
        case BrewState::PREPARING:
        case BrewState::STARTING: h.state = SB_STATE_STARTING; break;
        case BrewState::BREWING:  h.state = SB_STATE_BREWING;  break;
        case BrewState::FLUSHING: h.state = SB_STATE_FLUSHING; break;
        case BrewState::STOPPING: h.state = SB_STATE_STOPPING; break;
        case BrewState::FAULT:    h.state = SB_STATE_FAULT;    break;
        default:                  h.state = SB_STATE_IDLE;     break;
    }
    h.mode       = (t.psmMode == PsmMode::PROFILE) ? SB_MODE_PROFILE : SB_MODE_PASSIVE;
    switch (t.pumpOwner) {
        case PumpOwner::PASSIVE:  h.pump_owner = SB_OWNER_PASSIVE;  break;
        case PumpOwner::PROFILE:  h.pump_owner = SB_OWNER_PROFILE;  break;
        case PumpOwner::STOPPING: h.pump_owner = SB_OWNER_STOPPING; break;
        case PumpOwner::FAULT:    h.pump_owner = SB_OWNER_FAULT;    break;
        default:                  h.pump_owner = SB_OWNER_PASSIVE;  break;
    }

    h.flags = 0;
    if (t.scaleConn)      h.flags |= SB_FLAG_SCALE_CONNECTED;
    if (t.sensorOpenWarn) h.flags |= SB_FLAG_SENSOR_OPEN;
    if (_simMode)         h.flags |= SB_FLAG_SIMULATION;
    if (t.weightSettling) h.flags |= SB_FLAG_WEIGHT_SETTLING;

    h.phase_idx = t.phaseIdx;
    h.phase_pct = t.phasePct;
    h.psm_pct   = t.psmPct;
    h.scale_bat = t.scaleBat;
    h.ac_hz     = t.acHz;
    h.faults    = t.faults;

    // Scaled integers - same precision the JSON used to print.
    auto clampU16 = [](float v, float maxVal) -> uint16_t {
        if (v < 0.0f) v = 0.0f;
        if (v > maxVal) v = maxVal;
        return (uint16_t)(v + 0.5f);
    };
    auto clampI16 = [](float v) -> int16_t {
        if (v < -32767.0f) v = -32767.0f;
        if (v > 32767.0f)  v = 32767.0f;
        return (int16_t)(v >= 0.0f ? v + 0.5f : v - 0.5f);
    };
    h.p_bar       = clampU16(t.pBar * 100.0f, 65535.0f);          // 0.01 bar
    h.p_target    = clampU16(t.pTarget * 100.0f, 65535.0f);       // 0.01 of the phase unit
    h.flow_virt   = clampU16(t.flowVirt * 100.0f, 65535.0f);      // centi-ml/s
    h.flow_weight = clampI16(t.flowWeight * 100.0f);              // centi-g/s
    h.weight_g    = clampI16(t.weightG * 10.0f);                  // deci-gram, signed
    h.duty_ff     = clampI16(g_pid.feedForward(t.pTarget) * 10.0f);  // deci-%
    h.flow_slope  = clampI16(g_scale.slopeGs() * 100.0f);         // centi-g/s

    memcpy(out, &h, sizeof(h));
    size_t off = sizeof(h);

    // The three strings are stored length-prefixed, so nothing is ever truncated. The profile id
    // matters most: the dashboard uses it to ask the controller for the active profile, and a
    // truncated id used to make the two ends chase each other across two different names.
    const char* phaseName = t.phaseName[0] ? t.phaseName : "-";
    const char* scaleName = g_scale.deviceName();
    const char* profileId = t.profileId[0] ? t.profileId : "default";

    off += sbTelemetryPutString(out + off, cap - off, phaseName, SB_TELEMETRY_MAX_PHASE_NAME);
    off += sbTelemetryPutString(out + off, cap - off, scaleName, SB_TELEMETRY_MAX_SCALE_NAME);
    off += sbTelemetryPutString(out + off, cap - off, profileId,  SB_TELEMETRY_MAX_PROFILE_ID);
    if (off + 1 > cap) return false;

    out[off] = sbCrc8Atm(out, off);
    *outLen = off + 1;
    return true;
}

// -------------------------------------------------------------------------------------------------
// Pre-brew gate
//
// A brew is not started the instant the operator asks for it. Before the machine's brew button is
// pulsed, the controller checks that the hardware the shot depends on is actually working:
//
//   * the power stage is armed, and its zero-cross path has a clean history,
//   * the pressure transducer returns a usable reading - this is what the PID flies on,
//   * the virtual button relay is armed, and
//   * the scale, if one is connected, has been tared AND the tare has been confirmed by a fresh
//     reading of the scale.
//
// Only when every check passes does the shot begin, and it begins PREPARE_SETTLE_MS later, so the
// scale has time to settle at zero and the operator can see the pending start before water moves.
// -------------------------------------------------------------------------------------------------
bool BrewController::runPreBrewChecks(uint32_t now, char* fail, size_t failLen) {
    if (fail && failLen) fail[0] = '\0';
    auto setFail = [&](const char* why) {
        if (fail && failLen) strlcpy(fail, why, failLen);
        return false;
    };

    const Profile& prof = g_profile.profile();

    SB_LOGI("[PRE-BREW] Hardware check starting (profile '%s', %u phase(s), target %.1f g, max %.1f s)",
            prof.name[0] ? prof.name : "unnamed", g_profile.phaseCount(),
            prof.targetWeightG, prof.maxTotalTimeSec);

    // --- exclusive maintenance / calibration checks --------------------------------------------
    if (g_ota.isBusy()) return setFail("OTA firmware update is in progress");
    if (g_pressure.isCalibrating()) return setFail("zero-pressure calibration is in progress");

    // --- profile -------------------------------------------------------------------------------
    if (!g_profile.loaded()) return setFail("no profile loaded");
    if (g_profile.phaseCount() == 0) return setFail("the loaded profile has no phases");

    // --- power stage / zero cross --------------------------------------------------------------
    if (!g_psm.isArmed()) {
        return setFail("the power stage is disarmed - the pump cannot be controlled");
    }
    // The noise verdict is taken over the last couple of seconds only. Counting since boot made a
    // single burst (machine power-on, a relay) block every later shot until a reboot, and on a
    // machine whose zero-cross edge bounces it slowly drifted towards the limit anyway.
    const uint32_t zcAccepted = g_psm.recentAccepted();
    const uint32_t zcRejected = g_psm.recentRejected();
    if (g_psm.pulsesAccepted() > 0) {
        SB_LOGI("[PRE-BREW]   power stage  ARMED - zero cross proven (last %lus: %lu pulses, %lu rejected; "
                "since boot %lu / %lu), mains %lu Hz",
                (unsigned long)(PsmDimmer::ZC_NOISE_WINDOW_MS / 1000), (unsigned long)zcAccepted,
                (unsigned long)zcRejected, (unsigned long)g_psm.pulsesAccepted(),
                (unsigned long)g_psm.pulsesRejected(), (unsigned long)g_psm.mainsHz());
    } else {
        // The machine is normally off at this point, so no zero-cross pulse has been seen yet.
        // That is not a fault - the pulses only arrive once the machine's logic board is live.
        SB_LOGI("[PRE-BREW]   power stage  ARMED - zero cross not yet seen (machine idle), mains %lu Hz",
                (unsigned long)g_psm.mainsHz());
    }
    // Only dropouts while the controller drove the pump are counted (the pulses ending after a stop
    // is normal). Short ones are ridden through by the brew loop; this is a hint, not a failure.
    if (g_psm.missedTimeoutCount() > 0) {
        SB_LOGI("[PRE-BREW]   power stage  %lu zero-cross dropout(s) during controller-run shots since boot",
                (unsigned long)g_psm.missedTimeoutCount());
    }
    if (zcAccepted > 0 && zcRejected > (zcAccepted * 4)) {
        return setFail("the zero-cross signal is too noisy - check the zero-cross wiring");
    }

    // --- pressure transducer -------------------------------------------------------------------
    const char* pSrc = g_pressure.sourceName();
    if (g_pressure.source() == PressureSource::NONE) {
        return setFail("no pressure source is available");
    }
    if (g_pressure.isCommFault()) {
        return setFail("ADS1115 I2C pressure sensor communication lost");
    }
    if (g_pressure.isOverRange()) {
        // The gate confirms a faulty transducer over a short window instead of trusting a single
        // sample - see PREPARE_SENSOR_CONFIRM_MS. The reason is recorded here and the abort
        // happens in servicePreBrew() if the condition persists.
        _prepSensorFaultSinceMs = now;
        strlcpy(_prepSensorFaultReason,
                "the pressure transducer is saturated - it is shorted or miswired",
                sizeof(_prepSensorFaultReason));
        SB_LOGW("[PRE-BREW]   transducer   FAULT - saturated; confirming for %lu ms",
                (unsigned long)PREPARE_SENSOR_CONFIRM_MS);
    } else if (g_pressure.isOpenWire()) {
        // No transducer fitted is a valid configuration for a machine-driven shot, but a profile
        // brew flies on the pressure reading, so there is nothing sensible to run without it.
        _prepSensorFaultSinceMs = now;
        strlcpy(_prepSensorFaultReason,
                "no pressure transducer detected (open circuit) - a profile brew needs "
                "pressure feedback",
                sizeof(_prepSensorFaultReason));
        SB_LOGW("[PRE-BREW]   transducer   FAULT - open circuit; confirming for %lu ms",
                (unsigned long)PREPARE_SENSOR_CONFIRM_MS);
    } else if (g_pressure.lastBar() >= g_config.safetyPressureBar()) {
        return setFail("line pressure is already at or above the safety cut-off");
    } else {
        SB_LOGI("[PRE-BREW]   transducer   OK - source %s, node %.0f mV, %.2f bar",
                pSrc, g_pressure.lastMv(), g_pressure.lastBar());
    }

    // --- virtual button ------------------------------------------------------------------------
    if (!g_button.isArmed()) {
        return setFail("the virtual brew button is disarmed - the machine cannot be started");
    }
    SB_LOGI("[PRE-BREW]   button       ARMED - pulse %u ms",
            (unsigned)g_button.pulseWidthMs());

    // --- scale ---------------------------------------------------------------------------------
    if (g_scale.connected()) {
        SB_LOGI("[PRE-BREW]   scale        CONNECTED - %s [%s], battery %d %%, raw %.1f g",
                g_scale.deviceName(), scaleLinkName(g_scale.link()),
                (int)g_scale.battery(), g_scale.rawGrams());
    } else {
        SB_LOGW("[PRE-BREW]   scale        NOT CONNECTED - this shot runs on time/volume limits only");
    }

    SB_LOGI("[PRE-BREW] Hardware check passed%s",
            (_prepSensorFaultSinceMs != 0) ? " (pending transducer confirmation)" : "");
    return true;
}

bool BrewController::beginPreBrew(uint32_t now) {
    char fail[96] = {0};
    _prepSensorFaultSinceMs = 0;
    _prepSensorFaultReason[0] = '\0';
    if (!runPreBrewChecks(now, fail, sizeof(fail))) {
        SB_LOGE("[PRE-BREW] Hardware check FAILED - %s. The brew was not started.", fail);
        return false;
    }

    _prepActive        = true;
    _prepTareIssued    = false;
    _prepTareVerified  = false;
    _prepTareAttempts  = 0;
    _prepStartMs       = now;
    _prepReadyMs       = 0;
    _prepLaunchAtMs    = 0;

    if (g_scale.connected()) {
        _prepTareAttempts = 1;
        _prepTareIssued  = true;
        _prepTareMs      = now;
        _prepTareDeadlineMs = now + PREPARE_TARE_TIMEOUT_MS;
        _prepUpdatesAtTare = g_scale.updates();
        g_scale.tare();
        SB_LOGI("[PRE-BREW] Scale tare requested - waiting for the scale to confirm it");
    }

    enterState(BrewState::PREPARING, "pre-brew checks passed");
    return true;
}

void BrewController::abortPreBrew(const char* why, bool alreadyLogged) {
    _prepActive       = false;
    _prepTareIssued   = false;
    _prepTareVerified = false;
    _prepSensorFaultSinceMs = 0;
    if (!alreadyLogged) {
        SB_LOGE("[PRE-BREW] Start aborted - %s. The brew was not started.",
                why ? why : "unknown reason");
    }
    enterState(BrewState::IDLE, "pre-brew gate aborted");
}

void BrewController::servicePreBrew(uint32_t now) {
    if (g_ota.isBusy()) {
        abortPreBrew("OTA firmware update started during preparation");
        return;
    }
    if (g_pressure.isCalibrating()) {
        abortPreBrew("zero calibration active during preparation");
        return;
    }
    // The machine must not be pumping while the gate is open - if somebody pressed the machine's
    // own brew button in the meantime, the controller must not add a second one.
    if (g_psm.acPowerPresent()) {
        abortPreBrew("the machine pump became active during preparation");
        return;
    }

    // --- pressure transducer confirmation -----------------------------------------------------
    // A transducer that reads faulty (either when the gate opened or newly during tare/settle)
    // gets a short window to recover. Only a condition that persists blocks the shot.
    const bool sensorCommFault = g_pressure.isCommFault();
    const bool sensorOverRange = g_pressure.isOverRange();
    const bool sensorOpenWire  = g_pressure.isOpenWire();
    const bool sensorFaultyNow = sensorCommFault || sensorOverRange || sensorOpenWire;
    if (sensorFaultyNow && _prepSensorFaultSinceMs == 0) {
        _prepSensorFaultSinceMs = now;
        if (sensorCommFault) {
            strlcpy(_prepSensorFaultReason,
                    "ADS1115 I2C pressure sensor communication lost during preparation",
                    sizeof(_prepSensorFaultReason));
        } else if (sensorOverRange) {
            strlcpy(_prepSensorFaultReason,
                    "the pressure transducer became saturated during preparation",
                    sizeof(_prepSensorFaultReason));
        } else {
            strlcpy(_prepSensorFaultReason,
                    "pressure transducer signal lost (open circuit) during preparation",
                    sizeof(_prepSensorFaultReason));
        }
        SB_LOGW("[PRE-BREW]   transducer   FAULT during preparation; confirming for %lu ms",
                (unsigned long)PREPARE_SENSOR_CONFIRM_MS);
    }
    if (_prepSensorFaultSinceMs != 0) {
        if (!sensorFaultyNow) {
            SB_LOGI("[PRE-BREW]   transducer   RECOVERED - node %.0f mV, %.2f bar",
                    g_pressure.lastMv(), g_pressure.lastBar());
            _prepSensorFaultSinceMs = 0;
            _prepSensorFaultReason[0] = '\0';
        } else if ((uint32_t)(now - _prepSensorFaultSinceMs) >= PREPARE_SENSOR_CONFIRM_MS) {
            SB_LOGE("[PRE-BREW] Hardware check FAILED - %s. The brew was not started.",
                    _prepSensorFaultReason);
            abortPreBrew(_prepSensorFaultReason, true);
            return;
        } else {
            // Still inside the confirmation window - keep waiting.
            return;
        }
    }

    // --- scale tare verification ---------------------------------------------------------------
    if (_prepTareIssued) {
        if (!g_scale.connected()) {
            abortPreBrew("the scale disconnected during preparation");
            return;
        }
        // C-02: Allow a 150 ms grace window after queueing a hardware BLE tare before inspecting
        // incoming BLE packets (unless the scale explicitly asserted tareActive), so an in-flight
        // pre-tare BLE notification cannot prematurely trigger a retry or false verification.
        const bool graceElapsed = (now - _prepTareMs >= 150UL) || g_scale.tareAcknowledged();
        const bool fresh = graceElapsed && (g_scale.updates() > _prepUpdatesAtTare);
        const float net  = g_scale.grams();

        if (fresh) {
            if (net > -PREPARE_TARE_TOLERANCE_G && net < PREPARE_TARE_TOLERANCE_G) {
                _prepTareVerified = true;
                _prepTareIssued   = false;
                SB_LOGI("[PRE-BREW] Scale tare VERIFIED - net %.1f g, %s",
                        net, g_scale.tareAcknowledged()
                            ? "acknowledged by the scale" : "confirmed by a fresh reading");
            } else if ((now - _prepTareMs >= 450UL) && _prepTareAttempts < PREPARE_TARE_MAX_ATTEMPTS) {
                // The scale moved while it was being tared (a cup being placed, for instance).
                // Tare once more and give it another window.
                _prepTareAttempts++;
                _prepTareMs         = now;
                _prepTareDeadlineMs = now + PREPARE_TARE_TIMEOUT_MS;
                _prepUpdatesAtTare  = g_scale.updates();
                g_scale.tare();
                SB_LOGW("[PRE-BREW] Scale tare did not settle (net %.1f g) - taring again (attempt %u/%u)",
                        net, (unsigned)_prepTareAttempts, (unsigned)PREPARE_TARE_MAX_ATTEMPTS);
                return;
            } else if (now - _prepTareMs >= 450UL) {
                char why[80];
                snprintf(why, sizeof(why),
                         "the scale would not tare - it still reads %.1f g after %u attempts",
                         net, (unsigned)_prepTareAttempts);
                abortPreBrew(why);
                return;
            }
        }

        if (!_prepTareVerified && (int32_t)(now - _prepTareDeadlineMs) >= 0) {
            char why[80];
            snprintf(why, sizeof(why),
                     "the scale did not confirm the tare within %lu ms",
                     (unsigned long)PREPARE_TARE_TIMEOUT_MS);
            abortPreBrew(why);
            return;
        }
    }

    // --- everything is verified: arm the settle timer -------------------------------------------
    // A tare that is still outstanding blocks the launch: the brew must never start on a scale
    // whose tare has not been proven.
    if (_prepTareIssued) return;

    if (_prepReadyMs == 0) {
        _prepReadyMs    = now;
        _prepLaunchAtMs = now + PREPARE_SETTLE_MS;
        if (_prepTareVerified) {
            SB_LOGI("[PRE-BREW] All hardware checks passed (scale tared) - the brew starts in %lu ms",
                    (unsigned long)PREPARE_SETTLE_MS);
        } else {
            SB_LOGI("[PRE-BREW] All hardware checks passed - the brew starts in %lu ms",
                    (unsigned long)PREPARE_SETTLE_MS);
        }
        return;
    }

    if ((int32_t)(now - _prepLaunchAtMs) >= 0) {
        // Final pre-launch recheck: conditions may have changed during tare/settle.
        if (g_ota.isBusy()) {
            abortPreBrew("OTA update started right before launch");
            return;
        }
        if (g_pressure.isCalibrating()) {
            abortPreBrew("zero calibration started right before launch");
            return;
        }
        if (!g_profile.loaded() || g_profile.phaseCount() == 0) {
            abortPreBrew("profile no longer loaded at launch");
            return;
        }
        if (!g_psm.isArmed()) {
            abortPreBrew("power stage disarmed during preparation");
            return;
        }
        if (g_psm.acPowerPresent()) {
            abortPreBrew("machine pump became active right before launch");
            return;
        }
        if (!g_button.isArmed()) {
            abortPreBrew("virtual brew button disarmed during preparation");
            return;
        }
        if (g_pressure.source() == PressureSource::NONE || g_pressure.isCommFault() ||
            g_pressure.isOverRange() || g_pressure.isOpenWire()) {
            abortPreBrew("pressure transducer faulty right before launch");
            return;
        }
        if (g_pressure.lastBar() >= g_config.safetyPressureBar()) {
            abortPreBrew("line pressure at or above safety cut-off right before launch");
            return;
        }
        if (_prepTareVerified && !g_scale.connected()) {
            abortPreBrew("scale disconnected right before launch");
            return;
        }
        _prepActive = false;
        launchBrew(now);
    }
}

void BrewController::beginShotRun(uint32_t now, bool simulated) {
    // Flush any previous shot still waiting on post-shot settling before resetting capture/cal state.
    if (_shotPendingSave) {
        finalizeShotSave();
    }
    if (!_passthroughHold) {
        _faults.store(FAULT_NONE, std::memory_order_release);
        _sensorFaultFromComm = false;
    }
    _peakBar = 0.0f;
    _peakLogged = false;
    _wMaxSeen = 0.0f;
    _wDropLogMs = 0;
    _wDropLogs = 0;
    _stopPulseRetried = false;
    _flushingSession = false;
    _historyDecimate = 0;
    _settle.reset();   // a new shot starts with no post-shot tail to follow
    _stoppedByWeightCutoff = false;
    _shotHadScale = !simulated && g_scale.connected();
    _settleOutcome = WeightSettleResult::OPEN;
    // The reading at this moment is the trapped line pressure (see _pBlankActive), so the rate and
    // the PID start from 0 bar, which is what the control path sees until the blanking ends.
    _pBlankActive  = !simulated;
    _pBlankStartMs = 0;
    _pBlankMinBar  = 100.0f;
    _flowRate.reset(0.0f);
    _flowCal.reset();
    g_pid.reset(0.0f);
    g_pid.clearManual();
    // Tag the capture's origin so journal sync can tell real controller shots from simulated ones.
    if (simulated) {
        char simProfName[SB_PROFILE_NAME_LEN];
        snprintf(simProfName, sizeof(simProfName), "%s (SIM)",
                 g_profile.profile().name[0] ? g_profile.profile().name : "Default");
        g_history.resetCapture(g_profile.profile().id[0] ? g_profile.profile().id : "default", simProfName,
                               ShotMeta{ShotOrigin::Simulation, true, false});
    } else {
        g_history.resetCapture(nullptr, nullptr, ShotMeta{ShotOrigin::Controller, false, _shotHadScale});
    }
    g_scale.resetRegression();
}

void BrewController::launchBrew(uint32_t now) {
    beginShotRun(now, false);
    g_psm.setMode(PsmMode::PROFILE);
    g_profile.start(now);
    _shotStartMs = now;
    _shotStopMs  = 0;
    // The held gauges belong to the shot that just ended - a new shot starts with fresh ones.
    _tailHoldPBar     = 0.0f;
    _tailHoldFlowVirt = 0.0f;
    _startRequestMs = now;
    g_button.requestPulse(ButtonPurpose::START);
    SB_LOGI("[BREW] START - profile '%s', %u phase(s), target %.1f g",
            g_profile.profile().name[0] ? g_profile.profile().name : "unnamed",
            (unsigned)g_profile.phaseCount(), g_profile.profile().targetWeightG);
    enterState(BrewState::STARTING, "soft start button pulsed");
}

// -------------------------------------------------------------------------------------------------
// Post-shot weight settling
//
// The cutoff reading is not the yield. When the pump stops, the last of the coffee is still
// draining out of the grouphead, so the cup keeps getting heavier for a second or two. This
// window watches the scale through that tail and reports it, so every client can show the real
// yield in the cup instead of the value that merely tripped the cutoff.
// -------------------------------------------------------------------------------------------------
void BrewController::openWeightSettle(uint32_t now) {
    if (_simMode || _flushingSession) return;      // a simulation or a rinse has no cup to fill
    if (_state != BrewState::BREWING && _state != BrewState::STARTING) return;

    // Consume the coherent tick snapshot (connection state + weight captured together under
    // _readingsMux), falling back to a single coherent snapshot if STOP arrived before step 3b.
    const ScaleSnapshot snap = _tickScaleSnapValid ? _tickScaleSnap : g_scale.snapshot(now);
    if (snap.state != ScaleState::CONNECTED) return;

    _settle.open(now, snap.valid ? snap.grams : 0.0f);
    SB_LOGI("[SETTLE] Post-shot weight settling started at %.1f g - watching the cup fill",
            _settle.finalWeightG());
}

void BrewController::serviceWeightSettle(uint32_t now, const ScaleSnapshot& snap) {
    if (!_settle.active()) return;

    // Use the snapshot's captured link state (CONNECTED or STALE) and weight together so brief
    // >500 ms BLE jitter does not abort settling and a mid-tick disconnect cannot create a mismatch.
    const bool  linked  = (snap.state == ScaleState::CONNECTED || snap.state == ScaleState::STALE);
    const float weightG = snap.valid ? snap.grams : 0.0f;
    const WeightSettleResult r = _settle.update(now, weightG, linked);
    // The running maximum is the yield in the cup, whether the window is still open or has just
    // closed. It is kept here so the ledger can record it even if the next shot starts first.
    _settledYieldG = _settle.finalWeightG();
    if (r != WeightSettleResult::OPEN) _settleOutcome = r;
    switch (r) {
        case WeightSettleResult::OPEN:
            return;
        case WeightSettleResult::SETTLED:
            closeWeightSettle("the weight stopped changing");
            break;
        case WeightSettleResult::LIFTED:
            closeWeightSettle("the cup was lifted");
            break;
        case WeightSettleResult::DISCONNECTED:
            closeWeightSettle("the scale disconnected");
            break;
        case WeightSettleResult::TIMED_OUT:
            closeWeightSettle("the settling window expired");
            break;
    }
}

void BrewController::finalizeShotSave() {
    if (!_shotPendingSave) return;
    _shotPendingSave = false;

    // The ledger records the yield that ended up in the cup, not the reading that merely tripped
    // the cutoff.
    g_history.setSettledDose(_settledYieldG);

    // Learn the drip lag from this shot (docs/PumpFlow.md).
    //
    // Only a shot that the predictive cutoff ended, and whose drip was watched until the weight
    // stopped moving (or the cup came off), says anything about the lag. A disconnect or a window
    // that timed out on a creeping scale does not. The new value is only CALCULATED here: saving
    // it writes flash, which never happens on the control core, so it travels to Core 0 on the
    // completion event and is applied and saved there.
    float learnedLag = -1.0f;
    if (_stoppedByWeightCutoff && g_config.cfg().scaleLagAutoLearn &&
        (_settleOutcome == WeightSettleResult::SETTLED ||
         _settleOutcome == WeightSettleResult::LIFTED)) {
        const float cutoffG = g_scale.cutoffWeightG();
        const float slopeGs = g_scale.cutoffSlopeGs();
        float measured = 0.0f;
        if (scaleLagMeasure(cutoffG, _settledYieldG, slopeGs, measured)) {
            const float current = g_config.cfg().scaleLagSec;
            learnedLag = scaleLagLearn(current, measured);
            SB_LOGI("[SETTLE] Drip after cutoff %.1f g at %.2f g/s -> measured lag %.2f s; "
                    "lag %.2f s -> %.2f s", _settledYieldG - cutoffG, slopeGs, measured,
                    current, learnedLag);
        } else {
            SB_LOGI("[SETTLE] Shot not used to learn the lag (drip %.1f g, slope %.2f g/s)",
                    _settledYieldG - cutoffG, slopeGs);
        }
    }
    _stoppedByWeightCutoff = false;

    // Calibrate the pump flow model against the cup. Like the lag, it is only calculated here and
    // applied and saved on Core 0.
    float learnedFlowScale = -1.0f;
    if (g_config.cfg().pumpFlowAutoCal) {
        float ratio = 0.0f;
        if (_flowCal.ratio(ratio)) {
            const float current = g_pid.flowScale();
            learnedFlowScale = flowScaleLearn(current, ratio);
            SB_LOGI("[FLOW] Cup flow / model flow %.3f over %.1f s of steady shot -> flow scale "
                    "%.3f -> %.3f", ratio, _flowCal.ticks() / (float)CONTROL_HZ, current,
                    learnedFlowScale);
        } else if (_flowCal.ticks() > 0) {
            SB_LOGI("[FLOW] Shot not used to calibrate the pump model (%.1f s of steady data)",
                    _flowCal.ticks() / (float)CONTROL_HZ);
        }
    }
    _flowCal.reset();

    if (_eventQueue) {
        BrewEvent evt{EventType::SHOT_COMPLETED, BrewState::IDLE,
                      _faults.load(std::memory_order_relaxed), _pendingShotDurMs,
                      _pendingShotPeakBar, _settledYieldG, "shot complete", learnedLag,
                      learnedFlowScale};
        xQueueSend(_eventQueue, &evt, 0);
    }
}

void BrewController::closeWeightSettle(const char* why) {
    // The helper has already left the OPEN state, so this must not test for it: the final weight
    // is still on the object until it is reset.
    SB_LOGI("[SETTLE] Final yield %.1f g (%s)", _settle.finalWeightG(),
            why ? why : "settled");
    _settle.reset();
}

// -------------------------------------------------------------------------------------------------
// Process incoming command queue on Core 1 inside tick()
// -------------------------------------------------------------------------------------------------
// `now` is the calling tick's clock. It must not be re-read here: the state the commands switch to
// runs later in the SAME tick and compares against that tick's clock, so a fresher millis() stamp
// would look like it lies in the future (FAULT_BTN_NO_ACK on a flush start, an instant "max brew
// time" stop of a simulated shot, the pre-brew grace windows skipped).
void BrewController::processCommands(uint32_t now) {
    // Service priority external-stop latch first so a stop is never lost even if _cmdQueue filled.
    if (_extStopPending.exchange(false, std::memory_order_acquire)) {
        char stopWhy[40] = {0};
        portENTER_CRITICAL(&_extStopMux);
        strlcpy(stopWhy, _extStopReason, sizeof(stopWhy));
        portEXIT_CRITICAL(&_extStopMux);
        enterStopNow(now, stopWhy);
    }

    if (!_cmdQueue) return;
    BrewCommand cmd;

    while (xQueueReceive(_cmdQueue, &cmd, 0) == pdTRUE) {
        switch (cmd.type) {
            case CmdType::START:
                if (_otaMaintOwned || g_ota.isBusy()) {
                    SB_LOGW("START refused: OTA update in progress");
                    break;
                }
                if (g_pressure.isCalibrating()) {
                    SB_LOGW("START refused: zero calibration in progress");
                    break;
                }
                if (_state != BrewState::IDLE) {
                    SB_LOGW("START ignored: machine not idle (%s)", brewStateName(_state));
                    break;
                }
                if (!_simMode && g_psm.acPowerPresent()) {
                    SB_LOGW("START refused: machine pump already active (autofill or manual)");
                    break;
                }
                if (!g_profile.loaded()) {
                    setFault(FAULT_PROFILE_MISSING, "no profile loaded");
                    SB_LOGE("START refused: no profile loaded.");
                    break;
                }
                g_button.cancelPending();

                if (_simMode) {
                    _simLastActivityMs = now;
                    beginShotRun(now, true);
                    _simP  = _simPressOverride ? _simPressBar : 0.0f;
                    _simF  = 0.0f;
                    _simW  = 0.0f;
                    _simWf = 0.0f;
                    _simR  = 0.11f;
                    _simV  = 0.0f;
                    g_psm.setMode(PsmMode::PROFILE);
                    g_psm.forceGateOff();
                    g_profile.start(now);
                    _shotStartMs = now;
                    _shotStopMs = 0;
                    _startRequestMs = now;
                    SB_LOGI("[BREW] START - simulation, profile '%s'",
                            g_profile.profile().name[0] ? g_profile.profile().name : "unnamed");
                    enterState(BrewState::BREWING, "simulation shot started");
                } else {
                    // Real shot: the pre-brew gate takes over. It checks the hardware, tares and
                    // verifies the scale, and only then starts the brew (500 ms later).
                    beginPreBrew(now);
                }
                break;

            case CmdType::STOP:
                enterStopNow(now, cmd.strArg);
                break;

            case CmdType::FLUSH: {
                // Grouphead flush. Wake the machine with a start pulse, then hold a fixed low duty
                // for the requested time: no profile, no PID, no weight cutoff. It is a rinse, not
                // a shot, so nothing in the brew pipeline is touched.
                if (_otaMaintOwned || g_ota.isBusy()) {
                    SB_LOGW("FLUSH refused: OTA update in progress");
                    break;
                }
                if (g_pressure.isCalibrating()) {
                    SB_LOGW("FLUSH refused: zero calibration in progress");
                    break;
                }
                if (!_simMode && (!g_psm.isArmed() || !g_button.isArmed())) {
                    SB_LOGW("FLUSH refused: power stage or virtual button disarmed");
                    break;
                }
                if (_state != BrewState::IDLE && _state != BrewState::PREPARING) {
                    SB_LOGW("FLUSH ignored: machine busy (%s)", brewStateName(_state));
                    break;
                }
                if (_state == BrewState::PREPARING) {
                    // A pending start is cancelled by the flush - the machine was never asked to
                    // brew, so there is nothing to stop out there.
                    abortPreBrew("replaced by a grouphead flush");
                }
                if (!_simMode && g_psm.acPowerPresent()) {
                    SB_LOGW("FLUSH refused: machine pump already active");
                    break;
                }
                float secs = cmd.value;
                if (secs < 1.0f)  secs = 1.0f;
                if (secs > 60.0f) secs = 60.0f;
                if (_shotPendingSave) {
                    finalizeShotSave();
                }
                _settle.reset();
                g_scale.resetRegression();
                if (!_passthroughHold) {
                    _faults.store(FAULT_NONE, std::memory_order_release);
                    _sensorFaultFromComm = false;
                }
                _flushPending = true;
                _flushingSession = true;
                _flushDurationMs = (uint32_t)(secs * 1000.0f);
                g_pid.clearManual();
                g_psm.setMode(PsmMode::PROFILE);
                _startRequestMs = now;

                if (_simMode) {
                    _simLastActivityMs = now;
                    _simP = _simPressOverride ? _simPressBar : 9.0f;
                    _simF = 5.5f;
                    _flushPending = false;
                    _flushUntilMs = now + _flushDurationMs;
                    _flushStartMs = now;
                    _flushStopRequested = false;
                    g_psm.forceGateOff();
                    enterState(BrewState::FLUSHING, "simulated flush started");
                } else {
                    g_button.requestPulse(ButtonPurpose::START);
                    enterState(BrewState::STARTING, "flush start button pulsed");
                }
                break;
            }

            case CmdType::TARE:
                if (_state != BrewState::IDLE && _state != BrewState::PREPARING) {
                    SB_LOGW("TARE ignored: machine is %s", brewStateName(_state));
                    break;
                }
                _simW = 0.0f;
                _simWf = 0.0f;
                // C-03: Only clear shot timer and history capture when IDLE; zeroing _shotStartMs
                // mid-shot causes (now - _shotStartMs) > 120000 to trip FAULT_MAX_TIME immediately.
                if (_state == BrewState::IDLE) {
                    _shotStartMs = 0;
                    _shotStopMs = 0;
                    g_history.resetCapture();
                }
                if (g_scale.connected()) {
                    g_scale.tare();
                } else {
                    SB_LOGW("[SCALE] Tare requested but no scale is connected");
                }
                break;

            case CmdType::NEXT_PHASE:
                if (_state == BrewState::BREWING) {
                    g_profile.nextPhase(now);
                    SB_LOGI("NEXT_PHASE requested");
                }
                break;

            case CmdType::OVERRIDE_PRESSURE:
                if (_otaMaintOwned || g_ota.isBusy()) {
                    SB_LOGW("OVERRIDE_PRESSURE refused: OTA update in progress");
                    break;
                }
                _overrideActive = true;
                _overrideBar    = constrain(cmd.value, 0.0f, 16.0f);
                g_profile.overrideTarget(_overrideBar);
                SB_LOGI("Pressure target override -> %.2f bar", _overrideBar);
                break;

            case CmdType::CLEAR_OVERRIDE:
                _overrideActive = false;
                _overrideBar    = 0.0f;
                g_profile.overrideTarget(0.0f);
                SB_LOGI("Pressure target override cleared");
                break;

            case CmdType::MANUAL_POWER:
                if (_otaMaintOwned || g_ota.isBusy()) {
                    SB_LOGW("MANUAL_POWER refused: OTA update in progress");
                    break;
                }
                g_pid.setManualPct(cmd.value);
                SB_LOGI("Manual power -> %.0f %%", cmd.value);
                break;

            case CmdType::CLEAR_MANUAL:
                g_pid.clearManual();
                SB_LOGI("Manual power cleared");
                break;

            case CmdType::LOAD_PROFILE:
                if (_state == BrewState::IDLE) {
                    if (g_profile.loadById(cmd.strArg)) {
                        emitProfileActivated(g_profile.profile().id);
                    } else {
                        SB_LOGW("Failed to load profile '%s'", cmd.strArg);
                    }
                } else {
                    // Defer instead of refusing: the phase table must not be swapped while the
                    // control loop is reading it, but the operator's choice should still take
                    // effect as soon as the machine goes idle.
                    strlcpy(_pendingProfileId, cmd.strArg, sizeof(_pendingProfileId));
                    SB_LOGW("LOAD_PROFILE deferred until idle (machine is %s): '%s'",
                            brewStateName(_state), cmd.strArg);
                }
                break;

            case CmdType::SET_SIM: {
                const bool enable = (cmd.value > 0.5f);
                if (_otaMaintOwned || g_ota.isBusy()) {
                    SB_LOGW("SET_SIM refused: OTA update in progress");
                    break;
                }
                if (_state != BrewState::IDLE) {
                    // Reject toggling SIM on OR off during an active session so simulation cannot
                    // drop mid-shot into real hardware control without pre-brew validation.
                    SB_LOGW("SET_SIM(%s) refused: machine not idle (%s)",
                            enable ? "true" : "false", brewStateName(_state));
                    break;
                }
                if (enable) {
                    if (_faults.load(std::memory_order_acquire) != FAULT_NONE ||
                        g_psm.acPowerPresent() || g_pressure.isCalibrating()) {
                        SB_LOGW("SET_SIM refused: faulted, calibrating, or mains AC active (faults=0x%lX ac=%d)",
                                (unsigned long)_faults.load(std::memory_order_relaxed),
                                g_psm.acPowerPresent() ? 1 : 0);
                        break;
                    }
                    _simLastActivityMs = now;
                    g_psm.forceGateOff();
                    _simMode.store(true, std::memory_order_release);
                    g_pressure.setSimulator(true);
                } else {
                    _simLastActivityMs = 0;
                    _simMode.store(false, std::memory_order_release);
                    _simWeightOverride.store(false, std::memory_order_release);
                    _simWeightG = 0.0f;
                    _simPressOverride = false;
                    _simPressBar = 0.0f;
                    g_pressure.setSimulator(false);
                    if (!_passthroughHold && !_failedStopHold) {
                        g_psm.releaseGate();
                        if (!g_pid.isManual()) {
                            g_psm.setMode(PsmMode::PASSIVE);
                        }
                    }
                }
                break;
            }

            case CmdType::SET_SIM_WEIGHT:
                if (_otaMaintOwned || g_ota.isBusy() || !_simMode.load(std::memory_order_acquire) ||
                    !isfinite(cmd.value) || cmd.value < 0.0f) {
                    SB_LOGW("SET_SIM_WEIGHT refused: controller simulation not active");
                    break;
                }
                _simWeightG = cmd.value;
                _simWeightOverride.store(true, std::memory_order_release);
                _simLastActivityMs = now;
                break;

            case CmdType::CLEAR_SIM_WEIGHT:
                _simWeightOverride.store(false, std::memory_order_release);
                _simWeightG = 0.0f;
                break;

            case CmdType::SET_SIM_PRESSURE:
                if (_otaMaintOwned || g_ota.isBusy() || !_simMode.load(std::memory_order_acquire) ||
                    !isfinite(cmd.value)) {
                    SB_LOGW("SET_SIM_PRESSURE refused: controller simulation not active");
                    break;
                }
                _simPressBar      = cmd.value < 0.0f ? 0.0f : cmd.value;
                _simPressOverride = true;
                _simP             = _simPressBar;
                _simLastActivityMs = now;
                g_pressure.setSimBar(_simPressBar);
                break;

            case CmdType::CLEAR_SIM_PRESSURE:
                _simPressOverride = false;
                _simPressBar      = 0.0f;
                break;

            case CmdType::RESET:
                if (_otaMaintOwned || g_ota.isBusy()) {
                    SB_LOGW("RESET refused: OTA update in progress");
                    break;
                }
                if ((_failedStopHold || _passthroughHold) && !canReleaseSafetyHolds(now)) {
                    // Preserve safety-hold inhibition until sustained machine AC absence is confirmed.
                    g_psm.forceGateOff();
                    SB_LOGW("RESET refused to release safety hold while mains AC or fault persists");
                    break;
                }
                g_button.abort();
                g_profile.stop();
                _prepActive       = false;
                _prepTareIssued   = false;
                _prepTareVerified = false;
                _prepSensorFaultSinceMs = 0;
                _prepReadyMs      = 0;
                _prepLaunchAtMs   = 0;
                _faults.store(FAULT_NONE, std::memory_order_release);
                _sensorFaultFromComm = false;
                _faultEnteredMs = 0;
                _stopRequestValid = false;
                _stopRequestMs = 0;
                _failedStopHold = false;
                _passthroughHold = false;
                _passthroughHoldFault = FAULT_NONE;
                _peakBar = 0.0f;
                _peakLogged = false;
                _overrideActive = false;
                _flushingSession = false;
                _overPressureSinceMs = 0;
                _sensorOpenSinceMs = 0;
                _overRangeSinceMs = 0;
                _idleAcActive = false;
                _idleAcSinceMs = 0;
                _idleStartMs = 0;
                _shotStartMs = _shotStopMs = 0;
                _simW = _simWf = 0.0f;
                _simWeightOverride.store(false, std::memory_order_release);
                _simWeightG = 0.0f;
                _simPressOverride = false;
                _simPressBar = 0.0f;
                _historyDecimate = 0;
                g_history.resetCapture();
                g_psm.releaseGate();
                g_psm.setMode(PsmMode::PASSIVE);
                g_pid.reset(g_pressure.lastBar());
                enterState(BrewState::IDLE, "reset");
                break;

            case CmdType::CLEAR_FAULTS: {
                if (_otaMaintOwned || g_ota.isBusy()) {
                    SB_LOGW("CLEAR_FAULTS refused: OTA update in progress");
                    break;
                }
                const uint32_t prevFaults  = _faults.load(std::memory_order_acquire);
                const bool hadTopology     = (prevFaults & FAULT_TOPOLOGY) != 0;
                const bool passthroughHeld = _passthroughHold;
                const bool failedStopHeld  = _failedStopHold;
                const bool holdsReleasable = canReleaseSafetyHolds(now);
                const bool acGoneSustained = g_psm.acObservationValid() && !g_psm.acPowerPresent() &&
                                             _acLostSinceValid &&
                                             (uint32_t)(now - _acLostSinceMs) >= SB_AC_LOSS_STOP_MS;
                _faults.store(FAULT_NONE, std::memory_order_release);
                _sensorFaultFromComm = false;

                if (passthroughHeld && !holdsReleasable) {
                    // A passthrough safety hold is still in force. The condition that caused it
                    // (over-pressure / saturated sensor while the machine drives the pump) has not
                    // been shown to be gone, so the gate stays closed.
                    g_psm.forceGateOff();
                    setFault(_passthroughHoldFault ? _passthroughHoldFault : FAULT_OVER_PRESSURE,
                             "passthrough safety hold still active; gate held LOW");
                    SB_LOGW("CLEAR_FAULTS refused: passthrough safety hold still active");
                } else if (failedStopHeld && !holdsReleasable) {
                    // A stop pulse failed while mains AC stayed present. Never restore passthrough
                    // until sustained machine AC release is confirmed.
                    g_psm.forceGateOff();
                    setFault(FAULT_BTN_NO_ACK, "failed-stop hold active until mains AC releases");
                    SB_LOGW("CLEAR_FAULTS refused: failed-stop hold active while mains AC still present");
                } else if (acGoneSustained) {
                    _failedStopHold = false;
                    _passthroughHold = false;
                    _passthroughHoldFault = FAULT_NONE;
                    _idleAcActive = false;
                    _idleAcSinceMs = 0;
                    enterState(BrewState::IDLE, "faults cleared");
                    SB_LOGI("Faults cleared");
                } else if (hadTopology) {
                    // The permanent-mains condition is still present. Hold the gate LOW.
                    g_psm.forceGateOff();
                    setFault(FAULT_TOPOLOGY, "mains AC still active; gate held LOW");
                    SB_LOGW("CLEAR_FAULTS: mains AC still active under topology fault; gate held LOW");
                } else if (_state == BrewState::FAULT) {
                    if (!g_pressure.isCommFault() && !g_pressure.isOpenWire() && !g_pressure.isOverRange() &&
                        g_pressure.lastBar() < g_config.safetyPressureBar() && !g_psm.acPowerPresent()) {
                        // Brief AC absence (< SB_AC_LOSS_STOP_MS): wait for sustained AC absence.
                        g_psm.forceGateOff();
                        SB_LOGW("CLEAR_FAULTS waiting for sustained AC release");
                    } else if (!g_pressure.isCommFault() && !g_pressure.isOpenWire() && !g_pressure.isOverRange() &&
                        g_pressure.lastBar() < g_config.safetyPressureBar()) {
                        SB_LOGW("Operator clearing FAULT while AC present; releasing gate hold");
                        _shotStopMs = 0;
                        _idleAcActive = false;
                        _idleAcSinceMs = 0;
                        enterState(BrewState::IDLE, "faults cleared by operator");
                        SB_LOGI("Faults cleared");
                    } else {
                        g_psm.forceGateOff();
                        SB_LOGW("CLEAR_FAULTS refused state transition: fault condition still active");
                    }
                } else {
                    SB_LOGI("Faults cleared");
                }
                break;
            }

            case CmdType::ARM: {
                if (_otaMaintOwned || g_ota.isBusy()) {
                    SB_LOGW("ARM refused: OTA maintenance active");
                    break;
                }
                // Refuse ordinary ARM during active operations so console/API ARM can never
                // force the gate off or cancel an in-flight button pulse mid-brew/flush/stop.
                if (_state != BrewState::IDLE && _state != BrewState::FAULT) {
                    SB_LOGW("ARM refused: machine active (%s)", brewStateName(_state));
                    break;
                }
                if (g_psm.isArmed() && g_button.isArmed()) {
                    SB_LOGI("ARM ignored: power stage and virtual button already armed (state=%s)",
                            brewStateName(_state));
                    break;
                }
                if (!g_psm.isArmed()) {
                    g_psm.arm(/*startInhibited=*/true);
                }
                if (!g_button.isArmed()) {
                    g_button.begin();
                }
                const bool safeToRelease = (_state == BrewState::IDLE) && !_simMode &&
                                           !_passthroughHold && !_failedStopHold &&
                                           ((_faults.load(std::memory_order_acquire) & FAULT_TOPOLOGY) == 0);
                if (safeToRelease) {
                    g_psm.releaseGate();
                    if (!g_pid.isManual()) g_psm.setMode(PsmMode::PASSIVE);
                    SB_LOGI("Core 1 armed power stage and released gate (IDLE, no safety holds)");
                } else {
                    g_psm.forceGateOff();
                    SB_LOGW("Core 1 armed power stage with gate inhibited (state=%s holds=%d/%d)",
                            brewStateName(_state), _passthroughHold ? 1 : 0, _failedStopHold ? 1 : 0);
                }
                break;
            }
        }
    }
}

// -------------------------------------------------------------------------------------------------
// 100 Hz Real-Time Control Tick (Core 1)
// -------------------------------------------------------------------------------------------------
void BrewController::tick(uint32_t nowMs) {
    const uint32_t nowUs = micros();
    if (_lastTickUs != 0) {
        const uint32_t periodUs = nowUs - _lastTickUs;
        if (periodUs < _loopUsMin) _loopUsMin = periodUs;
        if (periodUs > _loopUsMax) _loopUsMax = periodUs;
        _loopUsAvg = _loopUsAvg * 0.99f + (float)periodUs * 0.01f;
    }
    _lastTickUs = nowUs;
    _stageUs[0] = nowUs;

    // ONE clock for the whole tick. Every timestamp written during this tick - including those
    // written while the command queue is drained - must come from this value. A second millis()
    // read can be one millisecond later; a stamp taken from it is then "in the future" for the
    // rest of the tick, and every `now - stamp` wraps to ~4.29e9 and reads as "timed out".
    const uint32_t now = nowMs;
    _nowMs = now;
    _tickScaleSnapValid = false;
    _historyDecimate++;
    float dt = (float)(now - _lastTickMs) * 0.001f;
    _lastTickMs = now;
    if (dt <= 0.0f) dt = g_config.cfg().loopDt;
    if (dt > 0.25f)  dt = 0.25f;

    // 0. Serialized OTA maintenance ownership transitions (Core 1 is sole owner of arm/disarm and
    //    physical actuation; process these BEFORE draining commands so START/FLUSH/ARM cannot race).
    //    Self-heal: Core 1 ownership must never outlive the OTA session. g_ota.isBusy() is set
    //    before acquireOtaMaintenance() and cleared only after releaseOtaMaintenance() has been
    //    requested (or on success, never, because the board reboots). If ownership is still held
    //    while no session is busy and no handshake is in flight, the release was lost or timed
    //    out: release it here with a full re-arm so the machine recovers without a reboot.
    //    isBusy() is read first so a release that raced this check is seen as pending below.
    const bool otaIdle = !g_ota.isBusy();
    const bool otaOrphaned = _otaMaintOwned && otaIdle &&
                             _otaMaintReq.load(std::memory_order_acquire) == 0U &&
                             !_otaReleasePending.load(std::memory_order_acquire);
    if (otaOrphaned) {
        SB_LOGW("OTA maintenance ownership orphaned (no OTA session active) - recovering on Core 1");
        _otaReleaseRearm.store(true, std::memory_order_release);
        _otaReleasePending.store(true, std::memory_order_release);
    }
    if (_otaReleasePending.load(std::memory_order_acquire)) {
        _otaMaintOwned = false;
        if (_otaReleaseRearm.load(std::memory_order_acquire)) {
            g_psm.arm(/*startInhibited=*/true);
            g_button.begin();
        }
        const bool safeToRelease = (_state == BrewState::IDLE) && !_simMode &&
                                   !_passthroughHold && !_failedStopHold &&
                                   ((_faults.load(std::memory_order_acquire) & FAULT_TOPOLOGY) == 0);
        if (safeToRelease) {
            g_psm.releaseGate();
            if (!g_pid.isManual()) g_psm.setMode(PsmMode::PASSIVE);
            SB_LOGI("Core 1 released OTA maintenance and authorized gate (IDLE, no safety holds)");
        } else {
            g_psm.forceGateOff();
            SB_LOGW("Core 1 released OTA maintenance with gate inhibited (state=%s holds=%d/%d)",
                    brewStateName(_state), _passthroughHold ? 1 : 0, _failedStopHold ? 1 : 0);
        }
        _otaReleasePending.store(false, std::memory_order_release);
    }
    {
        uint8_t req = 1U;
        if (_otaMaintReq.compare_exchange_strong(req, 4U, std::memory_order_acq_rel)) {
            const bool acActive = g_psm.isArmed() && g_psm.acPowerPresent();
            const bool eligible = (_state == BrewState::IDLE) && !acActive &&
                                  !g_pressure.isCalibrating() &&
                                  !g_button.busy() && !g_button.pending();
            if (eligible) {
                _otaMaintOwned = true;
                if (_simMode.load(std::memory_order_acquire)) {
                    _simMode.store(false, std::memory_order_release);
                    _simWeightOverride.store(false, std::memory_order_release);
                    _simWeightG = 0.0f;
                    _simPressOverride = false;
                    _simPressBar = 0.0f;
                    g_pressure.setSimulator(false);
                }
                g_psm.disarm();
                g_button.disarm();
                g_psm.setDutyPct(0.0f);
                digitalWrite(PIN_PSM_GATE, LOW);
                digitalWrite(PIN_BTN_TRIG, LOW);
                _otaMaintReq.store(2U, std::memory_order_release);
            } else {
                _otaMaintReq.store(3U, std::memory_order_release);
            }
        }
    }

    // 0b. Commit staged pressure configuration updates and zero-pressure calibrations exclusively
    //     on Core 1 while IDLE, clear of AC, SIM, and OTA - strictly BEFORE processCommands()
    //     (START/FLUSH admission) and pressure sampling so live calibration never races a brew.
    {
        const bool allowPressureCommit = (_state == BrewState::IDLE) && !_simMode &&
                                         !g_psm.acPowerPresent() && !_otaMaintOwned && !g_ota.isBusy();
        g_pressure.commitPendingConfigUpdate(allowPressureCommit);
        g_pressure.commitPendingZeroCal(allowPressureCommit);
    }

    // 1. Drain commands from other tasks (on this tick's clock - see above)
    processCommands(now);

#if defined(SB_BENCH) && (SB_BENCH != 0)
    // Bench guard for the one-clock rule: no stamp the state machine compares against may lie
    // ahead of this tick's clock. A signed difference catches it without tripping on wrap-around.
    {
        const uint32_t stamps[] = { _startRequestMs, _shotStartMs, _prepTareMs,
                                    _prepSensorFaultSinceMs, _flushStartMs, _stopRequestMs };
        for (uint32_t st : stamps) {
            if (st != 0 && (int32_t)(st - now) > 0) {
                SB_LOGE("CLOCK: a timestamp is %ld ms ahead of the tick clock - a second "
                        "millis() read has crept in", (long)(int32_t)(st - now));
                break;
            }
        }
    }
#endif

    // 2. Hardware services
    _stageUs[1] = micros();   // commands drained
    // Losing the zero-cross is only unexpected while the controller itself runs the pump. After a
    // stop, or while the machine is in charge, the pulses ending is how pump power is released.
    g_psm.setAcLossExpected(!(_state == BrewState::BREWING || _state == BrewState::STARTING ||
                              _state == BrewState::FLUSHING));
    g_psm.tickWatchdog();
    g_button.service();

    // 3. Pressure sampling.
    _stageUs[2] = micros();   // psm / button serviced
    //    sampleBar() takes its own reading (serviceFast) before filtering, so calling
    //    serviceFast() here as well would sample the sensor twice per 10 ms tick.
    const float p = _simMode ? _simP : g_pressure.sampleBar();
    // Startup blanking: the pressure the profile, the PID and the flow estimate see.
    float pCtl = p;
    if (_pBlankActive) {
        if (_state == BrewState::BREWING) {
            if (_pBlankStartMs == 0) {
                _pBlankStartMs = now;
                _pBlankMinBar  = p;
            }
            if (p < _pBlankMinBar) _pBlankMinBar = p;
            const uint32_t blankElapsed = now - _pBlankStartMs;
            const bool risingAfterVent = (blankElapsed >= SB_PBLANK_MIN_VENT_MS) &&
                                         (p > _pBlankMinBar + 0.2f);
            if (p < SB_PBLANK_RELEASE_BAR || risingAfterVent || blankElapsed >= SB_PBLANK_MAX_MS) {
                _pBlankActive = false;
                _flowRate.reset(p);   // no rate step from the 0 bar the loop was fed
                SB_LOGI("[BREW] Startup pressure blanking ended after %lu ms (%.2f bar)",
                        (unsigned long)blankElapsed, p);
            }
        } else if (_state == BrewState::IDLE) {
            _pBlankActive = false;
        }
        if (_pBlankActive) pCtl = 0.0f;
    }
    // The peak is of the pressure the shot saw, so the trapped line pressure of the startup does not
    // count. The safety checks below keep using the raw p.
    if (pCtl > _peakBar) _peakBar = pCtl;

    const bool  lockout = (uint32_t)(now - _shotStartMs) < ((uint32_t)g_config.cfg().scaleLockoutSec * 1000UL) ||
                          (uint32_t)(now - _shotStartMs) < ((uint32_t)g_config.cfg().preInfusionProtectSec * 1000UL);

    // 3b. Scale link upkeep + predictive-cutoff evaluation (skipped during grouphead flush).
    // Returns ONE coherent ScaleSnapshot captured inside the same _readingsMux section as
    // predictive cutoff so cutoff, profile evaluation, fault reporting, settling and telemetry
    // all operate on the exact same measurement.
    _stageUs[3] = micros();   // pressure sampled
    ScaleSnapshot scaleSnap;
    if (!_flushingSession) {
        const bool scaleBrewing = (_state == BrewState::BREWING);
        // While the post-shot weight is settling the last of the coffee is still arriving, so the
        // scale service keeps the weight flow alive through the tail.
        const bool scaleTail = _settle.active();
        scaleSnap = g_scale.tick(now, g_profile.profile().targetWeightG, scaleBrewing,
                                 scaleBrewing && lockout, scaleTail);
    } else {
        scaleSnap = g_scale.snapshot(now);
    }
    _tickScaleSnap      = scaleSnap;
    _tickScaleSnapValid = true;

    // Diagnostic weight override is isolated strictly to controller simulation mode (_simMode) so
    // it can never fabricate scale freshness during physical brewing.
    const bool  simWOver    = _simWeightOverride.load(std::memory_order_relaxed);
    const bool  scaleFresh  = _simMode ? true : scaleSnap.fresh;
    const float weightG     = _simMode ? (simWOver ? _simWeightG : _simW)
                                       : (scaleSnap.valid ? scaleSnap.grams : 0.0f);
    const float scaleFlowGs = _simMode ? _simWf : (scaleSnap.fresh ? scaleSnap.flowGs : 0.0f);

    // A scale reading that falls back during a shot or its tail is logged (at most 5 per shot, one
    // per second), so a weight that "went backwards" on a screen can be traced to the scale or to
    // the display.
    if (!_flushingSession && !_simMode && scaleSnap.valid &&
        (_state == BrewState::BREWING || _state == BrewState::STOPPING || _settle.active())) {
        if (weightG > _wMaxSeen) {
            _wMaxSeen = weightG;
        } else if (weightG < _wMaxSeen - 0.3f && _wDropLogs < 5 && (uint32_t)(now - _wDropLogMs) >= 1000) {
            _wDropLogMs = now;
            ++_wDropLogs;
            SB_LOGW("[SCALE] weight %.1f g is %.1f g below this shot's highest reading (%.1f g), %.1f s into the shot",
                    weightG, _wMaxSeen - weightG, _wMaxSeen,
                    ((int32_t)(now - _shotStartMs) >= 0) ? (float)(now - _shotStartMs) * 0.001f : 0.0f);
        }
    }

    if (!_flushingSession) {
        const bool scaleBrewing = (_state == BrewState::BREWING);
        if (scaleBrewing && !_simMode && scaleSnap.fresh) {
            _shotHadScale = true;
        }

        // Flag FAULT_SCALE_STALE if a scale that participated in this brew goes stale (>2s) OR
        // disconnects mid-brew.
        const bool scaleDropped   = (scaleSnap.state != ScaleState::CONNECTED &&
                                     scaleSnap.state != ScaleState::STALE);
        const bool scaleStaleLong = (scaleSnap.state == ScaleState::STALE &&
                                     scaleSnap.linkAgeMs > 2000);
        if (scaleBrewing && !_simMode && _shotHadScale && (scaleDropped || scaleStaleLong)) {
            setFault(FAULT_SCALE_STALE, scaleDropped
                     ? "scale disconnected during brew"
                     : "scale readings stale (>2s) during brew");
        } else if ((_faults.load(std::memory_order_acquire) & FAULT_SCALE_STALE) &&
                   (!scaleBrewing || scaleSnap.fresh)) {
            _faults.fetch_and(~FAULT_SCALE_STALE, std::memory_order_acq_rel);
        }

        // 3c. Post-shot weight settling. The window outlives the stop, so this runs in every state:
        // it is what lets the client show the real yield in the cup instead of the cutoff value.
        serviceWeightSettle(now, scaleSnap);

        // 3d. Post-shot tail capture.
        if (_settle.active() && (_historyDecimate % 10 == 0) && _shotStartMs > 0) {
            ShotSample s;
            s.tMs        = ((int32_t)(now - _shotStartMs) > 0) ? (now - _shotStartMs) : 0;
            s.pBar       = _tailHoldPBar;
            s.pTarget    = 0.0f;
            s.flowVirt   = _tailHoldFlowVirt;
            s.psmPct     = 0;
            s.weightG    = weightG;
            s.flowWeight = scaleFlowGs;
            s.phaseIdx   = g_profile.phaseIndex();
            g_history.addTailSample(s);
        }
    }

    // A shot that ended while the tail was still running is only reported now that the yield in
    // the cup is known. Without a tail there is nothing to wait for and this never fires.
    if (_shotPendingSave && !_settle.active()) {
        finalizeShotSave();
    }

    const bool acKnown   = g_psm.acObservationValid();
    const bool acPresent = g_psm.acPowerPresent();
    // How long the mains has been OBSERVED missing without a break. While ZC monitoring is
    // unavailable (disarmed or inside the post-arm observation window), AC state is UNKNOWN and
    // must never accumulate apparent absence toward releasing a safety hold.
    if (!acKnown || acPresent) {
        _acLostSinceValid = false;
        _acLostSinceMs    = 0;
    } else if (!_acLostSinceValid) {
        _acLostSinceValid = true;
        _acLostSinceMs    = now;
    }
    const bool acLostForGood = acKnown && !acPresent && _acLostSinceValid &&
                               (uint32_t)(now - _acLostSinceMs) >= SB_AC_LOSS_STOP_MS;
    const bool owned = (_state == BrewState::BREWING || _state == BrewState::STARTING ||
                        _state == BrewState::FLUSHING);
    const bool stopping = (_state == BrewState::STOPPING);
    const bool machineOwned = (_state == BrewState::IDLE || _state == BrewState::PREPARING ||
                               _state == BrewState::FAULT);
    const bool brewOwned = (_state == BrewState::BREWING ||
                            (_state == BrewState::STARTING && !_flushingSession));

    // Real mains AC always takes priority over software simulation (in ANY simulated state) so
    // physical boiler autofill or manual brewing can never be starved by a simulated session.
    if (_simMode && acPresent) {
        SB_LOGW("Real mains AC detected while SIM mode active in %s - aborting simulation to restore passthrough",
                brewStateName(_state));
        g_profile.stop();
        g_pid.clearManual();
        g_pid.reset(0.0f);
        _flushingSession = false;
        _flushPending = false;
        _simMode.store(false, std::memory_order_release);
        _simWeightOverride.store(false, std::memory_order_release);
        _simWeightG = 0.0f;
        _simPressOverride = false;
        _simPressBar = 0.0f;
        g_pressure.setSimulator(false);
        _simLastActivityMs = 0;
        _simP = _simF = _simW = _simWf = _simV = 0.0f;
        if (_state != BrewState::IDLE) {
            enterState(BrewState::IDLE, "real mains AC detected during simulation");
        } else if (!_otaMaintOwned && !_passthroughHold && !_failedStopHold) {
            g_psm.releaseGate();
            if (!g_pid.isManual()) g_psm.setMode(PsmMode::PASSIVE);
        }
    }

    // 4. Interlock safety evaluations
    _stageUs[4] = micros();   // scale serviced
    if (!_simMode) {
    const float safety = g_config.safetyPressureBar();
    if (p >= safety) {
        if (_overPressureSinceMs == 0) _overPressureSinceMs = now;
        if ((uint32_t)(now - _overPressureSinceMs) > 150) {
            // Evaluate trip action continuously (not gated on the fault bit) so an overpressure
            // that existed before AC appeared still engages the passthrough hold as soon as AC arrives.
            if (owned) {
                enterStopNow(now, "over-pressure cut-off", FAULT_OVER_PRESSURE, "sustained over-pressure");
            } else if (stopping) {
                // Keep gate inhibited and preserve active STOPPING lifecycle (stop ack / retry / shot freeze).
                g_psm.forceGateOff();
                setFault(FAULT_OVER_PRESSURE, "sustained over-pressure");
            } else if (machineOwned && acPresent) {
                engagePassthroughHold(FAULT_OVER_PRESSURE,
                                      "sustained over-pressure during machine-driven pump");
            } else {
                setFault(FAULT_OVER_PRESSURE, "sustained over-pressure");
            }
        }
    } else {
        _overPressureSinceMs = 0;
        if (_faults.load(std::memory_order_acquire) & FAULT_OVER_PRESSURE) {
            _faults.fetch_and(~FAULT_OVER_PRESSURE, std::memory_order_acq_rel);
            SB_LOGI("Pressure normal: FAULT_OVER_PRESSURE cleared");
        }
    }

    const bool commFault = g_pressure.isCommFault();
    const bool openWire  = g_pressure.isOpenWire();

    if (brewOwned && commFault) {
        // ADS1115 I2C dropout already debounced in hal_pressure (~80 ms); cut pump before logging.
        _sensorFaultFromComm = true;
        enterStopNow(now, "ADS1115 I2C dropout cut-off",
                     FAULT_SENSOR_OPEN, "ADS1115 I2C communication lost");
        _sensorOpenWarnActive = false;
        _openWireClearMs = 0;
    } else if (brewOwned && openWire) {
        // The ESP32 owns the pump: an open-wire sensor means we would be flying blind, so this cuts
        // the water and stops the shot.
        if (_sensorOpenSinceMs == 0) _sensorOpenSinceMs = now;
        if ((uint32_t)(now - _sensorOpenSinceMs) > 200) {
            _sensorFaultFromComm = false;
            enterStopNow(now, "sensor open-wire cut-off",
                         FAULT_SENSOR_OPEN, "transducer open-wire detected");
        }
        _sensorOpenWarnActive = false;
        _openWireClearMs = 0;
    } else if (!commFault && !openWire) {
        _sensorOpenSinceMs = 0;
        _sensorFaultFromComm = false;
        if (_faults.load(std::memory_order_acquire) & FAULT_SENSOR_OPEN) {
            _faults.fetch_and(~FAULT_SENSOR_OPEN, std::memory_order_acq_rel);
            SB_LOGI("Transducer signal detected: FAULT_SENSOR_OPEN cleared");
        }
        // Only clear the notice once the signal has been good for a moment. One good sample is not
        // proof: an unconnected input floats and crosses the threshold constantly, so clearing on
        // the first good reading would make the notice flicker on and off.
        if (_sensorOpenWarnActive || _openWireWarnFired) {
            if (_openWireClearMs == 0) {
                _openWireClearMs = now;
            } else if ((uint32_t)(now - _openWireClearMs) >= OPEN_WIRE_CLEAR_MS) {
                _sensorOpenWarnActive = false;
                _openWireWarnFired = false;
                _openWireClearMs = 0;
                _lastOpenWireWarnMs = 0;   // the next episode warns immediately
            }
        }
    } else {
        // Outside controller-owned brew (!brewOwned): only auto-clear FAULT_SENSOR_OPEN here if it
        // was tripped by an ADS1115 I2C communication dropout that has since recovered. Preserve
        // genuine electrical open-wire faults while the transducer remains disconnected.
        if (_sensorFaultFromComm && !commFault && _state != BrewState::FAULT &&
            (_faults.load(std::memory_order_acquire) & FAULT_SENSOR_OPEN)) {
            _sensorFaultFromComm = false;
            _faults.fetch_and(~FAULT_SENSOR_OPEN, std::memory_order_acq_rel);
            SB_LOGI("ADS1115 comm recovered outside brew: FAULT_SENSOR_OPEN cleared");
        }
        // Passthrough: no transducer fitted is a valid configuration, not a fault. Warn once and then
        // at most once a minute, but never cut the machine's own pump.
        _sensorOpenSinceMs = 0;
        _openWireClearMs = 0;
        _sensorOpenWarnActive = true;
        if (!_openWireWarnFired || (uint32_t)(now - _lastOpenWireWarnMs) >= OPEN_WIRE_WARN_INTERVAL_MS) {
            _openWireWarnFired = true;
            _lastOpenWireWarnMs = now;
            SB_LOGW("No transducer signal (%.0f mV at the divider: sensor unpowered, unwired or "
                    "open) - warning only outside a controller-run shot; no transducer fitted is a "
                    "valid configuration", g_pressure.lastMv());
        }
    }

    // Over-range is only interesting while the pump can actually be running: either the ESP32 owns
    // it, or the machine is driving it (passthrough). In neither case should an idle, unpowered
    // sensor raise a fault.
    if (g_pressure.isOverRange() && (owned || stopping || acPresent)) {
        if (_overRangeSinceMs == 0) _overRangeSinceMs = now;
        if ((uint32_t)(now - _overRangeSinceMs) > 200) {
            if (owned) {
                enterStopNow(now, "sensor over-range cut-off",
                             FAULT_SENSOR_OVERRANGE, "transducer voltage saturated / shorted (>3.05V)");
            } else if (stopping) {
                // Keep gate inhibited without interrupting STOPPING shot-completion lifecycle.
                g_psm.forceGateOff();
                setFault(FAULT_SENSOR_OVERRANGE, "transducer voltage saturated / shorted (>3.05V)");
            } else if (machineOwned && acPresent) {
                engagePassthroughHold(FAULT_SENSOR_OVERRANGE,
                                      "sensor saturated / shorted during machine-driven pump");
            } else {
                setFault(FAULT_SENSOR_OVERRANGE, "transducer voltage saturated / shorted (>3.05V)");
            }
        }
    } else if (!g_pressure.isOverRange()) {
        _overRangeSinceMs = 0;
        if (_faults.load(std::memory_order_acquire) & FAULT_SENSOR_OVERRANGE) {
            _faults.fetch_and(~FAULT_SENSOR_OVERRANGE, std::memory_order_acq_rel);
            SB_LOGI("Sensor voltage normal: FAULT_SENSOR_OVERRANGE cleared");
        }
    } else {
        _overRangeSinceMs = 0;
    }
    } // end if (!_simMode)

    // Pressure rate of change for the compliance correction below: slow-filtered and dead-banded
    // (PuckFlowRate, include/pump_physics.h) so the ripple of a steady pressure cannot swing the
    // flow estimate - only a real ramp moves it.
    const float flowDpdt = _flowRate.update(pCtl, dt);

    // Update continuous filtered virtual flow (tau ~ 160 ms at 100 Hz).
    //
    // The pump model gives the PUMP-side flow. While the pressure rises, part of that is stored in
    // the line, the group and the headspace instead of passing the puck, and while it falls the
    // stored water is released through the puck. The compliance correction turns the estimate
    // into the puck-side flow - the quantity a FLOW phase and the flow triggers are about:
    //     Q_puck = Q_pump - C * dP/dt          (C = config.complianceMlPerBar, 0 = off)
    if (_state == BrewState::IDLE) {
        _filteredFlowVirt = 0.0f;
    } else {
        const float pumpFlow = g_pid.virtualFlow(pCtl, (float)g_psm.dutyPct());
        const float rawVirtFlow = complianceCorrectedFlow(pumpFlow, flowDpdt,
                                                          g_config.cfg().complianceMlPerBar);
        constexpr float kFlowAlpha = 0.06f;
        _filteredFlowVirt = kFlowAlpha * rawVirtFlow + (1.0f - kFlowAlpha) * _filteredFlowVirt;
    }

    // The gauges the post-shot tail will hold.
    //
    // They follow the live readings for as long as the pump is running, and they are frozen from
    // the moment the pump stops: the line pressure falls away and the flow reads zero, and the
    // tail shows the shot as it ended rather than that collapse. The weight is not part of this -
    // the last of the coffee is still arriving, so the tail keeps carrying it to the yield.
    shotTailHoldGauges(p, _filteredFlowVirt,
                       (_state == BrewState::BREWING || _state == BrewState::STARTING),
                       _tailHoldPBar, _tailHoldFlowVirt);

    // 5. State Machine
    _stageUs[5] = micros();   // interlocks evaluated
    switch (_state) {
        case BrewState::IDLE:
            if (_simMode) {
                if (_simLastActivityMs == 0) _simLastActivityMs = now;
                if ((uint32_t)(now - _simLastActivityMs) >= SIM_INACTIVITY_TIMEOUT_MS) {
                    SB_LOGW("SIM mode idle for %lu s - auto-exiting to restore normal passthrough",
                            (unsigned long)(SIM_INACTIVITY_TIMEOUT_MS / 1000UL));
                    _simMode.store(false, std::memory_order_release);
                    _simWeightOverride.store(false, std::memory_order_release);
                    _simWeightG = 0.0f;
                    _simPressOverride = false;
                    _simPressBar = 0.0f;
                    g_pressure.setSimulator(false);
                    _simLastActivityMs = 0;
                    if (!_otaMaintOwned && !_passthroughHold && !_failedStopHold) {
                        g_psm.releaseGate();
                        if (!g_pid.isManual()) g_psm.setMode(PsmMode::PASSIVE);
                    }
                    break;
                }
                _simP  = _simPressOverride ? _simPressBar : 0.0f;
                _simF  = 0.0f;
                _simW  = 0.0f;
                _simWf = 0.0f;
                _simR  = 0.11f;
                _simV  = 0.0f;
                g_psm.forceGateOff();
                break;
            }

            if (g_pid.isManual()) {
                g_psm.setMode(PsmMode::PROFILE);
                g_psm.setDutyPct(g_pid.manualPct());
            } else {
                g_psm.setMode(PsmMode::PASSIVE);
            }

            if (acPresent) {
                if (!_idleAcActive) {
                    _idleAcActive = true;
                    _idleAcSinceMs = now;
                    _idleStartMs = now;
                    _historyDecimate = 0; // R3-08: clean 100 ms alignment for passive capture
                    _peakBar = 0.0f; // R2-12: reset peakBar on passive shot start
                    g_history.resetCapture("passive", "Passive Manual/Autofill",
                                           ShotMeta{ShotOrigin::Passive, false, g_scale.connected()}); // R2-12: dedicated passive profile
                    SB_LOGI("Mains AC active in IDLE: machine autofill / manual bypass (100%% passthrough)");
                }

                // A5: Topology check (CR-02, NX-06, R2-04, R3-12)
                const uint32_t topTimeoutMs = (uint32_t)(g_config.cfg().topologyTimeoutSec ? g_config.cfg().topologyTimeoutSec : 120) * 1000UL;
                if (_idleAcSinceMs != 0 && (now - _idleAcSinceMs > topTimeoutMs)) {
                    setFault(FAULT_TOPOLOGY, "suspected permanent mains AC in IDLE");
                    g_psm.forceGateOff();
                    enterState(BrewState::FAULT, "suspected permanent mains AC fault");
                    break;
                }

                // B3: Passive shot observation (R2-05: decimated to 10 Hz so 900 samples = 90 s)
                if (g_history.captureActive() && (_historyDecimate % 10 == 0)) {
                    ShotSample s;
                    s.tMs        = ((int32_t)(now - _idleStartMs) > 0) ? (now - _idleStartMs) : 0;
                    s.pBar       = p;
                    s.pTarget    = 0.0f;
                    s.flowVirt   = 0.0f;
                    s.psmPct     = 100;
                    s.weightG    = weightG;
                    s.flowWeight = scaleFlowGs;
                    s.phaseIdx   = 0;
                    g_history.addSample(s);
                }
            } else {
                if (_idleAcActive) {
                    _idleAcActive = false;
                    const uint32_t durMs = ((int32_t)(now - _idleStartMs) > 0) ? (now - _idleStartMs) : 0;
                    SB_LOGI("Mains AC dropped in IDLE: boiler fill / manual pump complete (dur=%lums)", (unsigned long)durMs);
                    if (durMs >= 5000 && _eventQueue) {
                        _shotCount++;
                        // The curve is frozen so that the next shot can start capturing straight
                        // away while this one is still waiting to be written to flash.
                        g_history.freezeShot(durMs);
                        _shotPendingSave    = true;
                        _pendingShotDurMs   = durMs;
                        _pendingShotPeakBar = _peakBar;
                        _settledYieldG      = g_history.doseG();
                        finalizeShotSave();
                    }
                    _idleAcSinceMs = 0;
                }
            }
            break;

        case BrewState::PREPARING:
            // The pre-brew gate. Nothing is driven here - the controller only verifies the
            // hardware and waits for the scale tare to be confirmed.
            servicePreBrew(now);
            break;

        case BrewState::STARTING:
            if (_simMode) {
                enterState(BrewState::BREWING, "simulation mode active");
                break;
            }
            g_psm.setDutyPct(0.0f);
            if (acPresent && g_psm.brewConfirmed()) {
                if (_flushPending) {
                    _flushPending = false;
                    _flushUntilMs = now + _flushDurationMs;
                    _flushStartMs = now;
                    _flushStopRequested = false;
                    enterState(BrewState::FLUSHING, "ZC burst acknowledged flush start");
                } else {
                    enterState(BrewState::BREWING, "ZC burst acknowledged soft start");
                }
            } else if (now - _startRequestMs > (uint32_t)g_config.cfg().buttonAckTimeoutMs) {
                _flushPending = false;
                setFault(FAULT_BTN_NO_ACK, "no ZC burst within button ack window");
                g_button.abort();
                enterState(BrewState::FAULT, "soft start not acknowledged");
            }
            break;

        case BrewState::FLUSHING: {
            if (_simMode) {
                _simLastActivityMs = now;
                g_psm.forceGateOff();
                _simP = _simPressOverride ? _simPressBar : 9.0f;
                _simF = 5.5f;
                if ((int32_t)(now - _flushUntilMs) >= 0 && !_flushStopRequested) {
                    _flushStopRequested = true;
                    enterStopNow(now, "flush complete");
                }
                break;
            }

            // A rinse, not a shot: a fixed low duty, no PID, no profile, no weight cutoff.
            g_psm.setDutyPct(_flushDutyPct);

            // The machine released the pump on its own (its own timeout or the brew switch).
            if (acLostForGood && (uint32_t)(now - _flushStartMs) > 500) {
                g_psm.forceGateOff();
                _shotStopMs = now;
                _stopPulseRetried = false;
                enterState(BrewState::STOPPING, "flush ended (AC lost)");
                break;
            }

            if ((int32_t)(now - _flushUntilMs) >= 0 && !_flushStopRequested) {
                _flushStopRequested = true;   // ask once, not every tick
                SB_LOGI("Flush complete (%u ms) - stopping.", (unsigned)_flushDurationMs);
                enterStopNow(now, "flush complete");
            }
            break;
        }

        case BrewState::BREWING: {
            if (_simMode) {
                _simLastActivityMs = now;
                g_psm.forceGateOff();

                // Absolute maximum brew time limit (120 s)
                if ((uint32_t)(now - _shotStartMs) > 120000UL) {
                    enterStopNow(now, "max brew time limit");
                    break;
                }

                // Target setpoint from profile engine (in simulation mode, pass isSimulation = true)
                const float simWeight = simWOver ? _simWeightG : _simW;
                const float target = g_profile.tick(_simP, simWeight, _simF, now, true);
                const Phase& curPhase = g_profile.currentPhase();

                float targetP = 0.0f;
                if (curPhase.mode == PhaseMode::PRESSURE) {
                    targetP = target;
                } else if (curPhase.mode == PhaseMode::FLOW) {
                    if (target <= 0.01f || curPhase.maxPsmPct == 0) {
                        targetP = 0.0f;
                    } else {
                        // Flow control mode (ml/s target): invert Q = sqrt(P / R) -> P = Q^2 * R
                        targetP = constrain(target * target * _simR, 0.0f, 11.5f);
                    }
                } else if (curPhase.mode == PhaseMode::POWER) {
                    if (target <= 0.05f || curPhase.maxPsmPct == 0) {
                        // Zero-Power Bloom: pump off, pressure bleeds smoothly
                        targetP = 0.0f;
                    } else {
                        // Duty percentage % (0..100%)
                        const float cappedDuty = constrain(target, 0.0f, (float)curPhase.maxPsmPct);
                        targetP = (cappedDuty / 100.0f) * 9.5f;
                    }
                } else { // PhaseMode::PAUSE
                    targetP = 0.0f;
                }

                if (_simPressOverride) {
                    _simP = _simPressBar;
                } else {
                    // First-order pressure lag (tau ~ 0.12s at 100 Hz)
                    _simP += (targetP - _simP) * 0.08f;
                    if (_simP < 0.01f) _simP = 0.0f;
                }
                if (_simP > _peakBar) _peakBar = _simP;

                // 3. Torricelli / Darcy's Law Approximation: Q = sqrt(P / R)
                const float rawF = (_simP > 0.01f) ? sqrtf(_simP / std::max(0.05f, _simR)) : 0.0f;

                // 1. Dynamic Puck Resistance (R): increases monotonically with cumulative water
                //    volume (_simV) as grounds swell, and applied pressure (_simP) as the bed compacts
                const float vNorm = _simV / 13.5f;
                const float rNorm = _simR / 1.85f;
                const float dR_swell = (0.052f * rawF) / (1.0f + vNorm * vNorm);
                const float dR_press = (0.0075f * _simP * _simP) / (1.0f + rNorm * rNorm * rNorm);
                _simR += (dR_swell + dR_press) * dt;

                // 2. Low-Pass EMA Filter on Flow:
                //    At 100 Hz control tick, alpha = 0.04 yields an effective per-packet smoothing
                //    of ~0.185 at the 20 Hz WebSocket telemetry rate, rounding off sharp corners.
                constexpr float kFlowEmaAlpha = 0.04f;
                _simF = kFlowEmaAlpha * rawF + (1.0f - kFlowEmaAlpha) * _simF;
                if (_simF < 0.01f) _simF = 0.0f;

                // Integrate water volume delivered into puck and compute cup yield after headspace saturation
                _simV += _simF * dt;
                const float satNorm = constrain((_simV - 11.5f) / 9.5f, 0.0f, 1.0f);
                const float sat = satNorm * satNorm * (3.0f - 2.0f * satNorm);
                const float targetWf = (_simP > 0.1f) ? (_simF * sat * 0.95f) : 0.0f;
                _simWf = 0.05f * targetWf + 0.95f * _simWf;
                if (_simWf < 0.01f) _simWf = 0.0f;
                _simW += _simWf * dt;

                // Gravimetric cutoff
                const float simYieldNow = simWOver ? _simWeightG : _simW;
                float targetWeight = g_profile.profile().targetWeightG;
                if (targetWeight > 0.0f && simYieldNow >= targetWeight) {
                    enterStopNow(now, "weight target reached");
                    break;
                }

                // Profile complete
                if (!g_profile.running() && g_profile.finished()) {
                    enterStopNow(now, "profile complete");
                    break;
                }

                // Capture shot sample (decimated to 10 Hz)
                if (g_history.captureActive() && (_historyDecimate % 10 == 0)) {
                    ShotSample s;
                    s.tMs        = ((int32_t)(now - _shotStartMs) > 0) ? (now - _shotStartMs) : 0;
                    s.pBar       = _simP;
                    s.pTarget    = target;
                    s.flowVirt   = _simF;
                    s.psmPct     = (_simP > 0.05f) ? 100 : 0;
                    s.weightG    = simYieldNow;
                    s.flowWeight = _simWf;
                    s.phaseIdx   = g_profile.phaseIndex();
                    g_history.addSample(s);
                }
                break;
            }

            // Absolute maximum brew time limit (120 s): cut gate FIRST before fault logging/events.
            if ((uint32_t)(now - _shotStartMs) > 120000UL) {
                enterStopNow(now, "max brew time limit",
                             FAULT_MAX_TIME, "max brew time 120s exceeded");
                break;
            }

            // AC loss mid-shot: physical button switch released or machine auto-stopped
            if (acLostForGood && (uint32_t)(now - _shotStartMs) > 500) {
                SB_LOGI("Mains gone for %lu ms - the machine released the pump",
                        (unsigned long)(uint32_t)(now - _acLostSinceMs));
                g_psm.forceGateOff();
                _shotStopMs = now;
                _stopPulseRetried = false;
                enterState(BrewState::STOPPING, "physical button released (AC lost)");
                break;
            }

            // Calculate target and flow (normalized to ml/s; espresso density ~ 1.03 g/ml)
            const float cupFlowMlS  = scaleFlowGs / SB_ESPRESSO_DENSITY_G_PER_ML;
            const float flowMlPerSec = (scaleFresh && scaleFlowGs > 0.001f)
                                     ? cupFlowMlS
                                     : _filteredFlowVirt;

            const float target = g_profile.tick(pCtl, weightG, flowMlPerSec, now, false, scaleFresh);
            const Phase& curPhase = g_profile.currentPhase();

            float duty = 0.0f;
            if (g_pid.isManual()) {
                duty = g_pid.manualPct();
            } else if (curPhase.mode == PhaseMode::FLOW) {
                if (target <= 0.01f || curPhase.maxPsmPct == 0) {
                    duty = 0.0f;
                } else {
                    // Feed-forward from the pump model: the duty that delivers the target flow at
                    // the pressure the line is at right now. It used to be a fixed line
                    // (18 %/(ml/s) * target + 15 %) that ignored both the pump preset and the
                    // back-pressure, and asked 51 % for a 2 ml/s target at 6 bar where the Ulka EX5
                    // model needs 26 %.
                    const float ffDuty = constrain(g_pid.flowFeedForward(target, pCtl), 0.0f,
                                                   (float)curPhase.maxPsmPct);
                    // The proportional term trims what the model gets wrong, against the measured
                    // cup flow when a scale reports one and the puck-flow estimate otherwise.
                    const float flowErr = target - flowMlPerSec;
                    duty = constrain(ffDuty + flowErr * 12.0f, 0.0f, (float)curPhase.maxPsmPct);
                }
                // Pressure limit: run the pressure loop on the limit alongside and take the lower
                // duty, so a choking puck cannot drive the pressure past it.
                if (curPhase.pressureLimit > 0.0f) {
                    const float pDuty = g_pid.update(pCtl, curPhase.pressureLimit, curPhase.maxPsmPct, dt);
                    if (pDuty < duty) duty = pDuty;
                }
            } else if (curPhase.mode == PhaseMode::POWER) {
                duty = constrain(target, 0.0f, (float)curPhase.maxPsmPct);
            } else if (curPhase.mode == PhaseMode::PAUSE) {
                duty = 0.0f;
            } else { // PhaseMode::PRESSURE
                // Flow limit: the duty the pump model needs to deliver the limit at the current
                // pressure becomes the phase's power ceiling (a gentle fill / pre-infusion that
                // behaves the same on any pump, unlike a raw power percentage).
                uint8_t ceiling = curPhase.maxPsmPct;
                if (curPhase.flowLimit > 0.0f) {
                    const float limDuty = g_pid.flowFeedForward(curPhase.flowLimit, pCtl);
                    if (limDuty < (float)ceiling) ceiling = (uint8_t)(limDuty + 0.5f);
                }
                duty = g_pid.update(pCtl, target, ceiling, dt);
            }
            g_psm.setDutyPct(duty);

            // Pump model calibration: compare the model with the cup while the shot is steady
            // (src/control/flow_calibration.h). The model flow is the pump-side flow without the
            // compliance correction - in a steady state the two are the same, and the gate below
            // only lets steady ticks through.
            _flowCal.addTick(scaleFresh && !lockout && !g_pid.isManual(),
                             pCtl, _flowRate.filteredRate(),
                             g_pid.virtualFlow(pCtl, (float)g_psm.dutyPct()), cupFlowMlS);

            // Weight cutoff (the scale was already serviced in step 3b of this cycle)
            if (g_scale.takeCutoffSignal()) {
                // Remembered so the drip that follows can be measured against the cutoff point
                // and the lag learned from it (finalizeShotSave).
                _stoppedByWeightCutoff = true;
                enterStopNow(now, "weight target reached");
                break;
            }

            // Profile complete
            if (!g_profile.running() && g_profile.finished()) {
                enterStopNow(now, "profile complete");
                break;
            }

            // Capture shot sample (R2-05: decimated to 10 Hz so 900 samples = 90 s)
            if (g_history.captureActive() && (_historyDecimate % 10 == 0)) {
                ShotSample s;
                s.tMs        = ((int32_t)(now - _shotStartMs) > 0) ? (now - _shotStartMs) : 0;
                s.pBar       = p;
                s.pTarget    = target;
                s.flowVirt   = _filteredFlowVirt;
                s.psmPct     = (uint8_t)(g_psm.dutyPct() + 0.5f);
                s.weightG    = weightG;
                s.flowWeight = scaleFlowGs;
                s.phaseIdx   = g_profile.phaseIndex();
                g_history.addSample(s);
            }
            break;
        }

        case BrewState::STOPPING:
            g_psm.forceGateOff();
            if (_simMode) {
                _simLastActivityMs = now;
                if (_flushingSession) {
                    _flushingSession = false;
                    _shotStopMs = _shotStartMs;
                    enterState(BrewState::IDLE, "simulated flush complete");
                    break;
                }
                _shotCount++;
                const uint32_t durMs = ((int32_t)(_shotStopMs - _shotStartMs) > 0) ? (_shotStopMs - _shotStartMs) : 0;
                g_profile.stop();
                g_pid.reset(0.0f);
                const float simFinalW = simWOver ? _simWeightG : _simW;
                SB_LOGI("[STOP] %s - %.1f g in %.1f s (simulation, peak %.2f bar)",
                        _stopReason, simFinalW, durMs / 1000.0f, _peakBar);
                // A simulated shot has no scale, so there is no post-shot tail to wait for.
                g_history.freezeShot(durMs);
                _shotPendingSave    = true;
                _pendingShotDurMs   = durMs;
                _pendingShotPeakBar = _peakBar;
                _settledYieldG      = simFinalW;
                finalizeShotSave();
                enterState(BrewState::IDLE, "simulation shot complete");
                break;
            }

            // Require sustained AC absence (SB_AC_LOSS_STOP_MS) before releasing the gate latch
            // and returning to IDLE/PASSIVE, so a brief ZC dropout cannot restore pump passthrough.
            if (acLostForGood) {
                if (_flushingSession) {
                    _flushingSession = false;
                    _shotStopMs = _shotStartMs;
                    g_pid.reset(g_pressure.lastBar());
                    enterState(BrewState::IDLE, "flush complete (machine released pump power)");
                    break;
                }
                _shotCount++;
                const uint32_t durMs = ((int32_t)(_shotStopMs - _shotStartMs) > 0) ? (_shotStopMs - _shotStartMs) : 0;
                g_profile.stop();
                g_pid.reset(g_pressure.lastBar());

                // The curve is frozen here, while it still belongs to this shot: the ledger entry
                // is written a moment later, once the post-shot tail has run out, and by then the
                // next shot may already be capturing. The shot's own brewing time is passed in, so
                // the tail samples that follow cannot stretch it.
                g_history.freezeShot(durMs);

                const float doseG = g_history.doseG();
                SB_LOGI("[STOP] %s - %.1f g in %.1f s (peak %.2f bar, ended in phase %u '%s')",
                        _stopReason, doseG, durMs / 1000.0f, _peakBar,
                        (unsigned)(g_profile.phaseIndex() + 1), g_profile.phaseName());

                // The completion is held back until the tail has run out, so the ledger and the
                // clients are told the yield that ended up in the cup. With no scale there is no
                // tail to wait for, and the shot is final right away.
                _shotPendingSave    = true;
                _pendingShotDurMs   = durMs;
                _pendingShotPeakBar = _peakBar;
                _settledYieldG      = doseG;
                if (!_settle.active()) {
                    finalizeShotSave();
                }
                enterState(BrewState::IDLE, "machine released pump power");
            } else if (_stopRequestValid && (uint32_t)(now - _stopRequestMs) > 3000) {
                // AC still active after 3s: retry virtual button pulse once
                if (!_stopPulseRetried) {
                    _stopPulseRetried = true;
                    g_button.requestPulse(ButtonPurpose::STOP);
                    SB_LOGW("AC still active after 3s in STOPPING - retrying button pulse");
                } else if ((uint32_t)(now - _stopRequestMs) > 5000) {
                    _failedStopHold = true;
                    setFault(FAULT_BTN_NO_ACK, "AC remained active after stop pulse");
                    enterState(BrewState::FAULT, "stop pulse not acknowledged");
                }
            }
            break;

        case BrewState::FAULT:
            g_psm.forceGateOff();
            {
                const uint32_t holdMs = (_faults.load(std::memory_order_acquire) & FAULT_BTN_NO_ACK)
                                      ? FAULT_BTN_HOLD_MS : FAULT_AUTO_CLEAR_MS;
                if (acLostForGood && canReleaseSafetyHolds(now) &&
                    (uint32_t)(now - _faultEnteredMs) >= holdMs) {
                    _shotStopMs = 0;
                    _stopRequestValid = false;
                    _stopRequestMs = 0;
                    _failedStopHold = false;
                    if (!_passthroughHold) {
                        _faults.store(FAULT_NONE, std::memory_order_release);
                        _sensorFaultFromComm = false;
                    }
                    enterState(BrewState::IDLE, "fault cleared, machine idle");
                }
            }
            break;
    }

    // Publish control-task heartbeat AFTER pressure sampling, safety interlocks, and state-machine
    // duty outputs have completed for this tick so a stalled control cycle cannot renew PROFILE drive.
    g_psm.feedControlHeartbeat();

    // 6. Refresh Telemetry snapshot double-buffer (lock-free seqlock)
    _stageUs[6] = micros();   // state machine done
    Telemetry t;
    const bool flushActive = _flushingSession &&
                             (_state == BrewState::STARTING || _state == BrewState::FLUSHING || _state == BrewState::STOPPING);
    const bool shotRunning = !_flushingSession && (_state == BrewState::BREWING || _state == BrewState::STOPPING);
    const bool shotPending = !_flushingSession && (_state == BrewState::PREPARING || _state == BrewState::STARTING);
    if (_state == BrewState::FLUSHING && (int32_t)(_flushUntilMs - now) > 0) {
        t.flushRemMs = _flushUntilMs - now;
    } else if (_flushingSession && _state == BrewState::STARTING) {
        t.flushRemMs = _flushDurationMs;
    } else {
        t.flushRemMs = 0;
    }
    if (flushActive) {
        t.tMs = t.flushRemMs;
    } else if (shotRunning && _shotStartMs > 0 && (int32_t)(now - _shotStartMs) >= 0) {
        t.tMs = now - _shotStartMs;
    } else if (!shotPending && _shotStartMs > 0 && (int32_t)(_shotStopMs - _shotStartMs) > 0) {
        t.tMs = _shotStopMs - _shotStartMs;   // the frozen final duration of the last shot
    } else {
        t.tMs = 0;
    }
    t.state      = flushActive ? BrewState::FLUSHING : _state.load();
    t.pumpOwner  = pumpOwner();
    t.psmMode    = g_psm.mode();
    t.phaseIdx   = g_profile.phaseIndex();
    strlcpy(t.phaseName, g_profile.phaseName(), sizeof(t.phaseName));
    strlcpy(t.profileId, g_profile.profile().id[0] ? g_profile.profile().id : "default", sizeof(t.profileId));
    strlcpy(t.profileName, g_profile.profile().name[0] ? g_profile.profile().name : "Default", sizeof(t.profileName));
    // Display: the same blanked value the control path sees, so the live graph does not show the
    // trapped line pressure as if it were pressure at the puck. The history keeps the raw reading.
    t.pBar       = _simMode ? _simP : pCtl;
    t.pTarget    = g_profile.currentTarget();
    t.flowVirt   = _simMode ? _simF : _filteredFlowVirt;
    t.psmPct     = _simMode ? (_state == BrewState::BREWING && _simP > 0.05f ? 100 : 0) : (uint8_t)(g_psm.dutyPct() + 0.5f);
    const float dispWeightG = _simMode ? (simWOver ? _simWeightG : _simW) : weightG;
    t.weightG    = dispWeightG;
    t.flowWeight = _simMode ? _simWf : scaleFlowGs;
    t.scaleConn  = _simMode ? true : (scaleSnap.state == ScaleState::CONNECTED);
    t.scaleBat   = _simMode ? 100 : scaleSnap.battery;
    t.acHz       = (uint8_t)g_psm.mainsHz();
    t.phasePct   = (uint8_t)(g_profile.phaseProgress() * 100.0f);
    const float rawDoseX10 = dispWeightG * 10.0f;
    t.doseG      = (rawDoseX10 > 0.0f) ? (uint16_t)(rawDoseX10 > 65535.0f ? 65535.0f : rawDoseX10) : 0;
    t.faults     = _faults.load(std::memory_order_acquire);
    t.weightSettling = _settle.active() && !_flushingSession;
    t.sensorOpenWarn = _sensorOpenWarnActive;

    // C-04: Odd/even seqlock with release barriers so readers never see a torn Telemetry struct
    const uint32_t seq = _telemetrySeq.load(std::memory_order_relaxed);
    const uint32_t nextSlot = ((seq >> 1) + 1U) & 1U;
    _telemetrySeq.store(seq + 1U, std::memory_order_release);
    std::atomic_thread_fence(std::memory_order_acq_rel);
    _telemetryBuf[nextSlot] = t;
    std::atomic_thread_fence(std::memory_order_acq_rel);
    _telemetrySeq.store(seq + 2U, std::memory_order_release);
}

// -------------------------------------------------------------------------------------------------
// JSON command dispatcher
// -------------------------------------------------------------------------------------------------
bool BrewController::handleJsonCommand(const char* json, String& response) {
    DynamicJsonDocument doc(512);
    if (deserializeJson(doc, json)) {
        response = "{\"ok\":false,\"err\":\"malformed json\"}";
        return false;
    }

    const char* cmd = doc["cmd"] | "";

    if (strcmp(cmd, "START") == 0) {
        char err[64] = {0};
        if (requestStart(err, sizeof(err))) {
            response = "{\"ok\":true,\"cmd\":\"START\"}";
            return true;
        } else {
            response = String("{\"ok\":false,\"cmd\":\"START\",\"err\":\"") + (err[0] ? err : "busy") + "\"}";
            return false;
        }
    }
    if (strcmp(cmd, "STOP") == 0) {
        const char* reason = doc["reason"] | "remote stop";
        if (requestStop(reason)) {
            response = "{\"ok\":true,\"cmd\":\"STOP\"}";
            return true;
        } else {
            response = "{\"ok\":false,\"cmd\":\"STOP\",\"err\":\"not running\"}";
            return false;
        }
    }
    if (strcmp(cmd, "FLUSH") == 0) {
        char err[64] = {0};
        const float secs = doc.containsKey("sec") ? doc["sec"].as<float>() : 5.0f;
        if (requestFlush(secs, err, sizeof(err))) {
            response = "{\"ok\":true,\"cmd\":\"FLUSH\"}";
            return true;
        }
        response = String("{\"ok\":false,\"cmd\":\"FLUSH\",\"err\":\"") + (err[0] ? err : "busy") + "\"}";
        return false;
    }
    if (strcmp(cmd, "TARE") == 0) {
        char err[64] = {0};
        if (requestTare(err, sizeof(err))) {
            response = "{\"ok\":true,\"cmd\":\"TARE\"}";
            return true;
        }
        response = String("{\"ok\":false,\"cmd\":\"TARE\",\"err\":\"") + (err[0] ? err : "busy") + "\"}";
        return false;
    }
    if (strcmp(cmd, "NEXT_PHASE") == 0) {
        requestNextPhase();
        response = "{\"ok\":true,\"cmd\":\"NEXT_PHASE\"}";
        return true;
    }
    if (strcmp(cmd, "OVERRIDE_PRESSURE") == 0) {
#if defined(SB_BENCH) && (SB_BENCH != 0)
        if (!doc.containsKey("bar")) {
            clearPressureOverride();
            response = "{\"ok\":true,\"override\":false}";
        } else {
            const float bar = doc["bar"].as<float>();
            setPressureOverride(bar);
            response = "{\"ok\":true,\"override\":true,\"bar\":" + String(bar, 2) + "}";
        }
        return true;
#else
        response = "{\"ok\":false,\"cmd\":\"OVERRIDE_PRESSURE\",\"err\":\"bench feature disabled\"}";
        return false;
#endif
    }
    if (strcmp(cmd, "MANUAL_POWER") == 0) {
#if defined(SB_BENCH) && (SB_BENCH != 0)
        if (!doc.containsKey("pct")) {
            clearManualPower();
            response = "{\"ok\":true,\"manual\":false}";
        } else {
            const float pct = doc["pct"].as<float>();
            setManualPower(pct);
            response = "{\"ok\":true,\"manual\":true,\"pct\":" + String(pct, 0) + "}";
        }
        return true;
#else
        response = "{\"ok\":false,\"cmd\":\"MANUAL_POWER\",\"err\":\"bench feature disabled\"}";
        return false;
#endif
    }
    if (strcmp(cmd, "CLEAR_FAULTS") == 0) {
        clearFaults();
        response = "{\"ok\":true}";
        return true;
    }
    if (strcmp(cmd, "USE") == 0 || strcmp(cmd, "LOAD_PROFILE") == 0) {
        const char* id = doc["id"] | "";
        const size_t idLen = strlen(id);
        bool validId = (idLen > 0 && idLen <= 32);
        for (size_t i = 0; validId && i < idLen; ++i) {
            const char ch = id[i];
            if (!isalnum((unsigned char)ch) && ch != '_' && ch != '-') validId = false;
        }
        if (!validId) {
            response = "{\"ok\":false,\"cmd\":\"USE\",\"err\":\"invalid profile id\"}";
            return false;
        }
        char path[64];
        snprintf(path, sizeof(path), "/profiles/%s.json", id);
        String body;
        if (LittleFS.exists(path)) {
            File pf = LittleFS.open(path, "r");
            if (pf) {
                const size_t fsize = pf.size();
                if (fsize == 0 || fsize > 16384) {
                    pf.close();
                    response = "{\"ok\":false,\"cmd\":\"USE\",\"err\":\"profile file invalid size\"}";
                    return false;
                }
                body = pf.readString();
                pf.close();
            }
        } else {
            const char* preset = ProfileEngine::getPresetJson(id);
            if (preset) body = preset;
        }
        if (!body.length()) {
            response = "{\"ok\":false,\"cmd\":\"USE\",\"err\":\"profile not found\"}";
            return false;
        }
        std::unique_ptr<Profile> checkP(new (std::nothrow) Profile{});
        if (!checkP) {
            response = "{\"ok\":false,\"cmd\":\"USE\",\"err\":\"out of memory\"}";
            return false;
        }
        char perr[64] = {0};
        if (!g_profile.parseJson(body.c_str(), *checkP, perr, sizeof(perr))) {
            response = String("{\"ok\":false,\"cmd\":\"USE\",\"err\":\"invalid profile: ") +
                       (perr[0] ? perr : "parse failed") + "\"}";
            return false;
        }
        // Core 1 activates the profile and emits EventType::PROFILE_ACTIVATED so Core 0 persists
        // /profiles/index.json only after activation actually succeeds.
        if (loadProfile(id)) {
            response = String("{\"ok\":true,\"cmd\":\"USE\",\"id\":\"") + id + "\"}";
            return true;
        } else {
            response = "{\"ok\":false,\"cmd\":\"USE\",\"err\":\"failed to queue profile load\"}";
            return false;
        }
    }
    if (strcmp(cmd, "SIM") == 0) {
        const bool sim = doc["on"].as<bool>();
        if (g_ota.isBusy()) {
            response = "{\"ok\":false,\"cmd\":\"SIM\",\"err\":\"OTA update in progress\"}";
            return false;
        }
        if (_state != BrewState::IDLE) {
            response = "{\"ok\":false,\"cmd\":\"SIM\",\"err\":\"cannot toggle sim while machine is active\"}";
            return false;
        }
        if (sim && (_faults.load(std::memory_order_acquire) != FAULT_NONE ||
                    g_psm.acPowerPresent() || g_pressure.isCalibrating())) {
            response = "{\"ok\":false,\"cmd\":\"SIM\",\"err\":\"cannot enable sim while faulted, calibrating, or pumping\"}";
            return false;
        }
        setSimulationMode(sim);
        response = String("{\"ok\":true,\"cmd\":\"SIM\",\"sim\":") + (sim ? "true" : "false") + "}";
        return true;
    }

    response = "{\"ok\":false,\"err\":\"unknown command\"}";
    return false;
}

BrewController g_brew;