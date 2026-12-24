// 0〜2（stdin・stdout・stderr）の向け先の付け替え: アプリの dup2 を終わりに戻すための控え、/usr/bin/sh のリダイレクトの
// 控え（monocs_fd_hold・put）、開いて直接 0〜2 に向けること。番号と中身の関係は vfs_fd.c と vfs.h の vfs_fd_map

#include <errno.h>
#include <fcntl.h>
#include "../kernel/lock.h"
#include "../kernel/svc.h"
#include "../libc/console.h"
#include "vfs_int.h"

// アプリの open（OS の関数の表。os/api/api.def）: アプリが 0〜2 を閉じていれば、いちばん小さいそれを返す（Linux と
// 同じく、空いているいちばん小さい番号。close(0); open("/dev/null", …) など）。中身は枠に置いたまま、枠の番号は
// 隠す（dup と同じ）。カーネルの中の open（シェルのリダイレクトなど）は、いつも枠の番号（3〜）
int app_open(const char *path, int flags, ...)
{
    bool remap = svc_owner() <= 0 && (vfs_fd_map[0] == FD_MAP_CLOSED || vfs_fd_map[1] == FD_MAP_CLOSED ||
                                      vfs_fd_map[2] == FD_MAP_CLOSED);
    vfs_alloc_high = remap;
    int s = open(path, flags, 0);
    vfs_alloc_high = false;
    if (s < FD_CONSOLE_COUNT || !remap)
        return s;
    FC_LOCK();
    int n = s;
    for (int c = 0; c < FD_CONSOLE_COUNT && n == s; c++)
        if (vfs_fd_map[c] == FD_MAP_CLOSED && slot_live_locked(s)) {
            point_locked(c, s, (flags & O_CLOEXEC) != 0);
            fd_hidden[s] = true;
            n = c;
        }
    FC_UNLOCK();
    return n;
}

// path を開いて 0〜2 の target に向ける（/usr/bin/sh のリダイレクト。monocs_fd_open）。中身の枠は表の上から取って
// 番号を隠す（open して dup2・close すると、その番号が動かすプログラムの open に使われず、Linux とずれた）
int vfs_open_console(int target, const char *path, int flags)
{
    if (target < 0 || target >= FD_CONSOLE_COUNT) {
        errno = EBADF;
        return -1;
    }
    vfs_alloc_high = true;
    int s = open(path, flags, 0644);
    vfs_alloc_high = false;
    if (s < 0)
        return -1;
    console_fd_changing(target);
    if (target != 1)
        console_fd_changing(1);
    FC_LOCK();
    int obj = -1;
    if (!slot_live_locked(s)) {
        FC_UNLOCK();
        errno = EBADF;
        return -1;
    }
    int m = vfs_fd_map[target];
    if (m > 0)
        obj = unref_locked(m - 1);
    point_locked(target, s, false);
    fd_hidden[s] = true;
    FC_UNLOCK();
    if (obj >= 0)
        vfs_close_object(obj);
    return target;
}

void vfs_fd_console_save(int16_t saved[3])
{
    for (int i = 0; i < FD_CONSOLE_COUNT; i++)
        saved[i] = vfs_fd_map[i];
}

void vfs_fd_console_restore(const int16_t saved[3])
{
    int obj[FD_CONSOLE_COUNT];
    bool changed = false;
    for (int i = 0; i < FD_CONSOLE_COUNT; i++)
        changed = changed || vfs_fd_map[i] != saved[i];
    if (!changed)
        return;
    if (vfs_fd_map[0] != saved[0])
        console_fd_changing(0);
    console_fd_changing(1);
    FC_LOCK();
    for (int i = 0; i < FD_CONSOLE_COUNT; i++) {
        int m = vfs_fd_map[i];
        obj[i] = -1;
        if (m == saved[i])
            continue;
        if (m > 0)
            obj[i] = unref_locked(m - 1);
        vfs_fd_map[i] = saved[i];
    }
    FC_UNLOCK();
    for (int i = 0; i < FD_CONSOLE_COUNT; i++)
        if (obj[i] >= 0)
            vfs_close_object(obj[i]);
}

// 0〜2 の向け先を、番号を使わずに控える（/usr/bin/sh のリダイレクトの段。monocs_shell.h の monocs_fd_hold）。
// 控えた中身は閉じない（参照を 1 つ持つ）。戻すのは vfs_fd_console_put（控えの参照はそこで向け先に移る）。
// dup で控えると番号を使い、sh が動かすプログラムの open の番号がずれた（Linux ではシェルの fd は子に見えない）。
// 持っている参照は持ち主ごとに覚え、put しないまま終わった（exit・例外・Ctrl-C）持ち主の分は vfs_close_owner で返す
#define FD_HELD_MAX 256
static struct { int owner; int16_t slot; } fd_held[FD_HELD_MAX];   // slot 0 は空き（中身の番号 + 1）

void vfs_fd_console_hold(int16_t saved[3])
{
    int owner = svc_owner();
    FC_LOCK();
    for (int i = 0; i < FD_CONSOLE_COUNT; i++) {
        int m = vfs_fd_map[i];
        saved[i] = (int16_t)m;
        if (m <= 0 || m - 1 < FD_CONSOLE_COUNT)
            continue;
        for (int k = 0; k < FD_HELD_MAX; k++) {
            if (!fd_held[k].slot) {
                fd_held[k].slot = (int16_t)m;
                fd_held[k].owner = owner;
                fd_refs[m - 1]++;
                break;
            }
        }
        // 表がいっぱいなら参照を持たない（その段の向け先は、内側で付け替えると閉じうる）
    }
    FC_UNLOCK();
}

// 控えの表から、向け先 m（中身の番号 + 1）を 1 つ外す（vfs_fc_lock の中で）。なければ（表があふれた）false
static bool held_take_locked(int m)
{
    int owner = svc_owner();
    for (int k = 0; k < FD_HELD_MAX; k++)
        if (fd_held[k].slot == m && fd_held[k].owner == owner) {
            fd_held[k].slot = 0;
            return true;
        }
    return false;
}

void vfs_fd_console_put(const int16_t saved[3])
{
    if (vfs_fd_map[0] != saved[0])
        console_fd_changing(0);
    console_fd_changing(1);
    int obj[2 * FD_CONSOLE_COUNT];
    FC_LOCK();
    for (int i = 0; i < FD_CONSOLE_COUNT; i++) {
        int m = vfs_fd_map[i], s = saved[i];
        obj[i] = obj[FD_CONSOLE_COUNT + i] = -1;
        if (m != s) {
            if (m > 0)
                obj[i] = unref_locked(m - 1);   // 今の向け先の分
            vfs_fd_map[i] = (int16_t)s;
            // 控えの参照は、そのまま向け先のものになる（表からは外す）
            if (s - 1 >= FD_CONSOLE_COUNT && !held_take_locked(s))
                fd_refs[s - 1]++;
        } else if (s - 1 >= FD_CONSOLE_COUNT && held_take_locked(s)) {
            obj[FD_CONSOLE_COUNT + i] = unref_locked(s - 1);
        }
    }
    FC_UNLOCK();
    for (int i = 0; i < 2 * FD_CONSOLE_COUNT; i++)
        if (obj[i] >= 0)
            vfs_close_object(obj[i]);
}

// 持ち主が put しないで終わった控えの参照を返す（vfs_close_owner から）
void held_release_owner(int owner)
{
    for (int k = 0; k < FD_HELD_MAX; k++) {
        FC_LOCK();
        int obj = -1;
        if (fd_held[k].slot && fd_held[k].owner == owner) {
            obj = unref_locked(fd_held[k].slot - 1);
            fd_held[k].slot = 0;
        }
        FC_UNLOCK();
        if (obj >= 0)
            vfs_close_object(obj);
    }
}

void vfs_fd_console_clear(int fd)
{
    if (fd >= 0 && fd < FD_CONSOLE_COUNT && vfs_fd_map[fd]) {
        console_fd_changing(fd);
        FC_LOCK();
        vfs_fd_map[fd] = 0;
        FC_UNLOCK();
    }
}
