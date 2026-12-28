#pragma once

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

namespace xpcom_test {

struct TestCase {
  std::string name;
  std::function<void()> fn;
};

inline std::vector<TestCase>& Registry() {
  static std::vector<TestCase> tests;
  return tests;
}

inline int& FailureCount() {
  static int failures = 0;
  return failures;
}

struct Registrar {
  Registrar(const char* name, std::function<void()> fn) {
    Registry().push_back(TestCase{name, std::move(fn)});
  }
};

inline int RunAll(const char* suite_name) {
  int passed = 0;
  int failed = 0;
  for (const auto& tc : Registry()) {
    const int before = FailureCount();
    tc.fn();
    if (FailureCount() == before) {
      ++passed;
    } else {
      ++failed;
      std::fprintf(stderr, "[FAIL] %s::%s\n", suite_name, tc.name.c_str());
    }
  }
  std::printf("[%s] %d passed, %d failed\n", suite_name, passed, failed);
  return failed == 0 ? 0 : 1;
}

}  // namespace xpcom_test

#define TEST_CASE(Name)                                                  \
  static void TestFn_##Name();                                           \
  static ::xpcom_test::Registrar TestReg_##Name(#Name, &TestFn_##Name);  \
  static void TestFn_##Name()

#define EXPECT_TRUE(cond)                                                          \
  do {                                                                             \
    if (!(cond)) {                                                                 \
      ++::xpcom_test::FailureCount();                                              \
      std::fprintf(stderr, "  %s:%d: EXPECT_TRUE failed: %s\n", __FILE__, __LINE__,\
                   #cond);                                                         \
    }                                                                              \
  } while (0)

#define EXPECT_FALSE(cond) EXPECT_TRUE(!(cond))

#define EXPECT_EQ(a, b)                                                            \
  do {                                                                             \
    if (!((a) == (b))) {                                                           \
      ++::xpcom_test::FailureCount();                                              \
      std::fprintf(stderr, "  %s:%d: EXPECT_EQ failed: %s == %s\n", __FILE__,      \
                   __LINE__, #a, #b);                                              \
    }                                                                              \
  } while (0)

#define EXPECT_NE(a, b)                                                            \
  do {                                                                             \
    if (!((a) != (b))) {                                                           \
      ++::xpcom_test::FailureCount();                                              \
      std::fprintf(stderr, "  %s:%d: EXPECT_NE failed: %s != %s\n", __FILE__,      \
                   __LINE__, #a, #b);                                              \
    }                                                                              \
  } while (0)

#define ASSERT_TRUE(cond)                                                          \
  do {                                                                             \
    if (!(cond)) {                                                                 \
      ++::xpcom_test::FailureCount();                                              \
      std::fprintf(stderr, "  %s:%d: ASSERT_TRUE failed: %s\n", __FILE__, __LINE__,\
                   #cond);                                                         \
      return;                                                                      \
    }                                                                              \
  } while (0)
