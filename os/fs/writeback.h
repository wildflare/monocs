// SD カードへの書き込みを遅らせる（ライトバック。os/fs/writeback.c・diskio.c）
#pragma once

#include <stddef.h>
#include <stdatomic.h>
#include <stdint.h>
#include "ff.h"

// force なら、まだ書いていないセクタをすべて書き出して待つ（書けなかったものがあれば false）。でなければ、最初の
// 書き込みから 1 秒たっているときだけ書き出しに回す。書くのはサービスのコア（いなければここで書く）。
// VFS のロックの中で呼ぶ（ふつうは vfs_sync を使う）
bool diskio_writeback(bool force);
// サービスのコアから（vfs_writeback_poll）: 書き出しに回したものがあるか、少し進める（カードを待たない。VFS のロックは
// 要らない）、期限が来たか。diskio_worker は、進めるコアがいる印
extern atomic_bool diskio_worker;
bool diskio_pending(void);
void diskio_step(void);
bool diskio_due(void);
// まだ書いていないセクタと、読み出しのキャッシュを捨てる（SD カードを直接書き換えた後に。すぐ再起動すること）
void diskio_discard(void);
// on の間に読むものは、大きなファイルのキャッシュ（blockcache.c）に入れない（fcache.c が全体を覚えるとき）
void diskio_no_cache(bool on);
// 大きなファイルのキャッシュを捨てる・今の大きさ（バイト。hit_sectors は使えたセクタの数）
void diskio_cache_drop(void);
size_t diskio_cache_size(uint64_t *hit_sectors);
// まだ書いていないセクタの数、書き出した回数、表の中で書き直した回数、消えたクラスタの分として捨てたセクタの数
// （trimmed は nullptr でもよい）
void diskio_writeback_info(unsigned *dirty, uint64_t *flushes, uint64_t *rewrites, uint64_t *trimmed);
// SD カードに書く前と後に fn を呼ぶ（wbtrace コマンド。os/net/wbtrace.c）。NULL でやめる
void diskio_set_trace(void (*fn)(bool after, uint32_t start, uint32_t count, const uint8_t *buf, bool ok));
// 区画の配置（FatFs の FATFS）を知らせる。書き出しで、ファイルの中身 → FAT → フォルダ → FAT の残りの順を守るため
void diskio_set_volume(void *fs);
// f_open と同じ。上書き（FA_CREATE_ALWAYS）で空いた場所を、すぐには使い直さない
FRESULT diskio_open_file(FIL *fil, const TCHAR *path, BYTE mode);
