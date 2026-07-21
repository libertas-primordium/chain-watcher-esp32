#pragma once

#include <cstdint>

namespace chainwatcher::board {

enum class DisplayAvailability : std::uint8_t {
  None,
  RequiresHardwareDefinition,
  Configured,
};

struct BoardProfile {
  const char* id;
  const char* chip_family;
  std::uint32_t minimum_flash_bytes;
  const char* partition_layout_id;
  DisplayAvailability display;
  std::uint16_t display_width;
  std::uint16_t display_height;
  bool has_psram;
  bool has_setup_button;
  bool has_factory_reset_button;
};

constexpr bool is_release_display_profile(const BoardProfile& profile) {
  return profile.display == DisplayAvailability::Configured && profile.display_width != 0U &&
         profile.display_height != 0U;
}

constexpr bool profile_text_equal(const char* lhs, const char* rhs) {
  if (lhs == nullptr || rhs == nullptr)
    return lhs == rhs;
  while (*lhs != '\0' && *rhs != '\0') {
    if (*lhs != *rhs)
      return false;
    ++lhs;
    ++rhs;
  }
  return *lhs == *rhs;
}

} // namespace chainwatcher::board
