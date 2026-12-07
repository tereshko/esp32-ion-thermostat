// Test runner: executes every registered TEST block and prints a
// summary. Exit code 0 only when every check passed (TESTING.md
// rule 2: a failing test means the code is wrong).
#include <cstdio>

#include "framework.h"

int main() {
  int failed_tests = 0;
  for (const auto &c : testfw::registry()) {
    int before = testfw::fail_count();
    c.fn();
    bool ok = testfw::fail_count() == before;
    if (!ok)
      failed_tests++;
    std::printf("[%s] %s\n", ok ? "ok" : "FAIL", c.name);
  }
  std::printf("---\n%zu test(s), %d check(s), %d failed check(s), %d failed test(s)\n",
              testfw::registry().size(), testfw::check_count(), testfw::fail_count(),
              failed_tests);
  return testfw::fail_count() == 0 ? 0 : 1;
}
