# BASIC

日本語 | [English](../en/manual/basic.md)

`basic` は、N88-BASIC 風の BASIC です。番号を付けて打った行はプログラムになり、番号のない行はすぐに動きます。

```
/> basic
Monocs BASIC 0.1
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
- 例は `/usr/share/samples/basic`（`graph`・`ball`・`guess`・`stars`・`music`・`block`・`led`・`mandel`）。

## 文

| 種類 | 文 |
|---|---|
| 表示・入力 | `PRINT`（`?`）、`PRINT USING`、`INPUT`、`LINE INPUT`、`WRITE` |
| 流れ | `IF … THEN … ELSE`、`FOR … TO … STEP`・`NEXT`、`WHILE`・`WEND`、`GOTO`、`GOSUB`・`RETURN`、`ON … GOTO`・`GOSUB`、`END`、`STOP` |
| 変数 | `LET`、`DIM`、`ERASE`、`OPTION BASE`、`SWAP`、`DEFINT`・`DEFSNG`・`DEFDBL`・`DEFSTR`、`DEF FN`、`CLEAR` |
| データ | `DATA`・`READ`・`RESTORE` |
| エラー | `ON ERROR GOTO`、`RESUME`、`ERROR` |
| 画面 | `CLS`（1 文字、2 絵、3 両方）、`LOCATE 桁,行`（0 から）、`COLOR 文字[,背景[,,絵]]` |
| 音 | `PLAY "CDEFG"`（端末が鳴らす。Windows Terminal と postty）、`BEEP` |
| 絵 | `SCREEN`、`PSET`・`PRESET`、`LINE`、`CIRCLE`、`PAINT`、`GET@`・`PUT@`、`COLOR=(番号,色)` |
| ファイル | `OPEN "名前" FOR INPUT（OUTPUT・APPEND）AS #1`、`PRINT #1`、`INPUT #1`、`LINE INPUT #1`、`CLOSE` |
| プログラム | `LIST`、`RUN`、`NEW`、`SAVE`、`LOAD`、`MERGE`、`DELETE`、`RENUM`、`AUTO`、`EDIT`、`CONT`、`TRON`・`TROFF` |
| フォルダ | `FILES`、`KILL`、`NAME … AS …`、`CHDIR` |
| ほか | `RANDOMIZE`、`REM`（`'`）、`SYSTEM` |
| Monocs の追加 | `GPIO ピン,値`（出力）、`SLEEP 秒`（小数も）、`SHELL "コマンド"` |

色は 0 黒、1 青、2 赤、3 紫、4 緑、5 水色、6 黄、7 白です（7 は端末のふつうの色）。

## 関数

- 数: `ABS` `INT` `FIX` `SGN` `SQR` `SIN` `COS` `TAN` `ATN` `EXP` `LOG` `RND` `CINT` `CSNG` `CDBL`
- 文字列: `LEN` `LEFT$` `RIGHT$` `MID$` `INSTR` `CHR$` `ASC` `STR$` `VAL` `STRING$` `SPACE$` `HEX$` `OCT$`
- ほか: `INKEY$` `INPUT$` `TIME$` `DATE$` `TIMER` `POS` `CSRLIN` `EOF` `LOF` `ERR` `ERL` `FRE` `POINT(x,y)`（点の色）`KEY(n)`（押しているキー）`MOUSE(n)`（マウス）`GPIO(ピン)`（プルアップの入力）、`PRINT` の中の `TAB` `SPC`

演算は、強い順に `^`、負の符号、`*` `/`、`\`（整数の割り算）、`MOD`、`+` `-`、比べる、`NOT` `AND` `OR` `XOR` `EQV` `IMP`。

## 絵

```
10 SCREEN 3:CLS 3
20 LINE (100,100)-(300,250),4,BF
30 CIRCLE (400,200),80,6:PAINT (400,200),2,6
```

- 広さは `SCREEN 0` が 640×200、`SCREEN 3` が 640×400、`SCREEN 4` が窓に合わせた大きさ（`GWIDTH`・`GHEIGHT`）。
- Sixel の出る端末（Windows Terminal 1.22 以降など）では点で、ほかでは点字の文字で出ます。
- 環境変数 `BASIC_GRAPHICS`（`sixel`・`braille`・`none`）で出し方を、`BASIC_COMPILE`（`0`・`1`）で機械語に直すかを選べます。
- 動く絵は、1 コマごとに `SLEEP .03` で待つと滑らかです。

## 数の型

| 印 | 型 | 範囲・桁 |
|---|---|---|
| `%` | 整数 | -32768〜32767 |
| `!`（印なし） | 単精度 | 表示は 6 桁。1000000 は `1E+06` になります |
| `#` | 倍精度 | 表示は 16 桁 |
| `$` | 文字列 | 長さの決まりなし |

## 速さ

長く動くプログラムは、途中で自動で機械語に直します。することはありません。`DEFINT I-N` などで、繰り返しの変数を整数にすると速くなります。

## N88-BASIC との違い

- `PLAY` は 1 音ずつで、和音と音色はありません。
- `POKE`・`USR`、ランダムアクセスのファイル、`WINDOW`・`VIEW` はありません。
- 前の行を直すのは、画面の上ではなく `EDIT` で。
- 文字は UTF-8 です。`LEN("日本")` は 2 になります。
- `SCREEN 4`・`GWIDTH`・`GHEIGHT` は Monocs だけのものです。
