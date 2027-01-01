// プロセスとユーザーの関数: fork・exec（ない）、wait、uid・passwd・group、uname、getrusage・rlimit・優先度、dlopen（ない）

#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <pwd.h>
#include <grp.h>
#include <unistd.h>
#include "timer.h"
#include "../kernel/smp.h"
#include "../fs/vfs.h"
#include <malloc.h>
#include "cpu.h"
#include "../api/include/sys/resource.h"
#include "../api/include/sys/utsname.h"
#include "../kernel/version.h"
#include "posix_int.h"

int uname(struct utsname *u)
{
    if (!u) {
        errno = EFAULT;
        return -1;
    }
    memset(u, 0, sizeof(*u));
    snprintf(u->sysname, sizeof u->sysname, "Monocs");
    if (gethostname(u->nodename, sizeof u->nodename) != 0)
        snprintf(u->nodename, sizeof u->nodename, "monocs");
    snprintf(u->release, sizeof u->release, "%s", monocs_version);
    snprintf(u->version, sizeof u->version, "#1 SMP");
    snprintf(u->machine, sizeof u->machine, "aarch64");
    snprintf(u->domainname, sizeof u->domainname, "(none)");
    return 0;
}

// ---- プロセス（2026-11-20、vim）----
// Monocs にはプロセスがない（同時に動くアプリは 1 つ。別のプログラムは system()・popen で、アプリの中で入れ子に動く）。
// fork・exec・wait は、Linux のプログラムがつながるように同じ名前で置き、いつも失敗する（ENOSYS）。pipe は
// 同じプログラムの中のもの（os/libc/pipe.c）。dup・dup2 は os/fs/vfs.c（2026-12-11）。
// picolibc をプロセスのない機械で使うときの代わりの関数と同じ考え
pid_t fork(void) { errno = ENOSYS; return -1; }

pid_t vfork(void) { errno = ENOSYS; return -1; }

int execv(const char *path, char *const argv[]) { (void)path; (void)argv; errno = ENOSYS; return -1; }

int execvp(const char *file, char *const argv[]) { (void)file; (void)argv; errno = ENOSYS; return -1; }

int execve(const char *path, char *const argv[], char *const envp[])
{
    (void)path;
    (void)argv;
    (void)envp;
    errno = ENOSYS;
    return -1;
}

int execl(const char *path, const char *arg, ...) { (void)path; (void)arg; errno = ENOSYS; return -1; }

int execlp(const char *file, const char *arg, ...) { (void)file; (void)arg; errno = ENOSYS; return -1; }

int execle(const char *path, const char *arg, ...) { (void)path; (void)arg; errno = ENOSYS; return -1; }

pid_t wait(int *status) { (void)status; errno = ECHILD; return -1; }   // 子のプロセスはない（Linux と同じ ECHILD）

pid_t waitpid(pid_t pid, int *status, int options)
{
    (void)pid;
    (void)status;
    (void)options;
    errno = ECHILD;
    return -1;
}

// umask: FAT には許可の印がないので、覚えて返すだけ（アプリごと。既定 022。Linux と同じ。posix_app_begin で 022）

mode_t umask(mode_t mask)
{
    mode_t old = app_umask;
    app_umask = mask & 0777;
    return old;
}

// プロセスの組とセッション（2027-01-01）: プロセスは 1 つなので、シェルから始めた Linux のプログラムと同じく、自分が組と
// セッションの頭。setsid は、もう頭なので EPERM（Linux と同じ。デーモンになるのは fork した子で、Monocs に fork はない）
static pid_t own_only(pid_t pid)
{
    if (pid == 0 || pid == getpid())
        return getpid();
    errno = ESRCH;
    return -1;
}

pid_t setsid(void) { errno = EPERM; return -1; }

pid_t getsid(pid_t pid) { return own_only(pid); }

pid_t getpgid(pid_t pid) { return own_only(pid); }

pid_t getpgrp(void) { return getpid(); }

int setpgid(pid_t pid, pid_t pgid)
{
    if (own_only(pid) < 0)
        return -1;
    errno = EPERM;          // セッションの頭の組は変えられない（Linux と同じ）
    return -1;
}

// ---- ユーザー ----
// ユーザーは root 1 人（番号 0、ホームは /root）。Linux で root として動かしたときと同じ答え
// setuid・setgid: root（0）にだけ変えられる（ほかのユーザーはいない。Linux の root の setuid(0) と同じく成功）
int setuid(uid_t uid) { if (uid == 0) return 0; errno = EPERM; return -1; }

int setgid(gid_t gid) { if (gid == 0) return 0; errno = EPERM; return -1; }
// initgroups: グループは root だけなので、することがない。chroot: 見えるフォルダは変えられない（できたことにはしない）
int initgroups(const char *user, gid_t gid) { (void)user; return setgid(gid); }
int chroot(const char *path) { (void)path; errno = EPERM; return -1; }

uid_t getuid(void) { return 0; }

uid_t geteuid(void) { return 0; }

gid_t getgid(void) { return 0; }

gid_t getegid(void) { return 0; }

static struct passwd root_pw;

static struct passwd *root_passwd(void)
{
    root_pw = (struct passwd){.pw_name = (char *)"root", .pw_uid = 0, .pw_gid = 0,
                              .pw_dir = (char *)"/root", .pw_shell = (char *)"/bin/sh"};
    return &root_pw;
}

struct passwd *getpwuid(uid_t uid)
{
    return uid == 0 ? root_passwd() : nullptr;
}

struct passwd *getpwnam(const char *name)
{
    return name && strcmp(name, "root") == 0 ? root_passwd() : nullptr;
}

// getpwent・setpwent・endpwent: 一覧は root だけ（2026-12-04。nano の ~ の補完）
static bool pwent_done;

struct passwd *getpwent(void)
{
    if (pwent_done)
        return nullptr;
    pwent_done = true;
    return root_passwd();
}

void setpwent(void) { pwent_done = false; }

void endpwent(void) { pwent_done = false; }

// グループも root（0）だけ
static char *root_members[] = {(char *)"root", nullptr};
static struct group root_gr;

static struct group *root_group(void)
{
    root_gr = (struct group){.gr_name = (char *)"root", .gr_gid = 0, .gr_mem = root_members};
    return &root_gr;
}

struct group *getgrgid(gid_t gid)
{
    return gid == 0 ? root_group() : nullptr;
}

struct group *getgrnam(const char *name)
{
    return name && strcmp(name, "root") == 0 ? root_group() : nullptr;
}

// ---- 時刻と待ち ----

uint64_t posix_cpu_busy_us(void)
{
    uint64_t now = timer_now_us(), busy = 0, f = cpu_counter_hz();
    for (int c = 0; c < 4; c++) {
        uint64_t idle;
        if (c == 0) {
            idle = timer_idle_us();
        } else {
            int st = smp_core_state(c);
            if (st == 0 || st == 4)
                continue;   // 起きていない・サービスのコア
            uint64_t k = smp_idle_ticks(c);
            idle = k / f * 1000000 + k % f * 1000000 / f;
        }
        busy += idle < now ? now - idle : 0;
    }
    return busy;
}

// getrusage（Linux と同じ struct rusage。os/api/include/sys/resource.h）: RUSAGE_SELF・RUSAGE_THREAD の ru_utime は、
// アプリを始めてからのアプリのコアの CPU 時間（Monocs は OS とアプリを分けないので ru_stime は 0）。ru_maxrss は
// アプリ用のヒープの大きさ（KB）。ほかは 0。RUSAGE_CHILDREN はすべて 0（system() の子もアプリの中で動き、SELF に入る）
int getrusage(int who, struct rusage *ru)
{
    if (who != RUSAGE_SELF && who != RUSAGE_CHILDREN && who != RUSAGE_THREAD) {
        errno = EINVAL;
        return -1;
    }
    memset(ru, 0, sizeof *ru);
    if (who == RUSAGE_CHILDREN)
        return 0;
    uint64_t now = posix_cpu_busy_us();
    uint64_t us = now > app_cpu_base ? now - app_cpu_base : 0;
    ru->ru_utime.tv_sec = (time_t)(us / 1000000);
    ru->ru_utime.tv_usec = (suseconds_t)(us % 1000000);
    struct mallinfo mi = mallinfo();
    ru->ru_maxrss = (long)(mi.arena / 1024);
    return 0;
}

// getrlimit・setrlimit: Monocs の決まった大きさを返す（開けるファイルは fd 0〜255（os/fs/vfs.h の VFS_MAX_FILES）、
// スタックはコアごとに 8MB（os/board/rpi3/linker.ld）。ほかは上限なし）。下げるのは受け付けるだけで、守らせはしない
static rlim_t rlimit_of(int resource)
{
    switch (resource) {
    case RLIMIT_NOFILE: return VFS_MAX_FILES;
    case RLIMIT_STACK:  return 8 * 1024 * 1024;
    case RLIMIT_CORE:   return 0;
    default:            return RLIM_INFINITY;
    }
}

int getrlimit(int resource, struct rlimit *rlim)
{
    if (resource < 0 || resource >= RLIMIT_NLIMITS) {
        errno = EINVAL;
        return -1;
    }
    rlim->rlim_cur = rlim->rlim_max = rlimit_of(resource);
    return 0;
}

int setrlimit(int resource, const struct rlimit *rlim)
{
    if (resource < 0 || resource >= RLIMIT_NLIMITS || rlim->rlim_cur > rlim->rlim_max) {
        errno = EINVAL;
        return -1;
    }
    if (rlim->rlim_max > rlimit_of(resource)) {
        errno = EPERM;
        return -1;
    }
    return 0;
}

// getpriority・setpriority（2026-12-18。zstd の --priority=rt）: スケジューラがなく、プロセスもアプリ 1 つなので、
// 優先度は覚えるだけ（スレッドの優先度と同じ扱い。os/libc/pthread.c）。who は 0（自分）だけ
static int nice_value;

int getpriority(int which, id_t who)
{
    if (which < PRIO_PROCESS || which > PRIO_USER || who != 0) {
        errno = which < PRIO_PROCESS || which > PRIO_USER ? EINVAL : ESRCH;
        return -1;
    }
    return nice_value;
}

int setpriority(int which, id_t who, int prio)
{
    if (which < PRIO_PROCESS || which > PRIO_USER || who != 0) {
        errno = which < PRIO_PROCESS || which > PRIO_USER ? EINVAL : ESRCH;
        return -1;
    }
    nice_value = prio < -20 ? -20 : prio > 19 ? 19 : prio;    // Linux と同じ範囲に丸める
    return 0;
}

// ---- 共有ライブラリ（dlfcn.h）----
// Monocs には共有ライブラリ（.so）を読み込む仕組みがない（ライブラリはソースのまま /usr/lib に置き、-l名前 で
// 一緒にコンパイルする）。Linux と同じ名前と形で用意し、dlopen はいつも失敗して理由を dlerror で返す
static const char *dl_error;

void *dlopen(const char *file, int mode)
{
    (void)file;
    (void)mode;
    dl_error = "dlopen: Monocs cannot load shared libraries (use a library from /usr/lib with -lNAME)";
    return nullptr;
}

void *dlsym(void *handle, const char *name)
{
    (void)handle;
    (void)name;
    dl_error = "dlsym: no shared library is loaded";
    return nullptr;
}

int dlclose(void *handle)
{
    (void)handle;
    dl_error = "dlclose: no shared library is loaded";
    return -1;
}

char *dlerror(void)
{
    const char *e = dl_error;
    dl_error = nullptr;     // Linux と同じく、読んだら消す
    return (char *)e;
}
