// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "chainwatcher/net/device_mempool_client.hpp"

namespace chainwatcher::net {

class DevicePollFlightTracker {
public:
  void mark_submitted(bool projection, bool confirmed) {
    projection_in_flight_ = projection_in_flight_ || projection;
    confirmed_in_flight_ = confirmed_in_flight_ || confirmed;
  }
  void complete(DevicePollKind kind) {
    if (kind == DevicePollKind::Projection) {
      projection_in_flight_ = false;
    } else {
      confirmed_in_flight_ = false;
    }
  }
  bool projection_in_flight() const {
    return projection_in_flight_;
  }
  bool confirmed_in_flight() const {
    return confirmed_in_flight_;
  }
  void reset() {
    projection_in_flight_ = false;
    confirmed_in_flight_ = false;
  }

private:
  bool projection_in_flight_{false};
  bool confirmed_in_flight_{false};
};

class DeviceRuntimeGenerationGate {
public:
  [[nodiscard]] std::uint32_t current() const {
    return generation_;
  }
  [[nodiscard]] bool accepts(const std::uint32_t generation) const {
    return generation != 0U && generation == generation_;
  }
  void invalidate() {
    ++generation_;
    if (generation_ == 0U)
      generation_ = 1U;
  }

private:
  std::uint32_t generation_{1U};
};

} // namespace chainwatcher::net
