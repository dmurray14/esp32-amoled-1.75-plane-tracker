#ifndef PIN_CONFIG_H
#define PIN_CONFIG_H

// ============================================
// Waveshare ESP32-S3-Touch-AMOLED-1.75
// Pin Configuration
// ============================================

// --- AMOLED Display (CO5300 via QSPI) ---
#define LCD_CS      12
#define LCD_SCLK    38
#define LCD_DATA0   4
#define LCD_DATA1   5
#define LCD_DATA2   6
#define LCD_DATA3   7
#define LCD_RST     39

#define LCD_H_RES   466
#define LCD_V_RES   466
#define LCD_BPP     16
#define LCD_X_OFFSET 6     // CO5300 panel column offset on this board

// --- Shared I2C bus (touch + IMU + PMIC + RTC) ---
#define IIC_SDA     15
#define IIC_SCL     14

// --- Touch (CST9217 / CST92xx via I2C) ---
#define TOUCH_ADDR  0x5A
#define TOUCH_INT   11
#define TOUCH_RST   40

#endif
