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

- 終わるときは `SYSTEM` か、行の頭で Ctrl-D。動いているプログラムは Ctrl-C で止まり、`CONT` で続きから動きます。
- ↑ ↓ で前に打った行を出せます。直したい行は `EDIT 番号` で出して、その場で直せます。
- `basic FILE.bas` で、プログラムを動かしてそのままシェルに戻ります。
- 例は `/usr/share/samples/basic`（数当て guess、星空 stars、LED の点滅 led、速さ bench）。

## 文

| 種類 | 文 |
|---|---|
| 表示・入力 | `PRINT`（`?`）、`PRINT USING`、`INPUT`、`LINE INPUT`、`WRITE` |
| 流れ | `IF … THEN … ELSE`、`FOR … TO … STEP`・`NEXT`、`WHILE`・`WEND`、`GOTO`、`GOSUB`・`RETURN`、`ON … GOTO`・`GOSUB`、`END`、`STOP` |
| 変数 | `LET`、`DIM`、`ERASE`、`OPTION BASE`、`SWAP`、`DEFINT`・`DEFSNG`・`DEFDBL`・`DEFSTR`、`DEF FN`、`CLEAR` |
| データ | `DATA`・`READ`・`RESTORE` |
| エラー | `ON ERROR GOTO`、`RESUME`、`ERROR` |
| 画面 | `CLS`、`LOCATE 桁,行`（0 から）、`COLOR 文字[,背景]`、`BEEP` |
| ファイル | `OPEN "名前" FOR INPUT（OUTPUT・APPEND）AS #1`、`PRINT #1`、`INPUT #1`、`LINE INPUT #1`、`CLOSE` |
| プログラム | `LIST`、`RUN`、`NEW`、`SAVE`、`LOAD`、`MERGE`、`DELETE`、`RENUM`、`AUTO`、`EDIT`、`CONT`、`TRON`・`TROFF` |
| フォルダ | `FILES`、`KILL`、`NAME … AS …`、`CHDIR` |
| ほか | `RANDOMIZE`、`REM`（`'`）、`SYSTEM` |
| Monocs の追加 | `GPIO ピン,値`（出力）、`SLEEP 秒`（小数も）、`SHELL "コマンド"` |

色は 0 黒、1 青、2 赤、3 紫、4 緑、5 水色、6 黄、7 白です（7 は端末のふつうの色）。

## 関数

- 数: `ABS` `INT` `FIX` `SGN` `SQR` `SIN` `COS` `TAN` `ATN` `EXP` `LOG` `RND` `CINT` `CSNG` `CDBL`
- 文字列: `LEN` `LEFT$` `RIGHT$` `MID$` `INSTR` `CHR$` `ASC` `STR$` `VAL` `STRING$` `SPACE$` `HEX$` `OCT$`
- ほか: `INKEY$` `INPUT$` `TIME$` `DATE$` `TIMER` `POS` `CSRLIN` `EOF` `LOF` `ERR` `ERL` `FRE` `GPIO(ピン)`（プルアップの入力）、`PRINT` の中の `TAB` `SPC`

演算は、強い順に `^`、負の符号、`*` `/`、`\`（整数の割り算）、`MOD`、`+` `-`、比べる、`NOT` `AND` `OR` `XOR` `EQV` `IMP`。

## 数の型

| 印 | 型 | 範囲・桁 |
|---|---|---|
| `%` | 整数 | -32768〜32767 |
| `!`（印なし） | 単精度 | 表示は 6 桁。1000000 は `1E+06` になります |
| `#` | 倍精度 | 表示は 16 桁 |
| `$` | 文字列 | 長さの決まりなし |

繰り返しの変数は、`DEFINT I` などで整数にしておくと確実です。大きな数を扱うときは `#` を付けてください。

## N88-BASIC との違い

- 本物とは比べていません。資料で確かめられなかった細かい所（単精度の表示の桁数、ファイルのエラーの番号）は、記憶と似た BASIC に合わせています。
- 絵（`LINE`・`CIRCLE`・`PSET` など）、音（`PLAY`）、機械語（`POKE`・`USR`）、ランダムアクセスのファイルはありません。`SCREEN`・`CONSOLE`・`WIDTH` は読み捨てます。
- 画面のカーソルを動かして前の行を直すことはできません（`EDIT` を使います）。
- 文字は UTF-8 です。`LEN("日本")` は 2 で、日本語も 1 文字と数えます。`ASC`・`CHR$` は Unicode の番号です。
- プログラムのファイルは、ふつうの文字のファイルです（`mi` でも直せます）。名前に `.` がなければ `.bas` が付きます。
