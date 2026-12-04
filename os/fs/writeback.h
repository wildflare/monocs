// SD カードへの書き込みを遅らせる（ライトバック。os/fs/diskio.c）
#pragma once

#include <stdint.h>

// まだ書いていないセクタを書き出す。force でなければ、最初の書き込みから 1 秒たっているときだけ。
// VFS のロックの中で呼ぶ（ふつうは vfs_sync を使う）
bool diskio_writeback(bool force);
// まだ書いていないセクタと、読み出しのキャッシュを捨てる（SD カードを直接書き換えた後に。すぐ再起動すること）
void diskio_discard(void);
// まだ書いていないセクタの数、書き出した回数、表の中で書き直した回数、消えたクラスタの分として捨てたセクタの数
// （trimmed は nullptr でもよい）
void diskio_writeback_info(unsigned *dirty, uint64_t *flushes, uint64_t *rewrites, uint64_t *trimmed);
// 区画の配置（FatFs の FATFS）を知らせる。書き出しで、ファイルの中身 → FAT → フォルダ → FAT の残りの順を守るため
void diskio_set_volume(void *fs);
// 空いたクラスタを使い直すために、期限の前に書き出した回数
uint64_t diskio_reuse_flushes(void);
