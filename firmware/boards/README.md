# Hardware profiles

`esp32dev_headless` is a generic development target. It deliberately assigns no
display, backlight, touch, or button pins and is not listed as retail hardware.

Before adding a LovyanGFX profile, record and independently verify:

- exact product and PCB revision markings;
- ESP32 family, detected flash size, and PSRAM;
- display controller, resolution, bus type, and color order;
- MOSI, MISO (if used), clock, chip-select, data/command, and reset pins;
- backlight pin, polarity, and safe startup level;
- safe bus clock and display rotation;
- setup/factory-reset button pins and active levels;
- USB bridge/native USB behavior and manual bootloader sequence.

Then create a concrete profile from `lovyangfx_profile_template.hpp`, add
compile coverage, capture simulator and physical-display evidence, and record a
real-hardware flash/render test. USB VID/PID alone is not enough to identify a
display board.

