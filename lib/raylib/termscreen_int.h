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
    double each;                        // 1 枚を送って描くのにかかる時間（ミリ秒。均したもの）
    double least, queued;               // 答えまでの、たまっていないときの長さ（少しずつ忘れる）と、それより延びている分（均したもの）
    int64_t answered;                   // 最後に答えが来た時刻
    int64_t asked;                      // 最後に聞いたか、答えが来た時刻
    bool pixel_mouse;                   // マウスの位置が点で届く
    bool key_up;                        // キーを放したことも届く（win32-input-mode。termkeys.c）
    bool got_da, has_sixel;             // 端末の種類の答えが来た、Sixel を出せる
    bool tall;                          // Sixel の 1 点を、縦に何倍かに引き伸ばせる
    int row_is;                         // カーソルのある行の答え（1 から。答えを待つ間は負）
} TermState;

#define term raylib_term_state          // プログラムの term という名前とぶつからないように
extern TermState term;

typedef struct { char *p; int len, cap; } Text;
typedef struct __attribute__((packed, may_alias)) { uint64_t v; } Eight;
#define load8(p) (((const Eight *)(p))->v)      // そろっていない番地から 8 バイト

#define PLANES(w) (256 * (((size_t)(w) + 15) & ~(size_t)7))      // encode_band の作業場所: 色ごとに、1 列 1 バイト（0 にして渡す）

typedef struct {                                            // 帯の中の違う行だけと、その行の点（同じ行が続くのは 1 つに）
    const uint8_t *row[6];
    uint8_t dots[6];
    int rows;
} Band;

#define room raylib_term_room
#define band_add raylib_term_band_add
#define encode_band raylib_term_encode_band
char *room(Text *t, int n);             // 後ろに n バイトの余りを作って、その場所
// termsixel.c
void band_add(Band *b, const uint8_t *q, int w, int y);
void encode_band(Text *t, const Band *band, int w, const uint8_t *map, uint8_t *plane, const int *pos, uint64_t used[4]);

int64_t term_now_ms(void);
void term_trace(char kind, int v);      // TERM_TRACE の記録（termscreen.c）
void term_put(const char *s);           // 送るものに足す
void term_send(void);                   // たまったものを送る
void term_read_size(void);
void term_on_resize(int sig);           // SIGWINCH
#endif
