#include <Arduino.h>
#include <string.h>
#include "display_driver.h"
#include "ui_screen.h"
#include "network_client.h"
#include "screensaver.h"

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
    Serial.println("\n===========================================================");
    Serial.println(" SmartBrew Client Display - Waveshare 2.0\" Landscape LCD  ");
    Serial.println(" ESP32-S3R8 (320x240, ST7789T3 + CST816D, 16MB/8MB PSRAM) ");
    Serial.println("===========================================================");

    // 1. Initialize Network Client & Telemetry Mutex before UI constructs
    initNetworkClient();

    // 2. Initialize Waveshare 2.0" ST7789T3 SPI Display & CST816D Touch
    initDisplayAndTouch();

    // 3. Construct simplified landscape LVGL 8.x interface
    createEspressoUi();

    // 3b. Screen saver: drifting espresso cup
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

    Serial.println("[System] 2.0\" Landscape Client Display Ready. Dual-core pipeline active.");
}

void loop() {
    static uint32_t lastUiTick = 0;
    uint32_t now = millis();

    pollMotionSensor(now);

    if (now - lastUiTick >= 30) { // ~33 Hz UI telemetry refresh
        lastUiTick = now;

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
