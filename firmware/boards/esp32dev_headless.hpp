#pragma once

#include "board_profile.hpp"

namespace chainwatcher::board {

// Development compatibility target only. Generic ESP32 boards do not identify
// a display controller or its wiring, so every display-related capability is
// intentionally absent.
inline constexpr BoardProfile kEsp32DevHeadless{
    "esp32dev-headless",
    "esp32",
    4U * 1024U * 1024U,
    "prototype-4mb-v1",
    DisplayAvailability::None,
    0U,
    0U,
    false,
    false,
    false,
};

} // namespace chainwatcher::board
