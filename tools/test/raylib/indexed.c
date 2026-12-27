// term_show_indexed の試験: 出した Sixel を絵に戻し、もとの絵を広げたものと 1 点ずつ比べる（termscreen.c を取り込む）
#include "termscreen.c"
#include "termsixel.c"
#include <assert.h>
void term_read_size(void) {}
void term_on_resize(int s) { (void)s; }
void term_wait(int ms) { (void)ms; }

enum { W = 1300, H = 1000 };
static uint32_t canvas[H][W];
static uint32_t seed = 1;
static uint32_t rnd(uint32_t n) { seed = seed * 1103515245u + 12345u; return (seed >> 8) % n; }

static int talls;
static int num(const char **p) { int n = 0; while (**p >= '0' && **p <= '9') n = n * 10 + *(*p)++ - '0'; return n; }

static void paint(const char *p, const char *end)       // 位置決め・Sixel・ほかの並びだけの、小さな端末
{
    int cx = 0, cy = 0;
    while (p < end) {
        assert(*p == '\033');
        p++;
        if (*p == '[') {
            p++;
            if (*p == '?') p++;
            int a = num(&p), b = 0;
            if (*p == ';') p++, b = num(&p);
            if (*p == 'H') cy = (a - 1) * term.cell_h, cx = (b - 1) * term.cell_w;
            else if (*p == 'J') memset(canvas, 0, sizeof canvas);
            p++;
            continue;
        }
        assert(*p == 'P');
        while (*p != 'q') p++;
        p++;
        uint32_t pal[256] = {0}, c = 0;
        int x = cx, y = cy, w = 0, h = 0, tall = 1;
        while (*p != '\033') {
            if (*p == '"') { p++; tall = num(&p); p++; num(&p); p++; w = num(&p); p++; h = num(&p); }
            else if (*p == '#') {
                p++;
                int n = num(&p);
                assert(n < 256);
                if (*p == ';') { p++; num(&p); p++; int r = num(&p); p++; int g = num(&p); p++; int b = num(&p); pal[n] = 0x1000000 | r | g << 8 | b << 16; }
                else c = pal[n], assert(c);
            } else if (*p == '$') x = cx, p++;
            else if (*p == '-') x = cx, y += 6 * tall, p++;
            else {
                int n = 1;
                if (*p == '!') p++, n = num(&p);
                int bits = *p++ - '?';
                assert(bits >= 0 && bits < 64 && x + n <= cx + w);
                assert(y + 6 * tall <= term.rows * term.cell_h);       // はみ出すと画面が送られる
                for (; n > 0; n--, x++)
                    for (int i = 0; i < 6 * tall; i++)
                        if (bits >> i / tall & 1) { assert(y + i < cy + h && y + i < H && x < W); canvas[y + i][x] = c; }
            }
        }
        talls += tall > 1;
        p += 2;
    }
}

int main(void)
{
    static uint8_t pix[400 * 300];
    static uint32_t pal[256];
    long points = 0;
    term.is_open = true, term.tty = false, mode = SIXEL;
    for (int it = 0; it < 150; it++) {
        seed = it * 77 + 5;
        int w = 1 + rnd(it % 3 ? 320 : 40), h = 1 + rnd(it % 3 ? 200 : 30);
        int ow = w + (it % 5 ? (int)rnd(w * 3 + 1) : 0), oh = h + (it % 7 ? (int)rnd(h * 3 + 1) : 0);
        term.tall = it & 1;
        if (it % 4 == 1) oh = h * (1 + rnd(4));          // ちょうど何倍か: 縦は端末に引き伸ばさせる
        ow = ow > 1200 ? 1200 : ow, oh = oh > 900 ? 900 : oh;
        term.cell_w = 3 + rnd(15), term.cell_h = 5 + rnd(25);
        term.cols = ow / term.cell_w + 1 + rnd(4), term.rows = (oh + 6) / term.cell_h + 1 + rnd(4);
        bool small = it % 11 == 10;                     // 端末に入らない → 縮める道（中身は比べない）
        if (small) term.cols = term.cols / 2 + 1;
        int nc = 1 + rnd(it & 1 ? 256 : 9);
        for (int i = 0; i < 256; i++) pal[i] = rnd(1 << 24);
        for (int i = 0; i < w * h; i++) pix[i] = i && rnd(4) ? pix[i - 1] : rnd(nc);
        term.src_w = 0;
        for (int f = 0; f < 5; f++) {
            if (f == 3) pal[rnd(nc)] = rnd(1 << 24);
            for (int k = f ? rnd(6) : 0; k > 0; k--) {
                int a = rnd(w), b = rnd(h), x1 = a + rnd(w - a), y1 = b + rnd(h - b), c = rnd(nc);
                for (int y = b; y <= y1; y++) for (int x = a; x <= x1; x++) pix[y * w + x] = f & 1 ? c : (int)rnd(nc);
            }
            // term_send は標準出力へ書くので、その前に取る
            extern char sent_text[]; extern int sent_len;
            sent_len = 0;
            term_show_indexed(pix, w, h, pal, ow, oh);
            if (it & 2) { uint8_t keep[sizeof pix]; memcpy(keep, pix, sizeof pix); memset(pix, 1, sizeof pix); term_flush(); memcpy(pix, keep, sizeof pix); }    // 戻った後は、もとの絵を書き換えてよい
            term_flush();
            paint(sent_text, sent_text + sent_len);
            for (int y = 0; y < oh && !small; y++)
                for (int x = 0; x < ow; x++, points++) {
                    uint32_t p = pal[pix[y * h / oh * w + x * w / ow]], e = 0x1000000;
                    for (int s = 0; s < 24; s += 8) e |= ((p >> s & 255) * 100 + 127) / 255 << s;
                    uint32_t g = canvas[term.pic_y * term.cell_h + y][term.pic_x * term.cell_w + x];
                    if (g != e) { fprintf(stderr, "it %d frame %d (%d,%d): %x, want %x\n", it, f, x, y, g, e); return 1; }
                }
        }
    }
    fprintf(stderr, "indexed: %ld points ok, %d pictures stretched by the terminal\n", points, talls);
    return 0;
}

char sent_text[1 << 24];
int sent_len;
ssize_t __wrap_write(int fd, const void *p, size_t n) { (void)fd; memcpy(sent_text + sent_len, p, n); sent_len += n; return n; }
