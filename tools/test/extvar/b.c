#include <ctype.h>
#include <stdlib.h>
int tab[1000] = {[3] = 5, [999] = 7}, big = 11; const char *const names[] = {"one", "two", "three"};
struct { char c; short s; long l; double d; } mix; _Thread_local int tl = 38; int (*const fns[])(int) = {toupper, abs};
