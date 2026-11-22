#pragma once
#include <Arduino.h>

// ============================================================================
// SeeedStudio reTerminal Sticky (SKU 100056818) Hardware Pinout
// MCU: ESP32-S3R8 (Dual-core 240MHz, 8MB OPI PSRAM, 32MB QSPI Flash)
// ============================================================================

// 3.97-inch Black & White ePaper Display (800x480 native, 480x800 portrait)
constexpr int PIN_EPD_SCK   = 13;
constexpr int PIN_EPD_MOSI  = 14;
constexpr int PIN_EPD_CS    = 15;
constexpr int PIN_EPD_DC    = 16;
constexpr int PIN_EPD_RST   = 17;
constexpr int PIN_EPD_BUSY  = 18;
constexpr int PIN_EPD_EN    = 47; // Power gate: LOW before deep sleep

// Portrait logical canvas geometry
constexpr int16_t EPD_WIDTH  = 480;
constexpr int16_t EPD_HEIGHT = 800;

// GT911 Capacitive Touch Controller (I2C0, auto-detects 0x5D / 0x14)
constexpr int PIN_TOUCH_SCL = 2;
constexpr int PIN_TOUCH_SDA = 3;
constexpr int PIN_TOUCH_INT = 21; // Touch interrupt / address strap
constexpr int PIN_TOUCH_RST = 41; // Touch hardware reset
constexpr int PIN_TOUCH_EN  = 42; // Active HIGH touch controller power rail!
constexpr uint8_t GT911_ADDR_PRIMARY   = 0x5D;
constexpr uint8_t GT911_ADDR_SECONDARY = 0x14;

// Onboard System Bus: BQ27220 Fuel Gauge, SHT40, LSM6DS3TR-C (I2C1)
constexpr int PIN_SYS_SCL   = 0;
constexpr int PIN_SYS_SDA   = 1;
constexpr uint8_t BQ27220_ADDR = 0x55;

// Side Tactile Buttons (Active LOW with internal pull-ups)
constexpr int PIN_KEY_WAKE  = 4;  // Top button: Always Wake / Sleep (2s long press, EXT0)
constexpr int PIN_KEY_UP    = 5;  // Volume Up: Room Brightness + (when a room is selected)
constexpr int PIN_KEY_DOWN  = 6;  // Volume Down: Room Brightness - (when a room is selected)

// Subtle Tactile Click Buzzer (LEDC PWM)
constexpr int PIN_BUZZER    = 48;

// MicroSD Card (shares SPI2 clock/MOSI with ePaper — keep deselected!)
constexpr int PIN_SD_CS     = 8;
constexpr int PIN_SD_EN     = 10;
constexpr int PIN_SD_DET    = 11;
constexpr int PIN_SD_MISO   = 12;
