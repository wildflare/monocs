# 9. 画面のあるプログラム

日本語 | [English](../en/tutorial/09-curses.md)

この章では、端末の画面全体を使うプログラムを作ります。題材は、落ちてくる星を受ける小さなゲームです。画面を描き直す・キーを待たずに読む、を覚えます。

部品: なし。

## 9.1 curses

端末の好きな位置に文字を書いたり、色を付けたりするには、curses というライブラリを使います。Monocs の curses は Linux と同じ本物の ncurses で、Linux と同じく `-lncursesw` を付けてつなぎます（最初の 1 回は ncurses のコンパイルで十数秒かかり、2 回目からはすぐ動きます）。

```
/root/tut> run -lncursesw catch.c
```

```
score 11  lives 2  (left/right to move, q to quit)

              X
                          *
         X
                                    X
                                          *
                     *
                                                          *
                                    \_/
```

← → で下の受け皿（`\_/`）を動かし、黄色の `*` を受けると 1 点、赤い `X` に当たるとライフが 1 つ減ります。q か、ライフがなくなると終わって、点数が出ます。

## 9.2 始めと終わり

```c
initscr();                   // curses を始める（画面を自分のものにする）
cbreak();                    // キーを 1 つずつ受け取る（Enter を待たない）
noecho();                    // 打ったキーを画面に出さない
keypad(stdscr, TRUE);        // 矢印キーを KEY_LEFT などで受け取る
curs_set(0);                 // カーソルを隠す
timeout(TICK_MS);            // getch はキーを 50ms まで待つ
...
endwin();                    // 端末を元に戻す
```

`endwin` を呼ぶと、ゲームの前の画面に戻ります。もしプログラムが途中で落ちたり、Ctrl-C で止めたりしても、Monocs が端末を元に戻します（`cbreak` の代わりに `raw` を使うと、Ctrl-C もキーとしてプログラムに渡ります。そのときは Ctrl-\ で止めます）。

## 9.3 1 コマずつ動かす

ゲームの本体は、「キーを読む → 動かす → 描く」を繰り返すループです。

```c
while (lives > 0) {
    int key = getch();               // キーを 50ms まで待つ。なければ ERR
    if (key == 'q')
        break;
    if (key == KEY_LEFT && px > 1)
        px--;
    if (key == KEY_RIGHT && px < cols - 2)
        px++;

    (星を落とす、受けたか調べる)

    erase();                         // 画面を空にして
    mvprintw(0, 0, "score %d  lives %d ...", score, lives);
    for (星ごとに)
        mvaddch(y, x, '*');          // (y, x) に 1 文字
    mvprintw(rows - 1, px - 1, "\\_/");
    refresh();                       // 端末に送る
    frame++;
}
```

- `timeout(50)` を付けたので、`getch` はキーがなくても 50ms で戻ります。キーを待たずにゲームが進みます。
- 毎回 `erase()` で全部を描き直しても、`refresh()` は前の画面と違うところだけを端末に送ります。描き方を考えなくてよく、通信も少なく済みます。
- 座標は (行, 桁) の順で、左上が (0, 0) です。画面の大きさは `getmaxyx(stdscr, rows, cols)` で聞きます。

## 9.4 色

```c
start_color();
use_default_colors();                  // -1 で端末のふつうの色
init_pair(1, COLOR_YELLOW, -1);        // 1 番の組: 黄色の文字、背景はふつう
...
attron(COLOR_PAIR(1));
mvaddch(y, x, '*');
attroff(COLOR_PAIR(1));
```

## 9.5 やってみよう

- 点数が 10 点ごとに、落ちる速さを上げてみましょう（`frame % 3` の 3 を小さくする）。
- いちばん良い点数をファイル（`/root/tut/catch.best`）に残して、次に遊ぶときに出しましょう。
- ← → の代わりに、4 章のボタン 2 つで動かしてみましょう（`-lgpio`。`gpio_get` で押されているか見る）。

## まとめ

- curses は `-lncursesw` を付けてつなぎ、`initscr` で始めて `endwin` で終わる。
- `timeout` を付けた `getch` で、キーを待たずにループを回す。
- 毎回描き直して `refresh`。送るのは違うところだけ。

次は [10. ネットワークにつなぐ](10-network.md) です。
