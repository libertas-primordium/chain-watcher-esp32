// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "chainwatcher/model/result.hpp"

namespace chainwatcher {

enum class DnsStatus : std::uint8_t { NotAttempted, Resolved, Failed };
enum class TlsStatus : std::uint8_t {
  NotApplicable,
  Verified,
  CertificateRejected,
  HandshakeFailed,
};

struct HttpLimits {
  std::uint32_t connect_timeout_ms{5'000};
  std::uint32_t total_timeout_ms{12'000};
  std::uint32_t inactivity_timeout_ms{3'000};
  std::size_t maximum_response_bytes{65'536U};
};

struct HttpRequest {
  std::string url;
  std::vector<std::pair<std::string, std::string>> headers;
  HttpLimits limits;
  bool follow_redirects{false};
};

struct HttpResponse {
  int status{0};
  std::vector<std::pair<std::string, std::string>> headers;
  std::string body;
  DnsStatus dns{DnsStatus::NotAttempted};
  TlsStatus tls{TlsStatus::NotApplicable};
  std::size_t bytes_received{0};

  [[nodiscard]] std::string_view header(std::string_view name) const;
};

class IHttpClient {
public:
  [[nodiscard]] virtual Result<HttpResponse> get(const HttpRequest& request) = 0;
  virtual ~IHttpClient() = default;
};

class ScriptedHttpClient final : public IHttpClient {
public:
  void enqueue(Result<HttpResponse> response);
  [[nodiscard]] Result<HttpResponse> get(const HttpRequest& request) override;
  [[nodiscard]] const std::vector<HttpRequest>& requests() const {
    return requests_;
  }

private:
  std::vector<Result<HttpResponse>> responses_;
  std::vector<HttpRequest> requests_;
  std::size_t next_response_{0};
};

} // namespace chainwatcher
