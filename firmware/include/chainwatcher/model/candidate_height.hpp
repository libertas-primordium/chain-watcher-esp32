// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <limits>
#include <optional>

#include "chainwatcher/model/types.hpp"

namespace chainwatcher {

// Projection height is derived data. A retained but stale/failed chain tip is
// not coherent evidence for the next height, so callers must omit the height
// capability until the confirmed source recovers.
[[nodiscard]] inline std::optional<BlockHeight>
derive_projected_height(const ConfirmedBlock* confirmed_tip) {
  if (confirmed_tip == nullptr || !confirmed_tip->valid ||
      confirmed_tip->freshness != Freshness::Fresh ||
      confirmed_tip->height.value == std::numeric_limits<std::uint32_t>::max()) {
    return std::nullopt;
  }
  return BlockHeight{confirmed_tip->height.value + 1U};
}

} // namespace chainwatcher
