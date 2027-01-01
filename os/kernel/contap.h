// コンソールの写し（タップ）: サービス（telnet サーバーなど）がコンソールにつながる（os/kernel/contap.c）
#pragma once

#include <stddef.h>
#include <stdint.h>

// 写しを受け取り始める・やめる。open は、ほかが開いていれば -1
int contap_open(void);
void contap_close(void);
// 写し（コンソールに出した文字）を最大 n バイト読む（待たない）。読んだバイト数
int contap_read(void *buf, int n);
// シェルへの入力を差し込む（Ctrl-C も扱う）
void contap_input(const void *p, int n);
int contap_input_some(const void *p, int n);   // 入りきらない分は残す。受け取ったバイト数
unsigned contap_input_flushes(void);
// 端末の画面の大きさを知らせる（0 なら知らない）。monocs_term_size が返す
void contap_set_size(int rows, int cols);
// シェルの exit・logout から: つながっているサービス（telnet・ssh）に「接続を閉じて」と頼む。頼めたら true。
// 写しが開いていない、または最後の入力が写しからでない（シリアルのコンソールで打った）ときは false
bool contap_request_hangup(void);
// サービスから: 閉じるように頼まれていたら true（1 回だけ。monocs_console_hangup）
bool contap_hangup(void);
bool contap_active(void);      // 写しが開いているか（telnet・ssh でつないでいる）
// 開いていて、画面の大きさを知らされていれば true（os/kernel/term.c）
bool contap_size(int *rows, int *cols);
// 引き継ぎ（2026-12-14）: 新しい telnet・ssh の接続が、使われている写しを引き継ぐ。前の持ち主は、
// 世代（contap_generation）が開いたときと変わったことで気づき、写しを閉じずに接続だけを閉じる。
// 動いているアプリはそのまま続き、画面を描き直させる（SIGWINCH。ふつうに開いたときも同じ）
unsigned contap_takeover(void);         // 引き継いで開く。新しい世代
unsigned contap_generation(void);       // 開くたび・引き継ぐたびに増える（開いたときに覚えておく）
void contap_release(unsigned gen);      // 世代が今のものなら閉じる（引き継がれた後は何もしない）
int contap_idle_ms(void);               // 写しからの最後の入力（なければ開いたとき）からのミリ秒。開いていなければ -1

// ---- termtrack.c ----
// コンソールに出す文字（uart_write が送信のロックの中で呼ぶ）: アプリが端末に送ったモードを覚える（開く・引き継ぐときに送り直す）
void contap_track(const char *s, size_t n);
uint32_t contap_output_count(void);     // 端末に送った回数（出力が止まっているかを見る。term.c の term_poll）
bool contap_output_idle(void);          // エスケープの途中ではないか
size_t term_modes_replay(char *b, size_t size);     // 覚えているモードを新しい端末に送る文字列に（256 バイトあれば入る）
// 写しから届いた入力からマウスのボタンを覚える・押されたままなら「離した」をアプリに渡す
void term_mouse_track(const uint8_t *p, int n);
void term_mouse_release(void);

// アプリの終わりに端末のモード（代わりの画面・マウス・括弧付き貼り付け・キーパッド・modifyOtherKeys・カーソル）を
// 始まったときに戻す（os/slimcc/run.c。curses のアプリが endwin を呼ばずに終わった・落ちたとき）
typedef struct {
    uint8_t m[16];
    uint8_t keypad;
    int8_t mok;
} TermModes;
void term_modes_save(TermModes *t);
void term_modes_restore(const TermModes *t);
const TermModes *term_modes_base(const TermModes *base);  // いま動いているアプリの始めのモードを決める。前のもの
void term_modes_restore_base(void);   // 例外・Ctrl-\・timeout で止めるとき（表示の前に）
