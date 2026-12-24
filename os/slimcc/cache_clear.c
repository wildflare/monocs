// コンパイルのキャッシュ: 消す（古いコンパイラのもの・全部・1 つのプログラムの分）と、数と大きさ。シェルの cache コマンド

#define _DEFAULT_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "cache_int.h"

static void remove_tree(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d)
        return;
    char path[PATH_MAX];
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(path, &st) == 0 && S_ISDIR(st.st_mode))
            remove_tree(path);
        else
            unlink(path);
    }
    closedir(d);
    rmdir(dir);
}

// 起動して最初に使うとき、今のコンパイラのもののほかは消す
void cache_begin(void)
{
    static bool cleaned;
    if (cleaned)
        return;
    cleaned = true;
    char dir[CACHE_DIR_MAX];
    cache_dir(dir);
    const char *mine = strrchr(dir, '/') + 1;
    DIR *d = opendir(CACHE_DIR);
    if (!d)
        return;
    char names[16][64];
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < 16)
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..") && strcasecmp(e->d_name, mine))
            snprintf(names[n++], sizeof(names[0]), "%s", e->d_name);
    closedir(d);
    for (int i = 0; i < n; i++) {
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", CACHE_DIR, names[i]);
        remove_tree(path);
    }
}

// 今のカーネルのキャッシュの数と大きさ
void cache_usage(int *files, uint64_t *bytes)
{
    char dir[CACHE_DIR_MAX];
    cache_dir(dir);
    *files = 0;
    *bytes = 0;
    DIR *d = opendir(dir);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d))) {
        char path[PATH_MAX];
        struct stat st;
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
            (*files)++;
            *bytes += (uint64_t)st.st_size;
        }
    }
    closedir(d);
}

void cache_clear(void)
{
    remove_tree(CACHE_DIR);
    image_cache_changed(nullptr);   // メモリに覚えたつないだ結果も捨てる（os/slimcc/run.c）
}

// 1 つのプログラムのキャッシュを消す（2026-11-21。ユーザーの「vim のキャッシュだけ削除」）: abs（絶対パス）がファイルなら
// そのファイルの、フォルダならその下のソースのもの。中身の頭にあるソースの絶対パスで決める（場所の名前はハッシュ）。
// 消した数を返す
int cache_clear_program(const char *abs, bool dir)
{
    char cdir[CACHE_DIR_MAX];
    cache_dir(cdir);
    size_t al = strlen(abs);
    while (al > 1 && abs[al - 1] == '/')
        al--;
    int removed = 0;
    DIR *d = opendir(cdir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            char path[PATH_MAX], src[PATH_MAX];
            snprintf(path, sizeof(path), "%s/%s", cdir, e->d_name);
            if (!cache_entry_source(path, src))
                continue;
            bool mine = dir ? !strncasecmp(src, abs, al) && (src[al] == '/' || al == 1) : !strcasecmp(src, abs);
            if (mine && remove(path) == 0)
                removed++;
        }
        closedir(d);
    }
    char key[PATH_MAX];
    size_t i = 0;
    for (; i < al && i + 1 < sizeof(key); i++)
        key[i] = (char)tolower((unsigned char)abs[i]);
    key[i] = '\0';
    image_cache_changed(key);
    return removed;
}
