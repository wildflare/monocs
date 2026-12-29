// VFS（ファイルディスクリプタの表）
// fd 0〜2 はコンソール（UART）、3 以降は FatFs のファイル。
// POSIX の open/read/write などは vfs.c で定義し、picolibc の stdio から使われる。
#pragma once

#include <stddef.h>
#include <stdint.h>

// fd の数（0〜2 はコンソール）。ファイル・ソケット・pipe で番号を分け合い、POSIX と同じく空いているいちばん小さい
// 番号を使う。256 は picolibc の FD_SETSIZE と同じ（それより大きい番号は select で扱えない）。2026-11-20 は 64
// （QuickJS の test_rw_handler が pipe を 100 個作るので 2026-11-21 に 256 に）。その前はファイルが 3〜15 だった
#define VFS_MAX_FILES   256
#define VFS_MAX_DIRS    32      // 同時に開いておけるフォルダ（4 では、sshfs の上の find（bfs）が 5 つ目から EPERM になった。2026-11-20）

// ソケットの fd を取る・返す（os/libc/socket.c。ファイルと同じ番号の並びから）。取れなければ -1
int vfs_fd_take_socket(void);
void vfs_fd_put_socket(int fd);
bool vfs_fd_open(int fd);   // 開いているファイルの fd か（select・poll）
bool vfs_fd_is_tty(int fd); // /dev/tty を開いた fd か
const char *vfs_fd_dir_path(int fd); // open で開いたフォルダの fd ならそのパス（2026-12-18）

// dup・dup2（2026-12-11）: fd の番号と中身（開いたファイルの記述。Linux の open file description）を分ける。
// 中身はそれを作った番号の枠（files[]・socket・pipe・epoll の表の番号）に置いたままにし、dup した番号は
// vfs_fd_map でその枠を指す。番号 n の値: 0 = 自分の枠（n）、-1 = 閉じた（0〜2 だけ）、t + 1 = 中身 t
// （0〜2 はコンソールの既定の向け先、3〜 はほかの番号の枠）。枠に中身がある番号は vfs_fd_map が 0 なので、
// 中身の枠の番号を引き直しても同じ枠になる（各モジュールの「fd から中身を引く関数」が vfs_fd_slot で引く）。
// 0〜2 の dup2 は、アプリの間だけ（終わったら戻す）。サービス（コア 3）の 0〜2 はいつもコンソール
extern int16_t vfs_fd_map[VFS_MAX_FILES];
int vfs_fd_slot_slow(int fd);
// 番号 fd の中身の枠（0〜2 はコンソールの既定の向け先）。閉じた番号は -1。範囲の外はそのまま
static inline int vfs_fd_slot(int fd)
{
    if ((unsigned)fd >= VFS_MAX_FILES || !vfs_fd_map[fd])
        return fd;
    return vfs_fd_slot_slow(fd);
}
// アプリの始め・終わり、シェルのリダイレクトの入れ子（os/slimcc/run.c、os/libc/console.c）: 0〜2 の向け先を
// 覚える・戻す。clear はシェルのリダイレクトが 0〜2 の dup2 より勝つとき（覚えたほうが中身を持つので、数を減らさない）
void vfs_fd_console_save(int16_t saved[3]);
void vfs_fd_console_restore(const int16_t saved[3]);
void vfs_fd_console_hold(int16_t saved[3]);
int vfs_open_console(int target, const char *path, int flags);
void vfs_fd_console_put(const int16_t saved[3]);
void vfs_fd_console_clear(int fd);

// SD カードの FAT ボリュームをマウントする。成功すると true
bool vfs_init(void);

// owner が開いた fd 3 以降のファイルとディレクトリを閉じる（0 = アプリ。アプリの終了後に。
// 1〜 = サービス。サービスを止めたとき。os/kernel/svc.c）
void vfs_close_owner(int owner);
// fd を、アプリ・サービスの終わりに閉じないものにする（持ち主 VFS_OWNER_KERNEL。シェルのリダイレクト）
#define VFS_OWNER_KERNEL (-1000)     // アプリの持ち主（0、入れ子は -1、-2…）・サービス（1〜）と重ならない値
void vfs_keep_open(int fd);

// SD カードを直接読み書きする（FatFs と同じロックの中で）。成功なら 0
int vfs_raw_read(uint32_t sector, uint32_t count, void *buf);
int vfs_raw_write(uint32_t sector, uint32_t count, const void *buf);
// 遅らせている書き込みと読み出しのキャッシュを捨てる（SD カードを直接書き換えた後に。すぐ再起動すること）
void vfs_discard(void);
// fsck.fat -a が FAT を直す間、ファイルシステムを独り占めする（monocs_fs_repair_begin・end）
void vfs_repair_begin(void);
void vfs_repair_end(void);
// ファイルの大きさと FAT の生の日時（fdate << 16 | ftime）。ふつうのファイルでなければ false。vfs_now_stamp は今の
// 日時を同じ形で（FatFs が書くときと同じ。時計が合う前は決まった値）
bool vfs_file_stamp(const char *path, uint64_t *size, uint32_t *stamp);
uint32_t vfs_now_stamp(void);
int vfs_exclusive(int (*fn)(void *), void *arg);   // SD カードを独り占めして fn を呼ぶ（書き出してから）

// ディレクトリの読み出し（dirent.c の opendir/readdir から使う）。
// FatFs と picolibc の DIR 型がぶつかるので、番号で受け渡す。
int vfs_dir_open(const char *path);
// 次の項目の名前を name に入れる。終わりなら 0、エラーなら -1、それ以外は 1
int vfs_dir_read(int handle, char *name, size_t size, bool *is_dir, bool *hidden);  // hidden: FAT の隠し属性
// readdir が最後に返したものが FAT の隠しファイルか（os/libc/dirent.c。アプリには monocs.h。引数は DIR *）
bool monocs_dirent_hidden(void *dir);
int monocs_fat_attr(const char *path, int set, int clear);  // FAT の属性を変える・読む（monocs.h）
int vfs_dir_close(int handle);

// 遅らせている SD カードへの書き込みを書き出す（os/fs/diskio.c のライトバック）。
// force でなければ、最初の書き込みから 1 秒たっているときだけ（シェルが入力を待つ間に繰り返し呼ぶ）
void vfs_sync(bool force);
bool vfs_writeback_poll(void);

// ファイルのキャッシュ（読み出し専用で開いたファイルをメモリに置く。vfs.c）の様子
struct vfs_cache_info {
    size_t bytes;       // 置いている量
    unsigned files;     // 置いているファイルの数
    uint64_t hits;      // キャッシュから開いた回数
    uint64_t misses;    // SD カードから読んだ回数
    unsigned missing;   // ないとわかっているパスの数（負のキャッシュ）
    uint64_t missing_hits; // 負のキャッシュで答えた回数
    size_t blocks;      // 大きなファイルの、読んだ所のキャッシュの量（blockcache.c）
    uint64_t block_hits; // そこから返したセクタの数
};
void vfs_cache_info(struct vfs_cache_info *info);
void vfs_cache_drop(void);      // 開いていないファイルのキャッシュを全部捨てる（メモリが足りないとき。os/kernel/reclaim.c）

// ファイルの日時を変える（POSIX の utime。picolibc の utime.h は宣言しないので、ここに書く。times が NULL なら今）
struct utimbuf;
int utime(const char *path, const struct utimbuf *times);
// futimens のため（os/libc/posix.c）: fd のパスを out に写す。書き込みで開いていれば先に書き出す（f_sync。閉じるときに
// 書き換えた日時を今に戻さないように）。0 は成功、1 は日時を持たないもの（コンソール・/dev/null）、-1 はだめ（errno）
int vfs_fd_path_for_utime(int fd, char *out, size_t size);
bool vfs_is_dev_null(const char *path);  // "/dev/null" か（シェルのリダイレクトは os/libc/console.c が自分で捨てる）
