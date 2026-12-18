// Chapter 1: your first C (run hello.c)
#include <stdio.h>

int main(void)
{
    printf("Hello, Monocs!\n");
    for (int i = 1; i <= 9; i++) {
        for (int j = 1; j <= 9; j++)
            printf("%3d", i * j);
        printf("\n");
    }
    return 0;
}
