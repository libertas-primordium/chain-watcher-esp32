#pragma once

#include <cstddef>
#include <cstdint>

#include <Preferences.h>

#include "chainwatcher/config/device_config.hpp"
#include "chainwatcher/config/persistence_policy.hpp"

namespace chainwatcher::config {

class PreferencesConfigStore {
public:
  PreferencesConfigStore() = default;
  ~PreferencesConfigStore();

  PreferencesConfigStore(const PreferencesConfigStore&) = delete;
  PreferencesConfigStore& operator=(const PreferencesConfigStore&) = delete;

  StoreStatus begin();
  void end();
  StoreStatus load_active(DeviceConfig& output);
  StoreStatus load_staged(DeviceConfig& output);
  StoreStatus stage(const DeviceConfig& proposed, DeviceConfig& staged_output);
  StoreStatus promote(DeviceConfig& promoted_output);
  StoreStatus discard_staged();
  StoreStatus factory_reset();
  StoreStatus advance_active_tls_clock_floor(std::uint32_t epoch, DeviceConfig& updated_output);
  StoreStatus advance_staged_tls_clock_floor(std::uint32_t epoch, DeviceConfig& updated_output);

private:
  static constexpr std::size_t kMaximumRecordBytes = 640U;

  StoreStatus load_record(const char* key, DeviceConfig& output);
  StoreStatus write_record(const char* key, const DeviceConfig& config);
  StoreStatus advance_tls_clock_floor(const char* key, std::uint32_t epoch,
                                      DeviceConfig& updated_output);
  static bool encode_record(const DeviceConfig& config, std::uint8_t* destination,
                            std::size_t capacity, std::size_t& encoded_size);
  static StoreStatus decode_record(const std::uint8_t* record, std::size_t record_size,
                                   DeviceConfig& output);

  Preferences preferences_{};
  bool open_{false};
  bool active_from_previous_{false};
};

} // namespace chainwatcher::config
