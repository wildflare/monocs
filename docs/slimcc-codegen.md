# slimcc の出すコードを良くする（続きの手引き）

標準のカーネルは、自作のコンパイラ slimcc-a64 で作った slimcc 版（2026-11-16 から。方針「Monocs の中で完結」）。
GCC 版より遅い分は、slimcc の出すコードを良くして縮める。この文書は、その作業を後から続けるための
手引き（今の位置、測り方、確かめ方、候補、試して見送ったもの）。2026-11 前半の経緯は
`docs/slimcc-history.md`。

コンパイラ自身を速くする方針は `docs/slimcc-compile-speed.md`（2026-11-21）。

**初めて読む人は、先に `docs/slimcc-book.md`**（2026-12-29。テーマごとにまとめた本: 作り・守る決まり・最適化の一覧・A53 のクセ・やめたこと・
不具合の教訓・確かめ方）。この文書は、日付の順の細かい記録。

## 0. 再開するとき（まずここを読む）

**今の状態（2026-12-24）**: 測っているベンチマーク（`tools/slimcc/bench/`。実機で `tools/slimcc/gccbench.sh`）では、GCC -O2
（ベクトル化なし）とほぼ同じか速い（47 まで。48 は小さな memcpy）。作りかけのものはない。残っている候補は `docs/todo.md` の 3。
コードを直すときの流れ:

1. ファイルを探す: 下の 0.1 の表と、`cc/*_int.h` の頭の一覧。
2. 直す前のコンパイラを `cc/slimcc` から別の名前で取っておく。
3. `make -C cc slimcc`。出力を変えないはずの直しなら `sh tools/slimcc/cmp_s.sh`・`cmp_o.sh`、変える直しなら GCC と比べる試験を足す。
4. `make cc-test`、`sh tools/test/verify.sh`（カーネルとセルフホストの一致）、実機で前後の速さ。

下は 2026-11-27 の時点の記録（数字・候補は古い）。

**2026-12-11 の追記**: アプリの速さ（出すコードの良さ）の続きは下の 27 から（誘導変数の強度の削減・`asr w`・`__builtin_bswap` など。実機で blur -28%、nbody・matmul -6%）。アプリの速さは `tools/slimcc/appcount.sh`（Pi 5 の命令の数）と `tools/slimcc/appbench.sh`（実機のサイクル。分岐の多いコードは `-p 4` 以上で置き場所をずらして比べる）で測る。コンパイルの速さの続きは `docs/slimcc-compile-speed.md`。残っている候補は `docs/todo.md` の 3 にもまとめた。下の数字は 2026-11-27 のもの。

### 今の位置

実機（Zero 2 W、1000MHz）のカーネルの中のコンパイラ（`sh tools/slimcc/devbench.sh`、`cc -c -o /dev/null`、3 回の最小）:

| | parse.c | codegen.c |
|---|---|---|
| 2026-11-26（if 変換の前） | 565M | 1,200M |
| 2026-11-27（8b4c519） | 523M | 1,147M |

2026-11-27 の終わり（b16c0e7）の GCC 版との比べ（実機の材料を今日のソースに送り直した後なので、上の表とは比べられない。
GCC 版と交互に 2 回ずつ）:

| | GCC 版 | slimcc 版 | slimcc ÷ GCC |
|---|---|---|---|
| parse.c | 379〜380M | 506M | 1.33 倍（2026-11-16 は 1.49 倍） |
| codegen.c | 893M | 1,148M | 1.29 倍（1.44 倍） |

コンパイラのやり方の直し（20〜23）は GCC 版も同じく速くするので、比の縮み方は slimcc の出すコードの良くなり方より小さく見える。

- 2 世代目の slimcc の .text（verify.sh の最後）: 575,380 → 512,788 バイト。
- Pi 5 の bench.sh: nbody 395ms（GCC -O2 301ms。1.31 倍。差の多くは GCC のベクトル化）、primes 1,026ms（1,005ms。1.02 倍）、
  strhash 407ms（400ms。1.02 倍）、自分のコンパイル 667 → 649ms。
- 2026-11-27 に入れたもの（下の 9〜16）: 引数の定数を x0〜x7 に直接、tbz・tbnz、ccmp・cset、呼び出しのある関数でも
  x0〜x7 を値に（いちばん効いた。3〜4%）、退避の stp・ldp、memcpy のある関数でも x0〜x5、定数の計算の直し。
  どれも main にコミット済み（GitHub には未 push）。実機は 8b4c519 のカーネルで動いている。

### いちばん確かな探し方（14）

同じ仕事を GCC 版と slimcc 版のカーネルで動かし、関数ごとの命令の数を比べる。差の大きい関数の -S を読む。

```sh
make && make kernel-gcc
export NOS_HOST=monocs.local
N="python3 tools/uart/nos.py"
$N cmd ' perf record -e inst -p 20000 -n 400 cc -c -o /dev/null /usr/src/kernel/cc/ir_simplify.c' > slim.txt
$N kernel build/kernel8.img; sleep 25
$N cmd ' perf record -e inst -p 20000 -n 400 cc -c -o /dev/null /usr/src/kernel/cc/ir_simplify.c' > gcc.txt
$N kernel build/kslim/kernel8.img          # 標準に戻す
join <(awk '$3=="kernel"{print $4, $2}' slim.txt | sort) <(awk '$3=="kernel"{print $4, $2}' gcc.txt | sort) |
  awk '{print $2-$3, $2, $3, $1}' | sort -rn | head -30
```

- `-p 10000` だと slimcc 版は記録があふれる（65,536 個）。`-p 20000` で 3.5 万個ほど。
- 関数の -S: `cc/slimcc-monocs -std=c23 -nostdinc -isystem cc/slimcc_headers/include -isystem build/picolibc-install/include -Icc -DSLIMCC_LIBRARY -S -o - cc/FILE.c`
  （`make -C cc slimcc-monocs` で作り直してから）。
- 命令の種類ごとに GCC と数を比べるのは、GCC のインライン展開の差が混ざるので、手がかり程度。
- 2026-11-27 の比べ（8b4c519 の前。GCC 版 24,771、slimcc 版 35,099）で差の大きかったもの: get_entry_h（直した）、
  ir_linear_scan（1,012 対 785）、ir_emit_inst1（431 対 223）、ir_mem2reg（711 対 505）、ir_alloc_nz・zone_malloc（確保）、
  ir_mark_low32、new_token、vfprintf（long double のため今までのコード生成）。

### 次の候補（効きそうな順）

1. （済み、2026-11-27。下の 15・16）**switch の表引き**とビットの表。コンパイラ自身への効き目は小さかった（0.4%・0%）。
2. 呼び出しをまたぐ値の退避（12 の「まだ」）、構造体を渡す呼び出しのある関数でも x0〜x7。
3. 小さなもの: csinc（`c ? x + 1 : x`）、範囲の確かめ（`x >= A && x < B` を sub と符号なしの比べ 1 つに）、
   論理即値（`and x, x, #0xff` を定数を作らずに）、`x & mask`（2^k でない）の `tst`、合流の写しの定数（`movz` + `mov`、
   約 9 万命令で 160 か所）、末尾の呼び出し（707 関数のうち 216 か所。perf の -g・落ちたときの呼び出し元が 1 つ減る）。

### 2026-11-27 に学んだこと（同じことでつまずかない）

- 新しい命令を出すようにしたら、内蔵アセンブラのかけらの道（cc/asm_frag.c の frag_insn）でも直接組み立てる。
  でないと文字列の道を通り、命令が減ってもコンパイラが遅くなる（tbz・ccmp で 0.5% 遅くなった）。cmp_o.sh で .o が同じか確かめる。
- 命令が減っても実機で遅くなることがある: ループの反転を広げたもの（命令 +0.8%・1.5〜2% 遅い。戻した）、ccmp
  （命令・分岐・読み違いは減ったが命令キャッシュのミスが増えた）。必ず前後のカーネルを交互に測る。命令の数・分岐・
  キャッシュは `perf -e inst,br,br-miss,l1i-miss cc -c -o /dev/null ...`。
- GCC と比べる試験に未定義動作（符号つきのあふれ）を入れない。GCC の -O0・-O2・-fwrapv で出力が同じか、
  `gcc -fsanitize=undefined` で確かめる（run.sh は `gcc -w`（-O0）と比べる）。
- `git stash` で前のコンパイラと比べた後は、作り直しが漏れることがある（古いコンパイラの結果で「誤り」に見えた）。
  `touch cc/*.c` してから `make -C cc slimcc slimcc-monocs`。
- verify.sh はコンパイラを作り直すので、流している間に cc/ を書き換えない（直しは別のファイルに用意しておく）。
- 実機は Wi-Fi だけ（NOS_HOST=monocs.local）。前のカーネルは build の外（作業用のフォルダ）に写してから比べる。

## 0.1 ターゲットに依存するところ（2026-11-27。別の CPU を足すときの手がかり）

ユーザーの「将来違う CPU を使う場合に備えたい」から。今すぐ全部を作り替えず（使わない仕組みを先に作らない）、
(1) 中間表現のコード生成を「ターゲットに依存しない部分」と「AArch64」のファイルに分け、(2) 残る AArch64 の前提を
ここにまとめた。別の CPU を使うと決まったら、その CPU に合わせてここから分けていく。

### ファイルの分け方

2027-01-02 から、**AArch64 のための部分は `cc/a64/`、どの CPU でも使う部分は `cc/` の直下**（ユーザーと合意。仮の移す相手は
RISC-V。移植はしていない）。別の CPU を足すときは、`cc/rv64/` などを隣に作る。

| ファイル | 中身 |
|---|---|
| a64/ir_a64.h・ir_a64.c | **中間表現の最適化が CPU に聞くこと**: 使える命令（IR_HAS_SELECT・CCMP・FMA・VEC・INDEX）、番地に書けるオフセット（ir_addr_ofs_ok）、即値（ir_imm_operand・ir_mul_shape）、レジスタの組と順、呼び出し規約で決まったレジスタ（ir_low_ok・ir_fixed_hints）、レジスタなしで使える定数 |
| a64/ir_rec.c・ir_aop.c・ir_emit*.c・ir_fuse.c | 命令の記録、tbz の書き直し、命令ごとの出力、比較と分岐をまとめる印、フレームの入口と出口 |
| a64/sched_*.c | 命令の並べ替え（Cortex-A53 の模型。tools/perf/a53lat.c で測った値） |
| a64/gen_*.c・gen_a64.h | 今までのコード生成（中間表現で扱えない関数）、レジスタの名前（gen_reg.c）、呼び出し規約の分類（gen_abi.c） |
| a64/asm_*.c・asm_a64.h | 内蔵アセンブラの、命令・オペランドを読む所と、番地を埋める所（asm_fixup.c） |
| a64/ld_reloc.c・memlink_reloc.c・elf_reloc.h | リンカ（カーネル用・メモリの中）のリロケーション、範囲外の分岐の中継、ELF の機種の番号 |
| a64/target.h・target.c | 予定義マクロ（`__aarch64__` など）、va_list の形、ビットフィールドの境界 |
| cc/ir_*.c | 中間表現を作る・最適化・割り当て（下の「残る前提」はある）。一覧は ir_int.h の頭 |
| cc/codegen.c・gen_core.c・gen_data.c・gen_debug.c | 出力の全体の流れ、後埋め、データと変数の表 |
| cc/asm_*.c・ld*.c・memlink*.c | アセンブラの指示・マクロ・セクション・ELF、リンカの配置（ld_layout.c はカーネルの linker.ld と同じ）と名前の解決 |
| cc/parse*.c・type*.c・pp_*.c・tok_*.c・omp*.c | 構文解析・型・前処理・OpenMP |
| cc/qpu_*.c | GPU（VideoCore IV）。CPU とは別 |
| cc/rt/ | long double（binary128）と複素数の演算は共通、clear_cache.c は AArch64（dc・ic） |
| cc/platform/ | 動かす先（Linux・Monocs）の名前・パス・GCC の互換マクロ |

確かめ: `tools/test/board_check.sh`（verify.sh の最初。約 3 秒）が、a64/ の外に AArch64 の命令・レジスタ・リロケーションの番号が
ないことを見て、`riscv64-linux-gnu-gcc`（apt の gcc-riscv64-linux-gnu）があれば、OS とコンパイラの共通の部分を読ませる。
IR_HAS_* を全部 0 にした slimcc（`make -f Makefile CFLAGS="-O1 -DIR_HAS_SELECT=0 …" slimcc`）でも、test・gccmatch・bench の
161 本の結果が同じだった（2027-01-02）。

**ファイルの名前（2026-12-22）**: それまでの長いファイルを役割ごとに分けた（出すコードは 1 バイトも変わらない）。この文書の
下の記録と前のコミットに出てくる名前は、今は次のファイルにある: ir.inc → ir_*.c、ir_a64.inc → ir_a64.c・ir_a64.h、
ir_a64_emit.inc → ir_rec.c・ir_aop.c・ir_emit*.c・ir_fuse.c、sched.inc → sched_*.c、omp.inc → omp*.c、omp_qpu.inc → qpu_*.c、
complex.inc → parse_complex.c、codegen.c → codegen.c・gen_*.c、assembler.c → asm_*.c、parse.c → parse*.c、
preprocess.c → preprocess.c・pp_*.c、tokenize.c → tokenize.c・tok_*.c、type.c → type*.c。関数がどこにあるかは `grep -n "^[a-zA-Z].*関数名(" cc/*.c`。
parse.c・codegen.c のサイクルの数字は、分ける前のファイルのもの（今の devbench.sh の数字とは比べられない）。

2026-12-24 に、その後に増えた分をもう一度分けた（出すコードは 1 バイトも変わらない）: ir_simplify.c → ir_cleanup.c（片付け・ブロックを
つなぐ）・ir_range.c（値の範囲・平方根）、ir_loadelim.c → ir_loadpre.c、ir_loop.c → ir_idiom.c（memset・memcpy に）、
ir_gen.c → ir_layout.c（ブロックの並び）、ir_presched.c → ir_hoist.c、ir_vec.c → ir_vec_check.c、
ir_emit_inst.c → ir_emit_int.c・ir_emit_vec.c、sched_ops.c → sched_table.c、parse_eval.c → parse_const.c、
main_opts.c → main_fopt.c、qpu_compile.c → qpu_frame.c、ir_int.h → ir_inst.h・sched_int.h。

2026-11-27 の分け方は、中身を動かしただけ（出すコードは 1 バイトも変わらない。cmp_s.sh・cmp_o.sh で確かめた）。

### ir_*.c に残る前提（ターゲットに聞く形にしていないもの）

- 値の表し方: 整数を 64 ビットのレジスタに型に合わせて拡張して持つ。32 ビットの計算を w レジスタでする印
  （wform・nsw の w の命令・low32・ir_cmp_w・ir_use_low32・ir_nsw_w）。RISC-V（64 ビット）も *W の命令があるので
  近いが、上位ビットの扱い（RISC-V は 32 ビットの結果を符号拡張、AArch64 の w はゼロ拡張）が違う。
- 番地の形・csel・ccmp・積和・ベクトルは、a64/ir_a64.h に聞く形にした（2027-01-02）。残り: 添字を w のまま渡す形
  （ir_index_sxtw の sxtw。IR_HAS_INDEX が 0 なら起きない）、ページと下 12 ビットの番地（ir_fold_lo12。RISC-V にも似た %hi・%lo がある）、
  tbz（ir_tbz_bit）、cset、fsqrt・fabs を前提にした変形。条件の番号（CC_*・cc_name・cc_inverse）は AArch64 の条件の並び。
- スレッドポインタ（IR_TP = tpidr_el0）と TLS の番地（local-exec・initial-exec）。
- フレーム: x29 から下に退避・局所変数・逃がした値（ir_frame・spill・ofs が x29 からの負のオフセット）。
  スタックで渡された引数は x29 + 16 から。インラインアセンブリのある関数は x19・x20 を [x29 - 16] に。
- 呼び出し規約で決まる中間表現の形: 構造体を x0・x1（HFA は v0〜v3）で受け渡す（IR_PARAM_STRUCT・SROA の語・
  IR_X1）、大きな構造体の戻り値の領域 x8、va_arg の手順（ir_va_arg。AAPCS64 の va_list）、引数のレジスタの番号
  （argregs が x0〜x7・v0〜v7）、_Bool の戻り値は下位 8 ビット（rbool）。
- インラインアセンブリのオペランドを x0〜x7・v0〜v7 に置く、アトミック操作（IR_CAS・IR_XCHG）が x0〜x5 を使う。
- 即値の目安が散らばっているところ（LICM の「即値に入る定数は数えない」、ir_alloc の 4096 は別もの）。

### 別の CPU のとき（見込み）

- **同じ AArch64 の別のコア**（Pi 4 の Cortex-A72、Pi 5 の A76 など）: 命令は同じ。要るのは sched_model.c の模型をコアごとに
  選べるようにする（-mcpu。表を測り直す）、使える命令の切り替え（ARMv8.1 の LSE のアトミック命令、ARMv8.2 など）、
  cc/platform と予定義マクロ。if 変換の数（IR_IFCVT_OPS）・展開の大きさなどの目安も、順不同に実行するコアでは測り直す。
- **別の命令セット**（RISC-V・x86-64 など）: cc/a64/ に当たるフォルダ（約 1.2 万行）と、rt/clear_cache.c、platform を新しく作る。
  RISC-V の Linux の約束（lp64d）で今と同じもの: char は符号なし、long double は 128 ビット。違うもの: 名前のない
  ビットフィールドは構造体の境界に効かない（GCC 14 で確かめた。TARGET_UNNAMED_BITFIELD_ALIGN）、va_list はただのポインタ。
 ほかの ir_*.c は、上の「残る前提」をターゲットの記述に聞く形に直してから共有する。
  codegen.c・gen_*.c（今までのコード生成）は中間表現で扱えない関数のためのものなので、新しいターゲットでは、まず中間表現で
  扱えない関数をなくす（long double・va_start のある可変長引数の関数・setjmp）か、そのターゲットの分も作る。
- OS（Monocs）の側の CPU に依存するところ（boot.S・vectors.S・MMU・例外・SMP のスピンテーブル・PMU など）は、この文書の外。

## 1. 今の位置（2026-11-16。今の数字は 0. にある）

実機（Zero 2 W、1000MHz）で、カーネルの中のコンパイラの `cc -c -o /dev/null`（CPU サイクル、3 回の最小。
`sh tools/slimcc/devbench.sh`）:

| | parse.c | codegen.c |
|---|---|---|
| slimcc 版（標準） | 554M | 1059M |
| GCC 版 | 373M | 735M |
| 比（slimcc ÷ GCC） | 1.49 倍 | 1.44 倍 |

この表は、実機の /src が da19952 のソース（`make sdimage-self && nos.py pushdir build/selfsrc /src`）のときのもの。
今後はこれを基準にする。コンパイルするソースが変わると数字も変わる（2026-11-16 の作業中は、朝のままの /src で
slimcc 版 parse.c 655M → 486M、codegen.c 1022M → 764M と測っていた。GCC 版は 411M → 327M、652M → 523M）。

- 実機の上のセルフホストのビルド（3 コア）: slimcc 版の上でカーネル 8 秒・C ライブラリ 43 秒、GCC 版の上で 5.5〜5.9 秒・31〜36 秒。
- Pi 5 のベンチマーク（`cc/test-a64/bench.sh`、verify.sh の最後）: nbody 399ms（GCC -O2 299ms）、primes 1058ms（1007ms）、strhash 416ms（399ms）、自分のコンパイル 629ms。
- 命令あたりのサイクルは両方ほぼ同じ（0.74 前後）。差はほとんど命令の数（slimcc 版が多い）。

測った数字は、比べる前に必ず測り直す（実機の /src の中身、ファームウェア、温度で変わる）。

## 2. 測り方

```sh
make && make kernel-gcc                              # 標準（slimcc 版）と GCC 版
sh tools/slimcc/devbench.sh                          # 標準のカーネルを送って、決まった組のファイル（front・back）を測る
sh tools/slimcc/devbench.sh build/kernel8.img build/kslim/kernel8.img   # 両方（最後に標準が残る）
```

- 前後を比べるときは、同じ /src（`nos.py pushdir build/selfsrc /src` で変わる）で、前のカーネルと交互に測る。
- `clock` の measured が 1000 MHz であること（devbench.sh が表示する）。起動して 1 回目は少し遅い（3 回の最小を使う）。
- どこが重いか（実機）: `nos.py cmd ' perf record -e cycles -n 40 cc -c -o /dev/null /usr/src/kernel/cc/parse_eval.c'`。
  呼び出し元も見るなら `-g`。命令の数は `-e inst`。slimcc 版はインライン展開が少ないので、関数ごとに細かく見える。
- 出したコードを見る: `objdump -d --no-show-raw-insn build/kslim/slimcc/ir_simplify.o | awk '/<関数名>:/,/^$/'`。
  カーネルと同じオプションの -S:
  `cc/slimcc-monocs -std=c23 -nostdinc -isystem cc/slimcc_headers/include -isystem build/picolibc-install/include -Icc -DSLIMCC_LIBRARY -S -o - cc/ir_simplify.c`
  （`make -C cc slimcc-monocs` で作り直してから。make kernel-slimcc は自動で作り直すが、直接使うときは古いことがある）。
  同じ関数を GCC 版の `objdump -d build/kernel.elf` と並べると、何が多いかがわかる。
- Pi 5 は命令を順不同に実行するので、差が小さく見える（分岐やレジスタの退避が隠れる）。判断は実機で。
  Pi 5 で手早く見るなら、2 世代目（slimcc でコンパイルした slimcc）を前後で作って、同じファイルのコンパイル時間を比べる。

## 3. 確かめ方（コードの出し方を変えたら全部）

1. `make cc-test`: test/ の全部、GCC との呼び出し規約、2・3 世代目の一致、
   8b（`cc/test-a64/loop_gen.py`: ループの形 300 個 × 種 4 つを GCC と比べる）、
   8c（`cc/test-a64/gccmatch/*.c`: va_arg・あふれ・別名（alias.c）・文字列リテラル（strlit.c）を GCC と比べる）、
   8d（`cc/test-a64/switch_gen.py`: switch を GCC と比べる）。新しい最適化には、ここに GCC と比べる試験を足す。
2. 出力を変えないはずの変更なら `sh tools/slimcc/cmp_s.sh`（HEAD の slimcc と -S が同じ）と
   `sh tools/slimcc/cmp_o.sh`（かけらの道と文字列の道の .o が同じ）。
3. `sh tools/test/verify.sh`（quick なし）: セルフホストの一致（Monocs の中の slimcc はかけらの道、Linux 上の
   カーネルのビルドは -MMD なので文字列の道。両方の一致を確かめることになる）、gen2、libctest。
4. QEMU の試験（既定は標準の slimcc 版）: `make sdimage` の後に `tools/test/{shell,pthread,openmp,linuxapi}.sh`。
5. 実機: `sh tools/test/hwcheck.sh`（両方のカーネル）。アプリの速さ（primes 44ms・primes_mc 495ms）も見る。
6. 検査付きのコンパイラで、コンパイラ自身の未定義動作を探す: `make -C cc slimcc-san` の後、
   `cc/slimcc-san -S`・`-c` でいろいろなファイルを通す（2026-11-16 に、-S でだけ落ちる誤りをこれで見つけた）。

## 4. 候補（効きそうな順の見込み。どれも測ってから決める）

- **呼び出しのある関数のレジスタ**: 呼び出しをまたぐ値は x19〜x28 に置き、入口と出口で保存・復元する。
  GCC はもっと少ない保存で済ませている関数が多い（実機の perf で、小さな関数の入口・出口が目立つ）。
  逃がす値の選び方（ir_linear_scan の victim）、呼び出しの前後だけ逃がす（区間を分ける）など。
- （済み、2026-11-27。下の 12）**x0 も割り当てる**。
- **浮動小数点の v0〜v7**: 葉に近い関数でも使っていない（整数の x1〜x7 と同じ考え方で足せる）。
- **定数の掛け算**: 2 のべき乗以外（×24 など。構造体の配列の添字）は mul。`add x, x, x, lsl #1` と `lsl` に。
- **ループの番地の計算**: 添字から毎回番地を計算している（誘導変数の強度の削減、ポインタを進める形）、
  ldp・stp にまとめる、後置インクリメントの番地。
- **ループをまたぐ読み出しの除去**: ir_load_elim は戻る辺を引き継がない（ループの外に出せない読み出しは毎回読む）。
- **密集した switch の表引き**: 今は二分探索（ir_switch_tree）。中間表現のブロックは後続が 2 つまでなので、
  表引きには多分岐の命令が要る。
- **末尾の呼び出し**（`bl f; ret` → `b f`）。
- **関数をまたいだ文字列リテラルのまとめ**: 今は同じ関数の中と、関数の外どうしだけ（parse.c の
  string_literal_var。関数の中の文字列はその関数と一緒に出力されるので、またぐには出力の仕組みが要る）。
- （済み、2026-11-21）スタックで渡す引数・`__builtin_alloca`・計算型の goto を中間表現で（下の 5.1）。
- （済み、2026-11-21）逃がした値の番地・逃がす値の選び方・構造体を受け渡しする関数のインライン展開（下の 5.2）。
- （済み、2026-11-21）構造体をレジスタに置く（SROA。下の 5.3）。
- **SROA の広げ方**: HFA（浮動小数点の構造体）・8 の倍数でない構造体・32 バイトより大きい構造体・浮動小数点の
  メンバーを読み書きする場所は、今もメモリ。浮動小数点は、整数のレジスタとの間で写す命令（fmov）が要る。
- **生存区間を分ける**（本当の形）: 5. の「ブロックの中で読み直さない」が効かなかったので、残る逃がした値は、
  ブロックをまたいで 1 回ずつ使うもの。ループの単位で分けても、QuickJS の振り分けのように関数全体が 1 つの
  ループのときは効かない。
- **今までのコード生成のままの関数**: 中間表現で扱えない関数（long double、va_start のある可変長引数の
  関数、setjmp など）。`SLIMCC_IR_WHY=1 make kernel-slimcc` で理由と数がわかる（2026-11-15 に 76 個）。
- コンパイラの中の残り（実機の perf、slimcc 版）: ir_linear_scan・ir_intervals（レジスタの割り当て）、
  名前の表（fnv_hash・get_entry_h）、字句解析（tokenize・new_token・read_ident）、中間表現の各段
  （ir_count_uses・ir_resolve_operands・ir_cleanup・ir_liveness・ir_fingerprint）。どれも 1〜4%。

## 4.1 AArch64 の命令で、まだ使っていないもの（2026-11-22 に cc/ir.inc を調べた）

使っているもの: 番地の形（`[x, #imm]`・`[x, y, lsl #k]`・`[x, w, sxtw #k]`）、w レジスタの 32 ビットの計算、`madd`・`msub`、
`fmadd`・`fnmsub`（GNU の規格のとき）、`cbz`・`cbnz`・`cset`、ずらす命令をまとめた計算、`fsqrt`・`fabs`、A53 向けの並べ替え、葉の関数のフレームの省略。

使っていないもの（効きそうな順の見込み。どれも測ってから決める）:

| 機能 | 中身 | 効きそうな場面 |
|---|---|---|
| ベクトル化（NEON） | 1 命令で 2〜4 個を一度に計算 | 配列・浮動小数点のループ（nbody の GCC との差の大きな理由） |
| 条件付きの選択（`csel`・`csinc`・`csneg`・`ccmp`、`fcsel`） | 分岐せずに条件で値を選ぶ・比べを続ける | `a > b ? a : b`、小さな if。分岐の読み違いが減る。内蔵アセンブラに `fcsel` がない（足す） |
| `ldp`・`stp` のまとめ | 関数の入口・出口だけで使っている。ふつうの並んだ読み書きはまとめていない | 構造体のコピー、並んだ変数（4. の「ループの番地の計算」と同じ候補） |
| 後置・前置の番地の形 | `ldr x0, [x1], #8` | ポインタを進めるループ |
| ビットの取り出し（`ubfx`・`sbfx`・`bfi`・`bfxil`） | 今までのコード生成（codegen.c）だけが使い、中間表現は使っていない | ビットフィールド |
| `tbz`・`tbnz` | 1 ビットを見て飛ぶ | フラグの判定 |
| `clz`・`rbit`・`rev`・`cnt` | 先頭の 0 の数、ビット・バイトを逆に、1 の数 | `__builtin_clz` など。`__builtin_bswap16・32・64` は rev・rev16（2026-12-11。中間表現の IR_BSWAP） |
| `frintm`・`frintp`・`frintz`・`frinta` | `floor`・`ceil`・`trunc`・`round` を命令で | 浮動小数点の丸め |

この CPU にないもの: LSE のアトミック命令（ARMv8.1 から）、暗号の命令（Zero 2 W の Cortex-A53 にはない）。

## 5.1 中間表現で扱うようにしたもの（2026-11-21）

- スタックで渡す引数: 呼ばれる側は、その場所（x29 + 16 + stack_offset）を変数の場所にする（ir_slot_at。SSA の
  変数なら入口で読む。フレームは省かない: ir_stk_params）。呼ぶ側は呼ぶ直前に sp を下げて [sp + オフセット] に
  書き、戻ったら上げる（IR_CALL の stkargs。argregs が負ならスタック）。
- `__builtin_alloca`（IR_ALLOCA。codegen.c の builtin_alloca と同じ命令。VLA は今までどおり）。sp は出口で x29
  から戻る。alloca のある関数はインライン展開しない。
- 計算型の goto（IR_INDBR・IR_LABELADDR）: goto *p を 1 つの振り分けのブロックに集め、後続はラベルごとの入口の
  ブロック（.L.jmp.N を出してラベルへ飛ぶ）。ラベルの番号は name_labels（関数の中の静的な表の &&label も同じ番号）。
  ブロックの後続は配列（succ。ふつうは succ_buf の 2 つ）。
- 効果: QuickJS（Pi 5、-g なし）fib(27) 173 → 143ms、100 万回のループ 302 → 236ms。実機 1028 → 1001ms、
  1753 → 1517ms（逃がした値の 2 命令が残る。上の候補）。カーネルの中の今までのコード生成の関数 76 → 55 個。
- 気をつけること: slimcc は `-g` のとき中間表現を使わない（ir_gen_fn の opt_g）。Linux で Makefile の
  `-g` 付きで作ると最適化なしの版を測ることになる（2026-11-21 に一度これで見誤った）。
- 試験: `cc/test-a64/gccmatch/stack_args.c`・`alloca.c`・`computed_goto.c`（GCC と比べる）。

## 5.2 逃がした値（2026-11-21。ユーザーの「この 3 つ全部お願いします」から）

- フレームの番地（ir_fmem）: 局所変数・逃がした値を、フレームの底を土台にした正のオフセットで 1 命令で読み書きする。
  土台は sp（関数の中で動かないとき。スタックの引数を書く間は ir_sp_adj を足す）か、alloca のある関数は x28
  （入口で mov x28, sp。割り当てない）。x29 から -256 より遠いと sub と ldr の 2 命令だった。
- 定数は逃がさず、使う所で作り直す（mov）。逃がす相手も定数を先に選ぶ。シフトの量が定数なら即値の形（lsl #n）。
  即値の形にできる定数は、レジスタを持っていても即値で。
- 逃がす値の選び方（ir_spill_cheaper）: 重み（定義と使う所の数。ループの中は 8 倍）÷ 生きる長さ が小さい値から。
  前は「いちばん遠くまで生きる値」で、関数全体で使う値（QuickJS の pc など）が先に逃がされていた。
- 構造体（JSValue など）を受け渡しする小さな関数もインライン展開する（引数は引数の場所に、戻り値は呼び出しの
  rtn_buf に、8 バイトずつ・型の組 0 で写す。ir_copy_struct）。
- 効果（実機）: QuickJS fib(27) 1000 → 590ms、100 万回のループ 1513 → 722ms。カーネルの中のコンパイラ parse.c
  575 → 566M サイクル。primes 44ms・primes_mc 495ms は同じ。Pi 5 の bench.sh は同じ（.text は 2% 小さい）。
  Pi 5 の QuickJS（-g なし）fib 143 → 99ms、ループ 236 → 141ms（GCC 版 34・39ms）。
- 試験: `cc/test-a64/gccmatch/inline_struct.c`。

## 5.3 SROA（2026-11-21。ユーザーの「お願いします！」から）

- 1 段目（構造体の受け渡しを 8 バイトずつの読み書きに）: 大きさが 8 の倍数で 32 バイトまで・境界 8 以上の構造体
  （ir_word_struct）の代入と 0 での初期化、x レジスタで渡す 16 バイトまでのもの（ir_word_reg_struct）の呼び出しの
  引数（語に分けて x レジスタの値として）、戻り値（IR_RET の args）、入口の引数（IR_PARAM を語ごとに）、呼び出しの
  戻り値（x0 は IR_CALL の値、x1 は直後の IR_X1）。前は IR_MEMCPY・IR_PARAM_STRUCT など中間表現の外の命令の中に
  隠れていて、読み出しの除去・ループの外への移動を止めていた。型の組は 0。
- 2 段目（mem2reg。ir_mem2reg）: アドレスが定数のオフセットの読み書き（と定数を足す計算）にしか使われない場所
  （32 バイトまで。スタックで渡された引数を除く）を、8 バイトの塊ごとの変数として SSA にする。ブロックを逆後順に
  たどり、前任がすべて済んだブロックから封じる（Braun らの方法のやり直し。元の変数の「ブロックの最新の値」の表は
  空にしてから）。1・2・4 バイトの読み書きはシフトと切り詰め・合成。浮動小数点・volatile・アトミック・添字の
  ある読み書き、ほかへ渡すアドレス、命令が直接書く場所（rtn_slot）があれば値にしない。その後に簡約と不要な
  コードの除去を 1 回。
- 効果（実機）: QuickJS fib(27) 590 → 527ms、100 万回のループ 722 → 510ms（Pi 5: 99 → 75ms、141 → 73ms。GCC 版
  34・39ms）。primes 44ms・primes_mc 495ms は同じ。
- コンパイルの時間: 中間表現の命令が増え、Pi 5 のコンパイラの命令数が parse.c +1%、codegen.c +3.4%（構造体の AOp を
  値で渡す所が多い）、QuickJS の quickjs.c +6.6%。実機のカーネルの中のコンパイラで parse.c 566 → 577M サイクル
  （+2%）、codegen.c 1102 → 1173M（+6.4%）。出来たコンパイラのコードの質は同じ（同じソースを新旧の slimcc で
  作って比べた。命令数は新しいほうがわずかに少ない）。2 段目の後の簡約を外しても、命令数は変わらなかった。
- 試験: `cc/test-a64/gccmatch/sroa.c`。

## 5. 試して見送ったもの（同じことをくり返さない）

- （2026-11-21）逃がした値を、同じブロックの中で 2 回以上使うなら最初に使う所でレジスタに読んで使い回す
  （生存区間を分けることの手始め。空いているレジスタを区間で調べて、IR_RELOAD を足す形）。QuickJS の
  JS_CallInternal で逃がした値の読み書きが 7,492 → 7,465 か所にしか減らず、速さも変わらなかった（同じブロックで
  2 回使う逃がした値が少ない）。足すコードに見合わないので戻した。
- （2026-11-21）構造体を受け渡しする関数だけ、インライン展開の上限を 12 → 24（JS_DupValue 18・JS_FreeValue 24 が
  入る）。QuickJS（Pi 5）fib 99 → 97ms、ループ 141 → 136ms と 2〜4% 速いが、QuickJS のコンパイルが 1.31 → 1.55 秒
  （17% 遅い）、qjs が 5% 大きい。Monocs はコンパイルの速さも大事なので戻した。

- （2026-11-27）ループの反転を、メモリを読む条件（`i < in->nargs` の `p->n`・`*p`。volatile・アトミックは除く）にも
  広げる（ir_dup_ok）。ir_count_uses の内側のループは分岐 1 つになり、`in->args` の読み出しもループの外に出たが、
  条件を 2 か所に出す分で命令の数が 0.8% 増え、実機のカーネルの中のコンパイラが parse.c 526 → 534M、codegen.c
  1,153 → 1,177M と遅くなった（展開には使わない形でも命令の数は同じだった）。戻した。
- （2026-11-27）TLS の変数の読み書きを、番地（IR_TLSADDR。add 2 つ）を作って持つ代わりに、上位を add で x16 に作り、
  下位を読み書きの命令の `:tprel_lo12_nc:` に入れる形（GCC と同じ。R_AARCH64_TLSLE_LDST*_TPREL_LO12_NC は slimld が
  もともと解ける。内蔵アセンブラに AOM_TPLO と `[x, :tprel_lo12_nc:sym+imm]` を足し、GNU as と同じ .o になった）。
  ループの中は変えない。ir_alloc_nz の退避の要るレジスタは 7 → 4 になったが、実機のカーネルの中のコンパイラは
  番地を 2 回まで使うときだけでも parse.c 518 → 521M・codegen.c 1,224 → 1,234M、全部なら 523M・1,236M と遅くなった
  （読み書きのたびに直前の add で番地を作ると、A53 は番地を 1 サイクル早く要るので待つ。前は番地を前もって作って
  持っていた）。戻した。消した番地をインライン展開の大きさに数えないと、展開が増えて別の差が混ざることにも注意。
  するなら、関数の中の TLS の変数を 1 つの土台（GCC のセクションのアンカー）からの決まった差で読む形。
- インライン展開の大きさ（IR_INLINE_SIZE 12）を 20〜40 に: カーネルの中のコードは約 3% 速いが、アプリと
  自分のコンパイルの仕事が増え、全体では遅くなった（2026-11-15）。カーネルを作るときだけ変えるには、
  セルフホストのビルドにも渡す仕組みが要る。
- 葉の関数では退避の要るレジスタを新しく使わない: 配列の和のループが 20.6 → 28.4ms に遅くなった（x1〜x7 を
  使えるようにした今なら、結果が違うかもしれない）。
- fnv_hash を 8 バイトずつ混ぜる: 名前はほとんど 8 バイトより短く、わずかに遅くなった。
- 最適化の回の打ち切り方を変える（各段の「変えた」の印で止める）: まれに出力が変わるおそれがあるので触っていない
  （今は中間表現の指紋 ir_fingerprint が変わらなければ止める）。

## 6. 気をつけること

- 出すコードを変えると、実機の上のセルフホストのビルドの結果も変わる（Linux 上のビルドと一致すればよい）。
- 「GCC では動くが slimcc では動かない」コードがありうる（2026-11-16: 同じ文字列リテラルを 2 回書いて範囲に
  していたシェル）。QEMU の試験は標準の slimcc 版で流す（既定）。
- 最適化で型の規則（strict aliasing）を使っている。カーネル・picolibc は GCC の -O2・-O3 で作っていたので、
  この規則を前提にしている。破るコードを見つけたら、コードを直す（または `-fno-strict-aliasing`）。

## 7. ほかのコンパイラを検討した（2026-11-21。見送り）

ユーザーの「GCC の移植は難しいの？」「もっと速いコンパイラないの？」から相談して、**slimcc をこのまま一緒に
改良して、いつか GCC 並みにする**と決めた（ユーザー「このままで slimcc を一緒に改良していつか gcc 並みにしましょう！」）。

- **GCC を Monocs に移す**: できなくはないが大きい。
  - GCC は 4.8 から C++ で書かれていて、slimcc では作れない（Pi 5 の g++ で Monocs 向けに作り、C++ の実行時の部品
    （new・delete、大域のオブジェクトの初期化）を用意する）。
  - `gcc` は cc1・as・collect2・ld を別のプロセスとして動かす（libiberty の pex）。fork・exec がないので、同じ
    アドレス空間で順に呼ぶ形に書き換え、cc1 は大域の状態を持つので毎回読み込み直す。
  - 数十 MB の ELF のプログラムを読み込んでつなぐ仕組みが要る（slimld が ELF の .o を読めるのが土台）。as・ld は
    binutils を持ち込むか、GCC の出すアセンブリ（.cfi・.loc など）を内蔵アセンブラで読む。
  - RAM 512MB では大きなファイルの -O2 が足りないおそれ、コンパイルは slimcc より数倍遅い見込み（測っていない）。
    「速さが命」とぶつかる。GPLv3（third_party に足すときは相談、配るならソースも）。
  - 得られるもの: 速いコード、C++。速いコードが要るときは、今も Pi 5 の GCC で作れる。
- **ほかの候補**:
  - TinyCC: コンパイルは速いが最適化がほとんどない（2026-11-04 に slimcc に置き換えた）。
  - cproc + QBE: C で書かれ arm64 もある。QBE の目標は「GCC・LLVM の 7 割」で、今の slimcc（約 67%）と変わらない見込み。
  - MIR（c2m）: C で書かれた JIT で、メモリ上でコンパイルして動かす作りが Monocs に合う。ただ c2m は C11 で
    （README「small C11 ... compiler」。C17・C23 の記述なし）、VLA・`_Complex`・アトミック・`_Thread_local` がない。
    Monocs のカーネル（C23、アトミック、コアごとの TLS）は作れず、アプリの既定（gnu23）や SQLite（`__atomic_*`）
    でも引っかかる。slimcc の代わりにはならない。
  - Clang・LLVM: C++ で GCC より大きい。
- 小さくて GCC 並みのコードを出すものはない（ベクトル化・レジスタの割り当てなどの重い仕組みが要るため）。

### 次にやるなら

2026-11-27 から、上の「0. 再開するとき」の「次の候補」を見る（ここにあった 3 つのうち、定数の掛け算・ldp・stp・x0 の
割り当ては済んだ）。

## 8. if 変換（csel。2026-11-26）

- cc/ir.inc の IR_SELECT と ir_if_convert（ir_optimize の終わり）: ブロックの終わりの IR_CBR の先が、ほかから入らない
  小さな腕（安い整数の計算 IR_IFCVT_OPS = 2 個まで）で同じ合流先へ飛ぶ形（ひし形・三角形。合流先の前任はちょうど 2 つ）で、
  合流先の phi が整数だけ（IR_IFCVT_PHIS = 2 個まで）なら、腕の計算を分岐の前（直前の比較のさらに前）に移し、phi を
  IR_SELECT（csel）にして、まっすぐ飛ぶようにする。直前の比較とまとめる（ir_mark_fused）。下位 32 ビットの印は phi と
  同じ扱い（条件は IR_CBR と同じ）。CSE の「同じ計算か」に c も比べるようにした（IR_SELECT の偽のときの値）。
- 試験: cc/test-a64/select_gen.py（run.sh の 8e。三項演算子・片方だけの if・if/else・腕の計算・2 つ同時・ループの中を GCC と比べる）。
- 効果（実機、前後のカーネルを交互に 2 回ずつ）: 予測できない分岐のループ（乱数で足すか引くか・最大・最小）396 → 186ms
  （2.1 倍）。primes 44ms は同じ。カーネルの中のコンパイラは parse.c 565 → 566M、codegen.c 1,200 → 1,207M（0.6% 遅い。
  新しい段の時間と、読める分岐を csel にした分）。Pi 5 の bench.sh は変わらない（順不同に実行するので）。
  分岐の読めないデータの処理が大きく速くなるので入れる。コンパイラが遅くならない形（読める分岐は
  変えないなど）は、見分ける手がかりがないので今は見送り。
- 確かめ: make cc-test、verify.sh（quick なし。libc・カーネル・gen2・libctest がすべて一致）。

## 9. 引数の定数を x0〜x7 に直接作る（2026-11-27）

- 呼び出しの引数の整数の定数（0 以外）は、x0〜x7（スタックで渡すなら x16）に直接作る（cc/ir.inc の ir_arg_const）。
  引数にだけ使う定数にはレジスタを割り当てない（即値として埋め込む定数と同じく、使う数から引く）。前は
  `movz x27, #1` → `mov x0, x27` のように、ほかのレジスタ（呼び出しをまたげば退避の要るもの）に作ってから写していた。
- 見つけ方: parse.c・tokenize.c の -S を GCC と命令の種類ごとに比べた（GCC はインライン展開が多いので総数は比べられない。
  slimcc にだけ多いものを見る）。退避の要るレジスタの数は関数あたり GCC と同じくらいだった。
- 効果: 命令の数 parse.c 29,565 → 28,888、codegen.c 60,011 → 59,454（約 2% 減）。実機のカーネルの中のコンパイラ
  parse.c 566 → 560M、codegen.c 1,208 → 1,197M（約 1%。前後のカーネルを交互に 2 回ずつ）。primes 44ms は同じ。
- 確かめ: make cc-test、verify.sh（quick なし。libc・カーネル・gen2・libctest がすべて一致）。
- 同じ比べで見えた残り（次の候補）:
  - （済み。下の 12）`mov` が命令の 18%（`mov x0, xN` だけで 6,683 個 / 94,332）。
  - （済み。下の 10）bool を返す関数の結果を `uxtb` で広げてから `cbz`（200 か所）。GCC は `tbz w0, #0`。
  - （済み。下の 11）`a && b`・`a || b` の 1・0 を選ぶだけの形（合流先の前任が 3 つ）は if 変換にかからない。
  - long double を返す・比べる定数の評価（parse.c の eval2・eval_cmp・eval_double など）は今までのコード生成のまま
    （GCC の 1.8 倍の命令。long double を中間表現で扱うのは 2026-11-07 にユーザーと合意して見送り）。

## 10. tbz・tbnz（2026-11-27）

- 1 ビットを見る分岐を tbz・tbnz にする（cc/ir.inc の ir_mark_fused・ir_tbz_bit、IR_CBR の出力）:
  - _Bool を返す呼び出しの結果を、すぐ後の分岐だけに使うとき: `tbz w0, #0`（前は `uxtb w10, w0` + `cbz w10`。
    AAPCS64 で _Bool は下位 8 ビットに 0 か 1。IrInst の rbool）。
  - `x & 2^k`（定数）を、すぐ後の分岐だけに使うとき: `tbz x, #k`（前は定数を作る `movz` + `and` + `cbz`）。
- tbz・tbnz の飛べる距離は ±32KB。関数の記録の数 × 4 が 28KB 以上なら、出力の前に全部を「逆の条件で次の
  命令を飛び越し、b で飛ぶ」形にする（ir_relax_tbz。アセンブラは届かないと誤りにする）。
- 内蔵アセンブラのかけらの道（frag_insn）でも tbz・tbnz を直接組み立てる（最初は文字列の道を通っていて、
  命令が減ったのにコンパイラが 0.5% 遅くなった）。
- 効果: 命令の数 parse.c 28,888 → 28,475（1.4% 減）。実機のカーネルの中のコンパイラ parse.c 561 → 558M、
  codegen.c 1,198 → 1,197M（前後のカーネルを交互に 2 回ずつ）。
- 試験: cc/test-a64/gccmatch/tbz.c（いろいろな型・ビットの位置、_Bool を返す関数、32KB を超える関数を GCC と比べる）。
  確かめ: make cc-test、cmp_o.sh、verify.sh（quick なし。すべて一致）。
- まだ: `x & mask`（2^k でない、論理即値にできるもの）の `tst x, #mask` + `b.cond`、`and`・`orr`・`eor` の論理即値
  （今は定数を movz で作る）。

## 11. 比べを続ける（ccmp）と cset（2026-11-27）

- cc/ir.inc の ir_ccmp_chain（ir_optimize の if 変換の前）: 比べの分岐の先 X が「（定数と）比べて分岐するだけ」で、
  X の前任が B だけ、B と X の分岐が同じ先 S を持つ形（`a && b`・`a || b`。どちらの向きでも）を、
  `cmp`・`ccmp`・1 つの分岐にする（「B から X へ行く条件」が成り立つときだけ比べ、成り立たなければ
  X の条件が偽になるフラグ）。S の phi は B と X から来る値が同じときだけ。3 つ以上も続けてつなぐ。
  IR_CMP の c（すぐ前の比較）と ccond。前の比較はフラグだけを作る（ir_mark_fused）。if 変換が計算を移すときは、
  続いた比べの頭の前に（間にフラグを変える命令を入れない）。ccmp の即値は 0〜31（ほかはレジスタに作る）。
- 1・0（-1・0）を選ぶだけの IR_SELECT は cset（csetm）に（ir_select_cset。定数を作らない）。
- 内蔵アセンブラのかけらの道で、ccmp・cset・csetm・csel を直接組み立てる（前は文字列の道）。
- 例: parse.c の is_type_kw（`kind >= 91 && kind < 124`）が `cmp`・`ccmp`・`cset` の分岐なしに（前は分岐 2 つと
  1・0 の写し）。
- 効果（実機、前後のカーネルを交互に 2 回ずつ）: カーネルの中のコンパイラ parse.c 558 → 556M、codegen.c
  1,197 → 1,201M。codegen.c は、命令 729.2 → 727.6M、分岐 152.5 → 148.2M、分岐の読み違い 11.14 → 10.95M と
  どれも減ったが、L1 の命令キャッシュのミスが 4.73 → 5.09M に増えた（コードの並びが変わった分。中身の
  仕事は減っている）。
- 試験: cc/test-a64/ccmp_gen.py（run.sh の 8f。型・比べ方・定数（ccmp の即値に入る・入らない）・&&・||・混ぜたもの・
  !・2〜4 個・返す値・if・三項演算子・ループの条件の関数 300 個 × 種 4 つを GCC と比べる）。
  確かめ: make cc-test、cmp_o.sh、verify.sh（quick なし。すべて一致）。
- まだ: 範囲の確かめ（`x >= A && x < B` を `sub`・`cmp`・符号なしの比べ 1 つに。GCC はこうする）、
  csinc（`c ? x + 1 : x`）。

## 12. 呼び出しのある関数でも x0〜x7 を値に（2026-11-27）

- 前は、関数を呼ぶ関数では値を x0〜x7 に置かず、引数は x9〜 に作ってから `mov x0, x9` などで写し、戻り値も
  `mov x9, x0` で写していた（parse.c・tokenize.c の約 6,000 個の mov のうち、引数への写しが 3,672、戻り値・引数の
  受け取りが約 1,500）。
- cc/ir.inc:
  - x0 は値のレジスタの番号では IR_X0（63）で表し、出力で 0 にする（ir_phys。番号 0 は「なし」のため）。
  - ir_low_ok: 呼び出しのある関数でも x0〜x7 を割り当てる。除くのは、x0〜x7 を作業用に使う命令（memcpy・
    インラインアセンブリ・CAS・XCHG・構造体の引数を受ける PARAM_STRUCT）、構造体を渡す呼び出し、構造体の戻り値の
    2 語目（IR_X1）のある関数。呼び出しをまたぐ値は今までどおり x19〜（free_until が 0）。
  - ir_fixed_hints: 呼び出しの引数に使って終わる値（区間の終わり = 呼び出しの位置）はその引数のレジスタ、
    呼び出しの戻り値と return する値は x0 を、まず試す（引数（PARAM）が自分のレジスタのままの次）。
  - ir_par_move: 呼び出しの整数の引数と、2 語の構造体の return は並列に写す（写す先がまだ読んでいない元なら
    後回し、輪は x16 で切る）。関数のポインタが x0〜x7 にあれば、先に x17 へ。
- 効果: parse.c の命令の数 28,442 → 25,640（9.9% 減。mov 6,642 → 3,832）、tokenize.c 5,961 → 5,517。
  2 世代目の slimcc の .text 575,380 → 541,524 バイト。実機のカーネルの中のコンパイラ parse.c 556 → 534M
  （4.0%）、codegen.c 1,201 → 1,165M（3.1%）（前後のカーネルを交互に 2 回ずつ）。primes 44ms は同じ。
- 試験: cc/test-a64/gccmatch/parmove.c（引数の入れ替え（輪）・8 個を逆に・同じ値を 2 つに・関数のポインタ・
  戻り値を次の引数に・2 語の構造体・呼び出しをまたぐ値を GCC と比べる。QEMU の cortex-a53 でも同じ）。
  確かめ: make cc-test、verify.sh（quick なし。すべて一致）、QEMU の shell・pthread・openmp・linuxapi、
  実機の compat_dev.sh（Wi-Fi）と Lua の公式テスト（新しいコンパイラでコンパイルし直して final OK）。
- まだ: 構造体を渡す呼び出しのある関数（今は x0〜x7 を使わない）、呼び出しをまたぐ値の退避（x19〜 の数）。
- 続き（2026-11-27）: x0〜x7 を使えなかった関数の理由を数えると、parse.c・tokenize.c・codegen.c・preprocess.c で
  85 関数のうち 80 が構造体のコピー（IR_MEMCPY）だった。memcpy が使うのは x16・x17 と、逃がした土台を読む x6・x7
  だけなので、その関数では x6・x7 だけを避ける（ir_low_ok の no67）。2 世代目の .text 541,524 → 531,316 バイト。
  実機の速さは変わらない（0.2% 以内。memcpy のある関数は熱いところではない）。

## 13. 退避の要るレジスタを stp・ldp で 2 つずつ（2026-11-27）

- 関数の入口と出口で、x19〜x28・d8〜d15 を 1 つずつ str・ldr していた（parse.c・tokenize.c・codegen.c で
  保存 2,274・復元 2,324 命令、全体の 5.3%）。同じ種類の隣どうしを stp・ldp にする（ir_save_regs。オフセットが
  -512〜504 の間だけ。外なら今までどおり）。
- 効果: 命令の数 parse.c 25,326 → 24,500（3.3% 減）。12 の続き（memcpy の x6・x7）と合わせて、2 世代目の .text
  541,524 → 518,132 バイト、実機のカーネルの中のコンパイラ parse.c 534 → 526M、codegen.c 1,165 → 1,152M
  （前後のカーネルを交互に 2 回ずつ）。
- 確かめ: cmp_o.sh、make cc-test、verify.sh（quick なし。すべて一致）。

## 14. 同じ仕事の関数ごとの命令の数を GCC 版と比べる（2026-11-27）

- 実機で、GCC 版と slimcc 版のカーネルで同じ `cc -c -o /dev/null codegen.c` を `perf record -e inst -p 20000 -n 400`
  にかけ、関数ごとの記録の数を比べた（GCC 版 24,771、slimcc 版 35,099）。差のいちばんは名前の表を引く get_entry_h
  （873 対 247）。これがいちばん確かな探し方（命令の種類の比べは、GCC のインライン展開の差が混ざる）。
- get_entry_h で見つけて直したもの（cc/ir.inc）:
  - `(x ± c1) ± c2` → `x + (±c1 ± c2)`（0 なら x）。後置の増減 `hash++` は `(x += 1) - 1` の形で来るので、
    `add`・`movn`・`add` で元の値を作り直していた（同じ w の形・あふれの扱いのときだけ）。
  - 足し算・引き算・比べの負の即値（-4095〜-1）は、逆の命令（sub・add・cmn）の即値に（前は movn で作っていた）。
  - 定数の掛け算 (2^k ± 1) × 2^m（3・5・7・9・12・24・40 など）を `add x, a, a, lsl #k`（か `lsl`・`sub`）と `lsl #m` に
    （ir_mul_shape。前は movz と mul。構造体の配列の添字に多い）。
  - 4 バイトの読み出しと int の戻り値は、下位 32 ビットだけを使うなら符号拡張しない（ldrsw → ldr w、sxtw を
    出さない）。符号つきの計算に使うときは、その結果も下位 32 ビットだけのときだけ（でなければ広げ直しが要る）。
- 効果: get_entry_h のループの中 11 → 9 命令。2 世代目の .text 518,132 → 514,932 バイト。実機のカーネルの中の
  コンパイラ parse.c 525 → 523M、codegen.c 1,152 → 1,147M。Pi 5 の bench.sh で strhash 407 → 399ms（GCC -O2 402ms）、
  primes 1,051 → 1,025ms。
- 試験: cc/test-a64/gccmatch/arith_imm.c（いろいろな型の定数の掛け算・後置の増減・負の即値・int の戻り値と読み出しを
  64 ビットで使う形。GCC の -O0・-O2・-fwrapv で同じ出力、UBSan で未定義動作なし）。
  確かめ: cmp_o.sh、make cc-test、verify.sh（quick なし。すべて一致）。
- 次（この比べで差の大きかったもの）: ir_linear_scan（1,012 対 785）、ir_emit_inst1（431 対 223）、ir_mem2reg（711 対 505）、
  ir_alloc_nz・zone_malloc（確保）、ir_mark_low32、new_token。

## 15. switch の表引き（2026-11-27）

- cc/ir.inc の ir_switch_table（ir_switch から。二分探索 ir_switch_tree の前に試す）: case の範囲が IR_SWTAB_MIN（6）個以上で、
  下端から上端までの値の数が case の値の数の IR_SWTAB_DENSITY（3）倍まで・IR_SWTAB_MAX（4096）までなら、
  `idx = v - 下端` を符号なしで幅と比べて（CC_HI で default へ）、中なら IR_SWTAB で飛ぶ。
- IR_SWTAB（新しい終わりの命令）: a が表の番号、swtab[a] が後続の番号。後続は行き先ごとの入口のブロック（前任が 1 つ、
  最初の 1 つは default）。計算型の goto（IR_INDBR）と同じ形なので、SSA を抜けるときに辺を分けなくてよい。
- 出力（cc/ir_a64_emit.inc）: `adr x16, .L.swt.N`・`ldrsw x17, [x16, idx, lsl #2]`・`add x16, x16, x17`・`br x16`、続けて
  `.L.swt.N:` と行き先ごとの `.word .L.ir.F.B - .L.swt.N`（GCC と同じ相対の表。入口のブロックは ir_thread で飛ばした先）。
- 内蔵アセンブラ（cc/assembler.c）: `.word A - B` で A・B がまだ定義されていないラベルでもよいようにした（Expr の sub、
  FX_DIFF32。最後に同じセクションなら差を書く。dir_data の間だけ）。GNU as と同じバイト列。
- 効果: 2 世代目の .text 514,932 → 514,388 バイト。コンパイラの中で表引きになった switch 42 個（codegen.c 30・parse.c 6・
  assembler.c 5・tokenize.c 1。ir_emit_inst1・ir_simplify・ir_fold・ao_print など）。実機のカーネルの中のコンパイラ
  parse.c 523 → 523M、codegen.c 1,247 → 1,242M（0.4%。前後のカーネルを交互に 2 回ずつ。この日に実機の材料を
  送り直したので、codegen.c の数はそれまでの表より大きい）。小さかったのは、値が散らばった switch が表引きに
  ならないことと、Cortex-A53 が行き先の変わる br をあまり読み当てられないためと思われる（確かめていない）。
- 試験: cc/test-a64/switch_gen.py（make cc-test の 8d）に、型の端に接した密な switch（dense_lo・dense_hi）と
  case が 100・250 個のものを足した（種 8 つで表引き 61〜82 個、GCC と同じ。QEMU の cortex-a53 でも）。
  確かめ: cmp_o.sh（かけらの道と文字列の道の .o が同じ）、make cc-test、verify.sh（quick なし。すべて一致）。

## 16. switch のビットの表（2026-11-27。GCC の bit test と同じ考え方）

- cc/ir.inc の ir_switch_bits（ir_switch から、表引き ir_switch_table より先に試す）: 行き先が IR_SWBITS_TARGETS（3）個まで、
  いちばん小さい下端から大きい上端までが 64 個まで、case の値が IR_SWBITS_MIN（4）個以上なら、`idx = v - 下端` を符号なしで
  幅と比べて外れたら default へ、中なら行き先ごとに「その行き先になる値のビットを立てた定数」を `(定数 >> idx) & 1` で
  調べる。新しい命令は足さず、今の命令で組み立てる（`& 1` の分岐は 10 の tbz・tbnz になる: `movz`・`lsr`・`tbz`）。
  case が少ないときは並べ替えていないので、下端・上端は並びに頼らずに求める（ir_case_unsigned はいつも決める）。
- 例: `switch (op) { case B: case D: case G: case H: case M: case P: return 0; default: return 1; }` が
  `sub`・`cmp`・`b.hi`・`movz`・`lsr`・`tbz` の分岐 2 つに（前は二分探索）。
- 効果: コンパイラの中でビットの表になった switch 195 個（codegen.c 113・preprocess.c 47 など）。実機のカーネルの中の
  コンパイラは変わらない（parse.c 523〜524M、codegen.c 1,242〜1,243M。熱いところにない）。2 世代目の .text は
  514,388 → 515,284 バイト。文字の分類の switch（6 つずつ 2 つの行き先、幅 31）を乱数の文字 6.5 万字 × 200 回で
  回すと、実機で 344〜345 → 319〜321ms（前は表引き。7.5% 速い）。
- 試験: cc/test-a64/switch_gen.py に、いくつかの case が同じ本体を共有する形（shared）を足した（種 8 つでビットの表
  77〜107 個・表引き 60〜68 個、GCC と同じ。QEMU の cortex-a53 でも）。確かめ: cmp_o.sh、make cc-test、verify.sh
  （quick なし。すべて一致）。

## 17. 書き込みの前の拡張を省く（2026-11-27）と、残りの差

- cc/ir.inc の ir_simplify の IR_STORE: size バイトの書き込みの値が size バイト以上への拡張（IR_EXT）なら、拡張の前の値を
  書く（`uxtb w12, w13` → `strb w12` の uxtb がなくなる）。コンパイラの中の拡張 194 → 158 個、2 世代目の .text
  515,284 → 515,220 バイト。実機の速さは変わらない。確かめ: cmp_o.sh、make cc-test、verify.sh（すべて一致）。
- 14 の比べのやり直し（2026-11-27 の終わり。GCC 版 26,452・slimcc 版 36,211 の記録）で差の大きいもの:
  get_entry_h（835 対 270）、ir_linear_scan（1,022 対 780）、ir_mem2reg（858 対 623）、ir_emit_inst1（430 対 217）、
  ir_alloc_nz（592 対 394）、zone_malloc（418 対 227）、new_token（486 対 318）、ir_mark_low32（516 対 353）。
  - get_entry_h は、Pi 5 の perf annotate で時間の 6 割がバケツを読んだ直後（キャッシュに当たらない）。ループの形は
    GCC とほぼ同じで、差は GCC が get_entry_h・fnv_hash を呼び出し元にインライン展開していること（slimcc は
    ループのある関数を IR_INLINE_SIZE 12 では展開しない）。記録の数の 3 倍の差は、まだ説明できていない。
  - emit_le（129 対 34）は、ループの番地とずらす量を毎回 i から計算している（GCC は `+= 8` と、書いた後に番地を
    進める `strb w4, [x3], #1`）。これが「誘導変数の強度の削減」と「後置の番地の形」（4. の候補）。

## 18. 局所変数の配列の b[i] を [番地, i] に（2026-11-27）

- 17 の emit_le を細かく見ると、`p[i]` の読み書きの多くはもう `[base, i, lsl #k]` に畳み込まれていて、番地の計算は
  命令になっていない。誘導変数の強度の削減（`i * 8` を足していく形に）をしても `lsl` が `add` に変わるだけで、
  命令はほとんど減らない見込み（まだしていない）。
- 減らせたのは、局所変数の配列（IR_LADDR を土台にして、添字がレジスタ）の読み書き: ir_fold_addresses は、添字が
  定数でなければ畳み込まずに、`sub x9, x29, #8`・`add x11, x9, x10`・`strb w12, [x11]` としていた。局所変数の番地を
  レジスタに作って `[x9, x10]` にする（番地はループの外に出る）。emit_le のループの中 15 → 11 命令。
- 効果: 2 世代目の .text 515,220 → 513,780 バイト。実機のカーネルの中のコンパイラ parse.c 523 → 522M、codegen.c
  1,242 → 1,234M（0.6%。前後のカーネルを交互に 2 回ずつ）。確かめ: cmp_o.sh、make cc-test、verify.sh（すべて一致）。
- 見送り: 後置の番地の形（`ldr x, [p], #8`）。読み書きの後に同じレジスタのまま番地を進める形は、コンパイラの
  中で 4 か所しかなかった（進めた番地は別のレジスタに置かれる）。するなら、レジスタの割り当てで、進める前と後の
  番地を同じレジスタにまとめるところから。

## 19. 冗長な読み出しの除去で、同じ回の置き換えを反映する（2026-11-27）

- 14 の比べで差の大きかった zone_malloc（418 対 227）を GCC のコードと並べると、速い道で `chunks->used` を 3 回読んでいた
  （間に書き込みはない。GCC は ldp で 1 回）。原因は ir_load_elim: `chunks`（大域変数）の 2 回目の読み出しを 1 回目に
  置き換えても（repl）、同じ回の中では使う側の入力に反映していなかったので、`chunks->used` の読み出しが別の土台
  からの読み出しに見えていた。LOAD・STORE を見るときに、まず a・b・c の置き換え先をたどる（ir_resolve）。
- 効果: 命令の数 parse.c 24,388 → 24,234。2 世代目の .text 513,780 → 512,244 バイト。実機のカーネルの中のコンパイラ
  parse.c 522 → 518M、codegen.c 1,234 → 1,224M（0.8%。前後のカーネルを交互に 2 回ずつ）。
- 確かめ: cmp_o.sh、make cc-test（gccmatch/alias.c を含む）、verify.sh（quick なし。すべて一致）。
- 同じ関数でまだ違うもの: 入口で退避の要るレジスタを 7 つ保存（GCC は 3 つで、うち 1 つは速い道に入ってから。
  shrink-wrapping）。`if (!active) return malloc(n);` のような早く戻る道でも全部保存している。7 つのうち多くは、
  TLS の変数の番地を呼び出しをまたいで持つため（GCC は関数の中の TLS の変数を 1 つの土台から読むので 1 つで済む）。
  番地を読み書きの命令に入れる形は試して遅くなった（5. の見送り）。

## 20. コンパイラの中の、中間表現を全部たどる段を軽く（2026-11-27）

- 残りの大きな候補（shrink-wrapping、TLS の土台、後置の番地）はどれも手間のわりに効き目が見込めないので、Pi 5 の perf で
  2 世代目（slimcc で作った slimcc）の codegen.c のコンパイルを命令ごとに見た。上位は中間表現の命令を全部たどる段
  （ir_count_uses 3.3%・ir_cleanup 3.1%・ir_resolve_operands 2.8%・ir_dce 2.0%・ir_fingerprint 2.0%）で、時間は命令の
  つながり（next）をたどって op を読むところのキャッシュの待ち。出すコードではなく、コンパイラのやり方の直し:
  - ir_cleanup: phi はブロックの頭に並ぶ（作るのは ir_new_phi の ir_prepend だけ。SSA を抜ける段もこれを前提にしている）
    ので、phi を探すループを、phi でない命令で止める（前は前任の数だけ、ブロックの命令を毎回最後までたどっていた）。
  - ir_dce: 後ろから（ブロックも後ろから）たどる。使う命令を先に消すので、使われなくなる命令の鎖が 1 回でほとんど消える
    （前は前から順で、鎖の長さだけ関数全体をくり返していた）。消える命令の組は同じ。
- 効果: Pi 5 で codegen.c のコンパイルの命令の数 GCC で作った slimcc 481.5 → 477.1M、slimcc で作った slimcc 711.1 → 696.5M。
  実機のカーネルの中のコンパイラ parse.c 518 → 514M、codegen.c 1,224 → 1,198M（2.2%。前後のカーネルを交互に 2 回ずつ）。
  出すコードは変わらない（cmp_s.sh）。確かめ: make cc-test、verify.sh（quick なし。すべて一致）。
- 試して戻したもの: ir_count_uses を 1 回たどるだけにする（数え直しの番号を命令に持たせ、最初に触ったときに 0 にする）。
  使うたびに番号を比べる分が重く、命令が増えた（696.5 → 699.7M）。
- この探し方（Pi 5 で `perf record -F 20000 ./slimcc-stage2 -c -o /dev/null codegen.c`、`perf annotate -s 関数`）は、出すコードの
  むだと、コンパイラのやり方のむだの両方が見える。次は ir_intervals・ir_linear_scan・ir_resolve_operands・ir_fingerprint。

## 21. コンパイラの中を軽くする続き（2026-11-27）

- ir_mark_low32: 印が外れるのは使う側から使われる側へなので、後ろから（ブロックも後ろから）たどる（ir_dce と同じ。
  行き着く印は同じ）。
- ir_fixup（置き換えた命令を除き、全部の命令の入力を置き換え先に直す）: 簡約（ir_simplify_all）と CSE（ir_cse）の後に
  毎回、関数全体をたどっていた。片付けていない置き換えがあるかの印（ir_repl_pending。repl を設定する 7 か所で立て、
  ir_fixup・ir_cleanup の片付けで消す）を持ち、簡約と CSE の後は、印があるときだけ片付ける。ir_mem2reg のように、
  置き換えの片付けを次の簡約の ir_fixup に任せる段があるので、「その回で置き換えたか」ではなくこの印で決める。
- 効果: Pi 5 で codegen.c のコンパイルの命令の数 slimcc で作った slimcc 696.5 → 691.8M、GCC で作った slimcc
  477.1 → 472.9M。実機のカーネルの中のコンパイラ parse.c 514 → 512M、codegen.c 1,197 → 1,185M（1.0%）。
  出すコードは変わらない（cmp_s.sh）。確かめ: make cc-test、verify.sh（quick なし。すべて一致）。
- 試して戻したもの（2026-11-27）:
  - ir_fingerprint で、32 ビットに収まる欄を 2 つずつ 64 ビットにまとめてから混ぜる（混ぜる回数 14 → 7）。GCC で作った slimcc は
    命令が 0.15% 減ったが、slimcc で作った slimcc は、まとめるための拡張・ずらしの分で 0.2% 増えた。
  - add_line_numbers（字句の行番号。改行を 1 バイトずつ数える。Pi 5 で 1.9%）を 8 バイトずつ（SWAR）数える。トークンの間は
    たいてい数バイトなので 8 バイトの道をあまり通らず、時間は揺れの範囲で変わらなかった。
- 残り: ir_fingerprint（2%。最適化の回ごとに中間表現が変わったかを、全部の命令のすべての欄を混ぜて見る。混ぜ方を
  弱くすると、変わったのに同じと見誤って出すコードが変わるおそれ）、ir_intervals・ir_linear_scan（熱いところが散らばる）、
  ir_count_uses（1 回にまとめる形は遅かった）。

## 22. 結果の変わらない段を省く（2026-11-27）

- ir_optimize の ir_licm の後の ir_dce: ir_licm は命令を外して前に入れ直すだけで、作りも消しもせず、使われる数も変えない。
  直前の ir_dce（ir_load_elim の後）で片付けてあるので、消すものがなく、省いても同じ。
- ir_optimize の各回の ir_dominators: 回の中でブロックの形を変えるのは ir_fold_branches だけ（簡約・CSE・ir_dce は変えない）。
  2 回目からは、ir_fold_branches が何か変えたときだけ作り直す（ir_fold_branches が bool を返す）。
- 効果: Pi 5 で codegen.c のコンパイルの命令の数 slimcc で作った slimcc 691.8 → 687.4M、GCC で作った slimcc 472.9 → 469.6M、
  自分のコンパイル 660 → 650ms。実機のカーネルの中のコンパイラ parse.c 511 → 508M、codegen.c 1,186 → 1,173M（1.1%）。
  出すコードは変わらない（cmp_s.sh）。確かめ: make cc-test、verify.sh（quick なし。すべて一致）。
- 考え方: 「その段の結果が、前の段の結果から変わりえない」ことを、段の中身を読んで確かめてから省く（変わりうるのに
  省くと、出すコードが変わる。cmp_s.sh で確かめる）。

## 23. 局所変数の場所を順に比べない（2026-11-27）

- ir_mem2reg（Pi 5 で 2%）: 局所変数の番地（IR_LADDR）ごとに、全部の場所（ir_slots）を順に比べてどの場所かを探していた
  （番地の数 × 場所の数）。場所の番号をオフセットの順に並べた表（ir_m2r_order）を作り、二分探索で引く（ir_m2r_find。
  場所の範囲は重ならないので、見つかる場所は同じ）。構造体の戻り値の領域の場所も同じ。
- ir_slot（中間表現を作るときに変数の場所を引く。0.8%）: 変数ごとに全部の場所を順に比べていた。変数（Obj）に、覚えた
  場所（ir_ofs）と、そのときの関数の番号（ir_gen。ir_gen_fn ごとに増やす ir_slot_gen）を持たせ、番号が今の関数と同じ
  ときだけ使う。ir_slot_at（スタックで渡された引数）も覚える（前と同じく最初に足した場所を返す）。Obj を丸ごと写すのは
  codegen.c の emulated TLS の大域変数だけで、局所変数の場所には関係しない。
- 効果: Pi 5 で codegen.c のコンパイルの命令の数 slimcc で作った slimcc 687.4 → 666.2M（3.1% 減）、GCC で作った slimcc
  469.6 → 452.6M。実機のカーネルの中のコンパイラ parse.c 508 → 507M、codegen.c 1,174 → 1,148M（2.1%。局所変数の多い
  大きな関数で効く）。出すコードは変わらない（cmp_s.sh）。確かめ: make cc-test、verify.sh（quick なし。すべて一致）。

## 24. 小さな省き（2026-11-27）

- ir_mark_sqrt: 最適化の回ごとに関数の命令を全部たどって IR_FSQRT を探していた。作るのは ir_math_builtin の 1 か所だけなので、
  その関数で作ったかの印（ir_has_fsqrt。ir_gen_fn で消す）がなければ探さない。
- ir_simplify_all・ir_cse の命令ごとの ir_resolve_operands: 片付けていない置き換えの印（ir_repl_pending。21）が立っていないうちは、
  どの入力もたどる先がないので、たどらない。
- 効果: Pi 5 で codegen.c のコンパイルの命令の数 slimcc で作った slimcc 666.2 → 664.8M、GCC で作った slimcc 452.6 → 451.0M。
  実機のカーネルの中のコンパイラ codegen.c 1,148 → 1,144M（0.35%）。出すコードは変わらない（cmp_s.sh）。
  確かめ: make cc-test、verify.sh（quick なし。すべて一致）。
- 試して戻したもの: ir_read_var の、変数が最後に書かれたブロックと値を変数（Obj）に覚える形。同じブロックで読むときに
  ブロックの一覧を探さずに済むが、書くたびに覚えを 3 つ書く分が重く、命令が増えた（666.2 → 667.3M）。

## 25. 内蔵アセンブラの行き先の記号を引き直さない（2026-11-27）

- Pi 5 の `perf record -g --call-graph fp` で、名前の表を引く get_entry_h（3.2%）の呼び出し元を見ると、約 3 分の 1 が内蔵アセンブラの
  get_symbol（名前 → 記号。子も入れて 3.2%）だった。分岐などの行き先（Fixup）を足すとき（add_fixup）に引き、最後に解くとき
  （resolve_fixups）に同じ名前でもう 1 回引いていた。add_fixup で引いた記号を Fixup の symp に覚え、resolve_fixups は引き直さない
  （記号の表に足すのは get_symbol だけで、同じ名前はいつも同じ記号。表は 1 つの .o の間だけ）。
- 効果: Pi 5 で codegen.c のコンパイルの命令の数 slimcc で作った slimcc 664.8 → 661.3M。実機のカーネルの中のコンパイラ
  parse.c 506 → 503M、codegen.c 1,144 → 1,137M（0.6%）。
- 確かめ: cmp_s.sh、cmp_o.sh、HEAD のコンパイラと .o が同じ（ソースの変わった assembler.c を除く 10 ファイル）、make cc-test、
  verify.sh（quick なし。すべて一致）。

## 26. .o を書くときに、記号ごとに名前の表を引かない（2026-11-27）

- 25 の続き。名前の表（get_entry_h・fnv_hash）の呼び出し元を `perf script -F ip,sym` の呼び出しの並びから数えると、
  get_symbol 32%・is_elf_symbol 18%・find_var 15%・preprocess2 9%・ident_keyword 8%。
- is_elf_symbol（asm_write_elf が、記号を .o の記号表に入れるかを決める）: `.L` の記号は「名前で参照するリロケーションがあるか」を、
  リロケーションの名前で作った表で引いていた（記号表の 2 回の回で 2 回ずつ）。名前で参照するリロケーションを作るのは
  resolve_fixups の 1 か所だけなので、そこで記号に rel_named を付け、AsmObj に named_marked を立てる。asm_write_elf は
  named_marked なら表を作らずに rel_named で決める（立っていない（asm_obj_load で読んだなど）なら今までどおり表で）。
- 効果: Pi 5 で codegen.c のコンパイルの命令の数 slimcc で作った slimcc 661.3 → 653.2M、GCC で作った slimcc 448.5 → 442.2M。
  実機のカーネルの中のコンパイラ parse.c 503 → 500M、codegen.c 1,138 → 1,130M（0.7%）。
- 確かめ: 前のコンパイラと .o が同じ（10 ファイル）、cmp_o.sh、make cc-test、verify.sh（quick なし。すべて一致）。
- 次: find_var（構文解析の変数の名前。スコープごとに表を引く）、preprocess2・ident_keyword（字句・前処理）。
- 続き（2026-11-27）: find_var に「最後に引いた名前・スコープ・番号と結果」の覚えを足した（文の頭の名前は、型の名前かを
  調べてから式としてもう一度引くので）。命令は 0.08% しか減らず、戻した（続けて同じ名前を引くことは少ない）。
  find_var の残りは、スコープの数だけ表を引く分。減らすには、名前ごとに今見えている変数の表を持つ形（入るとき・出るときに
  付け替える）への作り替えが要る。ident_keyword（予約語か）と preprocess2（マクロか）は、字句ごとに 1 回ずつ引くだけで
  むだな引き直しはなかった。

## 27. 誘導変数の強度の削減など（2026-12-11。081a3cb・a899bd3）

ユーザーの「コンパイラが作る実行ファイルも高速化させたい」から。12 本のベンチマーク（blur・crc・divmod・list・mandel・matmul・nbody・primes・qsort・strhash・strops・vm）を、Pi 5 の命令の数で GCC -O2 と比べて見つけた。

- ir_strength_reduce（ir_licm の各ループの終わり）: ループの頭の phi P（1 回ごとに定数 s を足す。64 ビットか nsw の int）について、
  - 読み書きの番地 `[B + T*K + c'<<s]`・`[B + (T*K)<<s]`（T は P か P + c、K・B・c' はループの外）を、1 回ごとに s*K を足すポインタにする（2 次元配列 `b[k][j]` の k のループ、構造体の配列）。
  - 残りの `T * K` を、1 回ごとに足す phi にする。ループの中で使われなくなった掛け算からは作らない。1 ループで 4 個まで（IR_SR_MAX）。
- ループの外に出す数の上限 IR_LICM_MAX 6 → 12。外に出した同じ計算は 1 つにまとめる（上限を上げただけでは、switch の case ごとにある同じ局所変数の番地が外に並び、レジスタを取り合って vm が実機で 18% 遅くなった）。
- 正確に表せる整数の定数の変換（I2F）は浮動小数点の定数に畳み、浮動小数点の定数もループの外に出す（mandel で毎回 scvtf していた）。
- ir_hoist_edge_copies（レジスタの割り当ての後）: ループの戻りの辺に、SSA を抜けるときに分けたブロック（写しと b だけ）が残っていたら、写しを前任の比べと分岐の間に移し、分岐を直接ループの頭へ向ける。出口の入口で同じレジスタが生きていないときだけ。割り当ては変わらない。割り当ての前に写しを動かす版も試したが、割り当てが変わって増える・減るが混ざったのでやめた。
- 試験: gccmatch/strength.c。

実機（アプリの実行中のサイクル、百万。前のカーネル b41d069 と a899bd3 を交互に 2 回ずつ、3 回の最小）: blur 224 → 178（-20%）、nbody 3,763 → 3,554（-6%）、matmul 249 → 235（-6%）、vm 4,651 → 4,891（+5%）、strhash 4,367 → 4,397（+0.7%）、ほか（crc・divmod・list・mandel・primes・qsort・strops）は同じ。mandel は Pi 5 で命令が 19% 減ったが、実機では変わらない（FP の演算の待ちで決まる）。vm（switch で回るインタープリタ）の +5% は、コードの置き場所の運だった（同じ日に調べた）: b41d069 と 75eb4a9 のコンパイラが出した vm の main のアセンブリを、そのまま C のファイルの `__asm__` に入れ、関数の頭を 64 バイトにそろえてから nop を 0〜7 個足した 16 通りを、同じカーネル（b41d069）の実機で測った。同じコードでも nop の数だけで 4,650〜5,918M サイクル（最大 27%）変わり、どちらのコンパイラのコードもいちばん良い置き場所では 4,650M で同じ。速い置き場所と遅い置き場所で、よく通るラベル・br の番地の 32 で割った余りに決まった形はなく（16・8 にそろえても速くならない）、間接分岐の予測の当たり方などによると思われる。そろえ方では直せない。

**教訓**: 分岐の多いコード（インタープリタなど）は、実機で置き場所だけで 2 割以上揺れる。コードの改良の前後を 1 つの置き場所だけで比べて「遅くなった」と決めない。関数の頭に nop をずらして足した版をいくつか測り、分布で比べる。

あわせて（同じ日）: int の値 >> 定数（0〜31）で結果の下位 32 ビットだけが使われるときは、w レジスタの asr 1 命令に（ir_sar_w_ok。前は入力を sxtw で広げてから x の asr）。入力は、広げた形が 32 ビットの符号つきの値そのもの（nsw の int の計算・4 バイトの符号つきの読み出し・4 バイトへの符号つきの拡張）のときだけ。Pi 5 の命令の数で blur 215 → 206M。試験 gccmatch/sar_w.c。実機では測っていない。

測る道具（同じ日）: `sh tools/slimcc/appcount.sh [SLIMCC...]`（Pi 5 で命令の数を GCC -O2 と比べ、出力も確かめる）、`sh tools/slimcc/appbench.sh [-p N] [-b NAME,...] [KERNEL...]`（実機でアプリの実行中のサイクル。カーネルなしなら今のカーネルで、-p N は置き場所を N 通りにずらして min/max）。ベンチマークは tools/slimcc/bench（9 本）と cc/test-a64/bench（3 本）。asr w を入れたカーネル（edb2e4a）で、実機の blur 178 → 160M。

次の候補: 浮動小数点の共通部分式の除去（GCC は既定でする。丸めモードを変えるコードとの兼ね合いをユーザーと決める）。

## 28. ずらした入力・論理即値・範囲の確かめ・埋めるループと写すループ（2026-12-18。fca49f1・a84bbf1 と次のコミット）

ユーザーの「コンパイラの性能を上げたい」（出すコードの速さ）から。27 と同じく appcount.sh の命令の数で GCC -O2 と比べて見つけた。

- ずらした入力（ir_fold_shifted、ir_mark_low32 の後）: `add x, a, b, lsl #k` など。ADD・SUB・AND・OR・XOR の右の入力が、ほかに使われないずらし（SHL・SHR・SAR の定数）なら 1 命令に（IrInst の bshift。上の 2 ビットがずらし方、下の 6 ビットが量）。w の形は、SHL の量が 32 より小さいか、ずらし自身も w の形のときだけ。内蔵アセンブラの frag の道にも add・sub・and・orr・eor のずらしたレジスタの形。
- 論理即値: `and x, a, #mask`（ir_bitmask_imm。64 ビットと 32 ビットの両方で表せる値だけ。tbz にまとめる AND は除く）。
- 範囲の確かめ（ir_range_check）: `x >= A && x <= B`（順・向き・定数が左も）を `(unsigned)(x - A) <= B - A` に、`x < A || x > B` はその否定。`&&`・`||` を値として使う形も。
- 埋めるループ・写すループ（ir_loop_idiom。GCC の -ftree-loop-distribute-patterns と同じ考え方）: `for (; V < E; V++) P[V] = C`（C のどのバイトも同じ）を memset に、`P[V] = Q[V]` を memcpy に（P と Q が別々の配列の変数のときだけ。指す先のわからないポインタ・同じ配列は重なりうるので置き換えない）。V は ir_unroll_ok と同じ条件（SSA の符号つきの整数）で増やす量は 1、番地は V について 1 次の式で V の係数が要素の大きさ。終わった後の V は E（`<=` なら E + 1）。memset・memcpy などを定義している関数・翻訳単位ではしない。
- ir_unroll_ok が、ループの終わりに定数の式（`x < W - 1`）も受け付ける（前は数か変数だけで、展開もされていなかった）。
- 試験: gccmatch の shift_operand.c・range_check.c・loop_idiom.c（GCC と同じ出力。loop_idiom.c は置き換えない形も）。

Pi 5 の命令の数（百万、前 → 後、GCC -O2）: blur 206 → 152（122）、crc 384 → 321（294）、primes 1,069 → 863（803）、strops 374 → 354（315）。ほかは同じ。出力はすべて GCC と同じ。make cc-test、verify.sh（すべて一致）、QEMU の shell・linuxapi・pthread・openmp。

実機（appbench.sh -p 4、前のカーネル（94932c9 の後）と新しいカーネルを交互に 2 回ずつ。置き場所 4 通りの最速、百万サイクル）: blur 160 → 117（-27%）、crc 384 → 340（-11%）、primes 4,197 → 4,065（-3%）、list 1,580 → 1,525（-3%）、strhash 4,379 → 4,351（-0.6%）。ほかは同じ（strops・vm は最速が同じで、遅い置き場所が少し速い）。primes は命令が 19% 減ったが、時間の大部分はふるいの本体（メモリの待ち）。実機の compat_dev.sh すべて ok、primes 44ms・primes_mc 494ms。

## 29. カーネルの中のコンパイラを速くする続き（2026-12-18）

ユーザーが「コンパイルを速くする」の道として「出すコードを良くする」を選んだ（docs/slimcc-compile-speed.md の 6）。探し方:
Pi 5 で、slimcc が作った slimcc（cc の `make slimcc-stage2`）と、GCC で `-O2 -fno-inline -fno-lto` で作った slimcc（関数を
取り込まないので関数ごとに並べられる）に同じファイルをコンパイルさせ、`perf record -e instructions` の関数ごとの数を比べる。
codegen.c で slimcc 版 702.7M、GCC（取り込みなし）581.7M、GCC（ふつう、LTO あり）468.2M 命令。差は広く散らばる。

- b71d3cd（入れた）: ビットフィールドの読み出しを ubfx・sbfx（`(x << a) >> b` を ir_fold_bfx で 1 命令に。前は lsl・lsr に
  加えて先に位置だけ lsr していた）、1 ビットなら tbz・tbnz、x の形のずらしは 63 まで即値（前は 32 未満だけで、量をレジスタに
  作ってループの外に出していた）。2 世代目の命令の数 parse.c 546.8 → 545.3M、codegen.c 705.1 → 703.5M（-0.25%）。試験
  gccmatch/bitfield_read.c（まとめたずらしを「ずらした入力」として別の命令が取り込み、内側の lsl を落とす誤りを見つけた）。
- 試して戻したもの:
  - ループの戻りの値（h++ など）を、phi を最後に使う命令の後ろへ動かす（戻りの mov をなくす）: 戻る前の mov は 1,427 → 1,421 と
    ほとんど減らず、命令は 703.5 → 707.0M と増えた。mov の多くは、呼び出しをまたぐ値（x19〜 に置く）など別の理由。
  - 条件がメモリを読むループも反転する（ir_dup_ok に ND_DEREF・ND_MEMBER）: 703.5 → 711.4M と増えた。`while (v->repl) v = v->repl;`
    で、本体が条件で読んだばかりの値を読み直す（読み出しの除去が戻りの辺をまたがない）。反転を効かせるには、phi をまたいで
    読んだ値を覚える（ループの頭で前任ごとに読み出しを phi にする）仕組みが要る。
- 残る差の例（get_entry_h）: GCC は早く戻る道では退避をしない（shrink-wrapping）。slimcc は入口でいつも全部を退避する。

続き（同じ日。ユーザーが「1（shrink-wrapping）と 2（戻りの辺をまたいで読んだ値を覚え、メモリを読む条件のループも反転）」を
選んだ）。先に GCC で効き目を見積もった（`-O2 -fno-inline -fno-lto` の slimcc で codegen.c をコンパイルする命令の数）:
ふつう 583.7M、`-fno-shrink-wrap -fno-shrink-wrap-separate` 594.2M（+1.8%）、`-fno-tree-ch`（ループの反転なし）600.9M（+2.9%）、
`-fno-tree-pre` 586.9M（+0.55%）。

- 1（作らなかった）: GCC の効き目の多くは、レジスタごとに退避の場所を分ける形（ir_alloc_nz では、よく通る道の x19・x20 は入口で、
  遅い道だけの x21〜x24 はその道の中で退避する）。slimcc の割り当てでは、遅い道の呼び出しをまたぐ値が入口のブロックで
  もう x19〜 にあるので、「入口から呼び出しのない道で戻るなら退避しない」形は、ir_alloc_nz・get_entry_h のような関数に
  効かない。効かせるには、生存区間を分ける（よく通る道では呼び出しで壊れるレジスタに置く）割り当てが要る。
- 2（作って戻した。build の外に差分を残していない）: ir_load_elim の終わりに、ループの頭の読み出しを、前任ごとに
  わかっている値（土台・添字が頭の phi なら、その引数に読み替えて探す）の phi にする段（ir_load_phis）を足し、ir_dup_ok に
  ND_DEREF・ND_MEMBER を足した。2 世代目の codegen.c 703.5 → 716.1M、appcount の strops 354 → 433M・qsort 604 → 618M・
  strhash 1,788 → 1,843M と悪くなった。原因: (1) 前任の読み出しの番地は畳んだ形（`[x0, #1]`）で、頭の phi を読み替えた
  番地（`[x11]`、x11 = x0 + 1）と同じ場所と見なせない。(2) 反転したループの戻りに `mov x0, x11; b` が残る
  （ir_hoist_edge_copies が動かせない形）。(3) `while (v && v->repl)` の `v != NULL` のような、前の回の値から決まる確かめが
  残る。効かせるには、番地を正規の形（土台 + 定数）にそろえて比べること、戻りの写しの置き場所、値の範囲（NULL でない）を
  前任から伝える仕組みが要る。

ここで区切った（ユーザーと合意。2 と、生存区間を分ける割り当ては、費用に見合わないので見送り）。b71d3cd のカーネルの実機
（devbench.sh、4103665 のカーネルと交互に 2 回ずつ）: parse.c 859〜860M → 859M、codegen.c 1,178M → 1,177〜1,178M で、差は
測りの揺れの範囲（2 世代目の命令の数の -0.25% は実機では見えない）。実機の compat_dev.sh すべて ok、primes 44ms・primes_mc
494ms。もっと速くするなら、よく通る小さな関数を GCC と比べて 1 つずつ直す形が、手間あたりの効き目が確か。

## 30. 二乗の和の sqrt（2026-12-22）

nbody の差はベクトル化のせいだと思っていたが、ベクトル化を切った GCC（`-fno-tree-vectorize -fno-tree-slp-vectorize`）でも
1,377M 命令で、slimcc の 1,917M よりずっと少なかった。原因は、`dx*dx + dy*dy + dz*dz` が積和命令（IR_FMADD）になってから、
引数が負にならないことの判定（ir_fp_nonneg）が FMADD を知らず、errno のための確かめと sqrt の呼び出しが残っていたこと。errno を
書きうるので、ループの外への読み出しの移動も止まっていた。FMADD（c + a*b で、a と b が同じ値か両方負にならず、c も負に
ならない）を足した。Pi 5: nbody 1,917 → 1,743M 命令、934 → 854M サイクル（-9%）。実機: 3,552 → 3,405M サイクル（-4%。mandel・matmul は同じ）。試験 gccmatch/sqrt_fma.c。

ベクトル化を切った GCC と比べると、matmul は同じ（145M）。matmul の残り（GCC 72M）だけがベクトル化による差。
**GCC との差を見るときは、ベクトル化を切った GCC とも比べる。**

## 31. 定数の割り算・float の構造体・回転・整数の積和（2026-12-22）

今までのベンチマークでは差が小さくなったので、よくありそうな計算を新しく 11 本書き（FFT・SHA・編集距離・ハッシュ表・
ライフゲーム・連立一次方程式・FIR・ヒープ・base64・レイトレーシング・数式の読み取り）、ベクトル化を切った GCC と比べた。
大きく負けていたところ:

- **小さな float・double の構造体**（`struct {float x, y, z;}` の引数・戻り値・代入。HFA）: メモリに置き、展開しても 8 バイトずつ
  写していた（レイトレーシングが GCC の 6 倍）。部品（メンバー）ごとの値として渡し・返し・写し（ir_piece_ty・
  ir_reg_piece_ty。IR_X1 は v1〜v3 も）、ir_mem2reg が浮動小数点のメンバーも値にする（場所の読み書きがどれも同じ大きさの
  浮動小数点のとき）。境界 4 の `{int, int}` も 8 バイトの語に分ける。
- **定数での割り算・余り**: いつも sdiv・udiv だった。ir_div.c（ir_div_const。簡約の 1 回目の後）が逆数の掛け算（32 ビットは
  64 ビットの mul、64 ビットは umulh・smulh = IR_MULH）とずらしに。2 のべき乗、負にならないとわかる値、0 との比べ
  （`x % 2 == 0`）は、もっと短い形。インライン展開の判断では割り算 1 つと数える（ir_div_extra）。
- **回転** `x >> n | x << (32 - n)` を ror に（IR_ROR。ビットごとの演算の入力にもまとめる: `eor w, w, w, ror #n`）。
- **整数の積和** `c + a * b`・`c - a * b` を madd・msub に（ir_fold_madd。レジスタの形が決まった後）。
- 値の幅: 定数だけずらした値（`p[0] << 16`）、相手の上位が 0 の AND（`i & (n - 1)`）で、余分な拡張を省く。

Pi 5 のサイクル（百万。前 → 後。GCC はベクトル化なし）: レイトレーシング 60.3 → 14.1（GCC 10.0）、割り算（divmod）2,179 → 604、
ライフゲーム 199 → 107（GCC 76）、SHA 78.7 → 65.0（GCC 54）、ヒープ 101 → 94（GCC 80）。ほか（blur・crc・nbody・primes・
qsort・vm など）は同じ。コンパイルの命令の数は +0.3%、カーネルは 1,989 → 1,995KB。レイトレーシング・SHA・ライフゲームは
tools/slimcc/bench に入れた。

試験: gccmatch/hfa_sroa.c、div_gen.py（cc-test の 8j。割る数を volatile から読んだ本物の割り算と比べる）。

残る差（Pi 5 のサイクルが GCC の 1.3〜1.8 倍）: 編集距離・数式の読み取り・ハッシュ表・base64・ライフゲーム。

実機（0.1.5+39、百万サイクル、前 → 後）: レイトレーシング 124 → 43、divmod 2,344 → 1,962、SHA 155 → 141、qsort 866 → 853、
ライフゲーム 378 → 372、blur・nbody は同じ。list は 1,462 → 1,556（-p 4 で 1,547〜1,572）だが、命令の違いは ldrsw が ldr w に
なった 1 つだけなので、コードではなくメモリの置き場所などによると見ている（確かめていない）。primes 44ms・primes_mc 490ms。

**Pi 5 ほど割り算が効かない理由**: A53 の割り算は商の桁数で時間が変わり、値が小さいと速い（ライフゲームは 512 まで）。定数の
割り算と本物の割り算を、値の大きさごとに実機で比べた（1 回のループの時間、ns）:

| | 値が 255 まで | 約 100 万まで | 型の上限まで |
|---|---|---|---|
| int / 10 | 10.5・10.9 | 10.5・13.9 | 10.5・16.8 |
| int % 10 | 14.5・12.9 | 14.5・15.9 | 14.5・18.7 |
| int % 256 | 8.5・12.0 | 8.5・14.7 | 8.5・17.5 |
| uint64_t / 10 | 10.5・9.9 | 10.5・12.9 | 12.5・23.7 |

（左が掛け算、右が割り算の命令。）小さな値の % 7・% 10 などだけは最大 1.6ns 遅く、ほかはほとんどの場合で速い。次の候補: 両方が
32 ビットに収まる 64 ビットの掛け算を umull・smull に（mul x より速いはず）。

## 32. 31 の続き（2026-12-22）と、GCC のコードを実機で動かす道具

**`tools/slimcc/gccbench.sh FILE.c...`**: Pi 5 の GCC のアセンブリを内蔵アセンブラで読める形にして実機で動かし、slimcc と比べる
（カーネルは送らない）。Pi 5 での差と実機（Cortex-A53）での差は違うことが多い（編集距離は Pi 5 で 1.75 倍、実機では同じ）。
**どこを直すかは、実機での差で決める。** 31 のカーネル（0.1.5+39）での実機の差: ライフゲーム 2.03 倍、ヒープ・レイトレーシング
1.36、数式の読み取り 1.32、base64 1.31、SHA 1.22、編集距離 1.00。

直したもの:

- 32 ビットに収まる入力の 64 ビットの掛け算を umull・smull に、足し算・引き算とまとめて umaddl など（IrInst の wide。
  ir_mark_low32 が決める）。入力の上位 32 ビットを読まないので、前の sxtw なども要らなくなる。
- 割り算の前の値が負にならないこと（ir_div.c の ir_lo）: あふれない足し算と、増えるだけのループの変数の下限をたどる
  （`(x + dx + W) % W`）。入れ子の phi では「途中の phi 以上」という印を別に持つ（持たずに書いた最初の版は、負になりうる
  値を負にならないとした。見直しで見つけ、div_gen.py に入れ子のループの試験を足した）。
- 別々の変数の読み書きは重ならない（ir_distinct_vars。大域変数どうし・大域と局所。weak・alias・asm の名前・同じ名前は除く）。
- 前に必ず読み書きした番地の読み出しは、ループの外に出してよい（ir_licm_load。`while (m->e[i].used …) … m->cap`）。
- 回転は、読み出しをまとめた後でも探す（ir_fold_ror。`w[i] >> 7 | w[i] << 25`）。
- 内蔵アセンブラに umaddl・smaddl・umsubl・smsubl・fcsel（試験 asm/mull.asm）。

Pi 5（百万サイクル、31 の後 → 今）: ライフゲーム 106 → 71（GCC 76）、SHA 65.0 → 58.9（GCC 54.3）、ハッシュ表 60 → 56。
コンパイルの命令の数は +0.5%、カーネルは 1,995 → 1,999KB。試験: gccmatch/loop_load.c、div_gen.py（下限・2 回読む回転）。

残る差: 数式の読み取り（大域のポインタを進めるループ。GCC は書き込みもループの外に出す。29 の「戻りの辺をまたぐ値」と同じ
仕組みが要る）、base64（関数の展開の大きさ）。

実機（0.1.5+41、百万サイクル、31 のカーネル → 今。かっこは GCC）: ライフゲーム 372 → 225（184）、SHA 142 → 130（116）、divmod
1,962 → 1,792、ヒープ 179 → 176（132）、ハッシュ表 188 → 187（151）、list 1,556 → 1,493。レイトレーシング 44（32）・数式の読み取り
117（89）・base64 80（61）・編集距離 180（180）・連立一次方程式 93（104）は同じ。primes 44ms・primes_mc 490ms、コンパイルの速さ
（front 214M・back 311M）、compat_dev.sh すべて ok。残る差の大きい順: レイトレーシング 1.36、ヒープ 1.34、base64・数式 1.31、
ハッシュ表 1.24、ライフゲーム 1.22。

## 33. ヒープとレイトレーシング（2026-12-22）

調べ方: カーネルを入れ替えずに実機で測る。slimcc -S の出力を（手で書き換えた版も）C の `__asm__` に包んで送り、cc -o して
perf で測る（gccbench.sh と同じ形）。直す前に、手で書き換えた版で効き目を確かめられる。

ヒープ（`if (c + 1 < n && h[c+1].pri < h[c].pri) c++; if (h[c].pri >= v.pri) break;`）: 分岐・キャッシュの外れは GCC と同じで、
手で書き換えて測ると、ブロックの並べ替え 175.5 → 174.3、ループの反転 → 173.1、`c++` を csel に → 165.7、さらに読んだ値も csel で
選ぶ（h[c].pri を読み直さない）→ 139.6（GCC 132、展開なしの GCC 138）。直したもの:

- if 変換（ir_if_convert）: 中身が分岐だけの腕は、ほかからも来てよい（`if (A && B) x = y;` の偽の腕は A の分岐からも来る）。
  合流の前任は 3 つ以上でもよい。値が同じ phi は数えない。
- 合流の読み出しを前へ（ir_load_pre）: 合流のブロックの読み出しの番地が phi から決まり、前任でもう読んであれば、その値
  （番地が SELECT なら、読んだ 2 つの値の SELECT）を phi でつなぐ。読んでいない前任が 1 つなら、そこで読む。ループの頭は扱わない。
- 続いた csel が同じ比較を使うとき、比べ直さない（ir_mark_fused）。
- 平方根: 分岐で負でないとわかるもの（`if (q > 0) … sqrt(q)`。ir_fp_guarded）は errno の確かめを省く。判定（ir_mark_sqrt）を
  ir_mem2reg の後にもう 1 回（`v.x * v.x + …` のメンバーが同じ値とわかってから）。

実機（カーネルを入れ替えずに、出したコードだけを比べた。百万サイクル）: ヒープ 176 → 147（GCC 132）、レイトレーシング 44 → 41
（32）。qsort・list・base64・数式・ハッシュ表・ライフゲーム・SHA は同じ。

レイトレーシングの残り: GCC は 1 か所からしか呼ばれない static の関数（hit）を展開する（展開なしの GCC は 51 で、slimcc より遅い）。
slimcc は関数を読んだ順に出すので、呼ぶ所が 1 つとわからない。

カーネルを入れ替えた後（0.1.5+43、実機）: ヒープ 147、レイトレーシング 41、primes 44ms・primes_mc 490ms、compat_dev.sh すべて ok。
カーネルの中のコンパイラは、front 214 → 215M、back 319 → 325M（約 2%）。

遅くなったように見えたものの調べ（2026-12-23）:

- list（1,493 → 1,512〜1,569）・divmod（1,792 → 1,793〜1,838）: コンパイラの出力は前と 1 行も変わらない。divmod は同じプログラムを
  続けて動かすだけでこの幅で揺れる。list は L2 の外れ 2,000 万回（メモリの待ち）で決まる。コンパイラの変更のせいではない。
- back の 2%: 新しい段の時間でも csel のせいでもない。前と今のソース・コンパイラを組み合わせて作った slimcc を Pi 5 で比べると、
  csel が増えたコードはコンパイラの命令の数を 0.3% 減らす。増えたのは、if 変換で emit32（内蔵アセンブラの小さな関数）が縮み、
  インライン展開の上限（12 命令）を下回って、呼び出し元に展開されるようになったから。asm_insn.c の機械語が 3.5% 大きくなり、
  それをコンパイルする命令も 3.6% 増えた。ほかのファイルは 0.1% 前後（35 ファイルの合計で 0.29%）。devbench・dev の「back」は
  asm_insn.c を含むので、大きく見えた。直すものはない。
- 教訓: slimcc 自身のソースで速さを比べるときは、機械語の大きさ（size）も一緒に見る（仕事の量が変わっていることがある）。

わかっていないこと: 入れ替えた直後の gccbench.sh で 1 度だけ、レイトレーシングが 500（ふだんの 12 倍。2 回動かした両方が遅かった
ことになる）と出た。同じ並びで 5 回（うち 2 回は再起動の直後）、単独でも何度か流して、いつも 41。そのときの生の記録は残って
いない。また出たら、perf の命令の数・キャッシュの外れを一緒に取る。

試験: merge_gen.py（cc-test の 8k）、gccmatch/sqrt_guard.c。merge_gen.py は最初、添字がどれも `& 63` で ir_load_pre が 1 度も働かず、
書き込みを無視する誤りを入れても通った。**乱数の試験を足したら、わざと誤りを入れて見つかるかを確かめる。**

## 34. base64 と数式の読み取り（2026-12-23）

33 と同じやり方（直す前に、手で書き換えた版を実機で測る）。gccbench.sh の `ASMSLIM=1` は、slimcc の側も Pi 5 の cc/slimcc の
出力を送る（カーネルを入れ替える前に測れる）。

- **`__attribute__((always_inline))` が効いていなかった**（前からの不具合）: 前処理が知らない属性として捨てていた
  （pp_attr.c）。11-06 からある「always_inline は 150 命令まで」が一度も使われていなかった。渡すようにした。`__has_attribute` の答えは
  0 のまま（必ず展開されるとみなすヘッダーがある）。
- ループの中から呼ぶ、呼び出しもループも持たない関数は、40 命令まで展開する（ir_inline_limit。ほかは 12 のまま）。1 文字を値に直す
  関数など。.text +0.24%。ループを持つ関数も入れた版では strops の wc が 5% 遅くなった（レジスタが足りなくなる）。
- **小さなフレーム**（ir_emit_fn2 の ir_small_frame）: フレームが 496 バイトまでで alloca・インラインアセンブリのない関数は、
  `stp x29, x30, [sp, #-N]!`・`mov x29, sp` で入り、`ldp x29, x30, [sp], #N` で出る（GCC と同じ形）。前は sub sp・mov sp が 1 つずつ
  多かった。フレームの番号は「x29 を頭に置いたとき」のまま、出すときに ir_fofs で読み替える。数式の手で書いた版で 109.6 → 100.6。
  カーネルが 28KB 小さくなった。
- 浮動小数点の呼び出しの結果・return する値・引数を、v0〜v7 のまま使う（ir_fpfix.c）。割り当ての後で、間に v0 を壊すものがなければ
  置き直す。あわせて、まとめたい相手がまだ決まっていないとき、相手の相手のレジスタを見る（浮動小数点だけ。整数にもすると sha の
  割り当てが変わった）。

実機（出したコードだけを比べた。百万サイクル。GCC）: base64 80 → 65（61）、数式 117 → 110（90）、ヒープ 147 → 144（132）、
レイトレーシング 41 → 40（32）。ほかは同じ。

カーネルを入れ替えた後（0.1.5+46、実機）: 上の表と同じ値。カーネルの中のコンパイラは front 215 → 211M、back 325 → 320M。zstd の展開
177 → 152M（入力はそのときのカーネルで、後のほうが 1.4% 小さい）、圧縮（-3）455 → 457M、xz はほぼ同じ。primes・primes_mc・qsort・
blur・nbody は同じ。compat_dev.sh すべて ok。

数式の残り: 大域変数 p をループの間レジスタに置く（GCC の store motion）は、手で書いた版で 2〜4%。書き戻しを減らすだけなら安全だが、
ループを 1 回も回らない道で書いてはいけない（ほかのスレッドの書き込みを消しうる）。

見送り: ループの頭を 8 バイトにそろえる。sha は 134 → 130 になったが、qsort +2%・life +1.3%（全体を 1 命令ずらしても同じ向き）。
sha の 130・134 は、関数の前にある命令の数の偶奇で決まる（置き場所を比べるときは 4 バイト単位でもずらす）。

試験: fpcall_gen.py（cc-test の 8l。GCC の .o と混ぜてもつなぐ）、always_inline.c（8m）、gccmatch/fp_v0.c。わざと入れた 4 種類の
誤りを見つけることを確かめた。短い関数の試験は volatile の関数ポインタから呼ぶ（このころ slimcc は noinline を見ていなかった。36 から効く）。

## 35. ベクトル化（2026-12-23。作り方の案は合意済み。段階 1〜4 が済み）

実機で、よくある配列のループ 12 種類（4,096 要素、L1・L2 に入る大きさ）を測った（`tools/slimcc/vecbench/run.sh`）。
gcc はベクトル化なし、gcc-vec は GCC -O3 のベクトル化あり。1 要素あたりのサイクル:

```
saxpy   slimcc 11.53  gcc 12.01  gcc-vec  3.77 cyc/elem  slim/vec x3.1
fadd    slimcc  9.63  gcc 10.11  gcc-vec  3.81 cyc/elem  slim/vec x2.5
dscale  slimcc  7.52  gcc  8.02  gcc-vec  4.52 cyc/elem  slim/vec x1.7
iadd    slimcc  5.53  gcc  7.29  gcc-vec  2.96 cyc/elem  slim/vec x1.9
isum    slimcc  3.51  gcc  3.01  gcc-vec  1.26 cyc/elem  slim/vec x2.8
idot    slimcc  5.52  gcc  5.03  gcc-vec  1.79 cyc/elem  slim/vec x3.1
imax    slimcc  3.01  gcc  4.01  gcc-vec  1.76 cyc/elem  slim/vec x1.7
u8avg   slimcc  6.01  gcc  8.01  gcc-vec  0.57 cyc/elem  slim/vec x10.5
u8sum   slimcc  2.51  gcc  3.01  gcc-vec  0.82 cyc/elem  slim/vec x3.1
u8xor   slimcc  4.51  gcc  6.01  gcc-vec  0.51 cyc/elem  slim/vec x8.9
i2f     slimcc 11.02  gcc 12.02  gcc-vec  3.26 cyc/elem  slim/vec x3.4
fdot    slimcc  6.03  gcc  5.04  gcc-vec  5.79 cyc/elem  slim/vec x1.0
```

- ベクトル化しない GCC とは同じくらい。ベクトル化すると 1.7〜10 倍。u8 のループがいちばん効く。
- fdot（浮動小数点の合計）は、足す順番が変わると答えが変わるので、GCC も -ffast-math なしではしない。
- 前の結論「matmul だけ」は、当時のベンチマークにこの形のループが少なかったため。

案（段階）:
1. 内蔵アセンブラに命令を足し、中間表現に 128 ビットの値を足す。いちばん内側の、回数を先に計算できる数えるループだけを、
   4 バイトの整数・float と 8 バイトの double の、続いた番地の読み書きと + - * で。配列どうしが重なるかを実行の前に調べ、
   重なるか回数が少なければ今のループを使う。余りも今のループで。
2. 整数の合計・積和・最大・最小、int と float の変換。
3. 1・2 バイトの要素（広げる・狭める）、ビット演算とずらし。
4. 外側のループの値を使う形（matmul）と、選ぶ形（if の入った本体）。

しないもの: 浮動小数点の合計、表で引くような番地、呼び出しのある本体。

### 段階 1（2026-12-23）

`cc/ir_vec.c`（流れ）・`ir_vec_plan.c`（本体を調べて計画に）・`ir_vec_addr.c`（番地を 1 次式に）。`-fno-tree-vectorize` でしない。

- **どこで**: 中間表現を作るとき（ir_for）。構文の木を調べて、扱える本体なら、今のスカラーのループの前にベクトルのループを
  置く。扱えなければ何も出さない。短いとき・重なるとき・残りは、今のループがそのまま受け持つ。
- **扱う本体**: 続いた番地の int・unsigned・float・double の読み書き、`+ - * & | ^ ~` と符号の反転、ループの中で変わらない式、
  本体の中で先に代入してから使う変数（その最後の値はスカラーの 1 回が決めるので、1 回は残す）。
- **答えを変えない**: 積和（fmla）にまとめるのは、スカラーでまとめるところだけ（ir_fp_contract_match を共有）。a*b - c は c の
  符号を反転して fmla に。
- **重なり**: 1 回に進む量 W（32 バイト）の中で順が入れ替わるのは、前に出てくる読み書き X と後の Y で 0 < Y - X < W のとき
  だけ。仲間（番地の差が定数）の中はコンパイルのとき、ほかは実行のときに比べ 1 つで調べる。別々の配列の変数なら調べない。型の違う
  読み書きも調べる（共用体のメンバー。gccmatch/vec_union.c）。
- **2 つ並べて**: 16 バイトを 2 つずつ計算する（VEC_IL）。A53 の浮動小数点の待ち（4・8 サイクル）が埋まり、GCC より速い。
- **値の持ち方**: IR_VEC（計算の種類は imm）と、大きさ 16 の読み書き。レジスタは浮動小数点と同じ組（fsz 16）。v8〜v15 は
  下位 64 ビットしか残らないので、呼び出しをまたぐベクトルの値は作らない。
- **命令の並べ替え**: ベクトルの命令も並べ替える。遅れは実機で測った（sched_table.c・sched_ops.c）。
- **カーネルの os/ ではしない**（KSLIM_OSFLAGS）: MMU を有効にする前は、境界のそろっていない 16 バイトの読み書きが例外になる。
- 内蔵アセンブラに fadd・fsub・fmul・fdiv・fmla・fmls・fneg・mul・mla・mls・neg・mvn（ベクトル）。

実機（4,000 要素、1 要素あたりのサイクル。前 → 後、GCC -O3 のベクトル化）: saxpy 11.5 → 2.3（3.8）、float の足し算
9.6 → 3.1（3.8）、double の定数倍 8.1 → 2.9（4.9）、int の足し算 5.5 → 3.1（3.0）。8 要素でも 1.5〜3 倍。
ふつうのコードのコンパイルの時間は変わらない。

試験: vec_gen.py（cc-test の 8n。重なり・ずれ・条件・途中の変数・構造体・2 次元の配列。わざと誤りを入れた 8 通りの写しを
見つける）、asm/neon.asm。

気をつけること: 回数・係数が大域変数やメンバーにあると、ループの中で変わりうるので扱わない（段階 4 で、型の違う書き込みなら
変わらないとみなすのが候補）。

### 段階 2（2026-12-23）

- **まとめる変数**（VecRed）: 整数の合計（`s += x`・`s -= x`・`s = s + x`。値が掛け算なら mla・mls）と最大・最小（`if (x > m) m = x;`、
  `m = x > m ? x : m`）。ベクトルの変数を並べる数だけ持ち、終わりに 1 つにして addv・smaxv など。浮動小数点の合計は、足す順番で
  答えが変わるのでしない。
- **要素ごとの最大・最小**（`x[i] > y[i] ? x[i] : y[i]`。整数だけ）、**int・unsigned と float の変換**、**ループの変数の値**
  （`a[i] = i * 3`。{V, V+1, V+2, V+3} から始めて 1 回ごとに足す）。
- ループをまたぐベクトルの値は、型の大きさを 16 にした変数を ir_read_var・ir_write_var で合流させる。

実機（vecbench、4,096 要素、1 要素あたりのサイクル。前 → 後、GCC -O3）: int の合計 3.5 → 0.8（1.3）、int の積の合計 5.5 → 1.5
（1.8）、int の最大 3.0 → 1.1（1.8）、int → float に掛け算 11.0 → 1.9（3.3）。

見つけて直した前からの不具合: 積和の足す側（IrInst の c）が、作る間に置き換わった合流のままになり、内部エラーで止まった
（`unsigned` のループの `p[i] = a * a - b` で a・b が変わらないとき。ir_resolve_operands。gccmatch/fma_loop.c）。

試験: vec_gen.py の gen_red、gccmatch/vec_reduce.c。

### 段階 3（2026-12-23。1・2 バイトの要素）

- 整数の計算は、**レーンの幅**（1・2・4 バイト）を選んでする。C では int に広げて計算するが、+ - * & | ^ ~ と左シフトの結果の
  下 w バイトは入力の下 w バイトだけで決まるので、書き込む幅のままでよい。右シフト・最大・最小・割り算・広げる変換は値その
  ものが要るので、**値の範囲**（ir_vec_range）が収まる幅で計算してから狭める（uzp1・shrn）。
- `(a + b) >> 1`・`(a + b + 1) >> 1` は uhadd・urhadd。1・2 バイトの合計は uaddlp・uadalp で足しながら広げる。
- 1 回に進む数（P->block）は、いちばん狭いレーンのベクトルが 1 本以上、いちばん広いものが 2 本以上になる数。
- 要素の大きさの違う配列どうしの重なりは、全体が離れているかを実行のときに調べる。

実機（vecbench、1 要素あたりのサイクル。前 → 後、GCC -O3）: u8 の平均 6.0 → 0.51（0.57）、xor 4.5 → 0.45（0.51）、合計
2.5 → 0.63（0.82）、最大 3.0 → 0.23（1.01）、s16 に掛けてずらす 7.0 → 1.6（1.6）、u8 の合成 `(x * k + y * (255 - k)) >> 8`
8.0 → 2.1（1.3。GCC は 2 バイトのまま計算する。範囲の見積もりが積ごとで、和が 255 * 255 に収まることを見ていない）。

試験: vec_narrow.py（cc-test の 8n）、gccmatch/vec_narrow.c。

### 見つけて直した不具合: まとめた後の、32 ビットで読んでよいかの判定（2026-12-23）

vec_narrow.py が見つけた、**スカラーのコードの**誤った答え。比較・0 との比べ・int の右シフトを w レジスタで読んでよいかを、命令を
出すときに ir_fits で判定し直していた。その前の ir_fold_shifted が入力を付け替えるので、判定が変わっていた:

- `((unsigned long)a | (unsigned long)b << 32) != 0`（a・b は unsigned）が、下の 32 ビットだけを比べていた（2026-12-18 のずらした
  入力から。12-19 までに公開した版にもある）。
- `(a * b + c) >> 8`（int、負の値）が、上の 32 ビットを 0 とみなしていた（2026-12-22 の madd から）。

ir_mark_low32 で 1 回だけ判定して命令に覚える（IrInst の w32）。直す前後の出すコードを比べると、カーネル・C ライブラリ・/usr/lib の
2,180 ファイルほどのうち変わったのは 4 つ（os/slimcc/cache.c、os/libc/ldtoa.c の long double の読み込み、cc/ld_input.c、curl の
hash.c）。試験 gccmatch/fused_width.c。教訓: 入力の形から決めた性質は、入力を付け替える段の前に決めて覚える。

### 段階 4（2026-12-23。選ぶ形と、変わらないメモリの値）

- **比較**は、成り立つレーンが全部 1 のマスク（cmgt・cmhi・cmeq・fcmgt など）にする。`&&`・`||`・`!` はマスクの and・or・not。
  `?:` は bsl。`if` の中は、マスクを持って文をたどる: 整数の合計は成り立たない所で 0 を足し、この回に先に代入した変数は前の値と
  選ぶ。両方の腕で同じ所に書く `if`・`else` は `?:` に直す。
- **腕は両方とも計算する**ので、しないもの: 条件の中だけの読み出し（読めない番地かもしれない。同じ所を必ず読み書きしていれば
  よい）、条件の中だけの書き込み（書かないはずの所に書くと、ほかのスレッドの書き込みを消しうる）、腕の中の浮動小数点の計算
  （例外の印が変わる）。どれも GCC の既定と同じ。
- **変わらないメモリの値**（P->invload）: `a[i][k]`（j のループの中）・`m->k`・回数の `m->n`・配列の先頭の `m->d`。前に 1 回だけ
  読み、書き込む範囲と重ならないことを実行のときに調べる（重なればスカラー）。
- 式を節にする所を ir_vec_expr.c、値の範囲を ir_vec_range.c に分けた。

実機（vecbench。前 → 後、GCC -O3）: 行列の掛け算 64×64（i・k・j の順）14.4 → 2.6（3.6）、文字を数える 3.5 → 0.8（1.0）、
しきい値 4.5 → 1.3（1.6）、負を 0 に 7.0 → 1.5（2.0）、正だけの合計 3.5 → 1.4（1.5）。

試験: vec_cond.py（cc-test の 8n の c）、gccmatch/vec_if.c。

### 続き: 合成の幅、飛び飛びの並び、内側にループのある形（2026-12-23）

- **合成の幅**（ir_vec_int_shr）: 右へ k ビットずらした結果の下 w バイトだけが要るなら、入力も下から k + 8w ビットだけでよい。
  `(x * k + y * (255 - k)) >> 8` を u8 に入れる形は 2 バイトのまま計算する（GCC と同じ）。
- **飛び飛びの並び**（VecGroup の m）: 1 回に要素 2〜4 個分進む番地（`s[i * 3 + 1]`・`p[i].x`・`i += 3` のループ）を ld2〜ld4・
  st2〜st4 で。1 つの仲間は、同じ m 個の並びの中にある、大きさの同じ要素だけ。書くのは m 個すべてに 1 回ずつ書くときだけ
  （st は並びを丸ごと書くので、書かないはずの所を壊さないように）。並びの終わりの要素を読まない（赤だけを取り出すなど）ときは、
  配列の外を読まないようにスカラーを 1 回残す。ほかの配列との重なりは、全体が離れているかで調べる。
  - 命令は続いた番号のレジスタが要るので、作業用の v29〜v31 に読んですぐ写す。4 個のものがある関数では v28 も割り当てない
    （ir_has_ld4）。
- **内側にループのある形**（ir_vec_nest.c）: `for j { s = 0; for k s += a[i][k] * b[k][j]; c[i][j] = s; }` の j を何要素かまとめて
  進める。ループの順は入れ替えない。1 要素ごとに見れば足す順番は同じなので、浮動小数点の合計でも答えは変わらない。行列の掛け算の
  ほか、畳み込み（`t += s[i + k] * h[k]`）も。内側の回数は外側の変数によらないこと、番地は内側の変数の 1 次式であることが条件で、
  1 次式なら始めと終わりの番地の間に全部入るので、書き込みとの重なりはその範囲で調べる。
- **スカラーを 1 回残すかどうか**: 本体の中の変数でも、本体の中で宣言したもの（Obj の loop）なら後で読めないので、残さない。

実機（vecbench。1 要素あたりのサイクル。前 → 後、GCC -O3）: 合成 8.0 → 1.3（1.3）、行列の掛け算 64×64（i・j・k の順）7.9 → 1.8
（5.3）、16 個の畳み込み 9.5 → 2.3（1.3。GCC は内側を全部開いて係数をレジスタに置く）、RGB を灰色に 13.0 → 2.0（1.6）、RGB の
赤と青の入れ替え 8.0 → 1.4（1.0。GCC は tbl）、座標の組 25.0 → 6.0（6.5）。コンパイルの時間は変わらない。

試験: vec_stride.py・vec_nest.py（cc-test の 8n の s・k）、gccmatch/vec_stride.c（配列のすぐ後ろを読めないページにする）、
asm/neon.asm。わざと誤りを入れた 16 通りの写しのうち 14 を見つける（残りの 2 つは、重なりの調べを広くするものと、飛び飛びどうしの
重なりを続いた番地と同じ規則で調べるもの。答えの変わる例は作れていない）。

## 36. 浮動小数点の計算（2026-12-23）

nbody が GCC -O2 の 1.08 倍、マンデルブロ集合 1.28 倍、FFT 1.65 倍だった差を縮めた。命令の数よりも、待ち（足し算 4、積和 8、平方根・
割り算 19〜22 サイクル）を埋められているかで決まる。

- **レジスタを割り当てる前の並べ替え**（ir_presched.c）: 割り当ての後の並べ替えは、同じレジスタの使い回しに縛られて動かせない。
  ループの中の、浮動小数点の計算が 2 つ以上あるブロックだけ、値の依存と番地の重なりだけを守って並べる。同時に生きる値の数に上限を
  置き、模型で速くならなければ元の順のまま。
- **となりへの書き込みを stp に**（ir_rec.c の ir_pair_stores）: A53 では stp は str 1 つと同じ 1 サイクル（実測。ldp は ldr 2 つと
  同じなのでしない）。**volatile・アトミックの書き込みはまとめない**（IrRec の vol。周辺機器のレジスタ。試験 volatile_pair.c）。
- **同じ計算をまとめる**（ir_cse_fp）: 丸めモードを変えうるのは関数の呼び出しとインラインアセンブリだけなので、「最後にそれを通った
  所」（時期）が同じ計算だけをまとめる。fesetround をまたいでまとめないので、答えは変わらない。
  - 合流した値の計算が、どの前任でも済んでいれば、結果のほうを合流させる（`while (x * x + y * y < 4)` の判定の x * x を次の回で使う）。
- **積和にまとめるのを後で**（ir_fuse_fma）: 上の後で、積の使い所が 1 つのときだけ。先にまとめると、同じ掛け算が積和の中に隠れて
  2 回計算していた。積和のまとめ方が変わるので、既定の設定（GNU の規格）では最後の桁が変わることがある（GCC との違いと同じ種類）。
- **2 のべき乗で割るのを、逆数の掛け算に**（ir_fp_recip。ベクトルも）: 逆数が正確に表せるときだけ。どんな値でも結果は同じ。
- **`noinline` が効くように**（それまでは読み捨てていた）。

| 実機（百万サイクル） | 前 | 後 | GCC -O2（ベクトル化なし） |
|---|---|---|---|
| nbody | 3408 | 3187 | 3168 |
| mandel | 847 | 643 | 660 |
| fft | 121 | 76 | 73 |
| lu | 102 | 94 | 186 |
| matmul | 147 | 136 | 215 |
| ray | 40 | 40 | 32 |

コンパイルの時間は変わらない。残る差は ray: GCC は、ループを持つ関数 hit を丸ごと呼び出し元に展開している。

### 見つけて直した不具合（前からのもの。2026-12-19 の公開版にもある）

入れ子のループで、内側のループの前に新しく作ったブロック（ir_preheader）を、外側のループのブロックに数えていなかった。そこに出した
計算が「外側のループの外で決まる値」に見え、それを使う計算を、値が決まるより前に動かしていた（まだ何も入っていないレジスタを読む。
構造体の配列の、ほかの要素を読んだ）。内側のループの条件が、外側の変数によらない分岐のときに起きる。試験 gccmatch/licm_nest.c。

試験: fp_gen.py（cc-test の 8o。乱数の式と、重なりうる読み書き・分岐・ループ・丸めモードの変更。上の不具合はこれで見つかった）、
gccmatch/fp_reuse.c、volatile_pair.c（8p）、noinline.c（8m）。わざと誤りを入れた 13 通りの写しを、すべて見つける。

## 37. 文字列をたどるループ（2026-12-23）

strops（単語を数える・大文字にする）が GCC -O2 の 1.62 倍かかっていた。命令の数ではなく、読んだ文字を待つ時間と、分岐の読み違いだった。

- **条件がメモリを読むループの反転**（ir_rotate.c）: `while (*p)` の条件を、終わりの処理のブロックに写す。読み出しと、それを使う判定の
  間に、ほかの計算を入れられる。`p++` の後の `*p` は、足す前の番地から `[p, #1]` で読む。構文から作るときの反転（ir_loop.c）は、
  メモリを読む条件ではしない（本体の同じ読み出しを省けなくなる）ので、読み出しを省いた後の SSA の上でする。
- **入れ子の if を 1 つの csel に**（ir_ifcvt.c の ir_ifcvt_nested1）: `if (a) if (b) n++;` と `if (!a && !b) n++;` を cmp・ccmp・csinc に。
- **csinc・csinv・csneg**（ir_fuse.c の ir_fold_select）: 選ぶ値の片方が x + 1・~x・-x なら、選ぶ命令の中で計算する。
- **値として使う !x** は、x が 0 か 1 なら eor 1 つに（前は cmp と cset）。
- **下位 32 ビットの印**（ir_mark_low32）: 来る値がどれも広げてある phi からは印を外す。残っていると、反転した
  `while (a[i] < p) i++;` の足し算が add w と sxtw の 2 つになり、qsort が 7% 遅くなった。

| 実機（百万サイクル） | 前 | 後 | GCC -O2（ベクトル化なし） |
|---|---|---|---|
| strops | 354 | 217 | 218 |
| qsort | 846 | 813 | 779 |

ほかのベンチマークは変わらない。コンパイルの命令の数は 0.3〜0.9% 増えた（Pi 5 の GCC で作った slimcc）。

試験: scan_gen.py（cc-test の 8r。乱数で作ったループと入れ子の if。種 40 通り・4,800 個の関数で GCC と同じ）。

## 38. 割り算・余りと、小さなループを全部開く（2026-12-23）

- **n % 10 を msub に**（ir_mark_muladd）: 10 の掛け算は「add ・lsl」の 2 命令になり、引き算と合わせて 3 つだった。定数をレジスタに
  置いて msub 1 つにする（実機で 2 サイクル速い。9 や 3 のように add 1 つで済む掛け算は同じ速さなので、そのまま）。x * 10 + y も madd に。
- **ループの戻りの写しを、値での分岐（cbz・tbz）でも分岐の前に**（ir_hoist_edge_copies）: 前は比べ（cmp）のときだけだった。写しが
  書くレジスタを分岐が読むときは寄せない。`while (v)` の 1 回の分岐が 2 つから 1 つになる。
- **回数の決まった小さなループを全部開く**（ir_unroll_full.c）: 8 回まで、入れ子も。ループの変数が定数になり、`if (dx || dy)` のような
  条件や添字の計算が畳まれる。開いた後の大きさは、ほかのループの中なら 500 節点、外なら 150 節点まで。`-fno-unroll-loops` でしない。
- **ループの外に出す浮動小数点の読み出しは 6 個まで**（IR_LICM_FLOADS。ほかの計算の 12 個とは別に数える）: 開いたループでは読み出しが
  たくさん出て、作るのに 3 命令かかる定数が出られなくなっていた（filter が 73 → 82 に遅くなった。今は 76）。

| 実機（百万サイクル） | 前 | 後 | GCC -O2（ベクトル化なし） | GCC -O3 |
|---|---|---|---|---|
| divmod | 1771 | 1346 | 1274 | 1278 |
| life | 225 | 48 | 184 | 41 |
| filter | 73 | 76 | 93 | 54 |

life で GCC -O3 が速かったのはベクトル化ではなく、3×3 のループを全部開いていたため。コンパイルの命令の数とコードの大きさは変わらない。

試験: gccmatch/divmod_loop.c、full_gen.py（cc-test の 8s。種 60 通り・6,000 個の関数で GCC と同じ）。

## 39. 光線の計算（2026-12-23）

ray が GCC -O2 の 1.24 倍かかっていた。時間の 6 割が、ループを持つ関数 hit で、呼ぶたびに浮動小数点のレジスタ 7 個を退避していた。

- **ループを持つ static の関数も、最初の 1 か所だけ展開**（IR_INLINE_SIZE_ONCE。80 命令まで）: ループの中から呼ぶ、呼び出しを持たないもの。
  1 か所からしか呼ばれなければ、コードは増えない（元の関数を出さない）。後で呼ばれるかはまだわからないので、1 か所だけにする。
  コンパイラ自身のコードは 0.3% 増えた。
- **浮動小数点の計算をループの外へ**（ir_licm_fp_op。4 個まで）: ループに入れば必ず通るブロックの + - * / と変換だけ。呼び出しのある
  ループは扱わないので丸めモードは変わらず、しないはずの計算で例外の印が立つこともない。
- **1.0 の掛け算と、正確に表せる float の定数の積を畳む**（ir_simplify_fmul）: 展開した関数に渡した定数など。
- **構造体の配列の番地**: 強度の削減（ir_strength.c）が、2 のべき乗を掛ける形（ずらす命令になっている）も扱う。
- 全部開くループ（38）では、関数の呼び出しを 30 節点と数える（呼び出しを含む大きな本体は開かない）。

実機: ray 40 → 34M サイクル（GCC -O2 32、-O3 29）、mandel 643 → 633。

試験: licm_fp.c（cc-test の 8t。例外の印・丸めモードも GCC と同じ）。

## 40. SHA-256 の形（2026-12-23）

- **同じ配列を、添字を定数だけずらして読む**（ir_sr_offsets）: `w[i - 15]`・`w[i - 2]`・`w[i - 7]` のように、ずらし方の違うものが 3 つ以上
  あれば、進めるポインタ 1 つから `[p, #-60]` の形で読む。添字の引き算がなくなる。
- **a & ~b・a | ~b・a ^ ~b を bic・orn・eon に**（ir_fold_not）、**(a & b) ^ (a & c) を a & (b ^ c) に**（ir_fold_distrib。| も）。
- **戻りの写しのブロックをループの頭のすぐ前に**（ir_place_edge_copies）: a〜h を入れ替える 8 つの写しは、抜けた先でも写す前の値を
  使うので分岐の前に寄せられない（37 の前からある ir_hoist_edge_copies）。頭の前に置いて `b.lt 写し` にし、1 回ごとの分岐を
  1 つ減らす。寄せる写しの数の上限も 4 → 8。
- 値の幅の判定（ir_fits_r）は、ずらす・反転する形にまとめた後の AND・OR・XOR の b を見ない（判定が誤りうるところ。誤った答えに
  なる例は作れていない）。

実機: sha 124 → 107M サイクル（GCC -O2 116、-O3 101）。

試験: offset_gen.py（cc-test の 8u。種 60 通り・6,000 個の関数で GCC と同じ）、gccmatch/fused_fits.c。教訓: 試験を作るとき、-fwrapv を
付けた -fsanitize=undefined は符号つきのあふれを調べない。

## 41. 並べ替え（クイックソートの形。2026-12-23）

- **読むだけのループを挟んでも、読んだ値を使い回す**（ir_loadelim.c の ir_avail_loop）: `while (a[i] < p) i++; while (a[j] > p) j--;` の後の
  入れ替えで、a[i] を読み直していた（ループの頭では、戻りの前任がまだなので、わかっていることを全部捨てていた）。ループの中の命令を
  見て、書き込みで変わりうるものだけを捨てる。小数の値は持ち越さない（filter でレジスタが足りなくなり 76 → 80 に遅くなった）。
- **足したばかりの添字で読む条件**（ir_strength.c の ir_sr_early_loads）: `i++; x = a[i]; x < p で戻る` を、ずらした土台（a + 1）と
  足す前の添字で読み、足すのを後に回す。A53 は番地に使う値を 1 サイクル早く要るので、足し算の結果を待っていた。読んだ値で
  分岐を決めるときだけ（展開した crc のループでは、並べ替えがもう待ちを埋めていて、339 → 360 に遅くなった）。

実機: qsort 813 → 801（1 つ目）→ 719M サイクル（2 つ目。GCC -O2 779）。時間の大部分は分岐の予測の失敗（1 回の並べ替えで 3,300 万回）
なので、これより先は分岐をなくす形（csel での分け方）になる。ループの頭をそろえるのは、効かないか遅くなった。

試験: reload_gen.py（cc-test の 8v）。

## 42. 桁を取り出すループ（2026-12-23）

`while (v) { s += v % 10; v /= 10; }` は、命令を減らしても（写しをなくす・余りを足し算で・v > 9 で先に分岐）速くならなかった。1 回ごとの
割り算（umull・lsr）が、前の回の答えを待つため。

- **2 回分ずつ回す**（ir_loop.c の ir_unroll_div）: 条件が v を見て、本体の文か増やす式が v を定数（2 のべき乗でないもの）で割る
  while・for・do を、`while (条件) { 本体; if (!条件) break; 本体 }` に。関数を呼ぶ本体・大きな本体はしない。
- **続けて割る計算をまとめる**（ir_div.c の ir_div_chain）: `(y / c1) / c2` を `y / (c1 * c2)`、`(y / c1) % c2` を
  `y / c1 - y / (c1 * c2) * c2` に。新しい割り算は前の割り算と並べて始める（すぐ抜けるときは、使わない計算が 2 命令残る）。

実機: divmod 1,349 → 979M サイクル（GCC -O2 1,272）。手で書いた 4 回分の形なら 825 だが、コードが大きくなるので 2 回分まで。

試験: digit_gen.py（cc-test の 8w。種 60 通り・6,000 個の関数で GCC と同じ）。

## 43. 光線の計算: 別々の判定を重ねる（2026-12-23）

命令を減らしても（ldp・積和にまとめる）速さは変わらず、GCC も slimcc も、前の計算の答えを待つ時間で決まっていた。4 つの球の判定を
重ねて始められるようにした。

- **まっすぐ続くブロックをつなぐ**（ir_cleanup.c の ir_merge_blocks）: 関数をその場に展開した続きなどが細かく分かれたままで、割り当ての
  前の並べ替えが 10 命令ずつしか見ていなかった。最適化の前と後の 2 回。コンパイル自体も 1〜1.5% 軽くなった。
- **何も出さずに飛ぶだけのブロックを並びから外す**（ir_outssa.c の ir_drop_empty_blocks）: 間に挟まると、b が 1 つ余っていた。
- **ループの外でも、小数の計算が 4 つ以上あるブロックは並べ替える**（ir_fp_block）。
- **if の合流の後で必ず通る小数の計算を、if の前に寄せる**（ir_hoist.c の ir_hoist_joins）: `A; if (a > 0) …; B; if (b > 0) …` を
  `A と B; if (a > 0) …; if (b > 0) …` に。必ず通る計算だけなので余分にはならない。読み出しは、if の中の書き込みと重ならないとき
  だけ。分岐を決める比較は分岐のすぐ前に置き直す（離れると cset と cbz になる）。
- **全部開くループの大きさの数え方**（ir_full_call_size）: sqrtf などは 2、その場に展開する小さな関数はその大きさ。大きな static の関数を
  呼ぶループは開かない（展開は最初の 1 か所だけなので、残りが呼び出しになる。開いたら 28 → 33 に遅くなった）。

実機: ray 34 → 28M サイクル（GCC -O2 32）、fft 76 → 74（同 73）、filter 76 → 73（同 93）。

試験: join_gen.py（cc-test の 8x。種 40 通り・2,400 個の関数で GCC と同じ）。

検証で見つけて直した不具合（どちらもコミットの前）: (1) 並びから外したブロックへの分岐が残った。ir_thread が空のブロックを 8 つまでしか
たどらず、ちょうど 8 つ目で止まった先が外したものだった（2 世代目のリンクで見つかった。乱数の試験では出なかった）。最後までたどる。
(2) fesetround の呼び出しをまたいで小数の計算を寄せていた（8o で見つかった）。if の中に呼び出し・インラインアセンブリがあれば
寄せず、合流の後の呼び出しより後ろのものも動かさない。**ブロックの並び・計算の順を変えたら、検証一式の前に、cc-test と
2 世代目（自分のコンパイル）を先に流す**。

## 44. 連結リスト（2026-12-23）

list.c（20 万個・11MB）は、1 つの要素ごとに L2 のミスが 1 回あり、メモリの速さで決まる。GCC のループをそのまま移しても 1,567、
`prfm` で次の要素を先に読んでも 1,573〜1,583 で、1.02 倍は縮まらない。キャッシュに入る大きさ（300・5,000 個）では 0.93 倍。
差があったのは、探す・逆順にするループだった。

- **次の番地を同じレジスタに受ける**（ir_outssa.c の ir_split_chase）: `q = p->next; p->next = prev; prev = p; p = q` は、p = q の mov を
  待って次を読んでいた。前の p を頭で写しに移すと、mov の数は同じで、読み出しから読み出しへ直接つながる。
- **ループの途中に挟まった、外のブロックを後ろへ**（ir_gen.c の ir_move_exits）: `if (見つけた) { …; break; }` の中など。
- **合流の値は、コピーをなくせるレジスタを先に**（ir_pick_wanted）: ループの後の呼び出しの引数のレジスタを先に選び、1 周ごとの mov が
  残っていた。

実機: 逆順 72 → 57M サイクル（GCC -O2 63）、探す 159 → 152（同 154）。

試験: chase_gen.py（cc-test の 8y。種 40 通り・3,200 個の関数で GCC と同じ）。

## 45. FFT（2026-12-23）

`for (k = 0; k < half; k++)` の中で `re[i + k + half] = …` と書いた後、`re[i + k]` を読み直していた（GCC も同じ）。ループの中なら
half > k >= 0 なので half は 1 以上で、2 つは別の要素。そうとわかる読み直しを省く（ir_loadelim.c の ir_step_apart）:

- 同じ土台で、添字が X と X + Y のもの。Y が 1 以上かは、来る道のどれもが `Y > b`（b は 0 以上。ir_div.c の ir_nonneg）の条件分岐を
  通るかで決める（ir_positive_in。4 ブロックまでさかのぼる）。`<=`・`!=`・符号なしの比較からは決めない。

実機: fft 73 → 61M サイクル（GCC -O2 73。0.84 倍）。試験: step_gen.py（cc-test の 8z。h が 0・負になる形も。種 40 通り・3,200 個の
関数で GCC と同じ）。

**20 万個のリスト（1.02〜1.03 倍）は、これ以上縮めない**。同じ日にもう一度、手で変えたアセンブリを交互に 5〜6 回ずつ測った（中央値、
M サイクル）: GCC 1,508〜1,513、今の形 1,538〜1,553、次の番地を先に読んで ldp を使う 1,531〜1,535、GCC と同じ順に読む 1,521、GCC と同じ形
（次の要素を前の周の終わりで読む）1,516。どれも GCC を抜かず、いちばん速い形で並ぶだけ。次の番地の読み出しを if の前に寄せるもの
（ir_hoist_chase）は作ったが、効かなかった（1,544）ので入れていない。読み出しを ldp にまとめるのは、A53 では ldr 2 つと同じ 2 サイクルで、
計算と並べて出せなくなるのでしない。

## 46. 20 万個のリストの下限と、malloc の近道（2026-12-23）

45 の続き。実機で内訳を測った（M サイクル。リストのベンチマーク全体は GCC 1,518〜1,527、slimcc 1,563〜1,572）:

- **作る部分（malloc 20 万回と、値を書くところ）が 126**。GCC も slimcc も同じ。
- **たどる部分は 1 周あたり GCC 約 14.0、slimcc 約 14.4**。同じ量（64 バイト × 20 万行）を配列でまっすぐ読んで書くだけで 13.7〜13.9
  （読むだけなら 5.7）なので、もうメモリの速さの下限の近く。たどるループから小数の計算を全部なくしても速くならない（1,546〜1,557）。
- 先読み: 次の要素との差から数個先の番地を予想して prfm を出すと、1 個先 1,738、2 個先 1,672、4 個先 1,567、8 個先 1,590、16 個先 1,592 と、
  どれも遅い。待ち時間ではなく、運べる量で決まっているため。

縮められるのは作る部分で、malloc は 1 回約 605 サイクルかかっていた。os/libc/malloc.c に、小さな確保で大きな空きの頭を切り取り、残りが
同じ大きさの区分のままなら、リストから外して入れ直さずにその場でずらす近道（carve）を足した。選ぶ空きは前と同じ（乱数の 200 万回 × 8 種で
前の版と返す番地が同じ）。実機でロックを除いた malloc(48) 20 万回が 74 → 30ms。すべてのアプリに効く（GCC の出したコードから呼んでも同じだけ
速くなるので、比は変わらない）。残りは、ロックの出し入れが約 1/3（cpu_id・cpu_irq_restore などの、インラインアセンブリのある小さな関数を
slimcc が展開しないため。47 で直した）。

## 47. free の近道と、インラインアセンブリのある小さな関数の展開（2026-12-23）

- **free**（os/libc/malloc.c の merge）: 隣の片方だけが空きで、つなげても同じ区分のまま、その空きがリストの頭にあるなら、その場で広げる。
  できあがるリストは前と同じ。実機でロックを除いた 20 万回: 確保した順 52 → 36ms、逆順 50 → 38ms。1 つおき 17.4 → 18.1ms、その残り
  35.1 → 36.2ms（使えるかを調べる分）。
- **インラインアセンブリのある関数の展開**（ir_gen.c の ir_asm_inlinable）: 前はどれも展開せず、cpu_id・cpu_irq_save・cpu_irq_restore のような
  1〜2 命令の関数を毎回呼んでいた（ロックの出し入れの時間の約 1/3）。static で、命令 2 つまで、sp・x29・x30・x19・x20 に触らず、ラベルも
  ディレクティブもないものを展開する。os/kernel/lock.c は変えていない（命令の順番も同じ）。本文の字句は、関数を読み終えても残す
  （parse_asm.c の is_live）。

試験: gccmatch/asm_inline.c（出力・入力・入出力・メモリ・即値・clobber、ループの中、展開の入れ子、書き込みとの順番）。

## 48. 小さな memcpy・memset・memcmp と、ビットの読み替え（2026-12-25）

raylib の端末用の部分（termscreen.c）を実機で測っていて、8 バイト読むだけの `memcpy(&v, p, 8)` が本当の関数呼び出しに
なっているのを見つけた（立方体の 1 枚 9.4ms のうち約 2ms）。C の規格どおりに、そろっていない番地を読む・型を読み替える書き方で、
zstd・mbedTLS・lwIP・curl・自分のソースに 1,700 か所以上ある。

- `cc/ir_libc.c`: 大きさが定数で、この翻訳単位で定義していないとき、呼び出しにしない。
  - `memcpy`・`memmove`: 32 バイトまでは 8・4・2・1 バイトの読み書きに（半端は前と重なる 1 つに。7 = 4 + 重なる 4。全部読んでから
    書くので memmove も同じ）。64 バイトまでの memcpy は IR_MEMCPY。型の組は 0。
  - `memset`: 32 バイトまで。0 なら 64 バイトまで。
  - `memcmp`: 同じかどうかだけを見る所（`!`・`== 0`・`!= 0`・条件）で 16 バイトまで。大小を使う所は今までどおり呼ぶ。
  - 文字列リテラルの 4 バイトまでは定数に。`strlen("…")` も定数に。
- `ir_mem2reg`: 同じ大きさの整数と浮動小数点の読み書きが混ざる場所も値にする（`IR_F2B`・`IR_B2F` = fmov。memcpy でも共用体でも）。
  前の中身が未定義なら、狭い書き込みの合成をしない。
  値の塊は、その場所のいちばん大きな読み書きの大きさにした（前はいつも 8 バイトで、4 バイトの変数の上半分をループで持ち回っていた）。
- `ir_drop_frame`: 局所変数がどれも値になったら、フレームを取らない（前は、使わない場所の分の stp・ldp が残った）。
  **つまずき**: 番地を畳み込んだ後の読み書きは LADDR を持たない（`fp_base`）。見落として、呼び出し元のスタックを壊した
  （gccmatch/hfa_sroa.c が見つけた）。
- 効果（Pi 5、前 → 後、GCC -O2 のベクトル化なし）: 4・8 バイトずつ読む指紋の計算 11.3 → 3.4ms（3.4）、16 バイトの鍵を探す
  1.6 → 0.4ms（0.3）、4 バイトを書く 12.9 → 2.9ms（2.5）。
- 実機（tools/slimcc/bench/memops.c、百万サイクル）: 273 → 58（GCC -O2 は 52）。sha・ray・strops・list・life・fft・crc は変わらない。
  カーネルの大きさも変わらない。
- 試験: `cc/test-a64/gccmatch/mem_inline.c`（大きさ 0〜70、ずれた番地、重なり、memcmp の使い方、読み替え）、cc-test の 8A（memop_gen.py。乱数の関数 1,200 個）。

## 49. DOOM を物差しに: 大域変数の番地・abs・subs・ubfx（2026-12-27）

ふつうの大きさの、大域変数を多く使う C のプログラムとして、DOOM の計算だけ（`doom -timedemo demo1`）を GCC -O2 と関数ごとに比べた。
道具は `tools/slimcc/gamebench.sh`（`gcc`・前の slimcc・今の slimcc を、実機のカーネルを入れ替えずに並べる）。ゲームの部分で 1.19 倍だった
差が 1.07 倍になった（百万サイクル: 13,430 → 12,100、GCC 11,316。毎秒 472 → 519 枚、GCC 551）。

- **大域変数の読み書き**（ir_width.c の `ir_fold_lo12`）: `adrp`・`add`・`ldr` の 3 命令を、`adrp`・`ldr [x, :lo12:v]` の 2 命令に。番地を
  読み書きの土台にだけ、どれも同じオフセットで使うとき、値はページの番地になる（`IR_GADDR` の `page`）。レジスタが足りなければ、逃がさず
  使う所で `adrp` し直す。変数の境界が読み書きの大きさより小さい（packed など）ときはしない。
- **`abs`・`labs`・`llabs`** を `cneg` に（ir_libc.c）。FixedDiv は、2 回の呼び出しが時間の半分以上だった。
- **`subs`・`adds`**（ir_fuse.c の `ir_fold_subs`）: `int c = a - b; if (c < 0)` は引いた命令のフラグで分岐する。`while (n--)` は、
  引いて借りがなければ（n が 1 以上だったので）戻る。前は写しの `mov` と `cbnz` が要った。
- **`ubfx`・`sbfiz`**（`ir_fold_bfx`）: `(x >> k) & 0x7f`、`(int64_t)x << k`。
- **上位 32 ビットを広げない**: `int` の戻り値と、レジスタで渡す `int` の引数（AAPCS64 では受け取る側が広げる）。広げなくてよくなった
  拡張は、写しにせず元の値を使う（`ir_drop_ext32`）。
  **つまずき**: 元の値に low32 の印がないと、印を見て w の形になる `int` の計算（`ir_nsw_w`）が x の形に変わり、上位のごみが混ざった。
  2・3 世代目の一致と gccmatch/va_arg.c が見つけた。そういう計算が使うときは拡張を残す。
- `*p = (T){…}` の 0 埋めのうち、後の書き込みが上書きする頭と終わりを省く（ir_literal.c の `lit_trim_zero`）。構造体の写し・0 埋めだけの
  関数はフレームを取らない（呼び出しになることはない）。強度の削減で、0 から始まるもの・1 ずつ増えるものの掛け算を作らない。
- 試験: cc-test の 8B（gvar_gen.py。2 つのファイルを slimcc と GCC で作って混ぜる）、gccmatch/gvar_ops.c・lit_trim.c。
- コンパイラの手間は 0.3% 増。
- **ほかのファイル・OS の変数を GOT を通さずに**（libslimcc.h の `near_externs`。os/slimcc/flags.c が立てる）: アプリのコンパイル（`run`・名前・
  `cc -o`）だけは、その .c で定義していない変数の番地を、表（GOT）から読んでいた。Linux のメモリ上の実行（`slimcc-jit`）で libc が遠くに
  あるための形で、Monocs は全部が 512MB の中なので要らない。複数のファイルのアプリすべてに効く。実機の `doom -timedemo demo1` が毎秒 471 → 528 枚
  （命令 1.8%・サイクル 5% 減。GCC -O2 は 551 枚）。
  届かなければ、つなぐときに誤りになる。試験 tools/test/extvar/run.sh。
  **教訓**: `gamebench.sh`・`gccbench.sh` は `slimcc -S` の出力を包むので、アプリのコンパイルだけの違いは見えない。ふつうに `run` した
  時間とも比べる。測るときは、つないだ直後の 1 回目を外す（1 割ほど遅いことがあり、関数の並びのせいと見誤った）。

## 50. ssh の暗号を物差しに: バイトの読み書きをまとめる・整数の並べ替え（2026-12-27）

DOOM を遊んでいる最中の時間を測ると、絵を ssh で送る暗号（aes128-ctr と hmac-sha2-256）が大きかった。sshd が使う BearSSL の部品を、
1 つのファイルにして `gccbench.sh` で比べた（3MB、百万サイクル）。

| | GCC -O2 | 前 | 後 |
|---|---|---|---|
| AES-128-CTR（ct64） | 163 | 169 | 166 |
| SHA-256 | 76 | 81 | 73 |
| GHASH（ctmul64） | （測れない） | 92 | 80 |
| ChaCha20 | 36 | 58 | 41 |
| Poly1305（26 ビット × 5） | 10 | 10 | 10 |

- **1 バイトずつの読み書きを 1 回に**（`ir_bytes.c`。GCC の bswap・store-merging の段と同じ考え）: `b[0] << 24 | b[1] << 16 | …` は 10 命令
  だったのが `ldr`・`rev` に、`b[0] = v >> 24; …` は `rev`・`str` に、`x >> 24 | …` は `rev` に、続いた定数の書き込みも 1 つに。値を 8 つの
  バイトに分けて、それぞれがどの読み出し・値の何番目かを調べる。命令が減るので、`dec32be` のような小さな関数が展開されるようにもなる。
  境界のそろわない読み書きになるので、os/ では使わない（`-fno-tree-vectorize` のとき。MMU の前に動く所があるため）。
- **割り当て前の並べ替えを整数にも**（`ir_presched.c`）: 命令が 16 以上続くループの中のブロック。ChaCha20 は、4 組の計算を 1 組ずつ
  順に出していて、命令の数は GCC と同じなのに 1.6 倍かかっていた。同時に生きる値を元の順より増やさず、模型で 5% 以上速くなるときだけ。
  **つまずき**: (1) ずらす命令・掛け算の入力が 1 サイクル早く要るのを模型に入れていなかった。(2) ループの変数の写しが次のブロック（戻る辺）
  にあるのを見ておらず、次の値を先に作って `mov` が増えた（sha が 4% 遅くなって見つけた）。
- 関数ポインタの呼び出しの前の `mov x17` は、引数を置くレジスタと重なるときだけ。
- 試験: cc-test の 8C（bytes_gen.py・intblock_gen.py・bytes_merge.c）、gccmatch/fnptr_call.c。
- 残り: DOOM のゲームの計算は GCC の 1.066 倍。ほとんどは、GCC が同じファイルの大域変数を 1 つの塊に置いて、1 つの番地から `ldp` で読む
  （section anchors）ため。slimcc は関数を読むそばから出すので、後ろに書かれた変数の置き場所がわからない。作りの変更が大きいので見送り。
- コンパイラの手間は 1% 増（49 と合わせて）。

## 51. Quake を物差しに: 浮動小数点・重なりの判定・添字（2026-12-28）

`GAME=quake sh tools/slimcc/gamebench.sh gcc old=… new=…`（demo2 の計算だけ。4,570 コマ）で、GCC -O2 と関数ごとに比べた。

| | 毎秒のコマ | ゲームの部分（百万サイクル） |
|---|---|---|
| GCC -O2 | 197.1 | 23,046 |
| 前の slimcc | 170.8 | 26,133（1.13 倍） |
| 今の slimcc | 195.7 | 23,334（1.01 倍） |

DOOM は毎秒 526.6 → 533.4 枚。ほかのベンチマーク（gccbench.sh）は変わらない。

- **double を通すだけの float の計算**（ir_simplify_fp.c）: C では `f * 0.5`・`f < 0.0` が double になる。答えが同じだとわかる形だけ float の
  まま計算する。`(int)(f * 65536.0)` は `fcvtzs w, s, #16` に、`(int)ceil(x)` は fcvtps に、floor・ceil などは frint* に。
- **v0〜v7 も値に**（ir_a64.c の ir_low_fp_ok）: 使えるレジスタが 21 → 29 個。浮動小数点の `x ? a : b` は fcsel に（ir_ifcvt.c・ir_fuse.c）。
- **型と構造体のメンバーで、重ならない読み書きを見分ける**（ir_mem.c・ir_loadelim.c）: 書いた後の読み直しが減る。
- **ポインタの差**（ir_div.c の ir_div_exact）: 割り切れるとわかっているので、割り算でなく asr と逆数の掛け算に。
- **いちばん内側のループ**: 面に模様を貼る D_DrawSpans8 のループが 15 → 12 命令。(1) 逃がす値は、ループ 1 段ごとに 8 倍の重みで選ぶ
  （ir_spill_weights。前は、ループの中なら深さによらず同じ重みで、いちばん内側の番地を毎回スタックから読み直していた）。
  (2) `*p++ = x` の次の番地は、前の番地を使い終わってから作る（ir_sink.c。余分な mov が消える）。(3) int の添字は `ldrb w, [x, w, sxtw]` で
  広げながら読む（ir_width.c の ir_index_sxtw。A53 では sxtw を分けるより 2 サイクル速い。lat の表で測った）。
- **小さなループの頭を 8 バイトの境目に**（ir_emit_fn.c の ir_loop_head）: Quake では差が見えないが、頭の位置がずれるだけで、同じ命令の
  ループが遅くなる（strops 9%・sha 3%・divmod 2%）。前の命令が 1 つ減っただけで関係のないループが遅くなって、気づいた。

**前からあった誤ったコードを 2 つ直した**（公開中の 0.1.12 にもある。その slimcc で確かめた）:
(1) `s->next->arr[1]` の形で、`s->next` の読み出しに arr の位置の目印が付き、別のポインタから `next` を書き換えた後も古い値を使うことがあった。
(2) 共用体を別の型のメンバーで書いた後に、古い値を使うことがあった。あわせて、読んだ後の場所を別の型で使い回すとき、書き込みを読み出しの前へ
動かしうる並べ替えも直した（ir_may_clobber。書き込みを前へ動かすときは、型だけで「重ならない」と決めない）。

- 試験: gccmatch の fp_narrow・fp_select・alias_struct・ptr_diff、asm/fpfix.asm、cc-test の 8D（index_gen.py）。
- 残り: R_LeadingEdge・D_DrawTurbulent8Span が GCC の 1.2 倍ほど、R_TrailingEdge は GCC が関数の頭の確かめだけを呼び出し元に展開する分。
- **教訓**: 試験の間にソースを変えると、2 世代目と 3 世代目が食い違って不具合に見える。試験は写しで流す。
- コンパイラの手間は 0.8% 増。

## 52. `__builtin_clz`・`__builtin_ctz` を命令に（2026-12-28）

端末の絵を Sixel に直す計算（lib/raylib/termsixel.c）を GCC と比べて見つけた。この 6 つ（l・ll も）は、インラインアセンブリのマクロだった。
アセンブリのある関数では x0〜x7 を値に使わず、x19・x20 も取っておくので、ループの変数がスタックに逃げ、関数全体が遅くなる。`bswap` と
同じく、構文の木（ND_CLZ・ND_RBIT）から中間表現（IR_CLZ・IR_RBIT）を通して `clz`・`rbit` にする。定数なら畳む（static の初期化子・case・
enum に書ける）。0 のときは、前と同じ 32・64（GCC では未定義）。mbedTLS・zstd・xz なども使っている。
- 効果（実機、Quake の絵 1 枚）: 5.46 → 4.70 ミリ秒（GCC -O2 は 4.10）。`popcount` は今もマクロ（C の式なので、この問題はない）。
- 試験: gccmatch/bitcount.c。
- 教訓: めったに通らない道の関数呼び出しが 1 つあるだけで、ループの変数が呼び出しをまたぐ値になり、スタックに逃げる。

## 53. CoreMark を物差しに: 状態機械の switch・`*p += x`・比べの値（2026-12-29）

同じ Zero 2 W の Linux（gcc -O2）と比べて（`tools/bench/linux.py`）、CoreMark だけが 1.57 倍と差が大きかったことから。GCC の出した
コードも実機で動かし、関数ごとに 1 回あたりのサイクルを比べた。1 秒あたり 2,121 → 3,009 回（GCC -O2 は 3,340。1.57 → 1.11 倍）。

- **次の状態が決まっている所から、switch を通らずに飛ぶ**（ir_fsm.c。GCC の jump threading と同じ考え）: 差の 6 割がここだった。
  `for (; *p; p++) switch (state) { case A: … state = B; … }` で、次の状態が定数の辺ごとに、ループの頭から振り分けまでを写し、
  `case B` へ直接飛ばす。状態をそのままにする道も、`case` の中なら状態がわかる（known_at）。写した後の値のつなぎ直しは、SSA を作る
  ときの ir_read_var をそのまま使う。表引きの switch があるループだけ（ほかのコードは大きくしない）。
  core_state_transition は 1 回あたり 174k → 55〜74k サイクル（GCC は 69k）。
- **変わらない番地への `*p += x` を、レジスタで足して出口で 1 回だけ書く**（ir_licm.c の ir_promote）: 行列の掛け算の `c[i][j] += …`。
  1 ブロックのループだけ（入れば必ず 1 回は読んで書くので、しないはずの読み書きは増えない）。
- **比べの値**（ir_simplify.c）: `(c >= '0') & (c <= '9')` を引き算と比べ 1 回に（前は `&&` のときだけ）、`c ? 1 : 0` は分岐を
  作らない、0/1 の値の `!= 0`・収まっている値の `&` を省く、`(a & k) ^ (b & k)` を `(a ^ b) & k` に。csel の条件は、もとの比べを直接使う
  （ir_ifcvt.c の ir_select_conds）。値の幅の推論（ir_range.c）は、ループの phi を「k ビットに収まる」と仮定した中で、もっと広い幅の
  問い合わせにも答えるようにした。
- ほかのベンチマーク 19 本（実機、前後のコンパイラで比べた）は、divmod が 1.6% 速く、ほかは同じ。コンパイルの時間も変わらない。
- 試験: cc-test の 8E（fsm_gen.py・fsm.c）・8F（promote_gen.py・promote.c）。
- **CRC の 1 ビットずつのループ**（ir_ifcvt.c の ir_select_chain）: 同じ条件の csel が、ずらす命令をはさんで 2 つ続く
  `if (b) crc ^= K; crc >>= 1; if (b) crc |= T;` を、`(crc >> 1) ^ (b を 64 ビットに広げたもの & (K >> 1 | T))` に。14 → 9 命令（GCC も 9）。
- **狭い型の数え上げ**（ir_range.c の ir_counter_max）: `for (uint8_t i = 0; i < 8; i++)` の i は 8 を超えないので、切り詰めない。
- **符号なし 32 ビットの添字の掛け算**（ir_strength.c の ir_sr_wmul）: `a[k * N + j]` を、32 ビットのまま N ずつ進める。2^32 で回るのは
  足し算も掛け算も同じなので、答えは変わらない。小さなループだけ。
- 残り: 行列の `matrix_mul_matrix_bitextract`、リストをたどる所（GCC は呼び出し元に展開する）。
- **つまずき**: 試験の中の `unsigned short` どうしの掛け算が `int` であふれ、GCC と違う答えになった。slimcc は `-fwrapv` を見ていない
  （前から）。試験は、あふれない値で作る。

## 54. 素数・最大公約数と、Lua を物差しに（2026-12-29）

Linux との比べに残った素数の 1.2 倍と、実際のプログラム（Lua 5.4.9）。どちらも GCC -O2 の出したコードを同じ実機で動かして比べた。

| 百万サイクル | 前 | 後 | GCC -O2 |
|---|---|---|---|
| 素数（samples/primes_pthread.c、1 スレッド） | 1,120 | 943 | 934 |
| 最大公約数 | 261 | 234 | 200 |
| Lua: fib（関数の呼び出し） | 370 | 165 | 134 |
| Lua: 整数のループ・小数のループ | 612・390 | 557・328 | 521・287 |
| Lua: ふるい・並べ替え | 611・544 | 599・522 | 561・394 |
| Lua: 連想配列・文字列・オブジェクト | 366・755・1,338 | 365・706・1,114 | 331・596・956 |

- **条件の中の `a ? (x = v, 1) : 0` を、値にせずに分岐へ**（ir_expr.c の ir_cond）: いちばん効いた。1・0 を値にして合流させると、x を
  書いていない道の古い x まで合流し、使わない値がループをまたいで生き続ける。Lua の解釈ループでは、命令 1 つごとに小数の値を 30 個
  以上写していた。カンマ・真偽を変えない型変換も通す。
- **割り算の余りで決まる分岐の後の、続ける側の計算を分岐の前に**（ir_hoist.c の ir_hoist_after_div）: `if (n % d == 0) return; d += 2; d * d`
  の掛け算が、余りの引き算を待つ間に進む。
- **ループの戻りの写しを分岐の前に寄せ、抜けるときに 1 回だけ戻す**（ir_outssa.c の ir_restore_on_exit）: `t = a % b; a = b; b = t;` で
  抜けた後に a を使う形。
- **符号なしの割り算を 32 ビットの命令で**（ir_width.c）: 両方が 32 ビットに収まるとき。
- **`goto *p` に飛ぶだけの `b` は、その場で `br`**（ir_emit_inst.c）、**出口が ret だけの関数の途中の return は、その場で `ret`**（ir_emit_ret）。
- **`p + i * 24` を 2 命令で**（ir_fuse.c の ir_fold_add_mul）: `i * 3` と、3 ビットずらした足し算。
- **直した不具合（0.1.13 までの公開版にもある）**: 小数の変数 2 つを入れ替えながら回るループ（`t = a; a = b; b = t;`）が、アセンブラの
  誤りでコンパイルできないことがあった（ir_out_of_ssa。輪になった写しの一時的な値に、小数の印がなかった。gccmatch/fp_swap.c）。
- 試験: cc-test の 8G（shuffle_gen.py）・8H（cond_gen.py）。
- 残り: 小さな関数の展開（GCC は index2value などを呼び出し元に入れる）、解釈ループの中で使う番地の、レジスタからの追い出し。

## 55. SQLite・jq・MicroPython を物差しに（2026-12-29）

Lua（54）と同じやり方。`python3 tools/slimcc/gccapp.py DIR NAME` が、プログラムのフォルダを GCC -O2 の出したコードと slimcc の出した
コードの 2 つにして実機に送る（カーネルは入れ替えなくてよい）。`--tag` で、直す前と後を並べて置ける。

| 百万サイクル | 前 | 後 | GCC -O2 | GCC との比 |
|---|---|---|---|---|
| SQLite 3.54.1: 数え上げ・追加 | 104・208 | 92・180 | 69・150 | 1.51・1.39 → 1.33・1.20 |
| SQLite: 索引・グループ・結合 | 273・233・226 | 243・208・205 | 203・173・168 | 1.34 → 1.21 |
| SQLite: LIKE・JSON | 186・160 | 165・148 | 136・119 | 1.36 → 1.23 |
| jq 1.8.2: 読んで出す・グループ | 483・424 | 476・403 | 384・296 | 1.25・1.42 → 1.24・1.36 |
| jq: 計算の多いもの（`map(. * 2 + 1)`） | 941 | 834 | 574 | 1.63 → 1.45 |
| Lua: 並べ替え・小数・オブジェクト | 522・328・1,107 | 482・318・1,129 | 394・287・948 | 1.32 → 1.22（並べ替え） |
| MicroPython 1.29.0（7 つ） | 22〜173 | 22〜173 | 18〜155 | 0.97〜1.24（ほとんど同じ） |

- **写しでつながる値を 1 つの変数にまとめて割り当て直す**（cc/ir_coalesce.c）: SQLite にいちばん効いた。SSA を抜けると、1 つの変数が
  ループの頭の値と switch の後の値に分かれ、レジスタが足りないと片方だけがスタックに逃げる。sqlite3VdbeExec では、case の終わりごとに
  変えてもいない変数を 6 個読んで写し、写す先にも退避の要るレジスタを 6 本使っていた。値を逃がした関数だけ、生きている間の重ならない
  写しの両側を 1 つの区間にして線形走査をやり直し、見積もりが良くなったときだけ採る。sqlite3VdbeExec のスタックの読み書きは 3,520 →
  1,049 個。レジスタの足りている関数の出力は変わらない。コンパイルの手間は、ふつうのファイルで
  命令 +0〜0.25%、やり直しの効く大きなループのあるファイルで +1.7〜3.5%（Lua の lvm.c など）。やり直しは、逃がした値の写しか、ループの
  中の写しが残っているときだけ（逃がした値の写しだけに絞ると、Lua が 1〜6% 遅くなった）。
- **逃がした値・定数の写しは、写す先に直接読む**（ir_emit_copy。前は x17 に読んでから mov）。
- **戻らない道（assert の失敗・abort など）を関数の出口より後ろへ**（ir_layout.c の ir_move_cold）: ふだんの道が飛び越さない。並びの
  ir_nmain から後ろが、`ret` の後に出る。
- **読み出しをまとめて同じ値とわかった整数の計算も、まとめ直す**（ir_gen.c。ir_load_elim の後の ir_cse）。
- **引数に定数を渡す static の関数は、24 命令まで展開**（ir_call.c の IR_INLINE_SIZE_CARG）: 定数が中で畳まれて小さくなる。40 にしても
  速くならず、コードだけ増えた。
- **16 バイトの構造体を受け取る関数でも、x0〜x7 を値に**（ir_a64.c の ir_low_ok、ir_regalloc.c）: 前は 1 つ受け取るだけで使わなくなり、
  そのまま渡せる値を行き来させていた。
- 試験: cc-test の 8I（interp_gen.py）。生きている間の重なりの確かめをわざと外すと、24 種すべてで見つかる。
- 試して入れなかったもの: 小さな関数を何でも大きめに展開する（30・60 命令など）。jq は 7% 速いが、コンパイラ自身のコードが 7〜15%、
  コンパイルの時間が 5〜12% 増える。
- **測るときの注意: 先に `sync` する**（2026-12-29 に原因がわかった）。解釈ループの 1 行だけのプログラム（Lua・MicroPython の loop）が、まれに
  1.5〜5 倍遅く見えたのは、ループではなく **SD カードへの書き出しの待ち**だった。書いたものは最初の書き込みから 1 秒後の、次の
  ファイル操作の終わりに書き出す（os/fs/vfs.c の vfs_unlock）。`run … | grep` のように出力がファイルに向いていて、前のコマンドが書いた
  ものの期限がループの間に切れると、終わりの print の write が、カードの書き終わりまで待つ。条件をそろえると 7 回中 7 回（521 → 642〜699M
  サイクル）、`sync` の後か出力が /dev/null なら 7 回とも 521M。
  前に「命令の数は同じ」と書いたのは誤りで、遅い回は多かった（待つ間に回る分。611 対 535M）。**遅い回の原因を探すときは、CPU のカウンタを
  増やす前に、`perf record` で「何が動いていたか」を見る。**
- 残り: 1 か所からしか呼ばれない大きめの static の関数の展開（jq の scan・parse_token、SQLite の insertCellFast など。後で呼ばれるかが
  1 回の通しではわからない）、呼び出しで終わる関数の `b`（末尾の呼び出し）。
- **コンパイラ自身の速さを、カーネルを入れ替えずに測る**: cc/ のソース（main*.c・ld_main.c・platform.c のほか、-DSLIMCC_LIBRARY）に、
  slimcc_compile_file を呼ぶだけの main を足したフォルダを gccapp.py で送り、アプリとして動かす。「ソースの前・後」×「作ったコンパイラの
  前・後」の 4 通りで、仕事が増えたのか、出すコードが変わったのかを分けられる。55 の後に iperf_api.c のコンパイルが 299 → 306 ミリ秒に
  なったのは、出すコードではなく（むしろ 0.5〜1.8% 良くなった）、仕事が増えた分だった。

## 56. FTLC と比べて: switch の振り分けの写し、最適化の理由（2027-01-01）

FTLC（github.com/rysana-os/ftlc 0.5.11。C で書かれた速いコンパイラ。自前の C ライブラリを持つ）を Pi 5 で作って比べた。

- コンパイルとリンク（Pi 5、秒）:

  | | GCC -O2 | slimcc | FTLC |
  |---|---|---|---|
  | Lua（1 コア・4 コア） | 8.8・4.2 | 0.53・0.29 | 0.66・0.34 |
  | SQLite（1 コア・4 コア） | 50.4・— | 1.45・— | 2.67・1.35 |
  | hello（小さいもの） | 0.068 | 0.041 | 0.004 |

  本物のプログラムでは slimcc のほうが速い。hello の差は、GNU の ld で glibc をつなぐ時間（Monocs の `run` にはない）。FTLC は 1 つの
  ファイルの中の関数を複数のコアで分けるので、SQLite のような大きな 1 ファイルで 4 コアが効く。
- 出すコード（Pi 5。GCC = 1）: 18 本のうち大きく負けていたのは、解釈ループの vm（slimcc 1.16、FTLC 0.63）・Lua（1.38・0.85）・
  連結リスト（1.00・0.70）。ほかは並ぶか slimcc が速いものが多い。連結リストの差はコンパイラではなく malloc の置き方だった: 48 バイトの
  ものを glibc は 64 バイト、FTLC の C ライブラリは 48 バイト刻みで置く。同じ .o に 48 バイト刻みの malloc をつなぐと 0.27 → 0.19 秒で並ぶ。
  Lua は malloc をそろえても変わらない（残りの差の理由は調べていない）。
- **表引きの switch に戻る分岐を、振り分けの写しに**（cc/ir_dispatch.c）: `for (;;) switch (*pc++) {…}` の case の終わりごとに、次を読んで表で
  飛ぶまで（ブロック 6 つ・命令 14 個まで）を写す。戻る分岐がなくなり、br が命令ごとに分かれて行き先の予想も当たりやすい。FTLC の
  機械語を読んで知った形で、GCC は switch ではしない（計算型の goto だけ）。レジスタの割り当てが済んだ後に、出力の所だけで写すので、
  値の流れは変わらず、表も元のものを使う。戻る分岐が 4 つ以上のときだけ。`-fno-unroll-loops` で切れる。
  途中の条件分岐（default へ行く範囲の確かめ、Lua の trap）は、表引きに着くほうへ進み、もう一方は元の所へ飛ぶ。

  | 実機（百万サイクル） | 前 | 後 |
  |---|---|---|
  | vm | 4,921 | 4,381（-11%） |
  | SQLite（追加・索引・グループ・結合） | 901 | 872（-3.3%） |
  | Lua（fib・数え上げ・並べ替え） | 1,690 | 1,690（同じ） |

  Pi 5 では vm 1.07 → 0.63 秒・Lua 2.90 → 2.76 秒。A53 は予想の効きが小さい。大きさは Lua +5KB・SQLite +12KB（どちらも 0.6%）。
- **最適化の理由を出す**（cc/ir_report.c。`-fopt-info`。FTLC の `--facts` から）: ベクトル化できなかった理由は、断った後で式をもう一度
  たどって探す。ふだんは印を 1 回見るだけで、出すコードは変わらない（cc-test の 15 で .o を比べる）。
  知らせないのは `/usr/include`・`/usr/lib` のファイルだけ（はじめは `/usr` の下を全部黙らせていて、見本の primes.c などで何も出なかった。0.1.17 まで）。
- **直し方を出す**（cc/tok_diag.c。`-fdiagnostics-parseable-fixits`。GCC と同じ形）と、それを読んで直す `bin/cfix.c`（FTLC の `--fix`）、最適化
  ありとなしを比べる `bin/optcheck.c`（`--diff-opt`）。
- 試験: cc-test の 8I（interp_gen.py は 1 本あたり 40 か所以上この形を通る。dispatch.c は br の数）。
