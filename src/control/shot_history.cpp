// =================================================================================================
//  shot_history.cpp - see shot_history.h
// =================================================================================================

#include "shot_history.h"
#include "shot_tail.h"
#include "logger.h"

#include <ArduinoJson.h>
#include <LittleFS.h>
#include <FS.h>
#include <time.h>
#include <esp_heap_caps.h>
#include <esp_random.h>

#define HISTORY_DIR   "/history"
#define HISTORY_SLOTS 15

namespace {
struct ScopedFsLock {
    SemaphoreHandle_t m;
    explicit ScopedFsLock(SemaphoreHandle_t mtx) : m(mtx) {
        if (m) xSemaphoreTake(m, portMAX_DELAY);
    }
    ~ScopedFsLock() {
        if (m) xSemaphoreGive(m);
    }
};

float safeFloat(float v) {
    return isfinite(v) ? v : 0.0f;
}

// Escape a string for safe interpolation inside a JSON double-quoted literal.
void jsonEscape(const char* src, char* dst, size_t dstLen) {
    if (!dst || dstLen == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t o = 0;
    for (size_t i = 0; src[i] != '\0' && o + 1 < dstLen; ++i) {
        const unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') {
            if (o + 2 >= dstLen) break;
            dst[o++] = '\\';
            dst[o++] = (char)c;
        } else if (c == '\n') {
            if (o + 2 >= dstLen) break;
            dst[o++] = '\\'; dst[o++] = 'n';
        } else if (c == '\r') {
            if (o + 2 >= dstLen) break;
            dst[o++] = '\\'; dst[o++] = 'r';
        } else if (c == '\t') {
            if (o + 2 >= dstLen) break;
            dst[o++] = '\\'; dst[o++] = 't';
        } else if (c < 0x20) {
            continue;  // strip other control characters
        } else {
            dst[o++] = (char)c;
        }
    }
    dst[o] = '\0';
}

void readSlotMeta(int slot, uint32_t& outSeq, uint64_t& outEpochMs) {
    outSeq = 0;
    outEpochMs = 0;
    char p[48];
    snprintf(p, sizeof(p), "%s/%d.json", HISTORY_DIR, slot);
    File f = LittleFS.open(p, "r");
    if (!f) return;
    char buf[384];
    const size_t n = f.readBytes(buf, sizeof(buf) - 1);
    f.close();
    buf[n] = '\0';
    if (const char* seqKey = strstr(buf, "\"seq\":")) {
        outSeq = (uint32_t)strtoul(seqKey + 6, nullptr, 10);
    }
    if (const char* epKey = strstr(buf, "\"epochMs\":")) {
        outEpochMs = strtoull(epKey + 10, nullptr, 10);
    }
}

// Non-destructive atomic slot replacement: backs up the existing slot before moving the new file
// into place so the previous record is restored if the replacement rename fails.
bool replaceSlotFile(const char* tmpPath, const char* slotName, uint8_t slot) {
    if (LittleFS.rename(tmpPath, slotName)) {
        return true;
    }
    char bakPath[40];
    snprintf(bakPath, sizeof(bakPath), "%s/bak_%u.json", HISTORY_DIR, (unsigned)slot);
    if (LittleFS.exists(bakPath)) {
        LittleFS.remove(bakPath);
    }
    const bool hadOld = LittleFS.exists(slotName);
    const bool backedUp = hadOld && LittleFS.rename(slotName, bakPath);
    if (hadOld && !backedUp) {
        SB_LOGE("Failed to back up %s before rename - previous slot preserved", slotName);
        LittleFS.remove(tmpPath);
        return false;
    }
    if (LittleFS.rename(tmpPath, slotName)) {
        if (backedUp) LittleFS.remove(bakPath);
        return true;
    }
    // Restore previous record on failed rename so no history entry is lost.
    if (backedUp && !LittleFS.rename(bakPath, slotName)) {
        SB_LOGE("Failed to restore backup %s -> %s", bakPath, slotName);
    }
    LittleFS.remove(tmpPath);
    SB_LOGE("Failed to rename %s to %s - previous slot preserved", tmpPath, slotName);
    return false;
}
} // namespace

void ShotHistory::scanSlots() {
    _presentSlots = 0;
    _nextSeq = 1;
    if (!LittleFS.exists(HISTORY_DIR)) return;

    // Recover any interrupted backup files (bak_<slot>.json) and remove leftover tmp files
    // BEFORE opening the directory iterator so recovered slots are visible in the scan.
    for (int i = 0; i < HISTORY_SLOTS; ++i) {
        char bakPath[40], slotPath[40], tmpPath[40], tmpExtPath[40];
        snprintf(bakPath, sizeof(bakPath), "%s/bak_%d.json", HISTORY_DIR, i);
        snprintf(slotPath, sizeof(slotPath), "%s/%d.json", HISTORY_DIR, i);
        snprintf(tmpPath, sizeof(tmpPath), "%s/tmp_%d.json", HISTORY_DIR, i);
        snprintf(tmpExtPath, sizeof(tmpExtPath), "%s/tmp_ext_%d.json", HISTORY_DIR, i);
        if (LittleFS.exists(bakPath)) {
            if (!LittleFS.exists(slotPath)) {
                LittleFS.rename(bakPath, slotPath);
            } else {
                LittleFS.remove(bakPath);
            }
        }
        if (LittleFS.exists(tmpPath)) LittleFS.remove(tmpPath);
        if (LittleFS.exists(tmpExtPath)) LittleFS.remove(tmpExtPath);
    }

    File dir = LittleFS.open(HISTORY_DIR);
    if (!dir || !dir.isDirectory()) return;

    File file = dir.openNextFile();
    while (file) {
        const char* name = file.name();
        const char* p = strrchr(name, '/');
        const char* base = p ? p + 1 : name;
        int slot = -1;
        if (sscanf(base, "%d.json", &slot) == 1 && slot >= 0 && slot < HISTORY_SLOTS) {
            _presentSlots |= (1 << slot);
        }
        file = dir.openNextFile();
    }

    uint32_t maxSeq = 0;
    int oldestSlot = 0;
    bool oldestHasSeq = true;
    uint32_t oldestSeq = UINT32_MAX;
    uint64_t oldestEpoch = UINT64_MAX;
    for (int i = 0; i < HISTORY_SLOTS; ++i) {
        if (!(_presentSlots & (1 << i))) continue;
        uint32_t seq = 0;
        uint64_t ep = 0;
        readSlotMeta(i, seq, ep);
        if (seq > maxSeq) maxSeq = seq;
        const bool hasSeq = (seq != 0);
        // Legacy unsequenced files (seq == 0) sort older than sequenced files; within sequenced
        // files, persistent monotonic `seq` breaks all ties independent of wall-clock availability.
        const bool isOlder = (!hasSeq && oldestHasSeq) ||
                             (hasSeq == oldestHasSeq && hasSeq && seq < oldestSeq) ||
                             (hasSeq == oldestHasSeq && !hasSeq && ep < oldestEpoch);
        if (isOlder) {
            oldestHasSeq = hasSeq;
            oldestSeq    = seq;
            oldestEpoch  = ep;
            oldestSlot   = i;
        }
    }
    _nextSeq = (maxSeq < UINT32_MAX) ? (maxSeq + 1U) : 1U;

    if (_presentSlots == 0) {
        _nextSlot = 0;
    } else {
        int nextEmpty = -1;
        for (int i = 0; i < HISTORY_SLOTS; ++i) {
            if (!(_presentSlots & (1 << i))) {
                nextEmpty = i;
                break;
            }
        }
        _nextSlot = (nextEmpty >= 0) ? (uint8_t)nextEmpty : (uint8_t)oldestSlot;
    }
}

void ShotHistory::begin() {
    if (!_fsMutex) {
        _fsMutex = xSemaphoreCreateMutex();
    }
    const size_t bufBytes = sizeof(ShotSample) * SB_HISTORY_ON_SHOT;
    if (!_samples) {
        _samples = static_cast<ShotSample*>(heap_caps_malloc(bufBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!_samples) _samples = static_cast<ShotSample*>(malloc(bufBytes));
        if (_samples) memset(_samples, 0, bufBytes);
    }
    if (!_frozen.samples) {
        _frozen.samples = static_cast<ShotSample*>(heap_caps_malloc(bufBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!_frozen.samples) _frozen.samples = static_cast<ShotSample*>(malloc(bufBytes));
        if (_frozen.samples) memset(_frozen.samples, 0, bufBytes);
    }
    if (!_writeScratch) {
        _writeScratch = static_cast<ShotSample*>(heap_caps_malloc(bufBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!_writeScratch) _writeScratch = static_cast<ShotSample*>(malloc(bufBytes));
        if (_writeScratch) memset(_writeScratch, 0, bufBytes);
    }
    ensureDir();
    scanSlots();
    _ready = (_samples != nullptr && _frozen.samples != nullptr && _writeScratch != nullptr);
}

void ShotHistory::ensureDir() {
    if (!LittleFS.exists(HISTORY_DIR)) {
        if (!LittleFS.begin(false, "/littlefs", 10, "spiffs") &&
            !LittleFS.begin(false, "/littlefs", 10, "littlefs") &&
            !LittleFS.begin(true,  "/littlefs", 10, "spiffs") &&
            !LittleFS.begin(true,  "/littlefs", 10, "littlefs")) {
            SB_LOGE("LittleFS mount failed - history disabled");
            return;
        }
        LittleFS.mkdir(HISTORY_DIR);
    }
}

void ShotHistory::resetCapture(const char* profId, const char* profName, ShotMeta meta) {
    _count     = 0;
    _peakBar   = 0.0f;
    _doseG     = 0.0f;
    _settledDoseG = 0.0f;
    _meta      = meta;   // reset for every capture so a flush never inherits the last shot's origin
    _captureTouchMs.store(millis(), std::memory_order_release);
    _capturing = true;
    if (profId && profName) {
        strlcpy(_profileId,   profId,   sizeof(_profileId));
        strlcpy(_profileName, profName, sizeof(_profileName));
        _targetWeightG = 0.0f;   // named by the caller (passive, sim): not a profile run
    } else {
        const Profile& p = g_profile.profile();
        strlcpy(_profileId,   p.id,   sizeof(_profileId));
        strlcpy(_profileName, p.name, sizeof(_profileName));
        // The journal uses it as the recipe yield for this profile.
        _targetWeightG = p.targetWeightG;
    }
}

void ShotHistory::freezeShot(uint32_t shotDurationMs) {
    if (_count < 1 || !_samples || !_frozen.samples) {
        portENTER_CRITICAL(&_captureMux);
        _frozen.valid = false;
        portEXIT_CRITICAL(&_captureMux);
        return;
    }
    bool droppedOlder = false;
    portENTER_CRITICAL(&_captureMux);
    droppedOlder = _frozen.valid;
    std::swap(_frozen.samples, _samples);
    _frozen.count      = _count;
    _frozen.peakBar    = _peakBar;
    _frozen.cutoffG    = _doseG;
    _frozen.settledG   = _settledDoseG;
    const uint32_t lastSampleMs = (_frozen.count && _frozen.samples)
                                ? _frozen.samples[_frozen.count - 1].tMs : 0;
    // The shot's own brewing time. The tail samples that follow sit beyond it and must not stretch
    // it - the duration is how long the pump ran, not how long the cup kept filling.
    _frozen.durationMs = shotFrozenDurationMs(shotDurationMs, lastSampleMs);
    strlcpy(_frozen.profileId,   _profileId,   sizeof(_frozen.profileId));
    strlcpy(_frozen.profileName, _profileName, sizeof(_frozen.profileName));
    _frozen.targetWeightG = _targetWeightG;
    _frozen.meta = _meta;
    _frozen.valid = true;
    // This shot's capture ends here. The next shot starts its own with resetCapture().
    _capturing = false;
    portEXIT_CRITICAL(&_captureMux);

    if (droppedOlder) {
        // Two shots finished before the first one reached the flash. The older curve is lost, which
        // cannot happen in practice: the write happens within a telemetry cycle of the shot ending.
        SB_LOGW("A shot is still waiting to be written - the older curve is dropped");
    }
}

void ShotHistory::addTailSample(const ShotSample& s) {
    portENTER_CRITICAL(&_captureMux);
    if (shotTailRoute(_frozen.valid) == ShotTailRoute::LIVE_CAPTURE) {
        portEXIT_CRITICAL(&_captureMux);
        // The tail started before the machine released the AC, so the freeze has not happened yet.
        // The samples belong to the live capture, which the freeze will pick up.
        addSample(s);
        return;
    }
    if (_frozen.samples && _frozen.count < SB_HISTORY_ON_SHOT) {
        _frozen.samples[_frozen.count++] = s;
        // The tail can only raise what the shot recorded, so the stored curve ends at the highest
        // weight the scale showed - the same figure the ledger records as the yield.
        shotTailAccumulate(s.weightG, s.pBar, _frozen.cutoffG, _frozen.peakBar);
    }
    portEXIT_CRITICAL(&_captureMux);
}

void ShotHistory::setSettledDose(float g) {
    portENTER_CRITICAL(&_captureMux);
    _settledDoseG = g;
    if (_frozen.valid) _frozen.settledG = g;
    portEXIT_CRITICAL(&_captureMux);
}

float ShotHistory::doseG() const {
    portENTER_CRITICAL(&_captureMux);
    const float d = ledgerDoseG(_doseG, _settledDoseG);
    portEXIT_CRITICAL(&_captureMux);
    return d;
}

void ShotHistory::addSample(const ShotSample& s) {
    if (!_capturing || !_samples) return;
    // Stamped before the capacity check: a shot longer than the buffer is still in progress.
    _captureTouchMs.store(millis(), std::memory_order_relaxed);
    if (_count >= SB_HISTORY_ON_SHOT) return;

    _samples[_count++] = s;
    if (s.pBar > _peakBar) _peakBar = s.pBar;
    if (s.weightG > _doseG)  _doseG   = s.weightG;
}

bool ShotHistory::captureLive(uint32_t maxIdleMs) const {
    if (!_capturing) return false;
    const uint32_t touched = _captureTouchMs.load(std::memory_order_acquire);
    return (uint32_t)(millis() - touched) < maxIdleMs;
}

void ShotHistory::setWallTime(uint64_t epochMs) {
    _wallSyncedAtMs.store(millis(), std::memory_order_relaxed);
    _wallBaseMs.store(epochMs, std::memory_order_release);
    SB_LOGD("Wall time synced to epoch %llu ms", (unsigned long long)epochMs);
}

uint64_t ShotHistory::wallTimeNow(TimeQuality* qualityOut) const {
    const uint64_t base = _wallBaseMs.load(std::memory_order_acquire);
    if (base == 0) {
        // No client has told the controller the time. It keeps its own clock synced from the
        // network, so that is used rather than the uptime - a shot stamped with the uptime would
        // show up in the ledger as a time in 1970.
        time_t now = time(nullptr);
        if (qualityOut) *qualityOut = deriveTimeQuality(false, (int64_t)now);
        if (now > 1700000000) return (uint64_t)now * 1000ULL;
        return (uint64_t)millis();
    }
    if (qualityOut) *qualityOut = deriveTimeQuality(true, 0);   // client/import-seeded clock: plausible, not verified
    const uint32_t syncedAt = _wallSyncedAtMs.load(std::memory_order_relaxed);
    return base + (uint64_t)(millis() - syncedAt);
}

int ShotHistory::saveShot() {
    ScopedFsLock lock(_fsMutex);
    if (!_ready || !_writeScratch) {
        return -1;
    }

    // Snapshot and swap the sample buffer out under _captureMux so the 100 Hz control task on Core 1
    // never blocks on LittleFS flash writes.
    bool     frozen = false;
    uint16_t count = 0;
    float    writtenDose = 0.0f;
    uint32_t durMs = 0;
    float    peak = 0.0f;
    char     profId[40] = {0};
    char     profName[SB_PROFILE_NAME_LEN] = {0};
    float    targetG = 0.0f;
    ShotMeta meta;

    portENTER_CRITICAL(&_captureMux);
    frozen = _frozen.valid;
    if (!frozen) _capturing = false;
    count = frozen ? _frozen.count : _count;
    if (count >= 2) {
        writtenDose = frozen ? ledgerDoseG(_frozen.cutoffG, _frozen.settledG)
                             : ledgerDoseG(_doseG, _settledDoseG);
        durMs = frozen ? _frozen.durationMs
                       : ((_count && _samples) ? _samples[_count - 1].tMs : 0);
        peak  = frozen ? _frozen.peakBar : _peakBar;
        strlcpy(profId,   frozen ? _frozen.profileId   : _profileId,   sizeof(profId));
        strlcpy(profName, frozen ? _frozen.profileName : _profileName, sizeof(profName));
        targetG = frozen ? _frozen.targetWeightG : _targetWeightG;
        meta = frozen ? _frozen.meta : _meta;
        if (frozen) {
            std::swap(_writeScratch, _frozen.samples);
            _frozen.valid = false;
        } else {
            std::swap(_writeScratch, _samples);
        }
    }
    portEXIT_CRITICAL(&_captureMux);

    if (count < 2) {
        SB_LOGW("Shot not saved: only %u samples captured.", count);
        return -1;
    }
    ensureDir();

    // Building the document chunk by chunk keeps peak RAM well under the 900-sample worst case.
    TimeQuality    tq = TimeQuality::Unknown;   // from the same clock decision as nowMs
    const uint64_t nowMs = wallTimeNow(&tq);
    char           slotName[32];
    snprintf(slotName, sizeof(slotName), "%s/%u.json", HISTORY_DIR, (unsigned)_nextSlot);
    char           tmpPath[36];
    snprintf(tmpPath, sizeof(tmpPath), "%s/tmp_%u.json", HISTORY_DIR, (unsigned)_nextSlot);

    File f = LittleFS.open(tmpPath, "w");
    if (!f) {
        SB_LOGE("Cannot write %s", tmpPath);
        return -1;
    }

    char escId[84];
    char escName[SB_PROFILE_NAME_LEN * 2 + 4];
    jsonEscape(profId, escId, sizeof(escId));
    jsonEscape(profName, escName, sizeof(escName));

    // The event id lets the journal drop a retried upload of the same shot. It is random rather
    // than derived from slot/seq, because those are reused when the ring wraps.
    uint8_t idBytes[16];
    esp_fill_random(idBytes, sizeof(idBytes));
    char eventId[33];
    formatEventId(idBytes, eventId);

    const uint32_t seqNum = _nextSeq ? _nextSeq : 1U;
    char head[768];
    const ShotHeaderFields hf{_nextSlot, seqNum, escId, escName, nowMs, durMs,
                              safeFloat(peak), safeFloat(writtenDose), count,
                              eventId, meta, tq, safeFloat(targetG)};
    const int hn = formatShotHeader(head, sizeof(head), hf, true);
    bool writeOk = (hn > 0 && (size_t)hn < sizeof(head));
    if (writeOk) {
        writeOk = (f.write((const uint8_t*)head, (size_t)hn) == (size_t)hn);
    }

    const ShotSample* src = _writeScratch;
    char row[96];
    for (uint16_t i = 0; writeOk && i < count; ++i) {
        const ShotSample& s = src[i];
        const int n = snprintf(row, sizeof(row),
                               "%s[%lu,%.2f,%.2f,%.2f,%u,%.1f,%.2f,%u]",
                               i ? "," : "", (unsigned long)s.tMs,
                               safeFloat(s.pBar), safeFloat(s.pTarget), safeFloat(s.flowVirt),
                               s.psmPct, safeFloat(s.weightG), safeFloat(s.flowWeight), s.phaseIdx);
        if (n < 0 || (size_t)n >= sizeof(row)) {
            writeOk = false;
            break;
        }
        if (f.write((const uint8_t*)row, (size_t)n) != (size_t)n) {
            writeOk = false;
            break;
        }
    }
    if (writeOk) {
        writeOk = (f.write((const uint8_t*)"]}", 2) == 2);
    }
    f.close();

    if (!writeOk) {
        LittleFS.remove(tmpPath);
        SB_LOGE("Short or failed write to %s - previous slot preserved", tmpPath);
        return -1;
    }

    if (!replaceSlotFile(tmpPath, slotName, _nextSlot)) {
        return -1;
    }

    _presentSlots |= (1 << _nextSlot);
    _nextSeq = (seqNum < UINT32_MAX) ? (seqNum + 1U) : 1U;

    SB_LOGI("Shot %u saved to %s (%u samples, %.1fs, peak %.2f bar, %.1f g)",
            _nextSlot, slotName, count, durMs / 1000.0f, peak, writtenDose);

    const int savedSlot = (int)_nextSlot;
    _nextSlot = (uint8_t)((_nextSlot + 1) % HISTORY_SLOTS);
    return savedSlot;
}

int ShotHistory::saveExternalShot(const char* profileId, const char* profileName,
                                  float peakBar, float doseG, uint32_t durationMs,
                                  uint64_t epochMs, const char* samplesJsonArray) {
    ScopedFsLock lock(_fsMutex);
    ensureDir();
    const uint8_t slot = _nextSlot;
    char slotName[32];
    snprintf(slotName, sizeof(slotName), "%s/%u.json", HISTORY_DIR, (unsigned)slot);
    char tmpPath[36];
    snprintf(tmpPath, sizeof(tmpPath), "%s/tmp_ext_%u.json", HISTORY_DIR, (unsigned)slot);

    File f = LittleFS.open(tmpPath, "w");
    if (!f) {
        SB_LOGE("Cannot write %s", tmpPath);
        return -1;
    }

    TimeQuality tq = TimeQuality::Unknown;
    if (epochMs == 0) {
        // The controller's own clock supplies the stamp, so its quality describes that clock.
        epochMs = wallTimeNow(&tq);
    } else {
        // The caller supplied the stamp: plausible, not proven synced.
        tq = externalTimeQuality(epochMs);
        if (tq == TimeQuality::Estimated && _wallBaseMs.load(std::memory_order_acquire) == 0) {
            setWallTime(epochMs);
        }
    }

    char escId[84];
    char escName[SB_PROFILE_NAME_LEN * 2 + 4];
    jsonEscape(profileId ? profileId : "custom", escId, sizeof(escId));
    jsonEscape(profileName ? profileName : "Custom", escName, sizeof(escName));

    // Imported curves are classified "external" so the journal never syncs them as controller shots.
    uint8_t idBytes[16];
    esp_fill_random(idBytes, sizeof(idBytes));
    char eventId[33];
    formatEventId(idBytes, eventId);
    const ShotMeta meta{ShotOrigin::External, false, false};

    const uint32_t seqNum = _nextSeq ? _nextSeq : 1U;
    char head[768];
    const ShotHeaderFields hf{slot, seqNum, escId, escName, epochMs, durationMs,
                              safeFloat(peakBar), safeFloat(doseG), 0,
                              eventId, meta, tq};
    const int hn = formatShotHeader(head, sizeof(head), hf, false);
    bool writeOk = (hn > 0 && (size_t)hn < sizeof(head));
    if (writeOk) {
        writeOk = (f.write((const uint8_t*)head, (size_t)hn) == (size_t)hn);
    }

    if (writeOk) {
        const char* arr = (samplesJsonArray && samplesJsonArray[0] == '[') ? samplesJsonArray : "[]";
        const size_t arrLen = strlen(arr);
        writeOk = (f.write((const uint8_t*)arr, arrLen) == arrLen) &&
                  (f.write((const uint8_t*)"}", 1) == 1);
    }
    f.close();

    if (!writeOk) {
        LittleFS.remove(tmpPath);
        SB_LOGE("Short or failed write to %s - previous slot preserved", tmpPath);
        return -1;
    }

    if (!replaceSlotFile(tmpPath, slotName, slot)) {
        return -1;
    }

    _presentSlots |= (1 << slot);
    _nextSeq = (seqNum < UINT32_MAX) ? (seqNum + 1U) : 1U;
    _nextSlot = (uint8_t)((slot + 1) % HISTORY_SLOTS);
    SB_LOGI("External shot %u saved to %s (%.1fs, peak %.2f bar, %.1f g)",
            slot, slotName, durationMs / 1000.0f, peakBar, doseG);
    return (int)slot;
}

String ShotHistory::summaryJson() const {
    ScopedFsLock lock(_fsMutex);
    String out;
    // One allocation of the worst-case size. Grown by += the String reallocates once per shot, and
    // every step up to 4 KB (CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL) lands in internal RAM and leaves
    // holes there. Above that threshold malloc places it in PSRAM. The journal sync task calls
    // this every 20 s.
    out.reserve(HISTORY_SLOTS * 768 + 64);
    out = "{\"ok\":true,\"count\":";
    out += String(count());
    out += ",\"shots\":[";
    bool first = true;
    for (int i = 0; i < HISTORY_SLOTS; ++i) {
        if (!(_presentSlots & (1 << i))) continue;
        char p[48];
        snprintf(p, sizeof(p), "%s/%d.json", HISTORY_DIR, i);
        File f = LittleFS.open(p, "r");
        if (!f) continue;
        char buf[768];   // the header grew with the identity fields; this still reaches ,"s":[
        size_t n = f.readBytes(buf, sizeof(buf) - 1);
        f.close();
        buf[n] = '\0';
        char* end = strstr(buf, ",\"s\":[");
        if (end) {
            *end = '}';
            *(end + 1) = '\0';
            if (!first) out += ",";
            first = false;
            out += buf;
        }
    }
    out += "]}";
    return out;
}

int ShotHistory::count() const {
    return __builtin_popcount(_presentSlots);
}

bool ShotHistory::readRaw(int slot, uint8_t** data, size_t* len) const {
    ScopedFsLock lock(_fsMutex);
    if (slot < 0 || slot >= HISTORY_SLOTS) return false;
    if (!(_presentSlots & (1 << slot))) return false;
    char p[48];
    snprintf(p, sizeof(p), "%s/%d.json", HISTORY_DIR, slot);
    File f = LittleFS.open(p, "r");
    if (!f) return false;

    const size_t sz = f.size();
    uint8_t* buf = (uint8_t*)malloc(sz + 1);
    if (!buf) { f.close(); return false; }
    size_t got = f.read(buf, sz);
    f.close();
    buf[got] = '\0';
    *data = buf;
    *len  = got;
    return true;
}

bool ShotHistory::readShot(int slot, String& jsonOut) const {
    uint8_t* buf = nullptr;
    size_t   len = 0;
    if (!readRaw(slot, &buf, &len)) return false;
    jsonOut = String((const char*)buf, len);
    free(buf);
    return true;
}

int ShotHistory::deleteShot(int slot) {
    ScopedFsLock lock(_fsMutex);
    if (slot < 0 || slot >= HISTORY_SLOTS) return -1;
    if (!(_presentSlots & (1 << slot))) return 0;
    char p[48];
    snprintf(p, sizeof(p), "%s/%d.json", HISTORY_DIR, slot);
    if (LittleFS.remove(p)) {
        _presentSlots &= ~(1 << slot);
        return 0;
    }
    return -1;
}

ShotHistory g_history;