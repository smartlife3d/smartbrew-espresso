// =================================================================================================
//  ota_service.cpp - see ota_service.h
// =================================================================================================

#include "ota_service.h"
#include "logger.h"
#include "hal/hal_psm.h"
#include "hal/hal_button.h"
#include "hal/hal_pressure.h"
#include "brew_controller.h"

#include <esp_task_wdt.h>
#include <HTTPClient.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>
#include <WiFi.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <mbedtls/platform.h>
#include <time.h>

// TLS certificate validity checks need wall-clock time. Before SNTP sync the clock reads near
// 1970 and every certificate looks "not yet valid", so OTA refuses to connect until it is set
// (same threshold as journal_client).
static constexpr time_t kOtaMinValidEpoch = 1700000000;

// -------------------------------------------------------------------------------------------------
// The precompiled Arduino IDF is built with CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC: every mbedTLS
// buffer comes from internal RAM. A TLS session needs two ~16 KB record buffers plus the
// handshake state, and with Wi-Fi, BLE and the web server running the largest free internal block
// is ~31 KB, so the GitHub handshake failed with "SSL - Memory allocation failed". Every mbedTLS
// allocation goes to PSRAM instead, the same placement as IDF's CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC
// (the S3 crypto peripherals work on PSRAM buffers). Small allocations used to stay internal for
// speed, but the many sub-1 KB handshake objects (certificate chain, bignums, contexts) then took
// internal RAM during every journal upload, on top of Wi-Fi, BLE and the web server. Internal RAM
// is only the fallback when PSRAM is exhausted.
// heap_caps_free() releases either kind, so buffers allocated before the switch are still safe.
static void* tlsCalloc(size_t n, size_t size) {
    const size_t bytes = n * size;
    if (size && bytes / size != n) return nullptr;
    void* p = heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) p = heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    return p;
}
static void tlsFree(void* p) { heap_caps_free(p); }

void OtaService::begin() {
    if (!_flashMutex) {
        _flashMutex = xSemaphoreCreateMutex();
    }
    if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0) {
        mbedtls_platform_set_calloc_free(tlsCalloc, tlsFree);
    }
    SB_LOGI("OTA service ready. Hardware interlocks and mutex protection armed.");
}

void OtaService::disarmForFlash() {
    SB_BANNER("");
    SB_LOGE("*** DISARMING POWER STAGE FOR FIRMWARE FLASH ***");
    g_psm.disarm();
    g_button.disarm();
    g_psm.setDutyPct(0.0f);
    digitalWrite(PIN_PSM_GATE, LOW);
    digitalWrite(PIN_BTN_TRIG, LOW);
    SB_LOGE("*** PSM & BUTTON DISARMED - physical outputs cannot be driven during flash. ***");
    SB_BANNER("");
    delay(50);
}

void OtaService::rearmAfterFailure() {
    // Hardware re-arming is serialized on Core 1 via releaseOtaMaintenance() so arming cannot
    // race physical control or another OTA session.
    g_ota._lastChunkMs.store(0, std::memory_order_relaxed);
    if (g_ota._result.load(std::memory_order_relaxed) == OtaResult::RUNNING) {
        g_ota._result.store(OtaResult::ERROR, std::memory_order_relaxed);
    }
    g_brew.releaseOtaMaintenance(true);
    SB_LOGI("Power stage re-armed via Core 1 (gate inhibited pending safety-hold evaluation) and button restored.");
}

void OtaService::scheduleReboot(uint32_t delayMs) {
    const uint32_t now = millis();
    bool shouldSpawn = false;
    portENTER_CRITICAL(&_sessionMux);
    if (!_rebootPending.load(std::memory_order_relaxed)) {
        _rebootRequestedMs.store(now, std::memory_order_relaxed);
        _rebootDelayMs.store(delayMs, std::memory_order_relaxed);
        _rebootPending.store(true, std::memory_order_release);
    } else {
        // Allow shortening an already-armed fallback deadline (e.g. HTTP completion callback
        // sending 200 OK after final chunk armed the fallback), never extending it.
        const uint32_t req      = _rebootRequestedMs.load(std::memory_order_relaxed);
        const uint32_t curDelay = _rebootDelayMs.load(std::memory_order_relaxed);
        const uint32_t elapsed  = (uint32_t)(now - req);
        const uint32_t newTotal = elapsed + delayMs;
        if (newTotal >= elapsed && newTotal < curDelay) {
            _rebootDelayMs.store(newTotal, std::memory_order_release);
        }
    }
    if (!_rebootTaskSpawned) {
        _rebootTaskSpawned = true;
        shouldSpawn = true;
    }
    portEXIT_CRITICAL(&_sessionMux);

    if (!shouldSpawn) {
        return;
    }
    const BaseType_t ok = xTaskCreate([](void* arg) {
        auto* self = static_cast<OtaService*>(arg);
        for (;;) {
            const uint32_t req = self->_rebootRequestedMs.load(std::memory_order_acquire);
            const uint32_t dly = self->_rebootDelayMs.load(std::memory_order_acquire);
            if ((uint32_t)(millis() - req) >= dly) {
                ESP.restart();
            }
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }, "reboot", 2048, this, 1, nullptr);
    if (ok != pdPASS) {
        SB_LOGE("OTA reboot task spawn failed - deterministic watchdog fallback will restart in %lu ms",
                (unsigned long)delayMs);
    }
}

void OtaService::finishSession(uint32_t sessionId, bool success, bool keepMaintenanceForReboot,
                               const char* abortErr) {
    // Fast pre-check before acquiring _flashMutex: terminal or already-cleaning sessions are immutable.
    portENTER_CRITICAL(&_sessionMux);
    if (_sessionId != sessionId || _sessionState != OtaSessionState::ACTIVE) {
        portEXIT_CRITICAL(&_sessionMux);
        return;
    }
    portEXIT_CRITICAL(&_sessionMux);

    // Serialize cancellation and finalization strictly through _flashMutex -> _sessionMux so an
    // in-flight Update.end(true) completes and commits FINALIZED_REBOOT before cleanup can inspect
    // the lifecycle state.
    if (_flashMutex) xSemaphoreTake(_flashMutex, portMAX_DELAY);

    portENTER_CRITICAL(&_sessionMux);
    if (_sessionId != sessionId || _sessionState != OtaSessionState::ACTIVE) {
        // Either Update.end(true) won and transitioned to FINALIZED_REBOOT while we waited for
        // _flashMutex, or another cleanup owner already claimed/finished this session.
        portEXIT_CRITICAL(&_sessionMux);
        if (_flashMutex) xSemaphoreGive(_flashMutex);
        return;
    }
    if (success && keepMaintenanceForReboot) {
        _sessionState = OtaSessionState::FINALIZED_REBOOT;
        _uploadOwner  = nullptr;
        portEXIT_CRITICAL(&_sessionMux);
        _connecting.store(false, std::memory_order_release);
        if (_flashMutex) xSemaphoreGive(_flashMutex);
        return;
    }
    _sessionState = OtaSessionState::CLEANING_UP;
    portEXIT_CRITICAL(&_sessionMux);

    _connecting.store(false, std::memory_order_release);

    if (Update.isRunning()) {
        Update.abort();
    }
    if (_result.load(std::memory_order_relaxed) == OtaResult::RUNNING) {
        _result.store(OtaResult::ERROR, std::memory_order_relaxed);
    }
    if (abortErr && abortErr[0] && _lastError[0] == '\0') {
        strlcpy(_lastError, abortErr, sizeof(_lastError));
    }
    rearmAfterFailure();

    portENTER_CRITICAL(&_sessionMux);
    if (_sessionId == sessionId) {
        _sessionKind     = OtaSessionKind::NONE;
        _sessionState    = OtaSessionState::IDLE;
        _uploadOwner     = nullptr;
        _sessionAborting = false;
        _maintenanceActive.store(false, std::memory_order_release);
    }
    portEXIT_CRITICAL(&_sessionMux);

    if (_flashMutex) xSemaphoreGive(_flashMutex);
}

void OtaService::abort() {
    OtaSessionKind kind = OtaSessionKind::NONE;
    OtaSessionState st = OtaSessionState::IDLE;
    uint32_t sid = 0;
    portENTER_CRITICAL(&_sessionMux);
    // Finalized sessions awaiting reboot and sessions already cleaning up or idle are immutable.
    if (_sessionState != OtaSessionState::ACTIVE && _sessionState != OtaSessionState::PREPARING) {
        portEXIT_CRITICAL(&_sessionMux);
        return;
    }
    _aborted.store(true, std::memory_order_release);
    _sessionAborting = true;
    kind = _sessionKind;
    st   = _sessionState;
    sid  = _sessionId;
    portEXIT_CRITICAL(&_sessionMux);

    if (kind == OtaSessionKind::UPLOAD && st == OtaSessionState::ACTIVE) {
        // Browser upload has no background worker task to clean up after a dropped socket:
        // serialize cleanup against _flashMutex; if finalization wins first, finishSession()
        // observes FINALIZED_REBOOT and leaves hardware disarmed for reboot.
        finishSession(sid, /*success=*/false, /*keepMaintenanceForReboot=*/false,
                      "OTA aborted by watchdog or user");
    }
    // For URL_DOWNLOAD, retain ownership until updateFromUrl()'s worker task exits and invokes
    // finishSession(sid, false, false, ...), preventing a new session from racing the exiting worker.
}

void OtaService::checkWatchdog() {
    // Deterministic fallback reboot if xTaskCreate("reboot") failed after a successful OTA.
    if (_rebootPending.load(std::memory_order_acquire)) {
        const uint32_t reqMs   = _rebootRequestedMs.load(std::memory_order_acquire);
        const uint32_t delayMs = _rebootDelayMs.load(std::memory_order_acquire);
        if ((uint32_t)(millis() - reqMs) >= delayMs) {
            SB_LOGW("Executing fallback reboot after successful OTA");
            ESP.restart();
        }
        return;
    }
    if (_connecting.load(std::memory_order_acquire)) return;
    if (!_maintenanceActive.load(std::memory_order_acquire)) return;
    OtaSessionState st = OtaSessionState::IDLE;
    portENTER_CRITICAL(&_sessionMux);
    st = _sessionState;
    portEXIT_CRITICAL(&_sessionMux);
    if (st != OtaSessionState::ACTIVE) return;
    const uint32_t last = _lastChunkMs.load(std::memory_order_relaxed);
    if (last != 0 && (uint32_t)(millis() - last) > 30000UL) {
        SB_LOGE("OTA session stalled (>30s) - aborting and recovering");
        abort();
    }
}

void OtaService::reportAfterUpdate() {
    if (g_ota.result() == OtaResult::OK) {
        SB_LOGI("OTA SUCCESS: %u bytes written. Rebooting into the new image.",
                (unsigned)g_ota.written());
    }
}

// -------------------------------------------------------------------------------------------------
bool OtaService::tryBeginUpload(void* owner, uint32_t& outSessionId) {
    if (!owner) return false;
    uint32_t sid = 0;
    portENTER_CRITICAL(&_sessionMux);
    if (_sessionState != OtaSessionState::IDLE || _sessionKind != OtaSessionKind::NONE) {
        portEXIT_CRITICAL(&_sessionMux);
        SB_LOGW("Browser upload rejected: OTA session already in progress");
        return false;
    }
    _sessionKind     = OtaSessionKind::UPLOAD;
    _sessionState    = OtaSessionState::PREPARING;
    _sessionId       = ++_nextSessionId;
    sid              = _sessionId;
    _uploadOwner     = owner;
    _sessionAborting = false;
    // Initialize cancellation & progress state during admission so an abort during disarm/delay
    // can never be overwritten.
    _aborted.store(false, std::memory_order_release);
    _connecting.store(false, std::memory_order_release);
    _result.store(OtaResult::RUNNING, std::memory_order_release);
    _written.store(0, std::memory_order_relaxed);
    _total.store(0, std::memory_order_relaxed);
    _lastChunkMs.store(millis(), std::memory_order_relaxed);
    _msg[0] = '\0';
    _lastError[0] = '\0';
    _maintenanceActive.store(true, std::memory_order_release);
    outSessionId = sid;
    portEXIT_CRITICAL(&_sessionMux);

    // Handshake with Core 1: Core 1 verifies IDLE / no AC / no calibration / no button pulse in
    // flight and disarms PSM + button itself before flash operations may begin.
    if (!g_brew.acquireOtaMaintenance(500)) {
        SB_LOGW("Browser upload rejected: Core 1 denied OTA maintenance (machine busy, calibrating, or AC active)");
        portENTER_CRITICAL(&_sessionMux);
        if (_sessionId == sid && _sessionState == OtaSessionState::PREPARING) {
            _sessionKind     = OtaSessionKind::NONE;
            _sessionState    = OtaSessionState::IDLE;
            _uploadOwner     = nullptr;
            _sessionAborting = false;
            _result.store(OtaResult::IDLE, std::memory_order_release);
            _maintenanceActive.store(false, std::memory_order_release);
        }
        portEXIT_CRITICAL(&_sessionMux);
        return false;
    }

    bool abortedEarly = false;
    portENTER_CRITICAL(&_sessionMux);
    if (_sessionId == sid && _sessionState == OtaSessionState::PREPARING) {
        _sessionState = OtaSessionState::ACTIVE;
        abortedEarly  = _sessionAborting || _aborted.load(std::memory_order_acquire);
    }
    portEXIT_CRITICAL(&_sessionMux);
    if (abortedEarly) {
        finishSession(sid, /*success=*/false, /*keepMaintenanceForReboot=*/false);
        return false;
    }
    return true;
}

bool OtaService::tryBeginDownload(uint32_t& outSessionId) {
    uint32_t sid = 0;
    portENTER_CRITICAL(&_sessionMux);
    if (_sessionState != OtaSessionState::IDLE || _sessionKind != OtaSessionKind::NONE) {
        portEXIT_CRITICAL(&_sessionMux);
        SB_LOGW("OTA from URL rejected: OTA session already in progress");
        return false;
    }
    _sessionKind     = OtaSessionKind::URL_DOWNLOAD;
    _sessionState    = OtaSessionState::PREPARING;
    _sessionId       = ++_nextSessionId;
    sid              = _sessionId;
    _uploadOwner     = nullptr;
    _sessionAborting = false;
    // Initialize cancellation & progress state during admission so an abort during disarm/delay
    // is never lost.
    _aborted.store(false, std::memory_order_release);
    _connecting.store(false, std::memory_order_release);
    _result.store(OtaResult::RUNNING, std::memory_order_release);
    _written.store(0, std::memory_order_relaxed);
    _total.store(0, std::memory_order_relaxed);
    _lastChunkMs.store(millis(), std::memory_order_relaxed);
    _msg[0] = '\0';
    _lastError[0] = '\0';
    _maintenanceActive.store(true, std::memory_order_release);
    outSessionId = sid;
    portEXIT_CRITICAL(&_sessionMux);

    if (!g_brew.acquireOtaMaintenance(500)) {
        SB_LOGW("OTA from URL rejected: Core 1 denied OTA maintenance (machine busy, calibrating, or AC active)");
        strlcpy(_lastError, "machine busy, calibrating, or pump active", sizeof(_lastError));
        portENTER_CRITICAL(&_sessionMux);
        if (_sessionId == sid && _sessionState == OtaSessionState::PREPARING) {
            _sessionKind     = OtaSessionKind::NONE;
            _sessionState    = OtaSessionState::IDLE;
            _uploadOwner     = nullptr;
            _sessionAborting = false;
            _result.store(OtaResult::ERROR, std::memory_order_release);
            _maintenanceActive.store(false, std::memory_order_release);
        }
        portEXIT_CRITICAL(&_sessionMux);
        return false;
    }

    bool abortedEarly = false;
    portENTER_CRITICAL(&_sessionMux);
    if (_sessionId == sid && _sessionState == OtaSessionState::PREPARING) {
        _sessionState = OtaSessionState::ACTIVE;
        abortedEarly  = _sessionAborting || _aborted.load(std::memory_order_acquire);
    }
    portEXIT_CRITICAL(&_sessionMux);
    if (abortedEarly) {
        finishSession(sid, /*success=*/false, /*keepMaintenanceForReboot=*/false);
        return false;
    }
    return true;
}

bool OtaService::isUploadOwner(void* owner) const {
    if (!owner) return false;
    portENTER_CRITICAL(&_sessionMux);
    const bool owns = (_sessionKind == OtaSessionKind::UPLOAD &&
                       _sessionState == OtaSessionState::ACTIVE &&
                       _uploadOwner == owner);
    portEXIT_CRITICAL(&_sessionMux);
    return owns;
}

bool OtaService::finishUpload(void* owner, bool& outOk) {
    outOk = false;
    if (!owner) return false;
    uint32_t sid = 0;
    portENTER_CRITICAL(&_sessionMux);
    if (_sessionKind != OtaSessionKind::UPLOAD || _uploadOwner != owner) {
        portEXIT_CRITICAL(&_sessionMux);
        return false;
    }
    if (_sessionState == OtaSessionState::FINALIZED_REBOOT) {
        // Already finalized and committed to flash: terminal until reboot.
        _uploadOwner = nullptr;
        portEXIT_CRITICAL(&_sessionMux);
        outOk = true;
        return true;
    }
    if (_sessionState != OtaSessionState::ACTIVE) {
        // Another caller (e.g., watchdog abort) already owns cleanup.
        portEXIT_CRITICAL(&_sessionMux);
        return false;
    }
    sid = _sessionId;
    portEXIT_CRITICAL(&_sessionMux);

    // Did not reach FINALIZED_REBOOT (aborted, truncated, or Update.end failed): run single-owner
    // recovery before releasing ownership.
    outOk = false;
    finishSession(sid, /*success=*/false, /*keepMaintenanceForReboot=*/false);
    return true;
}

void OtaService::abortUpload(void* owner) {
    if (!owner) return;
    uint32_t sid = 0;
    bool owns = false;
    portENTER_CRITICAL(&_sessionMux);
    owns = (_sessionKind == OtaSessionKind::UPLOAD &&
            _sessionState == OtaSessionState::ACTIVE &&
            _uploadOwner == owner);
    if (owns) {
        _aborted.store(true, std::memory_order_release);
        _sessionAborting = true;
        sid = _sessionId;
    }
    portEXIT_CRITICAL(&_sessionMux);
    if (!owns) return;   // finalized, already cleaned up, or another request's session
    SB_LOGW("OTA upload connection closed before completion - aborting and recovering");
    finishSession(sid, /*success=*/false, /*keepMaintenanceForReboot=*/false,
                  "upload connection closed before completion");
}

void OtaService::onUploadStart() {
    // State (_result, _aborted, _written, _lastChunkMs) was already initialized during admission
    // so an abort arriving during disarmForFlash() is preserved.
    disarmForFlash();
    SB_LOGI("OTA upload started.");
}

void OtaService::onUploadChunk(void* owner, uint8_t* data, size_t len, size_t index, size_t total, bool final) {
    uint32_t admittedSid = 0;
    if (index == 0) {
        if (!tryBeginUpload(owner, admittedSid)) {
            return;
        }
    } else {
        // Only the winning upload request may feed subsequent chunks.
        if (!isUploadOwner(owner)) {
            return;
        }
        // R3-06: Sticky abort. If aborted, reject chunks until a fresh upload starts at index 0.
        if (_aborted.load(std::memory_order_acquire) ||
            _result.load(std::memory_order_relaxed) != OtaResult::RUNNING) {
            return;
        }
    }

    if (_flashMutex) xSemaphoreTake(_flashMutex, portMAX_DELAY);

    // Revalidate session ownership, session ID (on index 0), and ACTIVE state AFTER acquiring
    // _flashMutex so a cancellation completing between admission/pre-check and lock acquisition
    // can never let an obsolete callback execute disarmForFlash(), Update.begin(), or flash writes.
    bool activeOwner = false;
    portENTER_CRITICAL(&_sessionMux);
    activeOwner = (_sessionKind == OtaSessionKind::UPLOAD &&
                   _sessionState == OtaSessionState::ACTIVE &&
                   _uploadOwner == owner &&
                   !_sessionAborting &&
                   (index != 0 || _sessionId == admittedSid));
    portEXIT_CRITICAL(&_sessionMux);

    if (!activeOwner || _aborted.load(std::memory_order_acquire) || g_psm.isArmed()) {
        if (_flashMutex) xSemaphoreGive(_flashMutex);
        return;
    }

    if (index == 0) {
        onUploadStart();
        _total.store(total, std::memory_order_relaxed);
        // Re-check after disarmForFlash() (which sleeps 50 ms) in case abort() arrived.
        portENTER_CRITICAL(&_sessionMux);
        activeOwner = (_sessionKind == OtaSessionKind::UPLOAD &&
                       _sessionState == OtaSessionState::ACTIVE &&
                       _sessionId == admittedSid &&
                       _uploadOwner == owner &&
                       !_sessionAborting);
        portEXIT_CRITICAL(&_sessionMux);
        if (!activeOwner || _aborted.load(std::memory_order_acquire) || g_psm.isArmed()) {
            _result.store(OtaResult::ERROR, std::memory_order_relaxed);
            _aborted.store(true, std::memory_order_release);
            strlcpy(_lastError, "OTA aborted or power stage armed before flash write", sizeof(_lastError));
            SB_LOGE("OTA ERROR: %s", _lastError);
            if (_flashMutex) xSemaphoreGive(_flashMutex);
            return;
        }
        // `total` is the request's Content-Length: the whole multipart body, i.e. the file plus
        // the form boundaries and part headers. Sizing the update with it left every upload a
        // few hundred bytes short, and Update.end() then aborted it (UPDATE_ERROR_ABORT, 12).
        // The file size is not known up front, so open the update unsized and close it with
        // end(true), which finalises exactly the bytes written. esp_ota_end() still verifies
        // the image header and SHA-256, so a truncated upload is rejected there.
        const size_t maxSpace = (size_t)ESP.getFreeSketchSpace();
        const size_t targetSize = UPDATE_SIZE_UNKNOWN;
        if (!Update.begin(targetSize, U_FLASH)) {
            _result.store(OtaResult::ERROR, std::memory_order_relaxed);
            _aborted.store(true, std::memory_order_release);
            snprintf(_lastError, sizeof(_lastError), "Update.begin failed (target %u, free %u)",
                     (unsigned)targetSize, (unsigned)maxSpace);
            SB_LOGE("OTA ERROR: %s", _lastError);
            if (_flashMutex) xSemaphoreGive(_flashMutex);
            return;
        }
    }

    _lastChunkMs.store(millis(), std::memory_order_relaxed);

    if (!Update.isRunning()) {
        if (_flashMutex) xSemaphoreGive(_flashMutex);
        return;
    }

    if (len > 0) {
        size_t w = Update.write(data, len);
        _written.fetch_add(w, std::memory_order_relaxed);
        if (w != len) {
            _result.store(OtaResult::ERROR, std::memory_order_relaxed);
            _aborted.store(true, std::memory_order_release);
            snprintf(_lastError, sizeof(_lastError), "short write %u/%u", (unsigned)w, (unsigned)len);
            Update.abort();
            SB_LOGE("OTA ERROR: %s", _lastError);
            if (_flashMutex) xSemaphoreGive(_flashMutex);
            return;
        }
    }

    if (final) {
        // Re-check abort before committing the boot image.
        bool abortBeforeCommit = false;
        portENTER_CRITICAL(&_sessionMux);
        abortBeforeCommit = (_sessionKind != OtaSessionKind::UPLOAD ||
                             _sessionState != OtaSessionState::ACTIVE ||
                             _uploadOwner != owner ||
                             _sessionAborting);
        portEXIT_CRITICAL(&_sessionMux);
        if (abortBeforeCommit || _aborted.load(std::memory_order_acquire) || g_psm.isArmed()) {
            _result.store(OtaResult::ERROR, std::memory_order_relaxed);
            _aborted.store(true, std::memory_order_release);
            if (_lastError[0] == '\0') {
                strlcpy(_lastError, "OTA aborted before image finalization", sizeof(_lastError));
            }
            Update.abort();
            if (_flashMutex) xSemaphoreGive(_flashMutex);
            return;
        }

        // end(true): finalise the bytes written (the update was opened unsized). The rollback
        // does not depend on this flag: the new image boots in PENDING_VERIFY and the control
        // task calls esp_ota_mark_app_valid_cancel_rollback() once it has run cleanly.
        if (Update.end(true)) {
            // Transition ACTIVE -> FINALIZED_REBOOT while still holding _flashMutex so any
            // concurrent finishSession() waiting on _flashMutex observes FINALIZED_REBOOT and
            // cannot re-arm hardware or release maintenance ownership.
            bool finalized = false;
            portENTER_CRITICAL(&_sessionMux);
            if (_sessionKind == OtaSessionKind::UPLOAD &&
                _sessionState == OtaSessionState::ACTIVE &&
                _uploadOwner == owner) {
                _sessionState = OtaSessionState::FINALIZED_REBOOT;
                finalized = true;
            }
            portEXIT_CRITICAL(&_sessionMux);
            if (finalized) {
                _result.store(OtaResult::OK, std::memory_order_release);
                snprintf(_msg, sizeof(_msg), "%u bytes", (unsigned)_written.load(std::memory_order_relaxed));
                SB_LOGI("OTA write complete (%u bytes). Arming deterministic reboot.",
                        (unsigned)_written.load(std::memory_order_relaxed));
                // Arm deterministic reboot immediately upon flash commitment so the controller
                // cannot stay disarmed indefinitely if the HTTP completion callback never runs.
                // The HTTP completion handler can still send 200 OK and shorten this deadline.
                scheduleReboot(1500);
            }
        } else {
            _result.store(OtaResult::ERROR, std::memory_order_relaxed);
            _aborted.store(true, std::memory_order_release);
            snprintf(_lastError, sizeof(_lastError), "Update.end failed (%d)", Update.getError());
            Update.abort();
            SB_LOGE("OTA ERROR: %s", _lastError);
        }
    }

    if (_flashMutex) xSemaphoreGive(_flashMutex);
}

// -------------------------------------------------------------------------------------------------
bool OtaService::updateFromUrl(const char* url) {
    if (!url || !*url) {
        SB_LOGW("OTA from URL: no URL configured");
        return false;
    }
    if (strncasecmp(url, "https://", 8) != 0) {
        SB_LOGE("OTA from URL rejected: non-HTTPS URL not permitted");
        strlcpy(_lastError, "HTTPS URL required", sizeof(_lastError));
        return false;
    }
    if (time(nullptr) < kOtaMinValidEpoch) {
        SB_LOGE("OTA from URL rejected: system clock not synced, cannot validate TLS certificate");
        strlcpy(_lastError, "clock not synced (TLS needs time)", sizeof(_lastError));
        return false;
    }

    uint32_t sessionId = 0;
    if (!tryBeginDownload(sessionId)) {
        return false;
    }

    disarmForFlash();

    // Check for an abort that arrived during admission or disarmForFlash() (state was already
    // initialized in tryBeginDownload() so early aborts are never overwritten).
    if (_aborted.load(std::memory_order_acquire)) {
        SB_LOGW("OTA download aborted before connect");
        finishSession(sessionId, /*success=*/false, /*keepMaintenanceForReboot=*/false,
                      "OTA aborted by watchdog or user");
        return false;
    }
    _lastChunkMs.store(millis(), std::memory_order_relaxed);
    _connecting.store(true, std::memory_order_release);

    HTTPClient http;
    WiFiClientSecure secureClient;
    // Verified TLS against the built-in Mozilla CA bundle (covers github.com and the
    // objects.githubusercontent.com / release-assets redirect hosts). This authenticates the
    // server; ESP-IDF's embedded SHA-256 check separately verifies image integrity only.
    secureClient.useBuiltinCACertBundle();
    const bool httpBegun = http.begin(secureClient, url);
    if (!httpBegun) {
        _result.store(OtaResult::ERROR, std::memory_order_relaxed);
        strlcpy(_lastError, "bad URL", sizeof(_lastError));
        finishSession(sessionId, /*success=*/false, /*keepMaintenanceForReboot=*/false);
        return false;
    }
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.setTimeout(20000);

    const int code = http.GET();
    _lastChunkMs.store(millis(), std::memory_order_relaxed);
    _connecting.store(false, std::memory_order_release);
    if (code != 200 || _aborted.load(std::memory_order_acquire)) {
        _result.store(OtaResult::ERROR, std::memory_order_relaxed);
        if (!_aborted.load(std::memory_order_acquire)) {
            snprintf(_lastError, sizeof(_lastError), "HTTP %d", code);
            SB_LOGE("OTA pull failed: HTTP %d", code);
        }
        http.end();
        finishSession(sessionId, /*success=*/false, /*keepMaintenanceForReboot=*/false,
                      "OTA aborted by watchdog or user");
        return false;
    }

    const int len = http.getSize();
    WiFiClient* stream = http.getStreamPtr();

    if (_flashMutex) xSemaphoreTake(_flashMutex, portMAX_DELAY);
    bool beginOk = false;
    if (_aborted.load(std::memory_order_acquire) || g_psm.isArmed()) {
        SB_LOGE("OTA aborted or power stage armed before Update.begin() - refusing flash erase");
        strlcpy(_lastError, _aborted.load(std::memory_order_relaxed)
                            ? "OTA aborted before flash write"
                            : "power stage armed before flash write",
                sizeof(_lastError));
    } else {
        // Size the update with the download's own length when the server sends one; otherwise open
        // it unsized. Either way end(true) below finalises exactly the bytes received.
        beginOk = Update.begin(len > 0 ? (size_t)len : UPDATE_SIZE_UNKNOWN, U_FLASH);
        if (!beginOk) {
            strlcpy(_lastError, "Update.begin failed", sizeof(_lastError));
        }
    }
    if (_flashMutex) xSemaphoreGive(_flashMutex);

    if (!beginOk) {
        _result.store(OtaResult::ERROR, std::memory_order_relaxed);
        http.end();
        finishSession(sessionId, /*success=*/false, /*keepMaintenanceForReboot=*/false);
        return false;
    }

    uint8_t buf[1024];
    size_t got = 0;
    int    seen = 0;
    const uint32_t startMs = millis();
    _lastChunkMs.store(millis(), std::memory_order_relaxed);

    while (http.connected() && ((len < 0) || (seen < len))) {
        if (_aborted.load(std::memory_order_acquire)) {
            SB_LOGW("OTA download aborted by user/watchdog");
            http.end();
            finishSession(sessionId, /*success=*/false, /*keepMaintenanceForReboot=*/false,
                          "OTA aborted by watchdog or user");
            return false;
        }

        // Overall 5-minute timeout
        if ((uint32_t)(millis() - startMs) > 300000UL) {
            _result.store(OtaResult::ERROR, std::memory_order_relaxed);
            strlcpy(_lastError, "OTA download timeout (5 min exceeded)", sizeof(_lastError));
            http.end();
            finishSession(sessionId, /*success=*/false, /*keepMaintenanceForReboot=*/false);
            return false;
        }

        const size_t avail = stream->available();
        if (!avail) {
            // 30 s stall timeout
            if ((uint32_t)(millis() - _lastChunkMs.load(std::memory_order_relaxed)) > 30000UL) {
                _result.store(OtaResult::ERROR, std::memory_order_relaxed);
                strlcpy(_lastError, "OTA download stalled (>30s)", sizeof(_lastError));
                http.end();
                finishSession(sessionId, /*success=*/false, /*keepMaintenanceForReboot=*/false);
                return false;
            }
            delay(1);
            continue;
        }

        // Read only what is already here. Stream::readBytes() busy-waits, without yielding, until
        // the whole buffer has arrived, which kept the core 0 idle task off the CPU and let the
        // task watchdog reset the board mid-update.
        size_t want = sizeof(buf);
        if (avail < want) want = avail;
        if (len > 0 && (size_t)(len - seen) < want) want = (size_t)(len - seen);
        const int n = stream->read(buf, want);
        if (n <= 0) { delay(1); continue; }
        _lastChunkMs.store(millis(), std::memory_order_relaxed);

        if (_flashMutex) xSemaphoreTake(_flashMutex, portMAX_DELAY);
        if (_aborted.load(std::memory_order_acquire) || g_psm.isArmed()) {
            if (_flashMutex) xSemaphoreGive(_flashMutex);
            SB_LOGW("OTA download aborted or power stage armed mid-write");
            http.end();
            finishSession(sessionId, /*success=*/false, /*keepMaintenanceForReboot=*/false,
                          "OTA aborted by watchdog or user");
            return false;
        }
        size_t writtenBytes = Update.write(buf, (size_t)n);
        if (_flashMutex) xSemaphoreGive(_flashMutex);

        if (writtenBytes != (size_t)n) {
            _result.store(OtaResult::ERROR, std::memory_order_relaxed);
            snprintf(_lastError, sizeof(_lastError), "short write %u/%d", (unsigned)writtenBytes, n);
            http.end();
            finishSession(sessionId, /*success=*/false, /*keepMaintenanceForReboot=*/false);
            return false;
        }

        got += writtenBytes;
        seen += n;
        _written.store(got, std::memory_order_relaxed);
        // On a fast link this loop never waits for data, and Update.write() keeps the flash busy.
        // Sleep one tick every 8 KB so the core 0 idle task (watched by the task watchdog) runs.
        if ((got & 0x1FFF) < (size_t)n) vTaskDelay(1);
        if (got % 32768 < sizeof(buf)) SB_LOGD("OTA %u / %d bytes", (unsigned)got, len);
    }

    if (_flashMutex) xSemaphoreTake(_flashMutex, portMAX_DELAY);
    // A download that ended early is caught here: with a known length, fewer bytes than `len`
    // means the stream broke off. end(true) would otherwise finalise a short image.
    const bool abortedBeforeEnd = _aborted.load(std::memory_order_acquire) || g_psm.isArmed();
    const bool complete = !abortedBeforeEnd && ((len < 0) || (seen == len));
    const bool endOk = complete && Update.end(true);
    if (endOk) {
        // Transition ACTIVE -> FINALIZED_REBOOT and arm reboot while still holding _flashMutex
        // so terminal finalization is atomic against any concurrent abort().
        portENTER_CRITICAL(&_sessionMux);
        if (_sessionId == sessionId && _sessionState == OtaSessionState::ACTIVE) {
            _sessionState = OtaSessionState::FINALIZED_REBOOT;
            _uploadOwner  = nullptr;
        }
        portEXIT_CRITICAL(&_sessionMux);
        _connecting.store(false, std::memory_order_release);
        _result.store(OtaResult::OK, std::memory_order_release);
        _written.store(got, std::memory_order_relaxed);
        scheduleReboot(500);
    }
    if (_flashMutex) xSemaphoreGive(_flashMutex);

    if (endOk) {
        SB_LOGI("OTA pull complete: %u bytes. Rebooting into new firmware...", (unsigned)got);
        http.end();
        return true;
    } else {
        _result.store(OtaResult::ERROR, std::memory_order_relaxed);
        if (!_aborted.load(std::memory_order_acquire)) {
            snprintf(_lastError, sizeof(_lastError), "Update.end failed after %u bytes", (unsigned)got);
        }
        http.end();
        finishSession(sessionId, /*success=*/false, /*keepMaintenanceForReboot=*/false,
                      "OTA aborted by watchdog or user");
    }
    return false;
}

// -------------------------------------------------------------------------------------------------
//  GitHub release channels
//
//  The release for a channel is looked up by tag: GET /repos/<repo>/releases/tags/<channel>.
//  A re-pointed tag keeps its name, so "is there something new" compares the firmware asset's id
//  and updated_at with the pair saved in NVS (namespace "ota") after the last successful install.
// -------------------------------------------------------------------------------------------------
namespace {
constexpr const char* kNvsNs = "ota";

void loadInstalledMarker(OtaChannel ch, String& id, String& updated) {
    Preferences p;
    if (!p.begin(kNvsNs, true)) return;
    id      = p.getString(ch == OtaChannel::BETA ? "bId" : "pId", "");
    updated = p.getString(ch == OtaChannel::BETA ? "bUp" : "pUp", "");
    p.end();
}

void saveInstalledMarker(OtaChannel ch, const ReleaseInfo& r) {
    Preferences p;
    if (!p.begin(kNvsNs, false)) return;
    const bool b = (ch == OtaChannel::BETA);
    p.putString(b ? "bId" : "pId", r.assetId);
    p.putString(b ? "bUp" : "pUp", r.updatedAt);
    p.end();
}
}  // namespace

bool OtaService::tryBeginReleaseJob() {
    if (isBusy()) return false;
    ReleaseCheck expected = _relState.load(std::memory_order_acquire);
    if (expected == ReleaseCheck::CHECKING) return false;
    return _relState.compare_exchange_strong(expected, ReleaseCheck::CHECKING);
}

void OtaService::finishCheck(bool ok, const char* err) {
    if (!ok) strlcpy(_relError, err ? err : "check failed", sizeof(_relError));
    _relState.store(ok ? ReleaseCheck::DONE : ReleaseCheck::ERROR, std::memory_order_release);
}

bool OtaService::checkRelease(OtaChannel channel) {
    // The caller holds the CHECKING state (tryBeginReleaseJob()).
    _relError[0] = '\0';
    _rel = ReleaseInfo();
    _rel.channel = channel;
    strlcpy(_rel.tag, channelTag(channel), sizeof(_rel.tag));

    if (WiFi.status() != WL_CONNECTED) { finishCheck(false, "not connected to Wi-Fi"); return false; }

    if (time(nullptr) < kOtaMinValidEpoch) {
        SB_LOGE("OTA release check rejected: system clock not synced, cannot validate TLS certificate");
        finishCheck(false, "clock not synced (TLS needs time)");
        return false;
    }

    char url[160];
    snprintf(url, sizeof(url), "https://api.github.com/repos/%s/releases/tags/%s",
             SB_OTA_REPO, _rel.tag);

    WiFiClientSecure client;
    // Verified TLS against the built-in Mozilla CA bundle (api.github.com is covered). ESP-IDF's
    // embedded SHA-256 check verifies image integrity only; this provides transport authenticity.
    client.useBuiltinCACertBundle();
    HTTPClient http;
    if (!http.begin(client, url)) { finishCheck(false, "bad URL"); return false; }
    http.setUserAgent("espresso-profile-controller");   // the GitHub API rejects requests without one
    http.addHeader("Accept", "application/vnd.github+json");
    http.useHTTP10(true);          // no chunked encoding, so the body can be parsed from the stream
    http.setTimeout(15000);
    const int code = http.GET();
    if (code != 200) {
        char e[48];
        if (code == 404)      snprintf(e, sizeof(e), "no \"%s\" release on GitHub", _rel.tag);
        else if (code == 403) snprintf(e, sizeof(e), "GitHub rate limit, try later");
        else                  snprintf(e, sizeof(e), "GitHub HTTP %d", code);
        char tlsErr[80] = {0};
        client.lastError(tlsErr, sizeof(tlsErr));
        SB_LOGW("OTA release check failed: %s (%s; TLS: %s; heap %u, largest %u)", e,
                HTTPClient::errorToString(code).c_str(), tlsErr[0] ? tlsErr : "none",
                (unsigned)ESP.getFreeHeap(), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        http.end();
        finishCheck(false, e);
        return false;
    }

    StaticJsonDocument<512> filter;
    filter["name"] = true;
    filter["tag_name"] = true;
    JsonObject fa = filter["assets"].createNestedObject();
    fa["id"] = true;
    fa["name"] = true;
    fa["size"] = true;
    fa["updated_at"] = true;
    fa["browser_download_url"] = true;

    // Read the whole reply first, then parse it from memory. ArduinoJson reads a Stream one byte
    // at a time, and WiFiClientSecure::read() returns -1 at once when the TLS layer has no data
    // buffered, so a slow record made the parser stop with IncompleteInput (about 3 checks in 10).
    // This loop waits for data instead and only gives up after kBodyIdleMs without any.
    constexpr uint32_t kBodyIdleMs = 10000;
    constexpr size_t   kBodyMax    = 49152;   // a release reply is ~6-10 KB; cap against a runaway
    String body;
    body.reserve(12288);
    {
        WiFiClient& stream = http.getStream();
        const int contentLen = http.getSize();   // -1 when the server did not announce one
        uint8_t  chunk[512];
        uint32_t lastDataMs = millis();
        while (body.length() < kBodyMax && (millis() - lastDataMs) < kBodyIdleMs) {
            if (contentLen > 0 && body.length() >= (size_t)contentLen) break;   // all of it, keep-alive or not
            const int avail = stream.available();
            if (avail > 0) {
                const int n = stream.readBytes(chunk, avail < (int)sizeof(chunk) ? avail : (int)sizeof(chunk));
                if (n > 0) {
                    body.concat((const char*)chunk, (unsigned int)n);
                    lastDataMs = millis();
                }
            } else if (!stream.connected()) {
                break;   // the server closed the connection and everything is read
            } else {
                delay(5);
            }
        }
    }
    http.end();
    DynamicJsonDocument doc(4096);
    const DeserializationError jerr =
        deserializeJson(doc, body, DeserializationOption::Filter(filter));
    if (jerr) {
        SB_LOGW("OTA release check: JSON error %s after %u bytes", jerr.c_str(), (unsigned)body.length());
        finishCheck(false, body.length() ? "unreadable GitHub reply" : "GitHub reply timed out");
        return false;
    }

    strlcpy(_rel.name, doc["name"] | "", sizeof(_rel.name));
    // Require exact target firmware asset name (no fallback to arbitrary first .bin asset).
    JsonObject pick;
    for (JsonObject a : doc["assets"].as<JsonArray>()) {
        const char* n = a["name"] | "";
        if (strcmp(n, SB_OTA_ASSET_NAME) == 0) { pick = a; break; }
    }
    if (pick.isNull()) { finishCheck(false, "release missing " SB_OTA_ASSET_NAME); return false; }

    strlcpy(_rel.assetName, pick["name"] | "", sizeof(_rel.assetName));
    const char* rawUrl = pick["browser_download_url"] | "";
    const size_t urlLen = strlcpy(_rel.assetUrl, rawUrl, sizeof(_rel.assetUrl));
    strlcpy(_rel.updatedAt, pick["updated_at"] | "", sizeof(_rel.updatedAt));
    const uint64_t assetIdNum = pick["id"] | (uint64_t)0ULL;
    snprintf(_rel.assetId, sizeof(_rel.assetId), "%llu", (unsigned long long)assetIdNum);
    _rel.size = pick["size"] | 0UL;
    if (!rawUrl[0] || urlLen >= sizeof(_rel.assetUrl) ||
        strncasecmp(_rel.assetUrl, "https://", 8) != 0) {
        _rel.assetUrl[0] = '\0';
        finishCheck(false, "asset URL missing, non-HTTPS, or too long");
        return false;
    }

    String instId, instUp;
    loadInstalledMarker(channel, instId, instUp);
    _rel.updateAvailable = (instId != _rel.assetId) || (instUp != _rel.updatedAt);

    SB_LOGI("OTA release check [%s]: %s, asset %s (%u bytes, %s), update %s", _rel.tag, _rel.name,
            _rel.assetName, (unsigned)_rel.size, _rel.updatedAt,
            _rel.updateAvailable ? "available" : "not needed");
    finishCheck(true, nullptr);
    return true;
}

bool OtaService::installRelease(OtaChannel channel) {
    if (!checkRelease(channel)) return false;
    const ReleaseInfo info = _rel;   // updateFromUrl() takes seconds; keep a stable copy
    // The check state returns to DONE; the install itself is reported through result().
    if (!updateFromUrl(info.assetUrl)) return false;
    saveInstalledMarker(channel, info);   // the reboot is scheduled 500 ms out
    return true;
}

OtaService g_ota;