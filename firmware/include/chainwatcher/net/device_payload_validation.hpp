// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "chainwatcher/net/array_object_framer.hpp"
#include "chainwatcher/net/device_mempool_client.hpp"

namespace chainwatcher::net {

struct DeviceArrayFrameDisposition {
  DevicePollError error{DevicePollError::MalformedJson};
  bool parse_first_object{false};
  bool empty_projection{false};
};

[[nodiscard]] DeviceArrayFrameDisposition
classify_device_array_frame(DevicePollKind kind, ArrayFrameStatus status, bool timed_out);

[[nodiscard]] bool device_projection_is_complete(const DeviceProjectedBlock& block);
[[nodiscard]] bool device_projection_is_empty(const DeviceProjectedBlock& block);
[[nodiscard]] bool device_confirmed_is_complete(const DeviceConfirmedBlock& block);

} // namespace chainwatcher::net
