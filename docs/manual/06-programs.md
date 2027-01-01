# 6. プログラムを作って動かす

日本語 | [English](../en/manual/06-programs.md)

C のソースのまま動かします。2 回目からはキャッシュを使うので、すぐ始まります。大きなアプリは、初回のコンパイルに時間がかかります（`nano` で約 13 秒。進み具合が出ます）。

```c
#include <stdio.h>

int main(void)
{
    printf("Hello, Monocs!\n");
}
```

```sh
mkdir -p /root/work; cd /root/work
nano hello.c
run hello.c
```

## 動かし方

| やり方 | 使うとき |
|---|---|
| `run FILE.c [引数]`・`run DIR` | すぐ試す |
| `/root/apps/名前.c` か `/root/apps/名前/` に置く | 自分のコマンドにする（名前だけで動く） |
| `make`、その後 `./prog` | Linux の Makefile のあるソース |
| `cc -o prog a.c b.c` | 実行ファイルを作る（ソースを直したら作り直す） |

| `run` のオプション | 意味 |
|---|---|
| `-l名前` | ライブラリを使う |
| `-w` | 保存するたびに動かし直す |
| `-n` | 動かさずに、コンパイルだけしておく（次からすぐ始まる） |
| `-g` | 落ちたときに変数の値も出す |
| `-d` | デバッガー |
| `-fopenmp`・`-std=c17`・`-D`・`-I` | GCC と同じ |

フォルダのプログラムは、オプションを `compile_flags.txt` に 1 行に 1 つ、除くファイルを `.runignore` に書けます。

## 知っておくこと

- 既定は C23（gnu23）。コンパイルのエラーは GCC と同じ形で、最初の 1 つで止まる。
- `fork`・`exec` はない。`system()`・`popen()` は使える。
- 終わると、開いたファイルと確保したメモリは OS が片付ける。
- `-l` を付け忘れると、エラーの下に「add -lgpio」のように案内が出る。

## 誤りを直す・速さの理由を知る

```sh
cfix hello.c                     # ; や ) の忘れ、名前の打ちまちがい、#include の忘れを直す
run -n -fopt-info-all hello.c    # どのループが速い形になったか、ならなかった理由
optcheck hello.c                 # 最適化ありとなしで、結果が同じか
```

- `cfix` は、直した所を 1 つずつ出し、元のファイルを `hello.c.orig` に残す。`-n` なら何をするかだけを出す。
- `optcheck` で結果が違うときは、たいていプログラムの誤り（初期化していない変数、配列の外など）。プログラムは何度か動く。

## ライブラリ

| 名前 | 中身 |
|---|---|
| `-lgpio` `-li2c` `-lspi` `-lsoftuart` `-lpwm` | 電子工作（[第 9 章](09-hardware.md)） |
| `-lqpu` | GPU |
| `-lncursesw` | 端末の画面（ncurses） |
| `-lcurl` `-lnghttp2` `-lmbedtls` `-ltls` | HTTP・TLS |
| `-liconv` | 文字コードの変換（SJIS・EUC-JP など） |
| `-lz` `-llzma` `-lzstd` `-linflate` | 圧縮・展開 |
| `-levent` `-lpcap` | libevent、libpcap |
| `-lmd4c` `-lstb_image` | マークダウン、画像の読み込み |
| `-lraylib` | 絵・3D・ゲーム（下） |

自分のライブラリは、`/usr/lib/名前/` に .c と .h を置くだけです。

## 絵と 3D（raylib）

本物の raylib 6.2 が、ssh でつないだ端末の中に絵を出します。関数は [raylib の一覧](https://www.raylib.com/cheatsheet/cheatsheet.html) のとおりです。

```c
#include "raylib.h"

int main(void)
{
    InitWindow(640, 400, "hello");
    SetTargetFPS(60);
    while (!WindowShouldClose()) {
        BeginDrawing();
        ClearBackground(DARKBLUE);
        DrawText("Hello!", 200, 170, 48, RAYWHITE);
        DrawCircleV(GetMousePosition(), 20, GOLD);
        EndDrawing();
    }
    CloseWindow();
}
```

```sh
run -lraylib hello.c
run -lraylib /usr/share/samples/raylib/bricks.c     # ほかに block（音の出るブロック崩し）・cube（3D）・paint（マウス）・hello
```

- きれいに出るのは Sixel の出る端末（Windows Terminal など）。ほかは文字の色で粗く出る。
- 終わるのは ESC か Ctrl-C。
- 音・シェーダー・ゲームパッドは使えない。

## デバッガー（run -d）

gdb と同じ名前のコマンドです。

| コマンド | 意味 |
|---|---|
| `b 関数`・`b FILE:行` | 止める所を決める |
| `r`・`c` | 始める・続ける |
| `n`・`s`・`fin` | 次の行・中に入る・関数から戻る |
| `p 式`・`i lo` | 値・局所変数 |
| `bt`・`l`・`q` | 呼び出し元・ソース・終わる |

止まるのはコア 0（main）だけです。

## 複数のコア

pthread と OpenMP（`-fopenmp`）が Linux と同じに使えます。スレッドは空いたコアを 1 つずつ使い、足りない分は交代で動きます。例は `/usr/share/samples/primes_*.c`。

## Linux のソフト

ソースと Makefile を `/root/apps/名前/` に置いて `make` し、名前で動かします。Lua（`make posix`）、SQLite、vim、QuickJS などが動いています。`mi`（エディタ）・`nano`・`fd`（ファイルマネージャー）・`micropython`（[MicroPython で動かす](../micropython.md)）は Release のイメージに入っています。

## キャッシュ

ソース・ヘッダー・オプションが変わった分だけ、自動でコンパイルし直します。おかしいときは `cache clear 名前`。

もっと詳しくは [プログラミングの手引き](../programming-guide.md)。
