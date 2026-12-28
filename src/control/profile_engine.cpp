// =================================================================================================
//  profile_engine.cpp - see profile_engine.h
// =================================================================================================

#include "profile_engine.h"
#include "logger.h"
#include "config_schema.h"

#include <ArduinoJson.h>
#include <FS.h>
#include <LittleFS.h>
#include <memory>
#include <new>

#define PROFILE_DIR   "/profiles"
#define PROFILE_INDEX "/profiles/index.json"

// -------------------------------------------------------------------------------------------------
// Shared helpers declared in profile_types.h
// -------------------------------------------------------------------------------------------------
const char* curveName(Curve c) {
    switch (c) {
        case Curve::LINEAR:      return "linear";
        case Curve::EASE_IN:     return "ease_in";
        case Curve::EASE_OUT:    return "ease_out";
        case Curve::EASE_IN_OUT: return "ease_in_out";
        case Curve::INSTANT:     return "instant";
        case Curve::CONSTANT:    return "constant";
    }
    return "linear";
}

const char* triggerName(TriggerType t) {
    switch (t) {
        case TriggerType::PRESSURE_GE: return "pressure_ge";
        case TriggerType::PRESSURE_LE: return "pressure_le";
        case TriggerType::WEIGHT_GE:   return "weight_ge";
        case TriggerType::WEIGHT_LE:   return "weight_le";
        case TriggerType::TIME_SEC:    return "time_sec";
        case TriggerType::FLOW_GE:     return "flow_ge";
        case TriggerType::FLOW_LE:     return "flow_le";
    }
    return "time_sec";
}

const char* modeName(PhaseMode m) {
    switch (m) {
        case PhaseMode::PRESSURE: return "pressure";
        case PhaseMode::POWER:    return "power";
        case PhaseMode::PAUSE:    return "pause";
        case PhaseMode::FLOW:     return "flow";
    }
    return "pressure";
}

bool parseTriggerType(const char* s, TriggerType& out) {
    if (!s) return false;
    static const struct { const char* n; TriggerType t; } tbl[] = {
        {"pressure_ge", TriggerType::PRESSURE_GE},
        {"pressure_le", TriggerType::PRESSURE_LE},
        {"weight_ge",   TriggerType::WEIGHT_GE},
        {"weight_le",   TriggerType::WEIGHT_LE},
        {"time_sec",    TriggerType::TIME_SEC},
        {"flow_ge",     TriggerType::FLOW_GE},
        {"flow_le",     TriggerType::FLOW_LE},
    };
    for (auto& e : tbl) {
        if (strcasecmp(e.n, s) == 0) { out = e.t; return true; }
    }
    return false;
}

bool parseCurve(const char* s, Curve& out) {
    if (!s) return false;
    static const struct { const char* n; Curve c; } tbl[] = {
        {"linear", Curve::LINEAR}, {"ease_in", Curve::EASE_IN}, {"ease_out", Curve::EASE_OUT},
        {"ease_in_out", Curve::EASE_IN_OUT}, {"instant", Curve::INSTANT},
        {"constant", Curve::CONSTANT}, {"flat", Curve::CONSTANT},
    };
    for (auto& e : tbl) {
        if (strcasecmp(e.n, s) == 0) { out = e.c; return true; }
    }
    return false;
}

// Smoothstep (3t^2 - 2t^3) for ease-in-out; the other easings are simple blends of linear and
// smoothstep - cheap, monotone, and visually indistinguishable from the real easing curves for a
// pressure setpoint.
float applyCurve(Curve c, float t) {
    if (c == Curve::INSTANT) return (t >= 0.0f) ? 1.0f : 0.0f;
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return (c == Curve::CONSTANT) ? 0.0f : 1.0f;
    switch (c) {
        case Curve::LINEAR:
            return t;
        case Curve::INSTANT:
            return 1.0f;
        case Curve::CONSTANT:
            return 0.0f;
        case Curve::EASE_IN: {
            const float progress = t;
            return progress * progress;
        }
        case Curve::EASE_OUT: {
            const float remaining = 1.0f - t;
            return 1.0f - (remaining * remaining);
        }
        case Curve::EASE_IN_OUT: {
            // Cubic Hermite smoothstep S-curve
            return t * t * (3.0f - 2.0f * t);
        }
    }
    return t;
}

bool evaluateTransition(const Transition& tr, float pressure, float weight,
                        float flowVirt, float elapsedSec, bool isSimulation) {
    if (tr.triggerCount == 0) {
        const float dur = tr.durationSec > 0.0f ? tr.durationSec : 4.0f;
        return elapsedSec >= dur;
    }

    // If duration is specified (> 0) and exceeded, the phase has timed out -> advance
    if (tr.durationSec > 0.0f && elapsedSec >= tr.durationSec) {
        return true;
    }

    if (isSimulation) {
        // In simulation mode, phases run for their full programmed durationSec so that
        // the client graphs and HUD timeline match the dashed profile preview 1:1.
        // Global targetWeightG cutoff is handled in BrewController::tick().
        if (tr.durationSec <= 0.0f && elapsedSec >= 5.0f) {
            return true;
        }
        return false;
    }

    bool all = true;
    bool any = false;
    for (uint8_t i = 0; i < tr.triggerCount; ++i) {
        const Trigger& t = tr.triggers[i];
        bool rawHit = false;
        switch (t.type) {
            // pressure_ge is decided by pressureGeHeld() in ProfileEngine::transitionSatisfied()
            // and latched in t.fired, so one noisy sample cannot end a phase.
            case TriggerType::PRESSURE_GE: rawHit = false; break;
            // C-08: Require a 0.25 s phase entry grace window before <= triggers can fire so a phase
            // does not skip at t=0.00 s while pressure/flow is still ramping or settling.
            case TriggerType::PRESSURE_LE: rawHit = (elapsedSec >= 0.25f) && (pressure <= t.value); break;
            case TriggerType::WEIGHT_GE:   rawHit = weight   >= t.value; break;
            case TriggerType::WEIGHT_LE:   rawHit = (elapsedSec >= 0.25f) && (weight   <= t.value); break;
            case TriggerType::TIME_SEC:    rawHit = elapsedSec >= t.value; break;
            case TriggerType::FLOW_GE:     rawHit = flowVirt >= t.value; break;
            case TriggerType::FLOW_LE:     rawHit = (elapsedSec >= 0.25f) && (flowVirt <= t.value); break;
        }
        const bool hit = t.fired || (t.armed && rawHit);
        any = any || hit;
        all = all && hit;
    }

    return (tr.logic == TriggerLogic::AND) ? all : any;
}

// -------------------------------------------------------------------------------------------------
// ProfileEngine
// -------------------------------------------------------------------------------------------------
void ProfileEngine::begin() {
    if (!LittleFS.exists(PROFILE_DIR)) LittleFS.mkdir(PROFILE_DIR);
}

const char* ProfileEngine::phaseName() const {
    if (_phaseIdx < _p.phaseCount) return _p.phases[_phaseIdx].name;
    return "-";
}

float ProfileEngine::phaseProgress() const {
    if (_phaseIdx >= _p.phaseCount) return 1.0f;
    const float d = _p.phases[_phaseIdx].transition.durationSec;
    if (d <= 0.0f) return 1.0f;
    float t = _phaseElapsedSec / d;
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    return t;
}

void ProfileEngine::start(uint32_t nowMs) {
    if (!_loaded) {
        SB_LOGE("start() with no profile loaded");
        return;
    }
    _override = false;
    _finished = false;
    _running  = true;
    _startMs  = (nowMs > 0) ? nowMs : millis();
    enterPhase(0, _startMs);

    SB_LOGI("[BREW] Profile '%s' started - %u phase(s), target %.1f g, max %.1f s",
            _p.name, _p.phaseCount, _p.targetWeightG, _p.maxTotalTimeSec);
}

void ProfileEngine::stop() {
    _running  = false;
    _finished = false;
    _override = false;
}

void ProfileEngine::nextPhase(uint32_t nowMs) {
    if (!_loaded) return;
    if (_phaseIdx + 1 >= _p.phaseCount) {
        SB_LOGI("NEXT_PHASE requested on the last phase - ending profile.");
        _finished = true;
        _running  = false;
        return;
    }
    SB_LOGI("[PHASE] '%s' -> '%s' (requested by the operator)", phaseName(), _p.phases[_phaseIdx + 1].name);
    enterPhase(_phaseIdx + 1, nowMs ? nowMs : millis());
}

void ProfileEngine::overrideTarget(float bar) {
    _override    = true;
    _overrideBar = bar;
}

void ProfileEngine::enterPhase(uint8_t idx, uint32_t nowMs) {
    if (idx >= _p.phaseCount) { _finished = true; _running = false; return; }

    _phaseIdx      = idx;
    _phaseStartMs  = (nowMs > 0) ? nowMs : millis();
    _phaseElapsedSec = 0.0f;
    _override      = false;

    // Edge-triggered semantics: clear the trigger latches so a condition that is already true when
    // the phase begins has to go false and true again to fire.
    for (uint8_t i = 0; i < _p.phases[idx].transition.triggerCount; ++i) {
        Trigger& t = _p.phases[idx].transition.triggers[i];
        t.fired = false;
        t.holdStartSec = -1.0f;
        t.armed = (t.type != TriggerType::PRESSURE_LE &&
                   t.type != TriggerType::WEIGHT_LE &&
                   t.type != TriggerType::FLOW_LE);
    }

    const Phase& ph = _p.phases[idx];
    _currentTarget = ph.startVal;

    // The phase target is the one number an operator wants to see for every phase: what the
    // controller is aiming at, how it gets there and what the power ceiling is.
    const char* unit = (ph.mode == PhaseMode::FLOW)  ? " ml/s"
                     : (ph.mode == PhaseMode::POWER) ? "%"
                                                     : " bar";
    if (ph.mode == PhaseMode::PAUSE) {
        SB_LOGI("[PHASE] %u/%u '%s' - pause (no flow), psm ceiling %u%%",
                idx + 1, _p.phaseCount, ph.name, ph.maxPsmPct);
    } else if (ph.startVal == ph.endVal) {
        SB_LOGI("[PHASE] %u/%u '%s' - %s mode, target %.2f%s, psm ceiling %u%%",
                idx + 1, _p.phaseCount, ph.name, modeName(ph.mode),
                ph.startVal, unit, ph.maxPsmPct);
    } else {
        SB_LOGI("[PHASE] %u/%u '%s' - %s mode, target %.2f -> %.2f%s over %.1f s (%s), psm ceiling %u%%",
                idx + 1, _p.phaseCount, ph.name, modeName(ph.mode),
                ph.startVal, ph.endVal, unit, ph.transition.durationSec,
                curveName(ph.curve), ph.maxPsmPct);
    }
    if (ph.mode == PhaseMode::PRESSURE && ph.flowLimit > 0.0f)
        SB_LOGI("[PHASE]   flow limit %.1f ml/s", ph.flowLimit);
    if (ph.mode == PhaseMode::FLOW && ph.pressureLimit > 0.0f)
        SB_LOGI("[PHASE]   pressure limit %.1f bar", ph.pressureLimit);
}

// -------------------------------------------------------------------------------------------------
// Work out why a transition fired, so the log can say "why" instead of just "the phase changed".
// -------------------------------------------------------------------------------------------------
void ProfileEngine::buildTransitionReason(const Transition& tr, float pressure, float weight,
                                          float flowVirt, float elapsedSec, bool isSimulation) {
    if (isSimulation) {
        // A simulated phase always ends on its duration, never on a physical trigger.
        snprintf(_transReason, sizeof(_transReason), "simulation phase ran its %.1f s", elapsedSec);
        return;
    }
    describeTransitionReason(tr, pressure, weight, flowVirt, elapsedSec,
                              _transReason, sizeof(_transReason));
}

float ProfileEngine::targetForPhase(const Phase& ph, float tNorm) const {
    const float shaped = applyCurve(ph.curve, tNorm);
    return ph.startVal + (ph.endVal - ph.startVal) * shaped;
}

// -------------------------------------------------------------------------------------------------
float ProfileEngine::tick(float pressureBar, float weightG, float flowVirt, uint32_t nowMs,
                          bool isSimulation, bool scaleFresh) {
    if (!_running || !_loaded || _phaseIdx >= _p.phaseCount) {
        _currentTarget = 0.0f;
        return 0.0f;
    }

    const int32_t phDeltaMs = (int32_t)(nowMs - _phaseStartMs);
    _phaseElapsedSec = (phDeltaMs > 0) ? ((float)phDeltaMs * 0.001f) : 0.0f;

    // Global shot timeout
    const int32_t totDeltaMs = (int32_t)(nowMs - _startMs);
    const float totalSec = (totDeltaMs > 0) ? ((float)totDeltaMs * 0.001f) : 0.0f;
    if (_p.maxTotalTimeSec > 0.5f && totalSec >= _p.maxTotalTimeSec) {
        SB_LOGW("Shot hit maxTotalTimeSec (%.1f s) - ending run.", _p.maxTotalTimeSec);
        _finished = true;
        _running  = false;
        _currentTarget = 0.0f;
        return 0.0f;
    }

    const Phase& ph = _p.phases[_phaseIdx];
    const float dur = ph.transition.durationSec;
    const float tNorm = dur > 0.0f ? _phaseElapsedSec / dur : 1.0f;

    // ---- setpoint ------------------------------------------------------------------------------
    if (_override) {
        _currentTarget = _overrideBar;
    } else if (ph.mode == PhaseMode::PRESSURE || ph.mode == PhaseMode::FLOW || ph.mode == PhaseMode::POWER) {
        _currentTarget = targetForPhase(ph, tNorm);
    } else {   // PAUSE
        _currentTarget = 0.0f;
    }

    // ---- transition ----------------------------------------------------------------------------
    const bool done = transitionSatisfied(ph.transition, pressureBar, weightG, flowVirt,
                                          _phaseElapsedSec, isSimulation, scaleFresh);
    if (done) {
        buildTransitionReason(ph.transition, pressureBar, weightG, flowVirt,
                              _phaseElapsedSec, isSimulation);
        if (_phaseIdx + 1 >= _p.phaseCount) {
            SB_LOGI("[PHASE] '%s' -> end of profile after %.1f s (%s)",
                    ph.name, totalSec, _transReason);
            _finished = true;
            _running  = false;
        } else {
            SB_LOGI("[PHASE] '%s' -> '%s' after %.1f s (%s)",
                    ph.name, _p.phases[_phaseIdx + 1].name, _phaseElapsedSec, _transReason);
            enterPhase(_phaseIdx + 1, nowMs);
        }
    }
    return _currentTarget;
}

bool ProfileEngine::transitionSatisfied(const Transition& tr, float pressure, float weight,
                                        float flowVirt, float elapsedSec,
                                        bool isSimulation, bool scaleFresh) {
    // Pass NAN for weight when scale data is stale/disconnected so IEEE comparisons for WEIGHT_GE
    // and WEIGHT_LE stay false without disturbing non-weight triggers or already-latched triggers.
    const float evalWeight = scaleFresh ? weight : NAN;
    if (!isSimulation && _phaseIdx < _p.phaseCount) {
        Transition& mutTr = _p.phases[_phaseIdx].transition;
        for (uint8_t i = 0; i < mutTr.triggerCount; ++i) {
            Trigger& t = mutTr.triggers[i];
            if (!t.armed) {
                switch (t.type) {
                    case TriggerType::PRESSURE_LE: t.armed = (pressure > t.value); break;
                    case TriggerType::WEIGHT_LE:   t.armed = scaleFresh && (evalWeight > t.value); break;
                    case TriggerType::FLOW_LE:     t.armed = (flowVirt > t.value); break;
                    default:                       t.armed = true;                 break;
                }
            }
            if (t.armed && !t.fired) {
                switch (t.type) {
                    case TriggerType::PRESSURE_GE: t.fired = pressureGeHeld(pressure, t.value, elapsedSec, t.holdStartSec); break;
                    case TriggerType::PRESSURE_LE: t.fired = (elapsedSec >= 0.25f) && (pressure <= t.value); break;
                    case TriggerType::WEIGHT_GE:   t.fired = scaleFresh && (evalWeight >= t.value); break;
                    case TriggerType::WEIGHT_LE:   t.fired = scaleFresh && (elapsedSec >= 0.25f) && (evalWeight <= t.value); break;
                    case TriggerType::TIME_SEC:    t.fired = (elapsedSec >= t.value); break;
                    case TriggerType::FLOW_GE:     t.fired = (flowVirt >= t.value); break;
                    case TriggerType::FLOW_LE:     t.fired = (elapsedSec >= 0.25f) && (flowVirt <= t.value); break;
                }
            }
        }
        return evaluateTransition(mutTr, pressure, evalWeight, flowVirt, elapsedSec, isSimulation);
    }
    return evaluateTransition(tr, pressure, evalWeight, flowVirt, elapsedSec, isSimulation);
}

// -------------------------------------------------------------------------------------------------
// JSON parsing (docs/Profiles.md schema)
// -------------------------------------------------------------------------------------------------
bool ProfileEngine::parseJson(const char* json, Profile& out, char* err, size_t errLen) {
    if (err && errLen) err[0] = '\0';
    DynamicJsonDocument doc(8192);
    if (doc.capacity() == 0) {
        if (err && errLen) snprintf(err, errLen, "out of memory");
        return false;
    }
    if (deserializeJson(doc, json)) {
        if (err && errLen) snprintf(err, errLen, "malformed JSON");
        return false;
    }

    std::unique_ptr<Profile> pPtr(new (std::nothrow) Profile{});
    if (!pPtr) {
        if (err && errLen) snprintf(err, errLen, "out of memory");
        return false;
    }
    Profile& p = *pPtr;
    const char* profileName = doc["name"] | (doc["label"] | "Unnamed");
    strlcpy(p.name, profileName, sizeof(p.name));

    // ID fallback
    if (doc.containsKey("id") && doc["id"].as<const char*>() && strlen(doc["id"].as<const char*>()) > 0) {
        strlcpy(p.id, doc["id"], sizeof(p.id));
    } else {
        // Derive ID from name
        size_t j = 0;
        for (size_t i = 0; profileName[i] && j < sizeof(p.id) - 1; ++i) {
            char c = profileName[i];
            if (isalnum(c)) p.id[j++] = tolower(c);
            else if (c == ' ' || c == '-' || c == '_') {
                if (j > 0 && p.id[j-1] != '_') p.id[j++] = '_';
            }
        }
        p.id[j] = '\0';
        if (p.id[0] == '\0') strlcpy(p.id, "custom", sizeof(p.id));
    }

    strlcpy(p.author, doc["author"] | (doc.containsKey("type") && strcmp(doc["type"] | "", "pro") == 0 ? "Imported" : ""), sizeof(p.author));

    // Strict numeric helper: rejects non-numeric JSON types (strings, bools, objects, arrays, null)
    // and non-finite floats instead of silently coercing them to 0.0f.
    auto readFloat = [](JsonVariantConst v, float& outVal) -> bool {
        if (!v.is<float>()) return false;
        const float f = v.as<float>();
        if (!isfinite(f)) return false;
        outVal = f;
        return true;
    };
    auto triggerValueValid = [](TriggerType tt, float v) -> bool {
        if (!isfinite(v) || v < 0.0f) return false;
        switch (tt) {
            case TriggerType::PRESSURE_GE:
            case TriggerType::PRESSURE_LE:
                return v <= 16.0f;
            case TriggerType::FLOW_GE:
            case TriggerType::FLOW_LE:
                return v <= 15.0f;
            case TriggerType::WEIGHT_GE:
            case TriggerType::WEIGHT_LE:
                return v <= 500.0f;
            case TriggerType::TIME_SEC:
                return v <= 120.0f;
        }
        return false;
    };

    // Target weight: check native, an imported `targets` array, or globalStopConditions
    if (doc.containsKey("globalStopConditions") && !doc["globalStopConditions"].isNull() &&
        !doc["globalStopConditions"].is<JsonObject>()) {
        if (err && errLen) snprintf(err, errLen, "globalStopConditions must be an object");
        return false;
    }
    if (doc.containsKey("targetWeightG") && !doc["targetWeightG"].isNull()) {
        if (!readFloat(doc["targetWeightG"], p.targetWeightG)) {
            if (err && errLen) snprintf(err, errLen, "invalid targetWeightG");
            return false;
        }
    } else if (doc.containsKey("target_weight") && !doc["target_weight"].isNull()) {
        if (!readFloat(doc["target_weight"], p.targetWeightG)) {
            if (err && errLen) snprintf(err, errLen, "invalid target_weight");
            return false;
        }
    } else if (doc.containsKey("globalStopConditions") && doc["globalStopConditions"].is<JsonObject>() &&
               doc["globalStopConditions"].containsKey("weight") && !doc["globalStopConditions"]["weight"].isNull()) {
        if (!readFloat(doc["globalStopConditions"]["weight"], p.targetWeightG)) {
            if (err && errLen) snprintf(err, errLen, "invalid globalStopConditions.weight");
            return false;
        }
    } else {
        p.targetWeightG = 36.0f; // Default baseline
    }
    if (!isfinite(p.targetWeightG) || p.targetWeightG < 0.0f || p.targetWeightG > 500.0f) {
        if (err && errLen) snprintf(err, errLen, "targetWeightG out of range (0..500 g)");
        return false;
    }

    const bool hasMaxTime = (doc.containsKey("maxTotalTimeSec") && !doc["maxTotalTimeSec"].isNull()) ||
                            (doc.containsKey("max_duration") && !doc["max_duration"].isNull());
    if (hasMaxTime) {
        JsonVariantConst maxTimeVar;
        if (doc.containsKey("maxTotalTimeSec") && !doc["maxTotalTimeSec"].isNull()) {
            maxTimeVar = doc["maxTotalTimeSec"].as<JsonVariantConst>();
        } else {
            maxTimeVar = doc["max_duration"].as<JsonVariantConst>();
        }
        if (!readFloat(maxTimeVar, p.maxTotalTimeSec) || p.maxTotalTimeSec < 0.0f) {
            if (err && errLen) snprintf(err, errLen, "invalid maxTotalTimeSec");
            return false;
        }
        // Preserve documented legacy sentinel (0 = use 60 s default) so existing saved profiles
        // stay compatible, while explicitly rejecting invalid nonzero values outside 1..120 s.
        if (p.maxTotalTimeSec == 0.0f) {
            p.maxTotalTimeSec = 60.0f;
        } else if (p.maxTotalTimeSec < 1.0f || p.maxTotalTimeSec > 120.0f) {
            if (err && errLen) snprintf(err, errLen, "maxTotalTimeSec out of range (1..120 s)");
            return false;
        }
    } else {
        p.maxTotalTimeSec = 60.0f;
    }

    auto parsePhaseMode = [](const char* s, PhaseMode& modeOut) -> bool {
        if (!s || !*s) return false;
        if (strcasecmp(s, "pressure") == 0) { modeOut = PhaseMode::PRESSURE; return true; }
        if (strcasecmp(s, "flow") == 0)     { modeOut = PhaseMode::FLOW;     return true; }
        if (strcasecmp(s, "power") == 0)    { modeOut = PhaseMode::POWER;    return true; }
        if (strcasecmp(s, "pause") == 0)    { modeOut = PhaseMode::PAUSE;    return true; }
        return false;
    };

    JsonArray phases;
    if (doc.containsKey("phases")) {
        if (!doc["phases"].is<JsonArray>()) {
            if (err && errLen) snprintf(err, errLen, "phases must be an array");
            return false;
        }
        phases = doc["phases"].as<JsonArray>();
    } else if (doc.containsKey("steps")) {
        if (!doc["steps"].is<JsonArray>()) {
            if (err && errLen) snprintf(err, errLen, "steps must be an array");
            return false;
        }
        phases = doc["steps"].as<JsonArray>();
    }
    if (!phases.isNull() && phases.size() > SB_MAX_PHASES) {
        if (err && errLen) snprintf(err, errLen, "too many phases (max %u)", (unsigned)SB_MAX_PHASES);
        return false;
    }
    if (!phases.isNull() && phases.size() > 0) {
        const int n = (int)phases.size();
        float lastSetVal = 0.0f;

        for (int i = 0; i < n; ++i) {
            if (!phases[i].is<JsonObject>()) {
                if (err && errLen) snprintf(err, errLen, "phase %d must be an object", i + 1);
                return false;
            }
            JsonObject po = phases[i].as<JsonObject>();
            Phase& ph = p.phases[i];
            strlcpy(ph.name, po["name"] | "Phase", sizeof(ph.name));

            // Validate transition container and transition.type independently of target representation
            // so unsupported transition semantics or malformed containers can never be ignored.
            bool hasTransition = false;
            JsonObject trObj;
            bool hasTransType = false;
            bool transTypeLinear = false;
            if (po.containsKey("transition") && !po["transition"].isNull()) {
                if (!po["transition"].is<JsonObject>()) {
                    if (err && errLen) snprintf(err, errLen, "phase %d transition must be an object", i + 1);
                    return false;
                }
                hasTransition = true;
                trObj = po["transition"].as<JsonObject>();
                if (trObj.containsKey("type") && !trObj["type"].isNull()) {
                    const char* tt = trObj["type"].is<const char*>() ? trObj["type"].as<const char*>() : nullptr;
                    if (!tt) {
                        if (err && errLen) snprintf(err, errLen, "phase %d has invalid transition.type", i + 1);
                        return false;
                    }
                    if (strcasecmp(tt, "linear") == 0) {
                        hasTransType = true;
                        transTypeLinear = true;
                    } else if (strcasecmp(tt, "instant") == 0) {
                        hasTransType = true;
                        transTypeLinear = false;
                    } else {
                        if (err && errLen) snprintf(err, errLen, "phase %d has unsupported transition.type '%s'", i + 1, tt);
                        return false;
                    }
                }
            }
            if (po.containsKey("targets") && !po["targets"].isNull() && !po["targets"].is<JsonArray>()) {
                if (err && errLen) snprintf(err, errLen, "phase %d targets must be an array", i + 1);
                return false;
            }
            if (po.containsKey("stopConditions") && !po["stopConditions"].isNull() &&
                !po["stopConditions"].is<JsonObject>()) {
                if (err && errLen) snprintf(err, errLen, "phase %d stopConditions must be an object", i + 1);
                return false;
            }

            // Determine Mode (support native mode, pump object, pump string); reject unknown modes
            if (po.containsKey("pump")) {
                if (po["pump"].is<JsonObject>()) {
                    if (po["pump"].containsKey("target")) {
                        const char* pt = po["pump"]["target"].as<const char*>();
                        if (!parsePhaseMode(pt, ph.mode)) {
                            if (err && errLen) snprintf(err, errLen, "phase %d has unsupported pump target '%s'",
                                                        i + 1, pt ? pt : "");
                            return false;
                        }
                    } else {
                        ph.mode = PhaseMode::PRESSURE;
                    }
                } else if (po["pump"].is<const char*>()) {
                    const char* pt = po["pump"].as<const char*>();
                    if (!parsePhaseMode(pt, ph.mode)) {
                        if (err && errLen) snprintf(err, errLen, "phase %d has unsupported pump mode '%s'",
                                                    i + 1, pt ? pt : "");
                        return false;
                    }
                } else {
                    if (err && errLen) snprintf(err, errLen, "phase %d has invalid pump field", i + 1);
                    return false;
                }
            } else if (po.containsKey("mode") || po.containsKey("type")) {
                const char* m = po.containsKey("mode") ? po["mode"].as<const char*>() : po["type"].as<const char*>();
                if (!parsePhaseMode(m, ph.mode)) {
                    if (err && errLen) snprintf(err, errLen, "phase %d has unsupported mode '%s'",
                                                i + 1, m ? m : "");
                    return false;
                }
            } else {
                ph.mode = PhaseMode::PRESSURE;
            }

            // Curve parsing: default LINEAR when omitted; reject unsupported curve names.
            ph.curve = Curve::LINEAR;
            if (po.containsKey("curve") && !po["curve"].isNull()) {
                const char* cv = po["curve"].as<const char*>();
                if (!cv || !parseCurve(cv, ph.curve)) {
                    if (err && errLen) snprintf(err, errLen, "phase %d has unsupported curve '%s'",
                                                i + 1, cv ? cv : "");
                    return false;
                }
            }

            // Determine Start and End values (support native startVal/endVal, pump object, or target object)
            bool durationSetFromTarget = false;
            bool singleSetpointFormat  = false;
            if (po.containsKey("target") && po["target"].is<JsonObject>()) {
                // Compound target { start, end, curve, time }
                JsonObject bpt = po["target"].as<JsonObject>();
                if (bpt.containsKey("start")) {
                    if (!readFloat(bpt["start"], ph.startVal)) {
                        if (err && errLen) snprintf(err, errLen, "phase %d has invalid target.start", i + 1);
                        return false;
                    }
                } else {
                    ph.startVal = 0.0f;
                }
                if (bpt.containsKey("end")) {
                    if (!readFloat(bpt["end"], ph.endVal)) {
                        if (err && errLen) snprintf(err, errLen, "phase %d has invalid target.end", i + 1);
                        return false;
                    }
                } else {
                    ph.endVal = ph.startVal;
                }
                if (bpt.containsKey("curve") && !bpt["curve"].isNull()) {
                    const char* cv = bpt["curve"].as<const char*>();
                    if (!cv || !parseCurve(cv, ph.curve)) {
                        if (err && errLen) snprintf(err, errLen, "phase %d has unsupported target.curve '%s'",
                                                    i + 1, cv ? cv : "");
                        return false;
                    }
                }
                if (bpt.containsKey("time") && !bpt["time"].isNull()) {
                    float timeMs = 0.0f;
                    if (!readFloat(bpt["time"], timeMs)) {
                        if (err && errLen) snprintf(err, errLen, "phase %d has invalid target.time", i + 1);
                        return false;
                    }
                    ph.transition.durationSec = timeMs / 1000.0f;
                    durationSetFromTarget = true;
                }
            } else if (po.containsKey("pump") && po["pump"].is<JsonObject>()) {
                // Imported pump object { target, pressure, flow, power }
                JsonObject gp = po["pump"].as<JsonObject>();
                float v = 0.0f;
                if (ph.mode == PhaseMode::PAUSE) {
                    v = 0.0f;
                } else if (ph.mode == PhaseMode::POWER) {
                    JsonVariantConst pv;
                    if (gp.containsKey("power"))      pv = gp["power"].as<JsonVariantConst>();
                    else if (gp.containsKey("duty"))  pv = gp["duty"].as<JsonVariantConst>();
                    else if (gp.containsKey("value")) pv = gp["value"].as<JsonVariantConst>();
                    if (pv.isNull() || !readFloat(pv, v)) {
                        if (err && errLen) snprintf(err, errLen, "phase %d power target requires numeric power/value", i + 1);
                        return false;
                    }
                } else if (ph.mode == PhaseMode::FLOW) {
                    JsonVariantConst fv;
                    if (gp.containsKey("flow"))       fv = gp["flow"].as<JsonVariantConst>();
                    else if (gp.containsKey("value")) fv = gp["value"].as<JsonVariantConst>();
                    if (fv.isNull() || !readFloat(fv, v)) {
                        if (err && errLen) snprintf(err, errLen, "phase %d flow target requires numeric flow/value", i + 1);
                        return false;
                    }
                } else {
                    JsonVariantConst prv;
                    if (gp.containsKey("pressure"))   prv = gp["pressure"].as<JsonVariantConst>();
                    else if (gp.containsKey("value")) prv = gp["value"].as<JsonVariantConst>();
                    if (prv.isNull() || !readFloat(prv, v)) {
                        if (err && errLen) snprintf(err, errLen, "phase %d pressure target requires numeric pressure/value", i + 1);
                        return false;
                    }
                }
                ph.startVal = v;
                ph.endVal   = v;
                singleSetpointFormat = true;
            } else if (po.containsKey("target")) {
                float v = 0.0f;
                if (!readFloat(po["target"], v)) {
                    if (err && errLen) snprintf(err, errLen, "phase %d has invalid target", i + 1);
                    return false;
                }
                ph.startVal = v;
                ph.endVal   = v;
                singleSetpointFormat = true;
            } else {
                if (po.containsKey("startVal")) {
                    if (!readFloat(po["startVal"], ph.startVal)) {
                        if (err && errLen) snprintf(err, errLen, "phase %d has invalid startVal", i + 1);
                        return false;
                    }
                } else if (po.containsKey("value")) {
                    if (!readFloat(po["value"], ph.startVal)) {
                        if (err && errLen) snprintf(err, errLen, "phase %d has invalid value", i + 1);
                        return false;
                    }
                } else {
                    ph.startVal = 0.0f;
                }
                if (po.containsKey("endVal")) {
                    if (!readFloat(po["endVal"], ph.endVal)) {
                        if (err && errLen) snprintf(err, errLen, "phase %d has invalid endVal", i + 1);
                        return false;
                    }
                } else if (po.containsKey("value")) {
                    ph.endVal = ph.startVal;
                } else {
                    ph.endVal = ph.startVal;
                }
            }

            // Apply validated transition.type consistently across all target representations.
            if (hasTransType) {
                if (transTypeLinear) {
                    if (singleSetpointFormat && i > 0) ph.startVal = lastSetVal;
                    ph.curve = Curve::LINEAR;
                } else {
                    ph.curve = Curve::INSTANT;
                }
            }

            if (!isfinite(ph.startVal) || !isfinite(ph.endVal)) {
                if (err && errLen) snprintf(err, errLen, "phase %d has non-finite target value", i + 1);
                return false;
            }
            if (ph.startVal < 0.0f || ph.endVal < 0.0f) {
                if (err && errLen) snprintf(err, errLen, "phase %d has negative target value", i + 1);
                return false;
            }
            if (ph.mode == PhaseMode::PAUSE) {
                // Pause phases carry no setpoint; existing profiles may store the
                // previous phase's value here. Normalise instead of rejecting.
                ph.startVal = 0.0f;
                ph.endVal   = 0.0f;
            }
            const float maxVal = (ph.mode == PhaseMode::POWER) ? 100.0f
                               : (ph.mode == PhaseMode::FLOW)  ? 15.0f
                                                               : 16.0f;
            if (ph.mode != PhaseMode::PAUSE && (ph.startVal > maxVal || ph.endVal > maxVal)) {
                if (err && errLen) snprintf(err, errLen, "phase %d target exceeds mode max (%.0f)", i + 1, maxVal);
                return false;
            }

            // Smooth ramp mapping: reject unknown ramp values.
            if (po.containsKey("ramp") && !po["ramp"].isNull()) {
                const char* rm = po["ramp"].as<const char*>();
                if (!rm) {
                    if (err && errLen) snprintf(err, errLen, "phase %d has invalid ramp field", i + 1);
                    return false;
                }
                if (strcasecmp(rm, "smooth") == 0) ph.curve = Curve::EASE_IN_OUT;
                else if (strcasecmp(rm, "instant") == 0) ph.curve = Curve::INSTANT;
                else if (strcasecmp(rm, "linear") == 0) ph.curve = Curve::LINEAR;
                else {
                    if (err && errLen) snprintf(err, errLen, "phase %d has unsupported ramp '%s'", i + 1, rm);
                    return false;
                }
            }

            lastSetVal = ph.endVal;
            if (po.containsKey("maxPsmPct") && !po["maxPsmPct"].isNull()) {
                float psmF = 0.0f;
                if (!readFloat(po["maxPsmPct"], psmF) || psmF < 0.0f || psmF > 100.0f) {
                    if (err && errLen) snprintf(err, errLen, "phase %d maxPsmPct out of range (0..100)", i + 1);
                    return false;
                }
                ph.maxPsmPct = (uint8_t)(psmF + 0.5f);
            } else {
                ph.maxPsmPct = 100;
            }
            // Advanced limits (docs/Profiles.md): 0 or absent = no limit.
            float rawFlowLim = 0.0f;
            float rawPresLim = 0.0f;
            if (po.containsKey("flowLimit") && !po["flowLimit"].isNull()) {
                if (!readFloat(po["flowLimit"], rawFlowLim) || rawFlowLim < 0.0f || rawFlowLim > 12.0f) {
                    if (err && errLen) snprintf(err, errLen, "phase %d flowLimit out of range (0..12)", i + 1);
                    return false;
                }
            }
            if (po.containsKey("pressureLimit") && !po["pressureLimit"].isNull()) {
                if (!readFloat(po["pressureLimit"], rawPresLim) || rawPresLim < 0.0f || rawPresLim > 15.0f) {
                    if (err && errLen) snprintf(err, errLen, "phase %d pressureLimit out of range (0..15)", i + 1);
                    return false;
                }
            }
            ph.flowLimit     = rawFlowLim;
            ph.pressureLimit = rawPresLim;

            // Duration
            if (po.containsKey("duration") && !po["duration"].isNull()) {
                if (!readFloat(po["duration"], ph.transition.durationSec)) {
                    if (err && errLen) snprintf(err, errLen, "phase %d has invalid duration", i + 1);
                    return false;
                }
            } else if (po.containsKey("durationSec") && !po["durationSec"].isNull()) {
                if (!readFloat(po["durationSec"], ph.transition.durationSec)) {
                    if (err && errLen) snprintf(err, errLen, "phase %d has invalid durationSec", i + 1);
                    return false;
                }
            } else if (po.containsKey("transition") && po["transition"].is<JsonObject>() &&
                       po["transition"].containsKey("durationSec") && !po["transition"]["durationSec"].isNull()) {
                if (!readFloat(po["transition"]["durationSec"], ph.transition.durationSec)) {
                    if (err && errLen) snprintf(err, errLen, "phase %d has invalid transition.durationSec", i + 1);
                    return false;
                }
            } else if (po.containsKey("stopConditions") && po["stopConditions"].is<JsonObject>() &&
                       po["stopConditions"].containsKey("time") && !po["stopConditions"]["time"].isNull()) {
                float timeMs = 0.0f;
                if (!readFloat(po["stopConditions"]["time"], timeMs)) {
                    if (err && errLen) snprintf(err, errLen, "phase %d has invalid stopConditions.time", i + 1);
                    return false;
                }
                ph.transition.durationSec = timeMs / 1000.0f;
            } else if (!durationSetFromTarget) {
                ph.transition.durationSec = 5.0f;
            }
            if (!isfinite(ph.transition.durationSec) || ph.transition.durationSec < 0.0f ||
                ph.transition.durationSec > 120.0f) {
                if (err && errLen) snprintf(err, errLen, "phase %d duration out of range (0..120 s)", i + 1);
                return false;
            }

            ph.transition.logic = TriggerLogic::OR;
            if (po.containsKey("transition") && po["transition"].is<JsonObject>() &&
                po["transition"].containsKey("logic") && !po["transition"]["logic"].isNull()) {
                const char* log = po["transition"]["logic"].as<const char*>();
                if (!log) {
                    if (err && errLen) snprintf(err, errLen, "phase %d has invalid transition.logic", i + 1);
                    return false;
                }
                if (strcasecmp(log, "AND") == 0) {
                    ph.transition.logic = TriggerLogic::AND;
                } else if (strcasecmp(log, "OR") == 0) {
                    ph.transition.logic = TriggerLogic::OR;
                } else {
                    if (err && errLen) snprintf(err, errLen, "phase %d has unsupported transition logic '%s'", i + 1, log);
                    return false;
                }
            }

            // Triggers collection
            uint8_t tc = 0;

            // 1. Native triggers
            if (hasTransition && trObj.containsKey("triggers") && !trObj["triggers"].isNull()) {
                if (!trObj["triggers"].is<JsonArray>()) {
                    if (err && errLen) snprintf(err, errLen, "phase %d transition.triggers must be an array", i + 1);
                    return false;
                }
                JsonArray trigs = trObj["triggers"].as<JsonArray>();
                uint8_t trigIdx = 0;
                for (JsonVariant tvVar : trigs) {
                    trigIdx++;
                    if (!tvVar.is<JsonObject>()) {
                        if (err && errLen) snprintf(err, errLen, "phase %d trigger %u must be an object", i + 1, (unsigned)trigIdx);
                        return false;
                    }
                    JsonObject t = tvVar.as<JsonObject>();
                    if (tc >= SB_MAX_TRIGGERS) {
                        if (err && errLen) snprintf(err, errLen, "phase %d exceeds max %u triggers", i + 1, (unsigned)SB_MAX_TRIGGERS);
                        return false;
                    }
                    TriggerType tt;
                    const char* tType = t["type"].is<const char*>() ? t["type"].as<const char*>() : "";
                    if (!parseTriggerType(tType, tt)) {
                        if (err && errLen) snprintf(err, errLen, "phase %d has unsupported trigger '%s'", i + 1, tType);
                        return false;
                    }
                    float tv = 0.0f;
                    if (!readFloat(t["value"], tv) || !triggerValueValid(tt, tv)) {
                        if (err && errLen) snprintf(err, errLen, "phase %d trigger '%s' value out of range", i + 1, tType);
                        return false;
                    }
                    p.phases[i].transition.triggers[tc].type  = tt;
                    p.phases[i].transition.triggers[tc].value = tv;
                    tc++;
                }
            }

            // 2. Imported `targets` array (already validated as JsonArray above when present)
            if (po.containsKey("targets") && po["targets"].is<JsonArray>()) {
                uint8_t tgtIdx = 0;
                for (JsonVariant gtVar : po["targets"].as<JsonArray>()) {
                    tgtIdx++;
                    if (!gtVar.is<JsonObject>()) {
                        if (err && errLen) snprintf(err, errLen, "phase %d target %u must be an object", i + 1, (unsigned)tgtIdx);
                        return false;
                    }
                    JsonObject gt = gtVar.as<JsonObject>();
                    if (tc >= SB_MAX_TRIGGERS) {
                        if (err && errLen) snprintf(err, errLen, "phase %d exceeds max %u triggers", i + 1, (unsigned)SB_MAX_TRIGGERS);
                        return false;
                    }
                    const char* gtt = gt["type"].is<const char*>() ? gt["type"].as<const char*>() : "";
                    bool isGte = true;
                    bool isLte = false;
                    if (gt.containsKey("operator") && !gt["operator"].isNull()) {
                        const char* op = gt["operator"].as<const char*>();
                        isGte = op && (strcasecmp(op, "gte") == 0 || strcasecmp(op, "ge") == 0 || strcmp(op, ">=") == 0);
                        isLte = op && (strcasecmp(op, "lte") == 0 || strcasecmp(op, "le") == 0 || strcmp(op, "<=") == 0);
                        if (!isGte && !isLte) {
                            if (err && errLen) snprintf(err, errLen, "phase %d has unsupported operator '%s'",
                                                        i + 1, op ? op : "");
                            return false;
                        }
                    }
                    float val = 0.0f;
                    if (!readFloat(gt["value"], val) || val < 0.0f) {
                        if (err && errLen) snprintf(err, errLen, "phase %d has invalid target value", i + 1);
                        return false;
                    }

                    if (strcasecmp(gtt, "pressure") == 0) {
                        const TriggerType tt = isLte ? TriggerType::PRESSURE_LE : TriggerType::PRESSURE_GE;
                        if (!triggerValueValid(tt, val)) {
                            if (err && errLen) snprintf(err, errLen, "phase %d pressure target exceeds 16 bar", i + 1);
                            return false;
                        }
                        p.phases[i].transition.triggers[tc].type = tt;
                        p.phases[i].transition.triggers[tc].value = val;
                        tc++;
                    } else if (strcasecmp(gtt, "flow") == 0) {
                        const TriggerType tt = isLte ? TriggerType::FLOW_LE : TriggerType::FLOW_GE;
                        if (!triggerValueValid(tt, val)) {
                            if (err && errLen) snprintf(err, errLen, "phase %d flow target exceeds 15 ml/s", i + 1);
                            return false;
                        }
                        p.phases[i].transition.triggers[tc].type = tt;
                        p.phases[i].transition.triggers[tc].value = val;
                        tc++;
                    } else if (strcasecmp(gtt, "volumetric") == 0 || strcasecmp(gtt, "weight") == 0) {
                        const TriggerType tt = isLte ? TriggerType::WEIGHT_LE : TriggerType::WEIGHT_GE;
                        if (!triggerValueValid(tt, val)) {
                            if (err && errLen) snprintf(err, errLen, "phase %d weight target exceeds 500 g", i + 1);
                            return false;
                        }
                        p.phases[i].transition.triggers[tc].type = tt;
                        p.phases[i].transition.triggers[tc].value = val;
                        if (isGte && val > 0.0f && p.targetWeightG <= 0.1f) p.targetWeightG = val;
                        tc++;
                    } else {
                        if (err && errLen) snprintf(err, errLen, "phase %d has unsupported target '%s'", i + 1, gtt);
                        return false;
                    }
                }
            }

            // 3. Structured stopConditions
            if (po.containsKey("stopConditions") && po["stopConditions"].is<JsonObject>()) {
                JsonObject sc = po["stopConditions"].as<JsonObject>();
                if (sc.containsKey("weight") && !sc["weight"].isNull()) {
                    if (tc >= SB_MAX_TRIGGERS) {
                        if (err && errLen) snprintf(err, errLen, "phase %d exceeds max %u triggers", i + 1, (unsigned)SB_MAX_TRIGGERS);
                        return false;
                    }
                    float v = 0.0f;
                    if (!readFloat(sc["weight"], v) || v < 0.0f || v > 500.0f) {
                        if (err && errLen) snprintf(err, errLen, "phase %d has invalid stop weight", i + 1);
                        return false;
                    }
                    p.phases[i].transition.triggers[tc].type  = TriggerType::WEIGHT_GE;
                    p.phases[i].transition.triggers[tc].value = v;
                    tc++;
                }
                if (sc.containsKey("pressure") && !sc["pressure"].isNull()) {
                    if (tc >= SB_MAX_TRIGGERS) {
                        if (err && errLen) snprintf(err, errLen, "phase %d exceeds max %u triggers", i + 1, (unsigned)SB_MAX_TRIGGERS);
                        return false;
                    }
                    float v = 0.0f;
                    if (!readFloat(sc["pressure"], v) || v < 0.0f || v > 16.0f) {
                        if (err && errLen) snprintf(err, errLen, "phase %d has invalid stop pressure", i + 1);
                        return false;
                    }
                    p.phases[i].transition.triggers[tc].type  = TriggerType::PRESSURE_GE;
                    p.phases[i].transition.triggers[tc].value = v;
                    tc++;
                }
            }

            // 4. Standalone weight property: validate even when negative or non-numeric.
            if (po.containsKey("weight") && !po["weight"].isNull()) {
                float w = 0.0f;
                if (!readFloat(po["weight"], w) || w < 0.0f || w > 500.0f) {
                    if (err && errLen) snprintf(err, errLen, "phase %d has invalid weight", i + 1);
                    return false;
                }
                if (w > 0.0f) {
                    if (tc >= SB_MAX_TRIGGERS) {
                        if (err && errLen) snprintf(err, errLen, "phase %d exceeds max %u triggers", i + 1, (unsigned)SB_MAX_TRIGGERS);
                        return false;
                    }
                    p.phases[i].transition.triggers[tc].type  = TriggerType::WEIGHT_GE;
                    p.phases[i].transition.triggers[tc].value = w;
                    if (p.targetWeightG <= 0.1f) p.targetWeightG = w;
                    tc++;
                }
            }

            ph.transition.triggerCount = tc;
        }
        p.phaseCount = (uint8_t)n;
    }

    if (p.phaseCount == 0) {
        if (err && errLen) snprintf(err, errLen, "profile has no phases");
        return false;
    }

    out = p;
    return true;
}

bool ProfileEngine::loadById(const char* rawId) {
    if (!rawId || !*rawId) return false;
    const char* id = rawId;
    const char* slash = strrchr(id, '/');
    if (slash) id = slash + 1;
    char clean[48];
    strlcpy(clean, id, sizeof(clean));
    size_t len = strlen(clean);
    if (len > 5 && strcmp(clean + len - 5, ".json") == 0) {
        clean[len - 5] = '\0';
    }
    id = clean;

    if (!*id || strlen(id) > 32) return false;
    for (size_t i = 0; id[i] != '\0'; ++i) {
        char c = id[i];
        if (!isalnum(c) && c != '_' && c != '-') {
            SB_LOGE("Invalid profile id '%s'", id);
            return false;
        }
    }

    char path[96];
    snprintf(path, sizeof(path), "%s/%s.json", PROFILE_DIR, id);

    File f = LittleFS.open(path, "r");
    if (!f) {
        const String preset = seedJson(id);   // tagged, so a later seed update can refresh it
        if (preset.length()) {
            if (!LittleFS.exists(PROFILE_DIR)) LittleFS.mkdir(PROFILE_DIR);
            File wf = LittleFS.open(path, "w");
            if (wf) { wf.print(preset); wf.close(); }
            f = LittleFS.open(path, "r");
        }
    }
    if (!f) {
        SB_LOGE("Profile '%s' not found (%s)", id, path);
        return false;
    }
    constexpr size_t kMaxProfileFileBytes = 16384;
    const size_t fsize = f.size();
    if (fsize == 0 || fsize > kMaxProfileFileBytes) {
        f.close();
        SB_LOGE("Profile '%s' invalid size (%u bytes)", id, (unsigned)fsize);
        return false;
    }
    std::unique_ptr<char[]> body(new (std::nothrow) char[fsize + 1]);
    if (!body) {
        f.close();
        SB_LOGE("Profile '%s' load failed: out of memory (%u bytes)", id, (unsigned)fsize);
        return false;
    }
    const size_t nread = f.readBytes(body.get(), fsize);
    body[nread] = '\0';
    f.close();

    std::unique_ptr<Profile> p(new (std::nothrow) Profile{});
    if (!p) {
        SB_LOGE("Profile '%s' load failed: out of memory", id);
        return false;
    }
    char err[64];
    if (!parseJson(body.get(), *p, err, sizeof(err))) {
        SB_LOGE("Profile '%s' parse failed: %s", id, err);
        return false;
    }
    setActive(*p);
    _dirty = false;
    SB_LOGI("Loaded profile '%s' (%s) - %u phases", p->id, p->name, p->phaseCount);
    return true;
}

namespace {
constexpr const char* kProfileIndexTmp = "/profiles/index.tmp";
constexpr const char* kProfileIndexBak = "/profiles/index.bak";

bool readIndexActiveId(const char* path, char* out, size_t outLen) {
    if (!path || !out || outLen == 0) return false;
    out[0] = '\0';
    if (!LittleFS.exists(path)) return false;
    File f = LittleFS.open(path, "r");
    if (!f) return false;
    StaticJsonDocument<256> doc;
    const DeserializationError jerr = deserializeJson(doc, f);
    f.close();
    if (jerr) return false;
    if (!doc["active"].is<const char*>()) return false;
    const char* id = doc["active"].as<const char*>();
    if (!id || !*id || strlen(id) > 32) return false;
    for (size_t i = 0; id[i] != '\0'; ++i) {
        const char c = id[i];
        if (!isalnum((unsigned char)c) && c != '_' && c != '-') return false;
    }
    strlcpy(out, id, outLen);
    return true;
}
}  // namespace

bool ProfileEngine::recoverActiveIndex() {
    if (LittleFS.exists(kProfileIndexTmp)) {
        LittleFS.remove(kProfileIndexTmp);
    }
    char activeId[64] = {0};
    const bool primaryValid = readIndexActiveId(PROFILE_INDEX, activeId, sizeof(activeId));
    if (LittleFS.exists(kProfileIndexBak)) {
        if (!primaryValid) {
            if (LittleFS.exists(PROFILE_INDEX)) {
                LittleFS.remove(PROFILE_INDEX);
            }
            if (LittleFS.rename(kProfileIndexBak, PROFILE_INDEX)) {
                SB_LOGW("Recovered %s from backup %s", PROFILE_INDEX, kProfileIndexBak);
                return readIndexActiveId(PROFILE_INDEX, activeId, sizeof(activeId));
            }
            // Keep backup intact so a later boot or loadActive() can still read it.
            SB_LOGE("Failed to restore %s from %s - preserving backup", PROFILE_INDEX, kProfileIndexBak);
            return false;
        }
        // Primary index is confirmed valid: obsolete backup can now be removed safely.
        LittleFS.remove(kProfileIndexBak);
    }
    return primaryValid;
}

bool ProfileEngine::saveActiveIndex(const char* id) {
    if (!id || !*id) return false;

    char payload[64];
    const int n = snprintf(payload, sizeof(payload), "{\"active\":\"%s\"}", id);
    if (n <= 0 || (size_t)n >= sizeof(payload)) return false;

    File idx = LittleFS.open(kProfileIndexTmp, "w");
    if (!idx) {
        SB_LOGE("Failed to open %s for profile index update", kProfileIndexTmp);
        return false;
    }
    const size_t w = idx.write((const uint8_t*)payload, (size_t)n);
    idx.close();
    if (w != (size_t)n) {
        LittleFS.remove(kProfileIndexTmp);
        SB_LOGE("Short write to %s (%u/%d) - previous profile index preserved",
                kProfileIndexTmp, (unsigned)w, n);
        return false;
    }

    if (LittleFS.rename(kProfileIndexTmp, PROFILE_INDEX)) {
        if (LittleFS.exists(kProfileIndexBak)) {
            LittleFS.remove(kProfileIndexBak);
        }
        return true;
    }

    // Backup-and-restore atomic replacement: NEVER delete kProfileIndexBak unless a verified
    // valid primary index exists (or replacement has succeeded), so repeated filesystem failures
    // cannot destroy the last surviving valid selection.
    const bool hasPrimary = LittleFS.exists(PROFILE_INDEX);
    char checkId[64] = {0};
    const bool primaryValid = hasPrimary && readIndexActiveId(PROFILE_INDEX, checkId, sizeof(checkId));
    const bool hasBak = LittleFS.exists(kProfileIndexBak);

    if (!hasPrimary) {
        // Direct rename failed with no primary present; preserve any existing backup untouched.
        LittleFS.remove(kProfileIndexTmp);
        SB_LOGE("Failed to install %s (no primary present, backup=%d preserved)",
                PROFILE_INDEX, hasBak ? 1 : 0);
        return false;
    }

    bool backedUp = false;
    if (primaryValid) {
        // Primary is confirmed valid: safe to replace any older backup with this valid primary.
        if (hasBak && !LittleFS.remove(kProfileIndexBak)) {
            LittleFS.remove(kProfileIndexTmp);
            SB_LOGE("Failed to clear stale %s - previous profile index preserved", kProfileIndexBak);
            return false;
        }
        backedUp = LittleFS.rename(PROFILE_INDEX, kProfileIndexBak);
        if (!backedUp) {
            LittleFS.remove(kProfileIndexTmp);
            SB_LOGE("Failed to back up %s - previous profile index preserved", PROFILE_INDEX);
            return false;
        }
    } else {
        // Primary exists but is corrupt/unreadable: remove corrupt primary while preserving any
        // surviving backup untouched.
        if (!LittleFS.remove(PROFILE_INDEX)) {
            LittleFS.remove(kProfileIndexTmp);
            SB_LOGE("Failed to remove corrupt %s - backup preserved", PROFILE_INDEX);
            return false;
        }
    }

    if (LittleFS.rename(kProfileIndexTmp, PROFILE_INDEX)) {
        if (LittleFS.exists(kProfileIndexBak)) {
            LittleFS.remove(kProfileIndexBak);
        }
        return true;
    }

    if ((backedUp || hasBak) && LittleFS.exists(kProfileIndexBak) &&
        !LittleFS.rename(kProfileIndexBak, PROFILE_INDEX)) {
        SB_LOGE("Failed to restore profile index backup %s -> %s (backup preserved)",
                kProfileIndexBak, PROFILE_INDEX);
    }
    LittleFS.remove(kProfileIndexTmp);
    SB_LOGE("Failed to rename %s -> %s - previous profile index preserved",
            kProfileIndexTmp, PROFILE_INDEX);
    return false;
}

bool ProfileEngine::loadActive(const char* id) {
    recoverActiveIndex();
    char want[64];
    want[0] = '\0';
    if (id && *id) {
        strlcpy(want, id, sizeof(want));
    } else {
        // Read /profiles/index.json -> {"active":"blooming_allonge"}, falling back to the
        // surviving /profiles/index.bak if an earlier restore rename failed.
        if (!readIndexActiveId(PROFILE_INDEX, want, sizeof(want))) {
            if (readIndexActiveId(kProfileIndexBak, want, sizeof(want))) {
                SB_LOGW("Loaded active profile '%s' from surviving backup %s", want, kProfileIndexBak);
            }
        }
    }
    if (!*want) strlcpy(want, "classic_9bar", sizeof(want));
    if (loadById(want)) return true;
    return loadById("blooming_allonge");
}

// -------------------------------------------------------------------------------------------------
// Built-in seed profile (docs/Profiles.md example, shipped as /profiles/blooming_allonge.json)
// -------------------------------------------------------------------------------------------------
const char* ProfileEngine::defaultProfileJson() {
    return R"JSON({
  "id": "blooming_allonge",
  "name": "Blooming Espresso (Light Roast)",
  "author": "SmartLife 3D",
  "targetWeightG": 40.0,
  "maxTotalTimeSec": 55.0,
  "phases": [
    { "name": "Fast Fill", "mode": "pressure", "startVal": 3.0, "endVal": 3.0,
      "curve": "linear", "maxPsmPct": 100,
      "transition": { "durationSec": 5.0, "logic": "OR", "triggers": [
        { "type": "pressure_ge", "value": 2.5 },
        { "type": "weight_ge", "value": 1.5 } ] } },
    { "name": "Zero-Power Bloom", "mode": "power", "startVal": 0.0, "endVal": 0.0,
      "curve": "instant", "maxPsmPct": 0,
      "transition": { "durationSec": 12.0, "logic": "OR", "triggers": [] } },
    { "name": "Ramp to Peak", "mode": "pressure", "startVal": 2.0, "endVal": 8.5,
      "curve": "ease_in_out", "maxPsmPct": 100,
      "transition": { "durationSec": 4.0, "logic": "OR", "triggers": [] } },
    { "name": "Declining Extraction", "mode": "pressure", "startVal": 8.5, "endVal": 5.5,
      "curve": "ease_out", "maxPsmPct": 100,
      "transition": { "durationSec": 30.0, "logic": "OR", "triggers": [
        { "type": "weight_ge", "value": 40.0 } ] } }
  ]
})JSON";
}

String ProfileEngine::seedJson(const char* id) {
    const char* preset = getPresetJson(id);
    if (!preset) return String();
    DynamicJsonDocument doc(8192);
    if (deserializeJson(doc, preset)) return String(preset);   // never happens for a built-in
    doc["seed_version"] = SB_SEED_PROFILE_VERSION;
    String out;
    serializeJsonPretty(doc, out);
    return out;
}

int ProfileEngine::seedVersionOf(const String& fileJson) {
    StaticJsonDocument<32> filter;
    filter["seed_version"] = true;
    StaticJsonDocument<64> doc;
    if (deserializeJson(doc, fileJson, DeserializationOption::Filter(filter))) return -1;
    if (!doc["seed_version"].is<int>()) return -1;
    return doc["seed_version"].as<int>();
}

const char* ProfileEngine::builtinProfiles() {
    return defaultProfileJson();
}

const char* ProfileEngine::getPresetJson(const char* id) {
    if (!id || !*id) return nullptr;
    if (strcmp(id, "blooming_allonge") == 0) return defaultProfileJson();
    if (strcmp(id, "classic_9bar") == 0) {
        return R"JSON({
  "id": "classic_9bar",
  "name": "Classic 9-Bar",
  "author": "SmartLife 3D",
  "targetWeightG": 36.0,
  "maxTotalTimeSec": 45.0,
  "phases": [
    { "name": "Pre-Infusion", "mode": "pressure", "startVal": 3.0, "endVal": 3.0,
      "curve": "linear", "maxPsmPct": 100, "flowLimit": 3.5,
      "transition": { "durationSec": 12.0, "logic": "OR", "triggers": [ { "type": "pressure_ge", "value": 3.0 } ] } },
    { "name": "Ramp to 9 Bar", "mode": "pressure", "startVal": 3.0, "endVal": 9.0,
      "curve": "ease_in_out", "maxPsmPct": 100,
      "transition": { "durationSec": 3.0, "logic": "OR", "triggers": [] } },
    { "name": "Peak Extraction", "mode": "pressure", "startVal": 9.0, "endVal": 9.0,
      "curve": "linear", "maxPsmPct": 100,
      "transition": { "durationSec": 20.0, "logic": "OR", "triggers": [ { "type": "weight_ge", "value": 30.0 } ] } },
    { "name": "Gentle Decline", "mode": "pressure", "startVal": 9.0, "endVal": 6.0,
      "curve": "ease_out", "maxPsmPct": 100,
      "transition": { "durationSec": 10.0, "logic": "OR", "triggers": [ { "type": "weight_ge", "value": 36.0 } ] } }
  ]
})JSON";
    }
    if (strcmp(id, "turbo_shot") == 0) {
        return R"JSON({
  "id": "turbo_shot",
  "name": "Turbo Shot",
  "author": "SmartLife 3D",
  "targetWeightG": 42.0,
  "maxTotalTimeSec": 25.0,
  "phases": [
    { "name": "Fast Ramp", "mode": "pressure", "startVal": 2.0, "endVal": 6.0,
      "curve": "linear", "maxPsmPct": 100,
      "transition": { "durationSec": 2.5, "logic": "OR", "triggers": [] } },
    { "name": "6-Bar Flat", "mode": "pressure", "startVal": 6.0, "endVal": 6.0,
      "curve": "constant", "maxPsmPct": 100,
      "transition": { "durationSec": 18.0, "logic": "OR", "triggers": [ { "type": "weight_ge", "value": 42.0 } ] } }
  ]
})JSON";
    }
    if (strcmp(id, "gentle_lever") == 0) {
        return R"JSON({
  "id": "gentle_lever",
  "name": "Gentle Lever Profile",
  "author": "SmartLife 3D",
  "targetWeightG": 36.0,
  "maxTotalTimeSec": 45.0,
  "phases": [
    { "name": "Low Soak", "mode": "pressure", "startVal": 1.5, "endVal": 1.5,
      "curve": "linear", "maxPsmPct": 100,
      "transition": { "durationSec": 8.0, "logic": "OR", "triggers": [ { "type": "weight_ge", "value": 1.0 } ] } },
    { "name": "Spring Ramp", "mode": "pressure", "startVal": 2.0, "endVal": 8.5,
      "curve": "ease_in_out", "maxPsmPct": 100,
      "transition": { "durationSec": 3.0, "logic": "OR", "triggers": [] } },
    { "name": "Spring Decay", "mode": "pressure", "startVal": 8.5, "endVal": 5.0,
      "curve": "ease_out", "maxPsmPct": 100,
      "transition": { "durationSec": 25.0, "logic": "OR", "triggers": [ { "type": "weight_ge", "value": 36.0 } ] } }
  ]
})JSON";
    }
    if (strcmp(id, "italian_dark") == 0) {
        return R"JSON({
  "id": "italian_dark",
  "name": "Italian Dark Roast",
  "author": "SmartLife 3D",
  "targetWeightG": 30.0,
  "maxTotalTimeSec": 35.0,
  "phases": [
    { "name": "Soft Pre-Wet", "mode": "pressure", "startVal": 2.0, "endVal": 2.0,
      "curve": "linear", "maxPsmPct": 100,
      "transition": { "durationSec": 3.0, "logic": "OR", "triggers": [] } },
    { "name": "9-Bar Flat Pull", "mode": "pressure", "startVal": 9.0, "endVal": 9.0,
      "curve": "constant", "maxPsmPct": 100,
      "transition": { "durationSec": 25.0, "logic": "OR", "triggers": [ { "type": "weight_ge", "value": 30.0 } ] } }
  ]
})JSON";
    }
    if (strcmp(id, "slow_pi_flat") == 0) {
        // SmartBrew's own: a long, low-flow pre-infusion until the first drops (the technique
        // popularised by flow-control machines), then a flat 9 bar.
        return R"JSON({
  "id": "slow_pi_flat",
  "name": "Slow Pre-Infusion + 9 Bar",
  "author": "SmartBrew",
  "targetWeightG": 36.0,
  "maxTotalTimeSec": 60.0,
  "phases": [
    { "name": "Low-Flow Pre-Infusion", "mode": "flow", "startVal": 1.5, "endVal": 1.5,
      "curve": "constant", "maxPsmPct": 100, "pressureLimit": 4.0,
      "transition": { "durationSec": 15.0, "logic": "OR", "triggers": [ { "type": "weight_ge", "value": 2.0 } ] } },
    { "name": "Ramp to 9 Bar", "mode": "pressure", "startVal": 4.0, "endVal": 9.0,
      "curve": "ease_in_out", "maxPsmPct": 100,
      "transition": { "durationSec": 4.0, "logic": "OR", "triggers": [] } },
    { "name": "9-Bar Extraction", "mode": "pressure", "startVal": 9.0, "endVal": 9.0,
      "curve": "constant", "maxPsmPct": 100,
      "transition": { "durationSec": 30.0, "logic": "OR", "triggers": [ { "type": "weight_ge", "value": 36.0 } ] } }
  ]
})JSON";
    }
    return nullptr;
}

ProfileEngine g_profile;