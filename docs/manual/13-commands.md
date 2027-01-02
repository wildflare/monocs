# 13. コマンド一覧

日本語 | [English](../en/manual/13-commands.md)

Linux と同じ名前のものは、使い方もほぼ同じです。`help 名前` で、シェルとカーネルのコマンドの説明が出ます。

## ファイルと文字

| コマンド | 意味 |
|---|---|
| `ls` `cat` `cp` `mv` `rm` `mkdir` `rmdir` `touch` | ファイルの操作 |
| `less` `head` `tail` `wc` | 読む・数える |
| `mdv FILE.md` | マークダウンを読む（画像・グラフも。なぞるとコピー、コードはダブルクリックで全部。`h` で説明） |
| `grep` `find` `sed` `awk` `sort` `uniq` `cut` `tr` `xargs` `tee` | 探す・直す・並べる |
| `diff` `cmp` `xxd` `sha256sum` | 比べる・16 進・ハッシュ |
| `tar x\|t` `gunzip` `zcat` `xz` `unxz` `xzcat` `zstd` `unzstd` `zstdcat` | 展開（圧縮は `xz`・`zstd`） |
| `df` `du` | 空き・使っている量 |
| `fatattr` `fsck.fat` | FAT の属性・検査 |
| `echo` `printf` `seq` `sleep` `basename` `dirname` `realpath` `clear` | 小物 |

## プログラム

| コマンド | 意味 |
|---|---|
| `run [-w\|-n\|-g\|-d] FILE.c\|DIR [引数]` | その場で動かす |
| `cc -o PROG FILE.c…` | 実行ファイルを作る（`ld` はカーネルを作る専用） |
| `cc --report FILE.c` | 使う OS の機能を、動かさずに調べる |
| `cfix [-n] FILE.c` | 直し方のわかる誤り（`;` の忘れ、名前の打ちまちがい、`#include` の忘れなど）を直す |
| `optcheck FILE.c\|DIR [引数]` | 最適化ありとなしで動かして、結果が同じかを比べる |
| `make [目標]` | Makefile で作る |
| `cache [clear [名前]]` | コンパイルのキャッシュ |
| `svc [start FILE\|stop 名前]` | サービス |
| `time` `timeout 秒` `watch` | 時間を測る・区切る・くり返す |
| `perf CMD`・`perf record CMD`・`perf wait CMD` | 性能を測る（`perf -s`・`perf record -s` は、サービスのコアも） |
| `basic [FILE.bas]` | [BASIC](basic.md) |

## 機械

| コマンド | 意味 |
|---|---|
| `poweroff` `reboot` `sync` | 止める・再起動・書き出す |
| `dmesg` `top` `free` `mem` `uptime` | 様子 |
| `clock` | クロックと温度 |
| `date [-s 日時] [-z +0900] [+書式]` | 日時 |
| `uname` `hostname` | 版・名前 |
| `watchdog [on\|off]` `tryboot` `recv` | 自動の再起動、試しの起動、受け取り（nos.py 用） |

## ネットワーク

| コマンド | 意味 |
|---|---|
| `wifi [status\|scan\|connect\|disconnect\|pm]` | Wi-Fi |
| `ip` `ss` `usb` | アドレス・接続・USB |
| `ping` `host` `curl` `nc` `tcpdump` | 通信 |
| `jq` | JSON から値を取り出す・形を変える |
| `passwd [-d]` | パスワード |

## ハードウェア

| コマンド | 意味 |
|---|---|
| `gpio` `pinctrl` | GPIO |
| `i2cdetect` `i2cget` `i2cset` | I2C |
| `spi` `softuart` `pwm` | SPI、UART、PWM |

## シェル

`cd` `pwd` `help` `which` `history` `export` `unset` `env` `test` `[` `source` `eval` `sh` `set` `shift` `local` `return` `break` `continue` `true` `false` `write`（打った内容をファイルに）`exit`

## アプリ（/root/apps など）

`mi`（エディタ。Ctrl-S で保存、Ctrl-Q で終わる）、`nano`、`fd`（ファイルマネージャー）、`micropython`（[使い方](../micropython.md)）
