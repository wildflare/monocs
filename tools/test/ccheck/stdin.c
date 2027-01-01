#include <stdio.h>
int main(int argc, char **argv)
{
    int n;
    if (scanf("%d", &n) != 1)
        return 9;
    printf("%d %d %s\n", n, argc, argv[argc - 1]);
    return 0;
}
