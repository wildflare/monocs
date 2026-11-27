// free [-b|-k|-m|-g|-h] [--si] [-t] [-w]: メモリの量（procps の free と同じ書き方と出力の形。2026-11-27）。
// total はヒープの領域全体（カーネル用とアプリ用で分け合う）、buff/cache はファイルのキャッシュ、used はそのほかの
// 使っている量、available は free と buff/cache の和（キャッシュは要れば捨てられる）。Swap はない（いつも 0）。
// top と同じ数え方（OS の monocs_sysstat）
#define _GNU_SOURCE
#include <monocs.h>
#include <getopt.h>
#include <stdio.h>
#include <string.h>

static long long unit = 1024;
static bool human, si;

static void cell(unsigned long long bytes)
{
    if (!human) {
        printf("%12llu", bytes / (unsigned long long)unit);
        return;
    }
    // procps と同じ: B・Ki・Mi・Gi…（--si なら B・K・M・G…）、3 桁より小さければ小数 1 桁
    static const char *const bin[] = {"B", "Ki", "Mi", "Gi", "Ti", "Pi"}, *const dec[] = {"B", "K", "M", "G", "T", "P"};
    double base = si ? 1000 : 1024, v = (double)bytes;
    int u = 0;
    while (v >= base && u < 5) {
        v /= base;
        u++;
    }
    char s[24];
    if (u == 0)
        snprintf(s, sizeof s, "%.0f%s", v, dec[0]);
    else if (v < 10)
        snprintf(s, sizeof s, "%.1f%s", v, si ? dec[u] : bin[u]);
    else
        snprintf(s, sizeof s, "%.0f%s", v, si ? dec[u] : bin[u]);
    printf("%12s", s);
}

int main(int argc, char **argv)
{
    static const struct option longs[] = {{"bytes", no_argument, nullptr, 'b'},  {"kibi", no_argument, nullptr, 'k'},
                                          {"mebi", no_argument, nullptr, 'm'},   {"gibi", no_argument, nullptr, 'g'},
                                          {"human", no_argument, nullptr, 'h'},  {"si", no_argument, nullptr, 1},
                                          {"total", no_argument, nullptr, 't'},  {"wide", no_argument, nullptr, 'w'},
                                          {}};
    bool totals = false, wide = false;
    int c;
    while ((c = getopt_long(argc, argv, "bkmghtw", longs, nullptr)) != -1) {
        switch (c) {
        case 'b': unit = 1; break;
        case 'k': unit = 1024; break;
        case 'm': unit = 1024 * 1024; break;
        case 'g': unit = 1024 * 1024 * 1024; break;
        case 'h': human = true; break;
        case 1: si = true; break;
        case 't': totals = true; break;
        case 'w': wide = true; break;
        default: fprintf(stderr, "Try 'free --help' for more information.\n"); return 1;
        }
    }
    MonocsSysStat st;
    monocs_sysstat(&st);
    unsigned long long in_use = st.kernel_in_use + st.app_in_use, cache = st.file_cache;
    unsigned long long used = in_use > cache ? in_use - cache : 0;
    unsigned long long freeb = st.mem_total > in_use ? st.mem_total - in_use : 0;
    if (wide)
        printf("               total        used        free      shared     buffers       cache   available\n");
    else
        printf("               total        used        free      shared  buff/cache   available\n");
    printf("%-8s", "Mem:");
    cell(st.mem_total);
    cell(used);
    cell(freeb);
    cell(0);
    if (wide) {
        cell(0);
        cell(cache);
    } else {
        cell(cache);
    }
    cell(freeb + cache);
    printf("\n%-8s", "Swap:");
    cell(0);
    cell(0);
    cell(0);
    putchar('\n');
    if (totals) {
        printf("%-8s", "Total:");
        cell(st.mem_total);
        cell(used);
        cell(freeb);
        putchar('\n');
    }
    return 0;
}
