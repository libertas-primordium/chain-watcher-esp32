// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "chainwatcher/render/canvas.hpp"

namespace chainwatcher {

enum class LayoutOrientation : std::uint8_t { Landscape, Portrait };

struct BlockClockLayout {
  LayoutOrientation orientation{LayoutOrientation::Landscape};
  Rect header;
  Rect candidate;
  Rect confirmed;
  Rect footer;
  Rect overlay;
  int outer_margin{0};
  int pane_gap{0};
};

[[nodiscard]] BlockClockLayout calculate_layout(int width, int height);

} // namespace chainwatcher
