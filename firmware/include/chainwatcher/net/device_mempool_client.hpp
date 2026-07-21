#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "chainwatcher/config/device_config.hpp"
#include "chainwatcher/net/mempool_payload.hpp"

namespace chainwatcher::net {

enum class DevicePollKind : std::uint8_t {
  Projection,
  Confirmed,
};

enum class DevicePollStage : std::uint8_t {
  None,
  Validation,
  Wifi,
  Dns,
  Tcp,
  Tls,
  Http,
  Schema,
};

enum class DevicePollError : std::uint8_t {
  None,
  InvalidConfiguration,
  WifiUnavailable,
  UrlTooLong,
  DnsFailed,
  UntrustedResolvedAddress,
  TlsVerificationFailed,
  TransportFailed,
  HttpStatus,
  RateLimited,
  ResponseTooLarge,
  ResponseTimedOut,
  InvalidResponseHeader,
  InvalidRetryAfter,
  EmptyArray,
  TruncatedJson,
  MalformedJson,
  InvalidSchema,
  InsufficientMemory,
};

using DeviceProjectedBlock = MempoolProjectionPayload;
using DeviceConfirmedBlock = MempoolConfirmedPayload;

struct DevicePollResult {
  DevicePollKind kind{DevicePollKind::Projection};
  DevicePollError error{DevicePollError::None};
  DevicePollStage failure_stage{DevicePollStage::None};
  std::uint16_t http_status{0U};
  std::uint32_t retry_after_seconds{0U};
  std::uint32_t bytes_read{0U};
  std::uint32_t elapsed_ms{0U};
  std::uint32_t authenticated_time_unix{0U};
  DeviceProjectedBlock projection{};
  DeviceConfirmedBlock confirmed{};

  bool ok() const {
    return error == DevicePollError::None;
  }
};

class DeviceMempoolClient {
public:
  DevicePollResult fetch_projection(const config::MempoolApiConfig& configuration);
  DevicePollResult fetch_confirmed(const config::MempoolApiConfig& configuration);

  static bool build_endpoint_url(const config::MempoolApiConfig& configuration, DevicePollKind kind,
                                 char* output, std::size_t output_capacity);
  static const char* error_name(DevicePollError error);

private:
  DevicePollResult fetch(const config::MempoolApiConfig& configuration, DevicePollKind kind);

  // The response capture is object lifetime storage, not FreeRTOS task-stack
  // storage. Only the single serialized network worker accesses this client.
  std::array<char, kMaximumMempoolObjectBytes> object_buffer_{};
};

} // namespace chainwatcher::net
