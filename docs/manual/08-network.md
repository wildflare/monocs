# 8. ネットワーク

日本語 | [English](../en/manual/08-network.md)

## 8.1 口とアドレス

| 口 | Monocs | 相手 | 使い道 |
|---|---|---|---|
| USB イーサネット（CDC-ECM、usb0） | 192.168.7.2（固定） | Pi 5 の 192.168.7.1 | 開発（パスワードなし） |
| 内蔵 Wi-Fi（wlan0） | DHCP（例: 192.168.1.50） | 家の LAN とインターネット | 線なしで使う、外へ出る |
| ループバック（lo） | 127.0.0.1/8 | Monocs 自身 | 同じ機械の中のプログラムどうし |

- IPv4 と IPv6 が使えます。IPv6 は外へつなぐのにも、LAN の中からつないでもらうのにも使えます（下の「IPv6」）。
- 127.0.0.1（`localhost`）・ほかの 127.x.x.x と、自分のアドレスあては Monocs の中で折り返します（Linux と同じ。2026-12-11 から）。アプリから自分のサービス（`curl http://127.0.0.1/` で httpd など）や、同じアプリのスレッドどうしでつなげます。折り返したものは Monocs の中のプログラムからなので、USB と同じくパスワードを聞きません。
- 両方つながっているときは、外（インターネット）へは Wi-Fi を使います。
- 中身は lwIP（TCP/IP の部品）です。状態は `usb`（USB 側と、TCP の接続の一覧）と `wifi status` で見られます。
- 口・アドレス・経路は `ip addr`・`ip link`・`ip route`（Linux の iproute2 と同じ形。`-br` で短く、`-s` で数も）、
  相手に届くかは `ping HOST`（Linux の iputils と同じ。`-c`・`-i`・`-W`・`-w`・`-s`・`-t`・`-q`。Ctrl-C で止めると数を出す）。

```sh
ip -br a                 # lo  UNKNOWN  127.0.0.1/8 / usb0  UP  192.168.7.2/24 / wlan0  UP  192.168.1.50/24
ip route                 # default via 192.168.1.1 dev wlan0 proto dhcp src 192.168.1.50
ping -c 3 example.com
```

  `ip` で見られるだけで、アドレス・経路は変えられません（add・del は「Operation not supported」）。名前の逆引き
  はしないので、`ping` の応答の行はいつもアドレスです。

**IPv6**（2026-12-22）: 家の回線とルーターが IPv6 に対応していれば、Wi-Fi につながると自動でアドレスが付きます（ルーターの
知らせから作る。設定は要りません）。`curl`・`ping`・`nc`・`host` と自分のプログラムのソケットで使え、IPv6 で外に出られるときは
IPv6 を先に試します。

```
ip -6 addr                  # 付いたアドレス（fe80:: で始まるものは、その LAN の中だけのもの）
ping -6 -c 3 example.com
curl -6 https://example.com/
```

- ssh・telnet・HTTP のサービスは、IPv4 と IPv6 のどちらでも受けます。パスワードの決まりは同じです（USB からは聞かない、
  Wi-Fi からは聞く）。つなぐときは `monocs.local` がいちばん簡単です。アドレスで書くなら `ssh fe80::…%wlan0`・
  `curl 'http://[アドレス]/'` の形です。
- IPv6 のアドレスは、ルーターの設定によってはインターネットから直接届きます。そこで Monocs は、Wi-Fi に LAN の外から届いた
  もののうち、新しくつなぎに来た TCP と、こちらから送っていない相手の UDP を入口で捨てます（ping には答える）。捨てた数は
  `usb` に出ます。
- Wi-Fi のアドレスの後ろ半分は起動ごとの乱数です（MAC アドレスを通信の相手に見せないため）。再起動すると変わります。
- DNS のサーバーは、DHCP（IPv4）・ルーターの知らせ（RDNSS）・DHCPv6 のどれからでも受け取ります。`wifi status` に、聞く順
  （IPv4 が先）で出ます。IPv4 のないネットワークでも、名前を引く・`curl`・時刻合わせが動きます。
- `wifi ipv4 off` で Wi-Fi の IPv4 をやめて、IPv6 だけの状態を試せます（`wifi ipv4 on` か再起動で戻る。IPv4 でつないでいる
  ssh は切れます）。アドレスを配る DHCPv6（stateful）はありません。

## 8.2 名前（DNS）と時刻（NTP）

- DNS のサーバーは Wi-Fi の DHCP でもらいます。`host example.com` で引けます（出力は Linux の host と同じ形）。
- 時刻はサービス `sntp` が合わせます。Pi 5（192.168.7.1 の chrony）と `2.pool.ntp.org` に同時に聞き、最初の答えを使います
  （起動から約 17 秒以内）。合うまでは、前に覚えた時刻（`/etc/fake-hwclock.data`）を仮に使います（`date` が「推定」と出す）。
- タイムゾーンは `-z +0900`（`/etc/services.txt` の sntp の行）。`date -z +0900` でも変えられます。
- HTTPS は、時刻が合うまでつなぎません（証明書の期限を確かめられないため）。
- **ssh でコマンドを直接動かす**: `ssh monocs.local 'ls /'` は出力と終わりの値を返します。画面を使うもの（mi・fd・top など）は、
  Linux と同じく `-t` を付けます: `ssh -t monocs.local 'mi FILE'`（日本語の入力、画面の大きさの変更、Ctrl-C も、ログインしたときと同じ）。
- **mDNS（2026-12-18）**: PC・Pi 5 から `monocs.local` の名前でつながります（`ssh monocs.local`、`http://monocs.local/`）。
  Wi-Fi のアドレスが DHCP で変わっても、名前は同じです。USB と Wi-Fi のどちらの口でも、その口のアドレスを答えます。
  ssh（`_ssh._tcp`）と HTTP（`_http._tcp`）のサービスも知らせます（avahi-browse などに出る）。
  - 名前は `/etc/hostname` の 1 行目（Linux と同じ。英数字と `-`）で、なければ `monocs`。変えたら再起動します。
    `hostname`・`gethostname`・DHCP で伝える名前も同じです。
  - 同じ名前の機械がほかにあれば `NAME-2.local` などに変え、`dmesg` に書きます。
  - Monocs からも `host pi-5.local` のように `.local` の名前を引けます。
  - Windows は 10 以降、macOS・Linux（avahi・nss-mdns）はそのまま `.local` を引けます。

## 8.3 curl

本物の curl 8.24.0（2026-12-13 から。それまでは自作の小さなもの）。書き方・出力・終了の値は Linux の curl と同じです。
TLS は mbedTLS 3.6（TLS 1.2・1.3）、証明書は `/etc/ssl/certs/ca-certificates.crt` で確かめます。https では、サーバーが対応していれば HTTP/2 を使います（nghttp2。`--http1.1` で使わない。Linux と同じ）。

```sh
curl https://example.com/                 # 取る
curl -o file.tar.gz -L https://…           # ファイルに保存、転送をたどる
curl -sL https://…/x.tar.gz | tar xz      # 取って展開
curl -I URL                                # ヘッダーだけ
curl -X POST -H 'Content-Type: application/json' -d '{"a":1}' URL
curl --json '{"a":1}' URL                  # JSON を送る
curl -F file=@a.txt URL                    # フォームでファイルを送る
curl -s -o /dev/null -w '%{http_code}\n' URL   # 状態の番号だけ
curl --compressed URL                     # gzip・deflate で受け取って展開する
curl -T hello.c ftp://…                    # FTP なども
```

使えるもの: http・https・ftp・ftps・file・dict・gopher・gophers・imap・pop3・smtp（と s 付き）・mqtt・rtsp・telnet・tftp・ws・wss。
ないもの: HTTP/3、brotli・zstd の圧縮（gzip・deflate は zlib で展開する）、IDN（日本語のドメイン名）、ssh（scp・sftp）。
初めての 1 回は libcurl・mbedTLS・nghttp2 など（約 370 ファイル）のコンパイルに 1 分ほどかかり、その後はキャッシュから動きます。

C のプログラムからは libcurl を使えます（`-lcurl`、`#include <curl/curl.h>`。Linux と同じ）。

```sh
run -lcurl get.c https://example.com/      # Makefile なら LDLIBS = -lcurl
```

圧縮と展開は zlib 1.4（`-lz`、`#include <zlib.h>`。Linux と同じ）。TLS と暗号だけなら mbedTLS（`-lmbedtls`。Linux の `-lmbedx509`・`-lmbedcrypto` も同じもの。`#include <mbedtls/ssl.h>`・`<psa/crypto.h>`）。

## 8.4 Monocs が待ち受けているポート

| ポート | サービス | Wi-Fi から |
|---|---|---|
| 22 | sshd | パスワードか鍵 |
| 23 | telnetd | パスワード |
| 80 | httpd | ダイジェスト認証 |
| 7 | 確認用の TCP エコー（カーネル） | 断る（USB だけ） |

## 8.5 プログラムからネットワークを使う

**Linux と同じソケット**が使えます: `socket`・`bind`・`listen`・`accept`・`connect`・`send`・`recv`・`sendto`・`recvfrom`・
`sendmsg`・`recvmsg`・`select`・`poll`・`getaddrinfo`・`setsockopt`（`SO_RCVTIMEO` など）・`fcntl(O_NONBLOCK)`。TCP と UDP
（AF_INET・AF_INET6）と、ping のソケット（`socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP)`、IPv6 は `AF_INET6` と `IPPROTO_ICMPV6`。Linux と同じく ICMP の echo を送って応答を
受ける。`IP_RECVTTL` で TTL も）。
名前を付けた AF_UNIX の SOCK_STREAM（パスに `bind`・`listen`・`accept`・`connect`）と `socketpair` も使えます。
`bind(INADDR_ANY)` は USB・Wi-Fi・ループバック（127.0.0.1）のどれからも受けます。
`AF_INET6` の `::` で待つと IPv4 からも受けます（`IPV6_V6ONLY` で IPv6 だけ。Linux と同じ）。ただし LAN の外からは届きません（8.2）。

**epoll・timerfd**（`<sys/epoll.h>`・`<sys/timerfd.h>`。2026-12-04）も Linux と同じ形と値で使えます。epoll はソケット・パイプ・
timerfd・ほかの epoll・端末を見張れ（ふつうのファイルは EPERM。Linux と同じ）、`EPOLLET`・`EPOLLONESHOT`・`EPOLLRDHUP` も使えます。
**SO_REUSEPORT** で同じポートの待ち受けを何本も作れますが、届いた接続は先に `accept` したソケットが受け取ります（Linux のように
カーネルが振り分けはしません）。「コアの数だけワーカーのスレッドを作り、それぞれが SO_REUSEPORT の待ち受けと epoll を持つ」
Linux のサーバーも、そのまま動きます（スレッドがコアより多い分は交代で動く。[第 6 章](06-programs.md) の 6.6）。
スレッドの中の epoll・poll・ソケットの待ちは、コアを眠らせて待ちます。

**libevent**（2.1.12。`-levent`）も使えます。中身は本物の libevent をソースのまま入れたもので、`poll`・`select` で待ちます
（epoll の作りは入れていません）。evhttp の HTTP サーバー・bufferevent・タイマーなどが Linux と同じに動きます。
`-levent_core`・`-levent_extra`・`-levent_pthreads` も `-levent` と同じです。

Monocs 独自の、待つ時間を引数で渡す簡単な API もあります（`#include <monocs.h>`）。

```c
int c = monocs_tcp_connect("example.com", 80, 5000);   // 5 秒まで待つ
monocs_tcp_send(c, req, len, 5000);
int n = monocs_tcp_recv(c, buf, sizeof buf, 5000);
monocs_tcp_close(c);
```

HTTPS は `-ltls` の `monocs_tls_connect` など。例: `/usr/share/samples/http_get.c`・`tcp_echo.c`。

上限: TCP の接続はサービスの分も含めて 16、UDP のソケットは 8、Linux のソケットは 32 です。

## 8.6 速さの目安

| 経路 | 速さ |
|---|---|
| USB イーサネット | 約 15MB/s |
| Wi-Fi（同じ LAN、TCP） | 受ける 3.6〜5MB/s、送る 2.3〜3MB/s（電波の具合で揺れる。`tools/perf/wifibench.py`）。sftp は暗号の計算もあって 2〜3MB/s |
| Wi-Fi の ping | 約 5ms |

## 8.7 Wi-Fi の省電力

`wifi pm` でチップの省電力を切り替えられます（再起動すると 0 に戻ります）。

| 設定 | 中身 | 測った様子（同じ LAN） |
|---|---|---|
| `wifi pm 0` | 切る（Monocs の既定） | ping 平均 2.9ms、ssh の 1 往復 約 61ms |
| `wifi pm 2` | 通信があれば起きている（Linux の既定） | 暇な後の最初の 1 つが 0.1〜0.2 秒遅れる。転送の速さはほぼ同じ |
| `wifi pm 1` | いちばん省電力 | ssh の 1 往復が 1 秒を超え、転送も遅い |

どれだけ電気が減るかは、まだ測っていません。電池で長く使うときに `wifi pm 2` を試してください。

## 8.8 わかっているクセ

- 家のルーターでは、つないだ直後に最初の ARP に答えが来ないことがあり、最初の通信が 1 秒ほど遅れることがあります。
- 長く使っていると、Wi-Fi の通信がまれに途切れます。2.4GHz の電波かルーターの側で起きているようです: 同じルーターにつないだ、
  チップの版も OS も違うもう 1 台の Zero 2 W（Linux）も、同じ時間帯に止まりました（2026-12-25 に 2 時間測って、30〜90 秒ほど
  続く悪い時間が 2 回と、短いものがいくつか）。途切れそのものは Monocs では防げません。親機の近くに置く、2.4GHz のチャンネルを
  変えると減るかもしれません（試していません）。途切れた後にすぐ戻るよう、送り直しの待ちを短くしてあります
  （`dmesg` に「no data received for … ms」と残ります）。

## 8.9 通信を調べる（tcpdump）

本物の tcpdump 4.99.7 と libpcap 1.11.1 です（2026-12-24 から）。書き方・出力・フィルターは Linux と同じです。

```sh
tcpdump -D                              # 口の一覧（wlan0・usb0・lo と、全部をまとめた any）
tcpdump -n -i wlan0 port 53             # DNS のやりとりを見る。Ctrl-C で終わる
tcpdump -n -i wlan0 -c 20 'tcp[tcpflags] & tcp-syn != 0'    # つなぎ始めだけを 20 個
tcpdump -i any -w /root/a.pcap not port 22   # ファイルに取る（Pi 5 の Wireshark でも読める）
tcpdump -n -r /root/a.pcap              # 後から読む
```

- 見えるのは Monocs が送った・受け取ったパケットだけです（Wi-Fi のほかの機器どうしの通信は見えません）。
- ssh の中で `tcpdump` を動かすと、画面に出した行がまた通信になります。`not port 22` を付けるか、`-w` でファイルに取ります。
- `any` は、Linux と違ってイーサネットの形のまま出します（どの口かは出ません）。`lo` には空のイーサネットの頭が付きます。
- 同時に取れるのは 1 つです（2 つ目は「another program is already capturing」）。パケットを送ること（`pcap_inject`）はできません。
- 取っていない間は、通信の速さに影響しません。
- はじめの 1 回はコンパイルに時間がかかります（約 250 個のファイル）。
