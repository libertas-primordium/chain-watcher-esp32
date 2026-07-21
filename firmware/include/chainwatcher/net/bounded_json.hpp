// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "chainwatcher/model/result.hpp"

namespace chainwatcher {

struct JsonLimits {
  std::size_t maximum_bytes{65'536U};
  std::size_t maximum_depth{12U};
  std::size_t maximum_values{512U};
  std::size_t maximum_string_bytes{128U};
  std::size_t maximum_array_items{64U};
  std::size_t maximum_object_members{64U};
  bool reject_duplicate_keys{true};
};

struct JsonNumber {
  std::string lexical;

  [[nodiscard]] Result<std::int64_t> as_int64() const;
  [[nodiscard]] Result<std::uint64_t> as_uint64() const;
  [[nodiscard]] Result<std::uint64_t> as_scaled_uint64(std::uint32_t decimal_places) const;
};

struct JsonValue {
  enum class Type : std::uint8_t { Null, Boolean, Number, String, Array, Object };

  Type type{Type::Null};
  bool boolean{false};
  JsonNumber number;
  std::string string;
  std::vector<JsonValue> array;
  std::vector<std::pair<std::string, JsonValue>> object;

  [[nodiscard]] const JsonValue* find(std::string_view key) const;
};

[[nodiscard]] Result<JsonValue> parse_bounded_json(std::string_view input,
                                                   const JsonLimits& limits = {});

} // namespace chainwatcher
