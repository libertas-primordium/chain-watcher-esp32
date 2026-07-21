// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <string_view>

#include "lovyangfx_profile_template.hpp"

namespace chainwatcher::board {

enum class LovyanGfxAdapterAvailability : std::uint8_t {
  UnsupportedMissingVerifiedProfile,
  Ready,
};

// This typed scaffold is deliberately not an ICanvas implementation: creating
// a drawable adapter without a verified controller and bus profile would make
// an unsupported board appear usable. A concrete profile must supply the
// LovyanGFX device and then implement ICanvas against that configured device.
class LovyanGfxCanvasAdapter {
public:
  LovyanGfxCanvasAdapter() = delete;

  static constexpr LovyanGfxAdapterAvailability availability() {
    return LovyanGfxAdapterAvailability::UnsupportedMissingVerifiedProfile;
  }

  static constexpr std::string_view unsupported_reason() {
    return "unsupported_in_prototype: no display controller or pinout is verified";
  }
};

static_assert(kLovyanGfxTemplateStatus == LovyanGfxProfileStatus::UnsupportedUntilPinsAreVerified,
              "the template must remain unavailable until its hardware is verified");

} // namespace chainwatcher::board
