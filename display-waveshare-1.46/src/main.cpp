#include <Arduino.h>
#include <string.h>
#include "display_driver.h"
#include "ui_screen.h"
#include "network_client.h"
#include "screensaver.h"
#include "sound_fx.h"

// Core 1 runs LVGL plus nested roller/event callbacks; give loopTask 16 KB headroom.
SET_LOOP_TASK_STACK_SIZE(16 * 1024);

// Background Network & Telemetry Task (Pinned to ESP32 Core 0)
// Pure network ingestion: NEVER touches LVGL or waits for display flushes.
void networkTask(void* pvParameters) {
    (void)pvParameters;
    TickType_t xLastWakeTime = xTaskGetTickCount();
    const TickType_t xFrequency = pdMS_TO_TICKS(10); // 100 Hz

    for (;;) {
        updateNetworkLoop();
        vTaskDelayUntil(&xLastWakeTime, xFrequency);
    }
}

void setup() {
    Serial.begin(115200);
    delay(500);
    Serial.println("\n=======================================================");
    Serial.println(" SmartBrew Client Display - Waveshare 1.46\" Round LCD ");
    Serial.println(" ESP32-S3R8 (16MB Flash, 8MB PSRAM, SPD2010 QSPI)      ");
    Serial.println("=======================================================");

    // 1. Initialize Network Client & Telemetry Mutex before UI constructs
    initNetworkClient();

    // 2. Initialize Waveshare 1.46" SPD2010 QSPI Display, TCA9554 & Touch
    initDisplayAndTouch();

    // 2b. Initialize PCM5101A I2S speaker for touch / brew start / brew end chimes
    soundInit();

    // 3. Construct simplified circular LVGL 8.3 interface
    createEspressoUi();

    // 3b. Screen saver: drifting espresso cup inside the circular bezel
    screensaverInit(lv_scr_act());

    // 4. Spawn Background Network & Telemetry Task on Core 0
    xTaskCreatePinnedToCore(
        networkTask,
        "NetworkTask",
        16384,
        nullptr,
        1,
        nullptr,
        0
    );

    Serial.println("[System] 1.46\" Round Client Display Ready. Dual-core pipeline active.");
}

void loop() {
    static uint32_t lastUiTick = 0;
    uint32_t now = millis();

    if (now - lastUiTick >= 30) { // ~33 Hz UI telemetry refresh
        lastUiTick = now;

        pollPowerButton();

        static TelemetryData snap;
        bool haveSnap = false;

        if (g_telemetryMutex != nullptr && xSemaphoreTake(g_telemetryMutex, pdMS_TO_TICKS(5)) == pdTRUE) {
            snap = g_telemetry;
            haveSnap = true;
            g_telemetry.profiles_updated = false;
            xSemaphoreGive(g_telemetryMutex);
        }

        if (haveSnap) {
            updateEspressoUiTelemetry(snap);
        }

        {
            const bool machineBusy =
                snap.mcu_connected &&
                (snap.brew_active ||
                 strcmp(snap.state, "STARTING") == 0 ||
                 strcmp(snap.state, "BREWING") == 0 ||
                 strcmp(snap.state, "FLUSHING") == 0 ||
                 strcmp(snap.state, "STOPPING") == 0);
            screensaverTick(now, machineBusy);
        }

        if (hostModalVisible()) {
            ControllerScanState scan;
            if (getControllerScanSnapshot(scan)) {
                updateEspressoUiControllerScan(scan);
            }
        }
    }

    // Core 1 is the sole owner of LVGL
    lv_timer_handler();
    delay(5);
}
