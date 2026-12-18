# 8. GPU で計算する

日本語 | [English](../en/tutorial/08-gpu.md)

Zero 2 W には、CPU のほかに GPU（VideoCore IV）があります。GPU の中には、小さな計算の部品（QPU）が 12 個あり、それぞれが 16 個の数を一度に計算します。この章では、C の for に 1 行足して、計算を GPU に任せます。

部品: なし。

## 8.1 マンデルブロ集合

`mandel.c` は、マンデルブロ集合の 640×480 の画像を計算します。画素ごとに、点 c から始めて「z = z × z + c」を繰り返し、2 より遠くへ行くまでの回数を数えます（最大 256 回）。画素どうしは関係なく計算できるので、たくさんの計算の部品に分けやすい計算です。

```c
#pragma omp target teams distribute parallel for collapse(2) map(from : out[0 : W * H])
for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
        float cx = x0 + (float)x * dx, cy = y0 + (float)y * dy;
        float zx = 0.0f, zy = 0.0f;
        int n = 0;
        while (n < MAXIT && zx * zx + zy * zy < 4.0f) {
            float t = zx * zx - zy * zy + cx;
            zy = 2.0f * zx * zy + cy;
            zx = t;
            n++;
        }
        out[y * W + x] = n;
    }
```

7 章と同じく `-fopenmp` を付けて動かします。

```
/root/tut> run -fopenmp mandel.c
                                                   .
                                                   ....
                                                ++.+#+++
                                               ..+#####..
                                        .+++.+#############...+.+.
                                      ...#####################+..
                       ...   ..     ..+#########################+++
                        ..#######+...############################+.
                    +...+###########+############################.
      ########################################################..
...
640x480: 23.6 ms
wrote mandel.pgm
```

同じプログラムを、GPU を使わないように（`OMP_TARGET_OFFLOAD=DISABLED`）、また `-fopenmp` なしで動かすと、こうなります。

| 動かし方 | 時間 |
|---|---|
| GPU（QPU 12 個） | 23.6 ms |
| CPU 3 コア（`OMP_TARGET_OFFLOAD=DISABLED run -fopenmp mandel.c`） | 338 ms |
| CPU 1 コア（`run mandel.c`） | 499 ms |

GPU は CPU 3 コアの 14 倍速く計算しました。

`mandel.pgm` は白黒の画像のファイルです。0 章の sshfs で PC から開くと、おなじみの形が見えます。

## 8.2 #pragma omp target

- `#pragma omp target` は「この計算を、CPU の外の計算の装置（デバイス）で動かしてよい」という印です。OpenMP の決まりで、GCC・clang でも同じ書き方です。
- `teams distribute parallel for` は、繰り返しを分けて同時に動かす、という意味です。`collapse(2)` で、y と x の 2 重の for をまとめて分けます。
- `map(from : out[0 : W * H])` は「デバイスが out の 0 番目から W × H 個を書くので、終わったら持ち帰る」という意味です。読むだけの配列は `map(to : …)` です。

GPU を使うかどうかは、Monocs が決めます。繰り返しの数が少ない（8192 回より少ない。collapse で 2 重のときは内側も掛けた数）、計算に比べて読み書きが多い、GPU で動かせない書き方がある、のどれかなら CPU（3 コア）で動かします。どちらで動いたかは、環境変数 `MONOCS_OMP_REPORT=1` で出ます。

```
/root/tut> MONOCS_OMP_REPORT=1 run -fopenmp mandel.c
omp target mandel.c:16: GPU 480 of 480 iterations on 12 QPUs (23.611 ms)
...
```

GPU は使わないように、と決めたいときは `OMP_TARGET_OFFLOAD=DISABLED` です。

## 8.3 GPU で動かせるもの

GPU で動かせるのは、ループの中で次のものだけを使うときです。

- `int`・`unsigned`・`float` の計算（`+ - * / %`、比べる、ビットの演算）、`sqrtf`・`fabsf`・`fminf`・`fmaxf`
- `if`・`?:`・`for`・`while`・`break`・`continue`
- 配列の読み書き、外の変数を読む、`reduction`（合計など）

`double`、関数の呼び出し（上のもの以外）、`printf` などがあると、CPU で動きます（エラーにはなりません）。

気をつけること: GPU の `float` は、CPU と丸め方が少しだけ違います（1 回の計算で最後の桁が 1 つずれることがある）。マンデルブロ集合では、境界の 0.3% ぐらいの画素で、回数が CPU と違います。きっちり同じ値が要る計算は、CPU で動かしてください。

## 8.4 やってみよう

- `MAXIT` を 1024 にして、GPU と CPU の時間を比べましょう。
- 中心と幅を変えて、境界の一部を拡大してみましょう（`x0`・`y0`・`dx`・`dy`。たとえば x0 = -0.75、y0 = 0.1、幅 0.05）。
- 白黒でなく、回数に色を付けた画像にしてみましょう（PGM の代わりに PPM: `P6`、1 画素 3 バイト）。

## まとめ

- `#pragma omp target …` を付けた for は、Monocs が GPU か CPU かを選んで動かす（`-fopenmp`）。
- GPU に向くのは、同じ計算をたくさんの点で別々にするもの。`float` と `int` の計算、if とループまで。
- どちらで動いたかは `MONOCS_OMP_REPORT=1`。

次は [9. 画面のあるプログラム](09-curses.md) です。
