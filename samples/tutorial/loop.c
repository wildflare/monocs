// Chapter 2: stopping a program that never ends with Ctrl-C
#include <stdio.h>

static unsigned long step(unsigned long x)
{
    return x * 6364136223846793005UL + 1442695040888963407UL;
}

int main(void)
{
    unsigned long x = 1, n = 0;
    for (;;) {               // never ends
        x = step(x);
        n++;
    }
    printf("%lu %lu\n", x, n);
    return 0;
}
