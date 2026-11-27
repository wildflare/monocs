// dirname [-z] NAME...: 最後の名前を除いたフォルダ（GNU と同じ。2026-11-27）
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    char end = '\n';
    int c;
    while ((c = getopt(argc, argv, "z")) != -1) {
        if (c != 'z')
            return 1;
        end = '\0';
    }
    if (optind >= argc) {
        fprintf(stderr, "dirname: missing operand\nTry 'dirname --help' for more information.\n");
        return 1;
    }
    for (int i = optind; i < argc; i++) {
        const char *s = argv[i];
        size_t n = strlen(s);
        while (n > 1 && s[n - 1] == '/')    // 後ろの /
            n--;
        while (n > 0 && s[n - 1] != '/')    // 最後の名前
            n--;
        while (n > 1 && s[n - 1] == '/')    // その前の /
            n--;
        if (n == 0)
            printf("%c%c", s[0] == '/' ? '/' : '.', end);
        else
            printf("%.*s%c", (int)n, s, end);
    }
    return 0;
}
