// popen・pclose（一時ファイルで）と、一時ファイル（tmpnam・tmpfile）

#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "heap.h"
#include "../kernel/app.h"
#include "../kernel/kshell.h"
#include "timer.h"
#include "cpu.h"
#include "posix_int.h"

// popen・pclose（2026-11-14）: Monocs のパイプ（a | b）と同じく、一時ファイルを使う（同時には動かない）。
//   "r": その場でコマンドを最後まで動かして、標準出力を一時ファイルに書き、それを読む FILE を返す
//   "w": 一時ファイルに書く FILE を返し、pclose のときに、それを標準入力にしてコマンドを動かす
// pclose は system() と同じ形の終了状態。一時ファイルは /dev/tmp/.popenN（メモリの中。os/fs/memfile.c。入れ子の段とで別の名前）。アプリが pclose せずに
// 終わったら、一時ファイルを消す（posix_app_end）。コア 0 のアプリからだけ（ほかは NULL、ENOSYS）
#define POPEN_MAX 8
static struct {
    FILE *f;
    int depth;          // popen したアプリの入れ子の段（app_depth）
    bool write;
    int status;         // "r" のときの終了状態
    char *cmd;          // "w" のときに pclose で動かすコマンド（カーネル用のヒープ）
    char path[32];
} pops[POPEN_MAX];

FILE *popen(const char *command, const char *mode)
{
    if (!command || !mode || (mode[0] != 'r' && mode[0] != 'w')) {
        errno = EINVAL;
        return nullptr;
    }
    if (cpu_id() != 0 || !app_is_running()) {
        errno = ENOSYS;
        return nullptr;
    }
    int i = 0;
    while (i < POPEN_MAX && pops[i].f)
        i++;
    if (i == POPEN_MAX) {
        errno = EMFILE;
        return nullptr;
    }
    snprintf(pops[i].path, sizeof pops[i].path, "/dev/tmp/.popen%d", i + POPEN_MAX * app_depth());
    bool w = mode[0] == 'w';
    FILE *f;
    if (w) {
        malloc_kernel_begin();
        char *cmd = strdup(command);
        malloc_kernel_end();
        if (!cmd || !(f = fopen(pops[i].path, "w"))) {
            free(cmd);
            return nullptr;
        }
        pops[i].cmd = cmd;
        pops[i].status = 0;
    } else {
        pops[i].status = shell_system_redirect(command, nullptr, pops[i].path);
        f = fopen(pops[i].path, "r");
        if (!f) {
            remove(pops[i].path);
            return nullptr;
        }
        pops[i].cmd = nullptr;
    }
    pops[i].f = f;
    pops[i].depth = app_depth();
    pops[i].write = w;
    return f;
}

int pclose(FILE *stream)
{
    int i = 0;
    while (i < POPEN_MAX && (!stream || pops[i].f != stream))
        i++;
    if (i == POPEN_MAX) {
        errno = ECHILD;
        return -1;
    }
    pops[i].f = nullptr;
    fclose(stream);
    int status = pops[i].status;
    if (pops[i].write)
        status = shell_system_redirect(pops[i].cmd, pops[i].path, nullptr);
    free(pops[i].cmd);
    pops[i].cmd = nullptr;
    remove(pops[i].path);
    return status;
}

// アプリが pclose せずに終わった: 一時ファイルを消す（FILE はアプリの終わりに閉じている）
void popen_app_end(void)
{
    int depth = app_depth() + 1;    // 終わったアプリの段（app_call はもう抜けている）
    for (int i = 0; i < POPEN_MAX; i++)
        if (pops[i].f && pops[i].depth >= depth) {
            pops[i].f = nullptr;
            free(pops[i].cmd);
            pops[i].cmd = nullptr;
            remove(pops[i].path);
        }
}

// ---- 一時ファイル（tmpnam・tmpfile。2026-11-16。Lua の os.tmpname・io.tmpfile） ----
// Linux と同じく /tmp に置く（なければ作る）。名前は /tmp/tmpNNNNNN（L_tmpnam は 20。アプリには run.c が
// __L_tmpnam=20 を渡す）。FAT は開いたままのファイルを消せないので、tmpfile のファイルはアプリの終わりに消す
// （popen の一時ファイルと同じ）。tmpnam で名前を取っただけのものは、アプリが消す（Linux と同じ）

#define TMP_DIR     "/tmp"
#define TMPFILE_MAX 16
static unsigned tmp_seq;
static struct {
    char path[24];
    int depth;          // tmpfile を呼んだアプリの入れ子の段
} tmps[TMPFILE_MAX];

char *tmpnam(char *s)
{
    static char buf[20];
    char *out = s ? s : buf;
    mkdir(TMP_DIR, 0777);
    for (int tries = 0; tries < 1000; tries++) {
        unsigned v = (unsigned)(timer_now_us() ^ (uint64_t)++tmp_seq * 2654435761u) % 1000000;
        snprintf(out, 20, TMP_DIR "/tmp%06u", v);
        struct stat st;
        if (stat(out, &st) != 0)
            return out;
    }
    return nullptr;
}

FILE *tmpfile(void)
{
    int i = 0;
    while (i < TMPFILE_MAX && tmps[i].path[0])
        i++;
    char name[20];
    if (i == TMPFILE_MAX || !tmpnam(name)) {
        errno = EMFILE;
        return nullptr;
    }
    FILE *f = fopen(name, "w+b");
    if (!f)
        return nullptr;
    snprintf(tmps[i].path, sizeof tmps[i].path, "%s", name);
    tmps[i].depth = app_depth();
    return f;
}

// アプリが終わった: tmpfile のファイルを消す（FILE はアプリの終わりに閉じている）
void tmpfile_app_end(void)
{
    int depth = app_depth() + 1;    // 終わったアプリの段
    for (int i = 0; i < TMPFILE_MAX; i++)
        if (tmps[i].path[0] && tmps[i].depth >= depth) {
            remove(tmps[i].path);
            tmps[i].path[0] = '\0';
        }
}
