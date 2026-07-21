# Hardware profiles

No physical display board is supported by this alpha. The only compile target,
`esp32dev_headless`, is a generic ESP32 development compatibility profile used
to exercise firmware lifecycle code without a display. It is not a claim that
every board sold as “ESP32 DevKit” is electrically identical or safe to flash.

## Why pins are not guessed

Lottery-miner products and ESP32 display boards often share enclosures, USB
bridges, or product names while changing display controller, power wiring,
backlight polarity, reset line, bus, and pins between revisions. A wrong
profile can produce a blank screen and may electrically contend with connected
hardware. VID/PID is a discovery hint, not a unique board identity.

The LovyanGFX adapter therefore remains a scaffold until hardware evidence
exists. Do not populate the template by copying a similar-looking board.

## Evidence required for a new profile

Provide:

1. exact product, PCB, and revision markings;
2. ESP32 family, detected chip revision, flash JEDEC identity/capacity, and
   PSRAM evidence;
3. display controller, resolution, color order/depth, bus type, pinout source,
   backlight polarity, reset behavior, rotation, and safe bus frequency;
4. buttons, touch, bootloader sequence, USB bridge/native USB behavior, and
   relevant VID/PID values;
5. photos with serial numbers, QR codes, Wi-Fi names, and private information
   removed;
6. successful profile build and factory flash;
7. portal, Wi-Fi recovery, rendering, rotation, brightness, and reset tests;
8. firmware size, minimum free heap, stack high-water marks, render duration,
   and a long-enough smoke/soak run to expose instability.

Use `firmware/boards/lovyangfx_profile_template.hpp` as a structural guide only
after those facts are known. Keep board dimensions and pins in the profile;
never leak them into normalized state or source adapters.

## Flasher integration

A release profile must also declare chip family, minimum flash size, partition
layout, artifact segments, and manual bootloader guidance. USB metadata cannot
silently choose a display profile. The flasher detects the ROM chip, rejects a
family mismatch, and requires confirmation when identification is ambiguous.

Compatible-update preservation requires an exact declared partition-layout and
configuration-schema compatibility match. The manifest core enforces that
policy, but no compatible-update workflow is offered or hardware-tested yet;
use factory installation in explicit Developer Image mode.
