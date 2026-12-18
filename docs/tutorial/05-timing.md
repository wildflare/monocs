# 5. 正確な周期で動かす

日本語 | [English](../en/tutorial/05-timing.md)

センサーを 1 秒に 100 回読む、モーターを決まった間隔で動かす。こういう「決まった周期の仕事」は、電子工作でよく出てきます。この章では、周期を正確に守る書き方と、Monocs がそれを得意とする理由を見ます。

部品: 3 章の LED。5.4 はサーボ SG90。

## 5.1 眠り方で周期がずれる

`period.c` は、「0.2ms の仕事をして、1ms 待つ」を 1000 回、2 つの書き方で繰り返します。1 秒で終わるはずです。

```
/root/tut> run period.c
sleep 1ms each time : 1200 ms for 1000 periods
sleep until the time: 1000 ms for 1000 periods (late by 260 ns at most)
```

**1 つ目（仕事のたびに 1ms 眠る）**

```c
for (int i = 0; i < COUNT; i++) {
    work();
    struct timespec d = {0, PERIOD_NS};
    nanosleep(&d, NULL);
}
```

1 回の周期が「仕事の時間 + 1ms」になり、1 回 0.2ms ずつ遅れがたまって、1.2 秒かかりました。

**2 つ目（次に起きる時刻を決めて、その時刻まで眠る）**

```c
struct timespec next;
clock_gettime(CLOCK_MONOTONIC, &next);
for (int i = 0; i < COUNT; i++) {
    add_ns(&next, PERIOD_NS);                                   // 次の時刻 = 前の時刻 + 1ms
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
    work();
}
```

`clock_nanosleep` に `TIMER_ABSTIME` を付けると、「この時刻まで」眠ります。仕事に時間がかかっても、次の時刻は前の時刻から 1ms 先なので、遅れがたまりません。ちょうど 1.0 秒で終わりました。

これは Linux でも同じ書き方（POSIX の関数）で、周期の仕事はいつもこの形で書くのが基本です。

## 5.2 どれだけ正確か

`late by 260 ns at most` は、「決めた時刻から、実際に起きた時刻までの遅れの、いちばん大きいもの」です。1000 回の中で、いちばん遅れても 0.26 マイクロ秒でした。

同じ Zero 2 W で Linux（Raspberry Pi OS）を動かして、同じ考え方で測った結果と比べます（[docs/timing.md](../timing.md)。1ms ごとに 30 秒の、いちばん大きい遅れ。単位はマイクロ秒）。

| | 何もしていないとき | Wi-Fi でファイルを送り続けているとき |
|---|---|---|
| Monocs | 0.16 | 0.73 |
| Linux（ふつうに動かす） | 102 | 5,234 |
| Linux（リアルタイムの優先度 + コアを切り離して） | 23 | 78 |

Monocs が正確なのは、作りが単純だからです。

- 同時に動くプログラムは 1 つで、プログラムはコアを独り占めします。ほかのプログラムに順番を譲ることがありません。
- ネットワークなどの裏の仕事は、別のコア（コア 3）で動きます。
- スレッドは、空いたコア（コア 1・2）を丸ごと使います。そのコアには割り込みも来ません。

## 5.3 1kHz の矩形波

`square.c` は、0.5ms ごとに LED のピンを切り替えます（1 周期 1ms = 1kHz の矩形波）。切り替えはスレッドで動かします。

```c
static void *wave(void *arg)
{
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    int on = 0;
    for (long i = 0; i < SECONDS * 1000000000L / HALF_NS; i++) {
        (next に 0.5ms を足す)
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
        gpio_set(led, on = !on);
    }
    return NULL;
}
...
pthread_create(&t, NULL, wave, NULL);
pthread_join(t, NULL);
```

```
/root/tut> run -lgpio square.c
1 kHz on GPIO17 for 5 seconds...
each edge was late by 468 ns at most
```

LED は速すぎて点滅に見えず、半分ぐらいの明るさに見えます。5 秒の間の 1 万回の切り替えで、遅れはいちばん大きくても 0.5 マイクロ秒でした。

`pthread_create` でスレッドを作ると、Monocs は空いたコアを 1 つ渡します（7 章でくわしく）。周期の仕事をスレッドに任せると、main は別の仕事（画面の表示、ネットワーク）ができます。

**気をつけること**: Monocs では、10ms より短い眠りは、眠らずにその時刻まで回って待ちます。そのコアはその間ずっと使われます（Monocs では、そのコアはそのプログラムのものなので、困ることはふつうありません）。

## 5.4 サーボを動かす（ハードウェアの PWM）

サーボモーター（SG90）は、20ms ごとのパルスの幅で角度が決まります（約 0.5ms で 0 度、約 2.4ms で 180 度）。こういう決まった形の波は、CPU で切り替えなくても、**PWM** という回路が出し続けてくれます。

つなぎ方:

```
SG90 の茶（GND）→ ヘッダー 6 番（GND）
SG90 の赤（5V） → ヘッダー 2 番（5V）
SG90 の橙（信号）→ ヘッダー 12 番（GPIO18）
```

`servo_angle.c`（大事なところだけ）:

```c
#define SERVO_PIN "GPIO18"   // PWM を出せるピン

static int pulse_of(int deg)
{
    return 500 + (2400 - 500) * deg / 180;
}
...
pwm_channel *servo = pwm_open(SERVO_PIN);
pwm_servo_us(servo, pulse_of(deg));     // 50Hz、High の長さ pulse_of(deg) マイクロ秒
...
pwm_close(servo);                       // パルスを止める（サーボは力を抜く）
```

```
/root/tut> run -lpwm servo_angle.c
 90 degrees (1450 us)
  0 degrees (500 us)
180 degrees (2400 us)
 90 degrees (1450 us)
/root/tut> run -lpwm servo_angle.c 45 135
```

PWM を出せるピンは決まっています（Zero 2 W では GPIO12・GPIO13・GPIO18・GPIO19）。PWM の波は、プログラムが終わっても止まりません。止めるときは `pwm_close` か、シェルの `pwm 18 off` です。

端（0 度・180 度）でサーボが「ジー」と唸るときは、そこが動ける範囲の外です。`pulse_of` の 500・2400 を少し内側（600・2300 など）にしてください。

## 5.5 やってみよう

- `square.c` の `HALF_NS` を変えて、明るさが変わらないことを確かめましょう（周期が変わるだけ）。では、High の時間と Low の時間の割合を変えるとどうなるでしょう（ヒント: 2 つの待ち時間を別にする）。
- ボタン（4 章）を押すたびに、サーボが 45 度ずつ進むようにしてみましょう。

## まとめ

- 周期の仕事は、次の時刻を決めて `clock_nanosleep(…, TIMER_ABSTIME, …)` で待つ。
- Monocs はコアを独り占めできるので、周期の遅れが 1 マイクロ秒未満。手を尽くした Linux より 2 桁小さい。
- 決まった形の波は PWM に任せる（`pwm_open`、`pwm_servo_us`）。

次は [6. センサーを読む](06-sensor.md) です。
