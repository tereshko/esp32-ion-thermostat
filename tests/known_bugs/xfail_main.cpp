// Known-bug runner: every registered TEST states the CORRECT
// behavior for an open review finding
// (docs/FIRMWARE-REVIEW-2026-12-10.md), so today each one is
// expected to fail (XFAIL). A test that passes (XPASS) means the
// finding was fixed: move that test into the main suite
// (tests/run.sh) in the same change and delete it here.
// Exit code: 0 while every test still fails as expected,
// 1 on any XPASS.
#include <cstdio>

#include "framework.h"

int main() {
  int xfail = 0, xpass = 0;
  for (const auto &c : testfw::registry()) {
    int before = testfw::fail_count();
    std::printf("--- %s\n", c.name);
    c.fn();
    bool failed = testfw::fail_count() != before;
    if (failed)
      xfail++;
    else
      xpass++;
    std::printf("[%s] %s\n", failed ? "XFAIL" : "XPASS (fixed? promote to tests/)", c.name);
  }
  std::printf("---\n%zu known-bug test(s): %d still reproduce (XFAIL), %d now pass (XPASS)\n",
              testfw::registry().size(), xfail, xpass);
  return xpass == 0 ? 0 : 1;
}
