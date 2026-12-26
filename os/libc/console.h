// コンソール（stdin・stdout・stderr）とリダイレクト（os/libc/console.c）
#pragma once

#include <stdbool.h>
#include <stddef.h>

// シェルのリダイレクト・パイプの間、stdout をファイルに向ける（append なら後ろに足す）。開けなければ false
bool console_redirect_out(const char *path, bool append);
// どれも /dev/null なら、書いたものを捨て、読むとすぐ終わり
// stdin をファイルから読む。開けなければ false
bool console_redirect_in(const char *path);
// 入れ子（アプリの中の system()）の前後: 今のリダイレクトを子に引き継ぐ土台にする・外側に戻す
bool console_redirect_push(void);
void console_redirect_rexec(void);     // ssh の exec の行の入出力（os/kernel/rexec.c）。この後で push して土台に
void console_redirect_pop(void);
// stdout がファイルに向いているか（ls が色を付けない、列に並べない。GNU と同じ）
bool console_out_is_file(void);
// stdin がファイルから読んでいるか（cat が Ctrl-D を終わりとみなすか）
bool console_in_is_file(void);
int console_in_ready(void);     // 標準入力が端末でないとき: 待たずに読めるか（1・0）。端末なら -1（termios.c が調べる）
// stderr がファイル・/dev/null・ssh の exec に向いているか（isatty(2)。2026-11-21 まではいつも端末と答えていた）
bool console_err_is_file(void);

// fd 0〜2 の read・write（os/fs/vfs.c。stdout・stdin の向け先に従う）
int console_write(int fd, const void *buf, size_t count);
int console_read(int fd, void *buf, size_t count);
// /dev/tty に書く: リダイレクトに関係なく画面へ（os/fs/vfs.c。2026-12-15）
int tty_write(const void *buf, size_t count);
// 0〜2 の向け先が変わる前に（dup2・close。os/fs/vfs.c）: まとめていた出力を書き出す
void console_fd_changing(int fd);
// fd に直接書く前に（os/fs/vfs.c の write）: その fd へまとめていた出力があれば先に書き出す（順が入れ替わらないように）
void console_flush_for(int fd);

// stdout に書けなかった（SD カードがいっぱいなど）印: アプリごと（os/kernel/app.c）
struct console_error { bool failed; int err; };
struct console_error console_error_begin(void);         // 今の印を控えて消す
int console_error(void);                                // 印があれば errno の値、なければ 0
void console_error_end(struct console_error outer);     // 残りを書き出して、控えた印に戻す
