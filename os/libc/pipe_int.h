// pipe と AF_UNIX の口の中だけの宣言: pipe.c・pipesock.c・unixsock.c
// ほかの部分は pipe_os.h を読む

#pragma once

#include "../fs/vfs.h"
#include <unistd.h>

#define PIPE_SIZE   65536       // Linux の既定と同じ
#define PIPE_MAX    128         // 同時に開ける pipe（QuickJS の test_rw_handler は 100 個）
#define FDPASS_MAX    16          // 1 つの向きで渡している途中の fd（SCM_RIGHTS）
#define BACKLOG_MAX 128         // 名前を付けた AF_UNIX の待ち受けにたまる接続
typedef struct {
    bool used;
    int owner;
    unsigned char *buf;         // PIPE_SIZE（カーネル用のヒープ）
    size_t head, len;           // 読む位置、たまっている量
    int readers, writers;       // 開いている口の数
    uint32_t events;            // 書いた・閉じた回数（epoll の EPOLLET）
    uint64_t wtotal, rtotal;    // 書いた・読んだバイトの通し番号（SCM_RIGHTS の位置）
    struct { uint64_t pos, end; int fd; } pass[FDPASS_MAX];   // pos〜end のバイトと一緒に届く fd（送る側で dup したもの）
    int npass;
} Pipe;

// fd 1 つ: pipe の読む口（rp）か書く口（wp）、socketpair の口は両方（rp で読み、相手の rp を wp で書く）
typedef struct {
    bool used;
    int owner;                  // svc_owner（pipe_close_owner）
    int rp, wp;                 // pipes の番号 + 1（0 = なし。socketpair の口は shutdown で 0 になる）
    bool nonblock;
    bool sock;                  // AF_UNIX の SOCK_STREAM（socketpair・socket）の口
    uint8_t ustate;             // U_PAIR（つながっている）・U_NEW（socket の後）・U_LISTEN（sock のとき）
    struct Listener *ls;        // U_LISTEN の待ち受け
    char *lname, *pname;        // 自分・相手の名前（sun_path の中身。カーネル用のヒープ。なければ NULL）
    uint8_t llen, plen;
    char *key;                  // bind した名前の比べる形（パスなら realpath、抽象の名前はそのまま）
    uint8_t klen;
} PipeFd;

enum { U_PAIR, U_NEW, U_LISTEN };

// つながって accept を待つ接続: サーバーの口は p[1] を読み p[0] に書く
typedef struct {
    int p[2];
    char *name;                 // つないだ側の名前（bind していれば）
    uint8_t len;
} Pending;

typedef struct Listener {
    int limit, n;               // たまってよい数（backlog + 1。Linux と同じ）・たまっている数
    uint32_t events;            // 接続が来た回数（epoll の EPOLLET）
    Pending q[BACKLOG_MAX];
} Listener;

// ---- pipe.c ----
extern Pipe pipes[PIPE_MAX];
void pipe_wake(void);
extern PipeFd pipe_fds[VFS_MAX_FILES];
extern struct klock pipe_lock;
PipeFd *pipe_get(int fd);
int pipe_alloc_locked(unsigned char *buf);
int pipe_make_pair(int n, int out[2], void (*mk)(int p[2], int fd[2], bool nb), bool nb);
void pipe_drop_locked(int pi, bool write_end, unsigned char **buf, int *lost, int *nlost);
int pipe_wait_more(uint32_t sigs);
ssize_t pipe_read_common(int fd, void *buf, size_t len, bool dontwait, int *got, int *ngot);
ssize_t pipe_write_common(int fd, const void *buf, size_t len, bool dontwait, bool nosig, const int *pass, int npass, bool *passed);
