#include "fixture.h"

extern "C" {
__attribute__((visibility("default"))) int fixture_global = 35;
__attribute__((visibility("default"))) int fixture_void_counter = 0;

__attribute__((noinline, visibility("default"))) int fixture_add(int a, int b) {
  return a + b;
}

__attribute__((noinline, visibility("default"))) int fixture_mix10(int a, int b, int c, int d, int e, int f, int g,
                                                                     int h, int i, int j) {
  return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i + 10 * j;
}

__attribute__((noinline, visibility("default"))) float fixture_fadd(float a, float b) {
  return a + b;
}

__attribute__((noinline, visibility("default"))) double fixture_dadd(double a, double b) {
  return a + b;
}

__attribute__((noinline, visibility("default"))) int fixture_recursive_fib(int n) {
  if (n < 2)
    return n;
  return fixture_recursive_fib(n - 1) + fixture_recursive_fib(n - 2);
}

__attribute__((noinline, visibility("hidden"))) int fixture_hidden(int x) {
  return x + 1234;
}

__attribute__((noinline, visibility("default"))) void *fixture_hidden_address(void) {
  return (void *)&fixture_hidden;
}
}
