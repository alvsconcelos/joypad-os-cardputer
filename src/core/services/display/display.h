// display.h - OLED Display Driver
// SPDX-License-Identifier: Apache-2.0
// Copyright 2024 Robert Dale Smith
//
// SH1106/SH1107 128x64 OLED display driver.
// Supports SPI (MacroPad) and I2C (FeatherWing) transports.

#ifndef DISPLAY_H
#define DISPLAY_H

#include <stdint.h>
#include <stdbool.h>

// Display dimensions (overridable per board, e.g. 240x135 Cardputer ST7789)
#ifndef DISPLAY_WIDTH
#define DISPLAY_WIDTH  128
#endif
#ifndef DISPLAY_HEIGHT
#define DISPLAY_HEIGHT 64
#endif

// Framebuffer page rows (8 pixels per page, rounded up for non-multiple-of-8 heights)
#define DISPLAY_PAGES ((DISPLAY_HEIGHT + 7) / 8)

// SPI display pin configuration (SH1106, MacroPad)
typedef struct {
    uint8_t spi_inst;   // SPI instance (0 or 1)
    uint8_t pin_sck;    // SPI clock
    uint8_t pin_mosi;   // SPI data out
    uint8_t pin_cs;     // Chip select
    uint8_t pin_dc;     // Data/Command
    uint8_t pin_rst;    // Reset
} display_config_t;

// I2C display configuration (SH1107, FeatherWing)
typedef struct {
    uint8_t i2c_inst;   // I2C instance (0 or 1)
    uint8_t pin_sda;    // I2C data
    uint8_t pin_scl;    // I2C clock
    uint8_t addr;       // I2C address (typically 0x3C)
} display_i2c_config_t;

// Initialize display over SPI (SH1106)
void display_init(const display_config_t* config);

// Initialize display over I2C (SH1107)
void display_init_i2c(const display_i2c_config_t* config);

// Initialize display over I2C (SSD1306)
void display_init_ssd1306_i2c(const display_i2c_config_t* config);

// Clear display
void display_clear(void);

// Update display (send framebuffer to OLED)
void display_update(void);

// Set pixel at x,y (0=off, 1=on). Coords are int16_t so a higher-resolution
// backend (e.g. the AMOLED eyes canvas) can address beyond 255; the 128x64
// OLED backend simply bounds-checks against its own dimensions.
void display_pixel(int16_t x, int16_t y, bool on);

// Select the color class subsequent display_pixel(on=true) writes use.
// Color backends (AMOLED face canvas) map classes to real colors; mono
// backends ignore this entirely. Class 1 = main, 2 = accent (e.g. red mouth).
void display_set_color(uint8_t color_index);

// Draw text at position (using built-in 6x8 font)
void display_text(uint8_t x, uint8_t y, const char* text);

// Draw large text (12x16 font, for mode display)
void display_text_large(uint8_t x, uint8_t y, const char* text);

// Draw text with an integer scale factor of the 6x8 font
// (scale 1 = 6x8, 2 = 12x16, 3 = 18x24, ...)
void display_text_scaled(uint8_t x, uint8_t y, const char* text, uint8_t scale);

// Draw horizontal line
void display_hline(uint8_t x, uint8_t y, uint8_t w);

// Draw vertical line
void display_vline(uint8_t x, uint8_t y, uint8_t h);

// Draw rectangle outline
void display_rect(uint8_t x, uint8_t y, uint8_t w, uint8_t h);

// Draw filled rectangle
void display_fill_rect(uint8_t x, uint8_t y, uint8_t w, uint8_t h, bool on);

// Draw progress bar (for rumble visualization)
void display_progress_bar(uint8_t x, uint8_t y, uint8_t w, uint8_t h, uint8_t percent);

// Draw circle outline (Bresenham midpoint algorithm)
void display_circle(uint8_t cx, uint8_t cy, uint8_t r, bool on);

// Draw filled circle
void display_fill_circle(uint8_t cx, uint8_t cy, uint8_t r, bool on);

// Blit a 1-bit bitmap (column-major, LSB=top, like framebuffer page format)
void display_bitmap(uint8_t x, uint8_t y, const uint8_t* bitmap, uint8_t w, uint8_t h);

// Check if display is initialized
bool display_is_initialized(void);

// Async display mode (the default): display_update() marks dirty and returns
// immediately; the platform main loop pumps the transfer via display_task().
// display_set_async(false) restores synchronous display_update() for a caller
// that must have painted before continuing.
void display_set_async(bool async);
void display_flush(void);
bool display_is_dirty(void);

// External panel backend support (e.g. ST7789 on Cardputer): the backend
// reads the 1bpp framebuffer directly and does its own flushing.
// display_init_external() marks the display initialized in async mode
// without an SH110x transport; display_take_dirty() atomically consumes
// the dirty flag; display_get_framebuffer() exposes the raw framebuffer
// (DISPLAY_PAGES rows of DISPLAY_WIDTH column bytes, LSB = top pixel).
void display_init_external(void);
bool display_take_dirty(void);
const uint8_t* display_get_framebuffer(void);

// Frame-complete listener for external backends: called from display_update()
// in async mode, i.e. exactly when the app finished drawing a frame. Backends
// snapshot the framebuffer here so their flush task never renders a frame
// that is still being drawn (prevents tearing/flicker).
void display_set_frame_listener(void (*listener)(const uint8_t* fb));

// Pump one page of any pending incremental flush. Each display-using app
// calls this once per app_task() iteration, inside its OLED guard — NOT the
// platform main loops: an unconditional call there anchors the display
// service in every target and stops the linker dead-stripping it, which
// overflowed RAM on universal_pico_w (display.c compiled but unused).
void display_task(void);

// Incremental flush: send ONE page per call instead of the whole frame.
// Returns true while a flush is in progress (more pages remain), false
// when nothing to send. Lets a single-core app spread the flush work
// across many main-loop iterations so no single iteration blocks for
// the full ~57ms it takes to push 1KB over 400kHz I2C.
bool display_flush_step(void);

// Invert display colors
void display_invert(bool invert);

// Set display contrast (0-255)
void display_set_contrast(uint8_t contrast);

// ============================================================================
// MARQUEE (scrolling text)
// ============================================================================

// Add text to the marquee scroll buffer
void display_marquee_add(const char* text);

// Update marquee animation (call periodically, returns true if display needs update)
bool display_marquee_tick(void);

// Render marquee at specified y position
void display_marquee_render(uint8_t y);

// Clear the marquee buffer
void display_marquee_clear(void);

#endif // DISPLAY_H
