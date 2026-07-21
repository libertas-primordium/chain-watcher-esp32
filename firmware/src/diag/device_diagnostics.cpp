#include "chainwatcher/diag/device_diagnostics.hpp"

#include <Arduino.h>

#if __has_include("build_info.hpp")
#include "build_info.hpp"
#endif

#ifndef CHAINWATCHER_VERSION
#define CHAINWATCHER_VERSION "0.1.0-alpha.1"
#endif
#ifndef CHAINWATCHER_GIT_REVISION
#define CHAINWATCHER_GIT_REVISION "unknown"
#endif
#ifndef CHAINWATCHER_GIT_DIRTY
#define CHAINWATCHER_GIT_DIRTY 0
#endif
#ifndef CHAINWATCHER_BUILD_TIMESTAMP
#define CHAINWATCHER_BUILD_TIMESTAMP "unknown"
#endif
#ifndef CHAINWATCHER_BOARD_PROFILE
#define CHAINWATCHER_BOARD_PROFILE "esp32dev-headless"
#endif
#ifndef CHAINWATCHER_PARTITION_LAYOUT
#define CHAINWATCHER_PARTITION_LAYOUT "prototype-4mb-v1"
#endif
#ifndef CHAINWATCHER_CONFIG_SCHEMA_VERSION
#define CHAINWATCHER_CONFIG_SCHEMA_VERSION 1
#endif

namespace chainwatcher::diag {
namespace {

bool uses_https(const char* value) {
  static constexpr char kPrefix[] = "https://";
  if (value == nullptr)
    return false;
  for (std::size_t index = 0U; index < sizeof(kPrefix) - 1U; ++index) {
    char actual = value[index];
    if (actual >= 'A' && actual <= 'Z') {
      actual = static_cast<char>(actual + ('a' - 'A'));
    }
    if (actual != kPrefix[index])
      return false;
  }
  return true;
}

} // namespace

void DeviceDiagnostics::print_boot() const {
  Serial.printf("{\"severity\":\"info\",\"component\":\"boot\","
                "\"event\":\"build_metadata\",\"version\":\"%s\","
                "\"revision\":\"%s\",\"dirty\":%s,\"timestamp\":\"%s\","
                "\"boardProfile\":\"%s\",\"partitionLayout\":\"%s\","
                "\"configurationSchema\":%d}\n",
                CHAINWATCHER_VERSION, CHAINWATCHER_GIT_REVISION,
                CHAINWATCHER_GIT_DIRTY ? "true" : "false", CHAINWATCHER_BUILD_TIMESTAMP,
                CHAINWATCHER_BOARD_PROFILE, CHAINWATCHER_PARTITION_LAYOUT,
                CHAINWATCHER_CONFIG_SCHEMA_VERSION);
  Serial.printf("{\"severity\":\"info\",\"component\":\"boot\","
                "\"event\":\"resources\",\"chip\":\"%s\","
                "\"flashBytes\":%lu,\"psramBytes\":%lu,"
                "\"freeHeap\":%lu,\"minimumFreeHeap\":%lu}\n",
                ESP.getChipModel(), static_cast<unsigned long>(ESP.getFlashChipSize()),
                static_cast<unsigned long>(ESP.getPsramSize()),
                static_cast<unsigned long>(ESP.getFreeHeap()),
                static_cast<unsigned long>(ESP.getMinFreeHeap()));
}

void DeviceDiagnostics::log(Severity severity, const char* component, const char* event) const {
  // Callers pass project-owned category constants only. Untrusted server text,
  // URLs, credentials, and complete configuration objects are never accepted.
  Serial.printf("{\"severity\":\"%s\",\"component\":\"%s\",\"event\":\"%s\"}\n",
                severity_name(severity), component, event);
}

void DeviceDiagnostics::log_connection(ConnectionStage stage, const char* category,
                                       bool recovered) const {
  Serial.printf("{\"severity\":\"%s\",\"component\":\"network\","
                "\"event\":\"connection_stage\",\"stage\":\"%s\","
                "\"category\":\"%s\",\"recovered\":%s}\n",
                recovered ? "info" : "warning", connection_stage_name(stage), category,
                recovered ? "true" : "false");
}

void DeviceDiagnostics::print_configuration_summary(
    const config::DeviceConfig& configuration) const {
  Serial.printf("{\"severity\":\"info\",\"component\":\"config\","
                "\"event\":\"active_summary\",\"schema\":%u,"
                "\"generation\":%lu,\"preset\":\"%s\","
                "\"work\":\"mempool_api\",\"chain\":\"mempool_api\","
                "\"eventSource\":\"%s\",\"network\":\"%s\","
                "\"transport\":\"%s\",\"provider\":\"%s\"}\n",
                static_cast<unsigned int>(configuration.schema_version),
                static_cast<unsigned long>(configuration.generation),
                config::preset_name(configuration.preset),
                configuration.advanced.event == config::SourceKind::MempoolPoolAttribution
                    ? "mempool_pool_attribution"
                    : "none",
                config::network_name(configuration.mempool.network),
                uses_https(configuration.mempool.base_url) ? "https" : "trusted_lan_http",
                config::is_mempool_space_url(configuration.mempool.base_url)
                    ? "public_explicit"
                    : "configured_compatible");
}

void DeviceDiagnostics::print_runtime_metrics(const RuntimeMetrics& metrics) const {
  Serial.printf("{\"severity\":\"info\",\"component\":\"runtime\","
                "\"event\":\"metrics\",\"sequence\":%llu,"
                "\"candidateAgeMs\":%lu,\"confirmedAgeMs\":%lu,"
                "\"queueDepth\":%lu,\"droppedCoalescible\":%lu,"
                "\"lastPayloadBytes\":%lu,\"mainStackHighWaterWords\":%lu,"
                "\"networkStackHighWaterWords\":%lu,\"freeHeap\":%lu,"
                "\"minimumFreeHeap\":%lu}\n",
                static_cast<unsigned long long>(metrics.state_sequence),
                static_cast<unsigned long>(metrics.candidate_age_ms),
                static_cast<unsigned long>(metrics.confirmed_age_ms),
                static_cast<unsigned long>(metrics.queue_depth),
                static_cast<unsigned long>(metrics.dropped_coalescible_updates),
                static_cast<unsigned long>(metrics.last_payload_bytes),
                static_cast<unsigned long>(metrics.main_stack_high_water_words),
                static_cast<unsigned long>(metrics.network_stack_high_water_words),
                static_cast<unsigned long>(ESP.getFreeHeap()),
                static_cast<unsigned long>(ESP.getMinFreeHeap()));
}

const char* DeviceDiagnostics::severity_name(Severity severity) {
  switch (severity) {
  case Severity::Debug:
    return "debug";
  case Severity::Info:
    return "info";
  case Severity::Warning:
    return "warning";
  case Severity::Error:
    return "error";
  }
  return "error";
}

const char* DeviceDiagnostics::connection_stage_name(ConnectionStage stage) {
  switch (stage) {
  case ConnectionStage::Idle:
    return "idle";
  case ConnectionStage::Wifi:
    return "wifi";
  case ConnectionStage::Dns:
    return "dns";
  case ConnectionStage::Tcp:
    return "tcp";
  case ConnectionStage::Tls:
    return "tls";
  case ConnectionStage::Http:
    return "http";
  case ConnectionStage::Schema:
    return "schema";
  case ConnectionStage::Ready:
    return "ready";
  case ConnectionStage::RateLimited:
    return "rate_limited";
  }
  return "unknown";
}

} // namespace chainwatcher::diag
