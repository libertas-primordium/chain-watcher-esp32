// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>

namespace chainwatcher::config {

enum class StoreStatus : std::uint8_t {
  Ok,
  CommittedCleanupPending,
  NotFound,
  InvalidRecord,
  UnsupportedSchema,
  StorageError,
  NoStagedConfiguration,
};

// The active-slot write is the promotion commit point. Failure to remove the
// now-stale staged slot after that point is reportable, but cannot make the
// caller behave as though the active write did not happen.
constexpr StoreStatus promotion_status_after_commit(StoreStatus staged_cleanup_status) {
  return staged_cleanup_status == StoreStatus::Ok ? StoreStatus::Ok
                                                  : StoreStatus::CommittedCleanupPending;
}

constexpr bool promotion_committed(StoreStatus status) {
  return status == StoreStatus::Ok || status == StoreStatus::CommittedCleanupPending;
}

} // namespace chainwatcher::config
