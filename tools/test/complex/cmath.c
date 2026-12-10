// <complex.h> の関数を Monocs（picolibc）と Linux（glibc）で比べる。picolibc と glibc は最後の桁が
// 違いうるので、有効数字 10 桁で出す
#include <complex.h>
#include <stdio.h>
#define P(e) do { double complex z_ = (e); printf("%-22s %.10g %.10g\n", #e, creal(z_), cimag(z_)); } while (0)
#define PF(e) do { float complex z_ = (e); printf("%-22s %.6g %.6g\n", #e, crealf(z_), cimagf(z_)); } while (0)
#define PL(e) do { long double complex z_ = (e); printf("%-22s %.10Lg %.10Lg\n", #e, creall(z_), cimagl(z_)); } while (0)
int main(void) {
  double complex z = 1.0 + 2.0 * I, w = CMPLX(-0.5, 0.25);
  P(z); P(w); P(cexp(z)); P(clog(z)); P(csqrt(z)); P(csqrt(-4.0)); P(cpow(z, w)); P(csin(z));
  P(ccos(z)); P(ctan(w)); P(casin(w)); P(cacos(w)); P(catan(z)); P(csinh(w)); P(ccosh(w));
  P(ctanh(z)); P(casinh(z)); P(cacosh(z)); P(catanh(w)); P(conj(z)); P(cproj(z)); P(z * w);
  P(z / w); P(I * I);
  printf("cabs %.10g carg %.10g creal %g cimag %g\n", cabs(z), carg(z), creal(w), cimag(w));
  float complex f = CMPLXF(1.0f, -1.0f);
  PF(cexpf(f)); PF(clogf(f)); PF(csqrtf(f)); PF(cpowf(f, 2.0f)); PF(csinf(f)); PF(f * f);
  printf("cabsf %.6g\n", cabsf(f));
  long double complex l = CMPLXL(2.0L, 1.0L);
  PL(csqrtl(l)); PL(cexpl(l)); PL(clogl(l)); PL(l / (l + 1.0L));
  printf("cabsl %.10Lg\n", cabsl(l));
  return 0;
}
