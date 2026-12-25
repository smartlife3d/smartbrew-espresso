#pragma once

#include <Arduino.h>
#include <stdint.h>

/**
 * Initialize I2C bus (shared with QMI8658) and CST816D interrupt pin.
 * Always returns true once I2C + INT are configured because CST816D sleeps
 * when idle and may NACK probes until touched.
 */
bool cst816dTouchInit();

/**
 * Read single-point touch coordinates in native portrait panel space
 * (x: 0..239, y: 0..319). Returns true while a debounced finger is down.
 */
bool cst816dTouchRead(uint16_t* x, uint16_t* y);

/**
 * Clear pending/confirmed touch debounce state immediately (e.g., when IMU
 * motion lock activates) so a cancelled phantom contact cannot linger.
 */
void cst816dTouchResetDebounce();
