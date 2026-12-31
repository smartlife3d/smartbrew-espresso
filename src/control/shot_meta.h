// =================================================================================================
//  shot_meta.h - Identity and classification of a stored shot (header-only, host-testable)
//
//  The ledger will later be synced to a coffee journal. The journal needs to know which entries
//  are real shots worth syncing and needs a stable id so that a retry never creates a duplicate.
//  Nothing here touches Arduino or FreeRTOS, so test/host can compile it as it is.
// =================================================================================================
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>

// Where a ledger entry came from. Only a shot the controller itself brewed is ever synced
// automatically; everything else would pollute the journal with flushes and test data.
enum class ShotOrigin : uint8_t {
    Unknown = 0,   // no caller has classified the shot (the default, and every pre-existing file)
    Controller,    // brewed by the controller's own profile run
    Passive,       // machine brewed on its own and the controller only watched
    Flush,         // grouphead flush
    Simulation,    // hardware-in-the-loop simulator
    External       // curve pushed in from outside (import)
};

inline const char* shotOriginName(ShotOrigin o) {
    switch (o) {
        case ShotOrigin::Controller: return "controller";
        case ShotOrigin::Passive:    return "passive";
        case ShotOrigin::Flush:      return "flush";
        case ShotOrigin::Simulation: return "sim";
        case ShotOrigin::External:   return "external";
        case ShotOrigin::Unknown:
        default:                     return "unknown";
    }
}

inline ShotOrigin shotOriginFromName(const char* s) {
    if (!s) return ShotOrigin::Unknown;
    if (std::strcmp(s, "controller") == 0) return ShotOrigin::Controller;
    if (std::strcmp(s, "passive") == 0)    return ShotOrigin::Passive;
    if (std::strcmp(s, "flush") == 0)      return ShotOrigin::Flush;
    if (std::strcmp(s, "sim") == 0)        return ShotOrigin::Simulation;
    if (std::strcmp(s, "external") == 0)   return ShotOrigin::External;
    return ShotOrigin::Unknown;
}

// Only controller shots sync on their own. Passive shots may become opt-in later; flush,
// simulation, external and unknown entries never sync automatically.
inline bool shotOriginSyncable(ShotOrigin o) {
    return o == ShotOrigin::Controller;
}

struct ShotMeta {
    ShotOrigin origin       = ShotOrigin::Unknown;
    bool       isSimulation = false;   // produced by the simulator, never real coffee
    bool       scaleValid   = false;   // the weight in the entry came from a live scale
};

// Formats 16 bytes as 32 lowercase hex characters plus NUL. The caller supplies the bytes (the
// firmware uses the hardware RNG). The id is generated once when the shot is saved and persisted in
// its file; journal upload retries reuse that persisted id. Re-saving or re-importing a shot creates
// a new shot record with a new id.
inline void formatEventId(const uint8_t bytes[16], char out[33]) {
    static const char kHex[] = "0123456789abcdef";
    for (int i = 0; i < 16; ++i) {
        out[2 * i]     = kHex[bytes[i] >> 4];
        out[2 * i + 1] = kHex[bytes[i] & 0x0F];
    }
    out[32] = '\0';
}

// Whether the entry's epoch timestamp came from a real clock.
//   Unknown   - no real clock; the stamp is uptime or garbage.
//   Synced    - the controller's own system clock (NTP/network time).
//   Estimated - a client- or import-supplied timestamp (or a wall base seeded from one): plausible,
//               but never verified by this controller.
enum class TimeQuality : uint8_t { Unknown = 0, Synced, Estimated };

inline const char* timeQualityName(TimeQuality q) {
    switch (q) {
        case TimeQuality::Synced:    return "synced";
        case TimeQuality::Estimated: return "estimated";
        case TimeQuality::Unknown:
        default:                     return "unknown";
    }
}

// Quality of a timestamp the controller produced itself. It mirrors the branch logic of
// ShotHistory::wallTimeNow(): a wall base, when set, is the timestamp source and is Estimated
// (a client/import-seeded base is plausible, not verified, never Synced); otherwise
// system (NTP) time above the threshold is Synced; otherwise there is no real clock.
inline TimeQuality deriveTimeQuality(bool wallBaseSet, int64_t systemTimeSec) {
    if (wallBaseSet) return TimeQuality::Estimated;
    return systemTimeSec > 1700000000 ? TimeQuality::Synced : TimeQuality::Unknown;
}

// Quality of a timestamp supplied by the caller (an import). It is plausible, not proven synced.
inline TimeQuality externalTimeQuality(uint64_t epochMs) {
    return epochMs > 1000000000000ULL ? TimeQuality::Estimated : TimeQuality::Unknown;
}

// Everything the ledger file header holds. Precondition: the floats are already finite (the caller
// sanitises them, e.g. with safeFloat) and the id/name strings are already JSON-escaped.
struct ShotHeaderFields {
    uint32_t    slot;
    uint32_t    seq;
    const char* escProfileId;
    const char* escProfileName;
    uint64_t    epochMs;
    uint32_t    durationMs;
    float       peakBar;
    float       doseG;
    uint32_t    count;
    const char* eventId;
    ShotMeta    meta;
    TimeQuality timeQuality;
    // Yield the profile aimed for (its targetWeightG). Written only when it is a real target
    // (0 < g <= 1000); 0 for shots that did not run a controller profile.
    float       targetWeightG = 0.0f;
};

// Formats the ledger header into out (snprintf semantics: returns the length that would have been
// written, so a result >= cap means truncation). The text ends with `"s":[` when openSamplesArray
// is true (the caller streams the rows and closes with `]}`), or with `"s":` when false (the caller
// appends a complete samples array and `}`).
inline int formatShotHeader(char* out, size_t cap, const ShotHeaderFields& f, bool openSamplesArray) {
    // Optional field, so headers without a profile target stay exactly as before.
    char target[32] = "";
    if (f.targetWeightG > 0.0f && f.targetWeightG <= 1000.0f) {
        std::snprintf(target, sizeof(target), "\"targetWeightG\":%.1f,", (double)f.targetWeightG);
    }
    return std::snprintf(out, cap,
             "{\"slot\":%u,\"seq\":%lu,\"id\":\"%u-%llu\",\"profileId\":\"%s\",\"profileName\":\"%s\","
             "\"epochMs\":%llu,\"durationMs\":%lu,\"peakBar\":%.2f,\"doseG\":%.2f,\"dose_g\":%.2f,\"count\":%u,"
             "\"eventId\":\"%s\",\"origin\":\"%s\",\"isSimulation\":%s,\"scaleValid\":%s,\"timeQuality\":\"%s\","
             "%s\"s\":%s",
             (unsigned)f.slot, (unsigned long)f.seq, (unsigned)f.slot, (unsigned long long)f.epochMs,
             f.escProfileId, f.escProfileName,
             (unsigned long long)f.epochMs, (unsigned long)f.durationMs,
             f.peakBar, f.doseG, f.doseG, (unsigned)f.count,
             f.eventId, shotOriginName(f.meta.origin), f.meta.isSimulation ? "true" : "false",
             f.meta.scaleValid ? "true" : "false", timeQualityName(f.timeQuality),
             target, openSamplesArray ? "[" : "");
}
