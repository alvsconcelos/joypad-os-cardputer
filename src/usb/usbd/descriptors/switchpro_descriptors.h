// switchpro_descriptors.h - Nintendo Switch Pro Controller USB descriptors
// SPDX-License-Identifier: Apache-2.0
//
// EXPERIMENTAL: authentic Pro Controller emulation (VID 0x057E / PID 0x2009)
// with the full vendor protocol: 0x80 handshake, 0x01/0x10 output packets
// (rumble + subcommands), 0x21 subcommand replies and 0x30 input reports.
// Unlike the "Switch" (HORI Pokken) mode, the console treats this as a real
// Pro Controller and sends HD rumble data.
//
// Protocol reference: dekuNukem/Nintendo_Switch_Reverse_Engineering

#ifndef SWITCHPRO_DESCRIPTORS_H
#define SWITCHPRO_DESCRIPTORS_H

#include <stdint.h>
#include "tusb.h"

// ============================================================================
// USB IDENTIFIERS
// ============================================================================

#define SWITCHPRO_VID         0x057E  // Nintendo Co., Ltd.
#define SWITCHPRO_PID         0x2009  // Pro Controller
#define SWITCHPRO_BCD_DEVICE  0x0200

#define SWITCHPRO_MANUFACTURER "Nintendo Co., Ltd."
#define SWITCHPRO_PRODUCT      "Pro Controller"

// ============================================================================
// HID REPORT DESCRIPTOR (as read from a real Pro Controller over USB)
// ============================================================================

static const uint8_t switchpro_report_descriptor[] = {
    0x05, 0x01,        // Usage Page (Generic Desktop)
    0x15, 0x00,        // Logical Minimum (0)
    0x09, 0x04,        // Usage (Joystick)
    0xA1, 0x01,        // Collection (Application)
    0x85, 0x30,        //   Report ID (0x30) - full input report
    0x05, 0x01,        //   Usage Page (Generic Desktop)
    0x05, 0x09,        //   Usage Page (Button)
    0x19, 0x01,        //   Usage Minimum (1)
    0x29, 0x0A,        //   Usage Maximum (10)
    0x15, 0x00,        //   Logical Minimum (0)
    0x25, 0x01,        //   Logical Maximum (1)
    0x75, 0x01,        //   Report Size (1)
    0x95, 0x0A,        //   Report Count (10)
    0x55, 0x00,        //   Unit Exponent (0)
    0x65, 0x00,        //   Unit (None)
    0x81, 0x02,        //   Input (Data,Var,Abs)
    0x05, 0x09,        //   Usage Page (Button)
    0x19, 0x0B,        //   Usage Minimum (11)
    0x29, 0x0E,        //   Usage Maximum (14)
    0x15, 0x00,        //   Logical Minimum (0)
    0x25, 0x01,        //   Logical Maximum (1)
    0x75, 0x01,        //   Report Size (1)
    0x95, 0x04,        //   Report Count (4)
    0x81, 0x02,        //   Input (Data,Var,Abs)
    0x75, 0x01,        //   Report Size (1)
    0x95, 0x02,        //   Report Count (2)
    0x81, 0x03,        //   Input (Const,Var,Abs)
    0x0B, 0x01, 0x00, 0x01, 0x00,  //   Usage (Generic Desktop:Pointer)
    0xA1, 0x00,        //   Collection (Physical)
    0x0B, 0x30, 0x00, 0x01, 0x00,  //     Usage (X)
    0x0B, 0x31, 0x00, 0x01, 0x00,  //     Usage (Y)
    0x0B, 0x32, 0x00, 0x01, 0x00,  //     Usage (Z)
    0x0B, 0x35, 0x00, 0x01, 0x00,  //     Usage (Rz)
    0x15, 0x00,        //     Logical Minimum (0)
    0x27, 0xFF, 0xFF, 0x00, 0x00,  //     Logical Maximum (65535)
    0x75, 0x10,        //     Report Size (16)
    0x95, 0x04,        //     Report Count (4)
    0x81, 0x02,        //     Input (Data,Var,Abs)
    0xC0,              //   End Collection
    0x0B, 0x39, 0x00, 0x01, 0x00,  //   Usage (Hat switch)
    0x15, 0x00,        //   Logical Minimum (0)
    0x25, 0x07,        //   Logical Maximum (7)
    0x35, 0x00,        //   Physical Minimum (0)
    0x46, 0x3B, 0x01,  //   Physical Maximum (315)
    0x65, 0x14,        //   Unit (Eng Rot: Angular Pos)
    0x75, 0x04,        //   Report Size (4)
    0x95, 0x01,        //   Report Count (1)
    0x81, 0x02,        //   Input (Data,Var,Abs)
    0x05, 0x09,        //   Usage Page (Button)
    0x19, 0x0F,        //   Usage Minimum (15)
    0x29, 0x12,        //   Usage Maximum (18)
    0x15, 0x00,        //   Logical Minimum (0)
    0x25, 0x01,        //   Logical Maximum (1)
    0x75, 0x01,        //   Report Size (1)
    0x95, 0x04,        //   Report Count (4)
    0x81, 0x02,        //   Input (Data,Var,Abs)
    0x75, 0x08,        //   Report Size (8)
    0x95, 0x34,        //   Report Count (52)
    0x81, 0x03,        //   Input (Const,Var,Abs)
    0x06, 0x00, 0xFF,  //   Usage Page (Vendor Defined 0xFF00)
    0x85, 0x21,        //   Report ID (0x21) - subcommand reply
    0x09, 0x01,        //   Usage (0x01)
    0x75, 0x08,        //   Report Size (8)
    0x95, 0x3F,        //   Report Count (63)
    0x81, 0x03,        //   Input (Const,Var,Abs)
    0x85, 0x81,        //   Report ID (0x81) - 0x80 command reply
    0x09, 0x02,        //   Usage (0x02)
    0x75, 0x08,        //   Report Size (8)
    0x95, 0x3F,        //   Report Count (63)
    0x81, 0x03,        //   Input (Const,Var,Abs)
    0x85, 0x01,        //   Report ID (0x01) - rumble + subcommand
    0x09, 0x03,        //   Usage (0x03)
    0x75, 0x08,        //   Report Size (8)
    0x95, 0x3F,        //   Report Count (63)
    0x91, 0x83,        //   Output (Const,Var,Abs,Vol)
    0x85, 0x10,        //   Report ID (0x10) - rumble only
    0x09, 0x04,        //   Usage (0x04)
    0x75, 0x08,        //   Report Size (8)
    0x95, 0x3F,        //   Report Count (63)
    0x91, 0x83,        //   Output (Const,Var,Abs,Vol)
    0x85, 0x80,        //   Report ID (0x80) - host command
    0x09, 0x05,        //   Usage (0x05)
    0x75, 0x08,        //   Report Size (8)
    0x95, 0x3F,        //   Report Count (63)
    0x91, 0x83,        //   Output (Const,Var,Abs,Vol)
    0x85, 0x82,        //   Report ID (0x82)
    0x09, 0x06,        //   Usage (0x06)
    0x75, 0x08,        //   Report Size (8)
    0x95, 0x3F,        //   Report Count (63)
    0x91, 0x83,        //   Output (Const,Var,Abs,Vol)
    0xC0,              // End Collection
};

// ============================================================================
// DEVICE + CONFIGURATION DESCRIPTORS
// ============================================================================

static const tusb_desc_device_t switchpro_device_descriptor = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = 0x0200,
    .bDeviceClass       = 0x00,
    .bDeviceSubClass    = 0x00,
    .bDeviceProtocol    = 0x00,
    .bMaxPacketSize0    = 64,
    .idVendor           = SWITCHPRO_VID,
    .idProduct          = SWITCHPRO_PID,
    .bcdDevice          = SWITCHPRO_BCD_DEVICE,
    .iManufacturer      = 0x01,
    .iProduct           = 0x02,
    .iSerialNumber      = 0x03,
    .bNumConfigurations = 0x01
};

#define SWITCHPRO_CONFIG_TOTAL_LEN  (TUD_CONFIG_DESC_LEN + TUD_HID_INOUT_DESC_LEN)

static const uint8_t switchpro_config_descriptor[] = {
    // Config: 1 interface, self-powered off (bus powered), 500mA
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, SWITCHPRO_CONFIG_TOTAL_LEN, 0xA0, 250),

    // Interface (HID, no boot protocol)
    9, TUSB_DESC_INTERFACE, 0, 0, 2, TUSB_CLASS_HID, 0, 0, 0,

    // HID descriptor
    9, HID_DESC_TYPE_HID, U16_TO_U8S_LE(0x0111), 0, 1, HID_DESC_TYPE_REPORT,
    U16_TO_U8S_LE(sizeof(switchpro_report_descriptor)),

    // Endpoint OUT (rumble + subcommands from console)
    7, TUSB_DESC_ENDPOINT, 0x01, TUSB_XFER_INTERRUPT, U16_TO_U8S_LE(64), 8,

    // Endpoint IN (input reports / replies)
    7, TUSB_DESC_ENDPOINT, 0x81, TUSB_XFER_INTERRUPT, U16_TO_U8S_LE(64), 8,
};

#endif // SWITCHPRO_DESCRIPTORS_H
