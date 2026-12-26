// PLAY "CDEFG": 曲の文字列（MML）を 1 音ずつ、端末の鳴らす音（DECPS。ESC [ 音量 ; 長さ ; 音 , ~）に直して送る。
// 音の数は 1〜25 が C5〜C7、0 が休み、長さは 1/32 秒ごと（DEC の VT520 と Windows Terminal の adaptDispatch.cpp の
// PlaySounds。postty も同じ）。ふつうの O4・O5 が端末の 2 オクターブに入るように、1 オクターブ高く鳴らす
#include "basic.h"
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <time.h>
#include <unistd.h>

#define UNIT  32                // 長さの刻み（1 秒に）
#define AHEAD 0.2               // 音を先に送っておく秒。届くのが少し遅れても、曲が途切れないように

// 曲の状態。次の PLAY に続く（RUN で初めに戻る）
typedef struct { int octave, tempo, volume; double len; } Mml;     // len は全音符を 1 とした長さ
static const Mml MML_START = {4, 120, 8, 1.0 / 4};
static Mml mml = {4, 120, 8, 1.0 / 4}, before;             // before は、この PLAY の前の状態

// 送った分の時刻。長さを刻みに丸めても、曲の速さがずれないように、曲の頭からの長さで持つ
static double tune_t0, tune_len;
static long tune_units;

void play_reset(void) { mml = MML_START; }

[[noreturn]] static void bad_tune(void)
{
    mml = before;
    err(E_ILLEGAL);
}

static double now_sec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void wait_until(double t)                // 端末でなければ、待たずに全部書く
{
    if (!isatty(1))
        return;
    double d;
    while (!break_flag && (d = t - now_sec()) > 0) {
        struct timespec ts = {.tv_sec = (time_t)d, .tv_nsec = (long)((d - (time_t)d) * 1e9)};
        if (nanosleep(&ts, NULL) < 0 && errno != EINTR)
            break;
    }
    if (break_flag) {
        tune_len = tune_units = 0;              // 端末も、Ctrl-C で残りの音を捨てる
        tune_t0 = 0;
        longjmp(top_jmp, JMP_BREAK);
    }
}

static int next_char(const char **p)            // 空白を飛ばして、次の文字（大文字で）
{
    *p += strspn(*p, " ;");
    return toupper((unsigned char)**p);
}

static int number(const char **p, int none, int lo, int hi)
{
    next_char(p);
    if (!isdigit((unsigned char)**p))
        return none;
    int n = 0;
    for (; isdigit((unsigned char)**p); (*p)++)
        n = n > 9999 ? n : n * 10 + **p - '0';
    if (n < lo || n > hi)
        bad_tune();
    return n;
}

static double length(const char **p)            // [数][.…]。なければ L の長さ
{
    int n = number(p, 0, 1, 64);
    double len = n ? 1.0 / n : mml.len;
    for (double half = len / 2; next_char(p) == '.'; (*p)++, half /= 2)
        len += half;
    return len;
}

static void sound(int key, double sec)          // key は O0 の C からの番号（休みは -1）
{
    int note = 0;
    if (key >= 0) {
        note = key - 4 * 12 + 1;                // O4 の C が 1
        while (note < 1)
            note += 12;                         // 端末の範囲の外は、いちばん近いオクターブで
        while (note > 25)
            note -= 12;
    }
    if (tune_t0 + tune_len < now_sec()) {       // 前の曲は終わっている
        tune_t0 = now_sec();
        tune_len = tune_units = 0;
    }
    wait_until(tune_t0 + tune_len - AHEAD);
    tune_len += sec;
    for (long n = lround(tune_len * UNIT) - tune_units; n > 0; n -= 255) {
        int units = n < 255 ? n : 255;
        printf("\033[%d;%d;%d,~", note ? (mml.volume * 7 + 14) / 15 : 0, units, note);
        tune_units += units;
    }
    fflush(stdout);
}

static void play(const char *p, bool on)        // on でなければ、書き方を確かめるだけ
{
    static const int8_t semitone[] = {9, 11, 0, 2, 4, 5, 7};       // A〜G
    int held = -2;                              // & で次の音につなぐかもしれないので、1 つ持っておく
    double held_sec = 0;
    bool tie = false;
    for (int c; (c = next_char(&p));) {
        p++;
        if ((c >= 'A' && c <= 'G') || c == 'R') {
            int key = -1;
            if (c != 'R') {
                key = mml.octave * 12 + semitone[c - 'A'];
                for (; (c = next_char(&p)) == '#' || c == '+' || c == '-'; p++)
                    key += c == '-' ? -1 : 1;
                key = key < 0 ? key + 12 : key;
            }
            double sec = 240.0 / mml.tempo * length(&p);
            if (tie && key == held) {
                held_sec += sec;
            } else {
                if (on && held > -2)
                    sound(held, held_sec);
                held = key;
                held_sec = sec;
            }
            tie = false;
            continue;
        }
        if (c == '&') {
            tie = true;
            continue;
        }
        if (on && held > -2)                    // 音量などを変える前に、持っている音を送る
            sound(held, held_sec);
        held = -2;
        switch (c) {
        case 'O': mml.octave = number(&p, 4, 0, 8); break;
        case '>': mml.octave += mml.octave < 8; break;
        case '<': mml.octave -= mml.octave > 0; break;
        case 'T': mml.tempo = number(&p, 120, 32, 255); break;
        case 'V': mml.volume = number(&p, 8, 0, 15); break;
        case 'L': {
            mml.len = 1.0 / 4;
            mml.len = length(&p);
            break;
        }
        case '@':                               // 音色など。端末の音では変えられないので、読み捨てる
            if (next_char(&p) == 'V')
                p++;
            [[fallthrough]];
        case 'S': case 'M': case 'Q': number(&p, 0, 0, 65535); break;
        default: bad_tune();
        }
    }
    if (on && held > -2)
        sound(held, held_sec);
}

void stmt_play(void)                            // PLAY 曲[,曲…]。端末は 1 音ずつなので、鳴らすのは 1 つ目だけ
{
    Str *part[6];
    int n = 0;
    before = mml;
    do {
        if (n == 6)
            bad_tune();
        part[n++] = expr_str();
    } while (accept(','));
    for (int i = n; i-- > 0;) {                 // 誤りがあれば、鳴らす前に知らせる
        play(part[i]->s, false);
        mml = before;
    }
    show_flush(true);
    play(part[0]->s, true);
    wait_until(tune_t0 + tune_len - AHEAD);     // 続けて PLAY すれば、間があかない
}
