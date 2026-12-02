#ifndef ENGINE_TEST_H
#define ENGINE_TEST_H
// A very small test framework. One test program per module (test_<module>.c):
//
//     #include "test.h"
//     TEST(adds_up) { CHECK(1 + 1 == 2); CHECK_EQ_INT(Count(), 3); }
//     int main(void) { RUN(adds_up); return TEST_RESULT(); }
//
// Built and run by ctest (cmake --build build && ctest --test-dir build).
#include <stdio.h>
#include <math.h>

static int test_failures, test_checks;
static const char *test_current;

#define TEST(name) static void name(void)
#define RUN(name) do { test_current = #name; int before_ = test_failures; name(); \
    printf("%s %s\n", test_failures == before_ ? "  ok  " : "  FAIL", #name); } while (0)
#define CHECK(cond) do { test_checks++; if (!(cond)) { test_failures++; \
    printf("    %s:%d: %s: CHECK(%s)\n", __FILE__, __LINE__, test_current, #cond); } } while (0)
#define CHECK_EQ_INT(a, b) do { long long a_ = (long long)(a), b_ = (long long)(b); test_checks++; \
    if (a_ != b_) { test_failures++; printf("    %s:%d: %s: %s == %lld, expected %lld\n", \
    __FILE__, __LINE__, test_current, #a, a_, b_); } } while (0)
#define CHECK_NEAR(a, b, eps) do { double a_ = (a), b_ = (b); test_checks++; \
    if (fabs(a_ - b_) > (eps)) { test_failures++; printf("    %s:%d: %s: %s == %g, expected %g\n", \
    __FILE__, __LINE__, test_current, #a, a_, b_); } } while (0)
#define TEST_RESULT() (printf("%d checks, %d failed\n", test_checks, test_failures), test_failures ? 1 : 0)

#endif
