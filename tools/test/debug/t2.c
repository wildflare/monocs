#include <stdio.h>
#include <unistd.h>
int fact(int n) {
    if (n <= 1)
        return 1;
    return n * fact(n - 1);
}
volatile int spin;
void loop(void) {
    for (;;)
        spin++;
}
void nap(void) {
    for (;;) {
        usleep(100000);
        spin++;
    }
}
int main(int argc, char **argv) {
    int r = fact(4);
    printf("fact %d\n", r);
    if (argc > 1 && argv[1][0] == 'l')
        loop();
    if (argc > 1 && argv[1][0] == 's')
        nap();
    if (argc > 1 && argv[1][0] == 'c') {
        int *p = (int *)8;
        *p = 1;
    }
    return 0;
}
