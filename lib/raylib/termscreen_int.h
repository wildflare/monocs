// termscreen.c（絵を出す）と termkeys.c（キー・マウス）が分け合うもの
#ifndef TERMSCREEN_INT_H
#define TERMSCREEN_INT_H
#include "termscreen.h"

#define WAITING_MAX 3                       // 1 枚だけだと ssh の往復の間、2 枚でも Wi-Fi とブラウザの遅れが重なると、次を送れない

typedef struct {
    bool is_open, tty;
    int cols, rows, cell_w, cell_h;     // 端末の大きさ（文字）と、1 文字の大きさ（点）
    int src_w, src_h;                   // もとの絵の大きさ（src_w が 0 なら、次に出すときに置き直す）
    int pic_w, pic_h;                   // 端末に出す大きさ（Sixel は点、▀ は横が文字・縦が文字の半分）
    int pic_x, pic_y;                   // 左上のます
    int tile_w, tile_h;                 // 1 ますの大きさ（pic_w・pic_h と同じ単位）
    int waiting;                        // 送って、端末がまだ「描き終えた」と答えていない絵の数
    int64_t sent[WAITING_MAX];          // その絵を送った時刻（古い順）
    int lag;                            // 前の絵を送ってから、答えが来るまで（ミリ秒）
    int64_t asked;                      // 最後に聞いたか、答えが来た時刻
    bool pixel_mouse;                   // マウスの位置が点で届く
    bool key_up;                        // キーを放したことも届く（win32-input-mode。termkeys.c）
    bool got_da, has_sixel;             // 端末の種類の答えが来た、Sixel を出せる
} TermState;

#define term raylib_term_state          // プログラムの term という名前とぶつからないように
extern TermState term;

int64_t term_now_ms(void);
void term_put(const char *s);           // 送るものに足す
void term_send(void);                   // たまったものを送る
void term_read_size(void);
void term_on_resize(int sig);           // SIGWINCH
#endif
