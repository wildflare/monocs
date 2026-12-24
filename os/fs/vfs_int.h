// VFS の中だけの宣言（os/fs の vfs.c・vfs_file.c・vfs_path.c・vfs_fd.c・fcache.c。2026-12-22 に vfs.c を役割ごとに分けた）
// ほかの部分は vfs.h を読む

#pragma once

#include "ff.h"
#include "vfs.h"
#include "../libc/epoll_os.h"

#define FD_CONSOLE_COUNT    3   // stdin、stdout、stderr
#ifndef O_CLOEXEC
#define O_CLOEXEC _FNOINHERIT
#endif

#define FC_LOCK()   klock_acquire(&vfs_fc_lock)
#define FC_UNLOCK() klock_release(&vfs_fc_lock)
#define FCACHE_PATH         256
struct fcache {
    struct fcache *next, *prev; // 新しく使った順のリスト（双方向。捨てたものは外す）
    struct fcache *hnext;   // ハッシュ表の同じ枠のリスト
    uint32_t hash;
    char key[FCACHE_PATH];
    char *data;
    size_t size;
    time_t mtime;           // ファイルの日時（stat が返す）
    uint32_t stamp;         // FAT の生の日時（fdate << 16 | ftime。vfs_file_stamp）
    int refs;               // 開いている fd の数
    bool dropped;           // リストから外した（refs が 0 になったら解放する）
};

struct vfs_file {
    bool used;
    int owner;              // 開いたもの（0 = アプリ・カーネル、1〜 = サービス。os/kernel/svc.c）
    struct fcache *fc;      // キャッシュから読むとき（FIL は使わない）
    bool null;              // /dev/null（書いたものを捨て、読むとすぐ終わり。FIL は使わない）
    bool tty;               // /dev/tty（端末。標準入力・出力のリダイレクトに関係なく。2026-12-15。FIL は使わない）
    // open で読み出し専用に開いたフォルダ（Linux と同じ。2026-12-18、xz が出力の後でフォルダを開いて fsync する）。
    // key にパス（vfs_make_key の形）。read は EISDIR、fstat は stat、fsync は書き出し、fchdir・*at の土台にもなる。FIL は使わない
    bool dir;
    uint32_t pos;
    uint32_t ino;           // stat の st_ino（ino_of。開いたパスから）
    // ファイルの終わりより先への lseek（POSIX では大きさを変えない）。FatFs の f_lseek は書き込みで開いたファイルを
    // その位置まで広げ（中身は SD カードに残っていたもの）、読み出しで開いたものは終わりで止める。そこで、位置だけを
    // past_pos に覚え、次の write で 0 を書き足してから書く（read は終わり）。2026-11-20、SQLite が空のファイルの
    // 24 バイト目を読みに lseek して、ファイルが 24 バイトのごみになり「file is not a database」になった
    bool past;
    uint32_t past_pos;
    // ほかの fd で書いたものが見えるように（2026-11-20、Lua の vfs_files.lua）: 書き込みで開いた fd を閉じた・fsync・
    // ftruncate したら、同じファイルを読み出し専用で開いているほかの fd に stale を立て、その fd の次の read・lseek・
    // fstat で開き直す（位置はそのまま）。キャッシュから開いた fd は開いたときの中身を持ち、FatFs で開いた fd も
    // 開いたときの大きさを持つので、そのままでは書いたものが見えなかった（Linux は見える）
    bool stale;
    bool append;            // O_APPEND（write のたびに終わりへ。POSIX と同じ）
    char key[FCACHE_PATH];  // 開いたパス（vfs_make_key の形。長すぎたら空）
    FIL fil;
};

#define FD_MAP_CLOSED (-1)
// ---- vfs.c ----
extern struct klock vfs_lock;
void vfs_unlock(void);
extern FATFS vfs_fatfs;
extern bool vfs_mounted;
int vfs_set_errno(FRESULT r);
bool null_fd(int fd);
bool is_dev_tty(const char *path);
bool dir_fd(int fd);
void null_stat(struct stat *st);
int vfs_close_object(int fd);

// ---- vfs_file.c ----
int open_cached_locked(const char *key);
bool open_cacheable(const char *path, int flags, char *key);
int open_unlocked(const char *path, int flags);
void mark_others_stale(int fd);
bool vfs_sync_writers(const char *key);
void vfs_refresh(int fd);
bool close_cached_locked(int fd);
int close_unlocked(int fd);
struct fcache *cached_file(int fd);
ssize_t read_unlocked(int fd, void *buf, size_t count);
ssize_t write_unlocked(int fd, const void *buf, size_t count);
off_t lseek_unlocked(int fd, off_t offset, int whence);
int fsync_unlocked(int fd);

// ---- vfs_path.c ----
bool vfs_make_key(const char *path, char *key);
uint32_t ino_of(const char *key);
time_t fat_time(WORD fdate, WORD ftime);
int fstat_unlocked(int fd, struct stat *st);
void dirs_close_owner_unlocked(int owner);

// ---- vfs_fd.c ----
extern struct vfs_file vfs_files[VFS_MAX_FILES];
extern int16_t vfs_fd_map[VFS_MAX_FILES];
extern bool fd_hidden[VFS_MAX_FILES];
extern bool fd_cloexec[VFS_MAX_FILES];
extern int fd_owner[VFS_MAX_FILES];
struct vfs_file *vfs_get_file(int fd);
extern _Thread_local bool vfs_alloc_high;
int slot_alloc_locked(void);
void slot_gone_locked(int t);
void slot_free(int fd);
bool console_number(int n);
bool slot_live_locked(int t);
int unref_locked(int t);
void point_locked(int n, int t, bool cloexec);
int unbind_locked(int n, int *obj, int *forget);
void held_release_owner(int owner);

// ---- fcache.c ----
extern struct klock vfs_fc_lock;
extern uint64_t fc_hits, fc_misses;
uint32_t fc_hash(const char *key);
void fc_release(struct fcache *c);
struct fcache *fc_find(const char *key);
void fc_invalidate(const char *path);
struct fcache *fc_load(const char *key, FIL *fil);
bool neg_has(const char *key);
void neg_add(const char *key);
void neg_forget(const char *path);
