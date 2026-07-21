// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <functional>
#include <iostream>
#include <string>
#include <vector>

namespace chainwatcher::test {

struct TestCase {
  const char* name;
  bool (*function)();
};

inline std::vector<TestCase>& registry() {
  static std::vector<TestCase> cases;
  return cases;
}

struct Registrar {
  Registrar(const char* name, bool (*function)()) {
    registry().push_back(TestCase{name, function});
  }
};

inline void failure(const char* file, int line, const std::string& expression) {
  std::cerr << file << ':' << line << ": check failed: " << expression << '\n';
}

} // namespace chainwatcher::test

#define TEST_CASE(name)                                                                            \
  static bool name();                                                                              \
  static ::chainwatcher::test::Registrar registrar_##name(#name, &(name));                         \
  static bool name()

#define CHECK(expression)                                                                          \
  do {                                                                                             \
    if (!(expression)) {                                                                           \
      ::chainwatcher::test::failure(__FILE__, __LINE__, #expression);                              \
      return false;                                                                                \
    }                                                                                              \
  } while (false)

#define CHECK_EQ(lhs, rhs)                                                                         \
  do {                                                                                             \
    const auto check_lhs = (lhs); /* NOLINT(performance-unnecessary-copy-initialization) */        \
    const auto check_rhs = (rhs); /* NOLINT(performance-unnecessary-copy-initialization) */        \
    if (!(check_lhs == check_rhs)) {                                                               \
      ::chainwatcher::test::failure(__FILE__, __LINE__, #lhs " == " #rhs);                         \
      return false;                                                                                \
    }                                                                                              \
  } while (false)
