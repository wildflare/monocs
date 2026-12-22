// os/libc の regcomp.c・regparse.c・regexec.c を、名前を変えて Linux でコンパイルする（picolibc の regex.h の形で）。test.c から呼ぶ
#include <stddef.h>
#define regcomp  my_regcomp
#define regexec  my_regexec
#define regerror my_regerror
#define regfree  my_regfree
#define __picolibc_export
#define _BEGIN_STD_C
#define _END_STD_C
#define __restrict_arr restrict
#include <regex.h>         // test_regex.sh が置く picolibc のもの
#include "../../../os/libc/regparse.c"
#include "../../../os/libc/regcomp.c"
#include "../../../os/libc/regexec.c"

int mine(const char *pat, int ere, int icase, int nl, int nosub, const char *s, int notbol, int noteol, int so, int eo, int n, int *out)
{
    regex_t re;
    int r = my_regcomp(&re, pat, (ere ? REG_EXTENDED : 0) | (icase ? REG_ICASE : 0) | (nl ? REG_NEWLINE : 0) | (nosub ? REG_NOSUB : 0));
    if (r)
        return -r;
    regmatch_t m[16] = {{so, eo}};
    r = my_regexec(&re, s, (size_t)n, m, (notbol ? REG_NOTBOL : 0) | (noteol ? REG_NOTEOL : 0) | (so >= 0 ? REG_STARTEND : 0));
    for (int i = 0; i < n && r == 0 && !nosub; i++) {
        out[i * 2] = (int)m[i].rm_so;
        out[i * 2 + 1] = (int)m[i].rm_eo;
    }
    my_regfree(&re);
    return r;
}
