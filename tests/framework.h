#pragma once
// Minimal zero-dependency test framework: TEST blocks register
// themselves, CHECK macros count failures, test_main.cpp runs
// everything and reports. No external test library (TESTING.md:
// the suite must build with a bare g++).
#include <cstdint>
#include <cstdio>
#include <vector>

namespace testfw {

struct Case {
  const char *name;
  void (*fn)();
};

inline std::vector<Case> &registry() {
  static std::vector<Case> r;
  return r;
}
inline int &fail_count() {
  static int n = 0;
  return n;
}
inline int &check_count() {
  static int n = 0;
  return n;
}

struct Registrar {
  Registrar(const char *name, void (*fn)()) { registry().push_back({name, fn}); }
};

inline void fail(const char *file, int line, const char *expr) {
  fail_count()++;
  std::printf("  FAIL %s:%d: %s\n", file, line, expr);
}

inline void fail_eq(const char *file, int line, const char *a_expr, const char *b_expr, long long a,
                    long long b) {
  fail_count()++;
  std::printf("  FAIL %s:%d: %s == %s (got %lld, want %lld)\n", file, line, a_expr, b_expr, a, b);
}

inline void fail_bytes(const char *file, int line, const char *expr,
                       const std::vector<uint8_t> &got, const std::vector<uint8_t> &want) {
  fail_count()++;
  std::printf("  FAIL %s:%d: %s (got %zu bytes, want %zu bytes)\n", file, line, expr, got.size(),
              want.size());
  size_t n = got.size() < want.size() ? got.size() : want.size();
  for (size_t i = 0; i < n; i++) {
    if (got[i] != want[i]) {
      std::printf("    first difference at byte %zu: got 0x%02X, want 0x%02X\n", i, got[i],
                  want[i]);
      break;
    }
  }
}

}  // namespace testfw

#define TEST(name) \
  static void name(); \
  static ::testfw::Registrar reg_##name(#name, &name); \
  static void name()

#define CHECK(cond) \
  do { \
    ::testfw::check_count()++; \
    if (!(cond)) \
      ::testfw::fail(__FILE__, __LINE__, "CHECK(" #cond ")"); \
  } while (0)

#define CHECK_EQ(a, b) \
  do { \
    ::testfw::check_count()++; \
    long long va_ = (long long) (a); \
    long long vb_ = (long long) (b); \
    if (va_ != vb_) \
      ::testfw::fail_eq(__FILE__, __LINE__, #a, #b, va_, vb_); \
  } while (0)

#define CHECK_BYTES(got, want) \
  do { \
    ::testfw::check_count()++; \
    if ((got) != (want)) \
      ::testfw::fail_bytes(__FILE__, __LINE__, #got " == " #want, (got), (want)); \
  } while (0)
