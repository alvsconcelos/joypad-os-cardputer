// display_st7789_esp32.c - ST7789 TFT backend for the display service (Cardputer)
//
// The M5Stack Cardputer has a 1.14" ST7789V2 240x135 TFT on SPI. Instead of a
// full color UI, this backend reuses the shared monochrome display service
// (src/core/services/display/display.c) at native 240x135 resolution: the app
// draws into the 1bpp framebuffer with the usual primitives, and a low-priority
// FreeRTOS task expands dirty frames to RGB565 (fg color over black) and pushes
// them to the panel via esp_lcd with DMA.
//
// Panel parameters mirror M5GFX board_M5Cardputer: native 135x240 with
// offset 52/40, color inversion on, rotated to 240x135 landscape, SPI @ 40MHz.

#include "core/services/display/display.h"
#include "display_st7789_esp32.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_ops.h"
#include <stdio.h>
#include <string.h>

// Cardputer LCD pins
#define LCD_PIN_SCK   36
#define LCD_PIN_MOSI  35
#define LCD_PIN_CS    37
#define LCD_PIN_DC    34
#define LCD_PIN_RST   33
#define LCD_PIN_BL    38

#define LCD_SPI_HOST      SPI3_HOST
#define LCD_PIXEL_CLK_HZ  (40 * 1000 * 1000)

// Panel is native 135x240 (portrait); we render 240x135 landscape via swap_xy.
// Gaps are the panel RAM offsets after rotation (M5GFX: offset_x=52, offset_y=40).
#define LCD_GAP_X  40
#define LCD_GAP_Y  52

#define DISPLAY_TASK_STACK_SIZE   3072
#define DISPLAY_TASK_PRIORITY     2     // Low priority
#define DISPLAY_FLUSH_INTERVAL_MS 50    // 20fps

static esp_lcd_panel_handle_t panel = NULL;
static volatile uint16_t fg_color565 = 0xFFFF;  // white until the app sets a mode color

// Two alternating scanline buffers: with trans_queue_depth=1, queueing line N+1
// blocks until line N's DMA finished, so the buffer being refilled is never the
// one still in flight.
static uint16_t line_buf[2][DISPLAY_WIDTH];

// Frame snapshot: the display service calls st7789_on_frame() when the app
// finished drawing (display_update), and we copy the completed frame under a
// spinlock. The flush task renders only from this snapshot, so it never sees
// a half-drawn framebuffer (no tearing/flicker), and skips frames whose
// content didn't change.
#define FB_BYTES (DISPLAY_PAGES * DISPLAY_WIDTH)
static uint8_t frame_snapshot[FB_BYTES];
static uint8_t frame_shown[FB_BYTES];
static volatile bool frame_pending = false;
static volatile bool force_repaint = true;   // first frame + color changes
static portMUX_TYPE frame_mux = portMUX_INITIALIZER_UNLOCKED;

static void st7789_on_frame(const uint8_t* fb)
{
    taskENTER_CRITICAL(&frame_mux);
    memcpy(frame_snapshot, fb, FB_BYTES);
    frame_pending = true;
    taskEXIT_CRITICAL(&frame_mux);
}

static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    uint16_t c = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
    // esp_lcd sends 16-bit pixels as-is; ST7789 expects big-endian
    return (uint16_t)((c >> 8) | (c << 8));
}

static bool backlight_ready = false;
static uint8_t backlight_pct = 255;  // invalid sentinel forces first update

void display_st7789_set_backlight(uint8_t pct)
{
    if (pct > 100) pct = 100;
    if (!backlight_ready || pct == backlight_pct) return;
    backlight_pct = pct;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, ((uint32_t)pct * 255) / 100);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

void display_st7789_set_fg_color(uint8_t r, uint8_t g, uint8_t b)
{
    // Avoid pure black foreground (invisible on black background)
    if (r == 0 && g == 0 && b == 0) {
        r = g = b = 255;
    }
    uint16_t c = rgb565(r, g, b);
    if (c != fg_color565) {
        fg_color565 = c;
        force_repaint = true;  // same content, new color — repaint anyway
        display_update();
    }
}

// Expand the 1bpp snapshot to RGB565 one scanline at a time and push it.
static void st7789_render_frame(const uint8_t* fb)
{
    uint16_t fg = fg_color565;

    for (int y = 0; y < DISPLAY_HEIGHT; y++) {
        const uint8_t* row = fb + (y / 8) * DISPLAY_WIDTH;
        uint8_t bit = 1 << (y & 7);
        uint16_t* buf = line_buf[y & 1];
        for (int x = 0; x < DISPLAY_WIDTH; x++) {
            buf[x] = (row[x] & bit) ? fg : 0x0000;
        }
        esp_lcd_panel_draw_bitmap(panel, 0, y, DISPLAY_WIDTH, y + 1, buf);
    }
}

static void display_task_fn(void *arg)
{
    (void)arg;
    static uint8_t render_buf[FB_BYTES];  // task-local stable copy

    while (1) {
        if (frame_pending) {
            taskENTER_CRITICAL(&frame_mux);
            frame_pending = false;
            memcpy(render_buf, frame_snapshot, FB_BYTES);
            taskEXIT_CRITICAL(&frame_mux);

            // Only touch the panel when pixels (or the fg color) changed —
            // identical frames would be invisible anyway, skipping them
            // keeps the SPI bus idle and rules out any flicker source.
            if (force_repaint || memcmp(render_buf, frame_shown, FB_BYTES) != 0) {
                force_repaint = false;
                st7789_render_frame(render_buf);
                memcpy(frame_shown, render_buf, FB_BYTES);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(DISPLAY_FLUSH_INTERVAL_MS));
    }
}

void display_st7789_init(void)
{
    // SPI bus
    spi_bus_config_t bus_cfg = {
        .sclk_io_num = LCD_PIN_SCK,
        .mosi_io_num = LCD_PIN_MOSI,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = DISPLAY_WIDTH * sizeof(uint16_t),
    };
    esp_err_t err = spi_bus_initialize(LCD_SPI_HOST, &bus_cfg, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) {
        printf("[display] SPI bus init failed: %d\n", err);
        return;
    }

    // Panel IO
    esp_lcd_panel_io_handle_t io = NULL;
    esp_lcd_panel_io_spi_config_t io_cfg = {
        .dc_gpio_num = LCD_PIN_DC,
        .cs_gpio_num = LCD_PIN_CS,
        .pclk_hz = LCD_PIXEL_CLK_HZ,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 1,  // see line_buf ping-pong comment
    };
    err = esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_SPI_HOST, &io_cfg, &io);
    if (err != ESP_OK) {
        printf("[display] LCD panel IO init failed: %d\n", err);
        return;
    }

    // ST7789 panel
    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = LCD_PIN_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    err = esp_lcd_new_panel_st7789(io, &panel_cfg, &panel);
    if (err != ESP_OK) {
        printf("[display] ST7789 panel init failed: %d\n", err);
        panel = NULL;
        return;
    }

    esp_lcd_panel_reset(panel);
    esp_lcd_panel_init(panel);
    esp_lcd_panel_invert_color(panel, true);
    // 240x135 landscape: swap axes + mirror, RAM gaps per M5GFX Cardputer config.
    // Mirror flags verified on hardware — (false,true) rendered 180° flipped.
    esp_lcd_panel_swap_xy(panel, true);
    esp_lcd_panel_mirror(panel, true, false);
    esp_lcd_panel_set_gap(panel, LCD_GAP_X, LCD_GAP_Y);
    esp_lcd_panel_disp_on_off(panel, true);

    // Backlight via LEDC PWM (adjustable brightness + idle dimming)
    ledc_timer_config_t bl_timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_8_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ledc_timer_config(&bl_timer);
    ledc_channel_config_t bl_chan = {
        .gpio_num = LCD_PIN_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 255,
        .hpoint = 0,
    };
    ledc_channel_config(&bl_chan);
    backlight_ready = true;

    // Hook into the shared display service: mark initialized (async mode),
    // register the frame-complete snapshot hook and start the flush task.
    display_init_external();
    display_set_frame_listener(st7789_on_frame);
    display_update();  // paint the initial (cleared) frame
    xTaskCreate(display_task_fn, "display", DISPLAY_TASK_STACK_SIZE,
                NULL, DISPLAY_TASK_PRIORITY, NULL);

    printf("[display] ST7789 240x135 initialized (Cardputer)\n");
}
