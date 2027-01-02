// mdv: マークダウンを端末で読む。使い方は main.c の頭
//   main.c    引数、ファイルの読み込み、画面に出さないとき
//   render.c  マークダウン（MD4C）→ 画面の行。段落・一覧・コード・見出し
//   table.c   表
//   chart.c   Mermaid の円グラフ・棒グラフ・折れ線
//   image.c   画像を読み、縮めて 256 色にして、Sixel か色付きのブロックで出す
//   view.c    画面とキー、リンク、検索
//   copy.c    選んだ範囲の文字を、折り返す前の文に戻す
//   tty.c     端末の入出力。Windows 版は tools/mdv/win/ のもの（make mdv-pack）
#pragma once
#include <stddef.h>
#include <stdint.h>

// 1 文字。色と飾りは attr（下の 4 ビットが Color）
typedef struct { uint32_t c; uint16_t attr; int16_t link; uint8_t w; } Ch;
enum { C_TEXT, C_HEAD, C_CODE, C_BLOCK, C_DIM, C_QUOTE, C_MARK, C_SHADE, COLOR_MASK = 15 };
enum { BOLD = 0x10, ITALIC = 0x20, UNDER = 0x40, STRIKE = 0x80, REVERSE = 0x100,
       TAB = 0x200, NOCOPY = 0x400 };    // コピーするとき: タブにする、除く（飾り）

typedef struct {
    Ch *ch;
    int n, prefix;          // 文字の数と、そのうち頭の飾り（一覧の印・引用の線・余白）の数
    int image, row, at;     // 画像の行なら、その番号（なければ -1）と、画像の何行目か、何桁目に出すか
    int pos;                // ここまでに出した文字の数（幅を変えたとき、同じ場所を見つける）
    int more;               // 折り返して次の行に続く（MORE_SPACE: 折り返したところに空白があった）
} Line;

enum { MORE = 1, MORE_SPACE };

typedef struct Image Image;
typedef struct { char *name; int line; } Anchor;
typedef struct { char *title; int level, anchor; } Heading;

typedef struct {
    Line *line;
    char **link;            // リンクの行き先
    Anchor *anchor;
    Heading *heading;
    Image **image;
    int nline, nlink, nanchor, nheading, nimage;
} Doc;

// 端末の広さ。画像を使わないなら gfx が G_NONE
typedef struct {
    int cols, rows, cell_w, cell_h;
    enum { G_NONE, G_BLOCKS, G_SIXEL } gfx;
    int margin;             // 左右に空ける桁
    int bar;                // 右端のスクロールバーの桁
    int back;               // 地の明るさ（0〜255）
    int width, full;        // 文章の幅と、使える幅の全部（表と画像）
} Term;
extern Term term;

// render.c
Doc *render(const char *text, size_t len, const char *path);    // path は画像を探すため
void doc_free(Doc *d);
Ch *decode(const char *s, size_t len, uint16_t attr, int *n);   // UTF-8 → 文字の並び（制御文字は除く）
int utf8_put(char *s, uint32_t c);      // 1〜4 バイト書いて、その数を返す
int utf8_get(const char *s, size_t len, uint32_t *c);   // 読んだバイト数。正しくなければ 0
int width_of(const Ch *s, int n);
typedef void Emit(const Ch *s, int n, int more);
void wrap(const Ch *s, int n, int width, Emit *emit);
void put_line(const Ch *s, int n, int more);
void put_blank_before(void);            // 前のかたまりとの間を空ける
int room_left(int width);               // 頭の飾りを除いた幅
char *resolve(const char *base, const char *target);            // base のファイルから見た target のパス

void put_image_line(const Ch *s, int n, int at, int image, int row);    // 画像の row 行目が at 桁目にある行。s は周りの文字
int add_image(Image *im);

// chart.c
bool put_chart(char *text, int room);   // text（書き換える）が描ける図なら、描いて true

// table.c
void table_begin(int cols);
void table_cell(const Ch *s, int n, int align, bool head);
void table_end(void);

// image.c
Image *image_open(const char *path, int max_w, int max_h);     // 点での上限。読めなければ NULL
int image_rows(const Image *im);
void image_draw(Image *im, int x, int y, int row, int n);       // row 行目から n 行を、画面の (x,y) に。y が負なら \0337 の位置に
void image_free(Image *im);
Image *image_canvas(int w, int h);       // 何も描いていない（地が透ける）画像
int im_width(const Image *im);
void image_blend(Image *im, int x, int y, double gray, double cover);   // 点を gray に。cover は混ぜる割合

// copy.c
typedef struct { int y, i; } Spot;      // 行と、その中の何文字目か（-1 は行の頭より左）
typedef struct { Spot from, to; } Range;        // to の手前まで
Range range_of(Spot a, Spot b);
bool range_on(const Doc *d, Range r, int y, int *from, int *to);
char *range_text(const Doc *d, Range r, size_t *len);
bool code_range(const Doc *d, int y, Range *r);

// view.c
void view(char *path, char *text, size_t len);
bool term_init(bool screen);            // 端末の大きさと、画像を出せるかを調べる。画面でなければ false
void term_size(void);
void print_doc(Doc *d, bool color);     // 画面を使わずに、全部を続けて出す

// tty.c
enum { KEY_NONE = -1, KEY_RESIZED = -2, KEY_CLOSED = -3 };
bool tty_screen(void);                  // 標準出力は端末か
bool tty_open(void);                    // キーを読めるようにする
void tty_raw(bool on);                  // 1 文字ずつ、エコーなしで
void tty_write(const char *s, size_t n);
void tty_copy(const char *s, size_t n); // クリップボードに入れる
void tty_size(int *cols, int *rows);    // 調べられなければ、変えない
void tty_watch_size(void);              // これからは、大きさが変わったら tty_key が知らせる
int tty_key(int ms);                    // 1 バイト。KEY_RESIZED は、tty_size を呼ぶまで続く。ms が負なら、いつまでも待つ
bool tty_ready(void);                   // もう届いているか

// 出力をためて、まとめて書く
void out(const char *s, size_t n);
void outs(const char *s);
[[gnu::format(printf, 1, 2)]] void outf(const char *fmt, ...);
void out_char(uint32_t c);
void out_flush(void);
char *read_file(const char *path, size_t *len);
void *grow(void *p, int n, size_t size);    // n 個目を足せるように広げる
