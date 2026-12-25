#pragma once

#include <Arduino.h>
#include <Wire.h>
#include "pin_config.h"

/**
 * Initialize the SPD2010 capacitive touch controller over I2C (0x53).
 * Assumes Wire is already initialized and TOUCH_RST (via TCA9554) has been toggled.
 */
bool spd2010TouchInit(TwoWire* wire, int intPin);

/**
 * Poll the SPD2010 touch controller and return the primary touch coordinate.
 * Returns true when a finger is actively touching the panel.
 * Coordinates are clamped to [0, SCREEN_WIDTH - 1] x [0, SCREEN_HEIGHT - 1].
 */
bool spd2010TouchRead(uint16_t* x, uint16_t* y);
