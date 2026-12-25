#include "touch_spd2010.h"

#include <string.h>
#include <esp_rom_sys.h>

static TwoWire* s_wire = nullptr;
static volatile bool s_touch_irq = false;
static bool s_touch_ready = false;

static constexpr uint8_t kMaxTouchPoints = 5;
static constexpr int     kMaxHdpLoops    = 8;

struct TpStatus {
    bool pt_exist;
    bool gesture;
    bool aux;
    bool tic_busy;
    bool tic_in_bios;
    bool tic_in_cpu;
    bool tint_low;
    bool cpu_run;
    uint16_t read_len;
};

struct TpHdpStatus {
    uint8_t status;
    uint16_t next_packet_len;
};

static void IRAM_ATTR spd2010Isr() {
    s_touch_irq = true;
}

static bool i2cReadTouch(uint16_t regAddr, uint8_t* data, size_t len) {
    if (!s_wire || !data || len == 0) return false;
    memset(data, 0, len);

    s_wire->beginTransmission(TOUCH_I2C_ADDR);
    s_wire->write((uint8_t)(regAddr >> 8));
    s_wire->write((uint8_t)(regAddr & 0xFF));
    if (s_wire->endTransmission(true) != 0) {
        return false;
    }

    size_t got = s_wire->requestFrom((uint8_t)TOUCH_I2C_ADDR, (uint8_t)len);
    if (got != len) {
        while (s_wire->available()) {
            (void)s_wire->read();
        }
        return false;
    }

    for (size_t i = 0; i < len; ++i) {
        data[i] = (uint8_t)s_wire->read();
    }
    return true;
}

static bool i2cWriteTouch(uint16_t regAddr, const uint8_t* data, size_t len) {
    if (!s_wire) return false;

    s_wire->beginTransmission(TOUCH_I2C_ADDR);
    s_wire->write((uint8_t)(regAddr >> 8));
    s_wire->write((uint8_t)(regAddr & 0xFF));
    for (size_t i = 0; i < len; ++i) {
        s_wire->write(data[i]);
    }
    return s_wire->endTransmission(true) == 0;
}

static bool writePointModeCmd() {
    const uint8_t payload[2] = {0x00, 0x00};
    bool ok = i2cWriteTouch(0x5000, payload, sizeof(payload));
    esp_rom_delay_us(200);
    return ok;
}

static bool writeStartCmd() {
    const uint8_t payload[2] = {0x00, 0x00};
    bool ok = i2cWriteTouch(0x4600, payload, sizeof(payload));
    esp_rom_delay_us(200);
    return ok;
}

static bool writeCpuStartCmd() {
    const uint8_t payload[2] = {0x01, 0x00};
    bool ok = i2cWriteTouch(0x0400, payload, sizeof(payload));
    esp_rom_delay_us(200);
    return ok;
}

static bool writeClearIntCmd() {
    const uint8_t payload[2] = {0x01, 0x00};
    bool ok = i2cWriteTouch(0x0200, payload, sizeof(payload));
    esp_rom_delay_us(200);
    return ok;
}

static bool readStatusLength(TpStatus& st) {
    memset(&st, 0, sizeof(st));
    uint8_t buf[4] = {0};
    if (!i2cReadTouch(0x2000, buf, sizeof(buf))) {
        return false;
    }
    esp_rom_delay_us(200);

    st.pt_exist    = (buf[0] & 0x01) != 0;
    st.gesture     = (buf[0] & 0x02) != 0;
    st.aux         = (buf[0] & 0x08) != 0;
    st.tic_busy    = (buf[1] & 0x80) != 0;
    st.tic_in_bios = (buf[1] & 0x40) != 0;
    st.tic_in_cpu  = (buf[1] & 0x20) != 0;
    st.tint_low    = (buf[1] & 0x10) != 0;
    st.cpu_run     = (buf[1] & 0x08) != 0;
    st.read_len    = (uint16_t)((buf[3] << 8) | buf[2]);
    return true;
}

static bool readHdp(const TpStatus& st, bool& touched, uint16_t& outX, uint16_t& outY) {
    touched = false;
    uint8_t buf[4 + (10 * 6)] = {0}; // 4-byte header + up to 10 finger records (6 bytes each)

    if (st.read_len < 4 || st.read_len > sizeof(buf)) {
        return false;
    }
    if (!i2cReadTouch(0x0003, buf, st.read_len)) {
        return false;
    }

    const uint8_t checkId = buf[4];
    if (st.pt_exist && checkId <= 0x0A && st.read_len >= 10) {
        uint8_t count = (uint8_t)((st.read_len - 4) / 6);
        if (count > kMaxTouchPoints) count = kMaxTouchPoints;
        if (count > 0) {
            uint16_t x = (uint16_t)(((buf[7] & 0xF0) << 4) | buf[5]);
            uint16_t y = (uint16_t)(((buf[7] & 0x0F) << 8) | buf[6]);
            if (x >= SCREEN_WIDTH)  x = SCREEN_WIDTH - 1;
            if (y >= SCREEN_HEIGHT) y = SCREEN_HEIGHT - 1;
            outX = x;
            outY = y;
            touched = true;
        }
    }
    return true;
}

static bool readHdpStatus(TpHdpStatus& hdp) {
    memset(&hdp, 0, sizeof(hdp));
    uint8_t buf[8] = {0};
    if (!i2cReadTouch(0xFC02, buf, sizeof(buf))) {
        return false;
    }
    hdp.status = buf[5];
    hdp.next_packet_len = (uint16_t)(buf[2] | (buf[3] << 8));
    return true;
}

static bool readHdpRemain(const TpHdpStatus& hdp) {
    uint8_t buf[64] = {0};
    size_t len = hdp.next_packet_len;
    if (len == 0 || len > sizeof(buf)) {
        return false;
    }
    return i2cReadTouch(0x0003, buf, len);
}

static bool readFwVersion() {
    uint8_t buf[18] = {0};
    if (!i2cReadTouch(0x2600, buf, sizeof(buf))) {
        Serial.println("[Touch] Warning: Failed to read SPD2010 firmware version.");
        return false;
    }
    uint16_t dver = (uint16_t)((buf[5] << 8) | buf[4]);
    uint32_t pid  = ((uint32_t)buf[9] << 24) | ((uint32_t)buf[8] << 16) |
                    ((uint32_t)buf[7] << 8)  | (uint32_t)buf[6];
    Serial.printf("[Touch] SPD2010 online (DVer=%u, PID=0x%08lX)\n", dver, (unsigned long)pid);
    return true;
}

bool spd2010TouchInit(TwoWire* wire, int intPin) {
    s_wire = wire;
    s_touch_ready = false;
    s_touch_irq = false;

    if (!s_wire) return false;

    if (intPin >= 0) {
        pinMode(intPin, INPUT_PULLUP);
        attachInterrupt(digitalPinToInterrupt(intPin), spd2010Isr, FALLING);
    }

    s_touch_ready = readFwVersion();
    if (!s_touch_ready) {
        // Retry once after a short settle delay in case the controller just came out of reset.
        delay(50);
        s_touch_ready = readFwVersion();
    }
    return s_touch_ready;
}

bool spd2010TouchRead(uint16_t* x, uint16_t* y) {
    if (!s_touch_ready || !x || !y) return false;

    TpStatus st = {};
    if (!readStatusLength(st)) {
        return false;
    }

    s_touch_irq = false;

    if (st.tic_in_bios) {
        writeClearIntCmd();
        writeCpuStartCmd();
        return false;
    }
    if (st.tic_in_cpu) {
        writePointModeCmd();
        writeStartCmd();
        writeClearIntCmd();
        return false;
    }
    if (st.cpu_run && st.read_len == 0) {
        writeClearIntCmd();
        return false;
    }
    if (st.pt_exist || st.gesture) {
        bool touched = false;
        uint16_t tx = 0;
        uint16_t ty = 0;
        readHdp(st, touched, tx, ty);

        // Drain any remaining HDP packets with a hard iteration cap so an I2C glitch cannot hang.
        for (int iter = 0; iter < kMaxHdpLoops; ++iter) {
            TpHdpStatus hdp = {};
            if (!readHdpStatus(hdp)) {
                break;
            }
            if (hdp.status == 0x82) {
                writeClearIntCmd();
                break;
            }
            if (hdp.status == 0x00) {
                if (!readHdpRemain(hdp)) {
                    break;
                }
                continue;
            }
            break;
        }

        if (touched) {
            *x = tx;
            *y = ty;
            return true;
        }
        return false;
    }
    if (st.cpu_run && st.aux) {
        writeClearIntCmd();
    }
    return false;
}
