// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <string>
#include <utility>

namespace chainwatcher {

enum class ErrorCode : std::uint8_t {
  None,
  InvalidArgument,
  InvalidConfiguration,
  UnsupportedInPrototype,
  PayloadTooLarge,
  MalformedPayload,
  LimitExceeded,
  StaleResponse,
  RateLimited,
  Transport,
  Tls,
  Authentication,
  Incompatible,
  Storage,
};

struct Error {
  ErrorCode code{ErrorCode::None};
  std::string stage;
  std::string message;

  [[nodiscard]] static Error make(ErrorCode code_value, std::string stage_value,
                                  std::string message_value) {
    return Error{code_value, std::move(stage_value), std::move(message_value)};
  }
};

template <typename T> class Result {
public:
  [[nodiscard]] static Result success(T value) {
    Result result;
    result.ok_ = true;
    result.value_ = std::move(value);
    return result;
  }

  [[nodiscard]] static Result failure(Error error) {
    Result result;
    result.error_ = std::move(error);
    return result;
  }

  [[nodiscard]] bool ok() const {
    return ok_;
  }
  [[nodiscard]] explicit operator bool() const {
    return ok_;
  }
  [[nodiscard]] const T& value() const {
    return value_;
  }
  [[nodiscard]] T& value() {
    return value_;
  }
  [[nodiscard]] const Error& error() const {
    return error_;
  }

private:
  bool ok_{false};
  T value_{};
  Error error_{};
};

template <> class Result<void> {
public:
  [[nodiscard]] static Result success() {
    Result result;
    result.ok_ = true;
    return result;
  }

  [[nodiscard]] static Result failure(Error error) {
    Result result;
    result.error_ = std::move(error);
    return result;
  }

  [[nodiscard]] bool ok() const {
    return ok_;
  }
  [[nodiscard]] explicit operator bool() const {
    return ok_;
  }
  [[nodiscard]] const Error& error() const {
    return error_;
  }

private:
  bool ok_{false};
  Error error_{};
};

} // namespace chainwatcher
