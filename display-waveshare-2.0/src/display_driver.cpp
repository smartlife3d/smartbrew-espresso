#include "display_driver.h"
#include "imu_qmi8658.h"
#include "touch_cst816d.h"

#include <Preferences.h>
#include <esp_heap_caps.h>
#include <driver/spi_master.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_vendor.h>

volatile uint32_t g_last_touch_ms = 0;
volatile bool g_touch_down = false;
volatile bool g_touch_motion_cancelled = false;

static esp_lcd_panel_handle_t s_panel_handle = nullptr;
static lv_disp_drv_t* s_lvgl_disp_drv = nullptr;
static bool s_touch_online = false;
static uint8_t s_brightness_pct = LCD_BL_DEFAULT_PCT;
static bool s_rotate_180 = (DISPLAY_ROTATE_180 != 0);

// LVGL double draw buffer in internal DMA RAM: 320 * 20 px strips (~12.8 KB each, ~25.6 KB total).
// LV_COLOR_16_SWAP = 1 emits big-endian RGB565 directly so no CPU byte-swap is needed.
static constexpr size_t kBufLines  = 20;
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

static void applyLandscapeRotation(bool usbRight) {
    if (s_panel_handle == nullptr) return;
    ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(s_panel_handle, true));
    if (usbRight) {
        // Landscape, USB-C on RIGHT
        ESP_ERROR_CHECK(esp_lcd_panel_mirror(s_panel_handle, true, false));
    } else {
        // Landscape, USB-C on LEFT (default)
        ESP_ERROR_CHECK(esp_lcd_panel_mirror(s_panel_handle, false, true));
    }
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

    esp_err_t err = esp_lcd_panel_draw_bitmap(s_panel_handle, x1, y1, x_end, y_end, color_p);
    if (err != ESP_OK) {
        lv_disp_flush_ready(disp);
    }
}

void pollMotionSensor(uint32_t now_ms) {
    imuTick(now_ms);
    if (imuIsMotionLocked()) {
        cst816dTouchResetDebounce();
        g_touch_motion_cancelled = true;
    } else if (!g_touch_down) {
        g_touch_motion_cancelled = false;
    }
}

void my_touchpad_read(lv_indev_drv_t* indev_driver, lv_indev_data_t* data) {
    (void)indev_driver;
    const uint32_t now = millis();
    imuTick(now);
    if (imuIsMotionLocked()) {
        cst816dTouchResetDebounce();
        g_touch_motion_cancelled = true;
        data->state = LV_INDEV_STATE_REL;
        g_touch_down = false;
        return;
    }
    if (!g_touch_down) {
        g_touch_motion_cancelled = false;
    }
    if (!s_touch_online) {
        data->state = LV_INDEV_STATE_REL;
        g_touch_down = false;
        return;
    }

    uint16_t px = 0;
    uint16_t py = 0;
    if (cst816dTouchRead(&px, &py)) {
        uint16_t tx = 0;
        uint16_t ty = 0;
        if (s_rotate_180) {
            // Landscape, USB-C on RIGHT
            tx = py;
            ty = (uint16_t)((LCD_NATIVE_WIDTH - 1) - px);
        } else {
            // Landscape, USB-C on LEFT (default)
            tx = (uint16_t)((LCD_NATIVE_HEIGHT - 1) - py);
            ty = px;
        }
        if (tx >= SCREEN_WIDTH)  tx = SCREEN_WIDTH - 1;
        if (ty >= SCREEN_HEIGHT) ty = SCREEN_HEIGHT - 1;

        if (!g_touch_down) {
            g_touch_motion_cancelled = false;
        }
        data->state = LV_INDEV_STATE_PR;
        data->point.x = (lv_coord_t)tx;
        data->point.y = (lv_coord_t)ty;
        g_last_touch_ms = now;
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
    applyLandscapeRotation(s_rotate_180);
    if (lv_scr_act() != nullptr) {
        lv_obj_invalidate(lv_scr_act());
    }
}

bool getDisplayRotate180() {
    return s_rotate_180;
}

void initDisplayAndTouch() {
    // 1. Load saved landscape flip preference (default USB-C on LEFT)
    Preferences prefs;
    prefs.begin("sb_display", true);
    s_rotate_180 = prefs.getBool("rot_180", (DISPLAY_ROTATE_180 != 0));
    prefs.end();

    // 2. Configure backlight off while initializing panel
    ledcAttach(LCD_BL_PIN, LCD_BL_PWM_FREQ_HZ, LCD_BL_PWM_RES_BITS);
    setDisplayBrightness(0);

    // 3. Initialize SPI2_HOST for 4-wire ST7789T3
    Serial.printf("[Display] Initializing SPI2_HOST (MOSI=%d, CLK=%d, CS=%d, DC=%d, %d MHz)...\n",
                  LCD_SPI_MOSI_PIN, LCD_SPI_CLK_PIN, LCD_SPI_CS_PIN, LCD_SPI_DC_PIN,
                  LCD_SPI_CLOCK_HZ / 1000000);
    spi_bus_config_t buscfg = {};
    buscfg.sclk_io_num = LCD_SPI_CLK_PIN;
    buscfg.mosi_io_num = LCD_SPI_MOSI_PIN;
    buscfg.miso_io_num = -1;
    buscfg.quadwp_io_num = -1;
    buscfg.quadhd_io_num = -1;
    buscfg.max_transfer_sz = (int)(kBufPixels * sizeof(lv_color_t));
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_handle_t io_handle = nullptr;
    esp_lcd_panel_io_spi_config_t io_config = {};
    io_config.dc_gpio_num = LCD_SPI_DC_PIN;
    io_config.cs_gpio_num = LCD_SPI_CS_PIN;
    io_config.pclk_hz = LCD_SPI_CLOCK_HZ;
    io_config.lcd_cmd_bits = 8;
    io_config.lcd_param_bits = 8;
    io_config.spi_mode = 0;
    io_config.trans_queue_depth = 10;
    io_config.on_color_trans_done = onColorTransDone;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_config, &io_handle));

    esp_lcd_panel_dev_config_t panel_config = {};
    panel_config.reset_gpio_num = LCD_SPI_RST_PIN;
    panel_config.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
    panel_config.bits_per_pixel = 16;
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io_handle, &panel_config, &s_panel_handle));

    ESP_ERROR_CHECK(esp_lcd_panel_reset(s_panel_handle));
    ESP_ERROR_CHECK(esp_lcd_panel_init(s_panel_handle));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(s_panel_handle, true));
    applyLandscapeRotation(s_rotate_180);
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(s_panel_handle, true));
    Serial.printf("[Display] ST7789T3 SPI panel initialized (%dx%d, USB-%s).\n",
                  SCREEN_WIDTH, SCREEN_HEIGHT, s_rotate_180 ? "RIGHT" : "LEFT");

    // 4. Turn backlight on
    setDisplayBrightness(LCD_BL_DEFAULT_PCT);
    Serial.printf("[Display] Backlight ON (%u%%).\n", s_brightness_pct);

    // 5. Initialize CST816D touch controller + QMI8658C motion-lock IMU
    s_touch_online = cst816dTouchInit();
    imuInit();

    // 6. Initialize LVGL and DMA draw buffers
    lv_init();
    s_buf1 = (lv_color_t*)heap_caps_malloc(kBufPixels * sizeof(lv_color_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    s_buf2 = (lv_color_t*)heap_caps_malloc(kBufPixels * sizeof(lv_color_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!s_buf1 || !s_buf2) {
        Serial.println("[Display] FATAL: Failed to allocate DMA draw buffers!");
        abort();
    }
    lv_disp_draw_buf_init(&s_draw_buf, s_buf1, s_buf2, kBufPixels);

    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = SCREEN_WIDTH;
    disp_drv.ver_res = SCREEN_HEIGHT;
    disp_drv.flush_cb = my_disp_flush;
    disp_drv.draw_buf = &s_draw_buf;
    s_lvgl_disp_drv = &disp_drv;
    lv_disp_drv_register(&disp_drv);

    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = my_touchpad_read;
    lv_indev_drv_register(&indev_drv);

    g_last_touch_ms = millis();
    Serial.printf("[Mem] Free internal: %u B, Free PSRAM: %u B\n",
                  heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                  heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    Serial.printf("[Display] Waveshare 2.0\" Landscape LCD & Touch ready with LVGL (%dx%d, USB-%s).\n",
                  SCREEN_WIDTH, SCREEN_HEIGHT, s_rotate_180 ? "RIGHT" : "LEFT");
}
