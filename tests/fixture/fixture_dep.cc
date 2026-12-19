extern "C" __attribute__((noinline, visibility("default"))) int fixture_dep_compute(int x) {
  return x * 2 + 1;
}
