// <complex.h> の関数（Linux の glibc。slimcc の出す呼び出しと、ヘッダーが読めることを確かめる）
#include <complex.h>
#include <stdio.h>
#define P(e) do { double complex z_ = (e); printf("%-14s %.10g %.10g\n", #e, creal(z_), cimag(z_)); } while (0)
int main(void) {
  double complex z = 1.0 + 2.0 * I;
  P(cexp(z)); P(clog(z)); P(csqrt(z)); P(cpow(z, 0.5 + I)); P(csin(z)); P(ccos(z)); P(ctan(z));
  P(casin(z)); P(cacos(z)); P(catan(z)); P(csinh(z)); P(ccosh(z)); P(ctanh(z)); P(conj(z));
  P(cproj(z));
  printf("cabs %.10g carg %.10g\n", cabs(z), carg(z));
  float complex fz = 1.0f - 1.0f * I;
  printf("cexpf %.6g %.6g\n", crealf(cexpf(fz)), cimagf(cexpf(fz)));
  long double complex lz = 2.0L + 1.0L * I;
  printf("csqrtl %.15Lg %.15Lg\n", creall(csqrtl(lz)), cimagl(csqrtl(lz)));
  return 0;
}
