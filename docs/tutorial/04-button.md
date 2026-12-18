# 4. ボタンを読む

日本語 | [English](../en/tutorial/04-button.md)

この章では、ボタン（タクトスイッチ）をつないで、押した回数を数えます。ピンを「入力」として使う方法と、ボタンに付きもののクセ（チャタリング）を覚えます。

部品: 3 章の LED と抵抗、タクトスイッチ 1 個、ジャンパー線 2 本。

## 4.1 つなぐ

```
ヘッダー 13 番（GPIO27）─── ボタン ─── ヘッダー 14 番（GND）
```

3 章の LED（GPIO17）はつないだままにします。

タクトスイッチの足は 4 本ですが、2 本ずつ中でつながっています。ブレッドボードの溝をまたぐように差し、対角の 2 本を使うと、まちがえにくいです。

## 4.2 プルアップ

ボタンを押すと、GPIO27 が GND（0V）につながります。では、押していないときは何 V でしょうか。どこにもつながっていないピンの値は、決まりません（周りの雑音で 0 になったり 1 になったりします）。

そこで、ピンの中の抵抗で 3.3V の側に弱く引っぱっておきます。これを**プルアップ**と言います。

- 押していない: プルアップで 1
- 押している: GND につながって 0

コマンドで確かめましょう。

```sh
gpio -g mode 27 up      # 入力、プルアップ
gpio -g read 27         # 押していないと 1、押したまま打つと 0
pinctrl poll 27         # 値が変わるたびに 1 行出る（Ctrl-C で終わる）
```

## 4.3 押した回数を数える

`button.c` です（大事なところだけ）。

```c
#define BUTTON_PIN "GPIO27"
#define LED_PIN "GPIO17"

gpio_line *button = gpio_open(BUTTON_PIN, GPIO_INPUT | GPIO_PULL_UP);
gpio_line *led = gpio_open(LED_PIN, GPIO_OUTPUT);

int count = 0, on = 0;
while (count < 5) {
    gpio_wait(button, GPIO_EDGE_FALLING, -1);   // 1 → 0（押した）まで待つ
    sleep_ms(20);                               // 接点がばたつく（チャタリング）間は見ない
    if (gpio_get(button) != 0)
        continue;                               // もう 1 に戻っていた: 雑音
    count++;
    gpio_set(led, on = !on);
    printf("pressed %d\n", count);
    while (gpio_get(button) == 0)               // 離すまで待つ
        sleep_ms(10);
    sleep_ms(20);
}
```

```
/root/tut> run -lgpio button.c
press the button 5 times (Ctrl-C to quit)
pressed 1
pressed 2
pressed 3
pressed 4
pressed 5
done
```

押すたびに LED がついたり消えたりします。

- `gpio_open(名前, GPIO_INPUT | GPIO_PULL_UP)` で、プルアップの入力として開きます。
- `gpio_get(button)` で今の値（0 か 1）を読みます。
- `gpio_wait(button, GPIO_EDGE_FALLING, -1)` は、値が 1 から 0 に変わる（**立ち下がり**）まで待ちます。最後の引数は待つ時間（ミリ秒）で、-1 はいつまでも、です。時間切れなら 0 が返ります。0 から 1 は `GPIO_EDGE_RISING`（立ち上がり）、両方は `GPIO_EDGE_BOTH` です。

## 4.4 チャタリング

ボタンの中の金属の接点は、押した瞬間・離した瞬間に、数ミリ秒の間くっついたり離れたりを繰り返します。これを**チャタリング**と言います。そのまま数えると、1 回押しただけで 2 回、3 回と数えてしまいます。

`button.c` は、変化を見つけたら 20ms 待ってから、もう一度値を読んで確かめます。そして、離すまで次を数えません。チャタリングの間の変化は数えず、一瞬だけの雑音も無視できます。

試しに `sleep_ms(20)` の 2 か所を消して動かすと、1 回の押しで数が 2 つ以上進むことがあるはずです（ボタンによって起きやすさは違います）。

## 4.5 待ち方について

`gpio_wait` は、待つ間もピンを調べ続けています（CPU は休みません）。Monocs ではプログラムがコアを独り占めしているので、ほかのプログラムを遅くすることはなく、変化をすぐに見つけられます。その代わり、ボタンを待ちながら別の仕事を進めたいときは、待つ時間を短くして（たとえば 10ms）、時間切れのたびに別の仕事をする形にします。

```c
while (count < 5) {
    if (gpio_wait(button, GPIO_EDGE_FALLING, 10) == 0) {
        // 10ms の間に押されなかった: ほかの仕事（LED の点滅など）
        continue;
    }
    ...
}
```

## 4.6 やってみよう

- 押している間だけ LED がつくようにしてみましょう（ヒント: `gpio_get` の値を `gpio_set` に渡し続ける）。
- 長押し（1 秒以上）と短い押しで、違うことをしてみましょう（ヒント: 押したときと離したときの時刻を `clock_gettime(CLOCK_MONOTONIC, …)` で取って引き算する）。

## まとめ

- 入力は `GPIO_INPUT`。ボタンはプルアップ（`GPIO_PULL_UP`）にして、押すと 0。
- `gpio_wait` で変化（エッジ）を待つ。
- チャタリングは、少し待ってから読み直して防ぐ。

次は [5. 正確な周期で動かす](05-timing.md) です。
