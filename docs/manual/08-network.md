# 8. ネットワーク

日本語 | [English](../en/manual/08-network.md)

| 口 | アドレス |
|---|---|
| USB（usb0） | 192.168.7.2（相手は 192.168.7.1） |
| Wi-Fi（wlan0） | ルーターからもらう。IPv6 も自動 |
| 自分（lo） | 127.0.0.1 |

`monocs.local` の名前でつながります。名前は `/etc/hostname` で変えます。

## 調べる

```sh
ip -br a                       # アドレス
ping -c 3 example.com
host example.com               # 名前を引く
ss -a                          # 接続と待ち受け
nc HOST PORT                   # つなぐ（-l で待つ）
tcpdump -n -i wlan0 not port 22    # 通信を見る（-w FILE で保存）
wifi status                    # 電波と DNS
```

## curl

本物の curl です（HTTPS、HTTP/2、FTP など）。使い方は Linux と同じ。初めの 1 回はコンパイルに 1 分ほどかかります。

```sh
curl -LO https://example.com/file.tar.gz
curl -sL URL | tar xz
curl -s https://api.github.com/repos/jqlang/jq | jq .stargazers_count    # JSON から値を取り出す
```

## 時刻

サービス sntp が自動で合わせます。`date` で見て、`date -z +0900` で時差を変えます。時刻が合うまで HTTPS はつながりません。

## 待ち受けているポート

22（ssh）、23（telnet）、80（HTTP）。Wi-Fi からはパスワードが要ります。LAN の外から IPv6 で届いた接続は受けません。

## プログラムから

Linux と同じソケット・`select`・`poll`・`epoll`・`getaddrinfo` が使えます。IPv4・IPv6・AF_UNIX（SOCK_STREAM）。簡単な関数もあります。

```c
#include <monocs.h>
int c = monocs_tcp_connect("example.com", 80, 5000);   // 5 秒まで待つ
monocs_tcp_send(c, req, len, 5000);
int n = monocs_tcp_recv(c, buf, sizeof buf, 5000);
monocs_tcp_close(c);
```

例は `/usr/share/samples/http_get.c`・`tcp_echo.c`。

## 速さと省電力

USB は約 15MB/s、Wi-Fi は 2〜5MB/s。`wifi pm 2` で省電力にすると、暇な後の最初の反応が 0.1〜0.2 秒遅れます（再起動で戻る）。
2.4GHz の電波のせいで、Wi-Fi がまれに 1 秒ほど途切れることがあります。
