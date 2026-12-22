# 11. ずっと動かす

日本語 | [English](../en/tutorial/11-service.md)

10 章の `weather` は、`run weather` と打っている間だけ動きます。この章では、これを「電源を入れたら動き、ずっと値を見せ続ける装置」にします。最後の章です。

部品: 6 章の BME280（なくても `--demo` で試せます）。

## 11.1 自分のプログラムの置き場所

自分のプログラムは `/root/apps` に置きます。ここに置いたものは、名前だけで動かせます（環境変数 `PATH` に入っているため。Linux の `/usr/local/bin` に当たります）。

```
/root/tut> cp -r /usr/share/samples/tutorial/weather /root/apps/
/root/tut> cd /root/apps/weather
/root/apps/weather> make
make: compiling 'weather' (2 files)
make: 'weather' is ready (run it with ./weather)
/root/apps/weather> cd /
/> weather --demo
open http://<address of this Monocs>:8080/ in a browser (Ctrl-C to stop)
```

`make` は、Makefile を読んでコンパイルし、まちがいがないかを先に確かめます。コンパイルした結果は覚えておくので、次からはすぐに動きます（ソースを直したときは、直したファイルだけコンパイルし直します）。

## 11.2 サービスにする

今のままでは、`weather` が動いている間、シェルが使えません（コア 0 を使っているため）。裏で動かし続けるには、**サービス**にします。

サービスは、コア 3 で動く、裏のプログラムです。Monocs の HTTP・ssh なども、サービスとして動いています（`svc` で一覧が出ます）。サービスは `main` の代わりに、次の 3 つの関数を持ちます。

| 関数 | いつ呼ばれるか |
|---|---|
| `int service_start(int argc, char **argv)` | 始めるとき 1 回。0 を返すと成功 |
| `int service_poll(void)` | 何度も繰り返し呼ばれる。**待たずに**すぐ戻ること。仕事をしたら 0 以外を返す |
| `void service_stop(void)` | 止めるとき |

`weather/main.c` には、この 3 つも書いてあります。`run` で動かすときは `main` が、サービスとして動かすときはこの 3 つが使われます。

```c
static int server = -1;

int service_start(int argc, char **argv)
{
    server = open_server(argc, argv);          // main と同じ準備（センサーとポート 8080）
    if (server < 0)
        return 1;
    fcntl(server, F_SETFL, O_NONBLOCK);        // accept で待たない
    return 0;
}

int service_poll(void)
{
    int c = accept(server, NULL, NULL);        // つないできていなければ、すぐ -1
    if (c < 0)
        return 0;                              // 仕事はなかった
    struct timeval limit = {1, 0};             // 要求が 1 秒届かなければあきらめる
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
    handle(c);
    close(c);
    return 1;                                  // 仕事をした
}

void service_stop(void)
{
    close(server);
    bme280_close();
}
```

大事なのは、`service_poll` の中で長く待たないことです。コア 3 では、すべてのサービスの `service_poll` を順に呼んでいます。1 つが待つと、その間 ssh や HTTP も止まります。そのため `main` では待っていた `accept` を、待たない形（`O_NONBLOCK`）にしています。つないできたのに要求を送ってこない相手には、1 秒であきらめます（その 1 秒の間は、ほかのサービスが待たされます）。

動かしてみます。

```
/> svc start /root/apps/weather --demo
/> svc
  httpd        /usr/sbin/httpd.c
  telnetd      /usr/sbin/telnetd.c
  sshd         /usr/sbin/sshd
  wifid        /usr/sbin/wifid.c
  sntp         /usr/sbin/sntp.c
  weather      /root/apps/weather
app cores: 3 (core 3 runs the services)
```

シェルはそのまま使え、ブラウザで `http://（アドレス）:8080/` を開くと値が見えます。止めるのは `svc stop weather` です。サービスの開始・停止は `dmesg` にも残ります。

## 11.3 電源を入れたら始める

起動するときに始めるサービスは、`/etc/services.txt` に 1 行ずつ書いてあります。最後に 1 行足します（センサーがあるなら `--demo` は付けません）。

```sh
nano /etc/services.txt
```

```
/usr/sbin/httpd.c
/usr/sbin/telnetd.c
/usr/sbin/sshd
/usr/sbin/wifid.c
/usr/sbin/sntp.c 192.168.7.1 2.pool.ntp.org -i 3600 -z +0900
/root/apps/weather
```

保存して `reboot` すると、起動の後、ブラウザで値が見えるはずです。ssh でつながなくても、電源を入れるだけで動く装置になりました。

> 起動のときに始まることは、まだ実機で確かめていません（`svc start` と同じ道で始まります）。部品が届いたら、センサーをつないで確かめます。

もう要らなくなったら、その行を消すか、行の頭に `#` を付けます。

**気をつけること**: 起動のときにサービスが始まらなかったら（センサーがない、など）、`dmesg` に「service_start failed」と出ます。

サービスの関数が 5 秒たっても戻らないとき（`service_poll` で待ち続けてしまった、など）や、サービスが落ちたときは、Monocs がそのサービスだけを止めて、場所を `dmesg` に残します。ほかのサービス（ssh など）は動き続けるので、つないで直せます。

```
svc: weather did not return for 5 seconds at service_poll+0xec (main.c:120); stopped it
```

## 11.4 やってみよう

- `top` で、`weather` のサービスがどれだけ CPU を使っているか見てみましょう（ブラウザで開いている間と、閉じた後）。
- サービスの中で、1 分ごとに値をファイル（`/root/tut/log.csv`）に書き足してみましょう（ヒント: `service_poll` の中で時刻を見て、1 分たっていたら書く）。

## まとめ

- 自分のプログラムは `/root/apps` に置いて `make`。名前だけで動く。
- 裏で動かし続けるものはサービスにする（`service_start`・`service_poll`・`service_stop`）。`service_poll` は待たずに戻る。
- 起動時に始めるものは `/etc/services.txt`。

## おわりに

ここまでで、C を書いて動かし、落ちたら直し、ピン・センサー・コア・GPU・画面・ネットワークを使って、電源を入れたら動く装置を作りました。

この先は、

- 使える関数とクセ: [手引き](../programming-guide.md)
- Monocs の全体: [リファレンスマニュアル](../manual/README.md)
- ほかの例: `/usr/share/samples`

を見ながら、作りたいものを作ってみてください。
