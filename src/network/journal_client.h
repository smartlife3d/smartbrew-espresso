// =================================================================================================
//  journal_client.h - link between the controller and the SmartBrew journal service.
//
//  Two parts:
//   * TLS reachability probe (bench-only trigger /api/v1/bench/journal-tls): proves a
//     certificate-verified TLS handshake to the journal host works on this device.
//   * Pairing: links the controller to a journal account and stores the device token in NVS
//     (namespace "journ"). Two flows, both started only by an explicit user action:
//       - device-first: journalStartPairing() asks the server for a code, the controller shows it,
//         the user enters it in the journal and approves.
//       - journal-first: the journal shows a code, the user enters it on the controller,
//         journalClaimCode() claims it, the user approves in the journal.
//     Either way the controller then polls until the server approves and hands out the token.
//
//   * Shot sync: a persistent outbox (/journal_outbox.json on LittleFS) and a Core 0 sync task
//     (journalSyncBegin(), started once from setup()) that uploads finished controller shots to
//     POST /api/device/v1/shots with the device token. See "Shot sync" below.
//
//  Pairing and the probe only run on an explicit user action. All network and outbox file I/O runs
//  in dedicated low-priority Core 0 tasks, never in an HTTP handler or the control task.
//
//  Shot sync
//   * Every 20 s (or right after pairing completes) the sync task scans the ledger summary and
//     queues shots with origin "controller", isSimulation false and a valid eventId that are not
//     already queued or in the "seen" list (last 200 resolved eventIds). Scanning is local and also
//     runs while Wi-Fi is down, so shots are queued before the 15-slot ledger ring overwrites them.
//   * Nothing runs while a shot is being captured, while OTA is busy, or while unlinked. "Being
//     captured" means the ledger capture is open and was started or fed a sample within the last
//     10 s (ShotHistory::captureLive): a capture flag left open by a path that never saves (tare
//     or reset while idle, an autofill under 5 s, an unacknowledged start) used to block every
//     scan, so later shots were never queued and no error was shown.
//   * One request per cycle. Each record has a stage (persisted as "stage"; files from earlier
//     builds load as 0): 0 = summary pending, 1 = curve pending. The oldest due stage-0 record is
//     sent first; only when none is due, the oldest due stage-1 record.
//   * Summary (stage 0), POST /api/device/v1/shots: 200/201 moves the record to stage 1 (attempts
//     reset), except a 200 for a deleted brew, which resolves it. 409/422 (conflict, not syncable)
//     resolve the record (removed, added to seen).
//   * Curve (stage 1), POST /api/device/v1/shots/<eventId>/curve: the shot file is found through
//     the ledger summary (slot by eventId) and its eventId re-checked; if the ring overwrote it the
//     record resolves ("curve lost"). Rows [tMs,pBar,pTarget,flowVirt,psmPct,weightG,flowWeight,
//     phaseIdx] at 10 Hz become [tMs,pBar,pTarget,flowWeight,weightG] at 5 Hz (every 2nd row, plus
//     the first, last and peak-pressure rows), clamped to the server ranges, 2 decimals, at most
//     2000 samples. 200/201/409 (stored, duplicate, other curve stored) and 404 (shot event gone)
//     resolve; 400/413/422 resolve with a log line (a deterministic rejection is never retried).
//     Low memory defers the curve without counting an attempt. A shot file that cannot be read
//     backs off that record only.
//   * Both stages: 401 keeps the queue and stops uploading until the device is unlinked and
//     paired again. The rejection is persisted in NVS ("rej", read back), so a reboot does not
//     resume uploads;
//     unlink and a new pairing clear it. Fail-closed: if "rej" cannot be stored, the token is
//     removed from NVS (verified) and the device goes Unlinked with error "token rejected,
//     re-pair". If neither reaches flash, uploads stay blocked and the sync task retries both
//     every cycle.
//     429, 5xx, other codes and network errors back off (both stages, one shared queue gate):
//     min(3600, 30 * 2^attempts) s, +-20 %. Nothing touches the shot files while a shot is
//     being captured.
//   * Queue cap 100 (both stages): the oldest record is dropped (counted, logged, marked seen).
//   * Backfill policy: new shots only. When pairing completes, the eventIds in the ledger at that
//     moment are snapshotted into a baseline marker in NVS ("bl" flag + "bls" blob), written and
//     verified BEFORE the token; if that fails the pairing fails (Error state, no token). The sync
//     task then marks exactly those ids seen and discards records queued under an earlier link;
//     shots recorded after pairing are queued even if the baseline runs late. The outbox file
//     stores the applied snapshot nonce, so the baseline is idempotent if clearing the mark fails.
//     A full-ledger baseline still runs when the device is linked with no pending mark but the
//     outbox file is absent (upgrade from a build without sync) or corrupt (renamed to .bad).
//     A full-ledger baseline never marks shots recorded after the cutoff: the highest ledger seq
//     at pairing ("pseq" in NVS, written before the token), else the seq of the newest shot the
//     server accepted ("sseq", updated on every 200/201). Both are bound to the link id and
//     ignored for another link. With neither known (link made by an earlier build, nothing
//     synced since), every ledger shot is marked, as before. Every baseline logs its reason and
//     each shot it marks.
//   * Resync (POST /api/v1/journal/resync, user action): the sync task removes from "seen" the
//     syncable controller shots in the ledger that are not queued and were recorded after the
//     pairing cutoff ("pseq"; all of them if unknown), so the next scan queues them again. The
//     server's eventId idempotency turns already stored shots into 200 duplicates.
//   * Cross-account guard: every link has a random link id ("lid" in NVS), written and verified
//     with the baseline marker BEFORE the token; a failure fails the pairing. The outbox file
//     stores the lid its queue belongs to. Every cycle compares the file's lid with NVS: on a
//     mismatch the queue, seen list, dropped counter and applied nonce are discarded and a baseline
//     (the pairing snapshot if pending, else the full ledger) runs before any upload. A file
//     without a lid (earlier build) counts as a mismatch unless its queue is empty. A link made by
//     a build without lids gets one from the sync task before anything is uploaded. In addition,
//     the token is read under the NVS lock only if the link generation has not changed since the
//     cycle started; otherwise the upload is aborted.
//   * Outbox writes: tmp file, then rename onto main; if that rename is refused, main -> .bak,
//     tmp -> main, remove .bak. A committed copy is never deleted; load uses main, else .bak, else
//     .tmp.
//
//  Secrets: the device token and the pairing poll token are never logged, never returned by any
//  status/config API, and the poll token lives in RAM only for the duration of one pairing.
//
//  The host is deliberately hardcoded in journal_client.cpp and NOT configurable: if a LAN
//  attacker (or a stray config write) could change it, token traffic could be redirected to a
//  hostile server.
// =================================================================================================
#pragma once

#include <Arduino.h>

// ---- TLS probe ----------------------------------------------------------------------------------

struct JournalTlsProbeResult {
    bool running = false;
    bool done = false;
    bool ok = false;
    int httpCode = 0;
    uint32_t elapsedMs = 0;
    uint32_t freeHeapBefore = 0;
    uint32_t freeHeapAfter = 0;
    uint32_t largestBlockBefore = 0;
    uint32_t stackHighWaterBytes = 0;
    char error[96] = {0};
};

// Start the probe task. Returns false if a probe is already running or the task cannot be created.
bool startJournalTlsProbe();

// Snapshot copy of the latest result (taken under a short critical section).
JournalTlsProbeResult journalTlsProbeResult();

// ---- Pairing / link state -----------------------------------------------------------------------

enum class JournalLinkState : uint8_t { Unlinked, Pairing, Linked, Error };

struct JournalStatus {
    JournalLinkState state = JournalLinkState::Unlinked;
    bool linked = false;
    char pairingCode[9] = {0};   // device-first code while state == Pairing, else empty
    char error[96] = {0};        // last pairing error, kept until the next pairing attempt
    char uuidSuffix[5] = {0};    // last 4 characters of the device UUID (for the user to match)

    // Shot sync. queueDepth is 0 until the sync task has loaded the outbox.
    uint16_t queueDepth = 0;     // records waiting for upload (summary and curve stage)
    uint16_t curvePending = 0;   // of those, records whose summary is accepted and curve is pending
    uint32_t droppedCount = 0;   // records dropped because the queue was full (persisted)
    uint64_t lastSyncEpochMs = 0;  // last time the server resolved a record (RAM only)
    bool tokenRejected = false;  // server answered 401 (persisted, or retried until stored);
                                 // uploads stopped until re-pair. If only the token removal
                                 // could be stored: linked false, error "token rejected, re-pair"
    char syncError[96] = {0};    // last sync error, cleared by the next resolved upload

    // Diagnostics (RAM only, reset at boot).
    uint16_t seenCount = 0;        // resolved eventIds in the outbox "seen" list (0 until loaded)
    uint64_t lastScanEpochMs = 0;  // last ledger scan by the sync task (0: none yet or clock not set)
    uint32_t syncCycles = 0;       // sync task cycles since boot (counted even when a cycle skips)
    // Resync: resyncPending while a request for the current link waits for the sync task;
    // resyncId is the id of the last request the task finished, resyncCleared the number of
    // shots it removed from "seen", resyncQueued the number of shots queued in that scan.
    bool resyncPending = false;
    uint32_t resyncId = 0;
    uint16_t resyncCleared = 0;
    uint16_t resyncQueued = 0;
};

// Persistent device UUID (v4, lowercase, 36 chars). Generated and stored on first use.
// Returns an empty string only if NVS is unavailable.
String journalDeviceUuid();

// Thread-safe snapshot. Linked iff a non-empty token is stored in NVS (read once, then cached).
JournalStatus journalStatus();

// "unlinked" / "pairing" / "linked" / "error".
const char* journalStateName(JournalLinkState s);

// Normalise a user-typed pairing code: drops spaces and dashes, upper-cases, and requires exactly
// 8 characters [A-Z0-9]. out must hold at least 9 bytes. Returns false if the format is invalid.
bool journalNormalizeCode(const char* in, char* out, size_t outLen);

// Device-first pairing. False if already linked, already pairing, or the task cannot start.
bool journalStartPairing();

// Journal-first pairing. False if the code format is invalid, already linked/pairing, or the task
// cannot start.
bool journalClaimCode(const char* code);

// Forget the device token (local only; revoking the device server-side is done in the journal UI).
// Also cancels a pairing in progress, even when the NVS removal fails. Returns true only if the
// token is verifiably absent from NVS afterwards.
bool journalUnlink();

// ---- Shot sync ----------------------------------------------------------------------------------

// Starts the shot sync task (Core 0, priority 1). Call once from setup() after the ledger and
// Wi-Fi are initialised; later calls return true without starting a second task. The task waits
// 20 s before its first cycle and does nothing while unlinked.
bool journalSyncBegin();

enum class JournalResyncStart : uint8_t { Ok, NotLinked, TokenRejected, NoTask };

// Asks the sync task to remove from the "seen" list every syncable controller shot (origin
// "controller", isSimulation false, valid eventId) that is currently in the ledger, is not queued,
// and was recorded after this link's pairing (when the pairing high-water seq is known; for a link
// made by an earlier build, every such shot). The next scan queues them again; the server answers
// a repeated eventId with 200 (duplicate) or 409, so no brew is created twice. Wakes the sync task.
// Never blocks: the result appears in journalStatus() (resyncId == *idOut, resyncCleared).
// *idOut (may be nullptr) receives the request id on Ok.
JournalResyncStart journalRequestResync(uint32_t* idOut);
