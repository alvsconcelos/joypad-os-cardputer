// display_st7789_esp32.h - ST7789 TFT status display backend (Cardputer)

#ifndef DISPLAY_ST7789_ESP32_H
#define DISPLAY_ST7789_ESP32_H

#include <stdint.h>

// Initialize the ST7789 panel and start the background flush task.
// Renders the shared 1bpp display service framebuffer in the foreground
// color over black.
void display_st7789_init(void);

// Set the foreground color used when rendering framebuffer pixels
// (e.g. the current USB output mode color).
void display_st7789_set_fg_color(uint8_t r, uint8_t g, uint8_t b);

// Set backlight brightness (0-100%). Used for the brightness setting and
// idle dimming; cheap to call repeatedly (no-op when unchanged).
void display_st7789_set_backlight(uint8_t pct);

#endif // DISPLAY_ST7789_ESP32_H
