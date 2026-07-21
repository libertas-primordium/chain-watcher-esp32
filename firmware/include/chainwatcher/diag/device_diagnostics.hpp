#pragma once

#include <cstddef>
#include <cstdint>

#include "chainwatcher/config/device_config.hpp"

namespace chainwatcher::diag {

enum class Severity : std::uint8_t {
  Debug,
  Info,
  Warning,
  Error,
};

enum class ConnectionStage : std::uint8_t {
  Idle,
  Wifi,
  Dns,
  Tcp,
  Tls,
  Http,
  Schema,
  Ready,
  RateLimited,
};

struct RuntimeMetrics {
  std::uint64_t state_sequence{0U};
  std::uint32_t candidate_age_ms{0U};
  std::uint32_t confirmed_age_ms{0U};
  std::uint32_t queue_depth{0U};
  std::uint32_t dropped_coalescible_updates{0U};
  std::uint32_t last_payload_bytes{0U};
  std::uint32_t main_stack_high_water_words{0U};
  std::uint32_t network_stack_high_water_words{0U};
};

class DeviceDiagnostics {
public:
  void print_boot() const;
  void log(Severity severity, const char* component, const char* event) const;
  void log_connection(ConnectionStage stage, const char* category, bool recovered) const;
  void print_configuration_summary(const config::DeviceConfig& configuration) const;
  void print_runtime_metrics(const RuntimeMetrics& metrics) const;

  static const char* severity_name(Severity severity);
  static const char* connection_stage_name(ConnectionStage stage);
};

} // namespace chainwatcher::diag
