// keyboard_cardputer.c - M5Stack Cardputer 56-key matrix keyboard driver
//
// The Cardputer keyboard is an 8x7 electrical matrix: a 74HC138 demux drives
// 8 row-select lines from 3 GPIOs (8/9/11), and 7 column GPIOs (13/15/3/4/5/
// 6/7, pulled up, active low) are read back. The electrical (row, col) pair
// maps to a 4x14 physical key layout, mirroring the scan scheme of the
// official M5Cardputer library (utility/Keyboard/KeyboardReader/IOMatrix).
//
// Scanning is polled from the main loop (throttled to ~100Hz) with a 20ms
// debounce; press/release edges are reported through a callback.

#include "keyboard_cardputer.h"

#ifdef BOARD_CARDPUTER

#include "platform/platform.h"
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include <stdio.h>
#include <string.h>

// Matrix GPIOs
static const gpio_num_t output_pins[3] = { GPIO_NUM_8, GPIO_NUM_9, GPIO_NUM_11 };
static const gpio_num_t input_pins[7]  = { GPIO_NUM_13, GPIO_NUM_15, GPIO_NUM_3,
                                           GPIO_NUM_4,  GPIO_NUM_5,  GPIO_NUM_6,
                                           GPIO_NUM_7 };

#define SCAN_INTERVAL_MS 10
#define DEBOUNCE_MS      20

// Physical layout: 4 rows x 14 columns, unshifted values.
// (Same layout as _key_value_map in the M5Cardputer library.)
static const uint8_t key_map[4][14] = {
    { '`', '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', KB_KEY_BACKSPACE },
    { KB_KEY_TAB, 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\\' },
    { KB_KEY_FN, KB_KEY_SHIFT, 'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', KB_KEY_ENTER },
    { KB_KEY_CTRL, KB_KEY_OPT, KB_KEY_ALT, 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/', ' ' },
};

// Electrical column bit j -> physical X pair: select values 4-7 hit the even
// column (x_1), select values 0-3 the odd column (x_2).
// (X_map_chart in the M5Cardputer library.)
static const uint8_t x_map[7][2] = {
    { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 8, 9 }, { 10, 11 }, { 12, 13 }
};

// 56 keys as a bitmask indexed by physical (y * 14 + x)
static uint64_t raw_state = 0;       // latest scan
static uint64_t stable_state = 0;    // debounced + reported
static uint32_t raw_change_ms = 0;   // when raw_state last changed
static uint32_t last_scan_ms = 0;
static keyboard_key_callback_t key_callback = NULL;

static uint64_t scan_matrix(void)
{
    uint64_t state = 0;

    for (int sel = 0; sel < 8; sel++) {
        gpio_set_level(output_pins[0], (sel >> 0) & 1);
        gpio_set_level(output_pins[1], (sel >> 1) & 1);
        gpio_set_level(output_pins[2], (sel >> 2) & 1);
        esp_rom_delay_us(5);  // let the demux + pullups settle

        for (int j = 0; j < 7; j++) {
            if (gpio_get_level(input_pins[j]) == 0) {  // active low
                int x = (sel > 3) ? x_map[j][0] : x_map[j][1];
                int y = 3 - ((sel > 3) ? (sel - 4) : sel);
                state |= 1ULL << (y * 14 + x);
            }
        }
    }

    return state;
}

void keyboard_cardputer_init(void)
{
    uint64_t out_mask = 0, in_mask = 0;
    for (int i = 0; i < 3; i++) out_mask |= 1ULL << output_pins[i];
    for (int i = 0; i < 7; i++) in_mask  |= 1ULL << input_pins[i];

    gpio_config_t out_cfg = {
        .pin_bit_mask = out_mask,
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&out_cfg);

    gpio_config_t in_cfg = {
        .pin_bit_mask = in_mask,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&in_cfg);

    gpio_set_level(output_pins[0], 0);
    gpio_set_level(output_pins[1], 0);
    gpio_set_level(output_pins[2], 0);

    printf("[keyboard] Cardputer matrix initialized (8x7, select 8/9/11)\n");
}

void keyboard_cardputer_set_callback(keyboard_key_callback_t cb)
{
    key_callback = cb;
}

bool keyboard_cardputer_key_down(uint8_t key)
{
    for (int y = 0; y < 4; y++) {
        for (int x = 0; x < 14; x++) {
            if (key_map[y][x] == key) {
                return (stable_state >> (y * 14 + x)) & 1;
            }
        }
    }
    return false;
}

void keyboard_cardputer_task(void)
{
    uint32_t now = platform_time_ms();
    if (now - last_scan_ms < SCAN_INTERVAL_MS) return;
    last_scan_ms = now;

    uint64_t state = scan_matrix();
    if (state != raw_state) {
        raw_state = state;
        raw_change_ms = now;
        return;
    }

    // Raw state stable — report edges once past the debounce window
    if (now - raw_change_ms < DEBOUNCE_MS) return;
    if (raw_state == stable_state) return;

    uint64_t changed = raw_state ^ stable_state;
    stable_state = raw_state;

    if (!key_callback) return;
    for (int idx = 0; idx < 56; idx++) {
        if (changed & (1ULL << idx)) {
            uint8_t key = key_map[idx / 14][idx % 14];
            key_callback(key, (stable_state >> idx) & 1);
        }
    }
}

#else // !BOARD_CARDPUTER

void keyboard_cardputer_init(void) {}
void keyboard_cardputer_task(void) {}
void keyboard_cardputer_set_callback(keyboard_key_callback_t cb) { (void)cb; }
bool keyboard_cardputer_key_down(uint8_t key) { (void)key; return false; }

#endif // BOARD_CARDPUTER
