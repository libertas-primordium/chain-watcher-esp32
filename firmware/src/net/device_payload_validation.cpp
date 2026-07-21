// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/net/device_payload_validation.hpp"

namespace chainwatcher::net {

DeviceArrayFrameDisposition classify_device_array_frame(const DevicePollKind kind,
                                                        const ArrayFrameStatus status,
                                                        const bool timed_out) {
  if (timed_out) {
    return {DevicePollError::ResponseTimedOut, false, false};
  }
  switch (status) {
  case ArrayFrameStatus::Complete:
    return {DevicePollError::None, true, false};
  case ArrayFrameStatus::Empty:
    return kind == DevicePollKind::Projection
               ? DeviceArrayFrameDisposition{DevicePollError::None, false, true}
               : DeviceArrayFrameDisposition{DevicePollError::EmptyArray, false, false};
  case ArrayFrameStatus::TooLarge:
    return {DevicePollError::ResponseTooLarge, false, false};
  case ArrayFrameStatus::Truncated:
    return {DevicePollError::TruncatedJson, false, false};
  case ArrayFrameStatus::Reading:
  case ArrayFrameStatus::Invalid:
  case ArrayFrameStatus::TooDeep:
    return {DevicePollError::MalformedJson, false, false};
  }
  return {DevicePollError::MalformedJson, false, false};
}

bool device_projection_is_complete(const DeviceProjectedBlock& block) {
  return mempool_projection_is_complete(block);
}

bool device_projection_is_empty(const DeviceProjectedBlock& block) {
  return mempool_projection_is_empty(block);
}

bool device_confirmed_is_complete(const DeviceConfirmedBlock& block) {
  return mempool_confirmed_is_complete(block);
}

} // namespace chainwatcher::net
