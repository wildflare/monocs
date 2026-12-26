# BASIC リファレンス

日本語 | [English](../en/manual/basic-reference.md)

`basic` の文と関数を 1 つずつ、書き方・説明・例で並べたものです。始め方や行の直し方は [BASIC](basic.md) にあります。

- 書き方の `[ ]` は省けるところ、`…` は繰り返せるところです。
- 例の下の囲みは、その例を実際に動かした出力です（`? ` の後ろは、キーボードから打ったもの）。
- エラーの名前は、[エラーの一覧](#エラーの一覧)に番号と意味があります。

## 索引

<!-- index -->
[ABS](#abs-sgn) [AND](#not-and-or-xor-eqv-imp) [AS](#open-as) [ASC](#asc-chr) [ATN](#sin-cos-tan-atn) [AUTO](#auto) [BEEP](#beep) [CDBL](#cint-csng-cdbl) [CHDIR](#kill-name-chdir) [CHR$](#asc-chr) [CINT](#cint-csng-cdbl) [CIRCLE](#circle) [CLEAR](#clear) [CLOSE](#close) [CLS](#cls) [COLOR](#color) [CONSOLE](#width-console) [CONT](#cont) [COS](#sin-cos-tan-atn) [CSNG](#cint-csng-cdbl) [CSRLIN](#pos-csrlin) [DATA](#data-read-restore) [DATE$](#time-date-timer) [DEF](#def) [DEFDBL](#defint-defsng-defdbl-defstr) [DEFINT](#defint-defsng-defdbl-defstr) [DEFSNG](#defint-defsng-defdbl-defstr) [DEFSTR](#defint-defsng-defdbl-defstr) [DELETE](#delete) [DIM](#dim) [EDIT](#edit) [ELSE](#if-then-else) [END](#end-stop) [EOF](#eof-lof) [EQV](#not-and-or-xor-eqv-imp) [ERASE](#erase) [ERL](#error-err-erl) [ERR](#error-err-erl) [ERROR](#error-err-erl) [EXIT](#system-exit-quit) [EXP](#sqr-exp-log) [FILES](#files) [FIX](#int-fix) [FOR](#for-to-step-next) [FRE](#fre) [GET](#get-put) [GHEIGHT](#gwidth-gheight) [GOSUB](#gosub-return) [GOTO](#goto) [GPIO](#gpio) [GWIDTH](#gwidth-gheight) [HEX$](#hex-oct) [IF](#if-then-else) [IMP](#not-and-or-xor-eqv-imp) [INKEY$](#inkey) [INPUT](#input) [INPUT$](#input-1) [INSTR](#instr) [INT](#int-fix) [KEY](#key) [KILL](#kill-name-chdir) [LEFT$](#left-right-mid) [LEN](#len) [LET](#let) [LINE](#line) [LIST](#list) [LOAD](#save-load-merge) [LOCATE](#locate) [LOF](#eof-lof) [LOG](#sqr-exp-log) [MERGE](#save-load-merge) [MID$](#left-right-mid) [MOD](#mod) [MOUSE](#mouse) [NAME](#kill-name-chdir) [NEW](#new) [NEXT](#for-to-step-next) [NOT](#not-and-or-xor-eqv-imp) [OCT$](#hex-oct) [ON](#on) [OPEN](#open-as) [OPTION](#option) [OR](#not-and-or-xor-eqv-imp) [PAINT](#paint) [PLAY](#play) [POINT](#point) [POS](#pos-csrlin) [PRESET](#pset-preset) [PRINT](#print) [PSET](#pset-preset) [PUT](#get-put) [QUIT](#system-exit-quit) [RANDOMIZE](#rnd-randomize) [READ](#data-read-restore) [REM](#rem) [RENUM](#renum) [RESTORE](#data-read-restore) [RESUME](#resume) [RETURN](#gosub-return) [RIGHT$](#left-right-mid) [RND](#rnd-randomize) [RUN](#run) [SAVE](#save-load-merge) [SCREEN](#screen) [SGN](#abs-sgn) [SHELL](#shell) [SIN](#sin-cos-tan-atn) [SLEEP](#sleep) [SPACE$](#string-space) [SPC](#tab-spc) [SQR](#sqr-exp-log) [STEP](#for-to-step-next) [STOP](#end-stop) [STR$](#str-val) [STRING$](#string-space) [SWAP](#swap) [SYSTEM](#system-exit-quit) [TAB](#tab-spc) [TAN](#sin-cos-tan-atn) [THEN](#if-then-else) [TIME$](#time-date-timer) [TIMER](#time-date-timer) [TO](#for-to-step-next) [TROFF](#tron-troff) [TRON](#tron-troff) [USING](#using) [VAL](#str-val) [WEND](#while-wend) [WHILE](#while-wend) [WIDTH](#width-console) [WRITE](#write) [XOR](#not-and-or-xor-eqv-imp)
<!-- /index -->

## 基本

### 行と文

- 番号（0〜65529）を付けた行がプログラムになり、番号の小さい順に動きます。番号のない行はすぐに動きます。
- 行を足す・直す・消すと、変数の中身は消えます。
- 1 行に文を続けるときは `:` で区切ります。
- 大文字と小文字は区別しません。`LIST` では大文字になります（引用符の中と注釈はそのまま）。
- 語の間は空白で区切ります。`FORI=1` は `FORI` という変数への代入になります。`GOTO100` のような、`GOTO`・`GOSUB`・`THEN`・`ELSE` の後の番号だけは続けて書けます。
- `?` は `PRINT`、`'` は `REM` の略です。

### 変数と型

| 印 | 型 | 範囲 | 表示 |
|---|---|---|---|
| `%` | 整数 | -32768〜32767 | |
| `!` か印なし | 単精度 | 約 ±3.4E+38 | 6 桁 |
| `#` | 倍精度 | 約 ±1.8D+308 | 16 桁 |
| `$` | 文字列 | 長さの決まりなし | |

- 名前は英字で始め、英字・数字・`.` を続けます。40 文字まで見分けます。キーワードと同じ名前と、`FN` で始まる名前（[DEF FN](#def) の関数になります）は使えません。`TOTAL` のように、中にキーワードを含むのはかまいません。
- `A%`・`A`・`A#`・`A$`・配列の `A(1)` は、どれも別の変数です。
- 何も入れていない変数は、数なら 0、文字列なら空です。
- 印のない変数の型は [DEFINT](#defint-defsng-defdbl-defstr) などで変えられます。
- 整数の変数に小数を入れると四捨五入します（0.5 は大きいほうへ）。範囲を越えると `Overflow` です。

```basic
10 A%=2.6:B=1/3:C#=1/3#:D$="日本語"
20 PRINT A%;B;C#;D$
30 PRINT 1000000;.00001;-2.5
```

```text
 3  .333333  .3333333333333333 日本語
 1E+06  .00001 -2.5
```

### 数と文字列の書き方

| 書き方 | 意味 |
|---|---|
| `123`、`-5`、`1.5`、`1.5E-3` | ふつうの数。整数の範囲なら整数、小数や大きな数は単精度、8 桁以上は倍精度 |
| `1.5D-3`、`1#` | 倍精度 |
| `&HFF`、`&O17` | 16 進、8 進。`&H8000` から上は負の数になります |
| `"文字列"` | 引用符そのものは書けません。`CHR$(34)` を使います |

```basic
10 PRINT &HFF;&O17;&HFFFF;1.5E-3;12345678
20 PRINT CHR$(34);"QUOTE";CHR$(34)
```

```text
 255  15 -1  .0015  12345678
"QUOTE"
```

### 演算

強い順です。同じ強さなら左から計算します。

| 演算 | 内容 |
|---|---|
| `( )`、関数 | |
| `^` | べき乗 |
| `-`（符号） | `-2^2` は -4 |
| `*` `/` | 掛け算・割り算。`/` の結果は小数 |
| `\` | 整数の割り算。両辺を整数に丸めてから割り、小数は捨てます。`¥` でも同じ |
| `MOD` | 整数の割り算の余り。符号は左の数と同じ |
| `+` `-` | 足し算・引き算。`+` は文字列もつなぎます |
| `=` `<>` `<` `>` `<=` `>=` | 比べる。合えば -1、合わなければ 0。文字列は文字の番号の順 |
| `NOT`、`AND`、`OR`、`XOR`、`EQV`、`IMP` | [ビットごとの演算](#not-and-or-xor-eqv-imp)。この順に弱くなります |

- 型の違う数どうしは、広いほうの型で計算します。整数どうしの `+ - *` が整数の範囲を越えたら、単精度になります。
- 0 で割ると `Division by zero` です。

```basic
10 PRINT 7/2;7\2;7 MOD 3;-7 MOD 3;2^10;-2^2
20 PRINT 5>3;5<3;"ABC"<"ABD";"AB"+"CD"
30 PRINT 200*200;32767+1
```

```text
 3.5  3  1 -1  1024 -4
-1  0 -1 ABCD
 40000  32768
```

### NOT, AND, OR, XOR, EQV, IMP

整数に丸めてから、ビットごとに計算します。条件をつなぐのにも使います（真は -1 で、全部のビットが 1）。

```basic
10 PRINT 6 AND 3;6 OR 3;6 XOR 3;NOT 0;1 EQV 0;1 IMP 0
20 X=5:IF X>1 AND X<10 THEN PRINT "IN RANGE"
```

```text
 2  7  5 -1 -2 -2
IN RANGE
```

### MOD

整数の割り算の余りです（[演算](#演算)）。

## 変数と配列

### LET

`[LET] 変数=式` … 変数に値を入れます。`LET` は省けます。

```basic
10 LET A=1:B=A+1:PRINT A;B
```

```text
 1  2
```

### DIM

`DIM 変数(上端[,上端]…)[,変数(…)]…` … 配列を作ります。

- 番号は 0 から上端までです（[OPTION BASE](#option) で 1 からにできます）。8 次元まで、上端は 32767 まで、全部で約 6,700 万個までです。
- `DIM` しないで使った配列は、上端 10 で作られます。同じ配列をもう一度 `DIM` すると `Duplicate Definition` です。

```basic
10 DIM A(2,3),N$(5)
20 A(2,3)=7:N$(5)="X"
30 PRINT A(2,3);A(0,0);N$(5);B(10)
```

```text
 7  0 X 0
```

### ERASE

`ERASE 配列[,配列]…` … 配列を消します（かっこは付けません）。大きさを変えて `DIM` し直せます。

```basic
10 DIM A(5):A(1)=9
20 ERASE A:DIM A(100):PRINT A(1)
```

```text
 0
```

### OPTION

`OPTION BASE 0` か `OPTION BASE 1` … この後で作る配列の、始めの番号を決めます。

```basic
10 OPTION BASE 1:DIM A(3)
20 A(0)=1
```

```text
Subscript out of range in 20
```

### SWAP

`SWAP 変数,変数` … 2 つの変数の中身を入れ替えます。型が同じでなければ `Type mismatch` です。

```basic
10 A=1:B=2:SWAP A,B:PRINT A;B
```

```text
 2  1
```

### DEFINT, DEFSNG, DEFDBL, DEFSTR

`DEFINT 英字[-英字][,英字[-英字]]…` … その英字で始まる、印のない変数の型を、整数・単精度・倍精度・文字列にします。プログラムの頭に書きます。

```basic
10 DEFINT I-N:DEFSTR S
20 I=2.6:S="ABC":X=2.6
30 PRINT I;S;X
```

```text
 3 ABC 2.6
```

### DEF

`DEF FN名前[(変数[,変数]…)]=式` … 自分の関数を作ります。かっこの変数（8 個まで）は、計算の間だけ渡した値になり、終わると元に戻ります。プログラムの中だけで使えます。

```basic
10 DEF FNA(X,Y)=X*X+Y*Y
20 DEF FNB$(S$)="<"+S$+">"
30 X=100:PRINT FNA(3,4);FNB$("HI");X
```

```text
 25 <HI> 100
```

### CLEAR

`CLEAR` … 変数・配列・自分の関数・`DEFINT` などを消し、開いているファイルを閉じます。後ろに書いた数は読み捨てます。

```basic
10 A=5:CLEAR:PRINT A
```

```text
 0
```

## 表示と画面

### PRINT

`PRINT [式][;か,][式]…` … 画面に出します。`?` と書いてもかまいません。

- `;` は続けて、`,` は 14 桁ごとの次の位置に出します。最後が `;` か `,` なら改行しません。
- 数は、前に符号の場所（正なら空白）、後ろに空白が 1 つ付きます。
- 桁に入りきらない数は `1E+06` の形（倍精度は `1D+16`）になります。
- 式の形は [USING](#using)、位置は [TAB, SPC](#tab-spc) で決められます。`PRINT #番号,` はファイルに書きます（[OPEN](#open-as)）。

```basic
10 PRINT "A";1;-2;"B"
20 PRINT "A","B","C"
30 PRINT 1,2;
40 PRINT "NEXT"
```

```text
A 1 -2 B
A             B             C
 1             2 NEXT
```

### USING

`PRINT USING 書式;式[;式]…` … 書式の文字列に合わせて出します。値が書式より多ければ、書式を頭から使い直します。

| 記号 | 内容 |
|---|---|
| `#` | 数の 1 桁。右に寄せます |
| `.` | 小数点。後ろの桁に合わせて四捨五入します |
| `,` | `#` の間に書くと、3 桁ごとに `,` を入れます |
| `+` | 前か後ろに、いつも符号を出します |
| `-` | 後ろに書くと、負の数のときだけ後ろに `-` |
| `**` | 前の空きを `*` で埋めます |
| `\\`（`\` を 2 つ）、`$$` | 数のすぐ前に `¥`・`$`。`**\` は `**` と両方 |
| `^^^^` | 指数の形 |
| `!` | 文字列の 1 文字目 |
| `&  &` | 間の空白と `&` を合わせた文字数。余りは空白 |
| `@` | 文字列の全部 |
| `_` | 次の 1 文字をそのまま出します |

桁に入りきらない数には、前に `%` が付きます。

```basic
10 PRINT USING "###.##";3.14159;22.5
20 PRINT USING "#,###,###";1234567
30 PRINT USING "\\#,###";1980
40 PRINT USING "**###";42
50 PRINT USING "+##  ##-";5;-7
60 PRINT USING "##.##^^^^";12345
70 PRINT USING "[!] [&  &] [@]";"ABC";"ABCDEF";"ABCDEF"
80 PRINT USING "##";123
90 PRINT USING "X=## _#";1;2
```

```text
  3.14 22.50
1,234,567
 ¥1,980
***42
 +5   7-
 1.23E+04
[A] [ABCD] [ABCDEF]
%123
X= 1 #X= 2 #
```

### TAB, SPC

`TAB(桁)`、`SPC(数)` … `PRINT` の中で、その桁（左端が 0）まで進める・空白をその数だけ出します。`TAB` の桁をもう過ぎていたら、次の行の桁に出します。

```basic
10 PRINT "NAME";TAB(10);"AGE"
20 PRINT "TARO";TAB(10);20
30 PRINT "A";SPC(3);"B"
```

```text
NAME      AGE
TARO       20
A   B
```

### WRITE

`WRITE [#番号,]式[,式]…` … 値を `,` で区切り、文字列を引用符で囲んで出します。ファイルに書いたものは `INPUT #` でそのまま読めます。

```basic
10 WRITE "A,B",5,-1.5
```

```text
"A,B",5,-1.5
```

### CLS

`CLS [1か2か3]` … 1（省いたとき）は文字、2 は絵、3 は両方を消します。

### LOCATE

`LOCATE [桁][,[行][,カーソル]]` … 文字を書く位置を決めます。桁も行も 0 からで、左上が `LOCATE 0,0` です。カーソルは 0 で隠し、1 で出します。

<!-- run only -->
```basic
10 CLS:LOCATE 10,5:PRINT "HERE"
```

### COLOR

`COLOR [文字][,[背景][,[縁][,絵]]]` … 色を決めます。縁の色は使いません。絵の色は、`PSET` などで色を省いたときの色です。

`COLOR=(番号,色)` … 絵の「番号」で描いた所の、画面での色を変えます。描いた後でも変わります。

色は 0 黒、1 青、2 赤、3 紫、4 緑、5 水色、6 黄、7 白です（文字の 7 は、端末のふつうの色）。

<!-- run only -->
```basic
10 FOR I=1 TO 7:COLOR I:PRINT "COLOR";I:NEXT
```

### POS, CSRLIN

`POS(0)`、`CSRLIN` … 次に文字を書く桁と行（どちらも 0 から）。`POS` のかっこの中の数は使いません。

```basic
10 PRINT "ABC";:X=POS(0):PRINT:PRINT X
```

```text
ABC
 3
```

### BEEP

`BEEP` … 端末の音を鳴らします。

### PLAY

`PLAY 曲[,曲…]` … 曲の文字列を鳴らします。音を出すのは、つないでいる端末です（Windows Terminal と postty。ほかの端末では鳴らないことがあります）。

| 書き方 | 意味 |
|---|---|
| `C` `D` `E` `F` `G` `A` `B` | ドレミファソラシ。後ろの `#`・`+` は半音上、`-` は半音下 |
| `C8`、`C4.` | 後ろの数は長さ（4 は 4 分音符。1〜64）、`.` は付点 |
| `R` | 休み。長さは音と同じ書き方 |
| `O4`、`>`、`<` | オクターブ（0〜8）、1 つ上、1 つ下 |
| `L8` | 長さを書かない音の長さ |
| `T120` | 速さ。1 分の 4 分音符の数（32〜255） |
| `V8` | 音量（0〜15） |
| `C4&C8` | 同じ高さの音をつなぐ |

- 初めは `O4 L4 T120 V8` です。変えたものは次の `PLAY` に続き、`RUN` で戻ります。
- 曲の終わりの少し前に、次の文へ進みます。Ctrl-C で止まります。
- 端末が出せるのは 2 オクターブなので、`O4`・`O5` を 1 オクターブ高く鳴らします。外の音は、いちばん近いオクターブで鳴ります。
- 音の長さは 1/32 秒ごとです。速い曲の短い音は、長さが少しずれます。
- 端末は 1 音ずつしか出せないので、2 つ目からの曲は書き方を確かめるだけです。`@`・`S`・`M`・`Q`（音色など）は読み捨てます。

<!-- run only -->
```basic
10 PLAY "T140L4 CCGGAAG2 FFEEDDC2"
```

### WIDTH, CONSOLE

端末では意味がないので、後ろの数ごと読み捨てます（本物のプログラムをそのまま動かすため）。

## 入力

### INPUT

`INPUT ["文";か,]変数[,変数]…` … キーボードから値を受け取ります。

- 文の後が `;` なら `? ` が付き、`,` なら付きません。
- 2 つ以上なら `,` で区切って打ちます。`,` や前後の空白を含む文字列は、引用符で囲みます。
- 数が合わない・数でないものを打つと `?Redo from start` と出て、初めから聞き直します。

`INPUT #番号,変数[,変数]…` … ファイルから読みます（[OPEN](#open-as)）。

<!-- input: TARO,abc -->
<!-- input: TARO,20 -->
```basic
10 INPUT "NAME,AGE";N$,A
20 PRINT "HELLO ";N$;A+1
```

```text
NAME,AGE? TARO,abc
?Redo from start
NAME,AGE? TARO,20
HELLO TARO 21
```

### LINE INPUT

`LINE INPUT ["文";]文字列の変数` … 1 行を、`,` や引用符も含めてそのまま受け取ります。`? ` は付きません。`LINE INPUT #番号,変数` はファイルから 1 行です。

<!-- input: a, "b", c -->
```basic
10 LINE INPUT "TEXT> ";L$
20 PRINT "[";L$;"]"
```

```text
TEXT> a, "b", c
[a, "b", c]
```

### INKEY$

`INKEY$` … 打ってあるキーの 1 文字。なければ空の文字列で、待ちません。矢印は番号 28（右）・29（左）・30（上）・31（下）の文字です。

<!-- no run -->
```basic
10 K$=INKEY$:IF K$="" THEN 10
20 PRINT "KEY";ASC(K$)
30 IF K$<>"q" THEN 10
```

### KEY

`KEY(番号)` … そのキーを今押していれば -1、押していなければ 0 です。押している間だけ動かすゲームなどに使います。

- 番号は `INKEY$` の文字の番号です: 矢印は 28 右・29 左・30 上・31 下、スペースは 32、文字は `ASC("A")` など（大文字と小文字は区別しません）。いくつものキーを同時に調べられます。
- 前に調べた後で押して、もう放したキーも、1 回だけ -1 になります。
- **`KEY(0)` が 0 の端末では使えません**（いつも 0）。ふつうの端末は、キーを放したことを送らないためです。Windows Terminal と postty では使えます。
- `INKEY$` も一緒に使えます。

<!-- run only -->
```basic
10 X=10:IF KEY(0)=0 THEN PRINT "KEY は使えない端末です":END
20 X=X+KEY(29)-KEY(28):LOCATE X,5:PRINT " * ";
30 IF INKEY$<>"q" THEN SLEEP .03:GOTO 20
```

### MOUSE

`MOUSE(番号)` … マウスの今の位置とボタンです。

| 番号 | 値 |
|---|---|
| 0、1 | 横、縦の位置。絵の文と同じ点の数です（文字の位置にするには、横は 8、縦は 16（`SCREEN` 0・1 では 8）で割ります）。マウスがまだ動いていなければ -1 |
| 2、3 | 左、右のボタン。押していれば -1、押していなければ 0 |

- 前に調べた後で押して、もう放したボタンも、1 回だけ -1 になります。
- マウスを知らせない端末（シリアルの端末など）では、位置はいつも -1 です。使っている間、端末の文字を選ぶには Shift を押しながらドラッグします。

<!-- no run -->
```basic
10 CLS 3:PRINT "ドラッグで線。q で終わり"
20 X=MOUSE(0):Y=MOUSE(1)
30 IF MOUSE(2) AND X>=0 AND PX>=0 THEN LINE (PX,PY)-(X,Y),6
40 PX=X:PY=Y:IF INKEY$<>"q" THEN SLEEP .01:GOTO 20
```

### INPUT$

`INPUT$(文字数[,#番号])` … その文字数がそろうまで待って受け取ります。打った文字は画面に出ません。番号を付けるとファイルから読みます。

## 流れ

### GOTO

`GOTO 行番号` … その行へ移ります。

### IF, THEN, ELSE

`IF 条件 THEN 文か行番号 [ELSE 文か行番号]`、`IF 条件 GOTO 行番号 [ELSE …]` … 条件が 0 でなければ `THEN` の側、0 なら `ELSE` の側を動かします。

- どちらの側にも `:` で文を続けられます。全部を 1 行に書きます。
- `ELSE` は、いちばん近い `IF` と組になります。

```basic
10 FOR X=1 TO 3
20 IF X=1 THEN PRINT "ONE" ELSE IF X=2 THEN PRINT "TWO" ELSE PRINT "MANY"
30 NEXT
40 IF X>3 THEN 60
50 PRINT "SKIPPED"
60 PRINT "END"
```

```text
ONE
TWO
MANY
END
```

### FOR, TO, STEP, NEXT

`FOR 変数=始め TO 終わり [STEP 増やす数]` … `NEXT [変数[,変数]…]`

- 変数を増やしながら、終わりを越えるまで繰り返します。`STEP` を省くと 1 ずつです。
- 始めからもう越えていれば、1 回も動かしません。
- 終わった後の変数は、終わりの次の値です。
- `NEXT J,I` は `NEXT J:NEXT I` と同じです。
- 入れ子は 256 段までです。

```basic
10 FOR I=1 TO 3:PRINT I;:NEXT:PRINT "/";I
20 FOR I=10 TO 0 STEP -5:PRINT I;:NEXT:PRINT
30 FOR I=1 TO 2:FOR J=1 TO 2:PRINT I;J;",";:NEXT J,I:PRINT
40 FOR I=5 TO 1:PRINT "NEVER":NEXT
```

```text
 1  2  3 / 4
 10  5  0
 1  1 , 1  2 , 2  1 , 2  2 ,
```

### WHILE, WEND

`WHILE 条件` … `WEND` … 条件が 0 でない間、繰り返します。

```basic
10 A=1:WHILE A<100:A=A*2:WEND:PRINT A
```

```text
 128
```

### GOSUB, RETURN

`GOSUB 行番号`、`RETURN [行番号]` … その行へ移り、`RETURN` で `GOSUB` の次へ戻ります。`RETURN 行番号` は、戻る代わりにその行へ移ります。10,000 段まで重ねられます。

```basic
10 N=3:GOSUB 100:PRINT N
20 N=4:GOSUB 100:PRINT N
30 END
100 N=N*N:RETURN
```

```text
 9
 16
```

### ON

`ON 式 GOTO 行番号[,行番号]…`、`ON 式 GOSUB 行番号[,行番号]…` … 式が 1 なら 1 番目、2 なら 2 番目の行へ移ります。0 や、並びより大きければ、何もせず次へ進みます。

`ON ERROR GOTO 行番号` … エラーが起きたらその行へ移ります（[エラー](#error-err-erl)）。

```basic
10 FOR I=0 TO 3:ON I GOSUB 100,200:NEXT:END
100 PRINT "FIRST":RETURN
200 PRINT "SECOND":RETURN
```

```text
FIRST
SECOND
```

### END, STOP

`END` … ファイルを閉じて終わります。最後の行なら、なくてもかまいません。

`STOP` … `Break in 行番号` と出して止まります。変数はそのままなので、`PRINT` で中身を見て、[CONT](#cont) で続けられます。

```basic
10 PRINT "BEFORE":STOP
20 PRINT "AFTER"
```

```text
BEFORE
Break in 10
```

### REM

`REM 注釈`、`' 注釈` … 行の終わりまで読み飛ばします。

### SLEEP

`SLEEP 秒` … 待ちます。小数も書けます。Monocs の追加です。

## データ

### DATA, READ, RESTORE

`DATA 値[,値]…`、`READ 変数[,変数]…`、`RESTORE [行番号]`

- `READ` は、プログラムの中の `DATA` の値を、前から順に変数に入れます。足りなくなると `Out of DATA` です。
- `RESTORE` は、読む位置を最初（か、その行の `DATA`）に戻します。
- `,`・`:` や前後の空白を含む文字列は、引用符で囲みます。

```basic
10 READ N:FOR I=1 TO N:READ A$,P:PRINT A$;P:NEXT
20 RESTORE 40:READ A$:PRINT A$
30 DATA 2
40 DATA APPLE,120," A, B ",300
```

```text
APPLE 120
 A, B  300
APPLE
```

## エラーの扱い

### ERROR, ERR, ERL

`ON ERROR GOTO 行番号` … この後でエラーが起きたら、止まらずにその行へ移ります。`ERR` がエラーの番号、`ERL` が起きた行です。`ON ERROR GOTO 0` でやめます。エラーの処理の中で `ON ERROR GOTO 0` とすると、そのエラーの文を出して止まります。

`ERROR 番号` … その番号（1〜255）のエラーを起こします。[一覧](#エラーの一覧)にない番号は、自分の印に使えます。

### RESUME

エラーの処理を終えて、戻ります。

| 書き方 | 戻る所 |
|---|---|
| `RESUME` | エラーの起きた文をもう一度 |
| `RESUME NEXT` | その次の文 |
| `RESUME 行番号` | その行 |

`RESUME` しないでプログラムの終わりまで来ると `No RESUME` です。

```basic
10 ON ERROR GOTO 100
20 A=0:PRINT 10/A
30 PRINT "A IS";A
40 ERROR 200:PRINT "END":END
100 PRINT "ERR";ERR;"LINE";ERL
110 IF ERR=11 THEN A=5:RESUME
120 RESUME NEXT
```

```text
ERR 11 LINE 20
 2
A IS 5
ERR 200 LINE 40
END
```

## 数の関数

角はラジアンです。下の `SQR` から `ATN` までの結果は、倍精度を渡すと倍精度、ほかは単精度です。

### ABS, SGN

`ABS(数)`、`SGN(数)` … 絶対値と、符号（正なら 1、0 なら 0、負なら -1）。

### INT, FIX

`INT(数)`、`FIX(数)` … 小数を取り除きます。`INT` は小さいほうの整数に、`FIX` は 0 の方向に切り捨てます。

```basic
10 PRINT INT(2.5);INT(-2.5);FIX(-2.5);SGN(-3);ABS(-3)
```

```text
 2 -3 -2 -1  3
```

### CINT, CSNG, CDBL

`CINT(数)`、`CSNG(数)`、`CDBL(数)` … 整数（四捨五入）・単精度・倍精度にします。

```basic
10 PRINT CINT(2.5);CINT(-2.5);CSNG(1/3#);CDBL(.5)
```

```text
 3 -2  .333333  .5
```

### SQR, EXP, LOG

`SQR(数)`、`EXP(数)`、`LOG(数)` … 平方根、e の何乗か、自然対数。`SQR` に負の数、`LOG` に 0 以下を渡すと `Illegal function call` です。

```basic
10 PRINT SQR(2);SQR(2#);EXP(1);LOG(10);LOG(1000)/LOG(10)
```

```text
 1.41421  1.414213562373095  2.71828  2.30259  3
```

### SIN, COS, TAN, ATN

`SIN(角)`、`COS(角)`、`TAN(角)`、`ATN(数)` … 三角関数と、逆正接。円周率は `ATN(1)*4`（倍精度なら `ATN(1#)*4`）で作れます。

```basic
10 PI#=ATN(1#)*4:PRINT PI#
20 PRINT SIN(PI#/6);COS(PI#/3);TAN(PI#/4)
```

```text
 3.141592653589793
 .4999999999999999  .5000000000000001  .9999999999999999
```

### RND, RANDOMIZE

`RND[(数)]` … 0 以上 1 未満の乱数。数が正か、書かなければ次の乱数、0 なら前と同じ乱数、負ならその数で並びを決め直します。

`RANDOMIZE [数]` … 乱数の並びを、その数で決めます。省くと時刻で決めるので、毎回違う並びになります（しなければ、`basic` を始めるたびに同じ並びです）。

1 から 6 の整数なら `INT(RND(1)*6)+1` です。

<!-- run only -->
```basic
10 RANDOMIZE:FOR I=1 TO 5:PRINT INT(RND(1)*6)+1;:NEXT:PRINT
```

## 文字列の関数

文字の数で数えます。日本語も 1 文字は 1 です。

### LEN

`LEN(文字列)` … 文字の数。

### LEFT$, RIGHT$, MID$

`LEFT$(文字列,数)`、`RIGHT$(文字列,数)`、`MID$(文字列,位置[,数])` … 左から・右から・途中から取り出します。位置は 1 からです。`MID$` の数を省くと終わりまでです。

`MID$(変数,位置[,数])=文字列` … 変数の途中を書き換えます。長さは変わりません。

```basic
10 A$="MONOCS BASIC":PRINT LEN(A$);LEFT$(A$,6);"/";RIGHT$(A$,5);"/";MID$(A$,3,2)
20 PRINT LEN("日本語");MID$("日本語",2,1)
30 MID$(A$,8,5)="BIRDS":PRINT A$
```

```text
 12 MONOCS/BASIC/NO
 3 本
MONOCS BIRDS
```

### INSTR

`INSTR([始め,]文字列,探すもの)` … 見つかった位置（1 から）。なければ 0 です。

```basic
10 PRINT INSTR("BANANA","NA");INSTR(4,"BANANA","NA");INSTR("BANANA","X")
```

```text
 3  5  0
```

### ASC, CHR$

`ASC(文字列)`、`CHR$(番号)` … 1 文字目の番号と、その番号の文字。番号は Unicode です。空の文字列の `ASC` は `Illegal function call` です。

```basic
10 PRINT ASC("A");CHR$(66);ASC("あ");CHR$(&H3042)
```

```text
 65 B 12354 あ
```

### STR$, VAL

`STR$(数)`、`VAL(文字列)` … 数を `PRINT` と同じ形の文字列に（後ろの空白はなし）、文字列の頭の数を数にします。数で始まらなければ 0 です。

```basic
10 PRINT "[";STR$(12);"]";VAL("12.5CM");VAL("&HFF");VAL("ABC")
```

```text
[ 12] 12.5  255  0
```

### HEX$, OCT$

`HEX$(数)`、`OCT$(数)` … 16 進・8 進の文字列。-32768〜65535 の範囲です。

```basic
10 PRINT HEX$(255);" ";HEX$(-1);" ";OCT$(8);" ";RIGHT$("000"+HEX$(10),4)
```

```text
FF FFFF 10 000A
```

### STRING$, SPACE$

`STRING$(数,文字か番号)`、`SPACE$(数)` … 同じ文字・空白を並べた文字列。

```basic
10 PRINT STRING$(10,"-");STRING$(3,65);"[";SPACE$(3);"]"
```

```text
----------AAA[   ]
```

## 時刻と機械

### TIME$, DATE$, TIMER

`TIME$`、`DATE$`、`TIMER` … 今の時刻（`12:34:56`）、日付（`26/12/24`。年は 2 桁）、午前 0 時からの秒（小数も）。時計は合わせられません。

<!-- run only -->
```basic
10 T=TIMER:SLEEP .1:PRINT TIME$;" ";DATE$;TIMER-T
```

### GPIO

`GPIO ピン,値` … ピンを出力にして、値が 0 なら 0V、ほかは 3.3V にします。

`GPIO(ピン)` … ピンをプルアップの入力にして、読みます。何もつながなければ 1、GND につながれば 0 です。

ピンは BCM の番号です。Monocs の追加です。

<!-- no run -->
```basic
10 IF GPIO(27)=0 THEN GPIO 17,1 ELSE GPIO 17,0
20 SLEEP .01:GOTO 10
```

### FRE

`FRE(0)` … 空いているメモリのバイト数。かっこの中の数は使いません。

### SHELL

`SHELL ["コマンド"]` … シェルのコマンドを動かします。省くとシェルに入り、`exit` で戻ります。

```basic
10 SHELL "echo hello"
```

```text
hello
```

## 絵

描ける広さは、`SCREEN 0` で 640×200、`SCREEN 3` で 640×400 の点、`SCREEN 4` で端末の窓に合わせた広さです。左上が (0,0) で、色は 0〜7 です。外にはみ出した所は描きません。

座標はどこでも、`(x,y)` の代わりに `STEP(dx,dy)`（最後の点からの差）と書けます。端末への出し方は [BASIC の「絵」](basic.md#絵)にあります。

### SCREEN

`SCREEN 番号` … 0 か 1 で 640×200（始めの形）、2 か 3 で 640×400、4 で端末の窓に合わせた広さ。広さが変わると、絵は消えます。後ろの引数は使いません。

- `SCREEN 4` の広さは、1 文字を 8×16 点として決まります。120 桁×40 行の窓なら 960×640 です（512 桁×160 行まで）。`LOCATE` の 1 桁・1 行と絵の位置の合い方は、`SCREEN 3` と同じです。
- 広さが決まるのは `SCREEN 4` を動かしたときです。後で窓の大きさを変えたら、もう一度 `SCREEN 4` を動かすと合います。
- 端末でないとき（出力をファイルに向けたときなど）は、80 桁×25 行とみなします。
- `SCREEN 4` は N88-BASIC にはありません。

### GWIDTH, GHEIGHT

`GWIDTH`、`GHEIGHT` … 今の絵の横と縦の広さ（点の数）です。いちばん右下の点は `(GWIDTH-1,GHEIGHT-1)` です。N88-BASIC にはありません。例は、真ん中に、画面の半分の高さの円を描きます。

```basic
10 PRINT GWIDTH;GHEIGHT
20 SCREEN 3:CLS 3:PRINT GWIDTH;GHEIGHT
30 CIRCLE (GWIDTH/2,GHEIGHT/2),GHEIGHT/4,6
40 PRINT POINT(420,200)
```

```text
 640  200
 640  400
 6
```

### PSET, PRESET

`PSET (x,y)[,色]`、`PRESET (x,y)[,色]` … 点を打ちます。色を省くと、`PSET` は `COLOR` の絵の色、`PRESET` は背景の色です。

### LINE

`LINE [(x0,y0)]-(x1,y1)[,[色][,[B か BF][,模様]]]` … 線を引きます。`B` は四角、`BF` は塗った四角です。始めの点を省くと、最後の点からです。模様は 16 点分のビットで、`&HF0F0` なら破線です。

```basic
10 SCREEN 3:CLS 3
20 LINE (0,0)-(100,50),2:LINE -(200,0),4
30 LINE (10,60)-(90,90),1,B:LINE (110,60)-(190,90),6,BF
40 LINE (0,100)-(200,100),7,,&HF0F0
50 PRINT POINT(0,0);POINT(150,75);POINT(50,75);POINT(700,0)
```

```text
 2  6  0 -1
```

### CIRCLE

`CIRCLE (x,y),半径[,[色][,[始め][,[終わり][,[比率][,F[,塗る色]]]]]]`

- 始めと終わりはラジアンの角（0〜6.2832）で、右から左回りです。負にすると、中心からの線も引きます（扇形）。
- 比率は縦÷横です。省くと、`SCREEN 3` では 1、`SCREEN 0` では 0.5 です（点が縦長なので、丸く見えます）。
- `F` を付けると塗ります。

```basic
10 SCREEN 3:CLS 3
20 CIRCLE (100,100),50,2
30 CIRCLE (250,100),50,4,-.5,-2
40 CIRCLE (400,100),50,6,,,.5,F
50 PRINT POINT(150,100);POINT(100,100);POINT(400,100)
```

```text
 2  0  6
```

### PAINT

`PAINT (x,y)[,色][,境の色]` … その点から、境の色に当たるまで塗ります。境の色を省くと、塗る色と同じです。

```basic
10 SCREEN 3:CLS 3
20 CIRCLE (100,100),50,2:PAINT (100,100),4,2
30 PRINT POINT(100,100);POINT(200,100)
```

```text
 4  0
```

### GET, PUT

`GET@ (x0,y0)-(x1,y1),配列`、`PUT@ (x,y),配列[,方法]` … 四角い範囲を配列に切り取り、別の場所に貼ります（`@` は省けます）。

- 整数の配列なら、上端は `((幅+7)\8)*高さ*3/2+2` あれば足ります。
- 方法は `PSET`（そのまま）、`PRESET`（色を反転）、`OR`、`AND`、`XOR`（省いたとき。同じ場所に 2 回貼ると元に戻ります）です。

```basic
10 SCREEN 3:CLS 3:DIM A%(200)
20 LINE (0,0)-(15,15),2,BF
30 GET@ (0,0)-(15,15),A%
40 PUT@ (100,100),A%,PSET:PRINT POINT(105,105)
50 PUT@ (100,100),A%:PRINT POINT(105,105)
```

```text
 2
 0
```

### POINT

`POINT(x,y)` … その点の色の番号。画面の外は -1 です。

## ファイル

### OPEN, AS

`OPEN "名前" FOR INPUT AS #番号`、`… FOR OUTPUT …`、`… FOR APPEND …` … ファイルを、読む・新しく書く・後ろに足すために開きます。番号は 1〜15 です。`OUTPUT` は、前の中身を消します。

| 文・関数 | 内容 |
|---|---|
| `PRINT #番号,…` | 画面と同じ形で書く。`PRINT #番号,USING …` も |
| `WRITE #番号,…` | `,` と引用符を付けて書く |
| `INPUT #番号,変数…` | `,` か改行で区切った値を読む。数は空白でも区切る |
| `LINE INPUT #番号,変数` | 1 行をそのまま読む |
| `INPUT$(文字数,#番号)` | その文字数を読む |

```basic
10 OPEN "test.txt" FOR OUTPUT AS #1
20 WRITE #1,"APPLE",120:WRITE #1,"A, B",300
30 CLOSE #1
40 OPEN "test.txt" FOR INPUT AS #1
50 WHILE NOT EOF(1):INPUT #1,N$,P:PRINT N$;P:WEND
60 CLOSE #1
```

```text
APPLE 120
A, B 300
```

### CLOSE

`CLOSE [#番号[,#番号]…]` … ファイルを閉じます。番号を省くと全部です。`END`・`RUN`・`NEW` でも閉じます。

### EOF, LOF

`EOF(番号)`、`LOF(番号)` … もう読むものがなければ -1、あれば 0。ファイルの大きさ（バイト）。`EOF` は、`INPUT` で開いたファイルだけです。

### FILES

`FILES ["フォルダ"]` … ファイルの一覧を出します。フォルダには `/` が付きます。

### KILL, NAME, CHDIR

`KILL "名前"`、`NAME "古い名前" AS "新しい名前"`、`CHDIR "フォルダ"` … ファイルを消す・名前を変える・今のフォルダを変えます。

```basic
10 OPEN "a.txt" FOR OUTPUT AS #1:PRINT #1,"HI":CLOSE
20 NAME "a.txt" AS "b.txt"
30 OPEN "b.txt" FOR INPUT AS #1:LINE INPUT #1,A$:PRINT A$;LOF(1):CLOSE
40 KILL "b.txt"
```

```text
HI 3
```

## プログラムの操作

`Ok` の画面で打つものです。`NEW`・`LOAD`・`MERGE`・`DELETE`・`RENUM` をプログラムの中で使うと、そこで終わります。

### RUN

`RUN [行番号]` … 変数を消して、最初（か、その行）から動かします。`RUN "名前"` は、読み込んで動かします。

シェルから `basic FILE.bas` で動かしたときは、エラーで止まると終了の値が 1、ほかは 0 です。

### LIST

`LIST [行番号][-[行番号]]` … プログラムを出します。`LIST 100`、`LIST 100-200`、`LIST -200`、`LIST 100-` と書けます。

### NEW

`NEW` … プログラムと変数を消します。保存していないものは戻りません。

### SAVE, LOAD, MERGE

`SAVE "名前"`、`LOAD "名前"`、`MERGE "名前"` … 保存する・読み込む・今のプログラムに足します（同じ番号の行は置き換わります）。

- 名前に `.` がなければ `.bas` が付きます。同じ名前のファイルには、聞かずに上書きします。
- 中身はふつうの文字のファイルなので、ほかのエディタでも書けます。番号のない行があると `Direct statement in file` です。

### AUTO

`AUTO [始め][,間隔]` … 行番号を自動で付けながら打てます（省くと 10 から 10 ずつ）。空の行か Ctrl-C で終わります。もうある行は、中身を出してその場で直せます。

### EDIT

`EDIT 行番号` … その行を出して、その場で直します。番号を変えると、元の行を残して写しができます。

### DELETE

`DELETE 行番号[-[行番号]]` … 行を消します。範囲の書き方は `LIST` と同じです。1 行なら、番号だけ打っても消えます。

### RENUM

`RENUM [新しい番号][,[元の番号][,間隔]]` … 番号を付け直します（省くと、全部を 10 から 10 ずつ）。`GOTO`・`GOSUB`・`THEN` などの行番号も直します。ない行を指しているものは `Undefined line` と知らせます。`IF ERL=100` のような式の中の番号は直しません。

### CONT

`CONT` … Ctrl-C・`STOP`・`END` で止まった所から続けます。プログラムを直した後や、エラーで止まった後は `Can't continue` です。

### TRON, TROFF

`TRON`、`TROFF` … 動かした行の番号を `[10]` のように出す・やめます。

```basic
10 TRON
20 FOR I=1 TO 2
30 NEXT
40 TROFF
```

```text
[20][30][30][40]
```

### SYSTEM, EXIT, QUIT

`SYSTEM` … BASIC を終わります。`EXIT` と `QUIT` も同じです（Monocs の追加）。

## エラーの一覧

止まったときは `エラーの文 in 行番号` と出ます。

| 番号 | 文 | 意味 |
|---|---|---|
| 1 | `NEXT without FOR` | `NEXT` に合う `FOR` がない |
| 2 | `Syntax error` | 書き方の誤り |
| 3 | `RETURN without GOSUB` | `GOSUB` していないのに `RETURN` |
| 4 | `Out of DATA` | `READ` する `DATA` が足りない |
| 5 | `Illegal function call` | 引数の値がおかしい |
| 6 | `Overflow` | 数が型の範囲を越えた |
| 7 | `Out of memory` | メモリか、入れ子の深さが足りない |
| 8 | `Undefined line number` | その行がない |
| 9 | `Subscript out of range` | 配列の番号が範囲の外か、次元の数が違う |
| 10 | `Duplicate Definition` | 同じ配列をもう一度 `DIM` した |
| 11 | `Division by zero` | 0 で割った |
| 12 | `Illegal direct` | プログラムの中だけの文を、直接打った |
| 13 | `Type mismatch` | 数と文字列を取り違えている |
| 17 | `Can't continue` | `CONT` で続けられない |
| 18 | `Undefined user function` | `DEF FN` していない関数 |
| 19 | `No RESUME` | エラーの処理に `RESUME` がない |
| 20 | `RESUME without error` | エラーがないのに `RESUME` |
| 22 | `Missing operand` | 式や番号が足りない |
| 23 | `Line buffer overflow` | 行が長すぎる（今は起きません） |
| 26 | `FOR without NEXT` | 動かさない `FOR` に合う `NEXT` がない |
| 29 | `WHILE without WEND` | 動かさない `WHILE` に合う `WEND` がない |
| 30 | `WEND without WHILE` | `WEND` に合う `WHILE` がない |
| 52 | `Bad file number` | ファイルの番号が 1〜15 でない |
| 53 | `File not found` | ファイルがない |
| 54 | `File already open` | その番号はもう開いている |
| 55 | `Input past end` | ファイルの終わりを越えて読んだ |
| 56 | `Bad file name` | 名前が空 |
| 57 | `Direct statement in file` | 読み込んだファイルに、番号のない行がある |
| 60 | `File not OPEN` | 開いていない番号 |
| 64 | `Disk I/O error` | 読み書きに失敗した |

ほかの番号は `Unprintable error` です。番号は N88-BASIC に合わせたつもりですが、本物とは比べていません。

## 決まった大きさ

| もの | 上限 |
|---|---|
| 行番号 | 65529 |
| 打てる 1 行の長さ | 1023 バイト（日本語は 1 文字 3 バイト） |
| 変数の名前 | 40 文字 |
| 配列 | 8 次元、上端 32767、全部で約 6,700 万個 |
| `FOR`・`WHILE` の入れ子 | それぞれ 256 段 |
| `GOSUB` の重なり | 10,000 段 |
| `DEF FN` の引数、呼び合いの深さ | 8 個、100 段 |
| 同時に開くファイル | 15 個 |
