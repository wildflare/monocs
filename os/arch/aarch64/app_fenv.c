// <fenv.h> の、状態をまとめて扱う関数（アプリに渡す版。os/api/api.def。2026-12-27）。picolibc の AArch64 のものは、
// feholdexcept が例外の印を消さず、fegetenv・fesetenv が丸めの向きを入れていないので、ここに書く。ほかの関数は picolibc の
// まま。fenv_t は 1 語で、丸めの向き（FPCR のビット 22〜23）と例外の印（FPSR のビット 0〜4）を持つ（場所は重ならない）。
// 0 が FE_DFL_ENV
#include <fenv.h>
#include "sysreg.h"

#define ROUND (3u << 22)

int app_fegetenv(fenv_t *env)
{
    *env = (fenv_t)((read_sysreg(fpcr) & ROUND) | (read_sysreg(fpsr) & FE_ALL_EXCEPT));
    return 0;
}

int app_fesetenv(const fenv_t *env)
{
    write_sysreg(fpcr, (read_sysreg(fpcr) & ~(uint64_t)ROUND) | (*env & ROUND));
    write_sysreg(fpsr, (read_sysreg(fpsr) & ~(uint64_t)FE_ALL_EXCEPT) | (*env & FE_ALL_EXCEPT));
    return 0;
}

int app_feholdexcept(fenv_t *env)
{
    app_fegetenv(env);
    return feclearexcept(FE_ALL_EXCEPT);
}

int app_feupdateenv(const fenv_t *env)
{
    int raised = fetestexcept(FE_ALL_EXCEPT);
    app_fesetenv(env);
    return feraiseexcept(raised);
}
