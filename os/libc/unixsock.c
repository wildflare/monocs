// 名前を付ける AF_UNIX の SOCK_STREAM（bind・listen・connect・accept。os/libc/socket.c から）

#define _DEFAULT_SOURCE 1
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pipe_os.h"
#include "epoll_os.h"
#include "signal_os.h"
#include "../kernel/svc.h"
#include "../kernel/lock.h"
#include "heap.h"
#include "../api/include/sys/socket.h"
#include "pipe_int.h"

// sockaddr_un（os/api/include/sys/un.h と同じ形。カーネルは <sys/socket.h> を読まない）
struct sockaddr_un {
    sa_family_t sun_family;
    char sun_path[108];
};

// ---- 名前を付ける AF_UNIX の SOCK_STREAM（2026-12-18。os/libc/socket.c から）----

static char *kdup(const void *s, size_t n)
{
    malloc_kernel_begin();      // 閉じるまで持つ（アプリの終わりの pipe_close_owner が閉じる）
    char *p = malloc(n ? n : 1);
    malloc_kernel_end();
    if (p && n)
        memcpy(p, s, n);
    return p;
}

int pipe_unix_socket(bool nonblock)
{
    int fd = vfs_fd_take_socket();
    if (fd < 0) {
        errno = EMFILE;
        return -1;
    }
    klock_acquire(&pipe_lock);
    pipe_fds[fd] = (PipeFd){.used = true, .owner = svc_owner(), .nonblock = nonblock, .sock = true, .ustate = U_NEW};
    klock_release(&pipe_lock);
    return fd;
}

// sockaddr_un から名前（sun_path の中身。抽象の名前は頭が \0）。*len が 0 なら名前なし（sun_family だけ）
static int un_parse(const struct sockaddr *a, socklen_t alen, const char **name, size_t *len)
{
    if (!a)
        return EFAULT;
    if (alen < sizeof(sa_family_t) || alen > sizeof(struct sockaddr_un) || a->sa_family != AF_UNIX)
        return EINVAL;
    const struct sockaddr_un *u = (const struct sockaddr_un *)a;
    size_t max = alen - offsetof(struct sockaddr_un, sun_path);
    *name = u->sun_path;
    *len = max == 0 ? 0 : u->sun_path[0] ? strnlen(u->sun_path, max) : max;
    return 0;
}

// パスの名前の比べる形（realpath。なければ NULL で errno）
static char *un_key(const char *name, size_t len, size_t *klen)
{
    char path[sizeof((struct sockaddr_un *)0)->sun_path + 1], full[PATH_MAX];
    memcpy(path, name, len);
    path[len] = '\0';
    if (!realpath(path, full))
        return nullptr;
    *klen = strlen(full);
    if (*klen > 255) {
        errno = ENAMETOOLONG;
        return nullptr;
    }
    return kdup(full, *klen);
}

// pipe_lock の中で: 抽象の名前を使っているソケットがあるか
static bool abstract_used_locked(const char *name, size_t len)
{
    for (int i = 0; i < VFS_MAX_FILES; i++)
        if (pipe_fds[i].used && pipe_fds[i].sock && pipe_fds[i].key && pipe_fds[i].key[0] == '\0' && pipe_fds[i].klen == len &&
            !memcmp(pipe_fds[i].key, name, len))
            return true;
    return false;
}

int pipe_unix_bind(int fd, const struct sockaddr *addr, socklen_t alen)
{
    const char *name;
    size_t len;
    int e = un_parse(addr, alen, &name, &len);
    if (e) {
        errno = e;
        return -1;
    }
    PipeFd *f = pipe_get(fd);
    if (!f || f->ustate != U_NEW || f->lname) {    // つないだ・もう名前がある
        errno = EINVAL;
        return -1;
    }
    char autoname[6];
    char *key = nullptr;
    size_t klen = 0;
    if (len == 0) {     // 名前なしの bind: 抽象の名前を選ぶ（Linux の autobind と同じく \0 と 16 進の 5 文字）
        static unsigned next;
        klock_acquire(&pipe_lock);
        for (int tries = 0; tries < 0x100000; tries++) {
            autoname[0] = '\0';
            snprintf(autoname + 1, sizeof autoname, "%05x", next++ & 0xFFFFF);
            if (!abstract_used_locked(autoname, 6))
                break;
        }
        klock_release(&pipe_lock);
        name = autoname;
        len = 6;
    }
    if (name[0] == '\0') {
        key = kdup(name, len);
        klen = len;
    } else {
        char path[sizeof((struct sockaddr_un *)0)->sun_path + 1];
        memcpy(path, name, len);
        path[len] = '\0';
        int nf = open(path, O_WRONLY | O_CREAT | O_EXCL, 0777);    // ソケットの名前のファイル（Linux と同じく残る）
        if (nf < 0) {
            if (errno == EEXIST)
                errno = EADDRINUSE;
            return -1;
        }
        close(nf);
        key = un_key(name, len, &klen);
        if (!key) {
            e = errno;
            unlink(path);
            errno = e;
            return -1;
        }
    }
    char *lname = kdup(name, len);
    if (!key || !lname) {
        free(key);
        free(lname);
        errno = ENOBUFS;
        return -1;
    }
    klock_acquire(&pipe_lock);
    f = pipe_get(fd);
    if (name[0] == '\0' && abstract_used_locked(key, klen)) {
        klock_release(&pipe_lock);
        free(key);
        free(lname);
        errno = EADDRINUSE;
        return -1;
    }
    f->lname = lname;
    f->llen = (uint8_t)len;
    f->key = key;
    f->klen = (uint8_t)klen;
    klock_release(&pipe_lock);
    return 0;
}

int pipe_unix_listen(int fd, int backlog)
{
    PipeFd *f = pipe_get(fd);
    if (!f || (f->ustate != U_NEW && f->ustate != U_LISTEN) || !f->key) {   // つないだ・名前がない（Linux も EINVAL）
        errno = EINVAL;
        return -1;
    }
    Listener *ls = nullptr;
    if (!f->ls) {
        malloc_kernel_begin();
        ls = calloc(1, sizeof *ls);
        malloc_kernel_end();
        if (!ls) {
            errno = ENOBUFS;
            return -1;
        }
    }
    int limit = backlog < 0 ? 1 : backlog >= BACKLOG_MAX ? BACKLOG_MAX : backlog + 1;
    klock_acquire(&pipe_lock);
    f = pipe_get(fd);
    if (!f->ls)
        f->ls = ls;
    else
        free(ls);
    f->ls->limit = limit;
    f->ustate = U_LISTEN;
    klock_release(&pipe_lock);
    pipe_wake();
    return 0;
}

int pipe_unix_connect(int fd, const struct sockaddr *addr, socklen_t alen)
{
    const char *name;
    size_t len;
    int e = un_parse(addr, alen, &name, &len);
    if (!e && len == 0)
        e = EINVAL;
    PipeFd *f = pipe_get(fd);
    if (!e && f && f->ustate != U_NEW)
        e = f->ustate == U_PAIR ? EISCONN : EINVAL;
    if (e) {
        errno = e;
        return -1;
    }
    size_t klen = len;
    char *key = name[0] ? un_key(name, len, &klen) : kdup(name, len);   // パスがなければ ENOENT（Linux と同じ）
    if (!key)
        return -1;
    unsigned char *buf[2];
    malloc_kernel_begin();
    buf[0] = malloc(PIPE_SIZE);
    buf[1] = malloc(PIPE_SIZE);
    malloc_kernel_end();
    char *cname = f->lname ? kdup(f->lname, f->llen) : nullptr;
    epoll_note_io(fd);
    uint32_t sigs = signal_delivered_norestart();
    e = !buf[0] || !buf[1] || (f->lname && !cname) ? ENOBUFS : 0;
    while (!e) {
        klock_acquire(&pipe_lock);
        f = pipe_get(fd);
        Listener *ls = nullptr;
        PipeFd *srv = nullptr;
        for (int i = 0; i < VFS_MAX_FILES && !ls; i++)
            if (pipe_fds[i].used && pipe_fds[i].ustate == U_LISTEN && pipe_fds[i].klen == klen && !memcmp(pipe_fds[i].key, key, klen)) {
                srv = &pipe_fds[i];
                ls = srv->ls;
            }
        if (!f || f->ustate != U_NEW) {
            e = f ? EISCONN : EBADF;
        } else if (!ls) {
            e = ECONNREFUSED;   // 名前はあるが待ち受けていない
        } else if (ls->n < ls->limit) {
            int p[2] = {pipe_alloc_locked(buf[0]), -1};
            p[1] = p[0] >= 0 ? pipe_alloc_locked(buf[1]) : -1;
            char *pname = kdup(srv->lname, srv->llen);
            if (p[1] < 0 || !pname) {
                if (p[0] >= 0)
                    pipes[p[0]] = (Pipe){0};
                if (p[1] >= 0)
                    pipes[p[1]] = (Pipe){0};
                klock_release(&pipe_lock);
                free(pname);
                e = ENFILE;
                break;
            }
            // つないだ側は p[0] を読み p[1] に書く。サーバーの口は accept で作る
            f->rp = p[0] + 1;
            f->wp = p[1] + 1;
            f->ustate = U_PAIR;
            f->pname = pname;
            f->plen = srv->llen;
            ls->q[ls->n++] = (Pending){.p = {p[0], p[1]}, .name = cname, .len = f->llen};
            ls->events++;
            klock_release(&pipe_lock);
            free(key);
            pipe_wake();
            return 0;
        } else if (f->nonblock) {
            e = EAGAIN;     // たまりがいっぱい（Linux と同じ）
        }
        klock_release(&pipe_lock);
        if (!e)
            e = pipe_wait_more(sigs);
    }
    free(buf[0]);
    free(buf[1]);
    free(cname);
    free(key);
    errno = e;
    return -1;
}

// 名前を sockaddr_un に（len は入れ物の大きさ → 名前の長さ。パスの名前は終わりの \0 も数える: Linux と同じ）
static void un_put(struct sockaddr *restrict addr, socklen_t *restrict alen, const char *name, size_t len)
{
    if (!addr || !alen)
        return;
    struct sockaddr_un u = {.sun_family = AF_UNIX};
    if (len)
        memcpy(u.sun_path, name, len);
    size_t n = offsetof(struct sockaddr_un, sun_path) + len + (len && name[0] ? 1 : 0);
    if (n > sizeof u)
        n = sizeof u;
    memcpy(addr, &u, *alen < n ? *alen : n);
    *alen = (socklen_t)n;
}

int pipe_unix_accept(int fd, struct sockaddr *restrict addr, socklen_t *restrict alen, int flags)
{
    PipeFd *f = pipe_get(fd);
    if (!f || f->ustate != U_LISTEN) {
        errno = EINVAL;
        return -1;
    }
    int nfd = vfs_fd_take_socket();
    if (nfd < 0) {
        errno = EMFILE;
        return -1;
    }
    char *lname = kdup(f->lname, f->llen);
    epoll_note_io(fd);
    uint32_t sigs = signal_delivered_norestart();
    for (;;) {
        klock_acquire(&pipe_lock);
        f = pipe_get(fd);
        int e = 0;
        if (!f || f->ustate != U_LISTEN) {
            e = EBADF;
        } else if (!lname) {
            e = ENOBUFS;
        } else if (f->ls->n > 0) {
            Pending c = f->ls->q[0];
            memmove(f->ls->q, f->ls->q + 1, (size_t)--f->ls->n * sizeof c);
            uint8_t llen = f->llen;
            pipe_fds[nfd] = (PipeFd){.used = true, .owner = svc_owner(), .rp = c.p[1] + 1, .wp = c.p[0] + 1,
                                .nonblock = (flags & SOCK_NONBLOCK) != 0, .sock = true, .ustate = U_PAIR,
                                .lname = lname, .llen = llen, .pname = c.name, .plen = c.len};
            klock_release(&pipe_lock);
            pipe_wake();
            un_put(addr, alen, c.name, c.name ? c.len : 0);
            return nfd;
        } else if (f->nonblock) {
            e = EAGAIN;
        }
        klock_release(&pipe_lock);
        if (!e)
            e = pipe_wait_more(sigs);
        if (e) {
            free(lname);
            vfs_fd_put_socket(nfd);
            errno = e;
            return -1;
        }
    }
}

int pipe_unix_name(int fd, struct sockaddr *restrict addr, socklen_t *restrict alen, bool peer)
{
    if (!addr || !alen) {
        errno = EFAULT;
        return -1;
    }
    klock_acquire(&pipe_lock);
    PipeFd *f = pipe_get(fd);
    if (peer && f && f->ustate != U_PAIR) {
        klock_release(&pipe_lock);
        errno = ENOTCONN;
        return -1;
    }
    char name[sizeof((struct sockaddr_un *)0)->sun_path];
    size_t len = 0;
    const char *s = f ? (peer ? f->pname : f->lname) : nullptr;
    if (s) {
        len = peer ? f->plen : f->llen;
        memcpy(name, s, len);
    }
    klock_release(&pipe_lock);
    un_put(addr, alen, name, len);
    return 0;
}

bool pipe_unix_listening(int fd)
{
    PipeFd *f = pipe_get(fd);
    return f && f->ustate == U_LISTEN;
}
