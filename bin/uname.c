// uname [-asnrvmpio]: OS と機械の名前（GNU の uname と同じ書き方。2026-11-27）。Monocs では
// -s Monocs、-n monocs、-r 0.1（仮の版）、-m aarch64、-o Monocs
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <sys/utsname.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    enum { S = 1, N = 2, R = 4, V = 8, M = 16, P = 32, I = 64, O = 128 };
    int want = 0, c;
    static const struct option {
        const char *name;
        int bit;
    } longs[] = {{"--all", -1}, {"--kernel-name", S}, {"--nodename", N}, {"--kernel-release", R},
                 {"--kernel-version", V}, {"--machine", M}, {"--processor", P}, {"--hardware-platform", I},
                 {"--operating-system", O}};
    for (int i = 1; i < argc; i++)
        for (size_t k = 0; k < sizeof longs / sizeof longs[0]; k++)
            if (!strcmp(argv[i], longs[k].name)) {
                want |= longs[k].bit < 0 ? (S | N | R | V | M | O) : longs[k].bit;
                argv[i] = (char *)"-";
            }
    while ((c = getopt(argc, argv, "asnrvmpio")) != -1) {
        switch (c) {
        case 'a': want |= S | N | R | V | M | O | P | I | 256; break;
        case 's': want |= S; break;
        case 'n': want |= N; break;
        case 'r': want |= R; break;
        case 'v': want |= V; break;
        case 'm': want |= M; break;
        case 'p': want |= P; break;
        case 'i': want |= I; break;
        case 'o': want |= O; break;
        default: return 1;
        }
    }
    for (int i = optind; i < argc; i++)
        if (strcmp(argv[i], "-")) {
            fprintf(stderr, "uname: extra operand '%s'\nTry 'uname --help' for more information.\n", argv[i]);
            return 1;
        }
    if (!want)
        want = S;
    struct utsname u;
    uname(&u);
    const char *f[8] = {u.sysname, u.nodename, u.release, u.version, u.machine, "unknown", "unknown", "Monocs"};
    bool first = true;
    for (int b = 0; b < 8; b++) {
        if (!(want & (1 << b)))
            continue;
        // -a は、わからない processor・platform を出さない（GNU と同じ）
        if ((want & 256) && (b == 5 || b == 6))
            continue;
        printf("%s%s", first ? "" : " ", f[b]);
        first = false;
    }
    putchar('\n');
    return 0;
}
