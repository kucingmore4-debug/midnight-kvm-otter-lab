extern "C" int fixture_dep_compute(int x);

#ifndef FIXTURE_CALL_NAME
#define FIXTURE_CALL_NAME fixture_call_dep
#endif

extern "C" __attribute__((noinline, visibility("default"))) int FIXTURE_CALL_NAME(int x) {
  return fixture_dep_compute(x);
}
