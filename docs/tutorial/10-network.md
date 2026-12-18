# 10. ネットワークにつなぐ

日本語 | [English](../en/tutorial/10-network.md)

この章では、6 章のセンサーの値を、PC やスマートフォンのブラウザで見られるようにします。小さな HTTP サーバー（Web サーバー）を C で書きます。

部品: 6 章の BME280（なくても `--demo` で試せます）。

## 10.1 フォルダのプログラム

この章のプログラムは、ファイルが 3 つと Makefile の、フォルダのプログラムです（`samples/tutorial/weather/`）。

| ファイル | 中身 |
|---|---|
| `bme280.h`・`bme280.c` | 6 章の BME280 の読み方を、`bme280_open`・`bme280_read` の関数にまとめたもの |
| `main.c` | HTTP サーバー |
| `Makefile` | 作り方（どのファイルをつなぐか、`-li2c -lm`） |

`/root/tut` に写して、フォルダの名前で動かします。

```sh
cp -r /usr/share/samples/tutorial/weather /root/tut/
cd /root/tut
run weather --demo        # センサーなし（作った値で）
run weather               # BME280 の値で
```

`run フォルダ` は、フォルダの Makefile を読んで、書いてある .c をまとめてコンパイルして動かします。Makefile は Linux の make と同じ書き方なので、同じフォルダを Linux に写せば `make` で作れます。

## 10.2 ブラウザで見る

まず、Monocs のアドレスを調べます。

```
/root/tut> ip -br addr
usb0             DOWN           192.168.7.2/24
wlan0            UP             192.168.x.y/24
```

`wlan0` のアドレスが Wi-Fi のアドレスです。`run weather --demo` を動かしたまま、同じネットワークの PC・スマートフォンのブラウザで `http://192.168.x.y:8080/` を開きます（mDNS の名前を引ける機器なら `http://monocs.local:8080/` でも）。

```
/root/tut> run weather --demo
open http://<address of this Monocs>:8080/ in a browser (Ctrl-C to stop)
request from 192.168.x.z
request from 192.168.x.z
```

温度・湿度・気圧が大きな字で出て、5 秒ごとに新しくなります。`/data` を開くと、同じ値が JSON で返ります（ほかのプログラムから読むとき用）。

```
$ curl http://192.168.x.y:8080/data
{"temperature": 23.89, "humidity": 49.1, "pressure": 1010.46}
```

止めるのは Ctrl-C です。

## 10.3 HTTP サーバーのしくみ

`main.c` の大事なところです。ソケットの関数（`socket`・`bind`・`listen`・`accept`）は、Linux と同じものです。

```c
int s = socket(AF_INET, SOCK_STREAM, 0);                 // TCP のソケット
struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(PORT),
                        .sin_addr.s_addr = htonl(INADDR_ANY)};
bind(s, (struct sockaddr *)&a, sizeof a);                // ポート 8080 に
listen(s, 4);                                            // つないでくるのを待つ
for (;;) {
    int c = accept(s, ...);                              // 1 つつながるまで待つ
    handle(c);                                           // 要求を読んで、答えを書く
    close(c);
}
```

ブラウザが送ってくる要求の頭の行は、`GET /data HTTP/1.1` のような形です。`handle` は、その道（`/data` など）を読み、答えを書きます。

```c
char req[1024];
int n = read(c, req, sizeof req - 1);
req[n] = 0;
char path[256] = "/";
sscanf(req, "GET %255s", path);
...
write(c, "HTTP/1.0 200 OK\r\nContent-Type: text/html; ...\r\n\r\n", ...);   // 頭
write(c, body, strlen(body));                                                // 本文（HTML）
```

HTML の頭の `<meta http-equiv="refresh" content="5">` で、ブラウザが 5 秒ごとに読み直します。

このサーバーは、要求を 1 つずつ順に処理します。家の中で何人かが見るぐらいなら、これで足ります（1 回の答えは数ミリ秒です）。

**気をつけること**: このサーバーにはパスワードがありません。同じネットワークの誰でも見られます。家の中のネットワークだけで使い、インターネットからつなげるようにはしないでください。

## 10.4 Monocs の中のサービスとの関係

Monocs には、もとから HTTP のサーバー（ポート 80。ファイルの読み書き用）・ssh・telnet が動いています。これらはサービスとして、コア 3 で裏で動いています。`weather` はポート 8080 を使うので、ぶつかりません。`ss -tln` で、待ち受けているポートの一覧が見られます。

## 10.5 やってみよう

- ページに、測った時刻（`time`・`localtime`・`strftime`）を出しましょう。
- 1 分ごとの値を 60 個覚えておいて、ページに表で出しましょう（ヒント: 配列を輪のように使う。`handle` が呼ばれないときも測るには、`accept` を待つ前に `poll` で 1 秒だけ待つ形にする）。
- `/led/on`・`/led/off` を開くと、3 章の LED がつく・消えるようにしてみましょう（`-lgpio` を Makefile の `LDLIBS` に足す）。

## まとめ

- フォルダのプログラムは、Makefile に作り方を書いて `run フォルダ`。
- ソケットの関数は Linux と同じ。`accept` で待って、要求を読み、答えを書く。
- 自分のアドレスは `ip -br addr`、待ち受けているポートは `ss -tln`。

次は [11. ずっと動かす](11-service.md) です。
