// 2 章: 終わらないプログラムを Ctrl-C で止める
#include <stdio.h>

static unsigned long step(unsigned long x)
{
    return x * 6364136223846793005UL + 1442695040888963407UL;
}

int main(void)
{
    unsigned long x = 1, n = 0;
    for (;;) {               // 終わらない
        x = step(x);
        n++;
    }
    printf("%lu %lu\n", x, n);
    return 0;
}
