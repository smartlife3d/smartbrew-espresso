#pragma once

#include <Arduino.h>
#include <stdint.h>

/**
 * Initialize onboard QMI8658C 6-axis IMU on the shared I2C bus (SDA=48, SCL=47).
 * Must be called after Wire.begin() (i.e., after cst816dTouchInit()).
 * Returns true if QMI8658C responds with WHO_AM_I == 0x05 at 0x6B or 0x6A.
 */
bool imuInit();

/**
 * Poll QMI8658C (throttled internally to 20 ms).
 * Call exclusively from Core 1 (same core as LVGL and CST816D).
 */
void imuTick(uint32_t now_ms);

/**
 * True while the display case is physically moving/tilting (or during the
 * 700 ms settle cooldown afterward). Touch input should be suppressed while true.
 */
bool imuIsMotionLocked();

/**
 * True if QMI8658C was detected and initialized successfully.
 */
bool imuIsOnline();
