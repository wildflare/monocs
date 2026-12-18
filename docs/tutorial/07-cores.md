# 7. コアを全部使う

日本語 | [English](../en/tutorial/07-cores.md)

Zero 2 W の CPU には、コアが 4 つあります。ふつうに書いたプログラムが使うのは、そのうち 1 つです。この章では、同じ計算を複数のコアに分けて速くします。

部品: なし。

## 7.1 Monocs のコア

| コア | 使う人 |
|---|---|
| コア 0 | プログラムの main（とシェル） |
| コア 1・2 | プログラムが作るスレッド |
| コア 3 | サービス（ネットワークなど、裏で動くもの） |

スレッドを作ると、Monocs は空いているコアを 1 つ丸ごと渡します。コアを取り合う相手がいないので、スレッドは止められずに走り続けます（5 章の周期が正確だったのも、このためです）。空いたコアの数（ふだんは 2 本）より多く作ることもできますが、そのときはコア 1・2 の上で交代で動くので、ほかのスレッドが動く間は止まります。

使えるコアの数は `sysconf(_SC_NPROCESSORS_ONLN)` で聞けます（ふだん 3。main の分を含む）。

## 7.2 1 コアで

`count_primes.c` は、2 から 300 万までの素数を数えます。ある数が素数かは、2 から順に割ってみて調べます（`is_prime`）。

```c
static long count_simple(void)
{
    long count = 0;
    for (int n = 2; n <= N; n++)
        count += is_prime(n);
    return count;
}
```

```
/root/tut> run count_primes.c
simple: 216816 primes up to 3000000, 3929 ms
```

## 7.3 pthread で分ける

`pthread_create` でスレッドを作り、仕事を分けます（Linux と同じ関数です）。ここでは、使えるコアの数を `cores` として、スレッド i が「i + 2 から、cores ずつ飛ばした数」を受け持ちます。main も 1 人分働きます。

```c
struct job {
    int start, step;
    long count;
};

static void *worker(void *arg)
{
    struct job *j = arg;
    for (int n = j->start; n <= N; n += j->step)
        j->count += is_prime(n);
    return NULL;
}
...
for (int i = 1; i < cores; i++) {
    jobs[i] = (struct job){2 + i, cores, 0};
    pthread_create(&t[i], NULL, worker, &jobs[i]);
}
jobs[0] = (struct job){2, cores, 0};
worker(&jobs[0]);                     // main も働く
for (int i = 1; i < cores; i++) {
    pthread_join(t[i], NULL);         // 終わるのを待つ
    count += jobs[i].count;
}
```

```
/root/tut> run count_primes.c threads
threads: 216816 primes up to 3000000, 1952 ms (3 cores)
```

3 コアなのに、2 倍しか速くなりません。なぜでしょう。

3 つずつ飛ばして分けると、受け持ちはこうなります。

- main: 2, 5, 8, 11, …（3 で割ると 2 余る数）
- スレッド 1: 3, 6, 9, 12, …（3 の倍数）
- スレッド 2: 4, 7, 10, 13, …（3 で割ると 1 余る数）

スレッド 1 の数は、3 以外はすべて 3 の倍数で、割り算 1〜2 回で「素数でない」とわかります。スレッド 1 はすぐに終わって、残りの 2 人が働き続けていたのです。仕事の量が偏ることを、**負荷の偏り**と言います。

## 7.4 OpenMP で分ける

同じことを OpenMP で書きます。for の前に 1 行足すだけです。

```c
static long count_omp(void)
{
    long count = 0;
#pragma omp parallel for reduction(+ : count) schedule(dynamic, 10000)
    for (int n = 2; n <= N; n++)
        count += is_prime(n);
    return count;
}
```

`-fopenmp` を付けて動かします。

```
/root/tut> run -fopenmp count_primes.c omp
omp: 216816 primes up to 3000000, 1320 ms
```

1 コアの 3 倍になりました。

- `#pragma omp parallel for` で、for の繰り返しをコアに分けます。
- `reduction(+ : count)` で、それぞれのコアの `count` を最後に足し合わせます（書かないと、コアどうしで `count` を書き合って壊れます）。
- `schedule(dynamic, 10000)` で、1 万個ずつの塊を、手の空いたコアから順に取っていきます。仕事の量が偏っても、早く終わったコアが次の塊を取るので、全員が最後まで働きます。

OpenMP は GCC・clang と同じ書き方です。`-fopenmp` を付けないと、`#pragma` の行は読み飛ばされて、1 コアのプログラムとして動きます。

## 7.5 time で見る

シェルの `time` で、かかった時間と、コアが働いた時間の合計がわかります（bash と同じ表示）。

```
/root/tut> time run -fopenmp count_primes.c omp
omp: 216816 primes up to 3000000, 1321 ms

real	0m1.322s
user	0m3.942s
sys	0m0.000s
```

`real` は経った時間、`user` は使ったコアの時間の合計です。`user` が `real` の約 3 倍なので、3 つのコアが休まず働いたことがわかります。

## 7.6 やってみよう

- pthread の版を、偏らないように直してみましょう。ヒント: 1 つの数を順に配るのでなく、「次に調べる数」を全員で共有して、取りに行く形にする（`<stdatomic.h>` の `atomic_fetch_add` で、1000 個ずつ取る）。
- OpenMP の `schedule(dynamic, 10000)` を `schedule(static)` に変えると、どうなるでしょう（static は、繰り返しを最初に同じ数ずつ分ける。大きい数ほど調べるのに時間がかかる）。

## まとめ

- Monocs では、スレッドは空いたコアを 1 つ丸ごと使う（ふだん 2 本。それより多いとコア 1・2 で交代する）。
- `pthread_create`・`pthread_join` で自分で分けるか、`#pragma omp parallel for` で分けてもらう（`-fopenmp`）。
- 仕事が偏ると速くならない。`time` の `user` と `real` で確かめる。

次は [8. GPU で計算する](08-gpu.md) です。
