# 1. はじめての C

日本語 | [English](../en/tutorial/01-hello.md)

この章では、C のプログラムを書いて動かし、エラーの読み方と「保存するたびに動かし直す」使い方を覚えます。

## 1.1 動かす

`/root/tut/hello.c` は、あいさつと九九の表を出すプログラムです。

```c
#include <stdio.h>

int main(void)
{
    printf("Hello, Monocs!\n");
    for (int i = 1; i <= 9; i++) {
        for (int j = 1; j <= 9; j++)
            printf("%3d", i * j);
        printf("\n");
    }
    return 0;
}
```

`run` で動かします。

```
/root/tut> run hello.c
Hello, Monocs!
  1  2  3  4  5  6  7  8  9
  2  4  6  8 10 12 14 16 18
...
  9 18 27 36 45 54 63 72 81
```

`run` は、その場でコンパイルして、すぐに動かします。実行ファイルは作りません。コンパイルの結果は覚えておくので、2 回目からはすぐに始まります。ソースを直すと、そのときだけコンパイルし直します。

Linux と同じように、実行ファイルを作ることもできます（11 章で使います）。

```sh
cc -o hello hello.c
./hello
```

## 1.2 直してみる

`nano hello.c` で開いて、表を 12 × 12 にしてみましょう（`9` を `12` に、`%3d` を `%4d` に）。Ctrl-O で保存、Ctrl-X で終わり、もう一度 `run hello.c` です。

`main` の戻り値は、終了の値としてシェルの `$?` に入ります。

```
/root/tut> run hello.c > /dev/null; echo $?
0
```

## 1.3 エラーを読む

`oops.c` には、わざと 1 か所まちがいがあります。

```
/root/tut> run oops.c
oops.c:8:19: error: expected ';' before 'printf'
    8 |         total += i
      |                   ^
      |                   ;
```

- `oops.c:8:19` は「ファイル `oops.c` の 8 行目、19 文字目」です。
- その下に、その行と、まちがいの場所を指す `^`、直し方の案（ここでは `;` を足す）が出ます。
- 形は Linux の GCC と同じです。PC で GCC を使ったことがあれば、同じように読めます。

`total += i` の後ろに `;` を足して、もう一度動かしてください。`total = 55` と出れば直っています。

ほかにも、名前の打ちまちがい（`prinft`）には近い名前の案が、`#include` を忘れた標準の関数には足りないヘッダーの名前が出ます。

## 1.4 保存するたびに動かし直す（run -w）

`run -w` は、ファイルを保存するたびに、コンパイルして動かし直します。

```
/root/tut> run -w hello.c
Hello, Monocs!
...
run -w: exited with status 0; waiting for changes (Ctrl-C to quit)
```

このまま待っています。0.4 の `sshfs` を使って PC のエディタで `hello.c` を直し、保存すると、すぐに Monocs の画面で新しい結果が出ます。

```
run -w: hello.c changed; running hello.c again
```

- 動いている途中で保存したら、止めて動かし直します。
- コンパイルのエラーなら、エラーを出して次の保存を待ちます。
- 同じフォルダの `.h` を直したときも動かし直します。
- 終わるときは Ctrl-C です。

PC のエディタ（色付け、補完、慣れたキー）で書いて、結果は Monocs ですぐ見る。これが Monocs のいちばん速い使い方です。

## まとめ

- `run FILE.c` でその場でコンパイルして動かす。
- エラーは `ファイル:行:桁: error: …` の形で、直し方の案も出る。
- `run -w FILE.c` で、保存するたびに動かし直す。

次は [2. 落ちたとき](02-crash.md) です。
