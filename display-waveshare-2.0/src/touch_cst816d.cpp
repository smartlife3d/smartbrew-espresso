#include "touch_cst816d.h"
#include "pin_config.h"

#include <Wire.h>

static volatile bool s_irq = false;
static bool s_finger_down = false;
static uint16_t s_last_x = 0;
static uint16_t s_last_y = 0;

static void IRAM_ATTR onTouchIrq() {
    s_irq = true;
}

static bool readTouchReg(uint8_t reg, uint8_t* val) {
    Wire.beginTransmission(TOUCH_I2C_ADDR);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom((uint8_t)TOUCH_I2C_ADDR, (uint8_t)1, (uint8_t)true) != 1) {
        while (Wire.available()) Wire.read();
        return false;
    }
    *val = Wire.read();
    return true;
}

void cst816dTouchResetDebounce() {
    s_irq = false;
    s_finger_down = false;
}

bool cst816dTouchInit() {
    Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN, I2C_FREQ_HZ);
    Wire.setTimeOut(20);

    pinMode(TOUCH_INT_PIN, INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(TOUCH_INT_PIN), onTouchIrq, FALLING);

    // Non-fatal probe: CST816D enters low-power sleep when idle and can NACK until touched.
    Wire.beginTransmission(TOUCH_I2C_ADDR);
    uint8_t err = Wire.endTransmission();
    uint8_t chipId = 0xFF, fwVer = 0xFF;
    const bool idOk = readTouchReg(0xA7, &chipId);
    const bool fwOk = readTouchReg(0xA9, &fwVer);
    if (err == 0) {
        Serial.printf("[Touch] CST816D online at I2C 0x15 (ChipID=%s0x%02X, FwVer=%s0x%02X, INT=%d).\n",
                      idOk ? "" : "ERR:", chipId, fwOk ? "" : "ERR:", fwVer, digitalRead(TOUCH_INT_PIN));
    } else {
        Serial.printf("[Touch] CST816D asleep/idle at boot (probe err=%u, INT=%d); will wake on touch.\n",
                      err, digitalRead(TOUCH_INT_PIN));
    }

    cst816dTouchResetDebounce();
    Serial.printf("[Touch] CST816D ready (SDA=%d, SCL=%d, INT=%d, %u kHz).\n",
                  I2C_SDA_PIN, I2C_SCL_PIN, TOUCH_INT_PIN, I2C_FREQ_HZ / 1000);
    return true;
}

bool cst816dTouchRead(uint16_t* x, uint16_t* y) {
    if (!x || !y) return false;

    const bool intActive = (digitalRead(TOUCH_INT_PIN) == LOW);
    if (!s_irq && !s_finger_down && !intActive) {
        return false;
    }
    s_irq = false;

    // Read 6 bytes starting at reg 0x01:
    //   buf[0]: GestureID (0x01)
    //   buf[1]: FingerNum (0x02)
    //   buf[2]: XposH     (0x03)
    //   buf[3]: XposL     (0x04)
    //   buf[4]: YposH     (0x05)
    //   buf[5]: YposL     (0x06)
    Wire.beginTransmission(TOUCH_I2C_ADDR);
    Wire.write(0x01);
    if (Wire.endTransmission(false) != 0) {
        if (!intActive) {
            s_finger_down = false;
        }
        return false;
    }

    const uint8_t got = Wire.requestFrom((uint8_t)TOUCH_I2C_ADDR, (uint8_t)6, (uint8_t)true);
    if (got != 6) {
        while (Wire.available()) Wire.read();
        s_finger_down = false;
        return false;
    }

    uint8_t buf[6];
    for (int i = 0; i < 6; ++i) {
        buf[i] = Wire.read();
    }

    const uint8_t points = buf[1] & 0x0F;
    const uint16_t px = (uint16_t)(((buf[2] & 0x0F) << 8) | buf[3]);
    const uint16_t py = (uint16_t)(((buf[4] & 0x0F) << 8) | buf[5]);

    if (points > 0 && px < LCD_NATIVE_WIDTH && py < LCD_NATIVE_HEIGHT) {
        if (!s_finger_down) {
            Serial.printf("[Touch] DOWN raw=(%u,%u) pts=%u\n", px, py, points);
        }
        s_finger_down = true;
        s_last_x = px;
        s_last_y = py;
        *x = px;
        *y = py;
        return true;
    }

    s_finger_down = false;
    *x = s_last_x;
    *y = s_last_y;
    return false;
}
