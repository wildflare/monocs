# Monocs

[English](README.md) | 日本語

[![release](https://img.shields.io/github/v/release/wildflare/monocs)](https://github.com/wildflare/monocs/releases/latest)

Raspberry Pi Zero 2 W で動く、C で書いたシンプルなベアメタル OS です。電源を入れて約 4.3 秒でシェルが出て、その場で C を書き、コンパイルして動かせます。小さなプログラムのコンパイルは 0.1 秒です。

```
/root> nano hello.c        # 書く
/root> run hello.c         # その場でコンパイルして動かす（2 回目からキャッシュ）
Hello, Monocs!
```

**できること**

1. **[作ったアプリは、ほぼベアメタル](#作ったアプリはほぼベアメタル)**: CPU もハードウェアも、プログラムがそのまま使えます。
2. **[GPIO でセンサーやサーボも](#gpio-でセンサーやサーボも)**: 部品をつないで、数行の C で動かせます。
3. **[ターミナルでいろいろできる](#ターミナルでいろいろできる)**: 書く、直す、読む、グラフィックスを出す、ゲームで遊ぶ。

**この先** — 試すなら [使い始める](#使い始める)、中身を知るなら [仕組み](#仕組み) と [守りとセキュリティ](#守りとセキュリティ)、ソースから作るなら [自分で作る](#自分で作る)、くわしい説明は [文書](#文書)。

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

USB で通信し続ける間も、USB の処理はサービスのコアがするので、main の遅れは最大 1.7 µs でした。

待つ間はコアを休ませています。時間の約 98% は眠り、時計を見続けるのは最後の約 10 µs だけです。調整した Linux でずっと時計を見て待つと、最大 86 µs でした。

本当のベアメタルと違い、まちがえてもリセットになることはあまりありません。プログラムが落ちたら、ソースの行を表示して、たいていはシェルに戻ります。

```
/usr/share/samples/tutorial> run crash.c
total = 550

*** program stopped by exception: NULL pointer (address 0x10)
  at main+0x13c (/usr/share/samples/tutorial/crash.c:27)
     27 |     printf("cheese costs %d\n", found->price);   // found is NULL if not found
```

その代わり、プログラムと OS を隔てるものはないので、信頼できるプログラムだけを動かしてください（[守りとセキュリティ](#守りとセキュリティ)）。

## GPIO でセンサーやサーボも

40 ピンのヘッダーに部品をつないで、C から動かします。GPIO17 の LED を点滅させるなら、これで全部です。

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

```
/root> run -lgpio led.c
```

| つなぐもの | ライブラリ | シェルのコマンド |
|---|---|---|
| LED・ボタンなど（GPIO） | `-lgpio` | `gpio`、`pinctrl` |
| センサーなど（I2C） | `-li2c` | `i2cdetect`、`i2cget`、`i2cset` |
| ディスプレイ・メモリなど（SPI） | `-lspi` | `spi` |
| サーボ・明るさの調節（PWM） | `-lpwm` | `pwm` |
| シリアルの機器（ソフトウェアの UART） | `-lsoftuart` | `softuart` |

- **まずコマンドで試せる**: `gpio readall` は 40 ピンの今の様子を表にし、`pwm 18 servo 1500` はサーボを真ん中に向けます。
- **決まった時刻に動く**: 通信しながらでも、起きる時刻の遅れは 1 µs ほどです（[さきほどの測定](#作ったアプリはほぼベアメタル)）。
- **置いたままで働く**: サービスにすれば、電源を入れるだけで動き始め、値をブラウザで見せる装置にもなります。

配線から順に進める [入門](docs/tutorial/README.md) があります（LED、ボタン、サーボ、温度のセンサー）。信号は 3.3V です。ピンの並びと書き方は [マニュアルの第 9 章](docs/manual/09-hardware.md) にあります。

## ターミナルでいろいろできる

PC から USB か Wi-Fi で、いつものターミナル（ssh・telnet）でつなぐだけです。ふつうは文字しか出ないターミナルに、Monocs はグラフィックスも出します。下のものは、どれも最初から入っています。

| したいこと | 使うもの |
|---|---|
| **書く** | エディタ `nano FILE.c`（保存 Ctrl-O、終了 Ctrl-X） |
| **書きながら動かす** | `run -w FILE.c`。保存するたびに、コンパイルして動かし直す |
| **まちがいを探す** | 落ちたら、その行を表示する。`run -g` は変数の値も、`run -d` はデバッガー |
| **文書を読む** | `mdv FILE.md`。マークダウンを表・画像・グラフと一緒に出す。この説明書も入っている（`mdv /usr/share/doc/monocs/manual/README.md`） |
| **Linux の道具** | bash に近いシェル、`grep`・`sed`・`awk`・`curl`・`jq`・`tar`・`tcpdump` など |
| **Linux 用の C を動かす** | C23 と、POSIX・ソケット・epoll・pthread・OpenMP・ncurses。Lua・SQLite・vim・QuickJS も、ソースのまま動いた（この 4 つは入っていないので、使うなら自分で入れる） |
| **Python で動かす** | MicroPython（配布のイメージに入っている）。`micropython hello.py`。ピン・I2C・SPI・PWM も使える（[使い方](docs/micropython.md)） |
| **GPU で計算する** | ループに `#pragma omp target` を付ける。GPU と CPU のどちらで動かすかは Monocs が決める（[GPU の手引き](docs/qpu.md)） |
| **ブラウザで** | ターミナルのソフトの代わりに [postty](#ブラウザからつなぐ)。ファイルの上げ下げもできる |

| | |
|---|---|
| ![マンデルブロ集合](docs/images/mandel.png) | ![mdv](docs/images/mdv.png) |
| **グラフィックス** — `run -fopenmp /usr/share/samples/mandel.c`。GPU で計算し、この画面は 0.04 秒。矢印と + - で見て回る | **読む** — `mdv FILE.md`。`mdv` は Linux と Windows でも動く |

グラフィックス（画像・グラフ・ゲームの画面など）は、Sixel に対応したターミナル（Windows Terminal 1.22 以降など）で、そのまま表示されます。対応していないターミナルでは、文字で代わりに描きます。

### ゲームも

ターミナルは、ゲーム機にもなります。Zero 2 W で動いているブロック崩しが、ssh でつないだターミナルに送ってくる画面です。

![ブロック崩し（C と raylib）](docs/images/block.gif)

```
/root> cd /usr/share/samples
/usr/share/samples> run -lraylib raylib/block.c     # マウスか矢印キー、M で音楽
```

- **なめらかに動く**: 1 秒に 60 コマ。変わった所だけを送るので、Wi-Fi の ssh 越しでも遊べます。
- **3D も描ける**: C のグラフィックスのライブラリ [raylib](https://www.raylib.com/) がそのまま使えます（音の関数とシェーダーは除く。[使い方](docs/programming-guide.md#85-絵と-3draylib)）。
- **音も鳴る**: 1 音ずつの簡単な音で、効果音と BGM が付きます（Windows Terminal など、音を鳴らす命令 DECPS のわかるターミナルと postty で）。
- **操作はゲームらしく**: マウスで動かせます。キーを放したことも、同時押しもわかります（対応するターミナルで）。

![回る立方体](docs/images/cube.gif)

上は `run -lraylib raylib/cube.c` です。GPU を使わず、3 つのコアで描いています。

**Quake が動きます。** コマンドを打つと、打っていたそのターミナルの中で 3D のゲームが始まります。Zero 2 W が GPU を使わずに 1 秒に約 70 コマで描き、ssh で送ってくる画面です（下の動画は 1 秒に 15 コマ）。

![Quake（LibreQuake）。ssh のターミナルでコマンドから起動](docs/images/quake.webp)

遊んでいるのは、自由に配れるゲームデータの [LibreQuake](https://github.com/lavenderdotpet/LibreQuake) です（[入れ方と遊び方](docs/quake.md)）。

**DOOM も動きます。** Zero 2 W が 1 秒に約 34 コマで描き、ssh でつないだターミナルに送ってくる画面です。マウスとキーで遊べ、対応するターミナルなら音も鳴ります。

![DOOM（Freedoom）](docs/images/doom.png)

どちらも、コンパイルは Monocs の上でします。遊んでいるのは、自由に配れるゲームデータの [Freedoom](https://freedoom.github.io/) です。どちらのゲームもイメージには入っていないので、[1 つのコマンドで集めて入れます](docs/doom.md)。

BASIC でも書けます。N88-BASIC 風の `basic` が入っていて（[使い方](docs/manual/basic.md)）、同じブロック崩しの BASIC 版が `basic basic/block.bas` で動きます。

見本はソースのまま入っています。書き換えて、もう一度 `run` するだけで変わります。

## 使い始める

要るもの: Raspberry Pi Zero 2 W、microSD カード、データも通る micro-B の USB ケーブル、PC（Linux がおすすめ）。

1. [Releases](https://github.com/wildflare/monocs/releases) の `monocs-版-sdcard.img.xz` を Raspberry Pi Imager などで SD カードに書き込む
2. Zero 2 W の「USB」と書かれた内側の端子を PC につなぐ（電源もここから）
3. PC の USB イーサネットに 192.168.7.1 を付け、下のどれかでつなぐ（USB からならパスワードは要らない）

| つなぎ方 | コマンド |
|---|---|
| telnet | `telnet 192.168.7.2` |
| ssh | `ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null root@192.168.7.2` |
| USB シリアル | `picocom /dev/serial/by-id/usb-Monocs_Monocs_console-if00`（終わりは Ctrl-A、Ctrl-X） |
| ブラウザ | `http://192.168.7.2:22888/`（下の 2 行で始めてから） |

Wi-Fi でもつなげます（`/etc/wpa_supplicant.conf` に設定を書き、`passwd` でパスワードを決めてから `ssh monocs@アドレス`）。mDNS があるので、アドレスの代わりに `monocs.local` でもつなげます。ファイルのやりとりは、`sftp`・`scp`・`sshfs` でできます。

サンプルは `/usr/share/samples` にあります。くわしくは [マニュアルの第 2 章](docs/manual/02-setup.md) と [第 3 章](docs/manual/03-connect.md) を見てください。

### ブラウザからつなぐ

ブラウザのターミナル [postty](https://github.com/wildflare/postty) が最初から入っています。同じシェルに、グラフィックスと音、ファイルを上げ下げするパネルも付きます。Monocs のシェルで:

```sh
passwd                     # ブラウザでログインする名前とパスワード
svc start /root/postty     # 始める
```

`http://192.168.7.2:22888/` を開きます（Wi-Fi なら Monocs のアドレスで）。ファイルのパネルは `,files` で開きます。電源を入れるたびに始めるには、`/etc/services.txt` の最後の行 `# /root/postty` から `# ` を消します。

暗号化のない HTTP なので、自分のネットワークの中だけで使ってください。画面の部品はブラウザがインターネットから読むので、ブラウザを動かす PC はネットにつながっている必要があります。

## 仕組み

### つくり

| | |
|---|---|
| **シンプル** | 同時に動くアプリは 1 つ。アプリは OS の関数を直接呼ぶ。コアの 1 つはサービス用 |
| **ソースのまま動かす** | C のコンパイラ（slimcc-a64）とリンカが OS の中にあり、メモリの上でコンパイルして動かす。付いてくるコマンドやサービスも、ソースのまま入っている |
| **自分で自分を作れる** | Monocs の上で、カーネルと C ライブラリを作り直せる |
| **すぐ起動する** | 電源を入れてシェルまで約 4.3 秒（ファームウェア約 2.8 秒 + Monocs 約 1.5 秒） |

### メモリマップ

仮想メモリはありません。OS もアプリも 1 つの番地の空間にいて、MMU は番地と物理番地を同じにしたまま（恒等マップ）、キャッシュと守り（読み出し専用のコードと定数・実行できないデータ・スタックのガード）のためだけに使います。プロセスごとの番地の空間もスワップもありません。

| 番地 | 中身 |
|---|---|
| `0x00000000` | 0 番地のページ（無効。NULL の参照を捕まえる） |
| `0x00060000` | カーネルの記録（再起動をまたいで残す） |
| `0x00080000` | カーネル（コードは読み出し専用）、スタック 8MB × 4 コア、TLS 1MB × 4 コア |
| その上 〜 | ヒープ 約 400MB（下からカーネル用、上からアプリ用） |
| `0x1C000000` | GPU 用のメモリ 64MB |
| `0x3F000000` | 周辺機器（GPIO・UART・タイマー・メールボックスなど） |
| `0x40000000` | ARM ローカルの周辺（コアごとのタイマー・割り込み） |

### コアの使い方

Cortex-A53 の 4 つのコアを、役目で分けて使います（非対称マルチプロセッシング）。アプリのコアはサービスに割り込まれません。

| コア | 役目 |
|---|---|
| 0 | シェルとアプリの main。OS のタイマーの割り込みもここ。アプリが動いていない間は、UART・USB・Wi-Fi の割り込みも |
| 1・2 | アプリの仕事（pthread・OpenMP・`monocs_core_start`）とコンパイルの分担。スレッドがコアより多いときだけ時間で交代する |
| 3 | 裏で動くサービス（ssh・HTTP・telnet・Wi-Fi・時刻合わせ）。アプリが動いている間は、UART・USB の割り込みと Wi-Fi の受信も。サービスがなければアプリが使える |

**通信を受け取るコアは、アプリの始めと終わりで切り替わります。** アプリが動いている間は、main を止めないようにコア 3 が受けます。動いていない間は、手の空いているコア 0 が受けます。ssh の暗号を解くのはコア 3 なので、2 つのコアで分けたほうが、ファイルを速く受け取れます。

**することのないコアは眠ります。** キーを待つ間も、`nanosleep` で次の仕事を待つ間も同じです。1ms ごとに働くプログラムでも、待つ間の約 98% は眠っていて、起きる時刻の正確さは変わりません。

### スレッド

pthread と OpenMP を Linux と同じ書き方で使えます。main はコア 0 で動き、ほかのスレッドとは交代しません。

| スレッドの数 | 動き方 |
|---|---|
| 空いているコアの数まで（ふつう 2 本） | 1 本にコアを 1 つまるごと渡す。交代も割り込みもない |
| それより多い | アプリのコア（ふつうコア 1・2）の上で、10ms ごとに交代する |

詳しくは [マニュアルの第 12 章](docs/manual/12-internals.md) を見てください。

## 守りとセキュリティ

Monocs は、**自分で書いたプログラムのまちがいから OS を守ります。悪意のあるプログラムからは守りません。** 速さと簡単さのために、アプリと OS は同じ特権・同じメモリで動きます。

### メモリの保護

**Arm の CPU のメモリ保護機能（MMU）を使っています。** コードと定数は、OS のものもプログラムのものも読み出し専用で、データの領域では機械語を実行できません。0 番地と各コアのスタックの下は無効なページです。破ると CPU が例外を起こし、OS がそのプログラムだけを止めます。確かめるのは CPU なので、プログラムは遅くなりません。

| まちがい | どうなるか |
|---|---|
| NULL ポインタを読み書きする | 止めて、ソースの行を表示し、シェルに戻る |
| OS のコードや、プログラム自身のコード・文字列リテラル・`const` を書き換える | 同じ（読み出し専用） |
| 壊れた関数ポインタでデータの番地に飛ぶ | 同じ（ヒープ・スタック・変数は実行禁止） |
| スタックがあふれる | 同じ（スタックの下の無効なページ） |
| 大域変数の前後にはみ出す、でたらめな番地を触る | 無効なページに当たれば同じ（プログラムの変数の前後と、使っていないメモリの大部分は無効） |
| `free` を忘れる、ファイルを閉じ忘れる | プログラムが終わると、OS がまとめて片付ける |
| サービスが止まる、落ちる | そのサービスだけを止める |
| OS ごと固まる | ウォッチドッグが再起動し、直前の記録を `/var/log/dmesg.crash` に残す |

守れないもの: まちがった番地への書き込みが、OS のデータなど使っているメモリに当たると、止まらずに壊れることがあります。となりの変数や、`malloc` した別の領域へのはみ出しも見つけません。番地をばらばらにする仕組み（ASLR）も、ユーザーごとの権限もありません。アプリを OS から隔てる特権の分離（EL0）は、OS をただの関数として呼び、ハードウェアに直接触れるようにするため、わざと使っていません。

### ネットワーク

| 入口 | 守り |
|---|---|
| USB | つないだ PC を信用する。ssh・telnet・HTTP はパスワードなし（postty だけは要る） |
| Wi-Fi | パスワードか鍵が要る。**`passwd` も鍵の登録もしていなければ、だれも入れない**。続けて 5 回まちがえると、しばらく断る |
| LAN の外から | IPv6 で届いた接続は受けない。IPv4 はルーターに任せる |

- **暗号化**: ssh・sftp・scp は暗号化します。telnet・HTTP・postty は**しません**。Wi-Fi では ssh をおすすめします。
- **https**: `curl` は、相手の証明書を確かめます。
- **パスワード**: Monocs に入るパスワードは、そのままではなくハッシュ（MD5）で保存します。Wi-Fi のパスワードは `/etc/wpa_supplicant.conf` にそのまま入っています。SD カードの中身は暗号化されないので、カードの扱いに気を付けてください。
- 自分のプログラムが開いたポートには、パスワードは付きません。
- ssh のサーバーは自作で、専門家の検査は受けていません。

**おすすめの使い方**: 家や研究室のネットワークの中で使い、信頼できるプログラムだけを動かす。ルーターでポートを開けてインターネットに直接出さない。

## 自分で作る

Linux の機械で作ります（確かめているのは Raspberry Pi 5 の Raspberry Pi OS 64 ビット）。

```sh
git clone --recursive https://github.com/wildflare/monocs
cd monocs
sudo apt install build-essential gdb qemu-system-arm qemu-user picocom \
    mtools dosfstools fdisk meson ninja-build autoconf automake libtool bison flex
```

| コマンド | すること |
|---|---|
| `make` | カーネル `build/kslim/kernel8.img` を作る |
| `make qemu` | QEMU（raspi3b）で試す |
| `make sdimage` | SD カードのイメージ `build/sdcard.img` を作る（Raspberry Pi のファームウェアを `/boot/firmware` から写す） |
| `make install-mdv` | `mdv` を Linux 用に作り、`~/.local/bin` に入れる |
| `make mdv-pack` | `mdv` だけを Linux・Windows（MSYS2）で作れるフォルダと zip を `build/` に作る |

x86 の PC では `make CROSS_COMPILE=aarch64-linux-gnu-` で作れるはずですが、まだ試していません。

配布と同じイメージ（mi・fd・postty・nano・MicroPython 入り）は `make sdimage-release` です。前の 3 つは別のリポジトリなので、clone して `MI_SRC=miniedit の場所 FD_SRC=filedeck の場所 POSTTY_SRC=postty の場所` を前に付けます。

## 文書

| 文書 | 中身 |
|---|---|
| [docs/manual/](docs/manual/README.md) | リファレンスマニュアル。まずここから（英語版は [docs/en/manual](docs/en/manual/README.md)） |
| [docs/tutorial/](docs/tutorial/README.md) | 入門（はじめての C から LED・センサー・コア・GPU まで。英語版は [docs/en/tutorial](docs/en/tutorial/README.md)） |
| [docs/programming-guide.md](docs/programming-guide.md) | プログラムを書くための手引き（英語版は [docs/en/programming-guide.md](docs/en/programming-guide.md)） |
| [docs/micropython.md](docs/micropython.md) | MicroPython で動かす（英語版は [docs/en/micropython.md](docs/en/micropython.md)） |
| [docs/doom.md](docs/doom.md) | ssh の端末で DOOM を遊ぶ（英語版は [docs/en/doom.md](docs/en/doom.md)） |
| [docs/quake.md](docs/quake.md) | ssh の端末で Quake を遊ぶ（英語版は [docs/en/quake.md](docs/en/quake.md)） |
| [docs/qpu.md](docs/qpu.md) | GPU の手引き（英語版は [docs/en/qpu.md](docs/en/qpu.md)） |
| [docs/timing.md](docs/timing.md) | 起きる時刻の精度を Linux と比べた結果（英語版は [docs/en/timing.md](docs/en/timing.md)） |
| [docs/resume.md](docs/resume.md) | 開発を再開するときの手引き |
| [CLAUDE.md](CLAUDE.md) | 開発の経緯・測った数字・不具合の記録 |

## ライセンス

Monocs 自身は [MIT ライセンス](LICENSE)です（Copyright (c) 2026 asamizu）。ほかのプロジェクトから来たもの（slimcc、picolibc、FatFs、lwIP、BearSSL など）はそれぞれのライセンスに従います。一覧は [THIRD_PARTY.ja.md](THIRD_PARTY.ja.md) にあります。

作者: asamizu（GitHub [wildflare](https://github.com/wildflare)）。Anthropic の Claude と一緒に作っています。
