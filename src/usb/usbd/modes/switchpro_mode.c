// switchpro_mode.c - Nintendo Switch Pro Controller USB device mode (EXPERIMENTAL)
// SPDX-License-Identifier: Apache-2.0
//
// Full Pro Controller emulation (VID 0x057E / PID 0x2009). Unlike the
// "Switch" (HORI Pokken) mode, the console authenticates the vendor protocol
// and treats us as a real Pro Controller — which unlocks HD rumble: every
// 0x01/0x10 output packet carries rumble data that we decode and forward to
// the bridged controller through the normal feedback path.
//
// Protocol (dekuNukem/Nintendo_Switch_Reverse_Engineering):
//   Console → us (OUT ep):
//     0x80 xx        USB commands (handshake, MAC, force-USB)
//     0x01 ...       rumble(8B) + subcommand (replied with 0x21)
//     0x10 ...       rumble(8B) only (no reply)
//   Us → console (IN ep):
//     0x81 xx        USB command replies
//     0x21 ...       subcommand ack: input core + ack + subcmd + payload
//     0x30 ...       full input report @ ~66Hz: core + IMU (zeros)
// Stick calibration and colors are served from a small emulated SPI flash.

#include "tusb.h"
#include "../usbd_mode.h"
#include "../usbd.h"
#include "descriptors/switchpro_descriptors.h"
#include "core/buttons.h"
#include "platform/platform.h"
#include <string.h>
#include <stdio.h>

// ============================================================================
// STATE
// ============================================================================

// Cached input state (updated by send_report, transmitted by task)
static uint16_t stick_lx = 0x800, stick_ly = 0x800;
static uint16_t stick_rx = 0x800, stick_ry = 0x800;
static uint8_t  btn_right = 0, btn_shared = 0, btn_left = 0;
static uint8_t  battery_nibble = 8;   // 8 = full
static uint8_t  pad_battery_pct = 100;  // bridged pad battery for subcmd 0x50

// Protocol state
static bool     usb_forced = false;      // 0x80 0x04 received
static bool     input_mode_full = false; // subcmd 0x03 arg 0x30
static uint8_t  report_timer = 0;
static uint8_t  player_lights = 0;
static uint32_t last_input_tx_ms = 0;

// Pending reply (0x81 or 0x21), sent with priority over 0x30 reports
static uint8_t pending_report_id = 0;
static uint8_t pending_data[63];

// Decoded rumble (0-255 per side)
static uint8_t rumble_left = 0, rumble_right = 0;

#define INPUT_INTERVAL_MS 15   // ~66Hz, matches the real Pro Controller

// ============================================================================
// EMULATED SPI FLASH
// ============================================================================
// Sparse regions over a 0xFF background. Values match a factory-fresh
// Pro Controller: neutral stick calibration (center 0x800, range 0x540),
// no user calibration, dark gray body / light gray buttons.

typedef struct { uint32_t addr; uint8_t len; const uint8_t* data; } spi_region_t;

// Factory IMU calibration (accel offset/scale, gyro offset/scale)
static const uint8_t spi_imu_cal[] = {
    0xBE, 0xFF, 0xE3, 0xFF, 0x3A, 0x00,  // accel offset
    0x00, 0x40, 0x00, 0x40, 0x00, 0x40,  // accel scale
    0xFE, 0xFF, 0xFE, 0xFF, 0x08, 0x00,  // gyro offset
    0xE7, 0x3B, 0xE7, 0x3B, 0xE7, 0x3B,  // gyro scale
};

// Left stick factory cal: (above, above)(center, center)(below, below)
// 12-bit pairs packed 3 bytes each: 0x540, 0x800, 0x540
static const uint8_t spi_lstick_cal[] = {
    0x40, 0x45, 0x54,   // x/y above center: 0x540 / 0x540
    0x00, 0x08, 0x80,   // x/y center:       0x800 / 0x800
    0x40, 0x45, 0x54,   // x/y below center: 0x540 / 0x540
};

// Right stick factory cal: (center)(below)(above)
static const uint8_t spi_rstick_cal[] = {
    0x00, 0x08, 0x80,
    0x40, 0x45, 0x54,
    0x40, 0x45, 0x54,
};

// Controller colors: body #323232, buttons #E6E6E6, grips #464646
static const uint8_t spi_colors[] = {
    0x32, 0x32, 0x32,  // body
    0xE6, 0xE6, 0xE6,  // buttons
    0x46, 0x46, 0x46,  // left grip
    0x46, 0x46, 0x46,  // right grip
    0xFF,
};

// Stick parameters (deadzone/range curves, from a real controller dump)
static const uint8_t spi_stick_params[] = {
    0x0F, 0x30, 0x61, 0x96, 0x30, 0xF3, 0xD4, 0x14, 0x54,
    0x41, 0x15, 0x54, 0xC7, 0x79, 0x9C, 0x33, 0x36, 0x63,
};

// 6-axis + stick device parameters block header at 0x6080
static const uint8_t spi_sensor_params[] = {
    0x50, 0xFD, 0x00, 0x00, 0xC6, 0x0F,
};

static const spi_region_t spi_regions[] = {
    { 0x6020, sizeof(spi_imu_cal),       spi_imu_cal },
    { 0x603D, sizeof(spi_lstick_cal),    spi_lstick_cal },
    { 0x6046, sizeof(spi_rstick_cal),    spi_rstick_cal },
    { 0x6050, sizeof(spi_colors),        spi_colors },
    { 0x6080, sizeof(spi_sensor_params), spi_sensor_params },
    { 0x6086, sizeof(spi_stick_params),  spi_stick_params },
    { 0x6098, sizeof(spi_stick_params),  spi_stick_params },
    // 0x8010+ (user calibration): 0xFF background = "no user cal"
};

static void spi_flash_read(uint32_t addr, uint8_t len, uint8_t* out)
{
    memset(out, 0xFF, len);
    for (unsigned i = 0; i < sizeof(spi_regions) / sizeof(spi_regions[0]); i++) {
        const spi_region_t* r = &spi_regions[i];
        // Overlap of [addr, addr+len) with [r->addr, r->addr + r->len)
        uint32_t start = (addr > r->addr) ? addr : r->addr;
        uint32_t end_req = addr + len;
        uint32_t end_reg = r->addr + r->len;
        uint32_t end = (end_req < end_reg) ? end_req : end_reg;
        if (start < end) {
            memcpy(out + (start - addr), r->data + (start - r->addr), end - start);
        }
    }
}

// ============================================================================
// MAC ADDRESS (from the chip's unique id, Nintendo OUI)
// ============================================================================

static uint8_t mac_addr[6];

static void mac_init(void)
{
    uint8_t uid[8] = {0};
    platform_get_unique_id(uid, sizeof(uid));
    mac_addr[0] = 0x98; mac_addr[1] = 0xB6; mac_addr[2] = 0xE9;  // Nintendo OUI
    mac_addr[3] = uid[0]; mac_addr[4] = uid[1]; mac_addr[5] = uid[2];
}

// ============================================================================
// RUMBLE DECODE (HD rumble → simple amplitude per side)
// ============================================================================
// 4 bytes per side: [hf_freq_lo, hf_amp(+freq msb in bit0), lf_freq(+amp msb
// in bit7), lf_amp]. Neutral = 00 01 40 40.
//
// HD rumble amplitude is LOG-encoded (~32 code steps per doubling); decoding
// it linearly makes weak effects feel near-maximum. amp_table[] inverts the
// curve: index 0..100 → real amplitude 0..255 (amp = 255 * 2^((i-100)/16)).
// HF index = encoded/2; LF index = (byte3-0x40)*2 + msb bit from byte2.

static const uint8_t amp_table[101] = {
      0,   3,   4,   4,   4,   4,   4,   5,   5,   5,
      5,   5,   6,   6,   6,   6,   7,   7,   7,   8,
      8,   8,   9,   9,   9,  10,  10,  11,  11,  12,
     12,  13,  13,  14,  15,  15,  16,  17,  17,  18,
     19,  20,  21,  22,  23,  24,  25,  26,  27,  28,
     29,  31,  32,  33,  35,  36,  38,  40,  41,  43,
     45,  47,  49,  51,  54,  56,  58,  61,  64,  67,
     70,  73,  76,  79,  83,  86,  90,  94,  98, 103,
    107, 112, 117, 122, 128, 133, 139, 145, 152, 158,
    165, 173, 180, 188, 197, 205, 214, 224, 234, 244,
    255,
};

static uint8_t decode_rumble_amp(const uint8_t* r)
{
    uint8_t hf_enc = r[1] & 0xFE;             // 0x00..0xC8, even
    if (hf_enc > 0xC8) hf_enc = 0xC8;
    uint8_t hf_idx = hf_enc >> 1;             // 0..100

    uint8_t lf_raw = r[3] & 0x7F;             // 0x40..0x72
    uint8_t lf_idx = 0;
    if (lf_raw > 0x40) {
        uint16_t idx = (uint16_t)(lf_raw - 0x40) * 2 + (r[2] >> 7);
        lf_idx = (idx > 100) ? 100 : (uint8_t)idx;
    }

    uint8_t idx = (hf_idx > lf_idx) ? hf_idx : lf_idx;
    return amp_table[idx];
}

static void rumble_update(const uint8_t* rumble8)
{
    uint8_t l = decode_rumble_amp(rumble8);
    uint8_t r = decode_rumble_amp(rumble8 + 4);

    // Quantize to 8 levels (zero stays exact): the console re-sends the
    // envelope at ~66Hz with tiny amplitude changes, and forwarding every
    // change floods the BLE link to the controller — that's what made the
    // rumble lag behind the game. Coarse steps cut the BLE writes to only
    // meaningful transitions.
    rumble_left  = l ? (uint8_t)((l & 0xE0) | 0x1F) : 0;
    rumble_right = r ? (uint8_t)((r & 0xE0) | 0x1F) : 0;
}

// ============================================================================
// INPUT REPORT CORE (bytes shared by 0x30 and 0x21 replies)
// ============================================================================

// Fills 12 bytes: timer, battery/conn, buttons(3), sticks(6), vibrator ack
static void fill_input_core(uint8_t* b)
{
    report_timer += 3;  // timer ticks in 5ms units, one report every 15ms
    b[0] = report_timer;
    b[1] = (uint8_t)((battery_nibble << 4) | 0x01);  // battery | wired
    b[2] = btn_right;
    b[3] = btn_shared;
    b[4] = btn_left;
    b[5] = (uint8_t)(stick_lx & 0xFF);
    b[6] = (uint8_t)(((stick_lx >> 8) & 0x0F) | ((stick_ly & 0x0F) << 4));
    b[7] = (uint8_t)(stick_ly >> 4);
    b[8] = (uint8_t)(stick_rx & 0xFF);
    b[9] = (uint8_t)(((stick_rx >> 8) & 0x0F) | ((stick_ry & 0x0F) << 4));
    b[10] = (uint8_t)(stick_ry >> 4);
    b[11] = 0x09;  // vibrator input report
}

static bool send_input_report(void)
{
    uint8_t buf[63];
    memset(buf, 0, sizeof(buf));
    fill_input_core(buf);
    // bytes 12..47: IMU samples (3 frames) — zeros, IMU not emulated
    return tud_hid_report(0x30, buf, sizeof(buf));
}

// ============================================================================
// REPLIES
// ============================================================================

static void queue_reply(uint8_t report_id, const uint8_t* data, uint8_t len)
{
    pending_report_id = report_id;
    memset(pending_data, 0, sizeof(pending_data));
    if (len > sizeof(pending_data)) len = sizeof(pending_data);
    memcpy(pending_data, data, len);
}

static void queue_subcmd_reply(uint8_t ack, uint8_t subcmd,
                               const uint8_t* payload, uint8_t payload_len)
{
    uint8_t buf[63];
    memset(buf, 0, sizeof(buf));
    fill_input_core(buf);
    buf[12] = ack;
    buf[13] = subcmd;
    if (payload && payload_len) {
        if (payload_len > 48) payload_len = 48;
        memcpy(&buf[14], payload, payload_len);
    }
    queue_reply(0x21, buf, sizeof(buf));
}

// ============================================================================
// COMMAND HANDLERS
// ============================================================================

static void handle_usb_command(const uint8_t* data, uint16_t len)
{
    (void)len;
    uint8_t cmd = data[0];
    uint8_t reply[8];

    switch (cmd) {
        case 0x01: {  // Request connection status + MAC
            reply[0] = 0x01;
            reply[1] = 0x00;
            reply[2] = 0x03;  // Pro Controller
            // MAC in reverse byte order
            for (int i = 0; i < 6; i++) reply[3 + i] = mac_addr[5 - i];
            queue_reply(0x81, reply, 9);
            break;
        }
        case 0x02:  // Handshake
            reply[0] = 0x02;
            queue_reply(0x81, reply, 1);
            break;
        case 0x03:  // Set faster baudrate (UART only — ack it)
            reply[0] = 0x03;
            queue_reply(0x81, reply, 1);
            break;
        case 0x04:  // Force USB HID only (no timeout) → start streaming
            usb_forced = true;
            break;
        case 0x05:  // Allow timeout / stop USB HID
            usb_forced = false;
            input_mode_full = false;
            break;
        default:
            break;
    }
}

static void handle_subcommand(const uint8_t* data, uint16_t len)
{
    // data: [0]=global packet number, [1..8]=rumble, [9]=subcmd, [10..]=args
    if (len < 10) return;
    rumble_update(&data[1]);

    uint8_t subcmd = data[9];
    const uint8_t* args = &data[10];

    switch (subcmd) {
        case 0x01: {  // Bluetooth manual pairing
            uint8_t payload[1] = { 0x03 };
            queue_subcmd_reply(0x81, subcmd, payload, sizeof(payload));
            break;
        }
        case 0x02: {  // Request device info
            uint8_t info[12];
            info[0] = 0x04; info[1] = 0x21;      // firmware 4.21
            info[2] = 0x03;                       // Pro Controller
            info[3] = 0x02;
            for (int i = 0; i < 6; i++) info[4 + i] = mac_addr[i];
            info[10] = 0x01;
            info[11] = 0x01;                      // use colors from SPI
            queue_subcmd_reply(0x82, subcmd, info, sizeof(info));
            break;
        }
        case 0x03:  // Set input report mode
            if (args[0] == 0x30) input_mode_full = true;
            queue_subcmd_reply(0x80, subcmd, NULL, 0);
            break;
        case 0x04:  // Trigger buttons elapsed time
            queue_subcmd_reply(0x83, subcmd, NULL, 0);
            break;
        case 0x08:  // Set shipment low power state
            queue_subcmd_reply(0x80, subcmd, NULL, 0);
            break;
        case 0x10: {  // SPI flash read
            uint32_t addr = (uint32_t)args[0] | ((uint32_t)args[1] << 8) |
                            ((uint32_t)args[2] << 16) | ((uint32_t)args[3] << 24);
            uint8_t rlen = args[4];
            if (rlen > 0x1D) rlen = 0x1D;
            uint8_t payload[5 + 0x1D];
            memcpy(payload, args, 5);  // echo addr + len
            spi_flash_read(addr, rlen, &payload[5]);
            queue_subcmd_reply(0x90, subcmd, payload, (uint8_t)(5 + rlen));
            break;
        }
        case 0x11:  // SPI flash write (pretend success)
            queue_subcmd_reply(0x80, subcmd, (const uint8_t[]){ 0x00 }, 1);
            break;
        case 0x21: {  // NFC/IR MCU configuration
            // Standard "MCU suspended" state reply
            static const uint8_t mcu_state[] = {
                0x01, 0x00, 0xFF, 0x00, 0x08, 0x00, 0x1B, 0x01,
            };
            queue_subcmd_reply(0xA0, subcmd, mcu_state, sizeof(mcu_state));
            break;
        }
        case 0x30:  // Set player lights
            player_lights = args[0];
            queue_subcmd_reply(0x80, subcmd, NULL, 0);
            break;
        case 0x50: {  // Get regulated voltage (battery)
            // Console maps voltage to the battery gauge (unit = 2.5mV).
            // Report the bridged pad's real level as 3.3V (0%) .. 4.2V (100%).
            uint16_t mv = 3300 + ((uint16_t)pad_battery_pct * 9);
            uint16_t units = (uint16_t)(((uint32_t)mv * 2) / 5);
            uint8_t volt[2] = { (uint8_t)(units & 0xFF), (uint8_t)(units >> 8) };
            queue_subcmd_reply(0xD0, subcmd, volt, sizeof(volt));
            break;
        }
        case 0x38:  // Set HOME light
        case 0x40:  // Enable/disable IMU
        case 0x41:  // IMU sensitivity
        case 0x48:  // Enable/disable vibration
        case 0x22:  // MCU state
        default:
            queue_subcmd_reply(0x80, subcmd, NULL, 0);
            break;
    }
}

// ============================================================================
// MODE INTERFACE IMPLEMENTATION
// ============================================================================

static void switchpro_mode_init(void)
{
    stick_lx = stick_ly = stick_rx = stick_ry = 0x800;
    btn_right = btn_shared = btn_left = 0;
    battery_nibble = 8;
    usb_forced = false;
    input_mode_full = false;
    report_timer = 0;
    pending_report_id = 0;
    rumble_left = rumble_right = 0;
    mac_init();
    printf("[switchpro] Pro Controller mode init (experimental)\n");
}

static bool switchpro_mode_is_ready(void)
{
    return tud_hid_ready();
}

static bool switchpro_mode_send_report(uint8_t player_index,
                                       const input_event_t* event,
                                       const profile_output_t* profile_out,
                                       uint32_t buttons)
{
    (void)player_index;

    // Buttons — position-based mapping (matches the plain Switch mode)
    uint8_t r = 0, s = 0, l = 0;
    if (buttons & JP_BUTTON_B3) r |= 0x01;  // B3 (left)   -> Y
    if (buttons & JP_BUTTON_B4) r |= 0x02;  // B4 (top)    -> X
    if (buttons & JP_BUTTON_B1) r |= 0x04;  // B1 (bottom) -> B
    if (buttons & JP_BUTTON_B2) r |= 0x08;  // B2 (right)  -> A
    if (buttons & JP_BUTTON_R1) r |= 0x40;  // R
    if (buttons & JP_BUTTON_R2) r |= 0x80;  // ZR
    if (buttons & JP_BUTTON_S1) s |= 0x01;  // Minus
    if (buttons & JP_BUTTON_S2) s |= 0x02;  // Plus
    if (buttons & JP_BUTTON_R3) s |= 0x04;  // R stick click
    if (buttons & JP_BUTTON_L3) s |= 0x08;  // L stick click
    if (buttons & JP_BUTTON_A1) s |= 0x10;  // Home
    if (buttons & JP_BUTTON_A2) s |= 0x20;  // Capture
    if (buttons & JP_BUTTON_DD) l |= 0x01;  // Down
    if (buttons & JP_BUTTON_DU) l |= 0x02;  // Up
    if (buttons & JP_BUTTON_DR) l |= 0x04;  // Right
    if (buttons & JP_BUTTON_DL) l |= 0x08;  // Left
    if (buttons & JP_BUTTON_L1) l |= 0x40;  // L
    if (buttons & JP_BUTTON_L2) l |= 0x80;  // ZL
    btn_right = r; btn_shared = s; btn_left = l;

    // Sticks: HID (0=up) → Switch 12-bit (0=down, 4095=up): invert Y
    stick_lx = (uint16_t)profile_out->left_x << 4;
    stick_ly = (uint16_t)(255 - profile_out->left_y) << 4;
    stick_rx = (uint16_t)profile_out->right_x << 4;
    stick_ry = (uint16_t)(255 - profile_out->right_y) << 4;

    // Battery passthrough from the bridged controller (0 = unknown → full)
    uint8_t lvl = event->battery_level;
    pad_battery_pct = (lvl == 0 || lvl > 100) ? 100 : lvl;
    battery_nibble = (lvl == 0) ? 8 : (lvl >= 75) ? 8 : (lvl >= 50) ? 6
                   : (lvl >= 25) ? 4 : 2;

    // Data is cached; the task() below transmits at a fixed rate so the
    // console always sees a steady 0x30 stream regardless of input pacing.
    return true;
}

static void switchpro_mode_task(void)
{
    if (!tud_hid_ready()) return;

    // Replies take priority over the input stream
    if (pending_report_id) {
        uint8_t id = pending_report_id;
        pending_report_id = 0;
        tud_hid_report(id, pending_data, sizeof(pending_data));
        return;
    }

    // Steady 0x30 input stream once the console enabled us
    if (usb_forced || input_mode_full) {
        uint32_t now = platform_time_ms();
        if (now - last_input_tx_ms >= INPUT_INTERVAL_MS) {
            last_input_tx_ms = now;
            send_input_report();
        }
    }
}

static void switchpro_mode_handle_output(uint8_t report_id, const uint8_t* data, uint16_t len)
{
    // OUT endpoint data arrives with the report ID as the first buffer byte
    // (TinyUSB passes report_id=0 for endpoint transfers)
    if (report_id == 0 && len > 0) {
        report_id = data[0];
        data++;
        len--;
    }
    if (len == 0) return;

    switch (report_id) {
        case 0x80:  // USB command
            handle_usb_command(data, len);
            break;
        case 0x01:  // Rumble + subcommand
            handle_subcommand(data, len);
            break;
        case 0x10:  // Rumble only
            if (len >= 9) rumble_update(&data[1]);
            break;
        default:
            break;
    }
}

static uint8_t switchpro_mode_get_rumble(void)
{
    return (rumble_left > rumble_right) ? rumble_left : rumble_right;
}

static bool switchpro_mode_get_feedback(output_feedback_t* fb)
{
    memset(fb, 0, sizeof(*fb));
    fb->rumble_left = rumble_left;
    fb->rumble_right = rumble_right;
    // Player number from the console's player-lights command (bits 0-3)
    uint8_t lights = player_lights & 0x0F;
    uint8_t player = 0;
    while (lights) { player++; lights >>= 1; }
    fb->led_player = player;
    return true;
}

static const uint8_t* switchpro_mode_get_device_descriptor(void)
{
    return (const uint8_t*)&switchpro_device_descriptor;
}

static const uint8_t* switchpro_mode_get_config_descriptor(void)
{
    return switchpro_config_descriptor;
}

static const uint8_t* switchpro_mode_get_report_descriptor(void)
{
    return switchpro_report_descriptor;
}

// ============================================================================
// MODE EXPORT
// ============================================================================

const usbd_mode_t switchpro_mode = {
    .name = "SwitchPro",
    .mode = USB_OUTPUT_MODE_SWITCH_PRO,

    .get_device_descriptor = switchpro_mode_get_device_descriptor,
    .get_config_descriptor = switchpro_mode_get_config_descriptor,
    .get_report_descriptor = switchpro_mode_get_report_descriptor,

    .init = switchpro_mode_init,
    .send_report = switchpro_mode_send_report,
    .is_ready = switchpro_mode_is_ready,

    .handle_output = switchpro_mode_handle_output,
    .get_rumble = switchpro_mode_get_rumble,
    .get_feedback = switchpro_mode_get_feedback,
    .get_report = NULL,
    .get_class_driver = NULL,
    .task = switchpro_mode_task,
};
