# 2. 落ちたとき

日本語 | [English](../en/tutorial/02-crash.md)

プログラムはよくまちがえます。この章では、落ちたプログラムと終わらないプログラムで、どこで何が起きたかを見る方法を覚えます。

Monocs では、プログラムが落ちても OS は止まりません。落ちた場所を出して、シェルに戻ります。

## 2.1 落ちた行を見る

`crash.c` は、お店の品物の値段を足し、それから「cheese」の値段を出そうとします。

```c
struct item *found = NULL;
for (int i = 0; i < 3; i++)
    if (strcmp(shop[i].name, "cheese") == 0)
        found = &shop[i];
printf("cheese costs %d\n", found->price);   // 見つからないと found は NULL
```

cheese は売っていないので、`found` は NULL のままです。NULL の指す先を読むと、プログラムは落ちます。

```
/root/tut> run crash.c
total = 550

*** program stopped by exception: NULL pointer (address 0x10)
  at main+0x164 (crash.c:27)
     27 |     printf("cheese costs %d\n", found->price);   // found is NULL if not found
```

- `at main+0x164 (crash.c:27)` は「関数 `main` の中、`crash.c` の 27 行目で止まった」です。
- その下にその行が出ます。
- 終了の値（`$?`）は 139 です（Linux でプログラムが落ちたときと同じ値）。

落ちた場所が `main` から呼んだ関数の中なら、`from` の行に呼び出し元も並びます。

## 2.2 変数の値を見る（run -g）

どの行かがわかっても、なぜ落ちたかはわからないことがあります。`run -g` で動かすと、落ちたときの変数の値も出ます。

```
/root/tut> run -g crash.c
total = 550

*** program stopped by exception: NULL pointer (address 0x10)
  at main+0x208 (crash.c:27)
     27 |     printf("cheese costs %d\n", found->price);   // found is NULL if not found
  local variables:
    main: shop = {...} (struct item[3]), found = 0x0 (struct item *), i = 3 (int)
```

`found = 0x0`（NULL）なのが見えます。これで原因がわかりました。`found` が NULL なら「売っていません」と出すように直してみてください。

```c
if (found)
    printf("cheese costs %d\n", found->price);
else
    printf("no cheese\n");
```

`run -g` は最適化をしないので、少し遅くなります。調べるときだけ使いましょう。`run -w -g crash.c` のように、1 章の `run -w` と一緒にも使えます。

## 2.3 終わらないプログラムを止める（Ctrl-C）

`loop.c` は、まちがえて終わらなくなったプログラムです。

```c
for (;;) {               // 終わらない
    x = step(x);
    n++;
}
```

動かして、少し待ってから Ctrl-C を押します。

```
/root/tut> run -g loop.c
^C
  at main+0x50 (loop.c:13)
     13 |         x = step(x);
  local variables:
    main: x = 9098735375942114722 (unsigned long), n = 232974599 (unsigned long)
/root/tut> echo $?
130
```

止めた場所と、そのときの変数が出ます。`n` を見ると、止めるまでに何回回ったかがわかります（数秒で約 2 億回）。終了の値は 130 です（Linux で Ctrl-C で止めたときと同じ値）。

`^C` の行の前に、16 進の番地の並びが出ることもあります。OS を直す人向けの手がかりなので、ふだんは読み飛ばしてかまいません。

もし Ctrl-C で止まらないときは（プログラムが Ctrl-C を自分で受け取っているとき）、Ctrl-\ で止められます。

## 2.4 止めながら調べる（run -d）

落ちた後の値だけでは足りないときは、`run -d` でデバッガーを使います。好きなところでプログラムを止め、1 行ずつ進めながら変数を見られます（コマンドは Linux の gdb と同じ名前です）。

```
/root/tut> run -d crash.c
mdb: debugging crash.c (14 lines). 'run' starts it, 'help' shows the commands.
(mdb) break total_price
Breakpoint 1 at 0x3e43040: total_price at crash.c:12.
(mdb) run

Breakpoint 1, total_price at crash.c:12
12	    int sum = 0;
(mdb) next
13	    for (int i = 0; i < n; i++)
(mdb) next
14	        sum += items[i].price;
(mdb) next
13	    for (int i = 0; i < n; i++)
(mdb) p sum
$1 = 120
(mdb) p items[1]
$2 = {name = "bread", price = 250}
(mdb) finish
Run till exit from total_price at crash.c:13
main at crash.c:21
21	    printf("total = %d\n", total_price(shop, 3));
(mdb) continue
total = 550

Program received an exception (SIGSEGV).
main at crash.c:27
27	    printf("cheese costs %d\n", found->price);   // found is NULL if not found
The program cannot continue; 'quit' or 'continue' ends it.
(mdb) p found
$3 = 0x0
(mdb) quit

*** program stopped by exception: NULL pointer (address 0x10)
  at main+0x208 (crash.c:27)
     27 |     printf("cheese costs %d\n", found->price);   // found is NULL if not found
  local variables:
    main: shop = {...} (struct item[3]), found = 0x0 (struct item *), i = 3 (int)
```

- `break 関数` か `break 行` で止める場所を決めて、`run` で始めます。
- `next`（n）で 1 行進めます。`step`（s）は、呼んだ関数の中に入ります。`finish` は今の関数から戻るまで、`continue`（c）は次に止まる場所まで進めます。何も打たずに Enter を押すと、前の `next`・`step` をもう一度します。
- `print`（p）で値を見ます。`p items[1]`・`p p->x`・`p *p`・`p &x` のように書けます。`info locals` で局所変数を全部、`bt` で呼び出しの並びを出します。
- 落ちたときも、落ちた行で止まるので、その場で値を調べられます。
- 動いている途中で Ctrl-C を押すと、次の行で止まります（終わらないプログラムで、どこを回っているかを調べられます）。
- `quit` でプログラムを止めて、シェルに戻ります。

`run -d` も `run -g` と同じく最適化をしないので、少し遅くなります。

## まとめ

- 落ちても OS は止まらない。`at 関数 (ファイル:行)` で場所がわかる。
- `run -g` で、落ちたとき・止めたときの変数の値も見える。
- 終わらないプログラムは Ctrl-C（だめなら Ctrl-\）で止める。
- `run -d` で、止めて 1 行ずつ進めながら調べられる。

次の [3 章](03-led.md)からは、ピンに部品をつないで動かします。
