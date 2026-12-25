#include "display_driver.h"
#include "TCA9554.h"
#include "touch_spd2010.h"

#include <Wire.h>
#include <Preferences.h>
#include <string.h>
#include <esp_heap_caps.h>
#include <driver/spi_master.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include "esp_lcd_spd2010.h"

// Timestamp of the last touch the SPD2010 panel reported.
volatile uint32_t g_last_touch_ms = 0;
volatile bool g_touch_down = false;

static esp_lcd_panel_handle_t s_panel_handle = nullptr;
static lv_disp_drv_t* s_lvgl_disp_drv = nullptr;
static bool s_touch_online = false;
static uint8_t s_brightness_pct = LCD_BL_DEFAULT_PCT;
static bool s_rotate_180 = (DISPLAY_ROTATE_180 != 0);

// Battery power-button latch state (board has no AXP2101 PMIC).
static uint8_t s_bat_state = 0;       // 0 = USB/unlatched, 1 = wait initial release, 2 = armed
static uint32_t s_pwr_press_start = 0;
static constexpr uint32_t kPwrShutdownHoldMs = 2000;

// LVGL double draw buffer: 412 * 16 px strips (~13 KB each, ~26 KB total) in internal DMA RAM.
// LV_COLOR_16_SWAP = 1 emits big-endian RGB565 directly so no CPU byte-swap is needed.
static constexpr size_t kBufLines  = 16;
static constexpr size_t kBufPixels = SCREEN_WIDTH * kBufLines;

static lv_disp_draw_buf_t s_draw_buf;
static lv_color_t* s_buf1 = nullptr;
static lv_color_t* s_buf2 = nullptr;

static bool IRAM_ATTR onColorTransDone(esp_lcd_panel_io_handle_t panel_io,
                                       esp_lcd_panel_io_event_data_t* edata,
                                       void* user_ctx) {
    (void)panel_io;
    (void)edata;
    (void)user_ctx;
    if (s_lvgl_disp_drv != nullptr) {
        lv_disp_flush_ready(s_lvgl_disp_drv);
    }
    return false;
}

static void my_disp_rounder(lv_disp_drv_t* disp_drv, lv_area_t* area) {
    (void)disp_drv;
    // SPD2010 QSPI requires x1 aligned down to a multiple of 4 and x2 up to 4N+3.
    area->x1 = (lv_coord_t)((area->x1 >> 2) << 2);
    lv_coord_t x2 = (lv_coord_t)(((area->x2 >> 2) << 2) + 3);
    if (x2 >= SCREEN_WIDTH) x2 = SCREEN_WIDTH - 1;
    area->x2 = x2;
}

void my_disp_flush(lv_disp_drv_t* disp, const lv_area_t* area, lv_color_t* color_p) {
    if (s_panel_handle == nullptr || area == nullptr || color_p == nullptr) {
        lv_disp_flush_ready(disp);
        return;
    }

    int x1 = area->x1;
    int y1 = area->y1;
    int x_end = area->x2 + 1;
    int y_end = area->y2 + 1;
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x_end > SCREEN_WIDTH)  x_end = SCREEN_WIDTH;
    if (y_end > SCREEN_HEIGHT) y_end = SCREEN_HEIGHT;

    esp_err_t err = ESP_OK;
    if (s_rotate_180) {
        // In-place 180° rotation of the strip (exact reversal of uint16_t pixels) + mirrored window.
        // Because SCREEN_WIDTH (412) is a multiple of 4 and my_disp_rounder aligns x1=4a, x2=4b+3,
        // the mirrored QSPI coordinates stay 4-pixel aligned.
        const int w = x_end - x1;
        const int h = y_end - y1;
        const size_t n = (size_t)w * (size_t)h;
        uint16_t* px = (uint16_t*)color_p;
        for (size_t i = 0, j = n - 1; i < j; ++i, --j) {
            uint16_t tmp = px[i];
            px[i] = px[j];
            px[j] = tmp;
        }
        const int hw_x1 = SCREEN_WIDTH - x_end;
        const int hw_y1 = SCREEN_HEIGHT - y_end;
        const int hw_x_end = SCREEN_WIDTH - x1;
        const int hw_y_end = SCREEN_HEIGHT - y1;
        err = esp_lcd_panel_draw_bitmap(
            s_panel_handle,
            hw_x1,
            hw_y1,
            hw_x_end,
            hw_y_end,
            color_p
        );
    } else {
        err = esp_lcd_panel_draw_bitmap(
            s_panel_handle,
            x1,
            y1,
            x_end,
            y_end,
            color_p
        );
    }
    if (err != ESP_OK) {
        lv_disp_flush_ready(disp);
    }
}

void my_touchpad_read(lv_indev_drv_t* indev_driver, lv_indev_data_t* data) {
    (void)indev_driver;
    if (!s_touch_online) {
        data->state = LV_INDEV_STATE_REL;
        g_touch_down = false;
        return;
    }

    uint16_t tx = 0;
    uint16_t ty = 0;
    if (spd2010TouchRead(&tx, &ty)) {
        if (s_rotate_180) {
            tx = (uint16_t)((SCREEN_WIDTH - 1) - tx);
            ty = (uint16_t)((SCREEN_HEIGHT - 1) - ty);
        }
        data->state = LV_INDEV_STATE_PR;
        data->point.x = (lv_coord_t)tx;
        data->point.y = (lv_coord_t)ty;
        g_last_touch_ms = millis();
        g_touch_down = true;
    } else {
        data->state = LV_INDEV_STATE_REL;
        g_touch_down = false;
    }
}

void setDisplayBrightness(uint8_t pct) {
    if (pct > 100) pct = 100;
    s_brightness_pct = pct;
    uint32_t duty = ((uint32_t)pct * ((1U << LCD_BL_PWM_RES_BITS) - 1U)) / 100U;
    ledcWrite(LCD_BL_PIN, duty);
}

uint8_t getDisplayBrightness() {
    return s_brightness_pct;
}

void setDisplayRotate180(bool rotate180) {
    if (s_rotate_180 == rotate180) return;
    s_rotate_180 = rotate180;
    Preferences prefs;
    prefs.begin("sb_display", false);
    prefs.putBool("rot_180", rotate180);
    prefs.end();
    if (lv_scr_act() != nullptr) {
        lv_obj_invalidate(lv_scr_act());
    }
    Serial.printf("[Display] Rotation set to %s.\n",
                  rotate180 ? "180 deg (USB top)" : "0 deg (USB bottom)");
}

bool getDisplayRotate180() {
    return s_rotate_180;
}

void pollPowerButton() {
    if (s_bat_state == 0) return;

    const bool pressed = (digitalRead(PWR_KEY_PIN) == LOW);
    if (pressed) {
        if (s_bat_state == 2) {
            if (s_pwr_press_start == 0) {
                s_pwr_press_start = millis();
            } else if ((uint32_t)(millis() - s_pwr_press_start) >= kPwrShutdownHoldMs) {
                Serial.println("[Power] Long press detected - shutting down.");
                setDisplayBrightness(0);
                digitalWrite(PWR_HOLD_PIN, LOW);
            }
        }
    } else {
        if (s_bat_state == 1) {
            s_bat_state = 2;
        }
        s_pwr_press_start = 0;
    }
}

static void initPowerLatch() {
    pinMode(PWR_KEY_PIN, INPUT);
    pinMode(PWR_HOLD_PIN, OUTPUT);
    digitalWrite(PWR_HOLD_PIN, LOW);
    delay(100);
    // If booted by holding the battery power button, latch power HIGH.
    if (digitalRead(PWR_KEY_PIN) == LOW) {
        digitalWrite(PWR_HOLD_PIN, HIGH);
        s_bat_state = 1;
        Serial.println("[Power] Battery boot detected - PWR_HOLD latched HIGH.");
    } else {
        Serial.println("[Power] USB power boot detected.");
    }
}

void initDisplayAndTouch() {
    // 1. Power latch (no AXP2101 PMIC on 1.46" board)
    initPowerLatch();

    // 2. Keep backlight OFF during panel init
    ledcAttach(LCD_BL_PIN, LCD_BL_PWM_FREQ_HZ, LCD_BL_PWM_RES_BITS);
    ledcWrite(LCD_BL_PIN, 0);

    // 3. I2C bus @ 400 kHz
    Serial.println("[Display] Initializing I2C bus (SDA=11, SCL=10, 400kHz)...");
    Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
    Wire.setClock(I2C_FREQ_HZ);
    delay(30);

    // 4. TCA9554 IO Expander (0x20): P0 = Touch RST (EXIO_PIN1), P1 = LCD RST (EXIO_PIN2)
    TCA9554 tca(TCA9554_I2C_ADDR, &Wire);
    if (tca.begin()) {
        tca.pinMode8(0x00); // Match Waveshare TCA9554PWR_Init(0x00)
        // Reset LCD (P1 / EXIO_PIN2): LOW 50 ms -> HIGH 50 ms
        tca.write1(TCA9554_LCD_RST_PIN, LOW);
        delay(50);
        tca.write1(TCA9554_LCD_RST_PIN, HIGH);
        delay(50);
        // Reset Touch (P0 / EXIO_PIN1): LOW 50 ms -> HIGH 50 ms
        tca.write1(TCA9554_TOUCH_RST_PIN, LOW);
        delay(50);
        tca.write1(TCA9554_TOUCH_RST_PIN, HIGH);
        delay(50);
        Serial.println("[TCA9554] LCD and Touch hardware resets released.");
    } else {
        Serial.println("[Display] Error: TCA9554 at 0x20 NOT communicating!");
    }

    pinMode(LCD_TE_PIN, OUTPUT);

    // 5. QSPI bus (SPI2_HOST) - imperative assignment for ESP-IDF 5.5.6 compatibility
    Serial.println("[Display] Initializing QSPI bus (SPI2_HOST)...");
    spi_bus_config_t bus_cfg = {};
    bus_cfg.data0_io_num = LCD_QSPI_D0_PIN;
    bus_cfg.data1_io_num = LCD_QSPI_D1_PIN;
    bus_cfg.sclk_io_num  = LCD_QSPI_CLK_PIN;
    bus_cfg.data2_io_num = LCD_QSPI_D2_PIN;
    bus_cfg.data3_io_num = LCD_QSPI_D3_PIN;
    bus_cfg.data4_io_num = -1;
    bus_cfg.data5_io_num = -1;
    bus_cfg.data6_io_num = -1;
    bus_cfg.data7_io_num = -1;
    bus_cfg.max_transfer_sz = (int)(kBufPixels * sizeof(uint16_t) + 64);
    bus_cfg.flags = SPICOMMON_BUSFLAG_MASTER;
    bus_cfg.intr_flags = 0;

    esp_err_t err = spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) {
        Serial.printf("[Display] Error: spi_bus_initialize failed (%d)!\n", (int)err);
        return;
    }

    // 6. Panel IO (QSPI, mode 3, 40 MHz)
    esp_lcd_panel_io_spi_config_t io_cfg = {};
    io_cfg.cs_gpio_num = LCD_QSPI_CS_PIN;
    io_cfg.dc_gpio_num = -1;
    io_cfg.spi_mode = 3;
    io_cfg.pclk_hz = 40 * 1000 * 1000;
    io_cfg.trans_queue_depth = 10;
    io_cfg.on_color_trans_done = onColorTransDone;
    io_cfg.user_ctx = nullptr;
    io_cfg.lcd_cmd_bits = 32;
    io_cfg.lcd_param_bits = 8;
    io_cfg.flags.quad_mode = 1;

    esp_lcd_panel_io_handle_t io_handle = nullptr;
    err = esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &io_handle);
    if (err != ESP_OK) {
        Serial.printf("[Display] Error: esp_lcd_new_panel_io_spi failed (%d)!\n", (int)err);
        return;
    }

    // 7. SPD2010 panel driver
    spd2010_vendor_config_t vendor_cfg = {};
    vendor_cfg.flags.use_qspi_interface = 1;

    esp_lcd_panel_dev_config_t panel_cfg = {};
    panel_cfg.reset_gpio_num = -1; // Handled via TCA9554
    panel_cfg.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
    panel_cfg.data_endian = LCD_RGB_DATA_ENDIAN_BIG;
    panel_cfg.bits_per_pixel = 16;
    panel_cfg.vendor_config = &vendor_cfg;

    err = esp_lcd_new_panel_spd2010(io_handle, &panel_cfg, &s_panel_handle);
    if (err != ESP_OK || s_panel_handle == nullptr) {
        Serial.printf("[Display] Error: esp_lcd_new_panel_spd2010 failed (%d)!\n", (int)err);
        return;
    }

    esp_lcd_panel_reset(s_panel_handle);
    esp_lcd_panel_init(s_panel_handle);
    esp_lcd_panel_disp_on_off(s_panel_handle, true);
    Serial.println("[Display] SPD2010 QSPI panel initialized (412x412).");

    // 8. Allocate LVGL draw buffers in internal DMA RAM (~26 KB total, leaves plenty of heap for Wi-Fi/TCP)
    s_buf1 = (lv_color_t*)heap_caps_malloc(kBufPixels * sizeof(lv_color_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    s_buf2 = (lv_color_t*)heap_caps_malloc(kBufPixels * sizeof(lv_color_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!s_buf1 || !s_buf2) {
        Serial.println("[Display] Internal DMA alloc fallback to PSRAM.");
        if (!s_buf1) s_buf1 = (lv_color_t*)heap_caps_malloc(kBufPixels * sizeof(lv_color_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_buf2) s_buf2 = (lv_color_t*)heap_caps_malloc(kBufPixels * sizeof(lv_color_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }

    if (!s_buf1 || !s_buf2) {
        Serial.println("[Display] Error: Failed to allocate LVGL draw buffers!");
        return;
    }

    // Clear screen to pure black before turning on backlight
    memset(s_buf1, 0, kBufPixels * sizeof(lv_color_t));
    for (int y = 0; y < SCREEN_HEIGHT; y += (int)kBufLines) {
        int y_end = y + (int)kBufLines;
        if (y_end > SCREEN_HEIGHT) y_end = SCREEN_HEIGHT;
        esp_lcd_panel_draw_bitmap(s_panel_handle, 0, y, SCREEN_WIDTH, y_end, s_buf1);
        delay(2);
    }
    delay(20);

    // Turn backlight ON
    setDisplayBrightness(LCD_BL_DEFAULT_PCT);
    Serial.printf("[Display] Backlight ON (%u%%).\n", (unsigned)s_brightness_pct);

    // 9. Initialize SPD2010 capacitive touch over I2C
    s_touch_online = spd2010TouchInit(&Wire, TOUCH_INT_PIN);
    if (s_touch_online) {
        Serial.println("[Touch] SPD2010 capacitive touch ready.");
    } else {
        Serial.println("[Touch] Warning: SPD2010 touch did not respond at init.");
    }

    // 10. Load saved rotation preference and initialize LVGL
    {
        Preferences prefs;
        prefs.begin("sb_display", true);
        s_rotate_180 = prefs.getBool("rot_180", DISPLAY_ROTATE_180 != 0);
        prefs.end();
    }
    lv_init();
    lv_disp_draw_buf_init(&s_draw_buf, s_buf1, s_buf2, kBufPixels);

    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = SCREEN_WIDTH;
    disp_drv.ver_res = SCREEN_HEIGHT;
    disp_drv.flush_cb = my_disp_flush;
    disp_drv.rounder_cb = my_disp_rounder;
    disp_drv.draw_buf = &s_draw_buf;
    disp_drv.full_refresh = 1;
    s_lvgl_disp_drv = &disp_drv;
    lv_disp_drv_register(&disp_drv);

    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = my_touchpad_read;
    lv_indev_drv_register(&indev_drv);

    Serial.printf("[Mem] Free internal: %u B, Free PSRAM: %u B\n",
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    Serial.printf("[Display] Waveshare 1.46\" Round LCD & Touch ready with LVGL (412x412, %s).\n",
                  s_rotate_180 ? "180 deg" : "0 deg");
}
