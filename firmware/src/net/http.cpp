// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/net/http.hpp"

#include <cctype>

namespace chainwatcher {
namespace {

[[nodiscard]] bool equal_header_name(const std::string_view lhs, const std::string_view rhs) {
  if (lhs.size() != rhs.size()) {
    return false;
  }
  for (std::size_t index = 0; index < lhs.size(); ++index) {
    if (std::tolower(static_cast<unsigned char>(lhs[index])) !=
        std::tolower(static_cast<unsigned char>(rhs[index]))) {
      return false;
    }
  }
  return true;
}

} // namespace

std::string_view HttpResponse::header(const std::string_view name) const {
  for (const auto& entry : headers) {
    if (equal_header_name(entry.first, name)) {
      return entry.second;
    }
  }
  return {};
}

void ScriptedHttpClient::enqueue(Result<HttpResponse> response) {
  responses_.push_back(std::move(response));
}

Result<HttpResponse> ScriptedHttpClient::get(const HttpRequest& request) {
  requests_.push_back(request);
  if (request.follow_redirects) {
    return Result<HttpResponse>::failure(Error::make(
        ErrorCode::InvalidArgument, "http", "test client rejects redirect-enabled requests"));
  }
  if (next_response_ >= responses_.size()) {
    return Result<HttpResponse>::failure(
        Error::make(ErrorCode::Transport, "http", "scripted response queue is exhausted"));
  }
  auto response = responses_[next_response_++];
  if (response && (response.value().body.size() > request.limits.maximum_response_bytes ||
                   response.value().bytes_received > request.limits.maximum_response_bytes)) {
    return Result<HttpResponse>::failure(Error::make(ErrorCode::PayloadTooLarge, "http",
                                                     "response exceeds the configured byte limit"));
  }
  return response;
}

} // namespace chainwatcher
