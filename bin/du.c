// du [-a] [-s] [-c] [-h] [-k] [-m] [-b] [--apparent-size] [-d N] [-x] [FILE...]: 使っている量（GNU と同じ。2026-11-27）。
// 既定は 1024 バイトの単位で、SD カードで実際に使っている量（FAT のクラスタに切り上げた st_blocks）。-b は中身の
// 大きさ（--apparent-size --block-size=1）。フォルダは中を全部足した後に出す（後順）。並びは readdir の順
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <getopt.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static bool all, summarize, total, human, apparent;
static long long unit = 1024;
static long max_depth = -1;
static int status;

static void print_size(long long bytes, const char *path)
{
    if (human) {
        // GNU と同じ: 1024 の単位、切り上げ、10 より小さければ小数 1 桁
        static const char units[] = "KMGTPE";
        if (bytes < 1024) {
            printf("%lld\t%s\n", bytes, path);
            return;
        }
        double v = (double)bytes;
        int u = -1;
        while (v >= 1024 && u < 5) {
            v /= 1024;
            u++;
        }
        if (v < 10) {
            double r = (double)(long long)(v * 10);
            if (r < v * 10)
                r += 1;
            if (r >= 100) {
                printf("%d%c\t%s\n", 10, units[u], path);
                return;
            }
            printf("%.1f%c\t%s\n", r / 10, units[u], path);
        } else {
            long long r = (long long)v;
            if ((double)r < v)
                r++;
            if (r >= 1024 && u < 5)
                printf("1.0%c\t%s\n", units[u + 1], path);
            else
                printf("%lld%c\t%s\n", r, units[u], path);
        }
        return;
    }
    printf("%lld\t%s\n", (bytes + unit - 1) / unit, path);
}

// 中身の大きさ（-b・--apparent-size）のときは、フォルダ自身は数えない（GNU と同じ）
static long long usage_of(const struct stat *st)
{
    if (apparent)
        return S_ISDIR(st->st_mode) ? 0 : (long long)st->st_size;
    return (long long)st->st_blocks * 512;
}

static long long walk(const char *path, int depth)
{
    struct stat st;
    if (lstat(path, &st) != 0) {
        fprintf(stderr, "du: cannot access '%s': %s\n", path, strerror(errno));
        status = 1;
        return 0;
    }
    long long sum = usage_of(&st);
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (!d) {
            fprintf(stderr, "du: cannot read directory '%s': %s\n", path, strerror(errno));
            status = 1;
        } else {
            // 名前を先に全部読む（下へ進む間、フォルダを開いたままにしない）
            char **names = nullptr;
            size_t n = 0, cap = 0;
            struct dirent *e;
            while ((e = readdir(d)) != nullptr) {
                if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
                    continue;
                if (n == cap) {
                    cap = cap ? cap * 2 : 32;
                    names = realloc(names, cap * sizeof(char *));
                }
                names[n++] = strdup(e->d_name);
            }
            closedir(d);
            for (size_t i = 0; i < n; i++) {
                char child[PATH_MAX];
                size_t l = strlen(path);
                snprintf(child, sizeof child, "%s%s%s", path, l && path[l - 1] == '/' ? "" : "/", names[i]);
                sum += walk(child, depth + 1);
                free(names[i]);
            }
            free(names);
        }
        if (!summarize && (max_depth < 0 || depth <= max_depth))
            print_size(sum, path);
        else if (summarize && depth == 0)
            print_size(sum, path);
    } else if ((all && !summarize && (max_depth < 0 || depth <= max_depth)) || depth == 0) {
        print_size(sum, path);
    }
    return sum;
}

int main(int argc, char **argv)
{
    static const struct option longs[] = {{"all", no_argument, nullptr, 'a'},
                                          {"summarize", no_argument, nullptr, 's'},
                                          {"total", no_argument, nullptr, 'c'},
                                          {"human-readable", no_argument, nullptr, 'h'},
                                          {"bytes", no_argument, nullptr, 'b'},
                                          {"apparent-size", no_argument, nullptr, 1},
                                          {"max-depth", required_argument, nullptr, 'd'},
                                          {"one-file-system", no_argument, nullptr, 'x'},
                                          {}};
    int c;
    while ((c = getopt_long(argc, argv, "aschkmbd:xSl", longs, nullptr)) != -1) {
        switch (c) {
        case 'a': all = true; break;
        case 's': summarize = true; break;
        case 'c': total = true; break;
        case 'h': human = true; break;
        case 'k': unit = 1024; human = false; break;
        case 'm': unit = 1024 * 1024; human = false; break;
        case 'b': apparent = true; unit = 1; break;
        case 1: apparent = true; break;
        case 'd': max_depth = atol(optarg); break;
        case 'x': case 'S': case 'l': break;
        default: fprintf(stderr, "Try 'du --help' for more information.\n"); return 1;
        }
    }
    if (all && summarize) {
        fprintf(stderr, "du: cannot both summarize and show all entries\nTry 'du --help' for more information.\n");
        return 1;
    }
    long long sum = 0;
    if (optind >= argc)
        sum += walk(".", 0);
    for (int i = optind; i < argc; i++)
        sum += walk(argv[i], 0);
    if (total)
        print_size(sum, "total");
    return status;
}
