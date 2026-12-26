// tee [-a] [-i] [FILE...]: 標準入力を標準出力とファイルに写す（GNU と同じ。2026-11-27）
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "closeout.h"

#define MAX_FILES 64

int main(int argc, char **argv)
{
    bool append = false;
    int c;
    while ((c = getopt(argc, argv, "aip")) != -1) {
        if (c == 'a')
            append = true;
        else if (c == 'i')
            signal(SIGINT, SIG_IGN);
        else if (c != 'p')
            return 1;
    }
    FILE *out[MAX_FILES + 1];
    const char *names[MAX_FILES + 1];
    int n = 0, status = 0;
    out[n] = stdout;
    names[n++] = "standard output";
    for (int i = optind; i < argc && n <= MAX_FILES; i++) {
        FILE *f = fopen(argv[i], append ? "a" : "w");
        if (!f) {
            fprintf(stderr, "tee: %s: %s\n", argv[i], strerror(errno));
            status = 1;
            continue;
        }
        out[n] = f;
        names[n++] = argv[i];
    }
    char buf[4096];
    ssize_t r;
    while ((r = read(0, buf, sizeof buf)) > 0)
        for (int k = 0; k < n; k++)
            if (out[k] && fwrite(buf, 1, (size_t)r, out[k]) != (size_t)r) {
                fprintf(stderr, "tee: %s: %s\n", names[k], strerror(errno));
                out[k] = nullptr;
                status = 1;
            }
    for (int k = 0; k < n; k++)
        if (out[k]) {
            if (k && !close_out(out[k], "tee", names[k]))
                status = 1;
        }
    return status;
}
