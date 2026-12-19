#pragma once

#ifdef __cplusplus
extern "C" {
#endif

extern int fixture_global;
extern int fixture_void_counter;

int fixture_add(int a, int b);
int fixture_mix10(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j);
float fixture_fadd(float a, float b);
double fixture_dadd(double a, double b);
int fixture_recursive_fib(int n);
void *fixture_hidden_address(void);
int fixture_rip_relative(void);
int fixture_branch(int x);
int fixture_call_rel(void);
int fixture_endbr(void);
int fixture_short(void);

#ifdef __cplusplus
}
#endif
