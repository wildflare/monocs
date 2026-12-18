# 3. LED を点滅させる

日本語 | [English](../en/tutorial/03-led.md)

この章では、Zero 2 W のピンに LED をつなぎ、C のプログラムで点滅させます。電子工作の「Hello, World」です。

部品: ブレッドボード、ジャンパー線（オス-メス）2 本、LED 1 個、抵抗 330Ω 1 個。

## 3.1 ピンの名前と番号

Zero 2 W の端にある 40 本のピン（ヘッダー）には、2 つの呼び方があります。

- **ヘッダーのピンの番号**（1〜40）: 基板の上の位置です。1 番は、四角い印のある角のピンで、奇数が内側の列、偶数が外側の列に並びます。
- **GPIO の名前**（`GPIO17` など）: プログラムで使う名前です。

対応は `gpio readall` で表にできます。

```
/root/tut> gpio readall
 +-----+-----+---------+------+---+---Pi Z2W-+---+------+---------+-----+-----+
 | BCM | wPi |   Name  | Mode | V | Physical | V | Mode | Name    | wPi | BCM |
 +-----+-----+---------+------+---+----++----+---+------+---------+-----+-----+
 |     |     |    3.3v |      |   |  1 || 2  |   |      | 5v      |     |     |
 |   2 |   8 |   SDA.1 | ALT0 | 1 |  3 || 4  |   |      | 5v      |     |     |
 |   3 |   9 |   SCL.1 | ALT0 | 1 |  5 || 6  |   |      | 0v      |     |     |
 |   4 |   7 | GPIO. 7 |   IN | 1 |  7 || 8  | 1 | ALT0 | TxD     | 15  | 14  |
 |     |     |      0v |      |   |  9 || 10 | 1 | ALT0 | RxD     | 16  | 15  |
 |  17 |   0 | GPIO. 0 |   IN | 0 | 11 || 12 | 0 | IN   | GPIO. 1 | 1   | 18  |
...
```

`Physical` の列がヘッダーの番号、`BCM` の列が GPIO の番号です。たとえば 11 番のピンは GPIO17、9 番は `0v`（GND）です。`Mode` は今の向き（IN = 入力、OUT = 出力）、`V` は今の値（0 か 1）です。

**気をつけること**
- ピンの電圧は 3.3V です。5V のピン（2・4 番）を GPIO のピンにつながないでください。壊れます。
- 1 本のピンに流せる電流は 16mA ぐらいまでです。LED には必ず抵抗を入れます。
- GPIO14・GPIO15（8・10 番）は Monocs のコンソールが使っているので、使えません。

## 3.2 つなぐ

```
ヘッダー 11 番（GPIO17）─── 330Ω ─── LED の長い足（+）
                                     LED の短い足（-）─── ヘッダー 9 番（GND）
```

LED には向きがあります。足の長いほうを抵抗の側に、短いほうを GND の側にします。抵抗には向きはありません。

## 3.3 コマンドで確かめる

プログラムを書く前に、配線をコマンドで確かめます。

```sh
gpio -g mode 17 out     # GPIO17 を出力に（-g は「BCM の番号で」）
gpio -g write 17 1      # High（3.3V）→ LED がつく
gpio -g write 17 0      # Low（0V）→ 消える
gpio -g mode 17 in      # 入力に戻す
```

つかないときは、LED の向きと、つないだピンの番号を見直してください。

## 3.4 プログラムで点滅させる

`blink.c` です。

```c
#include <stdio.h>
#include <time.h>
#include <monocs_gpio.h>

#define LED_PIN "GPIO17"     // ほかのピンにつないだら、ここを変える

static void sleep_ms(int ms)
{
    struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000};
    nanosleep(&t, NULL);
}

int main(void)
{
    gpio_line *led = gpio_open(LED_PIN, GPIO_OUTPUT);
    if (!led) {
        perror(LED_PIN);
        return 1;
    }
    for (int i = 0; i < 10; i++) {
        gpio_set(led, 1);    // つける
        sleep_ms(500);
        gpio_set(led, 0);    // 消す
        sleep_ms(500);
    }
    gpio_close(led);
    printf("done\n");
    return 0;
}
```

GPIO のライブラリを使うので、`-lgpio` を付けて動かします。

```sh
run -lgpio blink.c
```

LED が 0.5 秒ずつ 10 回点滅して、`done` と出れば成功です。

- `gpio_open(名前, GPIO_OUTPUT)` で、ピンを出力として開きます。返ってくる `gpio_line *` は、ファイルの `FILE *` と同じように、そのピンを表す「手」です。開けないときは NULL が返り、`perror` で理由が出ます（ない名前、使えないピン）。
- `gpio_set(led, 1)` で High（3.3V）、`0` で Low（0V）にします。
- `gpio_close` で入力に戻します。

ピンを番号でなく名前（`"GPIO17"`）で選ぶのは、ほかのハードウェアに Monocs を移したときに、名前を変えるだけで同じプログラムが動くようにするためです。名前は `#define` でプログラムの頭にまとめておくと、直すのが 1 か所で済みます。

`-lgpio` を書き忘れると、`monocs_gpio.h` が見つからないというエラーに「`-lgpio` を足す」案内が付きます。毎回書くのが面倒になったら、11 章の Makefile で決めておけます。

## 3.5 やってみよう

- 点滅の速さを変えてみましょう（`sleep_ms` の数）。
- モールス信号の SOS（短く 3 回、長く 3 回、短く 3 回）を出してみましょう。短い点灯を 200ms、長い点灯を 600ms にすると見分けやすいです。

## まとめ

- ピンは名前（`GPIO17`）で選ぶ。ヘッダーの番号との対応は `gpio readall`。
- `gpio_open` で開き、`gpio_set` で High・Low、`gpio_close` で閉じる。動かすときは `-lgpio`。
- LED には抵抗を入れる。5V をつながない。

次は [4. ボタンを読む](04-button.md) です。
