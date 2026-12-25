# BASIC

日本語 | [English](../en/manual/basic.md)

`basic` は、N88-BASIC 風の BASIC です。番号を付けて打った行はプログラムになり、番号のない行はすぐに動きます。

```
/> basic
Monocs BASIC 0.1 (N88-BASIC style)
Ok
PRINT 2+3
 5
Ok
10 FOR I=1 TO 3
20 PRINT "HELLO";I
30 NEXT
RUN
HELLO 1
HELLO 2
HELLO 3
Ok
SAVE "HELLO"
Ok
```

- 終わるときは `SYSTEM`（`EXIT`・`QUIT` でも）か、行の頭で Ctrl-D。動いているプログラムは Ctrl-C で止まり、`CONT` で続きから動きます。
- ↑ ↓ で前に打った行を出せます。直したい行は `EDIT 番号` で出して、その場で直せます。
- `basic FILE.bas` で、プログラムを動かしてそのままシェルに戻ります。
- 文と関数の詳しい説明と例は [BASIC リファレンス](basic-reference.md) にあります。
- 例は `/usr/share/samples/basic`（絵 graph、跳ねる玉 ball、数当て guess、星空 stars、LED の点滅 led、マンデルブロ集合 mandel、速さ bench）。

## 文

| 種類 | 文 |
|---|---|
| 表示・入力 | `PRINT`（`?`）、`PRINT USING`、`INPUT`、`LINE INPUT`、`WRITE` |
| 流れ | `IF … THEN … ELSE`、`FOR … TO … STEP`・`NEXT`、`WHILE`・`WEND`、`GOTO`、`GOSUB`・`RETURN`、`ON … GOTO`・`GOSUB`、`END`、`STOP` |
| 変数 | `LET`、`DIM`、`ERASE`、`OPTION BASE`、`SWAP`、`DEFINT`・`DEFSNG`・`DEFDBL`・`DEFSTR`、`DEF FN`、`CLEAR` |
| データ | `DATA`・`READ`・`RESTORE` |
| エラー | `ON ERROR GOTO`、`RESUME`、`ERROR` |
| 画面 | `CLS`（1 文字、2 絵、3 両方）、`LOCATE 桁,行`（0 から）、`COLOR 文字[,背景[,,絵]]`、`BEEP` |
| 絵 | `SCREEN`、`PSET`・`PRESET`、`LINE`、`CIRCLE`、`PAINT`、`GET@`・`PUT@`、`COLOR=(番号,色)`（下の「絵」） |
| ファイル | `OPEN "名前" FOR INPUT（OUTPUT・APPEND）AS #1`、`PRINT #1`、`INPUT #1`、`LINE INPUT #1`、`CLOSE` |
| プログラム | `LIST`、`RUN`、`NEW`、`SAVE`、`LOAD`、`MERGE`、`DELETE`、`RENUM`、`AUTO`、`EDIT`、`CONT`、`TRON`・`TROFF` |
| フォルダ | `FILES`、`KILL`、`NAME … AS …`、`CHDIR` |
| ほか | `RANDOMIZE`、`REM`（`'`）、`SYSTEM` |
| Monocs の追加 | `GPIO ピン,値`（出力）、`SLEEP 秒`（小数も）、`SHELL "コマンド"` |

色は 0 黒、1 青、2 赤、3 紫、4 緑、5 水色、6 黄、7 白です（7 は端末のふつうの色）。

## 関数

- 数: `ABS` `INT` `FIX` `SGN` `SQR` `SIN` `COS` `TAN` `ATN` `EXP` `LOG` `RND` `CINT` `CSNG` `CDBL`
- 文字列: `LEN` `LEFT$` `RIGHT$` `MID$` `INSTR` `CHR$` `ASC` `STR$` `VAL` `STRING$` `SPACE$` `HEX$` `OCT$`
- ほか: `INKEY$` `INPUT$` `TIME$` `DATE$` `TIMER` `POS` `CSRLIN` `EOF` `LOF` `ERR` `ERL` `FRE` `POINT(x,y)`（点の色）`GPIO(ピン)`（プルアップの入力）、`PRINT` の中の `TAB` `SPC`

演算は、強い順に `^`、負の符号、`*` `/`、`\`（整数の割り算）、`MOD`、`+` `-`、比べる、`NOT` `AND` `OR` `XOR` `EQV` `IMP`。

## 絵

```
10 SCREEN 3:CLS 3
20 LINE (100,100)-(300,250),4,BF
30 CIRCLE (400,200),80,6:PAINT (400,200),2,6
```

| 文 | 内容 |
|---|---|
| `SCREEN 0`・`SCREEN 3` | 640×200（始めの形）・640×400 の点、8 色 |
| `SCREEN 4` | 端末の窓に合わせた広さ（1 文字が 8×16 点。120 桁×40 行なら 960×640）。広さは `GWIDTH`・`GHEIGHT` |
| `PSET (x,y)[,色]`・`PRESET (x,y)` | 点を打つ・消す |
| `LINE (x0,y0)-(x1,y1)[,色][,B か BF][,模様]` | 線、`B` で四角、`BF` で塗った四角。始めの点を省くと前の点から |
| `CIRCLE (x,y),半径[,色][,始め][,終わり][,比率][,F[,色]]` | 円・弧・楕円。角はラジアンで、負にすると中心からの線も引く（扇形）。`F` で塗る |
| `PAINT (x,y)[,色][,境の色]` | 境の色まで塗る |
| `GET@ (x0,y0)-(x1,y1),配列`・`PUT@ (x,y),配列[,方法]` | 切り取りと貼り付け。方法は `PSET`・`PRESET`・`OR`・`AND`・`XOR`（始めは XOR: 2 回貼ると元に戻る） |

- 座標は `STEP(dx,dy)` で前の点からの差にもできます。`SCREEN 0`〜`3` は文字の 80×25 の画面と、`SCREEN 4` は窓全体と重なるので、`LOCATE` で絵に文字を添えられます。
- `GET@` の配列は、整数なら `((幅+7)\8)*高さ*3/2+2` 個要ります。
- 絵は、端末が **Sixel** に対応していれば本物の点で（Windows Terminal 1.22 以降など。始めに端末に聞きます）、なければ点字の文字で出ます。環境変数 `BASIC_GRAPHICS` を `sixel`・`braille`・`none` にすると、選べます。
- 端末に送るのは 30 ミリ秒に 1 回までと、`SLEEP`・`INPUT` などで待つ前です。動く絵は、1 コマ描いたら `SLEEP .03` で待つと滑らかです。

## 数の型

| 印 | 型 | 範囲・桁 |
|---|---|---|
| `%` | 整数 | -32768〜32767 |
| `!`（印なし） | 単精度 | 表示は 6 桁。1000000 は `1E+06` になります |
| `#` | 倍精度 | 表示は 16 桁 |
| `$` | 文字列 | 長さの決まりなし |

繰り返しの変数は、`DEFINT I` などで整数にしておくと確実です。大きな数を扱うときは `#` を付けてください。

## 速さ

動かし始めはインタプリタで、しばらく（約 2 万文）動き続けたプログラムは、C に直して slimcc でコンパイルし、続きを機械語で動かします。いつものとおり `RUN` するだけで、することはありません。結果もエラーの出方も、インタプリタのときと同じです。

- 速くなるのは、計算・配列・`IF`・`FOR`・`GOSUB`・文字列の計算などです。`PRINT`・`LINE`・`INPUT` などの文は、直した後もインタプリタの部品が動かすので、あまり変わりません。
- 目安（Zero 2 W、コンパイルの時間を含む）: 2,000 個の並べ替え 3.6 → 0.13 秒、`mandel` の計算（絵は出さずに）5.1 → 0.23 秒。
- 速くするこつ: 繰り返しや配列の番号に使う変数を `DEFINT I-N` などで整数にします。
- 行を直すと、次に動かすときにコンパイルし直します。
- 環境変数 `BASIC_COMPILE` を `0` にするといつもインタプリタ、`1` にすると初めからコンパイルします。`BASIC_DUMP=ファイル` で、できた C を見られます。

## N88-BASIC との違い

- 本物とは比べていません。資料で確かめられなかった細かい所（単精度の表示の桁数、ファイルのエラーの番号）は、記憶と似た BASIC に合わせています。
- 音（`PLAY`）、機械語（`POKE`・`USR`）、ランダムアクセスのファイル、`WINDOW`・`VIEW`、絵のページ（`SCREEN` の 2 つ目から後ろ）はありません。`CONSOLE`・`WIDTH` は読み捨てます。
- 絵の上に文字を書くと、その文字のますの絵は見えなくなります（本物は文字のすき間から見えます）。
- 画面のカーソルを動かして前の行を直すことはできません（`EDIT` を使います）。
- `SCREEN 4`・`GWIDTH`・`GHEIGHT` は、本物にはない Monocs だけのものです。
- 文字は UTF-8 です。`LEN("日本")` は 2 で、日本語も 1 文字と数えます。`ASC`・`CHR$` は Unicode の番号です。
- プログラムのファイルは、ふつうの文字のファイルです（`mi` でも直せます）。名前に `.` がなければ `.bas` が付きます。
