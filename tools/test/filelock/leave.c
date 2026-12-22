// fopen したまま閉じずに終わる（tools/test/filelock/run.sh）
#include <stdio.h>
int main(void)
{
    int n = 0;
    for (int i = 0; i < 40; i++) {
        char p[40];
        snprintf(p, sizeof p, "/tmp/leave%d", i % 8);
        FILE *f = fopen(p, i < 8 ? "w" : "r");
        if (f && (i < 8 ? fputc('x', f) : fgetc(f)) != EOF)
            n++;
    }
    printf("left %d\n", n);
    return 0;
}
