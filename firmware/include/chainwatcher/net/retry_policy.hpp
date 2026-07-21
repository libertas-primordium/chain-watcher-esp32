// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace chainwatcher {

enum class RetryClass : std::uint8_t {
  Success,
  Transient,
  RateLimited,
  Authentication,
  Incompatible,
};

class IRandomSource {
public:
  [[nodiscard]] virtual std::uint32_t uniform(std::uint32_t upper_exclusive) = 0;
  virtual ~IRandomSource() = default;
};

class FakeRandomSource final : public IRandomSource {
public:
  explicit FakeRandomSource(std::uint32_t value) : value_(value) {}
  [[nodiscard]] std::uint32_t uniform(std::uint32_t upper_exclusive) override {
    return upper_exclusive == 0U ? 0U : value_ % upper_exclusive;
  }

private:
  std::uint32_t value_;
};

struct RetryDecision {
  RetryClass classification{RetryClass::Success};
  bool retry{false};
  std::uint64_t delay_ms{0};
};

class RetryPolicy {
public:
  explicit RetryPolicy(IRandomSource& random) : random_(random) {}
  [[nodiscard]] RetryDecision decide(RetryClass classification,
                                     std::optional<std::uint64_t> retry_after_seconds = {});
  void note_sustained_success();
  [[nodiscard]] std::uint8_t attempt() const {
    return attempt_;
  }

private:
  IRandomSource& random_;
  std::uint8_t attempt_{0};
};

[[nodiscard]] RetryClass classify_http_status(int status);
[[nodiscard]] std::optional<std::uint64_t>
parse_retry_after(std::string_view value, std::optional<std::uint64_t> reference_epoch = {});

} // namespace chainwatcher
