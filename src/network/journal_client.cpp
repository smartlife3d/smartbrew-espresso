// =================================================================================================
//  journal_client.cpp - see journal_client.h
// =================================================================================================

#include "journal_client.h"
#include "config_schema.h"
#include "logger.h"
#include "ota_service.h"
#include "control/shot_history.h"

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <freertos/semphr.h>
#include <time.h>
#include <math.h>
#include <stdlib.h>
#include <algorithm>

namespace {

// Hardcoded on purpose, not configurable: a LAN attacker must not be able to redirect token
// traffic to a host of their choosing.
constexpr const char* kHost = "coffeebrew.smartlife3d.com";
constexpr const char* kHealthPath = "/api/health";
constexpr const char* kPairingsPath = "/api/device/v1/pairings";
constexpr const char* kClaimPath = "/api/device/v1/pairings/claim";

// Fallback device name sent at pairing when mcuHostname is empty.
constexpr const char* kDefaultDeviceName = "SmartBrew";

// TLS certificate validity checks need real time. Any epoch before this (Nov 2023) means SNTP has
// not set the clock yet and validation would fail or be meaningless.
constexpr time_t kMinValidEpoch = 1700000000;

// Minimum largest free internal block before a TLS request. OtaService::begin() installs a global
// mbedTLS allocator (mbedtls_platform_set_calloc_free) that puts every buffer >= 1 KB, including
// the two ~16 KB record buffers, in PSRAM; only small handshake state stays internal. The OTA
// GitHub handshake works with a ~31 KB largest internal block. The old 60 KB gate blocked all
// journal traffic on the bench (largest block 61428 < 61440, heap_free 121208, PSRAM 8.26 MB
// free). A 24 KB gate still blocked pairing from the web UI: with the web UI/WebSocket active the
// largest internal block was 18420 ("low heap 18420"), while the probe succeeded at 51188.
// 12 KB covers the internal part of the handshake; if a handshake malloc still fails, the request
// errors and is retried like any other network error.
constexpr uint32_t kMinLargestBlock = 12 * 1024;

constexpr uint32_t kProbeTaskStack = 10240;
constexpr uint32_t kPairTaskStack = 12288;

// Pairing server responses are small JSON objects. Anything bigger is refused.
constexpr int kMaxResponseBytes = 2048;

// Device endpoints allow 60 requests / 10 min per IP; a 6 s poll over the 5 min pairing lifetime
// is at most 50 polls plus the create/claim call.
constexpr uint32_t kPollIntervalMs = 6000;
constexpr uint32_t kRateLimitBackoffMs = 30000;
constexpr uint32_t kPairingTimeoutMs = 5UL * 60UL * 1000UL;
constexpr int kMaxConsecutiveNetErrors = 5;

constexpr size_t kMaxTokenLen = 512;
constexpr size_t kMaxPollTokenLen = 256;
constexpr size_t kMaxPairingIdLen = 64;

// NVS
constexpr const char* kNvsNs = "journ";
constexpr const char* kKeyUuid = "uuid";
constexpr const char* kKeyToken = "token";
// Baseline marker, written and verified BEFORE the token when a link is established; cleared by
// the sync task once the baseline is on flash. "bl" (u8 = 1) is the pending flag; "bls" (blob)
// holds a nonce and the eventIds that were in the ledger at pairing completion (the snapshot).
// "bl" without a valid "bls" is a mark from a build without snapshots: full-ledger baseline.
constexpr const char* kKeyBaseline = "bl";
constexpr const char* kKeyBaselineIds = "bls";
// Set when the server answered 401 to a shot upload; cleared on unlink and on a new pairing.
constexpr const char* kKeyRejected = "rej";
// Link id (u32, random, non-zero): identifies one link. Written and verified with the baseline
// marker BEFORE the token at pairing; the outbox file records the lid its queue belongs to.
// Created by the sync task for a link made by a build without link ids.
constexpr const char* kKeyLinkId = "lid";
// Seq high-water marks for the full-ledger baseline cutoff, each an 8-byte blob
// {lid (LE u32), seq (LE u32)} that is only valid while "lid" equals its lid:
//  "pseq": highest ledger seq at pairing completion (written after "lid", before the token);
//  "sseq": seq of the newest shot whose summary the server accepted (200/201).
constexpr const char* kKeyPairSeq = "pseq";
constexpr const char* kKeySyncSeq = "sseq";

// Shot sync
constexpr const char* kShotsPath = "/api/device/v1/shots";
constexpr const char* kOutboxPath = "/journal_outbox.json";
constexpr const char* kOutboxTmpPath = "/journal_outbox.json.tmp";
constexpr const char* kOutboxBakPath = "/journal_outbox.json.bak";
constexpr const char* kOutboxBadPath = "/journal_outbox.json.bad";
constexpr uint16_t kQueueCap = 100;
constexpr uint16_t kSeenCap = 200;
constexpr uint32_t kSyncTaskStack = 12288;
constexpr uint32_t kSyncIntervalMs = 20000;
constexpr uint32_t kBackoffBaseSec = 30;
constexpr uint32_t kBackoffMaxSec = 3600;
// A capture that has had no sample for this long is not a shot in progress (see captureLive()).
// Samples arrive at 10 Hz while brewing or watching a passive shot; a start waits at most
// buttonAckTimeoutMs (600 ms) for its acknowledgement.
constexpr uint32_t kCaptureStaleMs = 10000;
// A full outbox (100 records + 200 seen ids) is ~50 KB of JSON. Anything far beyond is corrupt.
constexpr size_t kMaxOutboxFileBytes = 64 * 1024;
constexpr size_t kOutboxDocBytes = 96 * 1024;   // PSRAM; stream parse copies the strings
constexpr size_t kSummaryDocBytes = 8 * 1024;   // PSRAM; filtered zero-copy parse of 15 headers
constexpr size_t kMaxSummaryShots = 32;         // ledger holds 15

// Curve upload
constexpr uint8_t kStageSummary = 0;
constexpr uint8_t kStageCurve = 1;
constexpr uint16_t kCurveHz = 5;                // every 2nd row of the 10 Hz shot file
constexpr uint16_t kMaxCurveSamples = 2000;     // server limit
// Rows used from one shot file (900 expected). Every 2nd of 3600 rows plus first/last/peak stays
// under kMaxCurveSamples.
constexpr uint16_t kMaxCurveRawRows = 3600;
constexpr uint32_t kMaxCurveTMs = 300000;       // server range for tMs
constexpr size_t kMaxCurveSampleChars = 36;     // "[299999,19.99,19.99,19.99,499.99]," is 34
// Free block (any 8-bit heap, PSRAM included) required before readShot(): the full shot JSON
// (up to 900 rows of 8 values) is a single String of several tens of KB.
constexpr uint32_t kCurveReadReserve = 64 * 1024;

// -------------------------------------------------------------------------------------------------
//  Small helpers
// -------------------------------------------------------------------------------------------------

// Writable view of a String's buffer (zero-copy JSON parse, scrubbing).
char* mutableBuf(String& s) { return const_cast<char*>(s.c_str()); }

// Best-effort wipe of a String that held a secret before its buffer is freed.
void scrub(String& s) {
    if (s.length()) memset(mutableBuf(s), 0, s.length());
    s = "";
}

// ArduinoJson allocator that prefers PSRAM (the outbox and ledger summary documents are tens of
// KB; internal RAM is kept for TLS, Wi-Fi and BLE). Falls back to the default heap.
struct PsramAllocator {
    void* allocate(size_t n) {
        void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        return p ? p : malloc(n);
    }
    void deallocate(void* p) { free(p); }
    void* reallocate(void* p, size_t n) {
        void* q = heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        return q ? q : realloc(p, n);
    }
};
using PsramJsonDocument = BasicJsonDocument<PsramAllocator>;

void* psramCalloc(size_t n, size_t size) {
    void* p = heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : calloc(n, size);
}

bool isHex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }

bool validEventId(const char* s) {
    if (!s || strlen(s) != 32) return false;
    for (int i = 0; i < 32; ++i)
        if (!isHex(s[i])) return false;
    return true;
}

uint8_t hexNibble(char c) { return (c <= '9') ? (uint8_t)(c - '0') : (uint8_t)(c - 'a' + 10); }

// eventId (32 lowercase hex chars, validated by the caller) <-> 16 bytes.
void eventIdToBin(const char* id, uint8_t out[16]) {
    for (int i = 0; i < 16; ++i) out[i] = (uint8_t)((hexNibble(id[2 * i]) << 4) | hexNibble(id[2 * i + 1]));
}

void binToEventId(const uint8_t in[16], char out[33]) {
    for (int i = 0; i < 16; ++i) snprintf(out + 2 * i, 3, "%02x", in[i]);
}

// Reads and parses the ledger summary (filtered). Zero-copy: the strings in doc point into
// summary, which must outlive doc. False (logged) when the summary cannot be parsed or has no
// "shots" array; callers then never take a baseline or snapshot from it.
bool parseLedgerSummary(String& summary, PsramJsonDocument& doc) {
    summary = g_history.summaryJson();
    StaticJsonDocument<384> filter;
    JsonObject fs = filter["shots"].createNestedObject();
    for (const char* k : {"eventId", "origin", "isSimulation", "scaleValid", "timeQuality", "epochMs",
                          "durationMs", "peakBar", "doseG", "profileId", "profileName", "seq", "slot",
                          "targetWeightG"})
        fs[k] = true;
    const DeserializationError e =
        doc.capacity() ? deserializeJson(doc, mutableBuf(summary), DeserializationOption::Filter(filter))
                       : DeserializationError(DeserializationError::NoMemory);
    if (e) {
        SB_LOGW("[journal] ledger summary parse failed: %s", e.c_str());
        return false;
    }
    if (!doc["shots"].is<JsonArrayConst>()) {
        SB_LOGW("[journal] ledger summary has no shots array");
        return false;
    }
    return true;
}

// -------------------------------------------------------------------------------------------------
//  HTTPS helper
// -------------------------------------------------------------------------------------------------

// Fixed-capacity Stream sink for HTTPClient::writeToStream(), which reads the body in chunks and
// decodes chunked transfer encoding. Writes that would exceed the capacity are refused (return 0)
// and set overflow; writeToStream then fails with HTTPC_ERROR_STREAM_WRITE and stops reading.
// Memory never grows past the buffer allocated by the caller.
class BoundedSink : public Stream {
public:
    BoundedSink(char* buf, size_t cap) : buf_(buf), cap_(cap) { buf_[0] = '\0'; }
    size_t write(uint8_t c) override { return write(&c, 1); }
    size_t write(const uint8_t* data, size_t n) override {
        if (overflow_ || n > cap_ - len_) {
            overflow_ = true;
            return 0;
        }
        memcpy(buf_ + len_, data, n);
        len_ += n;
        buf_[len_] = '\0';
        return n;
    }
    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }
    bool overflow() const { return overflow_; }

private:
    char* buf_;
    size_t cap_;  // usable bytes; buf_ holds cap_ + 1 for the terminator
    size_t len_ = 0;
    bool overflow_ = false;
};

// One verified-TLS request to the hardcoded host. Returns true when an HTTP response was received
// (any status code); httpCode then holds it. On false, err holds the reason and httpCode holds the
// (negative) HTTPClient error if the request got that far. When readBody is false the body is not
// read (probe). bodyJson may be nullptr (no body). extraHeaderName/Value may be nullptr.
// bearerToken, if given, is sent as "Authorization: Bearer <token>"; the local copy is wiped after
// it is handed to HTTPClient (HTTPClient's own header copy is freed, not wiped, on destruction).
bool httpsJson(const char* method, const char* path, const char* bodyJson, const char* extraHeaderName,
               const char* extraHeaderValue, bool readBody, String& responseBody, int& httpCode,
               char* err, size_t errLen, const char* bearerToken = nullptr) {
    httpCode = 0;
    responseBody = "";
    err[0] = '\0';

    if (time(nullptr) <= kMinValidEpoch) {
        strlcpy(err, "clock not synced", errLen);
        return false;
    }
    // No journal TLS while an OTA session owns the machine: the handshake competes with the
    // upload for Wi-Fi time and the contiguous internal heap. Callers already defer on
    // g_ota.isBusy(); this closes the window between their check and the request.
    if (g_ota.isBusy()) {
        strlcpy(err, "OTA in progress", errLen);
        return false;
    }
    {
        const uint32_t largest = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
        if (largest < kMinLargestBlock) {
            snprintf(err, errLen, "low heap %lu", (unsigned long)largest);
            return false;
        }
    }

    const String url = String("https://") + kHost + path;
    bool gotResponse = false;
    // Scope the TLS objects so their heap is released before the caller measures anything.
    {
        WiFiClientSecure client;
        client.useBuiltinCACertBundle();  // verified TLS; setInsecure() is never used here
        client.setHandshakeTimeout(10);
        HTTPClient http;
        http.setTimeout(10000);
        http.setReuse(false);
        // A redirect could move the request to another host, defeating the hardcoded host.
        http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
        if (!http.begin(client, url)) {
            strlcpy(err, "http begin failed", errLen);
        } else {
            if (extraHeaderName && extraHeaderValue) http.addHeader(extraHeaderName, extraHeaderValue);
            if (bearerToken) {
                String auth;
                auth.reserve(strlen(bearerToken) + 8);
                auth = "Bearer ";
                auth += bearerToken;
                http.addHeader("Authorization", auth);
                scrub(auth);
            }
            int code;
            if (bodyJson) {
                http.addHeader("Content-Type", "application/json");
                code = http.sendRequest(method, (uint8_t*)bodyJson, strlen(bodyJson));
            } else {
                code = http.sendRequest(method);
            }
            httpCode = code;
            if (code < 0) {
                strlcpy(err, HTTPClient::errorToString(code).c_str(), errLen);
            } else {
                gotResponse = true;
                if (readBody) {
                    const int size = http.getSize();  // -1 when chunked / unknown
                    if (size > kMaxResponseBytes) {
                        // Known Content-Length over the limit: reject without reading the body.
                        strlcpy(err, "response too large", errLen);
                        gotResponse = false;
                    } else {
                        // Bounded read: never getString(), which grows without limit on chunked
                        // or unknown-length bodies.
                        char* buf = (char*)malloc(kMaxResponseBytes + 1);
                        if (!buf) {
                            snprintf(err, errLen, "low heap %lu",
                                     (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
                            gotResponse = false;
                        } else {
                            BoundedSink sink(buf, kMaxResponseBytes);
                            const int n = http.writeToStream(&sink);
                            if (sink.overflow()) {
                                strlcpy(err, "response too large", errLen);
                                gotResponse = false;
                            } else if (n >= 0) {
                                responseBody = buf;
                            }
                            // n < 0 without overflow: read error, body stays empty (as getString()
                            // did) and the caller's JSON parse rejects it.
                            // The body may hold a secret (device token): wipe before freeing.
                            memset(buf, 0, kMaxResponseBytes + 1);
                            free(buf);
                        }
                    }
                }
            }
            http.end();
        }
    }
    return gotResponse;
}

// -------------------------------------------------------------------------------------------------
//  TLS probe
// -------------------------------------------------------------------------------------------------

// Shared probe state. The probe task writes, handlers read. A spinlock critical section around the
// struct copy is enough: the copy is ~120 bytes and never blocks.
portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
JournalTlsProbeResult g_result;

void setError(JournalTlsProbeResult& r, const char* msg) {
    strlcpy(r.error, msg, sizeof(r.error));
}

void publish(const JournalTlsProbeResult& r) {
    portENTER_CRITICAL(&g_mux);
    g_result = r;
    portEXIT_CRITICAL(&g_mux);
}

void probeTask(void*) {
    JournalTlsProbeResult r;
    r.running = true;
    r.freeHeapBefore = esp_get_free_heap_size();
    r.largestBlockBefore = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    const uint32_t t0 = millis();

    {
        String body;  // not read
        int code = 0;
        httpsJson("GET", kHealthPath, nullptr, nullptr, nullptr, false, body, code, r.error, sizeof(r.error));
        r.httpCode = code;
        r.ok = (code == 200);
        if (code > 0 && !r.ok) snprintf(r.error, sizeof(r.error), "unexpected HTTP %d", code);
    }

    r.elapsedMs = millis() - t0;
    r.freeHeapAfter = esp_get_free_heap_size();
    r.running = false;
    r.done = true;
    // ESP-IDF reports the minimum free stack in bytes.
    r.stackHighWaterBytes = (uint32_t)uxTaskGetStackHighWaterMark(nullptr);

    if (r.ok) {
        SB_LOGI("[journal] TLS probe ok code=%d %ums heap %u->%u stackHWM=%u", r.httpCode,
                (unsigned)r.elapsedMs, (unsigned)r.freeHeapBefore, (unsigned)r.freeHeapAfter,
                (unsigned)r.stackHighWaterBytes);
    } else {
        SB_LOGW("[journal] TLS probe failed: %s code=%d %ums heap %u->%u stackHWM=%u", r.error, r.httpCode,
                (unsigned)r.elapsedMs, (unsigned)r.freeHeapBefore, (unsigned)r.freeHeapAfter,
                (unsigned)r.stackHighWaterBytes);
    }
    publish(r);
    vTaskDelete(nullptr);
}

// -------------------------------------------------------------------------------------------------
//  Pairing state
// -------------------------------------------------------------------------------------------------

enum class PairMode : uint8_t { Create, Claim };

struct LinkState {
    bool loaded = false;      // NVS read done (lazy, first call)
    bool linked = false;      // non-empty token in NVS
    bool taskAlive = false;   // a pairing task exists
    bool cancel = false;      // set by unlink; the task must not store a token
    JournalLinkState state = JournalLinkState::Unlinked;
    PairMode mode = PairMode::Create;
    char claimCode[9] = {0};  // normalised journal code (claim flow input)
    char pairingCode[9] = {0};
    char error[96] = {0};
    char uuid[37] = {0};
    // Shot sync (written by the sync task, pairing and unlink; read by status).
    bool pendingBaseline = false;  // mirrors NVS "bl": the ledger baseline is still to be taken
    bool tokenRejected = false;    // mirrors NVS "rej": server answered 401; no uploads until
                                   // unlink + new pairing
    bool rejNotDurable = false;    // 401 seen but neither "rej" nor token removal reached NVS yet;
                                   // the sync task retries until one of them is on flash
    uint32_t lid = 0;              // mirrors NVS "lid" (0: absent, link from a build without it)
    uint32_t gen = 0;              // bumped on every link/unlink (always under NvsGuard), so stale
                                   // task results and old queues are never paired with a new token
    uint16_t queueDepth = 0;
    uint16_t curvePending = 0;
    uint32_t dropped = 0;
    uint64_t lastSyncEpochMs = 0;
    char syncError[96] = {0};
    // Seq high-water marks (mirror NVS "pseq"/"sseq"); lid 0 = absent. Valid only when the mark's
    // lid equals the current lid.
    uint32_t pairSeqLid = 0, pairSeq = 0;
    uint32_t syncSeqLid = 0, syncSeq = 0;
    // Diagnostics
    uint16_t seenCount = 0;
    uint64_t lastScanEpochMs = 0;
    uint32_t syncCycles = 0;
    // Resync: the handler bumps resyncReq (bound to the link gen); the sync task sets resyncDone
    // to the request it finished and resyncCleared to its result.
    uint32_t resyncReq = 0;
    uint32_t resyncReqGen = 0;
    uint32_t resyncDone = 0;
    uint16_t resyncCleared = 0;
    uint16_t resyncQueued = 0;
};

// g_lmux guards g_link (short copies only, never held across NVS or network).
portMUX_TYPE g_lmux = portMUX_INITIALIZER_UNLOCKED;
LinkState g_link;

// The sync task, once started. finishApproved() notifies it so the baseline is taken right away.
TaskHandle_t g_syncTask = nullptr;

// Serialises NVS access and the "store token vs. unlink" decision. Never held across network I/O.
// Function-local static init is thread-safe (GCC -fthreadsafe-statics).
SemaphoreHandle_t nvsLock() {
    static StaticSemaphore_t buf;
    static SemaphoreHandle_t h = xSemaphoreCreateMutexStatic(&buf);
    return h;
}

struct NvsGuard {
    NvsGuard() { xSemaphoreTake(nvsLock(), portMAX_DELAY); }
    ~NvsGuard() { xSemaphoreGive(nvsLock()); }
};

// Removes key if present; true only when it is verifiably absent afterwards.
bool removeKeyVerified(Preferences& p, const char* key) {
    if (p.isKey(key)) p.remove(key);
    return !p.isKey(key);
}

// ---- baseline marker ----------------------------------------------------------------------------

struct BaselineMarker {
    uint32_t nonce = 0;  // random, non-zero; the outbox file records the nonce it has applied
    uint8_t count = 0;
    uint8_t ids[kMaxSummaryShots][16];
    uint32_t maxSeq = 0;  // highest ledger seq at the snapshot (stored as "pseq", not in the blob)
};
constexpr size_t kMarkerHeadBytes = 5;  // nonce (LE u32) + count (u8)
constexpr size_t kMarkerMaxBytes = kMarkerHeadBytes + kMaxSummaryShots * 16;

size_t encodeMarker(const BaselineMarker& mk, uint8_t* buf) {
    for (int i = 0; i < 4; ++i) buf[i] = (uint8_t)(mk.nonce >> (8 * i));
    buf[4] = mk.count;
    memcpy(buf + kMarkerHeadBytes, mk.ids, (size_t)mk.count * 16);
    return kMarkerHeadBytes + (size_t)mk.count * 16;
}

bool decodeMarker(const uint8_t* buf, size_t n, BaselineMarker& mk) {
    if (n < kMarkerHeadBytes || n > kMarkerMaxBytes) return false;
    uint32_t nonce = 0;
    for (int i = 0; i < 4; ++i) nonce |= (uint32_t)buf[i] << (8 * i);
    const uint8_t count = buf[4];
    if (nonce == 0 || count > kMaxSummaryShots || n != kMarkerHeadBytes + (size_t)count * 16) return false;
    mk.nonce = nonce;
    mk.count = count;
    memcpy(mk.ids, buf + kMarkerHeadBytes, (size_t)count * 16);
    return true;
}

// Every valid eventId in the ledger right now (pairing completion). False with a reason if the
// ledger cannot be read; pairing then fails rather than risk uploading shots from before the link.
bool snapshotLedger(BaselineMarker& mk, char* why, size_t whyLen) {
    String summary;
    PsramJsonDocument doc(kSummaryDocBytes);
    if (!parseLedgerSummary(summary, doc)) {
        strlcpy(why, "ledger read failed", whyLen);
        return false;
    }
    mk.count = 0;
    mk.maxSeq = 0;
    for (JsonObjectConst o : doc["shots"].as<JsonArrayConst>()) {
        const uint32_t seq = o["seq"] | (uint32_t)0;
        if (seq > mk.maxSeq) mk.maxSeq = seq;
        const char* id = o["eventId"] | "";
        if (!validEventId(id)) continue;
        if (mk.count >= kMaxSummaryShots) {
            strlcpy(why, "ledger snapshot too large", whyLen);
            return false;
        }
        eventIdToBin(id, mk.ids[mk.count++]);
    }
    do {
        mk.nonce = esp_random();
    } while (mk.nonce == 0);
    return true;
}

// Writes the snapshot blob, then the pending flag, and reads both back. Caller holds NvsGuard.
bool writeMarker(Preferences& p, const BaselineMarker& mk) {
    uint8_t buf[kMarkerMaxBytes];
    const size_t n = encodeMarker(mk, buf);
    if (p.putBytes(kKeyBaselineIds, buf, n) != n) return false;
    if (p.putUChar(kKeyBaseline, 1) != 1) return false;
    uint8_t back[kMarkerMaxBytes];
    if (p.getBytesLength(kKeyBaselineIds) != n) return false;
    if (p.getBytes(kKeyBaselineIds, back, sizeof(back)) != n || memcmp(buf, back, n) != 0) return false;
    return p.isKey(kKeyBaseline) && p.getUChar(kKeyBaseline, 0) == 1;
}

// New random non-zero link id, different from the one in NVS (if any). Caller holds NvsGuard.
uint32_t newLinkId(Preferences& p) {
    const uint32_t old = p.isKey(kKeyLinkId) ? p.getUInt(kKeyLinkId, 0) : 0;
    uint32_t v;
    do {
        v = esp_random();
    } while (v == 0 || v == old);
    return v;
}

// Writes "lid" and reads it back. Caller holds NvsGuard.
bool writeLinkId(Preferences& p, uint32_t lid) {
    if (p.putUInt(kKeyLinkId, lid) != sizeof(uint32_t)) return false;
    return p.isKey(kKeyLinkId) && p.getUInt(kKeyLinkId, 0) == lid;
}

// Seq mark blob {lid, seq}, written and read back. Caller holds NvsGuard.
bool writeSeqMark(Preferences& p, const char* key, uint32_t lid, uint32_t seq) {
    uint8_t buf[8];
    for (int i = 0; i < 4; ++i) {
        buf[i] = (uint8_t)(lid >> (8 * i));
        buf[4 + i] = (uint8_t)(seq >> (8 * i));
    }
    if (p.putBytes(key, buf, sizeof(buf)) != sizeof(buf)) return false;
    uint8_t back[8];
    return p.getBytesLength(key) == sizeof(buf) && p.getBytes(key, back, sizeof(back)) == sizeof(back) &&
           memcmp(buf, back, sizeof(buf)) == 0;
}

// False when absent or malformed (lid and seq are then 0). Caller holds NvsGuard.
bool readSeqMark(Preferences& p, const char* key, uint32_t& lid, uint32_t& seq) {
    lid = seq = 0;
    if (!p.isKey(key) || p.getBytesLength(key) != 8) return false;
    uint8_t buf[8];
    if (p.getBytes(key, buf, sizeof(buf)) != sizeof(buf)) return false;
    for (int i = 0; i < 4; ++i) {
        lid |= (uint32_t)buf[i] << (8 * i);
        seq |= (uint32_t)buf[4 + i] << (8 * i);
    }
    if (lid == 0) seq = 0;
    return lid != 0;
}

bool validUuid(const char* s) {
    if (!s || strlen(s) != 36) return false;
    for (int i = 0; i < 36; ++i) {
        const bool dash = (i == 8 || i == 13 || i == 18 || i == 23);
        if (dash ? s[i] != '-' : !isHex(s[i])) return false;
    }
    return true;
}

void generateUuidV4(char out[37]) {
    uint8_t b[16];
    esp_fill_random(b, sizeof(b));
    b[6] = (b[6] & 0x0F) | 0x40;  // version 4
    b[8] = (b[8] & 0x3F) | 0x80;  // RFC 4122 variant
    snprintf(out, 37, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13],
             b[14], b[15]);
}

// Printable ASCII without spaces, quotes, backslashes or CR/LF (safe as a header value / JSON).
bool tokenChars(const char* s, size_t maxLen) {
    const size_t n = s ? strlen(s) : 0;
    if (n == 0 || n > maxLen) return false;
    for (size_t i = 0; i < n; ++i) {
        const char c = s[i];
        if (c <= 0x20 || c >= 0x7f || c == '"' || c == '\\') return false;
    }
    return true;
}

// [A-Za-z0-9_-], used for pairingId before it goes into the URL path.
bool idChars(const char* s, size_t maxLen) {
    const size_t n = s ? strlen(s) : 0;
    if (n == 0 || n > maxLen) return false;
    for (size_t i = 0; i < n; ++i) {
        const char c = s[i];
        if (!isalnum((unsigned char)c) && c != '-' && c != '_') return false;
    }
    return true;
}

// Read uuid + token presence from NVS once. Generates and stores the UUID if absent or invalid.
void ensureLoaded() {
    portENTER_CRITICAL(&g_lmux);
    const bool loaded = g_link.loaded;
    portEXIT_CRITICAL(&g_lmux);
    if (loaded) return;

    NvsGuard g;
    portENTER_CRITICAL(&g_lmux);
    const bool raced = g_link.loaded;
    portEXIT_CRITICAL(&g_lmux);
    if (raced) return;

    Preferences p;
    if (!p.begin(kNvsNs, false)) {
        SB_LOGW("[journal] NVS namespace unavailable");
        return;  // retried on next call
    }
    char uuid[37] = {0};
    // isKey first: Preferences logs an error for a missing key.
    if (p.isKey(kKeyUuid)) p.getString(kKeyUuid, uuid, sizeof(uuid));
    if (!validUuid(uuid)) {
        generateUuidV4(uuid);
        if (p.putString(kKeyUuid, uuid) != strlen(uuid)) {
            p.end();
            SB_LOGW("[journal] could not store device UUID");
            return;
        }
        SB_LOGI("[journal] generated device UUID ...%s", uuid + 32);
    }
    char tok[kMaxTokenLen + 8];
    const size_t tokLen = p.isKey(kKeyToken) ? p.getString(kKeyToken, tok, sizeof(tok)) : 0;
    const bool linked = tokLen > 0 && tok[0] != '\0';
    memset(tok, 0, sizeof(tok));
    const bool baseline = p.isKey(kKeyBaseline) && p.getUChar(kKeyBaseline, 0) == 1;
    const bool rejected = p.isKey(kKeyRejected) && p.getUChar(kKeyRejected, 0) == 1;
    const uint32_t lid = p.isKey(kKeyLinkId) ? p.getUInt(kKeyLinkId, 0) : 0;
    uint32_t pLid = 0, pSeq = 0, sLid = 0, sSeq = 0;
    readSeqMark(p, kKeyPairSeq, pLid, pSeq);
    readSeqMark(p, kKeySyncSeq, sLid, sSeq);
    p.end();

    portENTER_CRITICAL(&g_lmux);
    strlcpy(g_link.uuid, uuid, sizeof(g_link.uuid));
    g_link.linked = linked;
    g_link.lid = linked ? lid : 0;
    g_link.pairSeqLid = pLid;
    g_link.pairSeq = pSeq;
    g_link.syncSeqLid = sLid;
    g_link.syncSeq = sSeq;
    g_link.pendingBaseline = linked && baseline;
    g_link.tokenRejected = linked && rejected;
    if (g_link.tokenRejected) strlcpy(g_link.syncError, "token rejected - re-pair", sizeof(g_link.syncError));
    if (g_link.state != JournalLinkState::Pairing)
        g_link.state = linked ? JournalLinkState::Linked : JournalLinkState::Unlinked;
    g_link.loaded = true;
    portEXIT_CRITICAL(&g_lmux);
}

bool cancelled() {
    portENTER_CRITICAL(&g_lmux);
    const bool c = g_link.cancel;
    portEXIT_CRITICAL(&g_lmux);
    return c;
}

// End the pairing with an error: state back to Unlinked (or Error when the link could not be made
// durable) with the error text retained. If unlink cancelled the pairing, unlink already set the
// state and the error is dropped.
void finishFail(const char* msg, bool errorState = false) {
    portENTER_CRITICAL(&g_lmux);
    const bool wasCancelled = g_link.cancel;
    if (!wasCancelled) {
        g_link.state = errorState ? JournalLinkState::Error : JournalLinkState::Unlinked;
        strlcpy(g_link.error, msg, sizeof(g_link.error));
    }
    g_link.pairingCode[0] = '\0';
    g_link.claimCode[0] = '\0';
    g_link.taskAlive = false;
    portEXIT_CRITICAL(&g_lmux);
    if (wasCancelled) SB_LOGI("[journal] pairing cancelled");
    else SB_LOGW("[journal] pairing failed: %s", msg);
}

// Store the token and switch to Linked, unless unlink cancelled the pairing meanwhile. The NVS
// lock makes this decision atomic with respect to journalUnlink().
//
// Order on flash: (1) baseline marker with the ledger snapshot, verified; (2) new link id "lid",
// verified; (3) "rej" removed, verified; (4) "pseq" (pairing seq high-water mark, bound to the new
// lid; best effort); (5) token. A failure in (1)-(3) fails the pairing (Error
// state, no token), so a stored token always has its baseline marker and its own link id and never
// inherits an old 401. A reset between steps leaves a marker/lid without a token, which is ignored
// while unlinked and overwritten by the next pairing.
void finishApproved(const char* token) {
    enum class Fail : uint8_t { None, Cancelled, Snapshot, Nvs, Marker, LinkId, Rejected, Token };
    Fail fail = Fail::None;
    char why[48] = {0};
    uint32_t lid = 0;
    bool pseqOk = false;

    // Ledger I/O before taking the NVS lock. Shots finishing after this point are post-pairing.
    BaselineMarker mk;  // ~520 B on the pairing task stack (12 KB, TLS objects already released)
    const bool snapOk = snapshotLedger(mk, why, sizeof(why));
    {
        NvsGuard g;
        if (cancelled()) {
            fail = Fail::Cancelled;
        } else if (!snapOk) {
            fail = Fail::Snapshot;
        } else {
            Preferences p;
            if (!p.begin(kNvsNs, false)) {
                fail = Fail::Nvs;
            } else {
                if (!writeMarker(p, mk)) {
                    fail = Fail::Marker;
                    removeKeyVerified(p, kKeyBaseline);  // tidy; harmless without a token anyway
                } else if (!writeLinkId(p, lid = newLinkId(p))) {
                    fail = Fail::LinkId;
                } else if (!removeKeyVerified(p, kKeyRejected)) {
                    fail = Fail::Rejected;
                } else {
                    // Non-fatal: a blob left by an earlier link carries that link's lid and is
                    // ignored, so without "pseq" the full baseline only loses its cutoff.
                    pseqOk = writeSeqMark(p, kKeyPairSeq, lid, mk.maxSeq);
                    if (p.putString(kKeyToken, token) != strlen(token)) {
                        fail = Fail::Token;
                        p.remove(kKeyToken);
                    }
                }
                p.end();
            }
            if (fail == Fail::None) {
                portENTER_CRITICAL(&g_lmux);
                g_link.linked = true;
                g_link.state = JournalLinkState::Linked;
                g_link.error[0] = '\0';
                g_link.pairingCode[0] = '\0';
                g_link.claimCode[0] = '\0';
                g_link.taskAlive = false;
                g_link.pendingBaseline = true;
                g_link.tokenRejected = false;
                g_link.rejNotDurable = false;
                g_link.lid = lid;
                if (pseqOk) {
                    g_link.pairSeqLid = lid;
                    g_link.pairSeq = mk.maxSeq;
                }
                g_link.syncError[0] = '\0';
                ++g_link.gen;
                portEXIT_CRITICAL(&g_lmux);
            }
        }
    }
    switch (fail) {
        case Fail::None:
            SB_LOGI("[journal] linked (baseline snapshot: %u ledger shot(s), pairing seq %lu%s)",
                    (unsigned)mk.count, (unsigned long)mk.maxSeq, pseqOk ? "" : ", NOT stored");
            if (g_syncTask) xTaskNotifyGive(g_syncTask);  // apply the baseline now, not in up to 20 s
            break;
        case Fail::Cancelled: finishFail("cancelled"); break;
        case Fail::Snapshot:  finishFail(why, true); break;
        case Fail::Nvs:       finishFail("nvs unavailable", true); break;
        case Fail::Marker:    finishFail("baseline mark store failed", true); break;
        case Fail::LinkId:    finishFail("link id store failed", true); break;
        case Fail::Rejected:  finishFail("could not clear token-rejected flag", true); break;
        case Fail::Token:     finishFail("token store failed"); break;
    }
}

const char* pairStatusError(int code) {
    switch (code) {
        case 400: return "rejected by server";
        case 404: return "code not found or expired";
        case 409: return "code already used";
        case 410: return "pairing expired";
        case 429: return "rate limited, try again later";
        default:  return nullptr;
    }
}

// Copies a string or integer JSON value into out. False if missing or another type.
bool jsonIdString(JsonVariantConst v, char* out, size_t outLen) {
    if (v.is<const char*>()) {
        strlcpy(out, v.as<const char*>(), outLen);
        return true;
    }
    if (v.is<long>()) {
        snprintf(out, outLen, "%ld", v.as<long>());
        return true;
    }
    return false;
}

// Sleep in short slices so unlink cancels promptly. Returns false if cancelled.
bool sleepUnlessCancelled(uint32_t ms) {
    const uint32_t t0 = millis();
    while (millis() - t0 < ms) {
        if (cancelled()) return false;
        vTaskDelay(pdMS_TO_TICKS(250));
    }
    return !cancelled();
}

// The whole pairing run. Every exit path goes through done(), which publishes the outcome and wipes
// secrets. It returns normally (no vTaskDelete here) so String/JsonDocument destructors run and no
// heap is leaked.
void runPairing() {
    char err[96] = {0};
    char pairingId[kMaxPairingIdLen + 1] = {0};
    char pollToken[kMaxPollTokenLen + 1] = {0};
    String body;
    int code = 0;

    // Snapshot inputs.
    char uuid[37];
    char claimCode[9];
    PairMode mode;
    portENTER_CRITICAL(&g_lmux);
    strlcpy(uuid, g_link.uuid, sizeof(uuid));
    strlcpy(claimCode, g_link.claimCode, sizeof(claimCode));
    mode = g_link.mode;
    portEXIT_CRITICAL(&g_lmux);

    auto done = [&](const char* failMsg, const char* token) {
        if (token) finishApproved(token);
        else finishFail(failMsg);
        memset(pollToken, 0, sizeof(pollToken));
        scrub(body);
    };

    if (WiFi.status() != WL_CONNECTED) {
        done("wifi not connected", nullptr);
        return;
    }

    // ---- create / claim -------------------------------------------------------------------------
    {
        // Local copy: the web API may rewrite mcuHostname from another task while we serialise.
        char deviceName[sizeof(g_config.cfg().mcuHostname)];
        strlcpy(deviceName, g_config.cfg().mcuHostname, sizeof(deviceName));
        if (deviceName[0] == '\0') strlcpy(deviceName, kDefaultDeviceName, sizeof(deviceName));

        StaticJsonDocument<256> req;
        req["deviceUuid"] = uuid;
        req["deviceName"] = deviceName;
        if (mode == PairMode::Claim) req["code"] = claimCode;
        char reqBuf[256];
        serializeJson(req, reqBuf, sizeof(reqBuf));

        const char* path = (mode == PairMode::Claim) ? kClaimPath : kPairingsPath;
        if (!httpsJson("POST", path, reqBuf, nullptr, nullptr, true, body, code, err, sizeof(err))) {
            done(err, nullptr);
            return;
        }
        if (code != 200 && code != 201) {
            const char* m = pairStatusError(code);
            if (!m) {
                snprintf(err, sizeof(err), "unexpected HTTP %d", code);
                m = err;
            }
            done(m, nullptr);
            return;
        }

        DynamicJsonDocument doc(1024);
        // Zero-copy parse: strings point into body, so scrubbing body wipes them.
        if (deserializeJson(doc, mutableBuf(body)) != DeserializationError::Ok) {
            done("bad server response", nullptr);
            return;
        }
        const char* pt = doc["pollToken"] | "";
        if (!jsonIdString(doc.as<JsonObjectConst>()["pairingId"], pairingId, sizeof(pairingId)) ||
            !idChars(pairingId, kMaxPairingIdLen) || !tokenChars(pt, kMaxPollTokenLen)) {
            done("bad server response", nullptr);
            return;
        }
        strlcpy(pollToken, pt, sizeof(pollToken));
        if (mode == PairMode::Create) {
            char normalized[9];
            if (!journalNormalizeCode(doc["code"] | "", normalized, sizeof(normalized))) {
                done("bad server response", nullptr);
                return;
            }
            portENTER_CRITICAL(&g_lmux);
            if (!g_link.cancel) strlcpy(g_link.pairingCode, normalized, sizeof(g_link.pairingCode));
            portEXIT_CRITICAL(&g_lmux);
        }
        scrub(body);
    }
    SB_LOGI("[journal] pairing %s, awaiting approval", mode == PairMode::Claim ? "claimed" : "created");

    // ---- poll -----------------------------------------------------------------------------------
    const String pollPath = String(kPairingsPath) + "/" + pairingId;
    const uint32_t t0 = millis();
    int netErrors = 0;
    uint32_t wait = kPollIntervalMs;
    for (;;) {
        if (!sleepUnlessCancelled(wait)) {
            done("cancelled", nullptr);
            return;
        }
        if (millis() - t0 > kPairingTimeoutMs) {
            done("pairing timed out", nullptr);
            return;
        }
        wait = kPollIntervalMs;

        // Hold polling while an OTA session is busy; not a network error. The overall pairing
        // timeout above still applies, and polling continues as soon as OTA ends or fails.
        if (g_ota.isBusy()) continue;

        if (!httpsJson("GET", pollPath.c_str(), nullptr, "X-Poll-Token", pollToken, true, body, code, err,
                       sizeof(err))) {
            // Transient: Wi-Fi blip, low heap while something else uses TLS. Give up after a few.
            if (++netErrors >= kMaxConsecutiveNetErrors) {
                done(err, nullptr);
                return;
            }
            continue;
        }
        netErrors = 0;
        if (code == 429) {
            wait = kRateLimitBackoffMs;
            scrub(body);
            continue;
        }
        if (code != 200) {
            const char* m = pairStatusError(code);
            if (!m) {
                snprintf(err, sizeof(err), "unexpected HTTP %d", code);
                m = err;
            }
            done(m, nullptr);
            return;
        }

        DynamicJsonDocument doc(1024);
        if (deserializeJson(doc, mutableBuf(body)) != DeserializationError::Ok) {
            done("bad server response", nullptr);
            return;
        }
        const char* status = doc["status"] | "";
        if (strcmp(status, "approved") == 0) {
            const char* token = doc["deviceToken"] | "";
            if (!tokenChars(token, kMaxTokenLen)) {
                done("bad server response", nullptr);
                return;
            }
            done(nullptr, token);  // stores token, then scrubs body (which holds the token)
            return;
        }
        if (strcmp(status, "expired") == 0) {
            done("pairing expired", nullptr);
            return;
        }
        if (strcmp(status, "claimed") == 0) {
            // The token was already handed out once and this device did not receive it.
            done("pairing already completed elsewhere, start again", nullptr);
            return;
        }
        if (strcmp(status, "rejected") == 0 || strcmp(status, "denied") == 0) {
            done("pairing rejected", nullptr);
            return;
        }
        // pending / awaiting_approval / anything else: keep polling.
        scrub(body);
    }
}

void pairTask(void*) {
    runPairing();
    SB_LOGI("[journal] pairing task stackHWM=%u", (unsigned)uxTaskGetStackHighWaterMark(nullptr));
    vTaskDelete(nullptr);
}

bool startPairTask(PairMode mode, const char* claimCode) {
    ensureLoaded();
    portENTER_CRITICAL(&g_lmux);
    if (!g_link.loaded || g_link.linked || g_link.taskAlive || g_link.uuid[0] == '\0' ||
        g_link.state == JournalLinkState::Pairing) {
        portEXIT_CRITICAL(&g_lmux);
        return false;
    }
    g_link.state = JournalLinkState::Pairing;
    g_link.mode = mode;
    g_link.cancel = false;
    g_link.taskAlive = true;
    g_link.error[0] = '\0';
    g_link.pairingCode[0] = '\0';
    strlcpy(g_link.claimCode, claimCode ? claimCode : "", sizeof(g_link.claimCode));
    portEXIT_CRITICAL(&g_lmux);

    // Core 0, priority 1: below telemetry (3) and BLE (2); isolated from control (Core 1) and the
    // async web server.
    if (xTaskCreatePinnedToCore(pairTask, "journal_pair", kPairTaskStack, nullptr, 1, nullptr, 0) != pdPASS) {
        portENTER_CRITICAL(&g_lmux);
        g_link.state = JournalLinkState::Unlinked;
        g_link.taskAlive = false;
        g_link.claimCode[0] = '\0';
        strlcpy(g_link.error, "task create failed", sizeof(g_link.error));
        portEXIT_CRITICAL(&g_lmux);
        return false;
    }
    return true;
}

// -------------------------------------------------------------------------------------------------
//  Shot outbox + sync task
//
//  The outbox is owned by the sync task alone (no locking); only the counters shown by
//  journalStatus() are mirrored into g_link under g_lmux.
// -------------------------------------------------------------------------------------------------

struct OutboxRec {
    char eventId[33];
    char profileId[48];
    char profileName[SB_PROFILE_NAME_LEN + 8];
    char timeQuality[12];
    uint64_t occurredAtMs;
    uint64_t nextRetryEpochMs;
    uint32_t durationMs;
    uint32_t seq;     // ledger seq (persisted as "seq"; 0 in files from earlier builds)
    double peakBar;   // double: the JSON layer stores doubles, so values round-trip unchanged
    double yieldG;
    double targetWeightG;  // profile target yield; 0 = unknown (persisted as "targetWeightG")
    uint8_t attempts;
    uint8_t stage;    // kStageSummary or kStageCurve (persisted as "stage"; absent = summary)
    bool scaleValid;
};

struct Outbox {
    bool loaded = false;
    bool needBaseline = false;  // outbox file was absent or corrupt while linked
    const char* baselineReason = "";  // why needBaseline was set (static string, for the log)
    bool dirty = false;
    OutboxRec* q = nullptr;     // FIFO, q[0] oldest
    uint16_t qLen = 0;
    char (*seen)[33] = nullptr; // ring of resolved eventIds, oldest at seenStart
    uint16_t seenLen = 0;
    uint16_t seenStart = 0;
    uint32_t dropped = 0;
    uint64_t holdUntilMs = 0;   // RAM-only global gate after a transient failure
    // Link id the queued records belong to (persisted as "lid"; 0 = absent, file from a build
    // without link ids). Never assumed at load: syncCycle compares it with NVS "lid" and a
    // mismatch discards the queue before any upload.
    uint32_t lid = 0;
    uint32_t baselineNonce = 0; // nonce of the last snapshot baseline applied (persisted as "bl")
    bool legacyBaselineDone = false;  // full-ledger baseline for a mark without snapshot (RAM)
    uint32_t legacyBaselineGen = 0;
};

enum class LoadResult : uint8_t { Ok, Absent, Corrupt, Retry };

void setSyncError(const char* msg) {
    portENTER_CRITICAL(&g_lmux);
    strlcpy(g_link.syncError, msg ? msg : "", sizeof(g_link.syncError));
    portEXIT_CRITICAL(&g_lmux);
}

void publishCounts(const Outbox& ob) {
    uint16_t curves = 0;
    for (uint16_t i = 0; i < ob.qLen; ++i)
        if (ob.q[i].stage == kStageCurve) ++curves;
    portENTER_CRITICAL(&g_lmux);
    g_link.queueDepth = ob.qLen;
    g_link.curvePending = curves;
    g_link.dropped = ob.dropped;
    g_link.seenCount = ob.seenLen;
    portEXIT_CRITICAL(&g_lmux);
}

bool seenHas(const Outbox& ob, const char* id) {
    for (uint16_t i = 0; i < ob.seenLen; ++i)
        if (strcmp(ob.seen[(ob.seenStart + i) % kSeenCap], id) == 0) return true;
    return false;
}

void seenPush(Outbox& ob, const char* id) {
    if (seenHas(ob, id)) return;
    if (ob.seenLen < kSeenCap) {
        strlcpy(ob.seen[(ob.seenStart + ob.seenLen) % kSeenCap], id, 33);
        ++ob.seenLen;
    } else {
        strlcpy(ob.seen[ob.seenStart], id, 33);  // overwrite the oldest
        ob.seenStart = (ob.seenStart + 1) % kSeenCap;
    }
    ob.dirty = true;
}

// Removes id from the seen ring. The entries after it move one slot towards the oldest (order
// kept, seenStart unchanged), which is correct across the ring wrap.
bool seenRemove(Outbox& ob, const char* id) {
    uint16_t k = 0;
    while (k < ob.seenLen && strcmp(ob.seen[(ob.seenStart + k) % kSeenCap], id) != 0) ++k;
    if (k >= ob.seenLen) return false;
    for (uint16_t j = k; j + 1 < ob.seenLen; ++j)
        memcpy(ob.seen[(ob.seenStart + j) % kSeenCap], ob.seen[(ob.seenStart + j + 1) % kSeenCap], 33);
    --ob.seenLen;
    ob.dirty = true;
    return true;
}

bool queueHas(const Outbox& ob, const char* id) {
    for (uint16_t i = 0; i < ob.qLen; ++i)
        if (strcmp(ob.q[i].eventId, id) == 0) return true;
    return false;
}

void queueRemove(Outbox& ob, uint16_t idx) {
    if (idx >= ob.qLen) return;
    memmove(&ob.q[idx], &ob.q[idx + 1], (size_t)(ob.qLen - idx - 1) * sizeof(OutboxRec));
    --ob.qLen;
    ob.dirty = true;
}

// Appends; when full, drops the oldest record (counted, logged, marked seen so it is not re-queued).
void queuePush(Outbox& ob, const OutboxRec& r) {
    if (ob.qLen >= kQueueCap) {
        SB_LOGW("[journal] outbox full, dropped oldest shot %.8s", ob.q[0].eventId);
        seenPush(ob, ob.q[0].eventId);
        queueRemove(ob, 0);
        ++ob.dropped;
    }
    ob.q[ob.qLen++] = r;
    ob.dirty = true;
}

// Fills r from a ledger summary header or an outbox record (same field names except the
// timestamp and yield, given as keys). Returns false when the eventId is invalid.
bool recFromJson(JsonObjectConst o, const char* epochKey, const char* yieldKey, OutboxRec& r) {
    memset(&r, 0, sizeof(r));
    const char* id = o["eventId"] | "";
    if (!validEventId(id)) return false;
    strlcpy(r.eventId, id, sizeof(r.eventId));
    strlcpy(r.profileId, o["profileId"] | "", sizeof(r.profileId));
    strlcpy(r.profileName, o["profileName"] | "", sizeof(r.profileName));
    strlcpy(r.timeQuality, o["timeQuality"] | "unknown", sizeof(r.timeQuality));
    r.occurredAtMs = o[epochKey] | (uint64_t)0;
    r.durationMs = o["durationMs"] | (uint32_t)0;
    r.seq = o["seq"] | (uint32_t)0;
    r.peakBar = o["peakBar"] | 0.0;
    r.yieldG = o[yieldKey] | 0.0;
    // Absent in ledger files and outbox files from earlier builds.
    r.targetWeightG = o["targetWeightG"] | 0.0;
    r.scaleValid = o["scaleValid"] | false;
    return true;
}

// The upload payload; withRetry adds the outbox bookkeeping for the file.
void recToJson(const OutboxRec& r, JsonObject o, bool withRetry) {
    o["eventId"] = r.eventId;
    o["occurredAtMs"] = r.occurredAtMs;
    o["timeQuality"] = r.timeQuality;
    o["origin"] = "controller";  // only controller shots are queued
    o["profileId"] = r.profileId;
    o["profileName"] = r.profileName;
    o["durationMs"] = r.durationMs;
    o["peakBar"] = r.peakBar;
    o["yieldG"] = r.yieldG;
    o["scaleValid"] = r.scaleValid;
    // Only a real target is sent; the journal uses it as the yield of this profile's recipe.
    if (r.targetWeightG > 0 && r.targetWeightG <= 1000) o["targetWeightG"] = r.targetWeightG;
    o["isSimulation"] = false;   // simulated shots are never queued
    if (withRetry) {
        o["attempts"] = r.attempts;
        o["nextRetryEpochMs"] = r.nextRetryEpochMs;
        o["stage"] = r.stage;
        o["seq"] = r.seq;  // file only: the upload payload (and its server-side hash) is unchanged
    }
}

bool allocOutbox(Outbox& ob) {
    if (!ob.q) ob.q = static_cast<OutboxRec*>(psramCalloc(kQueueCap, sizeof(OutboxRec)));
    if (!ob.seen) ob.seen = static_cast<char(*)[33]>(psramCalloc(kSeenCap, 33));
    return ob.q && ob.seen;
}

// Moves a file that cannot be parsed out of the way (one .bad copy kept for diagnosis).
LoadResult quarantine(const char* path, const char* why) {
    if (LittleFS.exists(kOutboxBadPath)) LittleFS.remove(kOutboxBadPath);
    if (!LittleFS.rename(path, kOutboxBadPath)) LittleFS.remove(path);
    SB_LOGW("[journal] outbox file %s corrupt (%s): moved to %s", path, why, kOutboxBadPath);
    return LoadResult::Corrupt;
}

// Parses one outbox file into ob (reset first). Ok, Corrupt (file quarantined) or Retry.
LoadResult parseOutboxFile(Outbox& ob, const char* path) {
    ob.qLen = ob.seenLen = ob.seenStart = 0;
    ob.dropped = 0;
    ob.baselineNonce = 0;
    ob.lid = 0;

    File f = LittleFS.open(path, "r");
    if (!f) return LoadResult::Retry;
    const size_t size = f.size();
    if (size == 0 || size > kMaxOutboxFileBytes) {
        f.close();
        return quarantine(path, "size");
    }
    PsramJsonDocument doc(kOutboxDocBytes);
    if (doc.capacity() == 0) {
        f.close();
        return LoadResult::Retry;
    }
    const DeserializationError e = deserializeJson(doc, f);
    f.close();
    if (e) return quarantine(path, e.c_str());
    JsonArrayConst queue = doc["queue"];
    JsonArrayConst seen = doc["seen"];
    if (queue.isNull() || seen.isNull()) return quarantine(path, "schema");

    for (JsonVariantConst v : seen) {
        const char* id = v | "";
        if (validEventId(id)) seenPush(ob, id);
    }
    for (JsonObjectConst o : queue) {
        OutboxRec r;
        if (!recFromJson(o, "occurredAtMs", "yieldG", r)) continue;
        if (queueHas(ob, r.eventId) || seenHas(ob, r.eventId)) continue;
        r.attempts = (uint8_t)std::min<unsigned>(o["attempts"] | 0u, 255u);
        r.nextRetryEpochMs = o["nextRetryEpochMs"] | (uint64_t)0;
        // Absent in files from earlier builds: the summary is (re)sent first; a duplicate 200
        // then moves the record to the curve stage.
        r.stage = ((o["stage"] | 0u) == kStageCurve) ? kStageCurve : kStageSummary;
        queuePush(ob, r);
    }
    ob.dropped = doc["dropped"] | (uint32_t)0;
    ob.baselineNonce = doc["bl"] | (uint32_t)0;  // absent in files from earlier builds
    ob.lid = doc["lid"] | (uint32_t)0;           // absent in files from earlier builds
    ob.dirty = false;
    return LoadResult::Ok;
}

// Recovery order: main, else bak (committed copy from an interrupted rotation), else tmp (complete
// write whose rename failed; a truncated tmp fails to parse). The file used is promoted to main
// before anything else is written, so the next persistOutbox() never overwrites the only copy.
LoadResult loadOutbox(Outbox& ob) {
    if (!allocOutbox(ob)) return LoadResult::Retry;
    ob.qLen = ob.seenLen = ob.seenStart = 0;
    ob.dropped = 0;
    ob.baselineNonce = 0;
    ob.lid = 0;

    const char* const candidates[] = {kOutboxPath, kOutboxBakPath, kOutboxTmpPath};
    bool anyCorrupt = false;
    for (const char* path : candidates) {
        if (!LittleFS.exists(path)) continue;
        const LoadResult r = parseOutboxFile(ob, path);
        if (r == LoadResult::Retry) return r;
        if (r == LoadResult::Corrupt) {
            anyCorrupt = true;
            continue;
        }
        if (path != kOutboxPath) {
            if (!LittleFS.rename(path, kOutboxPath)) {
                SB_LOGW("[journal] outbox: could not promote %s to main, retrying later", path);
                return LoadResult::Retry;
            }
            SB_LOGI("[journal] outbox recovered from %s", path);
        }
        // Main is now the committed copy: bak is older, tmp is uncommitted.
        if (LittleFS.exists(kOutboxBakPath)) LittleFS.remove(kOutboxBakPath);
        if (LittleFS.exists(kOutboxTmpPath)) LittleFS.remove(kOutboxTmpPath);
        return LoadResult::Ok;
    }
    // Nothing usable. ob was reset by the last parse attempt (or never filled).
    ob.qLen = ob.seenLen = ob.seenStart = 0;
    ob.dropped = 0;
    ob.baselineNonce = 0;
    ob.lid = 0;
    return anyCorrupt ? LoadResult::Corrupt : LoadResult::Absent;
}

// Commit protocol. Never deletes the last committed copy:
//  1. write tmp, flush, close, re-open and check the size;
//  2. rename tmp -> main (LittleFS replaces an existing target atomically);
//  3. if the VFS refuses to rename onto an existing main: rename main -> bak, tmp -> main, then
//     remove bak. If tmp -> main fails, bak is renamed back to main.
// At every step main or bak holds a committed copy; loadOutbox() recovers main, else bak, else tmp.
bool persistOutbox(const Outbox& ob) {
    File f = LittleFS.open(kOutboxTmpPath, "w");
    if (!f) {
        SB_LOGW("[journal] outbox: cannot open tmp file");
        return false;
    }
    size_t written = 0;
    auto put = [&](const void* p, size_t n) {
        const size_t w = f.write((const uint8_t*)p, n);
        written += w;
        return w == n;
    };
    bool ok = true;
    char head[112];
    const int hn = snprintf(head, sizeof(head), "{\"v\":1,\"lid\":%lu,\"dropped\":%lu,\"bl\":%lu,\"queue\":[",
                            (unsigned long)ob.lid, (unsigned long)ob.dropped, (unsigned long)ob.baselineNonce);
    ok = hn > 0 && (size_t)hn < sizeof(head) && put(head, (size_t)hn);
    for (uint16_t i = 0; ok && i < ob.qLen; ++i) {
        StaticJsonDocument<512> d;
        recToJson(ob.q[i], d.to<JsonObject>(), true);
        if (i) ok = put(",", 1);
        const size_t need = measureJson(d);
        if (ok) {
            const size_t w = serializeJson(d, f);
            written += w;
            ok = (w == need);
        }
    }
    ok = ok && put("],\"seen\":[", 10);
    for (uint16_t i = 0; ok && i < ob.seenLen; ++i) {
        char item[40];
        const int n = snprintf(item, sizeof(item), "%s\"%s\"", i ? "," : "",
                               ob.seen[(ob.seenStart + i) % kSeenCap]);
        ok = put(item, (size_t)n);
    }
    ok = ok && put("]}", 2);
    f.flush();
    f.close();
    if (ok) {
        File c = LittleFS.open(kOutboxTmpPath, "r");
        ok = c && c.size() == written;
        if (c) c.close();
    }
    if (!ok) {
        SB_LOGW("[journal] outbox: tmp write incomplete, committed copy kept");
        LittleFS.remove(kOutboxTmpPath);
        return false;
    }

    if (LittleFS.rename(kOutboxTmpPath, kOutboxPath)) {
        if (LittleFS.exists(kOutboxBakPath)) LittleFS.remove(kOutboxBakPath);  // older than main
        return true;
    }
    if (!LittleFS.exists(kOutboxPath)) {
        // No main to rotate (first write, or bak holds the committed copy): tmp stays for recovery.
        SB_LOGW("[journal] outbox: rename tmp->main failed (no main), tmp kept for recovery");
        return false;
    }

    // Rotation fallback. A bak next to an existing main is older than main (left by a failed
    // "remove bak" step), so removing it keeps main as the committed copy.
    if (LittleFS.exists(kOutboxBakPath) && !LittleFS.remove(kOutboxBakPath)) {
        SB_LOGW("[journal] outbox: cannot remove stale bak, committed main kept");
        LittleFS.remove(kOutboxTmpPath);
        return false;
    }
    if (!LittleFS.rename(kOutboxPath, kOutboxBakPath)) {
        SB_LOGW("[journal] outbox: rename main->bak failed, committed main kept");
        LittleFS.remove(kOutboxTmpPath);
        return false;
    }
    if (!LittleFS.rename(kOutboxTmpPath, kOutboxPath)) {
        if (LittleFS.rename(kOutboxBakPath, kOutboxPath))
            SB_LOGW("[journal] outbox: rename tmp->main failed, previous main restored");
        else
            SB_LOGW("[journal] outbox: rename tmp->main failed, committed copy kept as bak");
        return false;
    }
    if (!LittleFS.remove(kOutboxBakPath))
        SB_LOGW("[journal] outbox: could not remove bak (removed at next load)");
    return true;
}

// Drops every queued record (marked seen, never uploaded). Returns the number discarded.
uint16_t discardQueue(Outbox& ob) {
    const uint16_t n = ob.qLen;
    for (uint16_t i = 0; i < ob.qLen; ++i) seenPush(ob, ob.q[i].eventId);
    ob.qLen = 0;
    if (n) ob.dirty = true;
    return n;
}

// The outbox on flash belongs to another link (or to no known link): drop the queue, the seen
// list, the dropped counter and the applied baseline nonce, and bind the empty outbox to lid. A
// baseline must follow before anything is uploaded (the pending snapshot if there is one, else a
// full-ledger baseline), so shots already in the ledger are not uploaded to this link.
void resetForLink(Outbox& ob, uint32_t lid) {
    SB_LOGW("[journal] outbox belongs to another link (lid %08lx, current %08lx): %u queued record(s) "
            "and %u seen id(s) discarded", (unsigned long)ob.lid, (unsigned long)lid, (unsigned)ob.qLen,
            (unsigned)ob.seenLen);
    ob.qLen = ob.seenLen = ob.seenStart = 0;
    ob.dropped = 0;
    ob.baselineNonce = 0;
    ob.holdUntilMs = 0;
    ob.legacyBaselineDone = false;
    ob.lid = lid;
    ob.needBaseline = true;
    ob.baselineReason = "outbox belonged to another link";
    ob.dirty = true;
}

// Snapshot baseline: records queued under an earlier link are discarded and the eventIds that
// were in the ledger at pairing completion are marked seen. Shots recorded after pairing are not
// in the snapshot and are queued normally. The applied nonce is persisted with the outbox, so a
// repeat (mark not cleared, reboot) is skipped and never discards post-pairing records.
void applySnapshotBaseline(Outbox& ob, const BaselineMarker& mk) {
    const uint16_t discarded = discardQueue(ob);
    unsigned marked = 0;
    char id[33];
    for (uint8_t i = 0; i < mk.count; ++i) {
        binToEventId(mk.ids[i], id);
        if (!seenHas(ob, id)) {
            seenPush(ob, id);
            ++marked;
            SB_LOGI("[journal] baseline (pairing snapshot): shot %.8s marked as not to upload "
                    "(in the ledger when the link was made)", id);
        }
    }
    ob.baselineNonce = mk.nonce;
    ob.dirty = true;
    SB_LOGI("[journal] baseline (pairing snapshot): %u shot(s) marked as not to upload, %u queued "
            "record(s) discarded", marked, (unsigned)discarded);
}

// Cutoff for the full-ledger baseline and for resync: shots with a ledger seq above it were
// recorded after the pairing (or after the newest shot the server accepted) of link lid. False
// when no mark for lid is known. allowSync false: the pairing mark only.
bool seqCutoff(uint32_t lid, bool allowSync, uint32_t& cut, const char*& source) {
    cut = 0;
    source = "";
    if (lid == 0) return false;
    portENTER_CRITICAL(&g_lmux);
    const bool pair = g_link.pairSeqLid == lid;
    const bool sync = allowSync && g_link.syncSeqLid == lid;
    const uint32_t pairSeq = g_link.pairSeq, syncSeq = g_link.syncSeq;
    portEXIT_CRITICAL(&g_lmux);
    if (pair) {
        cut = pairSeq;
        source = "pairing";
        return true;
    }
    if (sync) {
        cut = syncSeq;
        source = "last successful sync";
        return true;
    }
    return false;
}

// Full-ledger baseline: shots already in the ledger, and records left in the queue, are marked
// seen without uploading. Used when the outbox is absent/corrupt while linked without a pending
// snapshot, after a link id mismatch reset, and for a mark written by a build without snapshots.
// Shots recorded after the cutoff (seqCutoff) are never marked and queued records after it are
// kept: they belong to this link. Without a known cutoff, everything is marked (as before).
// Logs the reason, the cutoff and every shot it marks.
void takeBaseline(Outbox& ob, JsonArrayConst shots, const char* reason, uint32_t lid) {
    uint32_t cut = 0;
    const char* cutSrc = "";
    const bool haveCut = seqCutoff(lid, true, cut, cutSrc);
    // A seq of 0 is a ledger file from a build without seq: older than any sequenced shot.
    auto beforeCut = [&](uint32_t seq) { return !haveCut || seq == 0 || seq <= cut; };

    uint16_t discarded = 0, kept = 0;
    for (uint16_t i = 0; i < ob.qLen;) {
        if (beforeCut(ob.q[i].seq)) {
            SB_LOGI("[journal] baseline (%s): queued shot %.8s (seq %lu) discarded", reason, ob.q[i].eventId,
                    (unsigned long)ob.q[i].seq);
            seenPush(ob, ob.q[i].eventId);
            queueRemove(ob, i);
            ++discarded;
        } else {
            ++kept;
            ++i;
        }
    }
    unsigned marked = 0, spared = 0;
    for (JsonObjectConst o : shots) {
        const char* id = o["eventId"] | "";
        if (!validEventId(id) || seenHas(ob, id) || queueHas(ob, id)) continue;
        const uint32_t seq = o["seq"] | (uint32_t)0;
        if (!beforeCut(seq)) {
            ++spared;
            continue;
        }
        seenPush(ob, id);
        ++marked;
        SB_LOGI("[journal] baseline (%s): shot %.8s (seq %lu) marked as not to upload", reason, id,
                (unsigned long)seq);
    }
    ob.dirty = true;  // always write, so the file exists and the upgrade case does not repeat
    if (haveCut)
        SB_LOGI("[journal] baseline (%s): %u ledger shot(s) marked as not to upload, %u queued record(s) "
                "discarded; cutoff seq %lu (%s): %u ledger shot(s) and %u queued record(s) after it left to sync",
                reason, marked, (unsigned)discarded, (unsigned long)cut, cutSrc, spared, (unsigned)kept);
    else
        SB_LOGW("[journal] baseline (%s): %u ledger shot(s) marked as not to upload, %u queued record(s) "
                "discarded; no pairing/sync seq known for this link, so every ledger shot was marked",
                reason, marked, (unsigned)discarded);
}

// Ledger shots the sync uploads: controller origin, not simulated, valid eventId.
bool syncableShot(JsonObjectConst o) {
    if (strcmp(o["origin"] | "", "controller") != 0) return false;
    if (o["isSimulation"] | true) return false;  // missing flag counts as simulated
    return validEventId(o["eventId"] | "");
}

// Resync (user request): removes from seen every syncable ledger shot that is not queued and was
// recorded after this link's pairing (all of them when the pairing seq is unknown), so
// enqueueNew() queues it again. The server's eventId idempotency makes a repeat harmless.
uint16_t resyncLedger(Outbox& ob, JsonArrayConst shots, uint32_t lid) {
    uint32_t cut = 0;
    const char* cutSrc = "";
    const bool haveCut = seqCutoff(lid, false, cut, cutSrc);
    uint16_t cleared = 0, skipped = 0;
    for (JsonObjectConst o : shots) {
        if (!syncableShot(o)) continue;
        const char* id = o["eventId"] | "";
        if (queueHas(ob, id) || !seenHas(ob, id)) continue;
        const uint32_t seq = o["seq"] | (uint32_t)0;
        if (haveCut && (seq == 0 || seq <= cut)) {
            ++skipped;
            continue;
        }
        if (seenRemove(ob, id)) {
            ++cleared;
            SB_LOGI("[journal] resync: shot %.8s (seq %lu) cleared from seen", id, (unsigned long)seq);
        }
    }
    if (haveCut)
        SB_LOGI("[journal] resync: %u shot(s) cleared, %u recorded before pairing (seq <= %lu) left alone",
                (unsigned)cleared, (unsigned)skipped, (unsigned long)cut);
    else
        SB_LOGI("[journal] resync: %u shot(s) cleared (pairing seq unknown: all controller shots)",
                (unsigned)cleared);
    return cleared;
}

struct Candidate {
    JsonObjectConst o;
    uint32_t seq;
    uint64_t epochMs;
};

// Queues syncable ledger shots that are neither queued nor seen, oldest first (seq is the
// ledger's monotonic counter and survives ring wrap; epochMs breaks ties). Returns the number queued.
uint16_t enqueueNew(Outbox& ob, JsonArrayConst shots) {
    Candidate c[kMaxSummaryShots];
    size_t n = 0;
    for (JsonObjectConst o : shots) {
        if (n >= kMaxSummaryShots) break;
        if (!syncableShot(o)) continue;
        const char* id = o["eventId"] | "";
        if (queueHas(ob, id) || seenHas(ob, id)) continue;
        c[n++] = Candidate{o, o["seq"] | (uint32_t)0, o["epochMs"] | (uint64_t)0};
    }
    std::sort(c, c + n, [](const Candidate& a, const Candidate& b) {
        return a.seq != b.seq ? a.seq < b.seq : a.epochMs < b.epochMs;
    });
    uint16_t queued = 0;
    for (size_t i = 0; i < n; ++i) {
        OutboxRec r;
        if (!recFromJson(c[i].o, "epochMs", "doseG", r)) continue;
        queuePush(ob, r);
        ++queued;
        SB_LOGI("[journal] queued shot %.8s (seq %lu)", r.eventId, (unsigned long)c[i].seq);
    }
    return queued;
}

enum class TokenRead : uint8_t { Ok, Stale, Missing };

// Reads the device token into out (wiped by the caller), but only if the link generation is still
// gen and the token is not rejected. The check and the read happen under NvsGuard, and every gen
// bump (pairing, unlink) also happens under it, so the token returned belongs to generation gen.
TokenRead readTokenFor(uint32_t gen, char* out, size_t outLen) {
    out[0] = '\0';
    NvsGuard g;
    portENTER_CRITICAL(&g_lmux);
    const bool current = g_link.gen == gen && g_link.linked && !g_link.tokenRejected;
    portEXIT_CRITICAL(&g_lmux);
    if (!current) return TokenRead::Stale;
    Preferences p;
    if (!p.begin(kNvsNs, true)) return TokenRead::Missing;
    if (p.isKey(kKeyToken)) p.getString(kKeyToken, out, outLen);
    p.end();
    if (!tokenChars(out, kMaxTokenLen)) {
        memset(out, 0, outLen);
        return TokenRead::Missing;
    }
    return TokenRead::Ok;
}

enum class MarkerRead : uint8_t { Snapshot, Legacy, Stale, NvsError };

// Reads the pending baseline marker for link generation gen. Legacy: "bl" set without a valid
// snapshot blob (mark from a build without snapshots).
MarkerRead readMarker(uint32_t gen, BaselineMarker& mk) {
    NvsGuard g;
    portENTER_CRITICAL(&g_lmux);
    const bool same = g_link.gen == gen;
    portEXIT_CRITICAL(&g_lmux);
    if (!same) return MarkerRead::Stale;
    Preferences p;
    if (!p.begin(kNvsNs, true)) return MarkerRead::NvsError;
    uint8_t buf[kMarkerMaxBytes];
    size_t n = 0;
    const size_t len = p.isKey(kKeyBaselineIds) ? p.getBytesLength(kKeyBaselineIds) : 0;
    if (len > 0 && len <= sizeof(buf)) n = p.getBytes(kKeyBaselineIds, buf, sizeof(buf));
    p.end();
    return (n == len && n > 0 && decodeMarker(buf, n, mk)) ? MarkerRead::Snapshot : MarkerRead::Legacy;
}

// Clears the NVS baseline mark, unless a link/unlink happened since gen was sampled. True only if
// the "bl" flag is verifiably gone (a leftover "bls" blob without the flag is inert).
bool clearBaselineMark(uint32_t gen) {
    NvsGuard g;
    portENTER_CRITICAL(&g_lmux);
    const bool same = g_link.gen == gen;
    portEXIT_CRITICAL(&g_lmux);
    if (!same) return false;
    bool cleared = false;
    Preferences p;
    if (p.begin(kNvsNs, false)) {
        cleared = removeKeyVerified(p, kKeyBaseline);
        if (cleared && !removeKeyVerified(p, kKeyBaselineIds))
            SB_LOGW("[journal] baseline snapshot blob not removed (inert without the flag)");
        p.end();
    }
    if (cleared) {
        portENTER_CRITICAL(&g_lmux);
        g_link.pendingBaseline = false;  // gen cannot change while NvsGuard is held
        portEXIT_CRITICAL(&g_lmux);
    }
    return cleared;
}

// Link made by a build without link ids (token stored, no "lid"): create one so the outbox can be
// bound to this link. 0 if the link changed since gen was sampled or NVS refused the write; the
// caller uploads nothing until a lid exists.
uint32_t ensureLinkId(uint32_t gen) {
    NvsGuard g;
    portENTER_CRITICAL(&g_lmux);
    const bool same = g_link.gen == gen && g_link.linked;
    const uint32_t cur = g_link.lid;
    portEXIT_CRITICAL(&g_lmux);
    if (!same) return 0;
    if (cur) return cur;
    uint32_t lid = 0;
    Preferences p;
    if (p.begin(kNvsNs, false)) {
        // Always a fresh id (never one left in NVS by an earlier link), so no old file can match.
        lid = newLinkId(p);
        if (!writeLinkId(p, lid)) lid = 0;
        else SB_LOGI("[journal] link id created for existing link");
        p.end();
    }
    if (lid) {
        portENTER_CRITICAL(&g_lmux);
        g_link.lid = lid;  // gen cannot change while NvsGuard is held
        portEXIT_CRITICAL(&g_lmux);
    }
    return lid;
}

// The server accepted the summary of the shot with ledger seq for link generation gen: raise
// "sseq" (the full-baseline cutoff when the pairing seq is unknown). Best effort; one NVS write
// per accepted shot, skipped when seq is not newer or the link changed.
void noteSyncedSeq(uint32_t gen, uint32_t seq) {
    if (seq == 0) return;
    NvsGuard g;
    portENTER_CRITICAL(&g_lmux);
    const bool same = g_link.gen == gen && g_link.linked;
    const uint32_t lid = g_link.lid;
    const bool newer = g_link.syncSeqLid != lid || seq > g_link.syncSeq;
    portEXIT_CRITICAL(&g_lmux);
    if (!same || lid == 0 || !newer) return;
    bool ok = false;
    Preferences p;
    if (p.begin(kNvsNs, false)) {
        ok = writeSeqMark(p, kKeySyncSeq, lid, seq);
        p.end();
    }
    if (!ok) {
        SB_LOGW("[journal] could not store last synced seq %lu", (unsigned long)seq);
        return;
    }
    portENTER_CRITICAL(&g_lmux);
    g_link.syncSeqLid = lid;  // gen cannot change while NvsGuard is held
    g_link.syncSeq = seq;
    portEXIT_CRITICAL(&g_lmux);
}

enum class RejResult : uint8_t { Stale, Persisted, TokenRemoved, NotDurable };

// The server answered 401 for the token of link generation gen. Fail closed:
//  1. persist "rej" and read it back; else
//  2. remove the token (verified): the device is unlinked, error "token rejected, re-pair"; else
//  3. neither reached flash: uploads stay blocked in RAM (tokenRejected) and rejNotDurable makes
//     the sync task retry 1-2 every cycle. Never treated as done while only RAM knows.
// The gen check and the NVS writes happen under NvsGuard, so a 401 for a token that was replaced
// meanwhile never touches the new link.
RejResult persistRejection(uint32_t gen) {
    NvsGuard g;
    portENTER_CRITICAL(&g_lmux);
    const bool apply = g_link.gen == gen && g_link.linked;
    portEXIT_CRITICAL(&g_lmux);
    if (!apply) return RejResult::Stale;

    RejResult res = RejResult::NotDurable;
    Preferences p;
    if (p.begin(kNvsNs, false)) {
        p.putUChar(kKeyRejected, 1);
        if (p.isKey(kKeyRejected) && p.getUChar(kKeyRejected, 0) == 1) res = RejResult::Persisted;
        else if (removeKeyVerified(p, kKeyToken)) res = RejResult::TokenRemoved;
        p.end();
    }

    portENTER_CRITICAL(&g_lmux);
    if (res == RejResult::TokenRemoved) {
        g_link.linked = false;
        g_link.state = JournalLinkState::Unlinked;
        strlcpy(g_link.error, "token rejected, re-pair", sizeof(g_link.error));
        g_link.tokenRejected = false;
        g_link.rejNotDurable = false;
        g_link.pendingBaseline = false;
        g_link.lid = 0;
        g_link.syncError[0] = '\0';
        ++g_link.gen;
    } else {
        g_link.tokenRejected = true;  // blocks readTokenFor() immediately in every case
        g_link.rejNotDurable = (res == RejResult::NotDurable);
        strlcpy(g_link.syncError,
                res == RejResult::Persisted ? "token rejected - re-pair" : "token rejected - re-pair (not saved)",
                sizeof(g_link.syncError));
    }
    portEXIT_CRITICAL(&g_lmux);
    return res;
}

void logRejection(RejResult r) {
    switch (r) {
        case RejResult::Persisted:
            SB_LOGW("[journal] token rejected - re-pair; uploads stopped");
            break;
        case RejResult::TokenRemoved:
            SB_LOGW("[journal] token rejected; flag not storable, token removed: unlinked, re-pair");
            break;
        case RejResult::NotDurable:
            SB_LOGW("[journal] token rejected; neither flag nor token removal stored (retrying), uploads blocked");
            break;
        case RejResult::Stale: break;
    }
}

uint64_t nowEpochMs() { return (uint64_t)time(nullptr) * 1000ULL; }

// True while a shot is really being captured. A capture flag that has had no sample for
// kCaptureStaleMs is left over from a path that never saves (see ShotHistory::captureLive) and
// no longer holds the sync back; that is logged once per occurrence. Sync task only.
bool shotCaptureInProgress() {
    static bool staleLogged = false;
    if (!g_history.captureActive()) {
        staleLogged = false;
        return false;
    }
    if (g_history.captureLive(kCaptureStaleMs)) {
        staleLogged = false;
        return true;
    }
    if (!staleLogged) {
        staleLogged = true;
        SB_LOGW("[journal] ledger capture open without samples for >%lus: not a shot in progress, sync continues",
                (unsigned long)(kCaptureStaleMs / 1000));
    }
    return false;
}

// Printable copy of the server's "error"/"message" field for the log (never echoes a token: the
// request body holds none and the server reply to a shot upload carries none).
void serverReason(String& body, char* out, size_t outLen) {
    out[0] = '\0';
    if (!body.length()) return;
    StaticJsonDocument<64> filter;
    filter["error"] = true;
    filter["message"] = true;
    DynamicJsonDocument d(512);
    if (deserializeJson(d, mutableBuf(body), DeserializationOption::Filter(filter))) return;
    const char* m = d["error"] | (d["message"] | "");
    size_t o = 0;
    for (const char* p = m; *p && o + 1 < outLen && o < 64; ++p)
        if (*p >= 0x20 && *p < 0x7f) out[o++] = *p;
    out[o] = '\0';
}

// ob.q[idx] is finished for good: removed from the queue and marked seen. serverNow is the time of
// the server reply that finished it (0: finished locally, e.g. curve lost; lastSync is unchanged).
// clearError also clears the sync error (the server accepted the data).
void completeRec(Outbox& ob, uint16_t idx, uint64_t serverNow, bool clearError) {
    seenPush(ob, ob.q[idx].eventId);
    queueRemove(ob, idx);
    if (!serverNow) return;
    ob.holdUntilMs = 0;
    portENTER_CRITICAL(&g_lmux);
    g_link.lastSyncEpochMs = serverNow;
    if (clearError) g_link.syncError[0] = '\0';
    portEXIT_CRITICAL(&g_lmux);
}

// Backs off r: min(3600, 30 * 2^attempts) s, +-20 %. holdQueue also gates every other record
// (server or network trouble); a local failure (shot file unreadable) delays only this record.
uint64_t backoffRec(Outbox& ob, OutboxRec& r, uint64_t now, bool holdQueue) {
    r.attempts = (uint8_t)std::min<unsigned>(r.attempts + 1u, 255u);
    const uint32_t shift = std::min<uint32_t>(r.attempts, 7);  // 30 * 2^7 > 3600
    const uint32_t sec = std::min<uint32_t>(kBackoffMaxSec, kBackoffBaseSec << shift);
    const uint64_t delayMs = (uint64_t)sec * 1000ULL * (80 + esp_random() % 41) / 100;  // +-20 %
    r.nextRetryEpochMs = now + delayMs;
    if (holdQueue) ob.holdUntilMs = r.nextRetryEpochMs;
    ob.dirty = true;
    return delayMs;
}

// Network/server failure message for the status and log.
void failureText(int code, const char* err, char* msg, size_t msgLen) {
    if (code == 429) strlcpy(msg, "rate limited (HTTP 429)", msgLen);
    else if (code > 0) snprintf(msg, msgLen, "HTTP %d", code);
    else snprintf(msg, msgLen, "network: %s", err[0] ? err : "error");
}

// A 200 duplicate for a brew the user deleted: the curve would only get a 404.
bool replySaysDeleted(String& body) {
    if (!body.length()) return false;
    StaticJsonDocument<32> filter;
    filter["deleted"] = true;
    StaticJsonDocument<64> d;
    if (deserializeJson(d, mutableBuf(body), DeserializationOption::Filter(filter))) return false;
    return d["deleted"] | false;
}

// One summary upload attempt for ob.q[idx] (stage 0). Updates the queue, seen list and status; the
// caller persists.
void uploadOne(Outbox& ob, uint16_t idx, uint32_t gen) {
    OutboxRec& r = ob.q[idx];
    char id8[9];
    strlcpy(id8, r.eventId, sizeof(id8));

    char body[768];
    size_t bn = 0;
    {
        StaticJsonDocument<512> d;
        recToJson(r, d.to<JsonObject>(), false);
        bn = serializeJson(d, body, sizeof(body));
    }
    if (bn == 0 || bn >= sizeof(body) - 1) {
        // Cannot happen with the bounded fields; never retry a record that cannot be encoded.
        SB_LOGW("[journal] shot %s could not be encoded, dropped", id8);
        seenPush(ob, r.eventId);
        queueRemove(ob, idx);
        return;
    }

    char tok[kMaxTokenLen + 8];
    const TokenRead tr = readTokenFor(gen, tok, sizeof(tok));
    if (tr != TokenRead::Ok) {
        // Stale: the link changed since this cycle started. This record belongs to the old link and
        // must never be sent with the new token; the next cycle's baseline discards it.
        if (tr == TokenRead::Stale) SB_LOGI("[journal] link changed during sync cycle, upload aborted");
        memset(tok, 0, sizeof(tok));
        return;  // not counted as an attempt
    }
    if (g_ota.isBusy()) {
        // OTA started after syncCycle()'s check: defer without counting an attempt.
        memset(tok, 0, sizeof(tok));
        return;
    }
    String resp;
    int code = 0;
    char err[96] = {0};
    const bool got = httpsJson("POST", kShotsPath, body, nullptr, nullptr, true, resp, code, err, sizeof(err), tok);
    memset(tok, 0, sizeof(tok));
    (void)got;  // classified by code: a too-large reply still carries a valid status code

    const uint64_t now = nowEpochMs();
    if (code == 200 || code == 201) {
        noteSyncedSeq(gen, r.seq);
        if (code == 200 && replySaysDeleted(resp)) {
            SB_LOGI("[journal] shot %s uploaded (duplicate of a deleted brew), no curve", id8);
            completeRec(ob, idx, now, true);
        } else {
            SB_LOGI("[journal] shot %s uploaded (%s), curve pending", id8, code == 201 ? "created" : "duplicate");
            // Not seen yet: the record stays queued until its curve is resolved.
            r.stage = kStageCurve;
            r.attempts = 0;
            r.nextRetryEpochMs = 0;
            ob.holdUntilMs = 0;
            ob.dirty = true;
            portENTER_CRITICAL(&g_lmux);
            g_link.lastSyncEpochMs = now;
            g_link.syncError[0] = '\0';
            portEXIT_CRITICAL(&g_lmux);
        }
    } else if (code == 409 || code == 422) {
        char why[72];
        serverReason(resp, why, sizeof(why));
        SB_LOGW("[journal] shot %s not accepted (HTTP %d%s%s), dropped", id8, code, why[0] ? ": " : "", why);
        completeRec(ob, idx, now, false);
    } else if (code == 401) {
        logRejection(persistRejection(gen));
    } else {
        // 429, 5xx, unexpected status, or network failure: back off this record and the queue.
        const uint64_t delayMs = backoffRec(ob, r, now, true);
        char msg[96];
        failureText(code, err, msg, sizeof(msg));
        setSyncError(msg);
        SB_LOGW("[journal] shot %s upload failed (%s), attempt %u, retry in %lus", id8, msg,
                (unsigned)r.attempts, (unsigned long)(delayMs / 1000));
    }
    resp = "";
}

// ---- curve upload (stage 1) ---------------------------------------------------------------------

struct CurveRow {
    uint32_t tMs;
    double bar, target, flow, weight;
};

const char* skipWs(const char* p) {
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') ++p;
    return p;
}

double clampd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Parses one shot file row [tMs,pBar,pTarget,flowVirt,psmPct,weightG,flowWeight,phaseIdx] at p.
// Returns the position after its ']', or nullptr when the text is not a flat array of scalars.
// usable is false (row skipped) for fewer than 7 values, a non-number or non-finite value, or tMs
// outside 0..300000. Values are clamped to the server ranges (a scale drifting below 0 g, a
// pressure spike above 20 bar) so a single sample cannot make the server reject the curve.
const char* parseShotRow(const char* p, CurveRow& row, bool& usable) {
    usable = false;
    if (*p != '[') return nullptr;
    p = skipWs(p + 1);
    if (*p == ']') return p + 1;
    double v[7] = {0};
    unsigned n = 0;
    bool bad = false;
    for (;;) {
        p = skipWs(p);
        char* e = nullptr;
        const double x = strtod(p, &e);
        if (e == p) {
            // null/true/false or an empty field: skip the token. Nested values are malformed.
            bad = true;
            while (*p && *p != ',' && *p != ']') {
                if (*p == '[' || *p == '{' || *p == '"') return nullptr;
                ++p;
            }
        } else {
            if (!isfinite(x)) bad = true;
            if (n < 7) v[n] = x;
            ++n;
            p = e;
        }
        p = skipWs(p);
        if (*p == ',') {
            ++p;
            continue;
        }
        if (*p == ']') {
            ++p;
            break;
        }
        return nullptr;
    }
    if (bad || n < 7 || v[0] < 0 || v[0] > kMaxCurveTMs) return p;
    row.tMs = (uint32_t)llround(v[0]);
    row.bar = clampd(v[1], 0, 20);
    row.target = clampd(v[2], 0, 20);
    row.weight = clampd(v[5], 0, 500);
    row.flow = clampd(v[6], 0, 20);  // flowWeight (scale-derived g/s), not flowVirt
    usable = true;
    return p;
}

// Calls fn(index, row) for each usable row of the shot JSON's "s" array in file order, at most
// kMaxCurveRawRows. A row whose tMs goes backwards is skipped (the server requires nondecreasing
// tMs). Deterministic, so two passes see the same indices. False when "s" is missing or malformed.
// The "s" key cannot occur inside a string: the header escapes quotes in profile names.
template <typename Fn>
bool forEachCurveRow(const char* json, Fn fn) {
    const char* p = strstr(json, "\"s\":");
    if (!p) return false;
    p = skipWs(p + 4);
    if (*p != '[') return false;
    ++p;
    uint32_t lastT = 0;
    uint16_t idx = 0;
    for (;;) {
        p = skipWs(p);
        if (*p == ']') return true;
        CurveRow row;
        bool usable = false;
        p = parseShotRow(p, row, usable);
        if (!p) return false;
        if (usable && row.tMs >= lastT && idx < kMaxCurveRawRows) {
            lastT = row.tMs;
            fn(idx++, row);
        }
        p = skipWs(p);
        if (*p == ',') {
            ++p;
            continue;
        }
        if (*p == ']') return true;
        return false;
    }
}

// v (0..500) rounded to 2 decimals with trailing zeros dropped: "9.1", "36", "0.05".
void fmt2(char* out, size_t cap, double v) {
    const unsigned long c = (unsigned long)llround(v * 100.0);
    const unsigned long ip = c / 100, fp = c % 100;
    if (fp == 0) snprintf(out, cap, "%lu", ip);
    else if (fp % 10 == 0) snprintf(out, cap, "%lu.%lu", ip, fp / 10);
    else snprintf(out, cap, "%lu.%02lu", ip, fp);
}

enum class CurveBuild : uint8_t {
    Ok,          // body built
    Defer,       // try again next cycle, no attempt counted (low memory, capture, ledger busy)
    Lost,        // shot no longer in the ledger (ring overwrote it): resolve the record
    Unusable,    // the shot has no usable samples: resolve the record (never retried)
    ReadFailed,  // shot file could not be read or parsed: back off this record only
};

// Builds {"version":1,"hz":5,"samples":[[tMs,bar,targetBar,flowGps,weightG],...]} for eventId
// into *out (malloc'd, PSRAM preferred; the caller frees). The full shot JSON is held only inside
// this function, so it is freed before the TLS handshake.
CurveBuild buildCurveBody(const char* eventId, char** out, uint16_t& samples, char* why, size_t whyLen) {
    *out = nullptr;
    samples = 0;
    why[0] = '\0';

    // Slot by eventId from the ledger summary.
    int slot = -1;
    {
        String summary;
        PsramJsonDocument doc(kSummaryDocBytes);
        if (!parseLedgerSummary(summary, doc)) {
            strlcpy(why, "ledger read failed", whyLen);
            return CurveBuild::Defer;
        }
        for (JsonObjectConst o : doc["shots"].as<JsonArrayConst>()) {
            if (strcmp(o["eventId"] | "", eventId) == 0) {
                slot = o["slot"] | -1;
                break;
            }
        }
    }
    if (slot < 0) return CurveBuild::Lost;

    {
        const uint32_t largestAny = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
        const uint32_t largestInt = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
        if (largestAny < kCurveReadReserve || largestInt < kMinLargestBlock) {
            // Report the block that failed its check.
            snprintf(why, whyLen, "low heap %lu",
                     (unsigned long)(largestAny < kCurveReadReserve ? largestAny : largestInt));
            return CurveBuild::Defer;
        }
    }
    if (shotCaptureInProgress() || g_ota.isBusy()) return CurveBuild::Defer;

    String shot;
    if (!g_history.readShot(slot, shot) || shot.length() == 0) {
        strlcpy(why, "shot file read failed", whyLen);
        return CurveBuild::ReadFailed;
    }

    // The slot may have been reused between the summary and the read.
    {
        StaticJsonDocument<32> filter;
        filter["eventId"] = true;
        StaticJsonDocument<128> hdr;
        // Copying parse (const char*): the String is scanned again below and must stay intact.
        const DeserializationError e =
            deserializeJson(hdr, shot.c_str(), DeserializationOption::Filter(filter));
        if (e) {
            snprintf(why, whyLen, "shot file unparseable (%s)", e.c_str());
            return CurveBuild::ReadFailed;
        }
        if (strcmp(hdr["eventId"] | "", eventId) != 0) return CurveBuild::Lost;
    }

    // Pass 1: usable row count and the peak-pressure row (first occurrence).
    uint16_t valid = 0;
    uint16_t peakIdx = 0;
    double peakBar = -1;
    const bool parsed = forEachCurveRow(shot.c_str(), [&](uint16_t i, const CurveRow& r) {
        if (r.bar > peakBar) {
            peakBar = r.bar;
            peakIdx = i;
        }
        valid = i + 1;
    });
    if (!parsed) {
        strlcpy(why, "shot samples malformed", whyLen);
        return CurveBuild::ReadFailed;
    }
    if (valid == 0) {
        strlcpy(why, "no usable samples", whyLen);
        return CurveBuild::Unusable;
    }

    // 5 Hz: every 2nd row (row 0 is the first), plus the peak-pressure row and the last row.
    const uint16_t last = valid - 1;
    auto keep = [&](uint16_t i) { return (i % 2) == 0 || i == peakIdx || i == last; };
    uint16_t count = (uint16_t)((valid + 1) / 2);
    if (peakIdx % 2) ++count;
    if ((last % 2) && last != peakIdx) ++count;
    if (count > kMaxCurveSamples) count = kMaxCurveSamples;  // unreachable with kMaxCurveRawRows

    const size_t cap = (size_t)count * kMaxCurveSampleChars + 64;
    char* buf = static_cast<char*>(heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!buf) {
        // No PSRAM: internal RAM only if the handshake block still fits next to the body.
        const uint32_t largest = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
        if (largest < cap + kMinLargestBlock) {
            snprintf(why, whyLen, "low heap %lu", (unsigned long)largest);
            return CurveBuild::Defer;
        }
        buf = static_cast<char*>(malloc(cap));
        if (!buf) {
            snprintf(why, whyLen, "low heap %lu",
                     (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
            return CurveBuild::Defer;
        }
    }

    // Pass 2: encode. tMs is an integer; the rest 2 decimals.
    size_t len = (size_t)snprintf(buf, cap, "{\"version\":1,\"hz\":%u,\"samples\":[", (unsigned)kCurveHz);
    uint16_t emitted = 0;
    bool overflow = false;
    forEachCurveRow(shot.c_str(), [&](uint16_t i, const CurveRow& r) {
        if (overflow || !keep(i) || emitted >= kMaxCurveSamples) return;
        char bar[12], tgt[12], flow[12], wt[12];
        fmt2(bar, sizeof(bar), r.bar);
        fmt2(tgt, sizeof(tgt), r.target);
        fmt2(flow, sizeof(flow), r.flow);
        fmt2(wt, sizeof(wt), r.weight);
        const int n = snprintf(buf + len, cap - len, "%s[%lu,%s,%s,%s,%s]", emitted ? "," : "",
                               (unsigned long)r.tMs, bar, tgt, flow, wt);
        if (n < 0 || (size_t)n >= cap - len) {
            overflow = true;
            return;
        }
        len += (size_t)n;
        ++emitted;
    });
    if (overflow || cap - len < 3) {
        free(buf);
        strlcpy(why, "curve encode overflow", whyLen);
        return CurveBuild::Unusable;
    }
    memcpy(buf + len, "]}", 3);
    *out = buf;
    samples = emitted;
    return CurveBuild::Ok;
}

// One curve upload attempt for ob.q[idx] (stage 1). Updates the queue, seen list and status; the
// caller persists.
void uploadCurve(Outbox& ob, uint16_t idx, uint32_t gen) {
    OutboxRec& r = ob.q[idx];
    char id8[9];
    strlcpy(id8, r.eventId, sizeof(id8));

    char* body = nullptr;
    uint16_t samples = 0;
    char why[64];
    switch (buildCurveBody(r.eventId, &body, samples, why, sizeof(why))) {
        case CurveBuild::Ok:
            break;
        case CurveBuild::Defer:
            if (why[0]) {
                char msg[96];
                snprintf(msg, sizeof(msg), "curve deferred: %s", why);
                setSyncError(msg);
            }
            return;  // not counted as an attempt
        case CurveBuild::Lost:
            SB_LOGW("[journal] curve %s lost (shot no longer in the ledger), record resolved", id8);
            completeRec(ob, idx, 0, false);
            return;
        case CurveBuild::Unusable:
            SB_LOGW("[journal] curve %s not uploadable (%s), record resolved", id8, why);
            completeRec(ob, idx, 0, false);
            return;
        case CurveBuild::ReadFailed: {
            const uint64_t delayMs = backoffRec(ob, r, nowEpochMs(), false);
            SB_LOGW("[journal] curve %s: %s, attempt %u, retry in %lus", id8, why, (unsigned)r.attempts,
                    (unsigned long)(delayMs / 1000));
            return;
        }
    }

    // The shot JSON is freed now; the handshake needs its contiguous internal block. A shot may
    // also have started while the body was built.
    if ((uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) < kMinLargestBlock ||
        shotCaptureInProgress() || g_ota.isBusy()) {
        free(body);
        return;  // not counted as an attempt
    }
    const size_t bodyLen = strlen(body);

    char path[96];
    snprintf(path, sizeof(path), "%s/%s/curve", kShotsPath, r.eventId);  // eventId: validated hex

    char tok[kMaxTokenLen + 8];
    const TokenRead tr = readTokenFor(gen, tok, sizeof(tok));
    if (tr != TokenRead::Ok) {
        if (tr == TokenRead::Stale) SB_LOGI("[journal] link changed during sync cycle, upload aborted");
        memset(tok, 0, sizeof(tok));
        free(body);
        return;  // not counted as an attempt
    }
    String resp;
    int code = 0;
    char err[96] = {0};
    httpsJson("POST", path, body, nullptr, nullptr, true, resp, code, err, sizeof(err), tok);
    memset(tok, 0, sizeof(tok));
    free(body);

    const uint64_t now = nowEpochMs();
    if (code == 200 || code == 201) {
        SB_LOGI("[journal] curve %s uploaded (%s, %u samples, %u B)", id8, code == 201 ? "created" : "duplicate",
                (unsigned)samples, (unsigned)bodyLen);
        completeRec(ob, idx, now, true);
    } else if (code == 409) {
        SB_LOGW("[journal] curve %s: server already holds a different curve, record resolved", id8);
        completeRec(ob, idx, now, true);
    } else if (code == 404) {
        SB_LOGI("[journal] curve %s: shot event gone on the server (brew deleted), record resolved", id8);
        completeRec(ob, idx, now, true);
    } else if (code == 401) {
        logRejection(persistRejection(gen));
    } else if (code == 400 || code == 413 || code == 422) {
        // Deterministic rejection of this exact body: retrying would fail the same way.
        char reason[72];
        serverReason(resp, reason, sizeof(reason));
        SB_LOGW("[journal] curve %s rejected (HTTP %d%s%s, %u samples, %u B), record resolved", id8, code,
                reason[0] ? ": " : "", reason, (unsigned)samples, (unsigned)bodyLen);
        completeRec(ob, idx, now, false);
    } else {
        // 429, 5xx, unexpected status, or network failure: same backoff as the summary.
        const uint64_t delayMs = backoffRec(ob, r, now, true);
        char msg[96];
        failureText(code, err, msg, sizeof(msg));
        setSyncError(msg);
        SB_LOGW("[journal] curve %s upload failed (%s), attempt %u, retry in %lus", id8, msg,
                (unsigned)r.attempts, (unsigned long)(delayMs / 1000));
    }
    resp = "";
}

void syncCycle(Outbox& ob) {
    ensureLoaded();
    bool linked, rejected, pending, rejRetry;
    uint32_t gen, lid, resyncReq, resyncReqGen, resyncDone;
    portENTER_CRITICAL(&g_lmux);
    ++g_link.syncCycles;
    linked = g_link.linked;
    rejected = g_link.tokenRejected;
    rejRetry = g_link.rejNotDurable;
    pending = g_link.pendingBaseline;
    gen = g_link.gen;
    lid = g_link.lid;
    resyncReq = g_link.resyncReq;
    resyncReqGen = g_link.resyncReqGen;
    resyncDone = g_link.resyncDone;
    portEXIT_CRITICAL(&g_lmux);

    if (!linked) return;
    if (rejRetry) {
        // A 401 is known only in RAM: keep trying to put "rej" or the token removal on flash.
        const RejResult rr = persistRejection(gen);
        if (rr != RejResult::NotDurable) logRejection(rr);
        if (rr == RejResult::TokenRemoved || rr == RejResult::Stale) return;
    }
    if (g_ota.isBusy() || shotCaptureInProgress()) return;

    if (!ob.loaded) {
        const LoadResult lr = loadOutbox(ob);
        if (lr == LoadResult::Retry) {
            setSyncError("outbox load failed");
            return;
        }
        ob.loaded = true;
        ob.needBaseline = (lr != LoadResult::Ok);
        ob.baselineReason = (lr == LoadResult::Absent) ? "no outbox file while linked" : "outbox file corrupt";
        if (lr == LoadResult::Absent) SB_LOGI("[journal] no outbox file while linked: taking baseline");
        // ob.lid is whatever the file says (0 if absent/corrupt/old build). It is never set to the
        // current link here; the link id check below decides whether the queue may be kept.
        publishCounts(ob);
    }

    // ---- link id --------------------------------------------------------------------------------
    // Link from a build without link ids: create "lid" first. Nothing is uploaded without one.
    if (lid == 0) {
        lid = ensureLinkId(gen);
        if (lid == 0) {
            setSyncError("link id store failed");
            return;
        }
    }
    if (ob.lid != lid) {
        if (ob.lid == 0 && ob.qLen == 0) {
            // Empty outbox from a build without link ids (or a fresh one): nothing to misroute.
            ob.lid = lid;
            ob.dirty = true;
        } else {
            // Another link's outbox, or an old file with a queue whose link cannot be proven.
            resetForLink(ob, lid);
        }
        publishCounts(ob);
    }

    // ---- baseline decision ----------------------------------------------------------------------
    // pending (NVS "bl"): a link was established; apply its pairing snapshot once (idempotent via
    // the nonce stored in the outbox; a reset outbox has nonce 0, so the snapshot is applied).
    // Otherwise a full-ledger baseline when the file was absent or corrupt while linked (upgrade
    // from a build without sync) or the outbox was reset for a link id mismatch.
    BaselineMarker mk;
    bool legacyMark = false;
    bool snapshotBaseline = false;
    bool fullBaseline = false;
    if (pending) {
        const MarkerRead mr = readMarker(gen, mk);
        if (mr == MarkerRead::Stale) return;  // link changed since the cycle started
        if (mr == MarkerRead::NvsError) {
            setSyncError("baseline mark read failed");
            return;
        }
        legacyMark = (mr == MarkerRead::Legacy);
        if (legacyMark) fullBaseline = !(ob.legacyBaselineDone && ob.legacyBaselineGen == gen);
        else snapshotBaseline = (ob.baselineNonce != mk.nonce);
    } else {
        fullBaseline = ob.needBaseline;
    }
    const bool baseline = snapshotBaseline || fullBaseline;
    // A resync request for an earlier link generation is dropped (the link it was made for is gone).
    const bool resyncWanted = resyncReq != resyncDone;
    if (resyncWanted && resyncReqGen != gen) {
        SB_LOGI("[journal] resync request dropped: link changed since it was made");
        portENTER_CRITICAL(&g_lmux);
        if (g_link.resyncReq == resyncReq) {
            g_link.resyncDone = resyncReq;
            g_link.resyncCleared = 0;
        }
        portEXIT_CRITICAL(&g_lmux);
    }

    // ---- local scan (also while Wi-Fi is down) ---------------------------------------------------
    {
        String summary;
        PsramJsonDocument doc(kSummaryDocBytes);
        if (!parseLedgerSummary(summary, doc)) return;  // never take a baseline from a partial view
        const time_t scanNow = time(nullptr);
        portENTER_CRITICAL(&g_lmux);
        g_link.lastScanEpochMs = (scanNow > kMinValidEpoch) ? (uint64_t)scanNow * 1000ULL : 0;
        portEXIT_CRITICAL(&g_lmux);
        JsonArrayConst shots = doc["shots"];
        if (snapshotBaseline) applySnapshotBaseline(ob, mk);
        else if (fullBaseline)
            takeBaseline(ob, shots, legacyMark ? "pairing mark from an earlier build" : ob.baselineReason, lid);
        // After the baseline, so a baseline due in this cycle cannot undo the user's resync.
        const bool doResync = resyncWanted && resyncReqGen == gen;
        const uint16_t cleared = doResync ? resyncLedger(ob, shots, lid) : 0;
        // Post-pairing shots are not in the snapshot and are queued here.
        const uint16_t queued = enqueueNew(ob, shots);
        if (doResync) {
            SB_LOGI("[journal] resync done: %u cleared from seen, %u queued", (unsigned)cleared, (unsigned)queued);
            portENTER_CRITICAL(&g_lmux);
            g_link.resyncDone = resyncReq;
            g_link.resyncCleared = cleared;
            g_link.resyncQueued = queued;
            portEXIT_CRITICAL(&g_lmux);
        }
    }

    if (ob.dirty) {
        if (persistOutbox(ob)) {
            ob.dirty = false;
            if (baseline) {
                ob.needBaseline = false;
                if (fullBaseline && legacyMark) {
                    ob.legacyBaselineDone = true;
                    ob.legacyBaselineGen = gen;
                }
            }
        } else {
            SB_LOGW("[journal] outbox write failed");
            setSyncError("outbox write failed");
        }
    }
    // Clear the mark once the baseline it describes is on flash (this cycle or an earlier boot).
    // If clearing fails the mark stays pending and is retried every cycle; the baseline itself is
    // not repeated, so post-pairing records are never discarded or marked seen by it.
    if (pending && !ob.dirty) {
        const bool applied = legacyMark ? (ob.legacyBaselineDone && ob.legacyBaselineGen == gen)
                                        : (ob.baselineNonce == mk.nonce);
        if (applied) {
            ob.needBaseline = false;
            if (!clearBaselineMark(gen)) SB_LOGW("[journal] could not clear baseline mark (retried next cycle)");
        }
    }
    publishCounts(ob);
    if (ob.needBaseline || ob.dirty || ob.lid != lid) return;  // never upload state not on flash

    // ---- upload ---------------------------------------------------------------------------------
    if (rejected || ob.qLen == 0 || WiFi.status() != WL_CONNECTED) return;
    if (time(nullptr) <= kMinValidEpoch) {
        setSyncError("clock not synced");
        return;
    }
    const uint64_t now = nowEpochMs();
    if (now < ob.holdUntilMs) return;
    // Due summaries first (oldest first); a curve only when no summary is due.
    uint16_t idx = ob.qLen;
    for (uint16_t i = 0; i < ob.qLen && idx >= ob.qLen; ++i)
        if (ob.q[i].stage == kStageSummary && ob.q[i].nextRetryEpochMs <= now) idx = i;
    for (uint16_t i = 0; i < ob.qLen && idx >= ob.qLen; ++i)
        if (ob.q[i].stage == kStageCurve && ob.q[i].nextRetryEpochMs <= now) idx = i;
    if (idx >= ob.qLen) return;
    // Pre-flight checks that are not the server's fault, so they do not count as attempts.
    if ((uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) < kMinLargestBlock) return;
    if (shotCaptureInProgress() || g_ota.isBusy()) return;  // a shot may have started meanwhile

    if (ob.q[idx].stage == kStageCurve) uploadCurve(ob, idx, gen);
    else uploadOne(ob, idx, gen);
    if (ob.dirty) {
        if (persistOutbox(ob)) ob.dirty = false;
        else setSyncError("outbox write failed");
    }
    publishCounts(ob);
}

void syncTask(void*) {
    static Outbox ob;  // static: keeps the bookkeeping off the task stack
    for (;;) {
        // Woken early by finishApproved() so the baseline follows the link immediately, and by
        // journalRequestResync() so a resync is applied right away.
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(kSyncIntervalMs));
        syncCycle(ob);
    }
}

}  // namespace

// ---- probe API ----------------------------------------------------------------------------------

bool startJournalTlsProbe() {
    // Claim the slot atomically so two callers cannot both start a task.
    portENTER_CRITICAL(&g_mux);
    if (g_result.running) {
        portEXIT_CRITICAL(&g_mux);
        return false;
    }
    g_result = JournalTlsProbeResult();
    g_result.running = true;
    portEXIT_CRITICAL(&g_mux);

    // Core 0, priority 1: below telemetry (3) and BLE (2); isolated from control (Core 1) and the
    // async web server so a slow handshake cannot stall them.
    if (xTaskCreatePinnedToCore(probeTask, "journal_tls", kProbeTaskStack, nullptr, 1, nullptr, 0) != pdPASS) {
        portENTER_CRITICAL(&g_mux);
        g_result.running = false;
        g_result.done = true;
        setError(g_result, "task create failed");
        portEXIT_CRITICAL(&g_mux);
        return false;
    }
    return true;
}

JournalTlsProbeResult journalTlsProbeResult() {
    JournalTlsProbeResult copy;
    portENTER_CRITICAL(&g_mux);
    copy = g_result;
    portEXIT_CRITICAL(&g_mux);
    return copy;
}

// ---- pairing API --------------------------------------------------------------------------------

String journalDeviceUuid() {
    ensureLoaded();
    char uuid[37];
    portENTER_CRITICAL(&g_lmux);
    strlcpy(uuid, g_link.uuid, sizeof(uuid));
    portEXIT_CRITICAL(&g_lmux);
    return String(uuid);
}

JournalStatus journalStatus() {
    ensureLoaded();
    JournalStatus s;
    portENTER_CRITICAL(&g_lmux);
    s.state = g_link.state;
    s.linked = g_link.linked;
    if (g_link.state == JournalLinkState::Pairing)
        strlcpy(s.pairingCode, g_link.pairingCode, sizeof(s.pairingCode));
    strlcpy(s.error, g_link.error, sizeof(s.error));
    if (strlen(g_link.uuid) == 36) strlcpy(s.uuidSuffix, g_link.uuid + 32, sizeof(s.uuidSuffix));
    s.queueDepth = g_link.queueDepth;
    s.curvePending = g_link.curvePending;
    s.droppedCount = g_link.dropped;
    s.lastSyncEpochMs = g_link.lastSyncEpochMs;
    s.tokenRejected = g_link.linked && g_link.tokenRejected;
    strlcpy(s.syncError, g_link.syncError, sizeof(s.syncError));
    s.seenCount = g_link.seenCount;
    s.lastScanEpochMs = g_link.lastScanEpochMs;
    s.syncCycles = g_link.syncCycles;
    s.resyncPending = g_link.linked && g_link.resyncReq != g_link.resyncDone && g_link.resyncReqGen == g_link.gen;
    s.resyncId = g_link.resyncDone;
    s.resyncCleared = g_link.resyncCleared;
    s.resyncQueued = g_link.resyncQueued;
    portEXIT_CRITICAL(&g_lmux);
    return s;
}

const char* journalStateName(JournalLinkState s) {
    switch (s) {
        case JournalLinkState::Pairing: return "pairing";
        case JournalLinkState::Linked:  return "linked";
        case JournalLinkState::Error:   return "error";
        case JournalLinkState::Unlinked:
        default:                        return "unlinked";
    }
}

bool journalNormalizeCode(const char* in, char* out, size_t outLen) {
    if (!in || !out || outLen < 9) return false;
    size_t n = 0;
    for (const char* p = in; *p; ++p) {
        const char c = *p;
        if (c == ' ' || c == '-') continue;
        if (!isalnum((unsigned char)c)) return false;
        if (n >= 8) return false;
        out[n++] = (char)toupper((unsigned char)c);
    }
    out[n] = '\0';
    return n == 8;
}

bool journalStartPairing() {
    return startPairTask(PairMode::Create, nullptr);
}

bool journalClaimCode(const char* code) {
    char normalized[9];
    if (!journalNormalizeCode(code, normalized, sizeof(normalized))) return false;
    return startPairTask(PairMode::Claim, normalized);
}

bool journalUnlink() {
    ensureLoaded();
    bool removed = false;
    {
        NvsGuard g;
        Preferences p;
        if (p.begin(kNvsNs, false)) {
            if (p.isKey(kKeyToken)) p.remove(kKeyToken);
            // Success only when the token is verifiably gone, whatever remove() reported.
            removed = !p.isKey(kKeyToken);
            // Best effort: a leftover "rej" is ignored while unlinked and removed (verified) by
            // the next pairing before its token is stored.
            if (removed && !removeKeyVerified(p, kKeyRejected))
                SB_LOGW("[journal] token-rejected flag not removed (cleared at next pairing)");
            p.end();
        }
        portENTER_CRITICAL(&g_lmux);
        if (g_link.taskAlive) g_link.cancel = true;  // task must not store a token any more
        g_link.pairingCode[0] = '\0';
        g_link.claimCode[0] = '\0';
        if (removed) {
            g_link.linked = false;
            g_link.state = JournalLinkState::Unlinked;
            g_link.error[0] = '\0';
            g_link.tokenRejected = false;
            g_link.rejNotDurable = false;
            g_link.lid = 0;  // NVS "lid" stays; the next pairing replaces it with a different id
            g_link.pendingBaseline = false;
            g_link.syncError[0] = '\0';
            ++g_link.gen;
        } else {
            // Token may still be in NVS: keep reporting what is stored.
            g_link.state = g_link.linked ? JournalLinkState::Linked : JournalLinkState::Unlinked;
            strlcpy(g_link.error, "unlink failed (nvs)", sizeof(g_link.error));
        }
        portEXIT_CRITICAL(&g_lmux);
    }
    if (removed) SB_LOGI("[journal] unlinked");
    else SB_LOGW("[journal] unlink failed (nvs)");
    return removed;
}

// ---- shot sync API ------------------------------------------------------------------------------

bool journalSyncBegin() {
    static portMUX_TYPE startMux = portMUX_INITIALIZER_UNLOCKED;
    static bool started = false;
    portENTER_CRITICAL(&startMux);
    const bool already = started;
    started = true;
    portEXIT_CRITICAL(&startMux);
    if (already) return true;

    // Core 0, priority 1: below telemetry (3) and BLE (2); isolated from control (Core 1) and the
    // async web server.
    TaskHandle_t h = nullptr;
    if (xTaskCreatePinnedToCore(syncTask, "journal_sync", kSyncTaskStack, nullptr, 1, &h, 0) != pdPASS) {
        portENTER_CRITICAL(&startMux);
        started = false;
        portEXIT_CRITICAL(&startMux);
        SB_LOGW("[journal] sync task create failed");
        return false;
    }
    g_syncTask = h;
    return true;
}

JournalResyncStart journalRequestResync(uint32_t* idOut) {
    ensureLoaded();
    if (!g_syncTask) return JournalResyncStart::NoTask;
    uint32_t id = 0;
    JournalResyncStart res = JournalResyncStart::Ok;
    portENTER_CRITICAL(&g_lmux);
    if (!g_link.linked) {
        res = JournalResyncStart::NotLinked;
    } else if (g_link.tokenRejected) {
        res = JournalResyncStart::TokenRejected;
    } else {
        // A request already waiting for the current link is reused (one scan serves both).
        if (g_link.resyncReq == g_link.resyncDone || g_link.resyncReqGen != g_link.gen) {
            uint32_t next = g_link.resyncReq + 1;
            if (next == 0) next = 1;  // 0 is "none"
            g_link.resyncReq = next;
            g_link.resyncReqGen = g_link.gen;
        }
        id = g_link.resyncReq;
    }
    portEXIT_CRITICAL(&g_lmux);
    if (res != JournalResyncStart::Ok) return res;
    if (idOut) *idOut = id;
    SB_LOGI("[journal] resync requested (#%lu)", (unsigned long)id);
    xTaskNotifyGive(g_syncTask);  // scan now instead of in up to 20 s
    return res;
}
