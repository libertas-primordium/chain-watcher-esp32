#include "chainwatcher/net/device_mempool_client.hpp"

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>
#include <mbedtls/x509.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <lwip/sockets.h>
#include <string_view>

#include "chainwatcher/config/tls_clock.hpp"
#include "chainwatcher/net/array_object_framer.hpp"
#include "chainwatcher/net/bounded_http_endpoint.hpp"
#include "chainwatcher/net/bounded_http_response.hpp"
#include "chainwatcher/net/chunked_body_decoder.hpp"
#include "chainwatcher/net/device_payload_validation.hpp"
#include "chainwatcher/net/request_deadline.hpp"
#include "chainwatcher/net/retry_after.hpp"

namespace chainwatcher::net {
namespace {

constexpr std::uint32_t kConnectTimeoutMs = 5000U;
constexpr std::uint32_t kInactivityTimeoutMs = 3000U;
constexpr std::uint32_t kMinimumDecodeFreeHeapBytes = 16U * 1024U;

// Public trust anchor used by the explicitly offered mempool.space prototype
// preset as of this alpha. Hostname verification remains enabled. A different
// HTTPS provider whose chain does not terminate at this root fails closed; a
// future profile can add a reviewed public/custom trust bundle without changing
// the transport policy.
constexpr char kUserTrustRsaRoot[] = R"PEM(-----BEGIN CERTIFICATE-----
MIIF3jCCA8agAwIBAgIQAf1tMPyjylGoG7xkDjUDLTANBgkqhkiG9w0BAQwFADCB
iDELMAkGA1UEBhMCVVMxEzARBgNVBAgTCk5ldyBKZXJzZXkxFDASBgNVBAcTC0pl
cnNleSBDaXR5MR4wHAYDVQQKExVUaGUgVVNFUlRSVVNUIE5ldHdvcmsxLjAsBgNV
BAMTJVVTRVJUcnVzdCBSU0EgQ2VydGlmaWNhdGlvbiBBdXRob3JpdHkwHhcNMTAw
MjAxMDAwMDAwWhcNMzgwMTE4MjM1OTU5WjCBiDELMAkGA1UEBhMCVVMxEzARBgNV
BAgTCk5ldyBKZXJzZXkxFDASBgNVBAcTC0plcnNleSBDaXR5MR4wHAYDVQQKExVU
aGUgVVNFUlRSVVNUIE5ldHdvcmsxLjAsBgNVBAMTJVVTRVJUcnVzdCBSU0EgQ2Vy
dGlmaWNhdGlvbiBBdXRob3JpdHkwggIiMA0GCSqGSIb3DQEBAQUAA4ICDwAwggIK
AoICAQCAEmUXNg7D2wiz0KxXDXbtzSfTTK1Qg2HiqiBNCS1kCdzOiZ/MPans9s/B
3PHTsdZ7NygRK0faOca8Ohm0X6a9fZ2jY0K2dvKpOyuR+OJv0OwWIJAJPuLodMkY
tJHUYmTbf6MG8YgYapAiPLz+E/CHFHv25B+O1ORRxhFnRghRy4YUVD+8M/5+bJz/
Fp0YvVGONaanZshyZ9shZrHUm3gDwFA66Mzw3LyeTP6vBZY1H1dat//O+T23LLb2
VN3I5xI6Ta5MirdcmrS3ID3KfyI0rn47aGYBROcBTkZTmzNg95S+UzeQc0PzMsNT
79uq/nROacdrjGCT3sTHDN/hMq7MkztReJVni+49Vv4M0GkPGw/zJSZrM233bkf6
c0Plfg6lZrEpfDKEY1WJxA3Bk1QwGROs0303p+tdOmw1XNtB1xLaqUkL39iAigmT
Yo61Zs8liM2EuLE/pDkP2QKe6xJMlXzzawWpXhaDzLhn4ugTncxbgtNMs+1b/97l
c6wjOy0AvzVVdAlJ2ElYGn+SNuZRkg7zJn0cTRe8yexDJtC/QV9AqURE9JnnV4ee
UB9XVKg+/XRjL7FQZQnmWEIuQxpMtPAlR1n6BB6T1CZGSlCBst6+eLf8ZxXhyVeE
Hg9j1uliutZfVS7qXMYoCAQlObgOK6nyTJccBz8NUvXt7y+CDwIDAQABo0IwQDAd
BgNVHQ4EFgQUU3m/WqorSs9UgOHYm8Cd8rIDZsswDgYDVR0PAQH/BAQDAgEGMA8G
A1UdEwEB/wQFMAMBAf8wDQYJKoZIhvcNAQEMBQADggIBAFzUfA3P9wF9QZllDHPF
Up/L+M+ZBn8b2kMVn54CVVeWFPFSPCeHlCjtHzoBN6J2/FNQwISbxmtOuowhT6KO
VWKR82kV2LyI48SqC/3vqOlLVSoGIG1VeCkZ7l8wXEskEVX/JJpuXior7gtNn3/3
ATiUFJVDBwn7YKnuHKsSjKCaXqeYalltiz8I+8jRRa8YFWSQEg9zKC7F4iRO/Fjs
8PRF/iKz6y+O0tlFYQXBl2+odnKPi4w2r78NBc5xjeambx9spnFixdjQg3IM8WcR
iQycE0xyNN+81XHfqnHd4blsjDwSXWXavVcStkNr/+XeTWYRUc+ZruwXtuhxkYze
Sf7dNXGiFSeUHM9h4ya7b6NnJSFd5t0dCy5oGzuCr+yDZ4XUmFF0sbmZgIn/f3gZ
XHlKYC6SQK5MNyosycdiyA5d9zZbyuAlJQG03RoHnHcAP9Dc1ew91Pq7P8yF1m9/
qS3fuQL39ZeatTXaw2ewh0qpKJ4jjv9cJ2vhsE/zB+4ALtRZh8tSQZXq9EfX7mRB
VXyNWQKV3WKdwrnuWih0hKWbt5DHDAff9Yk2dDLWKMGwsAvgnEzDHNb842m1R0aB
L6KCq9NjRHDEjf8tM7qtj3u1cIiuPhnPQCjY/MiQu12ZIvVS5ljFH4gxQ+6IHdfG
jjxDah2nGN59PRbxYvnKkKj9
-----END CERTIFICATE-----
)PEM";

ArrayFrameStatus extract_first_array_object(Client& stream, const RequestDeadline& deadline,
                                            bool has_content_length, std::size_t content_length,
                                            bool chunked_transfer, char* output,
                                            std::size_t output_capacity, std::uint32_t& bytes_read,
                                            bool& timed_out, bool& invalid_body_framing,
                                            bool& framing_too_large,
                                            std::uint32_t maximum_blocking_call_ms) {
  std::uint32_t last_progress = millis();
  FirstObjectArrayFramer framer(output, output_capacity, kMaximumMempoolResponseBytes);
  BoundedChunkedBodyDecoder chunked;
  bytes_read = 0U;
  timed_out = false;
  invalid_body_framing = false;
  framing_too_large = false;

  while (true) {
    const std::uint32_t before_read = millis();
    if (deadline.expired(before_read)) {
      timed_out = true;
      return ArrayFrameStatus::Truncated;
    }
    if (!chunked_transfer && has_content_length && framer.bytes_seen() == content_length) {
      bytes_read = static_cast<std::uint32_t>(framer.bytes_seen());
      return framer.finish();
    }
    bool made_progress = false;
    while (true) {
      if (maximum_blocking_call_ms != 0U &&
          deadline.remaining_ms(millis()) < maximum_blocking_call_ms) {
        timed_out = true;
        return ArrayFrameStatus::Truncated;
      }
      if (stream.available() <= 0)
        break;
      if (deadline.expired(millis())) {
        timed_out = true;
        return ArrayFrameStatus::Truncated;
      }
      const int input = stream.read();
      if (input < 0)
        break;
      made_progress = true;
      last_progress = millis();
      char decoded = static_cast<char>(input);
      bool has_decoded_byte = true;
      if (chunked_transfer) {
        const ChunkedByteResult decoded_result = chunked.push(decoded);
        if (decoded_result.status == ChunkedBodyStatus::Complete) {
          bytes_read = static_cast<std::uint32_t>(framer.bytes_seen());
          return framer.finish();
        }
        if (decoded_result.status != ChunkedBodyStatus::Reading) {
          framing_too_large = decoded_result.status == ChunkedBodyStatus::ChunkTooLarge ||
                              decoded_result.status == ChunkedBodyStatus::BodyTooLarge ||
                              decoded_result.status == ChunkedBodyStatus::TooManyChunks ||
                              decoded_result.status == ChunkedBodyStatus::MetadataTooLarge ||
                              decoded_result.status == ChunkedBodyStatus::TrailerTooLarge ||
                              decoded_result.status == ChunkedBodyStatus::TooManyTrailers ||
                              decoded_result.status == ChunkedBodyStatus::LineTooLong;
          invalid_body_framing = !framing_too_large;
          return ArrayFrameStatus::Truncated;
        }
        has_decoded_byte = decoded_result.has_decoded_byte;
        decoded = decoded_result.decoded_byte;
      }
      if (!has_decoded_byte)
        continue;
      const ArrayFrameStatus framed = framer.push(decoded);
      bytes_read = static_cast<std::uint32_t>(framer.bytes_seen());
      if (framed != ArrayFrameStatus::Reading)
        return framed;
      if (!chunked_transfer && has_content_length && framer.bytes_seen() == content_length) {
        return framer.finish();
      }
    }

    if (made_progress)
      continue;
    if (maximum_blocking_call_ms != 0U &&
        deadline.remaining_ms(millis()) < maximum_blocking_call_ms) {
      timed_out = true;
      return ArrayFrameStatus::Truncated;
    }
    if (!stream.connected() && stream.available() == 0) {
      if (chunked_transfer) {
        invalid_body_framing = chunked.finish() != ChunkedBodyStatus::Complete;
        return ArrayFrameStatus::Truncated;
      }
      if (has_content_length && framer.bytes_seen() != content_length) {
        return ArrayFrameStatus::Truncated;
      }
      return framer.finish();
    }
    const PollDelayDecision wait =
        bounded_poll_delay(deadline, millis(), last_progress, kInactivityTimeoutMs);
    if (wait.total_expired || wait.inactivity_expired) {
      timed_out = true;
      return ArrayFrameStatus::Truncated;
    }
    if (wait.delay_ms != 0U)
      delay(wait.delay_ms);
  }
}

enum class DeviceIoStatus : std::uint8_t {
  Ok,
  TimedOut,
  Failed,
};

DeviceIoStatus write_all(Client& stream, const char* data, std::size_t size,
                         const RequestDeadline& deadline, std::uint32_t maximum_blocking_call_ms) {
  std::size_t written = 0U;
  std::uint32_t last_progress = millis();
  while (written < size) {
    if (maximum_blocking_call_ms != 0U &&
        deadline.remaining_ms(millis()) < maximum_blocking_call_ms) {
      return DeviceIoStatus::TimedOut;
    }
    if (deadline.expired(millis()))
      return DeviceIoStatus::TimedOut;
    const std::size_t count =
        stream.write(reinterpret_cast<const std::uint8_t*>(data + written), size - written);
    if (deadline.expired(millis()))
      return DeviceIoStatus::TimedOut;
    if (count != 0U) {
      written += count;
      last_progress = millis();
      continue;
    }
    if (!stream.connected())
      return DeviceIoStatus::Failed;
    const PollDelayDecision wait =
        bounded_poll_delay(deadline, millis(), last_progress, kInactivityTimeoutMs);
    if (wait.total_expired || wait.inactivity_expired) {
      return DeviceIoStatus::TimedOut;
    }
    if (wait.delay_ms != 0U)
      delay(wait.delay_ms);
  }
  return DeviceIoStatus::Ok;
}

DeviceIoStatus write_plain_all(WiFiClient& stream, const char* data, const std::size_t size,
                               const RequestDeadline& deadline) {
  const int descriptor = stream.fd();
  if (descriptor < 0)
    return DeviceIoStatus::Failed;
  std::size_t written = 0U;
  std::uint32_t last_progress = millis();
  while (written < size) {
    const std::uint32_t now = millis();
    const std::uint32_t total_remaining = deadline.remaining_ms(now);
    const std::uint32_t inactive_for = static_cast<std::uint32_t>(now - last_progress);
    if (total_remaining == 0U || inactive_for >= kInactivityTimeoutMs) {
      return DeviceIoStatus::TimedOut;
    }
    const std::uint32_t wait_ms = std::min(total_remaining, kInactivityTimeoutMs - inactive_for);
    fd_set writable;
    FD_ZERO(&writable);
    FD_SET(descriptor, &writable);
    timeval timeout{
        static_cast<time_t>(wait_ms / 1000U),
        static_cast<suseconds_t>((wait_ms % 1000U) * 1000U),
    };
    const int selected = select(descriptor + 1, nullptr, &writable, nullptr, &timeout);
    if (selected == 0)
      return DeviceIoStatus::TimedOut;
    if (selected < 0) {
      if (errno == EINTR)
        continue;
      return DeviceIoStatus::Failed;
    }
    const int sent = send(descriptor, data + written, size - written, MSG_DONTWAIT);
    if (sent > 0) {
      written += static_cast<std::size_t>(sent);
      last_progress = millis();
      continue;
    }
    if (sent < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
      return DeviceIoStatus::Failed;
    }
  }
  return DeviceIoStatus::Ok;
}

DeviceIoStatus read_response_head(Client& stream, const RequestDeadline& deadline,
                                  BoundedHttpResponseHeadParser& parser,
                                  const std::uint32_t maximum_blocking_call_ms) {
  std::uint32_t last_progress = millis();
  while (parser.status() == HttpResponseHeadStatus::Reading) {
    if (deadline.expired(millis()))
      return DeviceIoStatus::TimedOut;
    bool made_progress = false;
    while (true) {
      if (maximum_blocking_call_ms != 0U &&
          deadline.remaining_ms(millis()) < maximum_blocking_call_ms) {
        return DeviceIoStatus::TimedOut;
      }
      if (stream.available() <= 0)
        break;
      if (deadline.expired(millis()))
        return DeviceIoStatus::TimedOut;
      const int input = stream.read();
      if (input < 0)
        break;
      made_progress = true;
      last_progress = millis();
      if (parser.push(static_cast<char>(input)) != HttpResponseHeadStatus::Reading) {
        return DeviceIoStatus::Ok;
      }
    }
    if (made_progress)
      continue;
    if (maximum_blocking_call_ms != 0U &&
        deadline.remaining_ms(millis()) < maximum_blocking_call_ms) {
      return DeviceIoStatus::TimedOut;
    }
    if (!stream.connected() && stream.available() == 0) {
      static_cast<void>(parser.finish());
      return DeviceIoStatus::Ok;
    }
    const PollDelayDecision wait =
        bounded_poll_delay(deadline, millis(), last_progress, kInactivityTimeoutMs);
    if (wait.total_expired || wait.inactivity_expired) {
      return DeviceIoStatus::TimedOut;
    }
    if (wait.delay_ms != 0U)
      delay(wait.delay_ms);
  }
  return DeviceIoStatus::Ok;
}

DevicePollError classify_response_head(const HttpResponseHeadStatus status) {
  switch (status) {
  case HttpResponseHeadStatus::Complete:
    return DevicePollError::None;
  case HttpResponseHeadStatus::HeadTooLarge:
  case HttpResponseHeadStatus::LineTooLong:
  case HttpResponseHeadStatus::TooManyHeaders:
  case HttpResponseHeadStatus::BodyTooLarge:
  case HttpResponseHeadStatus::FieldTooLong:
    return DevicePollError::ResponseTooLarge;
  case HttpResponseHeadStatus::Reading:
  case HttpResponseHeadStatus::InvalidLimits:
  case HttpResponseHeadStatus::Malformed:
  case HttpResponseHeadStatus::Truncated:
  case HttpResponseHeadStatus::DuplicateCriticalHeader:
  case HttpResponseHeadStatus::UnsupportedTransferCoding:
  case HttpResponseHeadStatus::ConflictingBodyFraming:
  case HttpResponseHeadStatus::InvalidContentLength:
    return DevicePollError::InvalidResponseHeader;
  }
  return DevicePollError::InvalidResponseHeader;
}

std::uint32_t current_verified_epoch(std::uint32_t authenticated_response_epoch) {
  if (authenticated_response_epoch != 0U) {
    return authenticated_response_epoch;
  }
  const std::time_t current = std::time(nullptr);
  if (current >= static_cast<std::time_t>(config::kMinimumPlausibleTlsEpoch) &&
      current <= static_cast<std::time_t>(config::kMaximumPlausibleTlsEpoch)) {
    return static_cast<std::uint32_t>(current);
  }
  return 0U;
}

} // namespace

DevicePollResult
DeviceMempoolClient::fetch_projection(const config::MempoolApiConfig& configuration) {
  return fetch(configuration, DevicePollKind::Projection);
}

DevicePollResult
DeviceMempoolClient::fetch_confirmed(const config::MempoolApiConfig& configuration) {
  return fetch(configuration, DevicePollKind::Confirmed);
}

DevicePollResult DeviceMempoolClient::fetch(const config::MempoolApiConfig& configuration,
                                            DevicePollKind kind) {
  DevicePollResult result{};
  result.kind = kind;
  if (!config::validate_mempool_api_config(configuration).ok()) {
    result.error = DevicePollError::InvalidConfiguration;
    result.failure_stage = DevicePollStage::Validation;
    return result;
  }
  if (WiFi.status() != WL_CONNECTED) {
    result.error = DevicePollError::WifiUnavailable;
    result.failure_stage = DevicePollStage::Wifi;
    return result;
  }

  char url[256]{};
  if (!build_endpoint_url(configuration, kind, url, sizeof(url))) {
    result.error = DevicePollError::UrlTooLong;
    result.failure_stage = DevicePollStage::Validation;
    return result;
  }
  BoundedHttpEndpoint endpoint;
  if (parse_bounded_http_endpoint(url, endpoint) != HttpEndpointParseStatus::Ok) {
    result.error = DevicePollError::InvalidConfiguration;
    result.failure_stage = DevicePollStage::Validation;
    return result;
  }
  if (!endpoint.secure && !configuration.trusted_lan_http_acknowledged) {
    result.error = DevicePollError::InvalidConfiguration;
    result.failure_stage = DevicePollStage::Validation;
    return result;
  }

  // This is deliberately created before DNS. Arduino-ESP32 2.0.17 exposes no
  // DNS timeout overload and may block for its 31-second internal ceiling.
  const std::uint32_t request_started_ms = millis();
  const RequestDeadline deadline(request_started_ms, kDeviceHttpRequestBudgetMs);
  Client* response = nullptr;
  const auto finish = [&](const DevicePollError error, const DevicePollStage failure_stage) {
    result.error = error;
    result.failure_stage = error == DevicePollError::None ? DevicePollStage::None : failure_stage;
    result.elapsed_ms = static_cast<std::uint32_t>(millis() - request_started_ms);
    if (response != nullptr)
      response->stop();
    return result;
  };

  IPAddress resolved_address;
  const int dns_status = WiFi.hostByName(endpoint.host.data(), resolved_address);
  // hostByName() cannot be interrupted, so an over-budget result is discarded
  // even when the resolver eventually reports success.
  if (deadline.expired(millis())) {
    return finish(DevicePollError::ResponseTimedOut, DevicePollStage::Dns);
  }
  if (dns_status != 1) {
    return finish(DevicePollError::DnsFailed, DevicePollStage::Dns);
  }
  if (!endpoint.secure && !is_trusted_lan_ipv4(resolved_address[0], resolved_address[1],
                                               resolved_address[2], resolved_address[3])) {
    return finish(DevicePollError::UntrustedResolvedAddress, DevicePollStage::Dns);
  }

  WiFiClient plain_client;
  WiFiClientSecure secure_client;
  std::uint32_t tls_write_loop_timeout_ms = 0U;
  if (endpoint.secure) {
    const TlsStageBudgets budgets = partition_tls_stage_budgets(deadline.remaining_ms(millis()));
    if (!budgets.feasible()) {
      return finish(DevicePollError::ResponseTimedOut, DevicePollStage::Tls);
    }
    secure_client.setTimeout(budgets.connect_timeout_seconds);
    secure_client.setHandshakeTimeout(budgets.handshake_timeout_seconds);
    tls_write_loop_timeout_ms = budgets.connect_timeout_seconds * 1000U;
    const int connected = secure_client.connect(
        resolved_address, endpoint.port, endpoint.host.data(), kUserTrustRsaRoot, nullptr, nullptr);
    if (deadline.expired(millis())) {
      response = &secure_client;
      return finish(DevicePollError::ResponseTimedOut, DevicePollStage::Tls);
    }
    if (connected != 1) {
      char discarded_error[1]{};
      const int tls_error = secure_client.lastError(discarded_error, sizeof(discarded_error));
      response = &secure_client;
      return finish(tls_error == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED
                        ? DevicePollError::TlsVerificationFailed
                        : DevicePollError::TransportFailed,
                    DevicePollStage::Tls);
    }
    response = &secure_client;
  } else {
    const std::uint32_t connect_budget = deadline.stage_budget_ms(millis(), kConnectTimeoutMs);
    if (connect_budget == 0U) {
      return finish(DevicePollError::ResponseTimedOut, DevicePollStage::Tcp);
    }
    if (plain_client.connect(resolved_address, endpoint.port,
                             static_cast<std::int32_t>(connect_budget)) != 1) {
      response = &plain_client;
      return finish(deadline.expired(millis()) ? DevicePollError::ResponseTimedOut
                                               : DevicePollError::TransportFailed,
                    DevicePollStage::Tcp);
    }
    response = &plain_client;
  }
  if (deadline.expired(millis())) {
    return finish(DevicePollError::ResponseTimedOut,
                  endpoint.secure ? DevicePollStage::Tls : DevicePollStage::Tcp);
  }

  const std::uint32_t io_budget_ms = deadline.stage_budget_ms(millis(), kInactivityTimeoutMs);
  if (io_budget_ms < 1000U) {
    return finish(DevicePollError::ResponseTimedOut, DevicePollStage::Http);
  }
  const std::uint32_t io_timeout_seconds = endpoint.secure ? 1U : io_budget_ms / 1000U;
  if (endpoint.secure) {
    secure_client.setTimeout(io_timeout_seconds);
  } else {
    plain_client.setTimeout(io_timeout_seconds);
  }

  std::array<char, 512U> request{};
  const int request_size = std::snprintf(request.data(), request.size(),
                                         "GET %s HTTP/1.0\r\n"
                                         "Host: %s\r\n"
                                         "Accept: application/json\r\n"
                                         "User-Agent: chain-watcher/0.1.0-alpha.1\r\n"
                                         "Connection: close\r\n\r\n",
                                         endpoint.target.data(), endpoint.authority.data());
  if (request_size <= 0 || static_cast<std::size_t>(request_size) >= request.size()) {
    return finish(DevicePollError::UrlTooLong, DevicePollStage::Validation);
  }
  const DeviceIoStatus wrote =
      endpoint.secure
          ? write_all(*response, request.data(), static_cast<std::size_t>(request_size), deadline,
                      tls_write_loop_timeout_ms + (io_timeout_seconds * 1000U))
          : write_plain_all(plain_client, request.data(), static_cast<std::size_t>(request_size),
                            deadline);
  if (wrote != DeviceIoStatus::Ok) {
    return finish(wrote == DeviceIoStatus::TimedOut ? DevicePollError::ResponseTimedOut
                                                    : DevicePollError::TransportFailed,
                  DevicePollStage::Http);
  }

  HttpResponseHeadLimits head_limits;
  head_limits.maximum_body_bytes = kMaximumMempoolResponseBytes;
  BoundedHttpResponseHeadParser head_parser(head_limits);
  const DeviceIoStatus read_head = read_response_head(
      *response, deadline, head_parser, endpoint.secure ? io_timeout_seconds * 3'000U : 0U);
  if (read_head == DeviceIoStatus::TimedOut) {
    return finish(DevicePollError::ResponseTimedOut, DevicePollStage::Http);
  }
  const DevicePollError head_error = classify_response_head(head_parser.status());
  if (head_error != DevicePollError::None) {
    return finish(head_error, DevicePollStage::Http);
  }
  const BoundedHttpResponseHead& head = head_parser.head();
  result.http_status = head.status_code;
  if (endpoint.secure) {
    std::uint32_t authenticated_time = 0U;
    if (config::parse_http_date(std::string_view(head.date.data()), authenticated_time)) {
      result.authenticated_time_unix = authenticated_time;
    }
  }
  if (head.status_code == 429U || head.status_code == 503U) {
    const RetryAfterResult retry =
        parse_retry_after(std::string_view(head.retry_after.data()),
                          current_verified_epoch(result.authenticated_time_unix));
    if (retry.status == RetryAfterStatus::Accepted) {
      result.retry_after_seconds = retry.delay_seconds;
    } else if (retry.status != RetryAfterStatus::Missing) {
      return finish(DevicePollError::InvalidRetryAfter, DevicePollStage::Http);
    }
    return finish(DevicePollError::RateLimited, DevicePollStage::Http);
  }
  if (head.status_code != 200U) {
    return finish(DevicePollError::HttpStatus, DevicePollStage::Http);
  }

  bool response_timed_out = false;
  bool invalid_body_framing = false;
  bool framing_too_large = false;
  const ArrayFrameStatus extracted = extract_first_array_object(
      *response, deadline, head.has_content_length, head.content_length, head.chunked_transfer,
      object_buffer_.data(), object_buffer_.size(), result.bytes_read, response_timed_out,
      invalid_body_framing, framing_too_large, endpoint.secure ? io_timeout_seconds * 3'000U : 0U);
  if (framing_too_large) {
    return finish(DevicePollError::ResponseTooLarge, DevicePollStage::Http);
  }
  if (invalid_body_framing) {
    return finish(DevicePollError::InvalidResponseHeader, DevicePollStage::Http);
  }
  const DeviceArrayFrameDisposition disposition =
      classify_device_array_frame(kind, extracted, response_timed_out);
  result.error = disposition.error;
  if (disposition.empty_projection) {
    result.projection.empty = true;
  } else if (disposition.parse_first_object) {
    // The accepted-payload decoder itself uses fixed-capacity stack/object
    // storage. Preserve a small heap reserve for bounded Result error text and
    // subsequent state publication if hostile input takes a rejection path.
    if (ESP.getFreeHeap() < kMinimumDecodeFreeHeapBytes) {
      return finish(DevicePollError::InsufficientMemory, DevicePollStage::Schema);
    }
    if (kind == DevicePollKind::Projection) {
      const auto decoded = decode_mempool_projection_object(
          std::string_view(object_buffer_.data(), std::strlen(object_buffer_.data())));
      if (decoded) {
        result.projection = decoded.value();
      } else {
        result.error = DevicePollError::InvalidSchema;
      }
    } else {
      const auto decoded = decode_mempool_confirmed_object(
          std::string_view(object_buffer_.data(), std::strlen(object_buffer_.data())));
      if (decoded) {
        result.confirmed = decoded.value();
      } else {
        result.error = DevicePollError::InvalidSchema;
      }
    }
  }
  const DevicePollStage final_stage = result.error == DevicePollError::ResponseTimedOut ||
                                              result.error == DevicePollError::ResponseTooLarge
                                          ? DevicePollStage::Http
                                          : DevicePollStage::Schema;
  return finish(result.error, final_stage);
}

bool DeviceMempoolClient::build_endpoint_url(const config::MempoolApiConfig& configuration,
                                             DevicePollKind kind, char* output,
                                             std::size_t output_capacity) {
  if (output == nullptr || output_capacity == 0U)
    return false;
  const std::size_t base_length = strnlen(configuration.base_url, config::kBaseUrlCapacity);
  if (base_length == 0U || base_length >= config::kBaseUrlCapacity)
    return false;
  std::size_t trimmed_length = base_length;
  while (trimmed_length > 0U && configuration.base_url[trimmed_length - 1U] == '/') {
    --trimmed_length;
  }
  const char* endpoint =
      kind == DevicePollKind::Projection ? "/api/v1/fees/mempool-blocks" : "/api/v1/blocks";
  const int written = std::snprintf(output, output_capacity, "%.*s%s%s",
                                    static_cast<int>(trimmed_length), configuration.base_url,
                                    config::network_path_prefix(configuration.network), endpoint);
  return written > 0 && static_cast<std::size_t>(written) < output_capacity;
}

const char* DeviceMempoolClient::error_name(DevicePollError error) {
  switch (error) {
  case DevicePollError::None:
    return "none";
  case DevicePollError::InvalidConfiguration:
    return "invalid_configuration";
  case DevicePollError::WifiUnavailable:
    return "wifi_unavailable";
  case DevicePollError::UrlTooLong:
    return "url_too_long";
  case DevicePollError::DnsFailed:
    return "dns_failed";
  case DevicePollError::UntrustedResolvedAddress:
    return "untrusted_resolved_address";
  case DevicePollError::TlsVerificationFailed:
    return "tls_verification_failed";
  case DevicePollError::TransportFailed:
    return "transport_failed";
  case DevicePollError::HttpStatus:
    return "http_status";
  case DevicePollError::RateLimited:
    return "rate_limited";
  case DevicePollError::ResponseTooLarge:
    return "response_too_large";
  case DevicePollError::ResponseTimedOut:
    return "response_timed_out";
  case DevicePollError::InvalidResponseHeader:
    return "invalid_response_header";
  case DevicePollError::InvalidRetryAfter:
    return "invalid_retry_after";
  case DevicePollError::EmptyArray:
    return "empty_array";
  case DevicePollError::TruncatedJson:
    return "truncated_json";
  case DevicePollError::MalformedJson:
    return "malformed_json";
  case DevicePollError::InvalidSchema:
    return "invalid_schema";
  case DevicePollError::InsufficientMemory:
    return "insufficient_memory";
  }
  return "unknown";
}

} // namespace chainwatcher::net
