#pragma once

#include <Arduino.h>
#include <lvgl.h>

/**
 * Screen saver for the Waveshare ESP32-S3 1.46" round client display.
 *
 * When nobody has touched the panel for SCREENSAVER_IDLE_MS the display is
 * switched to a dedicated LVGL screen showing a slowly floating espresso cup
 * kept inside the circular bezel. A single touch brings the main UI back
 * exactly as it was.
 */

// Idle time before the screen saver takes over (10 minutes).
#define SCREENSAVER_IDLE_MS (10UL * 60UL * 1000UL)

void screensaverInit(lv_obj_t* cockpitScreen);
void screensaverTick(uint32_t nowMs, bool machineBusy);
bool screensaverActive();
