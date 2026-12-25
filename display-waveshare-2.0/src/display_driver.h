#pragma once

#include <Arduino.h>
#include <lvgl.h>
#include "pin_config.h"

/**
 * Timestamp (millis()) of the last touch reported by CST816D.
 * Used by the screen saver for idle detection.
 */
extern volatile uint32_t g_last_touch_ms;

/**
 * True while a finger is on the glass.
 * Prevents the screen saver from activating mid-gesture.
 */
extern volatile bool g_touch_down;

/**
 * True when an active touch was cancelled by the onboard QMI8658C IMU motion
 * lock. Cleared on the next confirmed stationary touch.
 */
extern volatile bool g_touch_motion_cancelled;

void initDisplayAndTouch();
void pollMotionSensor(uint32_t now_ms);
void setDisplayBrightness(uint8_t pct);
uint8_t getDisplayBrightness();
void setDisplayRotate180(bool rotate180);
bool getDisplayRotate180();
void my_disp_flush(lv_disp_drv_t *disp, const lv_area_t *area, lv_color_t *color_p);
void my_touchpad_read(lv_indev_drv_t *indev_driver, lv_indev_data_t *data);
