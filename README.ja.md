# Monocs

[English](README.md) | 日本語

[![release](https://img.shields.io/github/v/release/wildflare/monocs)](https://github.com/wildflare/monocs/releases/latest)

Raspberry Pi Zero 2 W で動く、C で書いたシンプルなベアメタル OS です。電源を入れて約 4.3 秒でシェルが出て、その場で C を書き、コンパイルして動かせます。小さなプログラムのコンパイルは 0.1 秒です。

```
/root> nano hello.c        # 書く
/root> run hello.c         # その場でコンパイルして動かす（2 回目からキャッシュ）
Hello, Monocs!
```

## 作ったアプリは、ほぼベアメタル

必要なときは OS があり、要らないときは邪魔をしません。CPU が機械語を直接実行し、特権は OS と同じ、番地は物理番地のままです。それでいて、`printf` もファイルもネットワークも使えます。

```c
#include <stdio.h>

int main(void)
{
    volatile unsigned *timer = (unsigned *)0x3F003004;   // ハードウェアのレジスタ（マイクロ秒）
    unsigned start = *timer;
    printf("Hello from bare metal!\n");
    printf("printf took %u us\n", *timer - start);
}
```

```
/root> run timer.c
Hello from bare metal!
printf took 11 us
```

| | Linux のアプリ | Monocs のアプリ |
|---|---|---|
| CPU の特権 | ユーザーモード | OS と同じ（EL1） |
| OS を呼ぶ | システムコール | ふつうの関数呼び出し |
| メモリ | プロセスごとの仮想番地 | 物理番地 |
| ハードウェア | ドライバを通す | レジスタを直接読み書きできる。ライブラリ（GPIO・I2C など）も使える |
| ほかのプログラム | CPU を分け合う | ない。スレッドはコアを独り占めする |

時刻の正確さに表れます。同じ基板で、Wi-Fi から大きなファイルを受け取りながら、1ms ごとに起きるプログラムがいちばん遅れたとき（30 秒。[測り方](docs/timing.md)）:

| | いちばん遅れたとき |
|---|---|
| **Monocs** のスレッド | 0.31 µs |
| **Monocs** の main | 0.73 µs |
| Linux、調整したもの（リアルタイムの優先度、コアの切り離し） | 78 µs |
| Linux、入れたまま | 5,234 µs |

数字は、起きるはずの時刻から何 µs（100 万分の 1 秒）遅れたかで、小さいほど正確です。1ms は 1,000 µs なので、5,234 µs の遅れは約 5 回分に当たります。

USB で通信し続ける間も、USB の処理はサービスのコアがするので、main の遅れは最大 1.7 µs でした。

待つ間はコアを休ませています。時間の約 98% は眠り、時計を見続けるのは最後の約 10 µs だけです。調整した Linux でずっと時計を見て待つと、最大 86 µs でした。

本当のベアメタルと違い、まちがえてもリセットになることはあまりありません。プログラムが落ちたら、ソースの行を表示して、たいていはシェルに戻ります。

```
/usr/share/samples/tutorial> run crash.c
total = 550

*** program stopped by exception: NULL pointer (address 0x10)
  at main+0x16c (crash.c:27)
     27 |     printf("cheese costs %d\n", found->price);   // found is NULL if not found
```

その代わり、プログラムと OS を隔てるものはないので、信頼できるプログラムだけを動かしてください（[守りとセキュリティ](#守りとセキュリティ)）。

## GPIO でセンサーやサーボも

40 ピンのヘッダーに部品をつないで、C から動かします。LED の点滅なら、これで全部です。

```c
#include <monocs_gpio.h>
#include <unistd.h>

int main(void)
{
    gpio_line *led = gpio_open("GPIO17", GPIO_OUTPUT);
    for (int i = 0; i < 10; i++) {
        gpio_set(led, i % 2 == 0);     // つける、消す、…
        usleep(500000);
    }
    gpio_close(led);
}
```

GPIO・I2C・SPI・PWM・シリアルのライブラリと、シェルから試せるコマンドがあります。配線から進める [入門](docs/tutorial/README.md) と、[ピンの並びと関数の説明](docs/manual/09-hardware.md) をどうぞ。

## ターミナルでいろいろできる

PC から USB か Wi-Fi で、いつものターミナル（ssh・telnet）でつなぐだけです。[ブラウザ](#ブラウザからつなぐ)でも使えます。

- **書く・直す**: エディタ `nano`。`run -w FILE.c` なら、保存するたびに動かし直します。落ちたら、その行を表示します。
- **Linux の道具とプログラム**: bash に近いシェルと、`grep`・`awk`・`curl`・`jq` など。Linux 用に書いた C も、多くはそのまま動きます。
- **C のほかにも**: [MicroPython](docs/micropython.md)、N88-BASIC 風の [BASIC](docs/manual/basic.md)、[GPU での計算](docs/qpu.md)。
- **グラフィックスとゲーム**: 画像やグラフ、[raylib](docs/programming-guide.md#85-絵と-3draylib) の 3D もターミナルに出ます。[Quake](docs/quake.md) も動きます。

![マンデルブロ集合](docs/images/mandel.png)

GPU で計算したマンデルブロ集合（`run -fopenmp /usr/share/samples/mandel.c`）。Sixel に対応したターミナル（Windows Terminal など）ではこのまま、ほかでは文字で描きます。

## 使い始める

要るもの: Raspberry Pi Zero 2 W、microSD カード、データも通る micro-B の USB ケーブル、PC。

1. [Releases](https://github.com/wildflare/monocs/releases) のイメージを、Raspberry Pi Imager などで SD カードに書き込む
2. Zero 2 W の「USB」と書かれた内側の端子を PC につなぐ（電源もここから）
3. PC の USB イーサネットに 192.168.7.1 を付けて、`telnet 192.168.7.2`（パスワードは要りません）

くわしくは [準備](docs/manual/02-setup.md) と [つなぎ方](docs/manual/03-connect.md)（ssh、Wi-Fi、USB シリアル、ファイルのやりとり）へ。サンプルは `/usr/share/samples` にあります。

### ブラウザからつなぐ

ブラウザのターミナル [postty](https://github.com/wildflare/postty) が入っています。次の 2 行で始めて、`http://192.168.7.2:22888/` を開きます。

```sh
passwd                     # ログインする名前とパスワード
svc start /root/postty
```

## 仕組み

- **シンプル**: 同時に動くアプリは 1 つ。プロセスも仮想メモリもありません。
- **ソースのまま動かす**: C コンパイラ（[slimcc](https://github.com/fuhsnn/slimcc) を Arm 用に作り替えたもの）が OS の中にあり、メモリの上でコンパイルして動かします。
- **コアを役目で分ける**: 4 つのうち 1 つは、通信などのサービス用。アプリは邪魔されません。
- **自分で自分を作れる**: Monocs の上で、カーネルと C ライブラリを作り直せます。

もっと知るには [OS の中身](docs/manual/12-internals.md) へ。

## 守りとセキュリティ

**自分で書いたプログラムのまちがいからは OS を守りますが、悪意のあるプログラムからは守りません。** 信頼できるプログラムだけを動かしてください。

- **まちがい**: NULL の参照、スタックのあふれ、読み出し専用の所への書き込みなどは、CPU が見つけてそのプログラムだけを止めます。OS のデータを壊す書き込みなど、見つからないものもあります。
- **入口**: USB でつないだ PC は信用します。Wi-Fi からはパスワードか鍵が要り、どちらも決めるまではだれも入れません。
- **暗号化**: ssh は暗号化します。telnet・HTTP・postty はしません。

自分のネットワークの中で使い、インターネットには直接出さないでください。くわしくは [守り](docs/manual/12-internals.md#守り) へ。

## 自分で作る

Linux の機械で作ります（確かめているのは Raspberry Pi 5 の 64 ビットの OS）。

```sh
git clone --recursive https://github.com/wildflare/monocs
cd monocs
sudo apt install build-essential gdb qemu-system-arm qemu-user picocom \
    mtools dosfstools fdisk meson ninja-build autoconf automake libtool bison flex
make              # カーネル
make qemu         # QEMU で試す
make sdimage      # SD カードのイメージ
```

くわしくは [OS の開発](docs/manual/10-development.md) へ。

## 文書

- [マニュアル](docs/manual/README.md)（まずここから）、[入門](docs/tutorial/README.md)、[プログラムを書くための手引き](docs/programming-guide.md)
- 使い道ごと: [MicroPython](docs/micropython.md)、[BASIC](docs/manual/basic.md)、[GPU](docs/qpu.md)、[Quake](docs/quake.md)
- 中身: [Linux との時刻の正確さの比べ](docs/timing.md)、[コンパイラ slimcc の本](docs/slimcc-book.md)、[開発の経緯と記録](CLAUDE.md)

## ライセンス

[MIT ライセンス](LICENSE)です（Copyright (c) 2026 asamizu）。ほかのプロジェクトから来たものは、それぞれのライセンスに従います（[一覧](THIRD_PARTY.ja.md)）。

作者: asamizu（GitHub [wildflare](https://github.com/wildflare)）。Anthropic の Claude と一緒に作っています。
