// profiles.h - BT2USB App Profiles
// SPDX-License-Identifier: Apache-2.0
//
// Button remap profiles for the USB device output. Selected from the
// settings menu on boards with a status display (Cardputer); persisted
// to flash by profile_set_active().

#ifndef BT2USB_PROFILES_H
#define BT2USB_PROFILES_H

#include "core/services/profiles/profile.h"
#include "core/buttons.h"

// Nintendo layout: swap A/B and X/Y so an Xbox-layout pad matches the
// button positions the console UI asks for (useful in Switch mode).
static const button_map_entry_t bt2usb_nintendo_map[] = {
    MAP_BUTTON(JP_BUTTON_B1, JP_BUTTON_B2),   // A (Xbox) -> B position
    MAP_BUTTON(JP_BUTTON_B2, JP_BUTTON_B1),   // B (Xbox) -> A position
    MAP_BUTTON(JP_BUTTON_B3, JP_BUTTON_B4),   // X (Xbox) -> Y position
    MAP_BUTTON(JP_BUTTON_B4, JP_BUTTON_B3),   // Y (Xbox) -> X position
};

// Bumpers and triggers swapped (L1<->L2, R1<->R2) — some games/retro
// setups expect the digital shoulder on the trigger position.
static const button_map_entry_t bt2usb_swap_shoulders_map[] = {
    MAP_BUTTON(JP_BUTTON_L1, JP_BUTTON_L2),
    MAP_BUTTON(JP_BUTTON_L2, JP_BUTTON_L1),
    MAP_BUTTON(JP_BUTTON_R1, JP_BUTTON_R2),
    MAP_BUTTON(JP_BUTTON_R2, JP_BUTTON_R1),
};

static const profile_t bt2usb_profiles[] = {
    {
        .name = "Default",
        .description = "Straight passthrough",
        .button_map = NULL,
        .button_map_count = 0,
        .combo_map = NULL,
        .combo_map_count = 0,
        PROFILE_TRIGGERS_DEFAULT,
        PROFILE_ANALOG_DEFAULT,
        .adaptive_triggers = false,
    },
    {
        .name = "Nintendo",
        .description = "Swap A/B and X/Y (Switch layout)",
        .button_map = bt2usb_nintendo_map,
        .button_map_count = sizeof(bt2usb_nintendo_map) / sizeof(bt2usb_nintendo_map[0]),
        .combo_map = NULL,
        .combo_map_count = 0,
        PROFILE_TRIGGERS_DEFAULT,
        PROFILE_ANALOG_DEFAULT,
        .adaptive_triggers = false,
    },
    {
        .name = "SwapTrig",
        .description = "Swap bumpers and triggers",
        .button_map = bt2usb_swap_shoulders_map,
        .button_map_count = sizeof(bt2usb_swap_shoulders_map) / sizeof(bt2usb_swap_shoulders_map[0]),
        .combo_map = NULL,
        .combo_map_count = 0,
        PROFILE_TRIGGERS_DEFAULT,
        PROFILE_ANALOG_DEFAULT,
        .adaptive_triggers = false,
    },
};

static const profile_set_t bt2usb_profile_set = {
    .profiles = bt2usb_profiles,
    .profile_count = sizeof(bt2usb_profiles) / sizeof(bt2usb_profiles[0]),
    .default_index = 0,
};

#endif // BT2USB_PROFILES_H
