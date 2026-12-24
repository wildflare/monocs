# GPU（QPU）で計算する

日本語 | [English](en/qpu.md)

Zero 2 W の GPU（VideoCore IV）には、QPU という計算用のプロセッサが 12 個あります。1 個の QPU は 1 命令で 16 個の値をまとめて計算します（16 要素の SIMD）。Monocs では、C のループに OpenMP の `#pragma omp target` を付けて GPU に任せるか、QPU のアセンブリを書いて C のプログラムから動かします（2026-12-04）。

**アセンブリで書く関数（monocs_qpu.h）は Zero 2 W のための関数です。** Monocs の約束（C の規格と約束した関数だけを使ったコードは、ほかのハードウェアでもそのまま動く）の外にあります。QPU はこの GPU にしかありません。

## 何に向くか

実機（Zero 2 W、1000MHz）で測った数字です。

| 計算 | QPU 12 個 | ARM 1 コア（slimcc） |
|---|---|---|
| マンデルブロ集合 640×480、最大 256 回（`samples/qpu_mandel.c`） | 23 ms | 483 ms（約 21 倍） |
| float の配列 78 万個に `x * 2 + 1`（`samples/qpu_vec.c`） | 11 ms | 10 ms |

- **向く**: 値ごとの計算が多く、メモリの読み書きが少ないもの（繰り返しの多い計算、画像の 1 画素ごとの計算、多くの値の同じ式）。
- **向かない**: 読んで少し計算して書くだけのもの。メモリの速さで決まり、ARM と変わりません。
- QPU の float は ARM と丸めが少し違います。マンデルブロ集合の例では、境界の 0.6% の画素で繰り返しの数が違いました。

## OpenMP の target で使う（アセンブリを書かずに）

C のループに `#pragma omp target teams distribute parallel for`（`-fopenmp`）を付けると、コンパイラがそのループの GPU の機械語も作り、実行のときに Monocs が GPU と CPU のどちらで動かすかを決めます（2026-12-04）。同じソースは、ほかのハードウェア・Linux の GCC でも（CPU で）そのまま動きます。

```c
#pragma omp target teams distribute parallel for
for (int i = 0; i < n; i++) {
    float t = x[i];
    y[i] = ((t * 0.1f + 0.2f) * t + 0.3f) * t * t - t;
}
```

- GPU に出せる形: `for (int i = LB; i < UB; i++)`。`collapse(2)` なら `for (int y = …) for (int x = 0; x < W; x++)` の 2 重のループ（画像の 1 画素ごとの計算。16 の要素は行をまたいで x を並べます）。
  - 本体: 宣言・代入・複合代入・`++`・`--`・`if`・`else`・`for`・`while`・`do`・`break`・`continue`。要素ごとに回数の違うループも書けます（回っている要素がなくなるまで回ります）。
  - 読み書き: 外の配列・ポインタの `P[i]`・`P[i + c]`（`collapse(2)` なら `P[y * W + x]`）。要素は 4 バイトの float・int・unsigned。c は定数か外の int の変数です。外の変数は読むだけ（`reduction`・`private` の変数は書けます）。
  - ばらばらの番地の読み書き（`P[k[i]]`、`P[n - 1 - i]`、`P[i * 7919 % n] = v` など）もできます。読み出しは GPU の TMU で 16 個をまとめて読み、書き込みは要素ごとに 1 語ずつ DMA で書きます（遅いので、計算の多いループでないと CPU が選ばれます）。P がポインタなら、範囲を `map(to: P[0:n])`（書くなら `map(tofrom: P[0:n])`）で書きます（GPU に渡す前後に、その範囲の ARM のキャッシュを書き出すため。OpenMP でも GPU に渡す範囲は map で書く決まり）。
  - 計算: float の + - * / と単項の -、`sqrtf`・`fabsf`・`fminf`・`fmaxf`、int・unsigned の + - * / % & | ^ ~ << >>、int ↔ float、比較、`!`・`&&`・`||`、`?:`。float の / と `sqrtf` は SFU（1/x・1/√x の近い値）を Newton 法と残りで直したもので、実機で / は 2 ulp まで、`sqrtf` は 1 ulp まで（0 で割ると NaN。C は inf）。int の * は 24 ビットの掛け算を 3 回、/ と % は float で商を見積もってから整数で直すもので、C と同じ答えです（実機で 1,680 万回の割り算を CPU と比べて全部同じ）。
  - `reduction`（+ * min max & | ^。* は float だけ、& | ^ は int だけ）と `private`。
  - int・unsigned と float の変換は C と同じ丸めです（QPU の変換の命令は 0 の方向へ切り捨てるので、整数のうちに丸めてから変換します。ループの変数は 2^24 より小さいことをランタイムが確かめて、そのまま変換します）。
  - ばらばらの番地への書き込みは、16 個の番地が 4 バイトずつ続いて上がっていれば 1 回の DMA で書きます。
  - まだ CPU で動くもの: ほかの関数の呼び出し、`switch`、`firstprivate`、3 重以上の `collapse`。
- 16 で割り切れない残りは CPU が受け持ちます。
- 読むだけの配列と書く配列（`map` の範囲）が重なっていれば CPU で動きます（GPU の読み出しのキャッシュは、同じ実行の中の書き込みを見ないため）。
- 選び方: 繰り返しが 8192 より少ないか、配列の読み書き 1 回あたりの演算が 2 個より少なければ CPU（下の表のとおり、GPU はメモリの読み書きの速さで時間が決まるため）。本体にループがあれば、計算が多いとみなします。
- 環境変数: `OMP_TARGET_OFFLOAD=DISABLED`（いつも CPU）、`MANDATORY`（形が合えばいつも GPU。合わなければ止まる）、`MONOCS_OMP_REPORT=1`（どちらで動いたか・CPU にした理由を標準エラーに）。

| 2^20 個の float（読み 1・書き 1） | GPU | CPU 3 コア | 自動で選ぶもの |
|---|---|---|---|
| `x * 2 + 1`（演算 2） | 約 6 ms | 5.7 ms | CPU |
| 3 次の多項式（演算 7） | 6.1 ms | 11.6 ms | GPU |
| 多項式 2 つ（演算 28） | 6.2 ms | 42.3 ms | GPU |

GPU の読み書きの速さ（実機、2^22 個の float）: 読むだけ 1.8 GB/s、書くだけ 0.66 GB/s、読み 1・書き 1 で 1.3 GB/s。コンパイラは、読むだけの配列を TMU で読み、次の 16 個の分を先に頼んでおきます。書くだけの配列は VPM に 2〜4 塊ためて 1 回の DMA で書き出し、書き出しの終わりは次に書くときまで待ちません（2026-12-04 の改良の前は、読み・書きとも 16 個ずつの DMA を毎回待ち、どの例も GPU 17〜19 ms でした）。

C で書いたマンデルブロ集合（`samples/omp_mandel.c`。640×480、最大 256 回、`collapse(2)`）は GPU 23.6 ms、CPU 3 コア 338 ms（14.3 倍）で、アセンブリで書いた `samples/qpu_mandel.c`（23 ms）とほぼ同じです。コンパイラは次のことをします。
- 同じ計算（変数と定数の + - *）がループの中に 2 回以上出れば、1 回だけ計算して使い回す（ループの条件の `zx * zx` を本体でも使う、など）。
- 命令を並べ直し、add の側と mul の側の演算を 1 つの命令にまとめる。そのために、近くで一緒に読むレジスタを A と B の regfile に分けて置く。
- ループの戻りの分岐の後ろの 3 命令（分岐の前に必ず動く）に、ループの先頭の命令を写す。

GPU の float は正しく丸めません（1 回の演算で約 1 ulp。実機で測った）。target を付けることが「答えが少し違ってもよい」という印です。試験は `tools/test/openmp/target.c`（実機で `./target gpu`、速さは `./target bench`）。しくみは `cc/qpu_*.c`（ループの本体を QPU のアセンブリにし、コンパイルの時点で機械語にする）と `os/libc/omp_target.c` の `__monocs_omp_target`。

## 使い方（アセンブリで書く）

```c
#include <monocs_qpu.h>          // run -lqpu prog.c、cc -lqpu …

int n = qpu_open();              // 電源を入れる。QPU の数（12）。-1 は使えない（ほかのプログラムが使っている、QEMU など）
QpuProgram *p = qpu_assemble(src);         // アセンブリを組み立てる。失敗は NULL と qpu_error()（"line 3: ..."）
float *buf = qpu_alloc(16 * sizeof(float));   // GPU と共有するメモリ
uint32_t unif[2] = { qpu_bus(buf), qpu_float(1.5f) };   // ユニフォーム: QPU が unif で順に読む値
qpu_execute(p, 1, unif, 2, 1000);          // QPU 1 個で動かし、終わるまで待つ（最大 1000 ms）
qpu_close();
```

- `qpu_execute(p, nqpu, uniforms, nunif, timeout_ms)` は、nqpu 個の QPU で同じプログラムを動かします。q 番目の QPU は `uniforms[q * nunif]` から nunif 個を読みます。
- GPU に渡す番地は `qpu_bus(ポインタ)`、float の値は `qpu_float(f)` でユニフォームに入れます。
- `qpu_alloc` のメモリは、`qpu_execute` の前後で ARM のキャッシュと合わせます。ふつうの `malloc` のメモリは GPU に渡せません。
- 同時に使えるのは 1 つのプログラムだけです。プログラムが終わると（Ctrl-C でも）電源を切り、動いたままの QPU も止まります。
- アセンブリはファイルからも読めます: `qpu_assemble_file("prog.qasm")`。

## アセンブリの書き方

1 行に 1 つの命令です。`#` か `//` から後は注釈、`名前:` はラベルです。全体の一覧は `/usr/lib/qpu/monocs_qpu.h` の冒頭にあります。

```
mov ra0, unif                  # ユニフォームを 1 つ読む
mov r1, elem_num               # 要素の番号 0..15
itof r1, r1                    # 整数 → float
fmul r0, r1, ra3 ; mov rb2, 1  # add の側と mul の側を ; で並べる（1 命令で 2 つ）
fsub.setf -, r2, 4.0           # 結果を捨て、印（Z・N・C）だけ更新
fadd.ifn ra9, r0, ra8          # 印 N が立っている要素だけ書く
ldi r2, 0x80904000             # 32 ビットの値（小さな即値に入らないとき）
sub.setf ra12, ra12, 1
brr.anynz -, loop              # どれかの要素が 0 でなければ loop へ（後ろの 3 命令は必ず実行される）
nop
nop
nop
nop ; thrend                   # 終わり（その後に nop を 2 つ）
nop
nop
```

- **レジスタ**: アキュムレーター `r0`〜`r5`（r4 は読むだけ、SFU・TMU の結果）と、regfile `ra0`〜`ra31`・`rb0`〜`rb31`。各 QPU が別々に持ちます。
- **1 命令の決まり**: regfile は A（ra）から 1 つ、B（rb）から 1 つまでしか読めません（同じものは何度でも）。小さな即値は B の枠を使います。前の命令が書いた ra・rb は、すぐ次の命令では読めません。どちらもアセンブラが誤りにします。
- **小さな即値**: 整数 -16..15、float は 1.0 2.0 4.0 … 128.0 と 1/256 … 0.5。float の演算には `1.0` のように小数点を付けて書きます（`1` は整数の 1 のビット）。それ以外は `ldi`。
- **条件**: `.ifz .ifnz .ifn .ifnn .ifc .ifnc`。分岐の条件は 16 要素全体について `.allz .anyz .allnz .anynz .alln .anyn .allnn .anynn .allc .anyc .allnc .anync`。
- **メモリの読み書き**は VPM（GPU の中の 12KB のメモリ）と DMA を通します。決まった手順なので、`samples/qpu_vec.c` を写して使うのが早道です。
  - 読む: `vr_setup` に DMA の読み込みの設定、`vr_addr` に番地、`vr_wait` を読んで待つ。次に `vr_setup` に VPM の読み出しの設定をして（3 命令以上あけて）`vpm` を読む。
  - 書く: `vw_setup` に VPM の書き込みの設定をして `vpm` に書く。次に `vw_setup` に DMA の書き出しの設定、`vw_addr` に番地、`vw_wait` を読んで待つ。
  - VPM の行は QPU ごとに分けます（`qpu_num` を行の番号にする）。
- **SFU**（1/x、1/√x、2^x、log2）: `sfu_recip` などに書くと、2 命令後に `r4` に結果が出ます。
- **回す**: `v8min r1, r0, r0 ; rot 3` のように mul の側の結果を回せます（要素 0 が要素 3 へ。`rot r5` は r5 の要素 0 の値で）。mul の入力は r0〜r3 だけです。DMA は番地を要素 0 からしか取らないので、要素ごとに違う番地へ書くときに使います。
- **整数の掛け算** `mul24` は、下 24 ビットどうしの積の下 32 ビットです。シフトは下の 5 ビットだけを見ます（`shl r1, r1, -16` は 16 ずらす）。どちらも実機で確かめました。

詳しい命令の形式は、Broadcom の「VideoCore IV 3D Architecture Reference Guide」（VideoCoreIV-AG100-R、2013）にあります。

## しくみ

- 電源はメールボックスのタグ 0x30012 で入れます（raspberrypi/userland の hello_fft の mailbox.c による。ファームウェアの公式の一覧にはない）。
- 実行は V3D のレジスタ（0x3FC00000）から直接行います: SRQUL・SRQUA・SRQPC に QPU ごとの要求を入れ、SRQCS の「終わった数」を待ちます（hello_fft の gpu_fft_base_exec_direct と同じ手順）。OS の関数 `monocs_qpu_open`・`close`・`execute`（os/board/rpi3/qpu.c）。
- メモリは ARM の RAM をそのまま使います。GPU からの番地はキャッシュを通らない別名（物理アドレス | 0xC0000000）です。
- アセンブラ（`lib/qpu/qpu_asm.c`・`qpu_asm_opnd.c`）は Monocs の中で動く C で、Linux でも試せます（`sh tools/qpu/test.sh`）。
- 確かめるのは `samples/qpu_vec.c`・`qpu_mandel.c` と OpenMP の target の試験（`tools/test/openmp/target.c`）です（シェルの `qputest` は 2026-12-15 に消しました。docs/simplify.md）。
