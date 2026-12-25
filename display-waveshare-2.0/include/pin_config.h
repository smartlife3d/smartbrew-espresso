#pragma once

// =============================================================================
// Waveshare ESP32-S3-Touch-LCD-2 (SKU: 29667) Pin Configurations
// Verified from official ESP32-S3-Touch-LCD-2-SchDoc.pdf
// Board: ESP32-S3R8 + 2.0-inch ST7789T3 (240x320 IPS SPI) + CST816D Touch
// =============================================================================

// Display (4-wire Hardware SPI via SPI2_HOST)
#define LCD_SPI_MOSI_PIN    38
#define LCD_SPI_CLK_PIN     39
#define LCD_SPI_CS_PIN      45
#define LCD_SPI_DC_PIN      42
#define LCD_SPI_RST_PIN     -1   // R16 is NC to GPIO 0 on schematic; uses RC power-on + SWRESET
#define LCD_SPI_CLOCK_HZ    (40 * 1000 * 1000)

// Backlight PWM (LEDC, active HIGH via SS8050 NPN T1)
#define LCD_BL_PIN          1
#define LCD_BL_PWM_FREQ_HZ  20000
#define LCD_BL_PWM_RES_BITS 10
#define LCD_BL_DEFAULT_PCT  80

// I2C Bus (Shared: CST816D Touch, QMI8658 IMU)
#define I2C_SDA_PIN         48
#define I2C_SCL_PIN         47
#define I2C_FREQ_HZ         100000

// Capacitive Touch (CST816D over I2C)
#define TOUCH_I2C_ADDR      0x15
#define TOUCH_INT_PIN       46

// Native panel portrait dimensions (before landscape MADCTL swap_xy)
#define LCD_NATIVE_WIDTH    240
#define LCD_NATIVE_HEIGHT   320

// Active landscape display dimensions
// DISPLAY_ROTATE_180 = 0 -> USB-C on LEFT  (default)
// DISPLAY_ROTATE_180 = 1 -> USB-C on RIGHT
#define SCREEN_WIDTH        320
#define SCREEN_HEIGHT       240
#define DISPLAY_ROTATE_180  0
