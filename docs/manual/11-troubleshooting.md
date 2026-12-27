# 11. 困ったとき

日本語 | [English](../en/manual/11-troubleshooting.md)

## まず見るもの

| コマンド | わかること |
|---|---|
| `dmesg` | カーネルの記録（前の起動は `/var/log/dmesg.1`、固まったときは `dmesg.crash`） |
| `top` | コア、メモリ、サービス |
| `mem`・`clock` | メモリと SD カード、クロックと温度 |
| `perf record コマンド` | どの関数に時間がかかっているか |
| `perf wait コマンド` | どこで・何を・何秒待ったか（眠り、ロック、SD カード） |

## アプリが落ちた

原因と、止まった関数・ソースの行が出ます。`run -g` なら変数の値も出ます。`run -d` で 1 行ずつ調べられます。レジスタの値は `dmesg` にあります。

```
*** program stopped by exception: NULL pointer (address 0x10)
  at crash_fn+0x8 (calc.c:13)
     13 |         total += p->value;
  from main+0x6c (calc.c:22)
```

## 止まらない・固まった

- アプリは Ctrl-C、だめなら Ctrl-\\。
- OS が固まると、約 16 秒で自動で再起動します。止まったまま調べたいときは `watchdog off`。

## 起動しない

| 様子 | すること |
|---|---|
| カーネルを ssh で入れ替えた後、つながらない | 2 分待つ（前のカーネルに戻る） |
| 速い点滅 | SD カードを差し直す |
| 点いたまま・消えたまま | PC で `boot/kernel8.img` と `config.txt` を戻す |
| PC の `lsusb` に `0a5c:2764` と出る | 電源を入れ直す |
| あるサービスで止まる | PC で `etc/services.txt` のその行を `#` にする |

## つながらない

| 症状 | 見る所 |
|---|---|
| Wi-Fi でつながらない | USB から入って `wifi status` |
| パスワードを断られる | `passwd` で決め直す。続けてまちがえたら 30 秒待つ |
| 「Take it over?」 | ほかの接続がシェルを使っている。`y` で引き継ぐ |
| ssh のコマンドが返らない | コンソールで動いているアプリを終える |
| HTTPS だけつながらない | `date` で時刻を見る |

## `rescue>` と出た

シェル（`/usr/bin/sh`）を動かせないときの、非常用のシェルです。使えるのはカーネルのコマンドとプログラムのパスだけです。
PC から `sftp` で `/usr/bin/sh/` のファイルを戻し、`exit` と打ちます。

## 遅い

`clock` で 1000MHz か、throttled が 0 かを見ます。初めて動かすものは、コンパイルの分だけ待ちます。

## SD カードが壊れた

```sh
fsck.fat -n                # 調べるだけ
fsck.fat -a                # 害のない残りを直す
```

直せないと言われたら、PC に差して、中身を控えてから `fsck.vfat` で直します。
