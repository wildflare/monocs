// 引数の MB を 1 回で確保して使う（tools/test/reclaim/run.sh）
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv)
{
    unsigned long n = strtoul(argc > 1 ? argv[1] : "64", 0, 0) << 20, s = 0;
    unsigned char *p = malloc(n);
    if (!p) { puts("big: no memory"); return 1; }
    for (unsigned long i = 0; i < n; i += 4096) p[i] = (unsigned char)(i >> 12);
    for (unsigned long i = 0; i < n; i += 4096) s += p[i] == (unsigned char)(i >> 12);
    puts(s == n / 4096 ? "big: ok" : "big: wrong");
    free(p);
    return 0;
}
