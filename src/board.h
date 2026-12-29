// Pins for the Waveshare ESP32-S3-LCD-1.3, plus the parts Level Head adds.
// CHECKED: from Waveshare's schematic text or other firmware for this board.
// CHOICE:  a header pin picked for Level Head. Change it if you wire it differently.
#pragma once

// Screen, ST7789V2 240x240 (CHECKED)
#define PIN_LCD_SCLK 40
#define PIN_LCD_MOSI 41
#define PIN_LCD_CS 39
#define PIN_LCD_DC 38
#define PIN_LCD_RST 42
#define PIN_LCD_BL 20

// Half turn, so the picture is upright with this edge up (from trying a real board)
#define PANEL_QUARTER_TURNS 2

// Built-in motion sensor, QMI8658 (CHECKED)
#define PIN_IMU_SDA 47
#define PIN_IMU_SCL 48
#define IMU_ADDR 0x6B
#define IMU_ADDR_ALT 0x6A

// Distance sensor, VL53L1X on its own I2C bus (CHOICE)
#define PIN_TOF_SDA 1
#define PIN_TOF_SCL 2

// Buttons (CHOICE). Either a countersunk screw wired to the pin and sensed by
// touch, or a push button from the pin to GND; pick which in the phone app.
// IO3 is skipped on purpose: the chip reads it at power-up.
#define PIN_BTN_A 4
#define PIN_BTN_B 5
#define PIN_BOOT 0  // the board's own BOOT button, always works as button A

// Where the web flasher and update files are published (GitHub Pages)
#define UPDATE_BASE "https://snydergj.github.io/level-head/firmware/"
