// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/render/layout.hpp"

#include <algorithm>

namespace chainwatcher {

BlockClockLayout calculate_layout(const int width, const int height) {
  BlockClockLayout layout;
  layout.orientation = width >= height ? LayoutOrientation::Landscape : LayoutOrientation::Portrait;
  layout.outer_margin = std::max(4, std::min(width, height) / 40);
  layout.pane_gap = std::max(4, layout.outer_margin);
  const int header_height = std::max(26, height / 10);
  const int footer_height = std::max(22, height / 11);
  layout.header = Rect{0, 0, width, header_height};
  layout.footer = Rect{0, height - footer_height, width, footer_height};
  const int content_y = header_height + layout.outer_margin;
  const int content_height = height - header_height - footer_height - 2 * layout.outer_margin;
  if (layout.orientation == LayoutOrientation::Landscape) {
    const int pane_width = (width - 2 * layout.outer_margin - layout.pane_gap) / 2;
    layout.candidate = Rect{layout.outer_margin, content_y, pane_width, content_height};
    layout.confirmed =
        Rect{layout.outer_margin + pane_width + layout.pane_gap, content_y,
             width - (layout.outer_margin + pane_width + layout.pane_gap) - layout.outer_margin,
             content_height};
  } else {
    const int pane_height = (content_height - layout.pane_gap) / 2;
    layout.candidate =
        Rect{layout.outer_margin, content_y, width - 2 * layout.outer_margin, pane_height};
    layout.confirmed =
        Rect{layout.outer_margin, content_y + pane_height + layout.pane_gap,
             width - 2 * layout.outer_margin, content_height - pane_height - layout.pane_gap};
  }
  const int label_clearance = std::min(28, std::max(18, content_height / 8));
  layout.overlay =
      Rect{layout.outer_margin, content_y + label_clearance, width - 2 * layout.outer_margin,
           std::max(1, content_height - label_clearance * 2)};
  return layout;
}

} // namespace chainwatcher
