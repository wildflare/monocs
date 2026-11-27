// sleep NUMBER[SUFFIX]...: 合計の時間だけ待つ（GNU と同じ。小数も、s・m・h・d も。2026-11-27）
#define _GNU_SOURCE
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--"))
        argv++, argc--;
    if (argc < 2) {
        fprintf(stderr, "sleep: missing operand\nTry 'sleep --help' for more information.\n");
        return 1;
    }
    double total = 0;
    for (int i = 1; i < argc; i++) {
        char *end;
        errno = 0;
        double v = strtod(argv[i], &end);
        double mul = 1;
        if (*end && !end[1])
            mul = *end == 's' ? 1 : *end == 'm' ? 60 : *end == 'h' ? 3600 : *end == 'd' ? 86400 : -1, end++;
        if (end == argv[i] || *end || mul < 0 || v < 0 || isnan(v)) {
            fprintf(stderr, "sleep: invalid time interval '%s'\nTry 'sleep --help' for more information.\n", argv[i]);
            return 1;
        }
        total += v * mul;
    }
    struct timespec ts = {.tv_sec = (time_t)total, .tv_nsec = (long)((total - floor(total)) * 1e9)};
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR)
        ;
    return 0;
}
