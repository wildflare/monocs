#include <stdio.h>
struct point { int x, y; struct point *next; };
int g = 42;
static const char *msg = "hello";
int sq(int n) {
    int r = n * n;
    return r;
}
int fact(int n) {
    if (n <= 1)
        return 1;
    return n * fact(n - 1);
}
int main(void) {
    struct point a = {1, 2, 0}, b = {3, 4, &a};
    int arr[4] = {10, 20, 30, 40};
    int s = 0;
    for (int i = 0; i < 4; i++)
        s += arr[i];
    s += sq(3);
    printf("%d %d %s\n", s, fact(5), msg);
    return b.next->y;
}
