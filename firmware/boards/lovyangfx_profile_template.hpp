#pragma once

#include "board_profile.hpp"

namespace chainwatcher::board {

// Copy this shape into a new, evidence-backed profile. Do not enable this
// template or substitute guessed GPIO values.
struct LovyanGfxProfileDefinition {
  const char* profile_id;
  const char* display_controller;
  std::uint16_t width;
  std::uint16_t height;
  std::int16_t pin_mosi;
  std::int16_t pin_miso;
  std::int16_t pin_sclk;
  std::int16_t pin_cs;
  std::int16_t pin_dc;
  std::int16_t pin_reset;
  std::int16_t pin_backlight;
  bool backlight_active_high;
  std::uint32_t write_frequency_hz;
};

enum class LovyanGfxProfileStatus : std::uint8_t {
  UnsupportedUntilPinsAreVerified,
  Ready,
};

inline constexpr LovyanGfxProfileStatus kLovyanGfxTemplateStatus =
    LovyanGfxProfileStatus::UnsupportedUntilPinsAreVerified;

} // namespace chainwatcher::board
