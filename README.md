# Joypad OS — Cardputer Edition

Turn an **M5Stack Cardputer** into a standalone Bluetooth LE → USB gamepad adapter. Pair a BLE controller (Xbox Series/One, 8BitDo, Switch 2 Pro, DS4/DualSense in BLE mode...) and plug the Cardputer into a PC, PS3/PS4, Switch, or Xbox 360 as a wired controller — with a full status screen, keyboard-driven settings menu, and speaker feedback, instead of a bare USB dongle.

This is a fork of [joypad-ai/joypad-os](https://github.com/joypad-ai/joypad-os) (the [Joypad OS](https://joypad.ai) firmware platform) that adds an M5Stack Cardputer board target on top of its existing `bt2usb` app. The branch is updated to the upstream **Joypad OS 2.5.0** release (VERSION `2.5.0`), keeping the Cardputer hardware support, status UI, settings menu and experimental Switch Pro mode built in this fork.

> **PS4 auth note:** upstream 2.5.0's local PS4 authentication is implemented only for RP2040/RP2350 targets. On the ESP32-S3 Cardputer it remains a compile-time stub (`esp/main/ps4_auth_stubs.c`), so the Cardputer does not perform local PS4 auth; the shared PS4 protocol fixes from 2.5.0 are included.

<p align="center">
  <a href="https://github.com/alvsconcelos/joypad-os-cardputer/blob/joypad-cardputer/LICENSE"><img src="https://img.shields.io/github/license/alvsconcelos/joypad-os-cardputer?style=for-the-badge" alt="License" /></a>
  <a href="https://github.com/joypad-ai/joypad-os"><img src="https://img.shields.io/badge/upstream-joypad--ai%2Fjoypad--os-blue?style=for-the-badge" alt="Upstream" /></a>
</p>

## What it does

- **BLE controller in → USB gamepad out**, in SInput, XInput, PS3, PS4, Switch, DInput, or Keyboard/Mouse mode (plus the DualSense and PS5 output modes brought in by upstream 2.5.0, and the experimental Switch Pro mode below)
- **Status TFT screen**: connected controller name, live analog stick/trigger view, both batteries (Cardputer's and the paired pad's), BLE scan/USB traffic indicators, mode-tinted UI
- **Settings menu** driven entirely from the built-in keyboard: pick USB output mode, remap profiles (e.g. swap A/B for Switch layout), adjust brightness/auto-dim/vibration level, disconnect the pad without unpairing it (so it can sleep when you're done)
- **Speaker chimes** on BLE connect/disconnect and USB plug-in
- **Experimental full Nintendo Switch Pro Controller emulation (Switch 1 only)** — the console recognizes it as a real Pro Controller (not a generic HID pad) and HD rumble (independent left/right) is decoded and forwarded to the bridged BLE controller
- **Upstream 2.5.0 improvements** carried into this branch include the latest PS4 protocol/auth fixes for supported targets, new upstream USB output modes, wireless policy controls, and other fixes listed in [`CHANGELOG.md`](CHANGELOG.md)

## Hardware

M5Stack Cardputer (M5StampS3 core, ESP32-S3, 8MB flash). Uses the onboard TFT, 56-key keyboard, NeoPixel LED, speaker, and battery ADC — no extra wiring needed.

## Build & Flash

Requires [ESP-IDF](https://docs.espressif.com/projects/esp-idf/) v6.0 (`make init-esp` sets it up).

```bash
make bt2usb_cardputer           # build
make uf2-bt2usb_cardputer       # build + generate .uf2 (TinyUF2 drag-and-drop)
make flash-bt2usb_cardputer     # build + flash via TinyUF2 drive (M5S3BOOT)
make flash-uf2-bt2usb_cardputer # build + copy the .uf2 to /Volumes/M5S3BOOT
```

The release artifact is `releases/joypad_os_<version>_bt2usb_cardputer.uf2` when built with `RELEASE_VERSION=2.5.0` (for example `releases/joypad_os_2.5.0_bt2usb_cardputer.uf2`); without `RELEASE_VERSION` the file is named with the short commit hash instead (`joypad_os_<commit>_bt2usb_cardputer.uf2`).

See [`docs/platforms/esp32.md`](docs/platforms/esp32.md) for TinyUF2 setup and full board details. A prebuilt `.bin` works with M5Burner / M5Launcher too.

## ⚠️ Disclaimer

**Built almost entirely with AI (Claude / Claude Code).** I don't have deep C/embedded experience — this is a hobby project where I described what I wanted and worked through the implementation with an AI assistant, testing everything on real hardware along the way. Read the code with that in mind.

**No warranty of any kind.** This touches USB descriptors, Bluetooth pairing, and vendor protocol emulation (including an experimental Switch Pro Controller clone) — use at your own risk. Not responsible for bricked boards, unpaired controllers, or anything else that goes sideways.

**Updates are best-effort.** I add things when I have time and feel like it — no roadmap, no SLA. The Switch Pro mode in particular is explicitly experimental and may have rough edges.

**Contributions welcome — tested ones.** Bug reports and PRs are appreciated, but please test on real hardware first. I'd rather merge less, working code than more, broken code I can't debug myself.

## Credits

Built on top of [Joypad OS](https://github.com/joypad-ai/joypad-os) by Robert Dale Smith and contributors — the underlying router, USB/BLE stack, display service, and every other output mode are theirs. Go check out the [original project](https://joypad.ai) and [docs](https://docs.joypad.ai/) if you want the full picture of what this firmware can do beyond the Cardputer.
