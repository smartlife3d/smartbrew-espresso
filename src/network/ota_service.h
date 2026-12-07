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

// GitHub repository whose releases feed the "check for update" option. Override with
// -DSB_OTA_REPO="\"owner/name\"". Each channel is a release whose tag is the channel name
// ("production" or "beta"); the maintainer re-points that release at the latest build.
#ifndef SB_OTA_REPO
#define SB_OTA_REPO "smartlife3d/smartbrew-espresso"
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
    void onUploadStart();
    void onUploadChunk(uint8_t* data, size_t len, size_t index, size_t total, bool final);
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

    // Plan / rebuild guard: everything that must happen before a flash write.
    static void disarmForFlash();
    static void rearmAfterFailure();
    static void reportAfterUpdate();

private:
    std::atomic<OtaResult> _result{OtaResult::IDLE};
    std::atomic<uint32_t>  _written{0};
    std::atomic<size_t>    _total{0};
    std::atomic<uint32_t>  _lastChunkMs{0};
    std::atomic<bool>      _aborted{false};
    std::atomic<bool>      _downloadInProgress{false};
    std::atomic<ReleaseCheck> _relState{ReleaseCheck::IDLE};
    ReleaseInfo            _rel;
    char                   _relError[96] = {0};
    SemaphoreHandle_t      _flashMutex = nullptr;
    char                   _msg[96] = {0};
    char                   _lastError[160] = {0};
};

extern OtaService g_ota;