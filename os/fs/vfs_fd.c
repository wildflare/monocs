// ファイルの番号（fd）と中身の枠: 割り当て、dup・dup2・fcntl、標準入出力の付け替え（vfs.h の vfs_fd_map の説明）

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include "../libc/console.h"
#include "../libc/socket_os.h"
#include "../libc/pipe_os.h"
#include "../kernel/lock.h"
#include "../kernel/svc.h"
#include "vfs_int.h"

// カーネルは ISO の C23 でビルドするので、picolibc の fcntl.h はこれらを隠す（値は picolibc のもの。アプリと同じ）
#ifndef F_DUPFD_CLOEXEC
#define F_DUPFD_CLOEXEC 14
#endif

struct vfs_file vfs_files[VFS_MAX_FILES];
static bool fd_sock[VFS_MAX_FILES];     // ソケットが使っている番号（vfs_files[].used は偽のまま）

// dup・dup2（vfs.h の vfs_fd_map の説明。vfs_fc_lock で守る）
int16_t vfs_fd_map[VFS_MAX_FILES];
static uint16_t fd_refs[VFS_MAX_FILES];     // 枠 t の中身を指す、ほかの番号の数
bool fd_hidden[VFS_MAX_FILES];       // 番号 t は閉じたが、ほかの番号が指すので中身を残している
bool fd_cloexec[VFS_MAX_FILES];      // FD_CLOEXEC（exec がないので覚えるだけ）
int fd_owner[VFS_MAX_FILES];         // dup した番号を作った持ち主（終わったら外す）
static int target_locked(int old);
static int dup_from(int old, int min, bool cloexec);

struct vfs_file *vfs_get_file(int fd)
{
    if (fd < FD_CONSOLE_COUNT || fd >= VFS_MAX_FILES || !vfs_files[fd].used) {
        errno = EBADF;
        return nullptr;
    }
    return &vfs_files[fd];
}

// ファイルの表の空きを取り、使用中にする（vfs_fc_lock の中で）。いっぱいなら -1
// app_open が 0〜2 に向ける枠は、上から取る（隠す番号が、アプリの使う小さな番号をふさがないように）
_Thread_local bool vfs_alloc_high;

int slot_alloc_locked(void)
{
    for (int i = FD_CONSOLE_COUNT; i < VFS_MAX_FILES; i++) {
        int fd = vfs_alloc_high ? VFS_MAX_FILES - 1 - (i - FD_CONSOLE_COUNT) : i;
        if (!vfs_files[fd].used && !fd_sock[fd] && !vfs_fd_map[fd]) {
            vfs_files[fd].used = true;
            fd_cloexec[fd] = false;
            vfs_files[fd].owner = svc_owner();
            vfs_files[fd].fc = nullptr;
            vfs_files[fd].null = false;
            vfs_files[fd].tty = false;
            vfs_files[fd].dir = false;
            vfs_files[fd].pos = 0;
            vfs_files[fd].past = false;
            vfs_files[fd].stale = false;
            vfs_files[fd].append = false;
            vfs_files[fd].key[0] = '\0';
            return fd;
        }
    }
    return -1;
}

// 枠 t の中身を閉じた（vfs_fc_lock の中で）。まだ指している番号があれば外す（アプリ・サービスの終わりに
// 持ち主の中身をまとめて閉じたとき）
void slot_gone_locked(int t)
{
    fd_hidden[t] = false;
    fd_cloexec[t] = false;
    if (!fd_refs[t])
        return;
    for (int n = 0; n < VFS_MAX_FILES; n++)
        if (vfs_fd_map[n] == t + 1)
            vfs_fd_map[n] = 0;
    fd_refs[t] = 0;
}

int vfs_fd_take_socket(void)
{
    FC_LOCK();
    int fd = slot_alloc_locked();
    if (fd >= 0) {
        vfs_files[fd].used = false;
        fd_sock[fd] = true;
    }
    FC_UNLOCK();
    return fd;
}

void vfs_fd_put_socket(int fd)
{
    epoll_forget(fd);       // 閉じた fd は、すべての epoll から外す（Linux と同じ。os/libc/epoll.c）
    FC_LOCK();
    if (fd >= FD_CONSOLE_COUNT && fd < VFS_MAX_FILES) {
        fd_sock[fd] = false;
        slot_gone_locked(fd);
    }
    FC_UNLOCK();
}

void slot_free(int fd)
{
    FC_LOCK();
    vfs_files[fd].used = false;
    vfs_files[fd].fc = nullptr;
    slot_gone_locked(fd);
    FC_UNLOCK();
}

// 開いているファイルの fd か（select・poll。os/libc/select.c）
bool vfs_fd_open(int fd)
{
    fd = vfs_fd_slot(fd);
    return fd >= FD_CONSOLE_COUNT && fd < VFS_MAX_FILES && vfs_files[fd].used;
}

int fcntl(int fd, int cmd, ...)
{
    va_list ap;
    va_start(ap, cmd);
    int arg = 0;
    struct flock *lk = nullptr;
    if (cmd == F_GETLK || cmd == F_SETLK || cmd == F_SETLKW)
        lk = va_arg(ap, struct flock *);
    else
        arg = va_arg(ap, int);
    va_end(ap);
    switch (cmd) {
    case F_DUPFD:
    case F_DUPFD_CLOEXEC:
        return dup_from(fd, arg, cmd == F_DUPFD_CLOEXEC);
    case F_GETFD:
    case F_SETFD: {
        // FD_CLOEXEC（exec がないので覚えて返すだけ）。番号ごと
        FC_LOCK();
        bool ok = target_locked(fd) >= 0;
        int r = 0;
        if (ok && cmd == F_GETFD)
            r = fd_cloexec[fd] ? FD_CLOEXEC : 0;
        else if (ok)
            fd_cloexec[fd] = (arg & FD_CLOEXEC) != 0;
        FC_UNLOCK();
        if (!ok) {
            errno = EBADF;
            return -1;
        }
        return r;
    }
    }
    fd = vfs_fd_slot(fd);
    bool sock = socket_is_fd(fd), pip = pipe_is_fd(fd), ep = epoll_is_fd(fd);
    if (ep && (cmd == F_GETFL || cmd == F_SETFL))
        return cmd == F_GETFL ? epoll_get_flags(fd) : epoll_set_flags(fd, arg);     // epoll・timerfd
    pip = pip || ep;
    if (!sock && !pip && !(fd >= 0 && fd < FD_CONSOLE_COUNT) && !vfs_fd_open(fd)) {
        errno = EBADF;
        return -1;
    }
    switch (cmd) {
    case F_GETFL:
        return sock ? socket_get_flags(fd) : pip ? pipe_get_flags(fd) : O_RDWR;
    case F_SETFL:
        return sock ? socket_set_flags(fd, arg) : pip ? pipe_set_flags(fd, arg) : 0;
    case F_GETLK:
    case F_SETLK:
    case F_SETLKW:
        if (sock || pip || !lk) {
            errno = sock || pip ? EINVAL : EFAULT;
            return -1;
        }
        if (cmd == F_GETLK)
            lk->l_type = F_UNLCK;
        return 0;
    default:
        errno = EINVAL;
        return -1;
    }
}

int isatty(int fd)
{
    fd = vfs_fd_slot(fd);   // 0〜2 は既定の向け先、dup2 で向けたファイル・ソケットなどは端末でない
    // stdin・stdout・stderr はシェルのリダイレクト・パイプ・ssh の exec の間はファイル（os/libc/syscalls.c）
    if ((fd == 0 && console_in_is_file()) || (fd == 1 && console_out_is_file()) || (fd == 2 && console_err_is_file())) {
        errno = ENOTTY;
        return 0;
    }
    if ((fd >= 0 && fd < FD_CONSOLE_COUNT) || vfs_fd_is_tty(fd))
        return 1;
    errno = ENOTTY;
    return 0;
}

// ---- dup・dup2（2026-12-11。vfs.h の vfs_fd_map の説明） ----

int vfs_fd_slot_slow(int fd)
{
    if (fd < FD_CONSOLE_COUNT && svc_owner() > 0)
        return fd;              // サービスの 0〜2 はいつもコンソール
    int m = vfs_fd_map[fd];
    return m == FD_MAP_CLOSED ? -1 : m == 0 ? fd : m - 1;
}

// 0〜2 をアプリが使うか（サービスの 0〜2 はコンソールのまま。dup2・close で変えない）
bool console_number(int n)
{
    return n >= 0 && n < FD_CONSOLE_COUNT && svc_owner() <= 0;
}

// 枠 t に中身があるか（vfs_fc_lock の中で）
bool slot_live_locked(int t)
{
    return t >= FD_CONSOLE_COUNT && t < VFS_MAX_FILES && (vfs_files[t].used || fd_sock[t]);
}

// 番号 n が空いているか（vfs_fc_lock の中で）。3〜 は、枠も空いていること（中身の枠は、その番号のまま）
static bool number_free_locked(int n)
{
    if (n < FD_CONSOLE_COUNT)
        return console_number(n) && vfs_fd_map[n] == FD_MAP_CLOSED;
    return !vfs_files[n].used && !fd_sock[n] && !vfs_fd_map[n];
}

// 番号 old が指す中身（0〜2 はコンソールの既定の向け先）。開いていなければ -1（vfs_fc_lock の中で）
static int target_locked(int old)
{
    if (old < 0 || old >= VFS_MAX_FILES)
        return -1;
    int t = vfs_fd_slot(old);
    if (t < 0)
        return -1;
    if (t < FD_CONSOLE_COUNT)
        return t;
    if (!slot_live_locked(t) || (t == old && fd_hidden[t]))
        return -1;
    return t;
}

// 中身 t を指す番号が 1 つ減った（vfs_fc_lock の中で）。中身を閉じるときは枠を返す（ロックの外で vfs_close_object）
int unref_locked(int t)
{
    if (t < FD_CONSOLE_COUNT)
        return -1;
    if (fd_refs[t])
        fd_refs[t]--;
    if (!fd_refs[t] && fd_hidden[t]) {
        fd_hidden[t] = false;
        return t;
    }
    return -1;
}

// 番号 n を中身 t に向ける（n は空いている。vfs_fc_lock の中で）
void point_locked(int n, int t, bool cloexec)
{
    vfs_fd_map[n] = (int16_t)(t == n ? 0 : t + 1);
    if (t != n && t >= FD_CONSOLE_COUNT)
        fd_refs[t]++;
    fd_cloexec[n] = cloexec;
    fd_owner[n] = svc_owner();
}

// 番号 n を閉じる（vfs_fc_lock の中で）。中身を閉じるときは枠を *obj に、epoll から外す番号を *forget に
int unbind_locked(int n, int *obj, int *forget)
{
    *obj = *forget = -1;
    if (n < 0 || n >= VFS_MAX_FILES) {
        errno = EBADF;
        return -1;
    }
    int m = vfs_fd_map[n];
    if (n < FD_CONSOLE_COUNT) {
        if (!console_number(n))
            return 0;               // サービスの 0〜2（前と同じく何もしない）
        if (m == FD_MAP_CLOSED) {
            errno = EBADF;
            return -1;
        }
        vfs_fd_map[n] = FD_MAP_CLOSED;
        fd_cloexec[n] = false;
        if (m)
            *obj = unref_locked(m - 1);
        return 0;
    }
    fd_cloexec[n] = false;
    if (m) {
        vfs_fd_map[n] = 0;
        *forget = n;
        *obj = unref_locked(m - 1);
        return 0;
    }
    if (!slot_live_locked(n) || fd_hidden[n]) {
        errno = EBADF;
        return -1;
    }
    *forget = n;
    if (fd_refs[n])
        fd_hidden[n] = true;        // ほかの番号が指している: 中身は残す
    else
        *obj = n;
    return 0;
}

// min 以上の空いている番号を old の中身に向ける
static int dup_from(int old, int min, bool cloexec)
{
    if (min < 0 || min >= VFS_MAX_FILES) {
        errno = EINVAL;
        return -1;
    }
    FC_LOCK();
    int t = target_locked(old);
    int n = -1;
    if (t >= 0)
        for (int i = min; i < VFS_MAX_FILES && n < 0; i++)
            if (number_free_locked(i))
                n = i;
    if (t >= 0 && n >= 0)
        point_locked(n, t, cloexec);
    FC_UNLOCK();
    if (t < 0) {
        errno = EBADF;
        return -1;
    }
    if (n < 0) {
        errno = EMFILE;
        return -1;
    }
    return n;
}

int dup(int fd)
{
    return dup_from(fd, 0, false);
}

static int dup_to(int old, int n, bool cloexec)
{
    if (n < 0 || n >= VFS_MAX_FILES || (n < FD_CONSOLE_COUNT && !console_number(n))) {
        errno = EBADF;
        return -1;
    }
    if (n < FD_CONSOLE_COUNT)
        console_fd_changing(n);
    for (;;) {
        int obj = -1, forget = -1;
        FC_LOCK();
        int t = target_locked(old);
        if (t < 0) {
            FC_UNLOCK();
            errno = EBADF;
            return -1;
        }
        int m = vfs_fd_map[n];
        int cur = n < FD_CONSOLE_COUNT ? (m == FD_MAP_CLOSED ? -2 : m ? m - 1 : n)
                                       : m ? m - 1 : slot_live_locked(n) && !fd_hidden[n] ? n : -2;
        if (old == n || cur == t) {     // もう同じ中身を指している
            if (old != n)
                fd_cloexec[n] = cloexec;
            FC_UNLOCK();
            return n;
        }
        // n が開いていれば閉じる（Linux と同じく黙って）
        bool open = n < FD_CONSOLE_COUNT ? vfs_fd_map[n] != FD_MAP_CLOSED : vfs_fd_map[n] || slot_live_locked(n);
        if (open && n >= FD_CONSOLE_COUNT && !vfs_fd_map[n] && (fd_hidden[n] || fd_refs[n])) {
            // n の枠の中身をほかの番号が指している: 枠を空けられない（Linux にはない制限。まれ）
            FC_UNLOCK();
            errno = EBUSY;
            return -1;
        }
        if (open)
            unbind_locked(n, &obj, &forget);
        if (obj == n) {
            // n 自身の中身を閉じてから向ける（閉じるのはロックの外。その間に取られたら、もう一度）
            FC_UNLOCK();
            vfs_close_object(n);
            continue;
        }
        point_locked(n, t, cloexec);
        FC_UNLOCK();
        if (forget >= 0)
            epoll_forget(forget);
        if (obj >= 0)
            vfs_close_object(obj);
        return n;
    }
}

int dup2(int fd, int fd2)
{
    return dup_to(fd, fd2, false);
}

int dup3(int fd, int fd2, int flags)
{
    if (fd == fd2 || (flags & ~O_CLOEXEC)) {
        errno = EINVAL;
        return -1;
    }
    return dup_to(fd, fd2, (flags & O_CLOEXEC) != 0);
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

// 控えの参照を 1 つ返す（vfs_fc_lock の中で）。覚えていなければ（表があふれた）返さない
static int held_drop_locked(int m)
{
    int owner = svc_owner();
    for (int k = 0; k < FD_HELD_MAX; k++)
        if (fd_held[k].slot == m && fd_held[k].owner == owner) {
            fd_held[k].slot = 0;
            return unref_locked(m - 1);
        }
    return -1;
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
            if (s > 0 && s - 1 >= FD_CONSOLE_COUNT) {
                bool found = false;
                for (int k = 0; k < FD_HELD_MAX && !found; k++)
                    if (fd_held[k].slot == s && fd_held[k].owner == svc_owner()) {
                        fd_held[k].slot = 0;
                        found = true;
                    }
                if (!found)
                    fd_refs[s - 1]++;
            }
        } else if (s > 0 && s - 1 >= FD_CONSOLE_COUNT) {
            obj[FD_CONSOLE_COUNT + i] = held_drop_locked(s);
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
