# 4. シェル

日本語 | [English](../en/manual/04-shell.md)

bash とほぼ同じ書き方です。

## キー

| キー | 動き |
|---|---|
| Tab | 補完 |
| ↑ ↓ | 履歴 |
| Ctrl-A・Ctrl-E | 行の頭・終わり |
| Ctrl-W・Ctrl-U・Ctrl-K | 1 語・頭まで・終わりまで消す |
| Ctrl-L | 画面を消す |
| **Ctrl-C** | アプリを止める |
| **Ctrl-\\** | Ctrl-C が効かないアプリを止める |
| Ctrl-S・Ctrl-Q | 表示を止める・再開 |
| Ctrl-D（行の頭） | 入力の終わり。シェルなら接続を閉じる |

## 書き方

```sh
a ; b      a && b      a || b          # 順に・成功したら・失敗したら
a | b                                  # パイプ（a が終わってから b）
> F   >> F   < F   2> F   2>&1   >&2   # 向け先
X=1; echo "$X" ${X:-なし} $((X + 1)) $(date)
export X=1                             # アプリにも見える変数
X=1 prog                               # そのときだけ
ls *.c   {a,b}   {1..5}   ~            # 展開

if [ -f F ]; then …; elif …; else …; fi
for f in *.c; do …; done
while 条件; do …; done
case "$x" in a|b) …;; *) …;; esac
name() { echo "$1"; }                  # 関数（local・return も）
( … )   { …; }   cat <<END … END
time prog                              # かかった時間
eval "$CMD"                            # 文字列をコマンドとして動かす
timeout 5 prog                         # 5 秒で止める
```

ないもの: `&`、`[[ ]]`、配列、`set -e`、`trap`、`read`。

## スクリプト

`sh` だけで新しいシェルを開きます。`exit` か行頭の Ctrl-D で元に戻ります（ファイルマネージャー fd の `!` から `sh` と打てば、fd を開いたままシェルを使えます）。`sh FILE 引数…` で別のシェルとして、`source FILE` で今のシェルで動かします。`/root/.profile` は起動のときに動きます。エディタ mi と fd の表示を日本語にするには、そこに `export LANG=ja_JP.UTF-8` と書きます（何もしなければ英語）。

## コマンドの探し方

組み込み → `PATH`（`/root/apps:/usr/bin`）の順に、`名前` か `名前.c` を探します。`which 名前` でわかります。

## 終了の値

成功 0、コンパイルの失敗 1、書き方の誤り 2、timeout 124、見つからない 127、Ctrl-C 130、Ctrl-\\ 131、例外 139。
