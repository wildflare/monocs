// 表より多くの FILE を開いたまま、3 コアで読み書きする（足りない分は 1 つの鍵を共用する）
#include <stdio.h>
#define main mix_main
#include "mix.c"
#undef main
int main(void)
{
    static FILE *f[70];
    int bad = 0;
    for (int i = 0; i < 70; i++) {
        char p[40];
        snprintf(p, sizeof p, "/tmp/h%d", i);
        f[i] = fopen(p, "w+");
        if (!f[i] || fprintf(f[i], "%d\n", i) < 2)
            bad++;
    }
    bad += mix_main();
    for (int i = 0; i < 70; i++) {
        int v = -1;
        rewind(f[i]);
        if (fscanf(f[i], "%d", &v) != 1 || v != i)
            bad++;
        fclose(f[i]);
    }
    printf("hold bad %d\n", bad);
    return 0;
}
