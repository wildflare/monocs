# 13. コマンド一覧

日本語 | [English](../en/manual/13-commands.md)

シェルの `help` でも一覧が出ます。Linux と同じ名前のものは、書き方と出力をできるだけ同じにしています。

## 13.1 シェルに組み込みのコマンド

シェル自身の状態を変えるもの（「シェル」の表）は `/usr/bin/sh` の組み込み、プログラムを動かす仕組みとカーネルの中を
見る・変えるもの（「プログラム」「カーネル・機械」の表）はカーネルのコマンドです（`os/kernel/kcmd*.c`。sh が
`monocs_kcmd` で呼ぶ。非常用のシェル `rescue>` でも使える）。どちらも `help`・`which`・Tab の補完に出ます。

### シェル

| コマンド | 意味 |
|---|---|
| `help [NAME]` | コマンドの一覧（種類ごとに、書き方と説明をそろえて）。NAME ならそのコマンドの詳しい説明 |
| `cd [DIR]`・`pwd` | フォルダの移動・今のフォルダ |
| `export NAME=VALUE`・`unset NAME`・`env [-i] [-u N] [N=V]… [CMD]` | 環境変数 |
| `set -- ARG…`・`shift [N]`・`local`・`return [N]` | 位置の引数、関数の中 |
| `test`・`[`・`true`・`false`・`:` | 条件、何もしない |
| `break [N]`・`continue [N]` | 繰り返しを抜ける・次へ |
| `source FILE`・`. FILE`・`sh FILE`・`sh -c CMD` | スクリプト |
| `history [-c]` | 履歴 |
| `which NAME…` | どれが動くか |
| `timeout [-s SIG] [-k 秒] 秒 CMD…` | 時間を区切って動かす（期限で 124） |
| `time [-p] CMD` | かかった時間（予約語） |
| `write FILE` | 打った内容をファイルに書く |
| `exit`・`logout` | telnet・ssh の接続を閉じる |

### プログラム

| コマンド | 意味 |
|---|---|
| `run FILE[.c]\|DIR\|- [引数]` | その場でコンパイルして動かす（`-w` で保存するたびに動かし直す、`-g` で落ちたときに変数も、`-d` でデバッガー、`-n` はコンパイルしてキャッシュに入れるだけ） |
| `cc [-o PROG] FILE.c…`・`cc -c FILE.c -o FILE.o` | 実行ファイル・.o を作る |
| `cc --report [-l名前] FILE.c…` | 作らずに、そのプログラムが使う OS の機能（ファイルを消す、ネットワーク、ほかのプログラム、SD カード・再起動などの機械の設定、ほかのコア、ハードウェアのライブラリ）と、インラインアセンブリ・周辺機器の番地の直書きを出す。ほかの人が作ったコードを動かす前に。ポインタで OS のメモリを直接いじるような手は出ないので、悪意は防げない |
| `ld -o kernel8.img FILE.o… LIB.a…` | リンカ（Monocs のカーネルを作る専用） |
| `cache [clear [NAME\|PATH]…]` | コンパイルのキャッシュ |
| `svc [list\|start FILE\|stop NAME]` | サービス |
| `perf [-e EV,…] [-c] CMD…`・`perf -l`・`perf record …` | 性能カウンタ |

### カーネル・機械

| コマンド | 意味 |
|---|---|
| `dmesg [-c\|-C]` | カーネルの記録 |
| `mem [-r]` | メモリ、ファイルのキャッシュ、SD カードの読み書き |
| `clock` | CPU のクロック、温度、電圧 |
| `uptime` | 起動からの時間、コア 0 が眠っていた割合、要因のなかった割り込みの数 |
| `date [-s @秒\|-s 年-月-日 時:分[:秒]] [-z +0900] [+書式]` | 日時・タイムゾーン。書式は GNU の date と同じ（`date +%s`、`date "+%Y-%m-%d %H:%M"`） |
| `usb` | USB とネットワークの様子 |
| `wifi [start\|scan\|connect [SSID PASS]\|disconnect\|status\|log\|events\|pm [0\|1\|2]]` | 内蔵 Wi-Fi（pm: 省電力） |
| `sync` | 書き込みをすぐ SD カードへ |
| `reboot [tryboot]` | 再起動（tryboot: 次の 1 回だけ tryboot.txt で） |
| `poweroff`・`halt` | 書き出して止まる |
| `tryboot [status\|confirm]` | 試しの起動 |
| `watchdog [on\|off\|status]` | ウォッチドッグ |
| `recv PATH SIZE CRC32 [BLOCK]` | ファイルを受け取る（nos.py が使う） |

## 13.2 /usr/bin のコマンド

どれも C のソースのまま置いてあり、初めて使うときにコンパイルされます。

### ファイル

| コマンド | 意味 |
|---|---|
| `ls [-aAdhlrSt1] [PATH…]` | 一覧（GNU の ls に近い。`-t` 新しい順、`-S` 大きい順、`-r` 逆、`-d` フォルダそのもの） |
| `cat [FILE…]` | 中身を出す |
| `cp [-r] SRC… DST`・`mv SRC… DST`・`rm [-rf] PATH…` | 写す・動かす・消す |
| `mkdir [-p] DIR…`・`rmdir DIR…`・`touch FILE…` | フォルダを作る・消す、日時 |
| `df [-h]` | 空き |
| `fatattr [+-ahrs] FILE…` | FAT の属性 |
| `fsck.fat [-n] [-v]` | SD カードの FAT が壊れていないか調べる（読むだけ。直さない） |
| `fsck.fat -a [-v]` | 場所が無駄になるだけの問題（どのファイルにも属さないクラスタ、大きさより長い鎖、2 つ目の FAT の古さ、FSInfo の空きの数）を直す。ほかの問題が 1 つでもあれば何も直さない（終了の値 4。PC で直す）。直す間（数秒）はファイルの操作が待つ |
| `less [+g\|+G] [FILE]` | 1 画面ずつ見る（/・? で検索、q で終わる） |
| `mdv [-pn] [-w 幅] [FILE.md]` | マークダウンを読む。見出し・表・コードを線と印とグレーで見分けやすくし、画像（PNG・JPEG）と、Mermaid の円グラフ（`pie`）・棒グラフと折れ線（`xychart`）も出す（見本は `/usr/share/samples/charts.md`。プログラムの結果も `./myprog \| mdv` でグラフにできる）。リンクはクリックか、Tab で選んで Enter で開く、左下の `[< Back]` か Backspace で戻る、`/` で検索（n で次、N で前）、t で目次、h で説明、q で終わる。ほかのキーは `less` と同じ。ホイールと右端のスクロールバー（つまみのドラッグ、上下を押すと 1 ページ）でも動く。文字を選ぶときは Shift を押しながらドラッグ。`-p` は画面を使わず続けて出す、`-n` は画像なし。Monocs の説明書は `mdv /usr/share/doc/monocs/manual/README.md` |
| `head [-n N] [-c N]`・`tail [-n N] [-c N] [-f]`・`wc [-lwc]` | 頭・終わり・数える（`head -n -N`・`tail -n +N` も。`tail -f` は書き足されたものを出し続ける） |
| `grep [-EFivwxnclLoqsrHhabz] [-A N] [-B N] [-C N] [-m N] [-e PATTERN] [-f FILE] [--include=GLOB] [--exclude-dir=GLOB] [--color=WHEN] PATTERN [FILE…]` | 探す（FreeBSD の grep。`/usr/bin/grep` のフォルダ）。書き方は GNU の grep とほぼ同じ（基本形の `a\\|b`、`-E` の `a\|b`・`( )`・`{ }`、`\w`、`[[:alpha:]]`、`\1` など。日本語も 1 文字ずつ）。`-P`・`-T`・`-Z`（`--null` を使う）はない。`-r` で FILE を省くと名前に `./` が付く |
| `sha256sum [-c] [FILE…]` | SHA-256（GNU と同じ出力。`-c` で確かめる） |
| `make [-C DIR] [目標] [変数=値]` | Makefile から作り方を選んでコンパイルする（`make clean` で忘れる）。2026-12-15 からシェルの組み込みではなく /usr/bin/make（`make --plan DIR` は .monocs-plan だけを書き直す） |
| `tar x\|t [v] [f FILE] [-C DIR] [--strip-components=N]` | tar の展開・一覧（gzip・xz・zstd も。中身で決めるので z・J・--zstd はなくてよい。作る c はない） |
| `gunzip [-c] [-k] [-f] FILE…`・`zcat FILE…` | gzip の展開 |
| `xz`・`unxz`・`xzcat` | XZ Utils 5.8.5 の本物（圧縮も展開も。-9 は約 674MB 要るので、RAM 512MB では -6 まで） |
| `zstd`・`unzstd`・`zstdcat` | Zstandard 1.6.0 の本物（圧縮も展開も） |
| `echo [-n] …`・`clear` | 出す・画面を消す |
| `find [PATH…] [式]` | 探す（`-name`・`-type`・`-size`・`-newer`・`-mtime`・`-maxdepth`・`!`・`-o`・`( )`、`-print0`・`-printf`・`-exec … {} ;`・`+`・`-delete`・`-prune`） |
| `du [-a] [-s] [-h] [-c] [-b] [-d N] [PATH…]` | 使っている量（SD カードのクラスタの単位。`-b` は中身の大きさ） |
| `diff [-u\|-U N] [-q] [-r] [-i] [-w] [-b] A B`・`cmp [-s] [-l] A B` | 違いを出す・バイトで比べる |
| `sort [-nrufbghVM] [-k POS] [-t SEP] [-o FILE]`・`uniq [-c] [-d] [-u] [-i]` | 並べる・続いた同じ行をまとめる |
| `cut -b\|-c\|-f LIST [-d D]`・`tr [-cds] SET1 [SET2]` | 切り出す・文字を置き換える |
| `sed [-n] [-E] [-i[SUF]] [-e SCRIPT] [-f FILE]` | 流れの編集（s・d・p・a・i・c・y・N・D・h・G・b・t など、GNU の `\+`・`\?`・`\\|`・`\U` も） |
| `awk [-F FS] [-v VAR=VAL] [--csv] [-f FILE \| 'PROG'] [FILE…]` | パターンと処理の言語（The One True Awk。UTF-8・CSV も。`/usr/bin/awk` のフォルダ） |
| `basic [FILE.bas]` | N88-BASIC 風の BASIC（[使い方](basic.md)） |
| `xargs [-0] [-n N] [-L N] [-I R] [-r] [-t] CMD…` | 入力を引数にして動かす（system() で 1 つずつ） |
| `tee [-a] FILE…`・`xxd [-p] [-i] [-r] [-g N] [-c N] [-l N] [-s N]` | 写しながら保存・16 進で見る（と戻す） |
| `printf FORMAT [ARG…]`・`seq [-w] [-s SEP] [-f FMT] [A [B]] C`・`sleep N[smhd]…` | 書式付きで出す・数の並び・待つ |
| `basename`・`dirname`・`realpath [-e\|-m]` | パスの部品 |

### ネットワーク・守り

| コマンド | 意味 |
|---|---|
| `curl [オプション] URL` | HTTP・HTTPS |
| `host NAME` | DNS で引く（IPv4 と IPv6 のアドレス） |
| `ip [-br] [-s] [-4\|-6] addr\|link\|route [dev NAME]` | 口・アドレス・経路（Linux の iproute2 と同じ形。見るだけ） |
| `ping [-c N] [-i 秒] [-W 秒] [-w 秒] [-s N] [-t TTL] [-q] [-4\|-6] HOST` | 届くか・往復の時間（Linux の iputils と同じ形） |
| `tcpdump [-n] [-i 口] [-c 数] [-w FILE] [-r FILE] [フィルター]` | 通ったパケットを見る（本物の tcpdump 4.99.7。[8.9](08-network.md)） |
| `nc [-4\|-6] [-l] [-u] [-z] [-v] [-N] [-q 秒] [-w 秒] [HOST] PORT` | TCP・UDP でつなぐ・待ち受ける（Debian の netcat-openbsd と同じ書き方） |
| `ss [-4\|-6] [-t] [-u] [-l] [-a] [-n]` | TCP・UDP の接続と待ち受け（iproute2 の ss と同じ形） |
| `passwd [-d] [名前]` | Wi-Fi から入るときのパスワード |

### 様子を見る

| コマンド | 意味 |
|---|---|
| `top [-b] [-n 回数] [-d 秒]` | コア・メモリ・サービス |
| `free [-h] [-m] [-b]` | メモリ（procps の free と同じ形。Swap はいつも 0） |
| `uname [-asnrmo]`・`hostname` | OS と機械の名前（Monocs、`/etc/hostname`（なければ monocs）、版（0.1.4 など）、aarch64）。OS と版は `/etc/os-release` にもある。機械の名前は mDNS の `NAME.local`（8.2） |
| `watch [-n 秒] [-d] [-t] CMD…` | 何度も動かして表示し直す（Ctrl-C で終わる） |

### ハードウェア

| コマンド | 意味 |
|---|---|
| `gpio readall`・`gpio [-g\|-1] read\|write\|toggle\|mode PIN …` | GPIO（WiringPi の gpio と同じ書き方） |
| `pinctrl get\|set\|lev\|funcs\|poll …` | GPIO（Raspberry Pi OS の pinctrl と同じ書き方） |
| `i2cdetect`・`i2cget`・`i2cset` | I2C（i2c-tools と同じ書き方） |
| `spi [-c CS] [-s HZ] [-m MODE] [-r N] BYTE…` | SPI |
| `softuart [-b BAUD] [-x TEXT] TX RX` | ソフトウェアの UART |
| `pwm [PIN FREQ DUTY%\|PIN servo US\|PIN off]` | PWM |

## 13.3 /root/apps にあるもの（今の実機）

Release のイメージには `fd` と `nano`（と `/usr/bin/mi`）が入っています。ほかは手で置いたものです。

| 名前 | 中身 |
|---|---|
| `mi` | 端末のエディタ（Ctrl-S で保存、Ctrl-Q で終わる） |
| `fd` | ファイルマネージャー |
| `nano` | GNU nano 9.3 |
| `lua` | Lua 5.4.9 |
| `sqlite3` | SQLite 3.54.1 |
| `vim` | vim 9.2 |
| `qjs` | QuickJS（JavaScript） |
| `telescope` | Telescope 0.11（Gemini・Gopher のブラウザ） |

## 13.4 Pi 5 の道具（tools/）

| 道具 | 意味 |
|---|---|
| `tools/uart/nos.py` | 実機の操作（[第 10 章](10-development.md)） |
| `tools/update_bin.sh` | /usr/bin・/usr/sbin を入れ替える |
| `tools/apps/push.sh [-a] DIR` | 自分のアプリを /root/apps に送る（`-a` でフォルダの中身を全部。手元と同じ中身に） |
| `tools/apps/mi.sh` | エディタ mi を送る（`push.sh -a`） |
| `tools/test/verify.sh`・`hwcheck.sh` | 検証一式（QEMU・実機） |
| `tools/mkimg.sh`・`mksd.sh` | SD カードのイメージ・中身を作る |
| `tools/pi5/setup-usbnet.sh`・`setup-chrony.sh` | Pi 5 の準備 |
| `make install-mdv` | `mdv` を Linux 用に作り、`~/.local/bin` に入れる（使い方は Monocs の `mdv` と同じ） |
| `make mdv-pack` | `mdv` だけを Linux・Windows（MSYS2 の MINGW64）で作れるフォルダ `build/mdv` と `build/mdv.zip` を作る。mingw-w64 があれば `mdv.exe` も入る |
