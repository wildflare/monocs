# 7. サービス

日本語 | [English](../en/manual/07-services.md)

裏で動き続けるプログラムです。コア 3 で動くので、アプリの邪魔をしません。

| 名前 | 役目 |
|---|---|
| sshd・telnetd・httpd | SSH・telnet・HTTP |
| wifid | Wi-Fi に自動でつなぐ |
| sntp | 時刻を合わせる |

```sh
svc                        # 一覧
svc start FILE.c [引数]     # 始める（フォルダも）
svc stop 名前               # 止める
```

起動のときに始めるものは `/etc/services.txt` に 1 行ずつ書きます。`#` で始まる行は飛ばします。

```
/usr/sbin/sshd
/usr/sbin/sntp.c 192.168.7.1 2.pool.ntp.org -i 3600 -z +0900
```

## 書き方

`main` の代わりに 3 つの関数を書きます。

```c
int service_start(int argc, char **argv) { return 0; }   // 始め。0 なら成功
int service_poll(void) { return 0; }                     // 何度も呼ばれる。仕事をしたら 0 以外を返す
void service_stop(void) { }                              // 終わり
```

- **`service_poll` は待たずに戻ること**。1 つが待つと、ほかのサービスも止まります。
- 5 秒戻らないか、例外が起きると、そのサービスだけ止めて `dmesg` に書きます。
- 例は `/usr/sbin/sntp.c`。
