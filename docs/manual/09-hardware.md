# 9. ハードウェア（GPIO・I2C・SPI・UART・PWM・GPU）

日本語 | [English](../en/manual/09-hardware.md)

40 ピンのヘッダーにつないだ部品は、コマンドで試し、ライブラリを使ったプログラムで動かせます。
どれもカーネルには入っておらず、`/usr/lib` のライブラリ（C のソース）がレジスタを直接読み書きします。

## 9.1 ピン配置

```
          3.3V  [ 1] [ 2]  5V
 SDA1  GPIO2    [ 3] [ 4]  5V
 SCL1  GPIO3    [ 5] [ 6]  GND
       GPIO4    [ 7] [ 8]  GPIO14  TXD（コンソール）
          GND   [ 9] [10]  GPIO15  RXD（コンソール）
       GPIO17   [11] [12]  GPIO18  PWM0
       GPIO27   [13] [14]  GND
       GPIO22   [15] [16]  GPIO23
          3.3V  [17] [18]  GPIO24
 MOSI  GPIO10   [19] [20]  GND
 MISO  GPIO9    [21] [22]  GPIO25
 SCLK  GPIO11   [23] [24]  GPIO8   CE0
          GND   [25] [26]  GPIO7   CE1
 SDA0  GPIO0    [27] [28]  GPIO1   SCL0
       GPIO5    [29] [30]  GND
       GPIO6    [31] [32]  GPIO12  PWM0
 PWM1  GPIO13   [33] [34]  GND
 PWM1  GPIO19   [35] [36]  GPIO16
       GPIO26   [37] [38]  GPIO20
          GND   [39] [40]  GPIO21
```

- 信号は **3.3V** です。5V の信号を直接つながないでください。1 本あたりの電流は 16mA までにします（LED には 330Ω ほどの抵抗）。
- **GPIO14・15 はコンソールの UART** なので、ライブラリからは変えられません。
- 今の様子は `gpio readall`（表）か `pinctrl get` で見られます。

## 9.2 GPIO

コマンド:

```sh
gpio readall                  # 全部のピンの表（BCM・wPi の番号、名前、機能、値）
gpio -g mode 17 out           # -g は BCM の番号（既定は WiringPi の番号、-1 はヘッダーのピンの番号）
gpio -g write 17 1
gpio -g read 27
gpio -g mode 27 up            # プルアップ（down・tri も）
pinctrl set 17 op dh          # Raspberry Pi OS の pinctrl と同じ書き方
pinctrl poll 27               # 値が変わるたびに 1 行
watch -n 1 gpio readall       # 1 秒ごとに表示し直す
```

ライブラリ（`-lgpio`、`#include <monocs_gpio.h>`）。ピンを名前で開くのがふつうの書き方です（ほかのハードウェアの Monocs でも、名前を変えるだけで同じに動きます）:

```c
gpio_line *led = gpio_open("GPIO17", GPIO_OUTPUT);                 // 出力（初めは Low）
gpio_line *btn = gpio_open("GPIO27", GPIO_INPUT | GPIO_PULL_UP);   // 入力、プルアップ
gpio_set(led, 1);                                                   // High に
if (gpio_get(btn) == 0) ...                                         // 押されている
gpio_wait(btn, GPIO_EDGE_FALLING, 5000);                            // 押されるまで（5 秒まで）待つ
gpio_close(led);                                                    // 入力に戻す
```

使える名前は `gpio_line_name(i)` で聞けます（`"GPIO0"`〜`"GPIO27"`。コンソールの GPIO14・15 を除く）。

Zero 2 W のための書き方（BCM の番号で。いつか外します）:

| 関数 | 意味 |
|---|---|
| `gpio_mode(pin, GPIO_IN / GPIO_OUT / GPIO_ALT0〜5)` | 機能 |
| `gpio_pull(pin, GPIO_PULL_OFF / DOWN / UP)` | プル |
| `gpio_write(pin, 0/1)`、`gpio_read(pin)`、`gpio_toggle(pin)` | 読み書き |
| `gpio_write_mask(mask, value)`、`gpio_read_all()` | まとめて |
| `gpio_wait_edge(pin, GPIO_EDGE_RISING / FALLING / BOTH, timeout_ms)` | 変化を待つ（1: 来た、0: 時間切れ） |
| `gpio_pin_ok(pin)` | 変えてよいピンか |
| `gpio_pin_of(name)` | 名前（`"GPIO17"`）の番号。なければ -1 |
| `gpio_header_pin(p)` | 40 ピンのヘッダーの p 番につながる GPIO の番号。電源・GND は -1 |

例 `/usr/share/samples/gpio_blink.c`（GPIO17 の LED を点滅、GPIO27 のボタンで止める）:

```sh
cc -o blink -lgpio /usr/share/samples/gpio_blink.c && ./blink
```

## 9.3 I2C

バス 1 が GPIO2（SDA）・GPIO3（SCL）、バス 0 が GPIO0・GPIO1 です。

```sh
i2cdetect -y 1                # つながっている機器のアドレス（i2c-tools と同じ書き方・出力）
i2cget -y 1 0x76 0xd0         # レジスタを読む
i2cset -y 1 0x76 0xf4 0x27    # 書く
```

ライブラリ（`-li2c`、`#include <monocs_i2c.h>`）。機器ごとに、バスの名前とアドレスで開くのがふつうの書き方です:

```c
i2c_device *s = i2c_device_open(NULL, 0x76, 400000);   // NULL はこの基板のふつうのバス（"i2c-1"）
int id = i2c_device_read_reg(s, 0xD0);                  // 1 バイト読む（失敗は -1）
i2c_device_write_reg(s, 0xF4, 0x27);
uint8_t buf[6];
i2c_device_read_regs(s, 0xF7, buf, 6);                  // まとめて読む（リピーテッドスタート）
i2c_device_close(s);
```

ほかに `i2c_device_write`・`i2c_device_read`・`i2c_device_write_regs`・`i2c_bus_probe(bus, addr)`・`i2c_bus_name(i)`。

Zero 2 W のための書き方（バスの番号で。いつか外します）:

```c
i2c_open(1, 400000);                        // バス 1 を 400kHz で（0 なら 100kHz）
int id = i2c_read_reg(1, 0x76, 0xD0);       // 1 バイト読む（失敗は -1）
i2c_write_reg(1, 0x76, 0xF4, 0x27);
uint8_t buf[6];
i2c_read_regs(1, 0x76, 0xF7, buf, 6);       // まとめて読む（リピーテッドスタート）
i2c_close(1);
```

ほかに `i2c_write`・`i2c_read`・`i2c_write_read`・`i2c_write_regs`・`i2c_probe`。
実際の機器でのリピーテッドスタートは、まだ確かめていません。

## 9.4 SPI

SPI0: MOSI GPIO10、MISO GPIO9、SCLK GPIO11、CE0 GPIO8、CE1 GPIO7。

```sh
spi 0x9f -r 3                 # 0x9F を送り、3 バイト受ける（SPI フラッシュの ID など）
spi -c 1 -s 500000 -m 3 0x01 0x02     # CE1、500kHz、モード 3
```

ライブラリ（`-lspi`、`#include <monocs_spi.h>`）。ふつうの書き方（機器を名前で選ぶ。ほかのハードウェアでも同じ）:

```c
spi_device *d = spi_device_open(NULL, 1000000, SPI_MODE_0);   // NULL はこの基板のふつうの機器（"spi0.0"）
uint8_t id[3];
spi_device_write_read(d, (uint8_t[]){0x9F}, 1, id, 3);
spi_device_close(d);
```

ほかに `spi_device_transfer`・`spi_device_write`・`spi_device_read`・`spi_device_get_hz`・`spi_device_name(i)`。名前は Linux と同じ
`"spi0.0"`・`"spi0.1"`。モードは `SPI_MODE_0`〜`3`（Linux の spidev と同じ値）。
Zero 2 W のための書き方（CS の番号で）: `spi_open(cs, hz, mode)`、`spi_transfer(cs, tx, rx, len)`、`spi_write`、`spi_read`、
`spi_write_read`、`spi_close`。

## 9.5 ソフトウェアの UART

本物の UART はコンソールが使っているので、好きな GPIO で動くソフトウェアの UART を用意しています（8N1、300〜115200bps、4 つまで）。

```sh
softuart -b 9600 5 6                  # TX=GPIO5、RX=GPIO6 で端末のように（Ctrl-] で終わる）
softuart -b 9600 -x 'AT\r\n' 5 6      # 送って、0.5 秒の間に返ってきたものを出す
```

ライブラリ（`-lsoftuart`）。ふつうの書き方（ピンを名前で選ぶ）: `softuart_port *u = softuart_port_open("GPIO17", "GPIO27", 9600)`
（TX・RX。NULL は使わない）、`softuart_port_write`・`putc`、`softuart_port_read`・`getc`（timeout_ms）、`softuart_port_available`、
`softuart_port_errors`、`softuart_port_close`。Zero 2 W のための書き方（ピンの番号で）: `softuart_open(tx, rx, baud)` と
`softuart_write` など。受信は空いたコアを 1 つ使って裏で受けます。

## 9.6 PWM

ハードウェアの PWM が 2 チャンネルあります（チャンネル 0: GPIO12・18、チャンネル 1: GPIO13・19）。

```sh
pwm 18 1000 25                # GPIO18 に 1kHz・25%
pwm 18 servo 1500             # サーボ（50Hz、1.5ms のパルス）
pwm 18 off                    # 止める
pwm                           # 今の設定
```

ライブラリ（`-lpwm`）。ピンを名前で開くのがふつうの書き方です:

```c
pwm_channel *c = pwm_open("GPIO18");
pwm_set_period(c, 1000000, 250000);   // 周期 1ms（1kHz）、High 0.25ms
pwm_servo_us(c, 1500);                // サーボ（50Hz、1.5ms のパルス）
pwm_close(c);                         // 止める
```

Zero 2 W のための書き方（BCM の番号で）: `pwm_set(pin, freq_hz, duty)`（duty は 0.0〜1.0）、`pwm_set_ns`、`pwm_servo(pin, us)`、
`pwm_set_polarity`、`pwm_off`、`pwm_get`。プログラムが終わっても波は出続けます（`pwm_close`・`pwm_off` で止めるまで）。

サーボ（SG90）は、茶を GND（6 番）、赤を 5V（2 番か 4 番）、橙を GPIO18（12 番）につないで、
`run -lpwm /usr/share/samples/servo.c` で動くことを確かめています。

## 9.7 GPU（QPU）

GPU（VideoCore IV）の計算用のプロセッサ QPU 12 個を使えます（2026-12-04）。2 つの使い方があります。

- C のループに `#pragma omp target teams distribute parallel for` を付けて `-fopenmp` でコンパイルする。
  コンパイラが GPU の機械語も作り、Monocs が実行のときに GPU と CPU の速いほうを選びます。
  同じソースはほかの機械でも CPU で動きます。GPU の float は CPU と最後の桁が少し違います。
- QPU のアセンブリを書いて `-lqpu` で動かす（Zero 2 W のための関数）。

計算が多くメモリの読み書きが少ない仕事に向き、マンデルブロ集合では、アセンブリで ARM の 1 コアの約 21 倍、C の target で CPU 3 コアの約 14 倍（アセンブリとほぼ同じ）の速さでした。
target のループの中には if・ループ・break・continue・reduction、float の / と sqrtf、int の * / %、ばらばらの番地の読み書きも書けます。

```sh
run -fopenmp /usr/share/samples/omp_mandel.c  # マンデルブロ集合（C と target。GPU と CPU の時間を比べる）
run -lqpu /usr/share/samples/qpu_mandel.c     # マンデルブロ集合（QPU と ARM の時間を比べる）
run -fopenmp /usr/share/samples/mandel.c      # マンデルブロ集合を本物の絵で見て回る（Sixel の出る端末で。矢印・+・-・1〜5）
run -lqpu /usr/share/samples/qpu_vec.c        # float の配列の計算
```

書き方は `docs/qpu.md`（リポジトリ）と `/usr/lib/qpu/monocs_qpu.h` の冒頭。Zero 2 W のための関数で、ほかのハードウェアでは動きません。

## 9.8 気をつけること

- OS とアプリは同じ特権で動くので、ライブラリを使わずにレジスタを直接触ることもできます（`docs/programming-guide.md` の 14 章）。
  ただし Wi-Fi（GPIO34〜41）・SD カード（GPIO48〜53）のピンを変えると、OS が動かなくなります。
- 割り込みで受ける仕組みはまだありません（エッジは印を調べ続けて待ちます）。
- 常駐するドライバ（音・画面など）の仕組みは、最初にそれを作るときに一緒に作る予定です（`/drivers`）。
