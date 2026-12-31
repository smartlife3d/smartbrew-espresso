// =================================================================================================
//  test_shot_meta.cpp - Host-side regression test for the shot identity / classification helpers
//
//  Covers src/control/shot_meta.h: origin names, the rule that only controller shots sync on
//  their own, the event id formatter, the time quality names and the time quality derivation.
//
//  Usage:  compiled and run by test/host/run.sh
// =================================================================================================
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include "shot_meta.h"

static int g_checks = 0;
static int g_failures = 0;

static void check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("  [FAIL] %s\n", what);
    } else {
        std::printf("  [PASS] %s\n", what);
    }
}

int main() {
    std::printf("Shot origin names\n");

    const ShotOrigin all[] = { ShotOrigin::Unknown, ShotOrigin::Controller, ShotOrigin::Passive,
                               ShotOrigin::Flush, ShotOrigin::Simulation, ShotOrigin::External };
    bool roundTrip = true;
    for (ShotOrigin o : all) {
        const char* n = shotOriginName(o);
        if (!n || shotOriginFromName(n) != o) roundTrip = false;
    }
    check(roundTrip, "every origin name parses back to the same origin");
    check(std::strcmp(shotOriginName(ShotOrigin::Unknown), "unknown") == 0, "Unknown -> \"unknown\"");
    check(std::strcmp(shotOriginName(ShotOrigin::Controller), "controller") == 0, "Controller -> \"controller\"");
    check(std::strcmp(shotOriginName(ShotOrigin::Passive), "passive") == 0, "Passive -> \"passive\"");
    check(std::strcmp(shotOriginName(ShotOrigin::Flush), "flush") == 0, "Flush -> \"flush\"");
    check(std::strcmp(shotOriginName(ShotOrigin::Simulation), "sim") == 0, "Simulation -> \"sim\"");
    check(std::strcmp(shotOriginName(ShotOrigin::External), "external") == 0, "External -> \"external\"");
    check(shotOriginName((ShotOrigin)200) != nullptr &&
          std::strcmp(shotOriginName((ShotOrigin)200), "unknown") == 0,
          "an out-of-range origin names as \"unknown\", never nullptr");
    check(shotOriginFromName(nullptr) == ShotOrigin::Unknown, "nullptr parses to Unknown");
    check(shotOriginFromName("") == ShotOrigin::Unknown, "empty string parses to Unknown");
    check(shotOriginFromName("garbage") == ShotOrigin::Unknown, "garbage parses to Unknown");
    check(shotOriginFromName("Controller") == ShotOrigin::Unknown, "names are case sensitive");

    std::printf("\nWhich origins sync on their own\n");
    check(shotOriginSyncable(ShotOrigin::Controller), "Controller syncs");
    check(!shotOriginSyncable(ShotOrigin::Unknown), "Unknown does not sync");
    check(!shotOriginSyncable(ShotOrigin::Passive), "Passive does not sync");
    check(!shotOriginSyncable(ShotOrigin::Flush), "Flush does not sync");
    check(!shotOriginSyncable(ShotOrigin::Simulation), "Simulation does not sync");
    check(!shotOriginSyncable(ShotOrigin::External), "External does not sync");

    std::printf("\nShotMeta defaults\n");
    const ShotMeta m{};
    check(m.origin == ShotOrigin::Unknown, "default origin is Unknown");
    check(!m.isSimulation, "default isSimulation is false");
    check(!m.scaleValid, "default scaleValid is false");

    std::printf("\nEvent id formatting\n");
    const uint8_t bytes[16] = { 0x00, 0x01, 0x0a, 0x0f, 0x10, 0x7f, 0x80, 0xab,
                                0xcd, 0xef, 0xff, 0x12, 0x34, 0x56, 0x78, 0x9a };
    char id[33];
    std::memset(id, 'X', sizeof(id));
    formatEventId(bytes, id);
    check(std::strcmp(id, "00010a0f107f80abcdefff123456789a") == 0, "known bytes give the known lowercase hex");
    check(id[32] == '\0' && std::strlen(id) == 32, "the id is 32 characters and NUL terminated");

    const uint8_t zeros[16] = {0};
    formatEventId(zeros, id);
    check(std::strcmp(id, "00000000000000000000000000000000") == 0, "all zero bytes give 32 zeros");

    std::printf("\nTime quality names\n");
    check(std::strcmp(timeQualityName(TimeQuality::Unknown), "unknown") == 0, "Unknown -> \"unknown\"");
    check(std::strcmp(timeQualityName(TimeQuality::Synced), "synced") == 0, "Synced -> \"synced\"");
    check(std::strcmp(timeQualityName(TimeQuality::Estimated), "estimated") == 0, "Estimated -> \"estimated\"");
    check(std::strcmp(timeQualityName((TimeQuality)200), "unknown") == 0, "out-of-range quality names as \"unknown\"");

    std::printf("\nderiveTimeQuality (mirrors wallTimeNow branch logic)\n");
    const int64_t sysTimes[] = { 0, 1700000000, 1700000001 };
    const bool    expectNoBase[] = { false, false, true };   // Synced only when time() > 1700000000
    for (int i = 0; i < 3; ++i) {
        char label[96];
        std::snprintf(label, sizeof(label), "wallBase unset, system time %lld -> %s",
                      (long long)sysTimes[i], expectNoBase[i] ? "Synced" : "Unknown");
        check(deriveTimeQuality(false, sysTimes[i]) ==
              (expectNoBase[i] ? TimeQuality::Synced : TimeQuality::Unknown), label);
        std::snprintf(label, sizeof(label), "wallBase Estimated, system time %lld -> Estimated (base is the source)",
                      (long long)sysTimes[i]);
        check(deriveTimeQuality(true, sysTimes[i]) == TimeQuality::Estimated, label);
    }
    check(deriveTimeQuality(false, 1700000001) == TimeQuality::Synced,
          "base unset + valid NTP -> Synced");
    check(deriveTimeQuality(false, 0) == TimeQuality::Unknown,
          "no base and no NTP -> Unknown");
    check(deriveTimeQuality(true, 1700000001) == TimeQuality::Estimated,
          "base set is Estimated, whatever NTP says");

    std::printf("\nexternalTimeQuality (imported timestamp)\n");
    check(externalTimeQuality(0) == TimeQuality::Unknown, "epoch 0 -> Unknown");
    check(externalTimeQuality(1000000000000ULL) == TimeQuality::Unknown, "epoch at threshold -> Unknown");
    check(externalTimeQuality(1000000000001ULL) == TimeQuality::Estimated, "epoch above threshold -> Estimated");
    check(externalTimeQuality(1700000000000ULL) == TimeQuality::Estimated, "a current epoch -> Estimated, never Synced");

    std::printf("\nformatShotHeader\n");
    const char* kEvt = "00010a0f107f80abcdefff123456789a";
    {
        ShotHeaderFields f{3, 42, "p1", "Classic 9-Bar", 1700000000123ULL, 31250, 9.5f, 36.0f, 120,
                           kEvt, ShotMeta{ShotOrigin::Controller, false, true}, TimeQuality::Synced};
        const std::string common =
            "{\"slot\":3,\"seq\":42,\"id\":\"3-1700000000123\",\"profileId\":\"p1\","
            "\"profileName\":\"Classic 9-Bar\",\"epochMs\":1700000000123,\"durationMs\":31250,"
            "\"peakBar\":9.50,\"doseG\":36.00,\"dose_g\":36.00,\"count\":120,"
            "\"eventId\":\"00010a0f107f80abcdefff123456789a\",\"origin\":\"controller\","
            "\"isSimulation\":false,\"scaleValid\":true,\"timeQuality\":\"synced\",\"s\":";
        char buf[768];
        int n = formatShotHeader(buf, sizeof(buf), f, true);
        check(std::string(buf) == common + "[" && n == (int)(common.size() + 1),
              "known inputs -> exact header ending in \"s\":[");
        n = formatShotHeader(buf, sizeof(buf), f, false);
        check(std::string(buf) == common && n == (int)common.size(),
              "known inputs -> exact header ending in \"s\": (external tail)");

        char small[40];
        n = formatShotHeader(small, sizeof(small), f, true);
        check(n >= (int)sizeof(small), "a too-small buffer reports truncation (result >= cap)");
        check(std::strlen(small) == sizeof(small) - 1, "truncated output is still NUL terminated");
    }
    {
        ShotHeaderFields f{0, 1, "custom", "Custom", 1700000000000ULL, 0, 0.0f, 0.0f, 0,
                           kEvt, ShotMeta{ShotOrigin::External, false, false}, TimeQuality::Estimated};
        char buf[768];
        formatShotHeader(buf, sizeof(buf), f, false);
        check(std::strstr(buf, "\"origin\":\"external\"") != nullptr, "external origin string");
        check(std::strstr(buf, "\"isSimulation\":false,\"scaleValid\":false") != nullptr, "false booleans");
        check(std::strstr(buf, "\"timeQuality\":\"estimated\"") != nullptr, "estimated quality string");
        check(std::strstr(buf, "\"count\":0,") != nullptr, "count 0");

        f.meta = ShotMeta{ShotOrigin::Simulation, true, true};
        f.timeQuality = TimeQuality::Unknown;
        formatShotHeader(buf, sizeof(buf), f, true);
        check(std::strstr(buf, "\"origin\":\"sim\",\"isSimulation\":true,\"scaleValid\":true") != nullptr,
              "true booleans and sim origin");
        check(std::strstr(buf, "\"timeQuality\":\"unknown\"") != nullptr, "unknown quality string");
    }
    {
        // Profile target: written before "s" when set, left out when 0 or out of range.
        ShotHeaderFields f{3, 42, "p1", "Classic 9-Bar", 1700000000123ULL, 31250, 9.5f, 36.0f, 120,
                           kEvt, ShotMeta{ShotOrigin::Controller, false, true}, TimeQuality::Synced, 36.5f};
        char buf[768];
        formatShotHeader(buf, sizeof(buf), f, true);
        check(std::strstr(buf, "\"timeQuality\":\"synced\",\"targetWeightG\":36.5,\"s\":[") != nullptr,
              "target weight written just before \"s\"");
        f.targetWeightG = 0.0f;
        formatShotHeader(buf, sizeof(buf), f, true);
        check(std::strstr(buf, "targetWeightG") == nullptr, "no target weight when 0");
        f.targetWeightG = 5000.0f;
        formatShotHeader(buf, sizeof(buf), f, true);
        check(std::strstr(buf, "targetWeightG") == nullptr, "no target weight when out of range");
    }
    {
        // Worst case: maximum escaped id/name (83 chars each, the escId/escName capacity minus NUL
        // for the id), maximum integers and the largest finite floats.
        const std::string id(83, 'i');
        const std::string name(83, 'n');
        ShotHeaderFields f{UINT32_MAX, UINT32_MAX, id.c_str(), name.c_str(), UINT64_MAX, UINT32_MAX,
                           3.4028234e38f, 3.4028234e38f, UINT32_MAX, kEvt,
                           ShotMeta{ShotOrigin::Controller, true, true}, TimeQuality::Estimated, 999.9f};
        char buf[768];
        const int n = formatShotHeader(buf, sizeof(buf), f, true);
        std::printf("  worst-case header: %d bytes\n", n);
        check(n > 0 && n < (int)sizeof(buf), "worst-case header fits in 768 bytes without truncation");
        check(std::strlen(buf) == (size_t)n, "worst-case length matches the returned count");
        check(std::strcmp(buf + n - 5, "\"s\":[") == 0, "worst-case header still ends with \"s\":[");
    }

    std::printf("\n%s\n", g_failures == 0 ? "ALL TESTS PASSED" : "TESTS FAILED");
    std::printf("%d check(s), %d failure(s)\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
