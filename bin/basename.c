// basename NAME [SUFFIX] | basename -a [-s SUFFIX] [-z] NAME...: 前のフォルダ（と後ろの SUFFIX）を除く（GNU と同じ。2026-11-27）
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void put(const char *name, const char *suffix, char end)
{
    size_t n = strlen(name);
    while (n > 1 && name[n - 1] == '/')
        n--;
    size_t b = n;
    while (b > 0 && name[b - 1] != '/')
        b--;
    if (n == 0) {           // ""
        printf("%c", end);
        return;
    }
    if (b == n)             // "/" だけ（"//" も）
        b = n - 1;
    size_t len = n - b;
    size_t sl = suffix ? strlen(suffix) : 0;
    if (sl && sl < len && !strncmp(name + n - sl, suffix, sl))
        len -= sl;
    printf("%.*s%c", (int)len, name + b, end);
}

int main(int argc, char **argv)
{
    bool multi = false;
    const char *suffix = nullptr;
    char end = '\n';
    int c;
    while ((c = getopt(argc, argv, "as:z")) != -1) {
        if (c == 'a')
            multi = true;
        else if (c == 's')
            suffix = optarg, multi = true;
        else if (c == 'z')
            end = '\0';
        else
            return 1;
    }
    if (optind >= argc) {
        fprintf(stderr, "basename: missing operand\nTry 'basename --help' for more information.\n");
        return 1;
    }
    if (!multi) {
        if (argc - optind > 2) {
            fprintf(stderr, "basename: extra operand '%s'\nTry 'basename --help' for more information.\n", argv[optind + 2]);
            return 1;
        }
        put(argv[optind], optind + 1 < argc ? argv[optind + 1] : nullptr, end);
        return 0;
    }
    for (int i = optind; i < argc; i++)
        put(argv[i], suffix, end);
    return 0;
}
