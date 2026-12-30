// =================================================================================================
//  ota_service.h - Disarm-protected firmware / filesystem update   (docs/Architecture.md)
//
//  SAFETY INVARIANT: the PSM must be disarmed before a single flash sector is erased, and must not
//  be re-armed until the new image has booted and re-initialised itself. A brown-out half way
//  through a flash write must never leave the TRIAC gate high.
// =================================================================================================
#pragma once

#include <Arduino.h>
#include <Update.h>
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

enum class OtaResult : uint8_t { IDLE, RUNNING, OK, ERROR };
enum class OtaSessionKind : uint8_t { NONE = 0, UPLOAD, URL_DOWNLOAD };
enum class OtaSessionState : uint8_t {
    IDLE = 0,          // no active OTA session
    PREPARING,         // awaiting Core 1 maintenance grant before flash/abort cleanup
    ACTIVE,            // session admitted (disarming / transferring / flashing)
    CLEANING_UP,       // single cleanup owner aborting Update and restoring hardware
    FINALIZED_REBOOT   // terminal: Update.end(true) succeeded, awaiting ESP.restart()
};

// GitHub repository whose releases feed the "check for update" option. Override with
// -DSB_OTA_REPO="\"owner/name\"". Each channel is a release whose tag is the channel name
// ("production" or "beta"); the maintainer re-points that release at the latest build.
// Release assets must match SB_OTA_ASSET_NAME exactly (no arbitrary .bin fallback).
#ifndef SB_OTA_REPO
#define SB_OTA_REPO "smartlife3d/smartbrew-espresso"
#endif
#ifndef SB_OTA_ASSET_NAME
#define SB_OTA_ASSET_NAME "firmware.bin"
#endif

enum class OtaChannel : uint8_t { PRODUCTION, BETA };
enum class ReleaseCheck : uint8_t { IDLE, CHECKING, DONE, ERROR };

struct ReleaseInfo {
    OtaChannel channel = OtaChannel::PRODUCTION;
    char       tag[32]       = {0};
    char       name[64]      = {0};
    char       assetName[48] = {0};
    char       assetUrl[192] = {0};
    char       updatedAt[24] = {0};   // asset updated_at, ISO-8601
    char       assetId[24]   = {0};   // asset id, decimal
    uint32_t   size          = 0;
    bool       updateAvailable = false;
};

class OtaService {
public:
    void begin();

    // Call from AsyncWebServer's upload handler.
    bool tryBeginUpload(void* owner, uint32_t& outSessionId);
    bool isUploadOwner(void* owner) const;
    // Completes a browser upload session: runs idempotent failure recovery BEFORE releasing
    // ownership, or retains maintenance lock on success while the reboot timer runs.
    // Returns false if `owner` does not own the active upload session.
    bool finishUpload(void* owner, bool& outOk);
    // Called when the upload request's TCP connection closes. Runs failure recovery at once if
    // `owner` still owns an ACTIVE (not finalized) upload session; otherwise a no-op.
    void abortUpload(void* owner);
    void onUploadStart();
    void onUploadChunk(void* owner, uint8_t* data, size_t len, size_t index, size_t total, bool final);
    // True while any OTA session (upload, download, abort wind-down, or post-flash reboot wait)
    // owns the machine. Lock-free so Core 1 can check it inside the 100 Hz control tick.
    bool isBusy() const {
        return _maintenanceActive.load(std::memory_order_acquire);
    }
    OtaResult result() const { return _result.load(std::memory_order_relaxed); }
    uint32_t  written() const { return _written.load(std::memory_order_relaxed); }
    size_t    contentLength() const { return _total.load(std::memory_order_relaxed); }
    const char* message() const { return _msg; }
    const char* lastError() const { return _lastError; }

    // GitHub release pull (config.otaGitHubUrl) - returns true if the update completed.
    bool updateFromUrl(const char* url);

    // GitHub release channels. checkRelease() asks the GitHub API about the channel's release and
    // fills release(); installRelease() re-checks, then pulls and flashes the firmware asset.
    // Both block for several seconds: run them from a task, never from an HTTP handler.
    static const char* channelTag(OtaChannel c) { return c == OtaChannel::BETA ? "beta" : "production"; }
    bool checkRelease(OtaChannel channel);
    bool installRelease(OtaChannel channel);
    // True if the caller won the right to run a check/install (only one at a time).
    bool tryBeginReleaseJob();
    ReleaseCheck releaseState() const { return _relState.load(std::memory_order_acquire); }
    const ReleaseInfo& release() const { return _rel; }
    void finishCheck(bool ok, const char* err);   // leave the CHECKING state
    const char* releaseError() const { return _relError; }

    // Abort active OTA and recover hardware safely
    void abort();
    void checkWatchdog();
    // Schedules a delayed reboot after successful OTA with deterministic watchdog fallback if
    // task creation fails so maintenance cannot stay locked indefinitely.
    void scheduleReboot(uint32_t delayMs = 500);

    // Plan / rebuild guard: everything that must happen before a flash write.
    static void disarmForFlash();
    static void rearmAfterFailure();
    static void reportAfterUpdate();

private:
    bool tryBeginDownload(uint32_t& outSessionId);
    void finishSession(uint32_t sessionId, bool success, bool keepMaintenanceForReboot,
                       const char* abortErr = nullptr);

    mutable portMUX_TYPE   _sessionMux = portMUX_INITIALIZER_UNLOCKED;
    OtaSessionKind         _sessionKind = OtaSessionKind::NONE;
    OtaSessionState        _sessionState = OtaSessionState::IDLE;
    uint32_t               _sessionId = 0;
    uint32_t               _nextSessionId = 0;
    void*                  _uploadOwner = nullptr;
    bool                   _sessionAborting = false;
    bool                   _rebootTaskSpawned = false;
    std::atomic<bool>      _maintenanceActive{false};
    std::atomic<bool>      _rebootPending{false};
    std::atomic<uint32_t>  _rebootRequestedMs{0};
    std::atomic<uint32_t>  _rebootDelayMs{500};

    std::atomic<OtaResult> _result{OtaResult::IDLE};
    std::atomic<uint32_t>  _written{0};
    std::atomic<size_t>    _total{0};
    std::atomic<uint32_t>  _lastChunkMs{0};
    std::atomic<bool>      _aborted{false};
    std::atomic<bool>      _connecting{false};
    std::atomic<ReleaseCheck> _relState{ReleaseCheck::IDLE};
    ReleaseInfo            _rel;
    char                   _relError[96] = {0};
    SemaphoreHandle_t      _flashMutex = nullptr;
    char                   _msg[96] = {0};
    char                   _lastError[160] = {0};
};

extern OtaService g_ota;