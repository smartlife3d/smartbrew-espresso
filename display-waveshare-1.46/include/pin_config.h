#pragma once

// =============================================================================
// Waveshare ESP32-S3-Touch-LCD-1.46 (SKU: 29565) Pin Configurations
// Board: ESP32-S3R8 + 1.46-inch SPD2010 (412x412 round QSPI) + SPD2010 Touch
// =============================================================================

// Display (Hardware QSPI Mode via SPI2_HOST)
#define LCD_QSPI_CS_PIN     21
#define LCD_QSPI_CLK_PIN    40
#define LCD_QSPI_D0_PIN     46
#define LCD_QSPI_D1_PIN     45
#define LCD_QSPI_D2_PIN     42
#define LCD_QSPI_D3_PIN     41
#define LCD_TE_PIN          18
#define LCD_BL_PIN          5

// Backlight PWM (LEDC)
#define LCD_BL_PWM_FREQ_HZ  20000
#define LCD_BL_PWM_RES_BITS 10
#define LCD_BL_DEFAULT_PCT  80

// I2C Bus (Shared: TCA9554 IO Expander, SPD2010 Touch, QMI8658 IMU, PCF85063 RTC)
#define I2C_SDA_PIN         11
#define I2C_SCL_PIN         10
#define I2C_FREQ_HZ         400000

// TCA9554 IO Expander (I2C 0x20)
// Note: Waveshare EXIO_PIN1 maps to bit 0 (P0), EXIO_PIN2 maps to bit 1 (P1).
#define TCA9554_I2C_ADDR      0x20
#define TCA9554_TOUCH_RST_PIN 0  // P0 (EXIO_PIN1): SPD2010 Touch Reset
#define TCA9554_LCD_RST_PIN   1  // P1 (EXIO_PIN2): SPD2010 LCD Reset

// Touch (I2C, integrated in SPD2010)
#define TOUCH_I2C_ADDR      0x53
#define TOUCH_INT_PIN       4

// Power Latch & User/PWR Button (no AXP2101 PMIC on this board)
#define PWR_KEY_PIN         6   // INPUT, active LOW when pressed
#define PWR_HOLD_PIN        7   // OUTPUT, HIGH latches battery power

// Speaker (PCM5101A I2S DAC — 3-wire Philips I2S, no MCLK needed)
#define I2S_BCLK_PIN        48
#define I2S_LRC_PIN         38
#define I2S_DOUT_PIN        47

// Native round display dimensions (mounted inverted with USB-C at top / 12 o'clock)
#define SCREEN_WIDTH        412
#define SCREEN_HEIGHT       412
#define DISPLAY_ROTATE_180  1
