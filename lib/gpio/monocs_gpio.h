// monocs_gpio.h: GPIO（40 ピンのヘッダーの GPIO0〜27）を使う。共有のライブラリ /lib/gpio（自作）
//
//   使い方: compile_flags.txt か cc に -lgpio。`#include <monocs_gpio.h>`
//
//   ふつうの書き方（ピンを名前で選ぶ。ほかのハードウェアの Monocs でも、名前を変えるだけで同じに動く）:
//
//     gpio_line *led = gpio_open("GPIO17", GPIO_OUTPUT);     // 出力（初めは Low）
//     gpio_set(led, 1);                                      // High に
//     gpio_line *btn = gpio_open("GPIO27", GPIO_INPUT | GPIO_PULL_UP);
//     if (gpio_get(btn) == 0) ...                            // 押されている（GND につながった）
//     gpio_wait(btn, GPIO_EDGE_FALLING, 5000);               // 押されるまで（5 秒まで）待つ
//     gpio_close(led);                                       // 入力に戻す
//
//   - 名前は Raspberry Pi・Linux と同じ "GPIO17" の形（gpio_line_name で一覧を聞ける）。
//
//   Zero 2 W のための書き方（BCM の番号で。いつか外す）:
//
//     gpio_mode(17, GPIO_OUT);  gpio_write(17, 1);           // GPIO17 を High に
//     gpio_mode(27, GPIO_IN);   gpio_pull(27, GPIO_PULL_UP); // ボタン（押すと GND につながる）
//     if (gpio_read(27) == 0) ...
//     gpio_wait_edge(27, GPIO_EDGE_FALLING, 5000);           // 押されるまで（5 秒まで）待つ
//
//   - ピンの番号は BCM の GPIO の番号（ヘッダーのピンの番号ではない。ヘッダーの 11 番 = GPIO17）。
//   - 使えるのは GPIO0〜27 のうち、コンソールの UART（GPIO14・15）を除くもの。ほかは -1（errno は EINVAL・EBUSY）。
//   - 設定はアプリが終わってもそのまま残る（Linux の pinctrl・pigpio と同じ）。終わるときに戻したければ自分で戻す。
//   - プルの設定は読み出せない（BCM2837 にその仕組みがない）。電源を入れたときの既定は GPIO0〜8 がプルアップ、
//     9〜27 がプルダウン。
//   - レジスタを直接読み書きする（アプリも EL1）。割り込みは使わない（エッジは待つ間に調べ続ける）。
//
// 出典: BCM2835 ARM Peripherals 6 章（GPIO。BCM2837 も同じ）
#pragma once

#include <stdint.h>

// ピンの機能（GPFSELn の 3 ビットの値）
#define GPIO_IN     0
#define GPIO_OUT    1
#define GPIO_ALT0   4
#define GPIO_ALT1   5
#define GPIO_ALT2   6
#define GPIO_ALT3   7
#define GPIO_ALT4   3
#define GPIO_ALT5   2

// プル（GPPUD の値）
#define GPIO_PULL_OFF   0
#define GPIO_PULL_DOWN  1
#define GPIO_PULL_UP    2

// エッジ
#define GPIO_EDGE_RISING    1
#define GPIO_EDGE_FALLING   2
#define GPIO_EDGE_BOTH      3

#define GPIO_PIN_MAX    27      // ヘッダーに出ている最後の GPIO

// ---- ふつうの書き方（名前で選ぶ）----

typedef struct gpio_line gpio_line;

// gpio_open の flags: GPIO_INPUT か GPIO_OUTPUT に、入力なら GPIO_PULL_UP・GPIO_PULL_DOWN を | で足す
// （プルを書かなければ今のまま）
#define GPIO_INPUT      0x10
#define GPIO_OUTPUT     0x20

// ピンを名前（"GPIO17"）で開く。出力は Low で始める。失敗は NULL（errno: ENOENT ない名前、EBUSY OS が使っている、EINVAL flags）
gpio_line *gpio_open(const char *name, int flags);
// 出力の値を決める（0 = Low、ほか = High）。0 = 成功
int gpio_set(gpio_line *l, int value);
// 今の値（0・1）。-1 = 失敗
int gpio_get(gpio_line *l);
// エッジを待つ（gpio_wait_edge と同じ。GPIO_EDGE_RISING・FALLING・BOTH）。起きた向き、0 = 時間切れ、-1 = 失敗
int gpio_wait(gpio_line *l, int edge, int timeout_ms);
// エッジを待たずに見張る（edge は gpio_wait と同じ。0 でやめる）。起きたエッジは、次に gpio_watched で聞くまで
// ハードウェアが覚えている。0 = 成功。同じピンの gpio_wait とは一緒に使えない（見張りが止まる）
int gpio_watch(gpio_line *l, int edge);
// 前に聞いてからエッジが起きたか（1・0。聞くと消える）。-1 = 失敗
int gpio_watched(gpio_line *l);
// 閉じる（ピンを入力に戻し、見張りもやめる）
void gpio_close(gpio_line *l);
// 使えるピンの名前の i 番目（0 から。終わりは NULL）
const char *gpio_line_name(int i);

// ---- Zero 2 W のための書き方（BCM の番号で）----

// pin を使えるか（1 = 使える、0 = 使えない（範囲の外・OS が使っている））
int gpio_pin_ok(int pin);
// 名前（"GPIO17"。大文字・小文字は問わない）の番号。GPIO0〜27 でなければ -1（OS が使うピンかは gpio_pin_ok で）
int gpio_pin_of(const char *name);
// 40 ピンのヘッダーの p 番（1〜40）につながる GPIO の番号。電源・GND は -1
int gpio_header_pin(int p);

// 機能を決める（GPIO_IN・GPIO_OUT・GPIO_ALTn）。0 = 成功、-1 = 失敗
int gpio_mode(int pin, int mode);
// 今の機能（GPIO_IN など）。-1 = 失敗。OS が使っているピンも読める（0〜53）
int gpio_get_mode(int pin);
// プルを決める（GPIO_PULL_OFF・DOWN・UP）。0 = 成功
int gpio_pull(int pin, int pull);

// 出力を決める（0 = Low、ほか = High）。出力にしていなくても値は覚えられ、出力にしたときに出る
int gpio_write(int pin, int value);
// ピンの今の値（0・1。出力のピンも読める）。-1 = 失敗。OS が使っているピンも読める（0〜53）
int gpio_read(int pin);
// 出力を反対にする（今の値を読んで逆を書く）。新しい値を返す。-1 = 失敗
int gpio_toggle(int pin);

// GPIO0〜31 の値をまとめて読む（ビット n が GPIOn）
uint32_t gpio_read_all(void);
// mask のビットのピンを、value の同じビットの値にまとめて書く（High にするものを先に書く）。
// mask に使えないピンがあれば何もせず -1
int gpio_write_mask(uint32_t mask, uint32_t value);

// エッジを待つ。GPIO_EDGE_RISING・GPIO_EDGE_FALLING（起きたもの）= 起きた、0 = 時間切れ、-1 = 失敗。
// timeout_ms が負ならいつまでも。BOTH のときは起きた後の値で向きを決める。
// ピンの読み取り（GPEDS）で拾うので、待つ間の短いパルスも落とさない。待つ前に起きていたエッジは数えない。
// 待つ間は CPU を使い続ける（Ctrl-C で止められる）
int gpio_wait_edge(int pin, int edge, int timeout_ms);

// エッジを待たずに見張る（edge が 0 ならやめる）。0 = 成功
int gpio_watch_edge(int pin, int edge);
// 見張っているピンのうち、エッジが起きたもの（ビット n が GPIOn）。聞いただけでは消えない
uint32_t gpio_watch_pending(void);
// pins のビットのピンの印を消す
void gpio_watch_clear(uint32_t pins);
