// app.c - BT2USB App Entry Point
// Bluetooth to USB HID gamepad adapter for Pico W
//
// Uses Pico W's built-in CYW43 Bluetooth to receive controllers,
// outputs as USB HID device.

#include "app.h"
#include "core/router/router.h"
#include "core/services/players/manager.h"
#include "core/services/players/feedback.h"
#include "core/services/button/button.h"
#include "core/input_interface.h"
#include "core/output_interface.h"
#include "usb/usbd/usbd.h"
#include "bt/transport/bt_transport.h"
#include "bt/btstack/btstack_host.h"
#include "core/services/leds/leds.h"

#include "tusb.h"
#include "platform/platform.h"
#include <stdio.h>
#include <string.h>

#ifdef BTSTACK_USE_ESP32
#include "driver/gpio.h"
extern const bt_transport_t bt_transport_esp32;
// Status LED GPIO — board-specific defaults
// Feather ESP32-S3: GPIO 13 (red LED, active high). GPIO 21 is NeoPixel power!
// Seeed XIAO ESP32-S3: GPIO 21 (active low)
// Cardputer: no plain LED GPIO — GPIO 21 is the SK6812 data pin, status goes
// through the NeoPixel (ws2812_esp32.c) and the ST7789 display instead.
#ifndef BOARD_CARDPUTER
#ifndef STATUS_LED_GPIO
  #ifdef BOARD_FEATHER_ESP32S3
    #define STATUS_LED_GPIO 13
  #else
    #define STATUS_LED_GPIO 21
  #endif
#endif
#ifndef STATUS_LED_ACTIVE_LOW
  #ifdef BOARD_FEATHER_ESP32S3
    #define STATUS_LED_ACTIVE_LOW 0
  #else
    #define STATUS_LED_ACTIVE_LOW 1
  #endif
#endif
#endif // !BOARD_CARDPUTER
#ifdef STATUS_DISPLAY
#include "core/services/display/display.h"
#include "core/services/display/menu.h"
#include "core/input_event.h"
#include "core/buttons.h"
#include "display_st7789_esp32.h"
#endif
#ifdef BOARD_CARDPUTER
#include "keyboard_cardputer.h"
#include "speaker_cardputer.h"
#include "esp_system.h"
#include "core/services/profiles/profile.h"
#include "core/services/storage/flash.h"
#include "profiles.h"
extern void battery_adc_init(void);
#endif
#elif defined(BTSTACK_USE_NRF)
extern const bt_transport_t bt_transport_nrf;
// nRF: LED status handled by ws2812_nrf.c (RGB LEDs driven via neopixel API)
#ifdef OLED_I2C_DISPLAY
#include "core/services/display/display.h"
#include "core/input_event.h"
#include "core/buttons.h"
#endif
#else
#include "pico/cyw43_arch.h"
extern const bt_transport_t bt_transport_cyw43;
#endif

// ============================================================================
// USB BUS SUSPEND / RESUME
// ============================================================================
// When the USB host (e.g. PS3) enters sleep, the bus suspends (no SOF >3 ms).
// We drop the active BT link so the bridged controller (e.g. DS4) auto-sleeps
// instead of staying powered forever — the PS3 keeps VBUS hot during sleep so
// nothing else would tell the controller to power down. On resume, the existing
// scan loop reconnects when the controller advertises again.

static volatile bool usb_bus_suspended = false;
static bool          usb_bus_suspended_seen = false;   // mirror for edge detect

void tud_suspend_cb(bool remote_wakeup_en)
{
    (void)remote_wakeup_en;
    usb_bus_suspended = true;
}

void tud_resume_cb(void)
{
    usb_bus_suspended = false;
}

// Called from app_task; performs the actual BT disconnect on a suspend edge so
// btstack APIs run from the main-loop context they expect (not the USB IRQ).
static void usb_suspend_check(void)
{
    bool now = usb_bus_suspended;
    if (now == usb_bus_suspended_seen) return;
    usb_bus_suspended_seen = now;
    if (now) {
        printf("[app:bt2usb] USB bus suspended -> disconnecting BT to let controller sleep\n");
        btstack_host_disconnect_all_devices();
    } else {
        printf("[app:bt2usb] USB bus resumed -> scan/reconnect will pick the controller back up when it advertises\n");
    }
}

// PS3 "Turn off controller" override. The PS3 fires this when the user
// selects Settings -> Accessory Settings -> Turn off controller while we
// are in PS3 output mode. The wired DS3 surface can't actually disappear
// (we stay plugged in), so propagate the intent to the BT side -- a real
// DS4/DS3 bridged over Bluetooth loses its host and auto-sleeps within a
// minute. User presses the controller's PS button to wake + re-pair.
void app_on_console_shutdown(void)
{
    printf("[app:bt2usb] Console shutdown -> disconnecting bridged BT controller\n");
    btstack_host_disconnect_all_devices();
}

// ============================================================================
// LED STATUS
// ============================================================================

static uint32_t led_last_toggle = 0;
static bool led_state = false;

// Update LED based on connection status
// - Blink (0.8s): No device connected (scanning, connecting, or idle)
// - Solid on: Device connected
static void platform_led_set(bool on)
{
#if defined(BTSTACK_USE_ESP32) && defined(BOARD_CARDPUTER)
    // No-op: status shown via NeoPixel (ws2812_esp32.c) and ST7789 display
    (void)on;
#elif defined(BTSTACK_USE_ESP32)
    gpio_set_level(STATUS_LED_GPIO, (on ^ STATUS_LED_ACTIVE_LOW) ? 1 : 0);
#elif defined(BTSTACK_USE_NRF)
    // No-op: RGB LEDs driven by ws2812_nrf.c via neopixel_task()
    (void)on;
#else
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on ? 1 : 0);
#endif
}

static void led_status_update(void)
{
    uint32_t now = platform_time_ms();

    // Actively scanning (button press / pairing window): FAST blink so the
    // press visibly took — even while other devices stay connected.
    if (btstack_host_is_scanning()) {
        if (now - led_last_toggle >= 110) {
            led_state = !led_state;
            platform_led_set(led_state);
            led_last_toggle = now;
        }
        return;
    }

    if (btstack_classic_get_connection_count() > 0) {
        // Device connected - solid on
        if (!led_state) {
            platform_led_set(true);
            led_state = true;
        }
    } else {
        // No device connected - blink
        if (now - led_last_toggle >= 400) {
            led_state = !led_state;
            platform_led_set(led_state);
            led_last_toggle = now;
        }
    }
}

// ============================================================================
// BUTTON EVENT HANDLER
// ============================================================================

static void on_button_event(button_event_t event)
{
    switch (event) {
        case BUTTON_EVENT_CLICK:
            // Start/extend 60-second BT scan for additional devices
            // (also lifts the post-disconnect scan suppression)
            printf("[app:bt2usb] Starting BT scan (60s)...\n");
            btstack_host_suppress_scan(false);
            btstack_host_start_timed_scan(60000);
            break;

        case BUTTON_EVENT_DOUBLE_CLICK: {
            // Double-click to cycle USB output mode
            printf("[app:bt2usb] Double-click - switching USB output mode...\n");
            tud_task_ext(1, false);
            platform_sleep_ms(50);
            tud_task_ext(1, false);

            usb_output_mode_t next = usbd_get_next_mode();
            printf("[app:bt2usb] Switching to %s\n", usbd_get_mode_name(next));
            usbd_set_mode(next);
            break;
        }

        case BUTTON_EVENT_TRIPLE_CLICK:
            // Triple-click to reset to default HID mode
            printf("[app:bt2usb] Triple-click - resetting to HID mode...\n");
            if (!usbd_reset_to_hid()) {
                printf("[app:bt2usb] Already in HID mode\n");
            }
            break;

        case BUTTON_EVENT_HOLD:
            // Long press to disconnect all devices and clear all bonds
            printf("[app:bt2usb] Disconnecting all devices and clearing bonds...\n");
            btstack_host_disconnect_all_devices();
            btstack_host_delete_all_bonds();
            break;

        default:
            break;
    }
}

#ifdef BOARD_CARDPUTER
// ============================================================================
// CARDPUTER SETTINGS MENU
// ============================================================================
// Opened with ESC (backtick key). Navigation: ; (up) . (down) arrows on the
// physical keycaps, ENTER or / to select, ESC or , to go back/close.

// --- Display settings (not persisted; defaults on every boot) ---
static uint8_t  ui_brightness = 100;        // 100 -> 60 -> 30
static uint32_t ui_dim_timeout_ms = 60000;  // 0 = never
static uint8_t  ui_rumble_scale = 100;      // vibration level: 100/40/15/0%

// Motor response is nonlinear — aggressive percentage steps so the levels
// actually feel distinct. Encoded 1-based in flash (0 = old flash = full).
static const uint8_t rumble_levels[] = { 100, 40, 15, 0 };
#define RUMBLE_LEVEL_COUNT 4

static uint8_t rumble_level_index(void)
{
    for (uint8_t i = 0; i < RUMBLE_LEVEL_COUNT; i++) {
        if (rumble_levels[i] == ui_rumble_scale) return i;
    }
    return 0;
}

static void rumble_scale_load(void)
{
    flash_t* settings = flash_get_settings();
    if (settings && settings->rumble_scale >= 1 &&
        settings->rumble_scale <= RUMBLE_LEVEL_COUNT) {
        ui_rumble_scale = rumble_levels[settings->rumble_scale - 1];
    }
}

static void rumble_scale_save(void)
{
    flash_t* settings = flash_get_settings();
    if (settings) {
        settings->rumble_scale = (uint8_t)(rumble_level_index() + 1);
        flash_save(settings);  // debounced write
    }
}

static void menu_action_disconnect(void)
{
    // Drop the BT link WITHOUT deleting the bond, and keep the scanner off so
    // we don't immediately re-grab the controller while it still advertises.
    // The pad loses its host and goes to sleep; press S later to reconnect.
    printf("[app:bt2usb] Disconnect - letting controller sleep (scan suppressed)\n");
    btstack_host_suppress_scan(true);
    btstack_host_stop_scan();
    btstack_host_disconnect_all_devices();
    display_marquee_add("DISC");
    menu_close();
}

static void menu_action_unpair(void)
{
    on_button_event(BUTTON_EVENT_HOLD);
    display_marquee_add("UNPAIR");
    menu_close();
}

// --- USB mode submenu ---
static void menu_apply_mode(usb_output_mode_t m)
{
    menu_close();
    if (usbd_get_mode() == m) return;
    tud_task_ext(1, false);
    platform_sleep_ms(50);
    tud_task_ext(1, false);
    printf("[app:bt2usb] Menu: switching to %s\n", usbd_get_mode_name(m));
    usbd_set_mode(m);
}

static void menu_mode_sinput(void)  { menu_apply_mode(USB_OUTPUT_MODE_SINPUT); }
static void menu_mode_xinput(void)  { menu_apply_mode(USB_OUTPUT_MODE_XINPUT); }
static void menu_mode_ps3(void)     { menu_apply_mode(USB_OUTPUT_MODE_PS3); }
static void menu_mode_ps4(void)     { menu_apply_mode(USB_OUTPUT_MODE_PS4); }
static void menu_mode_switch(void)  { menu_apply_mode(USB_OUTPUT_MODE_SWITCH); }
static void menu_mode_switchpro(void) { menu_apply_mode(USB_OUTPUT_MODE_SWITCH_PRO); }
static void menu_mode_kbmouse(void) { menu_apply_mode(USB_OUTPUT_MODE_KEYBOARD_MOUSE); }

static const char* menu_mode_value(void)
{
    return usbd_get_mode_name(usbd_get_mode());
}

static const menu_item_t mode_menu_items[] = {
    { .label = "SInput",   .action = menu_mode_sinput },
    { .label = "XInput",   .action = menu_mode_xinput },
    { .label = "PS3",      .action = menu_mode_ps3 },
    { .label = "PS4",      .action = menu_mode_ps4 },
    { .label = "Switch",   .action = menu_mode_switch },
    { .label = "SwitchPro*", .action = menu_mode_switchpro },  // * experimental
    { .label = "KB/Mouse", .action = menu_mode_kbmouse },
};
static const menu_t mode_menu = {
    .title = "USB MODE", .items = mode_menu_items,
    .count = sizeof(mode_menu_items) / sizeof(mode_menu_items[0]),
};

// --- Profile submenu ---
static void menu_profile_apply(uint8_t i)
{
    profile_set_active(OUTPUT_TARGET_USB_DEVICE, i);  // persists to flash
    menu_close();
}
static void menu_profile_0(void) { menu_profile_apply(0); }
static void menu_profile_1(void) { menu_profile_apply(1); }
static void menu_profile_2(void) { menu_profile_apply(2); }

static const char* menu_profile_value(void)
{
    return profile_get_name(OUTPUT_TARGET_USB_DEVICE,
                            profile_get_active_index(OUTPUT_TARGET_USB_DEVICE));
}

static const menu_item_t profile_menu_items[] = {
    { .label = "Default",  .action = menu_profile_0 },
    { .label = "Nintendo", .action = menu_profile_1 },
    { .label = "SwapTrig", .action = menu_profile_2 },
};
static const menu_t profile_menu = {
    .title = "PROFILE", .items = profile_menu_items,
    .count = sizeof(profile_menu_items) / sizeof(profile_menu_items[0]),
};

// --- Brightness / auto-dim (select to cycle) ---
static const char* menu_bright_value(void)
{
    static char buf[6];
    snprintf(buf, sizeof(buf), "%d%%", ui_brightness);
    return buf;
}
static void menu_bright_cycle(void)
{
    ui_brightness = (ui_brightness == 100) ? 60 : (ui_brightness == 60) ? 30 : 100;
    display_st7789_set_backlight(ui_brightness);
}

static const char* menu_rumble_value(void)
{
    switch (ui_rumble_scale) {
        case 100: return "full";
        case 40:  return "med";
        case 15:  return "low";
        default:  return "off";
    }
}
static void menu_rumble_cycle(void)
{
    ui_rumble_scale = rumble_levels[(rumble_level_index() + 1) % RUMBLE_LEVEL_COUNT];
    rumble_scale_save();
}

static const char* menu_dim_value(void)
{
    switch (ui_dim_timeout_ms) {
        case 0:      return "off";
        case 30000:  return "30s";
        case 60000:  return "1m";
        default:     return "5m";
    }
}
static void menu_dim_cycle(void)
{
    ui_dim_timeout_ms = (ui_dim_timeout_ms == 30000) ? 60000
                      : (ui_dim_timeout_ms == 60000) ? 300000
                      : (ui_dim_timeout_ms == 300000) ? 0 : 30000;
}

static const menu_item_t root_menu_items[] = {
    { .label = "USB mode",   .submenu = &mode_menu,    .get_value = menu_mode_value },
    { .label = "Profile",    .submenu = &profile_menu, .get_value = menu_profile_value },
    { .label = "Disconnect", .action = menu_action_disconnect },
    { .label = "Unpair all", .action = menu_action_unpair },
    { .label = "Vibration",  .action = menu_rumble_cycle, .get_value = menu_rumble_value },
    { .label = "Brightness", .action = menu_bright_cycle, .get_value = menu_bright_value },
    { .label = "Auto dim",   .action = menu_dim_cycle,    .get_value = menu_dim_value },
};
static const menu_t root_menu = {
    .title = "SETTINGS", .items = root_menu_items,
    .count = sizeof(root_menu_items) / sizeof(root_menu_items[0]),
};

// ============================================================================
// CARDPUTER KEYBOARD BINDINGS
// ============================================================================
// S = start 60s BLE scan, M = cycle USB output mode, R = reset to default
// mode, Backspace held 2s = disconnect all + clear bonds. Actions reuse the
// button event handler so keyboard and G0 button share one code path.

static uint32_t kb_unpair_down_ms = 0;
static bool kb_unpair_fired = false;
static uint32_t kb_last_activity_ms = 0;   // for idle backlight dimming

static void on_keyboard_key(uint8_t key, bool pressed)
{
    kb_last_activity_ms = platform_time_ms();

    if (key == KB_KEY_BACKSPACE) {
        if (pressed) {
            kb_unpair_down_ms = platform_time_ms();
            kb_unpair_fired = false;
        }
        return;
    }
    if (!pressed) return;

    // Menu captures navigation keys while open: ; and . are the up/down
    // arrow keycaps, ENTER or / selects, ESC (backtick key) or , goes back
    if (menu_is_open()) {
        switch (key) {
            case ';':          menu_input(MENU_BTN_UP); break;
            case '.':          menu_input(MENU_BTN_DOWN); break;
            case KB_KEY_ENTER:
            case '/':          menu_input(MENU_BTN_SELECT); break;
            case '`':
            case ',':          menu_input(MENU_BTN_BACK); break;
            default:           break;
        }
        return;
    }

    switch (key) {
        case '`':  // ESC keycap: open settings menu
            menu_open(&root_menu);
            break;
        case 's':
            display_marquee_add("SCAN");
            on_button_event(BUTTON_EVENT_CLICK);
            break;
        case 'd':  // disconnect pad (keep bond) so it can sleep
            menu_action_disconnect();
            break;
        case 'm':
            display_marquee_add("MODE");
            on_button_event(BUTTON_EVENT_DOUBLE_CLICK);
            break;
        case 'r':
            display_marquee_add("RESET");
            on_button_event(BUTTON_EVENT_TRIPLE_CLICK);
            break;
        default:
            break;
    }
}

// Called from app_task: fire unpair once after Backspace is held 2s
static void kb_unpair_check(void)
{
    if (!keyboard_cardputer_key_down(KB_KEY_BACKSPACE)) return;
    if (kb_unpair_fired) return;
    if (platform_time_ms() - kb_unpair_down_ms >= 2000) {
        kb_unpair_fired = true;
        display_marquee_add("UNPAIR");
        on_button_event(BUTTON_EVENT_HOLD);
    }
}
#endif // BOARD_CARDPUTER

// ============================================================================
// APP INPUT INTERFACES
// ============================================================================

// BT2USB has no InputInterface - BT transport handles input internally
// via bthid drivers that call router_submit_input()

const InputInterface** app_get_input_interfaces(uint8_t* count)
{
    *count = 0;
    return NULL;
}

// ============================================================================
// APP OUTPUT INTERFACES
// ============================================================================

static const OutputInterface* output_interfaces[] = {
    &usbd_output_interface,
};

const OutputInterface** app_get_output_interfaces(uint8_t* count)
{
    *count = sizeof(output_interfaces) / sizeof(output_interfaces[0]);
    return output_interfaces;
}

// ============================================================================
// STATUS DISPLAY
// OLED_I2C_DISPLAY: XIAO Expansion Board / FeatherWing (SSD1306/SH1107 I2C)
// STATUS_DISPLAY:   Cardputer ST7789 240x135 TFT (flushed by display_st7789_esp32.c)
// ============================================================================

#if defined(OLED_I2C_DISPLAY) || defined(STATUS_DISPLAY)

// Arrow characters for display (1=up, 2=down, 3=left, 4=right)
#define ARROW_UP    "\x01"
#define ARROW_DOWN  "\x02"
#define ARROW_LEFT  "\x03"
#define ARROW_RIGHT "\x04"

typedef struct {
    uint32_t mask;
    const char* name;
} button_name_t;

static const button_name_t button_names[] = {
    { JP_BUTTON_DU, ARROW_UP },
    { JP_BUTTON_DR, ARROW_RIGHT },
    { JP_BUTTON_DD, ARROW_DOWN },
    { JP_BUTTON_DL, ARROW_LEFT },
    { JP_BUTTON_B1, "B1" },
    { JP_BUTTON_B2, "B2" },
    { JP_BUTTON_B3, "B3" },
    { JP_BUTTON_B4, "B4" },
    { JP_BUTTON_L1, "L1" },
    { JP_BUTTON_R1, "R1" },
    { JP_BUTTON_L2, "L2" },
    { JP_BUTTON_R2, "R2" },
    { JP_BUTTON_S1, "S1" },
    { JP_BUTTON_S2, "S2" },
    { JP_BUTTON_L3, "L3" },
    { JP_BUTTON_R3, "R3" },
    { JP_BUTTON_A1, "A1" },
    { 0, NULL }
};

static const char* transport_str(input_transport_t t) {
    switch (t) {
        case INPUT_TRANSPORT_BT_CLASSIC: return "BT";
        case INPUT_TRANSPORT_BT_BLE:     return "BLE";
        default:                         return "?";
    }
}

#ifdef OLED_I2C_DISPLAY
static void oled_init(void) {
    display_i2c_config_t cfg = {
        .i2c_inst = 0,
        .pin_sda  = 0,     // Configured by devicetree on nRF
        .pin_scl  = 0,
        .addr     = 0x3C,
    };
#ifdef BOARD_FEATHER_NRF52840
    display_init_i2c(&cfg);  // SH1107 FeatherWing OLED
    printf("[app:bt2usb] OLED display initialized (SH1107 I2C)\n");
#else
    display_init_ssd1306_i2c(&cfg);  // SSD1306 XIAO Expansion Board
    printf("[app:bt2usb] OLED display initialized (SSD1306 I2C)\n");
#endif
}
#endif // OLED_I2C_DISPLAY

static input_event_t oled_cached_event;
static bool oled_has_event = false;

#ifdef STATUS_DISPLAY
// ============================================================================
// STATUS SCREEN RENDERING (Cardputer ST7789 240x135)
// ============================================================================

// Battery icon: outline + tip, filled proportionally to percentage
static void draw_battery_icon(uint8_t x, uint8_t y, int pct) {
    display_rect(x, y, 24, 11);
    display_fill_rect(x + 24, y + 3, 2, 5, true);
    uint8_t fill = (uint8_t)((pct * 20) / 100);
    if (fill) display_fill_rect(x + 2, y + 2, fill, 7, true);
}

// Analog stick: outline circle, center mark, filled dot at stick position
// (dot grows when the stick is clicked)
static void draw_stick(uint8_t cx, uint8_t cy, uint8_t r,
                       uint8_t ax, uint8_t ay, bool clicked) {
    display_circle(cx, cy, r, true);
    display_pixel(cx, cy, true);
    int dx = (((int)ax - 128) * (int)(r - 5)) / 128;
    int dy = (((int)ay - 128) * (int)(r - 5)) / 128;
    display_fill_circle((uint8_t)(cx + dx), (uint8_t)(cy + dy), clicked ? 5 : 3, true);
}

static void text_centered(uint8_t y, const char* t, uint8_t scale) {
    uint16_t w = (uint16_t)strlen(t) * 6 * scale;
    uint8_t x = (w < DISPLAY_WIDTH) ? (uint8_t)((DISPLAY_WIDTH - w) / 2) : 0;
    display_text_scaled(x, y, t, scale);
}

// --- Boot splash ---
static uint32_t splash_until_ms = 0;

static void draw_boot_splash(void) {
    display_clear();

    // Gamepad glyph: pill body with punched d-pad and face buttons
    uint8_t cx = DISPLAY_WIDTH / 2, cy = 30;
    display_fill_circle(cx - 28, cy, 14, true);
    display_fill_circle(cx + 28, cy, 14, true);
    display_fill_rect(cx - 28, cy - 14, 56, 29, true);
    // d-pad cross (punched out, left side)
    display_fill_rect(cx - 33, cy - 2, 13, 5, false);
    display_fill_rect(cx - 29, cy - 6, 5, 13, false);
    // face buttons (punched out, right side)
    display_fill_circle(cx + 23, cy - 4, 3, false);
    display_fill_circle(cx + 32, cy + 4, 3, false);

    text_centered(56, "JOYPAD OS", 3);
    text_centered(92, "Cardputer Edition", 1);
    text_centered(104, "v" JOYPAD_VERSION, 1);

    display_update();
}

static void status_screen_render(uint32_t now) {
    bool connected = (playersCount > 0 && players[0].dev_addr >= 0);
    bool scanning = btstack_host_is_scanning();

    // --- Header: USB mode (big, mode-colored) + battery + activity ---
    const char* mode_name = usbd_get_mode_name(usbd_get_mode());
    display_text_scaled(0, 2, mode_name, strlen(mode_name) <= 9 ? 3 : 2);

    int batt = router_onboard_battery_percent();
    if (batt >= 0) {
        if (batt > 100) batt = 100;
        char bstr[8];
        snprintf(bstr, sizeof(bstr), "%d%%", batt % 101);
        draw_battery_icon(170, 2, batt);
        display_text(202, 4, bstr);
    }

    const char* status = NULL;
    if (usb_bus_suspended) {
        status = "USB SUSP";
    } else if (scanning) {
        status = (now / 400) % 2 ? "SCAN" : "";
    } else if (connected && router_ms_since_activity() < 1000) {
        status = (now / 250) % 2 ? ">>USB" : " >USB";  // input flowing
    }
    if (status) display_text(170, 20, status);

    display_hline(0, 32, DISPLAY_WIDTH);

    // --- Body ---
    if (connected) {
        // Controller name, big (truncated to fit at 12x16)
        char name[20];
        snprintf(name, sizeof(name), "%s", get_player_name(0));
        display_text_scaled(0, 38, name, 2);

        char info[26];
        snprintf(info, sizeof(info), "%s  dev %d  P%d/%d",
                 transport_str(players[0].transport),
                 players[0].dev_addr,
                 players[0].player_number, playersCount);
        display_text(0, 58, info);

        // Controller's own battery (BLE battery service; 0 = not reported)
        uint8_t pad_batt = oled_has_event ? oled_cached_event.battery_level : 0;
        if (pad_batt > 0) {
            if (pad_batt > 100) pad_batt = 100;
            char pstr[8];
            snprintf(pstr, sizeof(pstr), "%d%%", pad_batt % 101);
            draw_battery_icon(170, 54, pad_batt);
            display_text(202, 56, pstr);
        }

        if (oled_has_event) {
            // Left/right sticks as position widgets
            uint32_t btns = oled_cached_event.buttons;
            draw_stick(36, 86, 16,
                       oled_cached_event.analog[ANALOG_LX],
                       oled_cached_event.analog[ANALOG_LY],
                       btns & JP_BUTTON_L3);
            draw_stick(86, 86, 16,
                       oled_cached_event.analog[ANALOG_RX],
                       oled_cached_event.analog[ANALOG_RY],
                       btns & JP_BUTTON_R3);

            // Triggers as progress bars
            display_text(118, 71, "L2");
            display_progress_bar(132, 70, 100, 9,
                                 (oled_cached_event.analog[ANALOG_L2] * 100) / 255);
            display_text(118, 85, "R2");
            display_progress_bar(132, 84, 100, 9,
                                 (oled_cached_event.analog[ANALOG_R2] * 100) / 255);
        }
    } else if (scanning) {
        char scan_txt[16];
        int dots = (now / 400) % 4;
        snprintf(scan_txt, sizeof(scan_txt), "SCANNING%.*s", dots, "...");
        text_centered(48, scan_txt, 2);
        text_centered(74, "Hold the controller pair button", 1);
        text_centered(86, "until its light blinks fast", 1);
    } else {
        text_centered(48, "NO CONTROLLER", 2);
        text_centered(74, "Press S to scan for BLE pads", 1);
    }

    // --- Bottom: button/key marquee + key hints ---
    display_marquee_tick();
    display_marquee_render(106);

    display_hline(0, 120, DISPLAY_WIDTH);
    display_text(0, 125, "S scan  D disc  M mode  ESC menu");
}
#endif // STATUS_DISPLAY

static void oled_update_display(void) {
    static uint32_t last_update = 0;
    static uint32_t last_buttons = 0;
    uint32_t now = platform_time_ms();

#ifdef STATUS_DISPLAY
    // Keep the boot splash on screen briefly
    if (splash_until_ms && now < splash_until_ms) return;
#endif

    // Cache latest router output
    if (playersCount > 0 && players[0].dev_addr >= 0) {
        const input_event_t* ev = router_get_output(OUTPUT_TARGET_USB_DEVICE, 0);
        if (ev) {
            oled_cached_event = *ev;
            oled_has_event = true;
        }
    }

    // Feed button presses to marquee (edge detection)
    uint32_t buttons = oled_has_event ? oled_cached_event.buttons : 0;
    uint32_t newly_pressed = ~last_buttons & buttons;
    last_buttons = buttons;
    for (int i = 0; button_names[i].name != NULL; i++) {
        if (newly_pressed & button_names[i].mask) {
            display_marquee_add(button_names[i].name);
        }
    }

    if (now - last_update < 50) return;  // 20fps max
    last_update = now;

    display_clear();

#ifdef STATUS_DISPLAY
    if (menu_is_open()) {
        menu_render();
    } else {
        status_screen_render(now);
    }
#else
    // Line 1 (large, y=0): USB output mode
    usb_output_mode_t mode = usbd_get_mode();
    display_text_large(0, 0, usbd_get_mode_name(mode));

    // Separator
    display_hline(0, 17, DISPLAY_WIDTH);

    // Lines 2-4: Controller info
    if (playersCount > 0 && players[0].dev_addr >= 0) {
        const char* name = get_player_name(0);
        if (name) {
            display_text(0, 20, name);
        }

        char info[22];
        snprintf(info, sizeof(info), "%s dev:%d P%d/%d",
                 transport_str(players[0].transport),
                 players[0].dev_addr,
                 players[0].player_number, playersCount);
        display_text(0, 30, info);

        if (oled_has_event) {
            char line[26];
            snprintf(line, sizeof(line), "L:%02X,%02X R:%02X,%02X T:%02X,%02X",
                     oled_cached_event.analog[ANALOG_LX], oled_cached_event.analog[ANALOG_LY],
                     oled_cached_event.analog[ANALOG_RX], oled_cached_event.analog[ANALOG_RY],
                     oled_cached_event.analog[ANALOG_L2], oled_cached_event.analog[ANALOG_R2]);
            display_text(0, 40, line);
        }
    } else {
        display_text(0, 28, "No controller");
    }

    // Bottom (y=52): Button marquee
    display_marquee_tick();
    display_marquee_render(52);
#endif

    display_update();
}

#endif // OLED_I2C_DISPLAY || STATUS_DISPLAY

// ============================================================================
// APP INITIALIZATION
// ============================================================================

void app_init(void)
{
    printf("[app:bt2usb] Initializing BT2USB v%s\n", JOYPAD_VERSION);
#ifdef BTSTACK_USE_ESP32
    printf("[app:bt2usb] ESP32-S3 BLE -> USB HID\n");
#ifdef BOARD_CARDPUTER
    // Cardputer: status via NeoPixel + ST7789 display, no plain LED GPIO
    display_st7789_init();
    // Splash only on a real power-on: USB mode changes reboot the device
    // (esp_restart → ESP_RST_SW) and shouldn't replay the boot screen
    if (esp_reset_reason() != ESP_RST_SW) {
        draw_boot_splash();
        splash_until_ms = platform_time_ms() + 800;
    }
    keyboard_cardputer_init();
    keyboard_cardputer_set_callback(on_keyboard_key);
    battery_adc_init();
    speaker_cardputer_init();
    rumble_scale_load();

    // Button remap profiles on the USB output (persisted via profile system)
    static const profile_config_t app_profile_config = {
        .output_profiles = {
            [OUTPUT_TARGET_USB_DEVICE] = &bt2usb_profile_set,
        },
        .shared_profiles = &bt2usb_profile_set,
    };
    profile_init(&app_profile_config);

    menu_set_hint("\x01 ;   \x02 .   ENTER ok   ESC back");
#else
    // Init status LED GPIO
    gpio_config_t led_cfg = {
        .pin_bit_mask = (1ULL << STATUS_LED_GPIO),
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&led_cfg);
    gpio_set_level(STATUS_LED_GPIO, STATUS_LED_ACTIVE_LOW ? 1 : 0);  // Start OFF
#endif
#elif defined(BTSTACK_USE_NRF)
#ifdef BOARD_FEATHER_NRF52840
    printf("[app:bt2usb] Adafruit Feather nRF52840 Express BLE -> USB HID\n");
#elif defined(BOARD_MAKERDIARY_NRF52840)
    printf("[app:bt2usb] Makerdiary nRF52840 MDK USB Dongle BLE -> USB HID\n");
#else
    printf("[app:bt2usb] Seeed XIAO nRF52840 BLE -> USB HID\n");
#endif
    // RGB LEDs initialized by ws2812_nrf.c via leds_init()
#ifdef OLED_I2C_DISPLAY
    oled_init();
#endif
#else
    printf("[app:bt2usb] Pico W built-in Bluetooth -> USB HID\n");
#endif

    // Initialize button service (uses BOOTSEL button on Pico W)
    button_init();
    button_set_callback(on_button_event);

    // Configure router for BT2USB
    router_config_t router_cfg = {
        .mode = ROUTING_MODE,
        .merge_mode = MERGE_MODE,
        .max_players_per_output = {
            [OUTPUT_TARGET_USB_DEVICE] = USB_OUTPUT_PORTS,
        },
        .merge_all_inputs = true,  // Merge all BT inputs to single output
        .transform_flags = TRANSFORM_FLAGS,
    };
    router_init(&router_cfg);

    // Add default route: BLE Central → USB Device
    router_add_route(INPUT_SOURCE_BLE_CENTRAL, OUTPUT_TARGET_USB_DEVICE, 0);

    // Configure player management
    player_config_t player_cfg = {
        .slot_mode = PLAYER_SLOT_MODE,
        .max_slots = MAX_PLAYER_SLOTS,
        .auto_assign_on_press = AUTO_ASSIGN_ON_PRESS,
    };
    players_init_with_config(&player_cfg);

    // Initialize Bluetooth transport
    // Must use bt_init() to set global transport pointer and register drivers
    printf("[app:bt2usb] Initializing Bluetooth...\n");
#ifdef BTSTACK_USE_ESP32
    bt_init(&bt_transport_esp32);
#elif defined(BTSTACK_USE_NRF)
    bt_init(&bt_transport_nrf);
#else
    bt_init(&bt_transport_cyw43);
#endif

    printf("[app:bt2usb] Initialization complete\n");
    printf("[app:bt2usb]   Routing: Bluetooth -> USB Device (HID Gamepad)\n");
    printf("[app:bt2usb]   Player slots: %d\n", MAX_PLAYER_SLOTS);
    printf("[app:bt2usb]   Click BOOTSEL for 60s BT scan\n");
    printf("[app:bt2usb]   Hold BOOTSEL to disconnect all + clear bonds\n");
    printf("[app:bt2usb]   Double-click BOOTSEL to switch USB mode\n");
}

// ============================================================================
// APP TASK (Called from main loop)
// ============================================================================

void app_task(void)
{
    // Handle USB suspend/resume edges (PS3 sleep -> drop BT, PS3 wake -> rescan)
    usb_suspend_check();

    // Process button input
    button_task();

    // Update LED color when USB output mode changes
    static usb_output_mode_t last_led_mode = USB_OUTPUT_MODE_COUNT;
    usb_output_mode_t mode = usbd_get_mode();
    if (mode != last_led_mode) {
        uint8_t r, g, b;
        usbd_get_mode_color(mode, &r, &g, &b);
        leds_set_color(r, g, b);
#ifdef STATUS_DISPLAY
        display_st7789_set_fg_color(r, g, b);
#endif
        last_led_mode = mode;
    }

#ifdef BOARD_CARDPUTER
    // Poll the Cardputer keyboard matrix + pending hold action
    keyboard_cardputer_task();
    kb_unpair_check();

    // Event beeps: BT controller connect/disconnect and USB cable plug
    {
        static uint8_t spk_last_conn = 0;
        static bool spk_last_mounted = false;
        uint8_t conn = btstack_classic_get_connection_count();
        if (conn > spk_last_conn) {
            speaker_cardputer_play(SPEAKER_EVENT_BT_CONNECT);
        } else if (conn < spk_last_conn) {
            speaker_cardputer_play(SPEAKER_EVENT_BT_DISCONNECT);
        }
        spk_last_conn = conn;

        bool mounted = tud_mounted();
        if (mounted && !spk_last_mounted) {
            speaker_cardputer_play(SPEAKER_EVENT_USB_CONNECT);
        }
        spk_last_mounted = mounted;
    }

    // Idle backlight dimming: full brightness on controller or keyboard
    // activity, dim to 10% after the configured timeout (menu stays bright)
    {
        uint32_t idle = router_ms_since_activity();
        uint32_t kb_idle = platform_time_ms() - kb_last_activity_ms;
        if (kb_idle < idle) idle = kb_idle;
        bool dim = ui_dim_timeout_ms && idle > ui_dim_timeout_ms && !menu_is_open();
        display_st7789_set_backlight(dim ? 10 : ui_brightness);
    }
#endif

    // Process Bluetooth transport
    bt_task();

    // Update LED status
    leds_set_connected_devices(btstack_classic_get_connection_count());
    led_status_update();

    // Route feedback from USB device output to BT controllers
    if (usbd_output_interface.get_feedback) {
        output_feedback_t fb;
        if (usbd_output_interface.get_feedback(&fb)) {
#ifdef BOARD_CARDPUTER
            // User-selected vibration level (menu: full/med/low)
            fb.rumble_left  = (uint8_t)(((uint16_t)fb.rumble_left  * ui_rumble_scale) / 100);
            fb.rumble_right = (uint8_t)(((uint16_t)fb.rumble_right * ui_rumble_scale) / 100);
#endif
            for (int i = 0; i < playersCount; i++) {
                feedback_set_rumble(i, fb.rumble_left, fb.rumble_right);
                if (fb.led_player > 0) {
                    feedback_set_led_player(i, fb.led_player);
                }
                if (fb.led_r || fb.led_g || fb.led_b) {
                    feedback_set_led_rgb(i, fb.led_r, fb.led_g, fb.led_b);
                }
            }
        }
    }

#if defined(OLED_I2C_DISPLAY) || defined(STATUS_DISPLAY)
    oled_update_display();
    // Pump one pending page of the async display flush per iteration.
    display_task();
#endif
}
