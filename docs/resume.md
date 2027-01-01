# Monocs 開発の再開の手引き

しばらく間が空いても、ここから読めば開発を再開できるようにまとめたもの（2027-01-01 の時点）。
細かい経緯・測った数字・不具合の記録は `CLAUDE.md`、Monocs の上のプログラムの書き方は `docs/programming-guide.md`、
実機の配線と SD カードは `docs/hardware-test.md`、確かめる道具は `tools/test/README.md`。

## 0. 今の状態（2027-01-01）

- **公開しているもの**: GitHub の main と Release 0.1.17。その後のコミットは手元の main にある（push は、ユーザーが言ったときにまとめて）。
  何が公開されていないかは `git log --oneline origin/main..main`
- **動いているもの**: 実機は標準の slimcc 版のカーネル。版は `uname -r`（`0.1.17`、その後のものは `0.1.17+N.gコミット` の形）、手元の版は `git describe --tags`
- **コードの形**: カーネル（os/）もコンパイラ（cc/）もハードウェアのライブラリ（lib/）も、役割ごとに 1 ファイル 500 行くらいまでに
  分けてある。どこに何があるかは `docs/os-files.md`（カーネル・ドライバ）と `docs/slimcc-codegen.md` の 0.1（コンパイラ）。
  コンパイラを直すときは、まず `docs/slimcc-book.md`
- **やることの一覧**: `docs/todo.md`。始める前にユーザーと相談する
- **途中のもの**: なし（Wi-Fi の残りの途切れは、Monocs の外が原因と見ている。todo.md の 4）
- **再開の手順**:
  1. `git status`・`git log -5` で手元の様子を見る
  2. `make` と `sh tools/test/verify.sh quick` が通ることを確かめる（手元の環境が生きているか）
  3. `export NOS_HOST=192.168.7.2`、`python3 tools/uart/nos.py cmd 'uname -r'` で実機につながることを確かめる
  4. todo.md から、次にすることをユーザーと決める

## 1. Monocs とは

Raspberry Pi Zero 2 W で動く、自作のベアメタル OS。名前は Mono + Computing System（同時に動くプログラムは 1 つ、アドレス空間と特権も 1 つ）。
使い方と仕組みの全体は `docs/manual/`（リファレンスマニュアル。2026-11-21）。

- **その場で C を書いて、コンパイルして、メモリ上で動かす**。コマンドもアプリもソースのまま置き、名前か `run` で動かす（コンパイルの結果は SD カードにキャッシュする）。`cc -o` で実行ファイルも作れる
- **セルフホスト**: Monocs の上で、自作のコンパイラ（slimcc-a64）・リンカ・C ライブラリ・カーネルの全部を作り直せる（Linux 上のビルドとバイト単位で一致）
- **Monocs の中で完結**（ユーザーの方針、2026-11-16）: 標準のカーネルは自作のコンパイラ・リンカで作った slimcc 版（build/kslim/kernel8.img）。実機の上で作り直して、そのまま起動できる。GCC 版（build/kernel8.img）は比べるためだけに残す
- **C で書いたコードは、ほかのハードウェアの Monocs でもそのまま動く**（第一条件。ユーザーの方針、2026-11-30。速さより先）
- **速さが命**（ユーザーの方針。第一条件の次）: 起動、コンパイル、アプリの起動、計算の速さをいちばん大事にする
- **サブ OS**（ユーザーの方針）: PC や Pi 5 から USB・Wi-Fi でつないで使う。HDMI とキーボードはいちばん最後
- **使い勝手は Linux に合わせる**: C ライブラリ、端末、シェル、コマンドの出力。合わせないのは Monocs の設計そのもの（プロセスがない、OS とアプリが同じ特権・同じアドレス空間）

## 2. 今できること

| 分野 | 内容 |
|---|---|
| 核 | 4 コア（アプリ 3 + サービス 1）、メモリの保護（カーネルのコード、スタックのあふれ）、例外からの復帰、アプリ用のヒープ、アプリからほかのプログラムを動かす `system()`（入れ子のアプリ） |
| ファイル | SD カード（SDHOST）の FAT32、読み出しのキャッシュ、書き込みのまとめ、`/dev/null` |
| シェル | 行の編集・履歴・補完、パイプ、リダイレクト、`&&`・`\|\|`・`;`、bash と同じ書き方（`if`・`for`・`while`・`until`・`case`・関数・`( )`・`{ }`・ヒアドキュメント、`test`・`[`、展開 `$NAME`・`${NAME:-x}`・`${NAME/a/b}` など・`$(...)`・`$((式))`・ファイル名の `*`・`{a,b}`・`~`、値の分け直し、`NAME=値 コマンド`、`sh FILE`・`source`。閉じていない行は `> ` で続きを読む。`&` はない）、PATH、`exit`、`unset`・`true`・`false`、`timeout`（SIGTERM・`-k`）、`dmesg`（カーネルの記録） |
| コマンド（/usr/bin） | ls cat cp mv rm rmdir mkdir touch echo df du free find xargs sed awk diff cmp sort uniq cut tr tee seq printf sleep basename dirname realpath uname hostname xxd sha256sum less mdv grep head tail wc watch top host ping ip nc ss curl tar gunzip zcat xz unxz xzcat zstd unzstd zstdcat passwd fatattr fsck.fat gpio pinctrl i2cdetect i2cget i2cset spi softuart pwm tcpdump jq basic（N88-BASIC 風。`docs/manual/basic.md`）。エディタは /root/apps の GNU nano |
| 言語 | slimcc-a64（C23、`_Complex`、`_Thread_local`、`__builtin_bswap`（`<endian.h>`）、OpenMP、SSA の中間表現、インライン展開、命令の並べ替え、ループの最適化、ベクトル化）、内蔵アセンブラ、リンカ slimld、picolibc、curses と本物の ncurses（`-lncursesw`）、デバッガー `run -d` |
| ネットワーク | USB イーサネット（192.168.7.2）と内蔵 Wi-Fi（WPA2、DHCP、起動時に自動でつなぐ）、lwIP（IPv4・IPv6）、DNS、mDNS（monocs.local）。アプリからは Linux と同じソケットか、Monocs の `monocs_tcp_*`・`monocs_udp_*` |
| サービス（コア 3） | httpd（HTTP）、telnetd、sshd（SSH）、wifid（Wi-Fi の自動の接続）、sntp（時刻合わせ） |
| 外へ | `curl`（本物の 8.24.0。HTTP・HTTPS・FTP など。libcurl は /usr/lib/curl、TLS は mbedTLS = /usr/lib/mbedtls、圧縮は zlib = /usr/lib/z、HTTP/2 は nghttp2 = /usr/lib/nghttp2）、TLS のライブラリ（/usr/lib/tls、中身は BearSSL）、展開（/usr/lib/inflate） |
| ハードウェア | GPIO のライブラリ（/usr/lib/gpio、`-lgpio`。機能・プル・読み書き・エッジの待ち）、`pinctrl`。I2C のライブラリ（/usr/lib/i2c、`-li2c`）、`i2cdetect`・`i2cget`・`i2cset`。SPI のライブラリ（/usr/lib/spi、`-lspi`）、`spi`。ソフトウェアの UART（/usr/lib/softuart、`-lsoftuart`。好きな GPIO で 115200bps まで）、`softuart`。PWM（/usr/lib/pwm、`-lpwm`。GPIO12・13・18・19）、`pwm`。GPIO・I2C・PWM はピン・バスを名前で選べる。GPU（QPU。/usr/lib/qpu、`-lqpu`） |
| 守り | USB からはパスワードなし、Wi-Fi からはパスワード（`passwd`）か公開鍵。HTTP はダイジェスト認証 |
| Linux との互換 | Linux 用のソースと Makefile をそのまま置いて動かす（シェルの `make` が Makefile を読んで実行ファイルを作る。`./prog` で動かす）。`system()`・`popen`、getopt・setenv・glob・正規表現・ワイド文字・ロケール（printf の `%ls`）、シグナル（Ctrl-C で SIGINT の関数、alarm）、ソケット・select・poll・epoll・timerfd・getaddrinfo・ループバック（127.0.0.1）、dup・dup2、同じプログラムの中の pipe、pthread（空いたコアがあれば 1 つずつ、多ければコア 1・2 で交代）、OpenMP（`-fopenmp`。`target` のループは GPU にも）、libevent。ユーザーの fd（ファイルマネージャー）と mi（エディタ）がソースのまま動く |
| 道具 | `top`（コアごとの忙しさ・割り込み、メモリ、サービスごとの CPU。`top -b -n 2` は ssh・nos.py から）、`perf`・`perf record`（性能カウンタ）、`mem`、`clock`、`wifi`、`poweroff`、Pi 5 からの更新（`tools/uart/nos.py`） |

## 3. つなぎ方

- Zero 2 W の「USB」端子（内側）を Pi 5 につなぐ（電源もここから。PWR IN は空ける）。ふだんは `export NOS_HOST=192.168.7.2`（USB のイーサネット。ssh で操作する）。UART（GPIO14/15 ⇔ Pi 5 の `/dev/ttyAMA0`、3Mbps）は 2026-12-07 から外してある（Pi 5 と同時に起動すると、化けた文字がシェルに打ち込まれるため。起動の表示を見たいときだけつなぐ）
- Pi 5 からは: USB シリアル `/dev/serial/by-id/usb-Monocs_Monocs_console-if00`、USB イーサネット `192.168.7.2`（Pi 5 は 192.168.7.1）
- Wi-Fi: `/etc/wpa_supplicant.conf`（Linux と同じ形）があれば、起動して約 10 秒でつながる。アドレスは DHCP（例: 192.168.1.50）
- 入り方: `ssh monocs@192.168.7.2`（USB。パスワードなし）、`ssh ユーザー名@Wi-Fi のアドレス`、`telnet`、`picocom -b 3000000 /dev/ttyACM0`
  - Windows からは ssh か、端末ソフトの RLogin（telnet.exe は mi の画面が崩れる）
  - ファイル（2026-11-16 から）: `scp FILE monocs@アドレス:/tmp/`、`sftp monocs@アドレス`、`sshfs monocs@アドレス:/ ~/monocs`（Monocs のファイルを手元の
    エディタで直接編集する。外すのは `fusermount -u ~/monocs`）。WinSCP・FileZilla（SFTP）も使える。鍵は ssh と同じ
- Pi 5 の `~/.ssh/config`（2026-11-21）に `Host monocs`（HostName は実機の Wi-Fi のアドレスか monocs.local、User monocs、IdentityFile ~/.ssh/id_ecdsa_monocs）。
  `ssh monocs`・`scp FILE monocs:/tmp/`・`sftp monocs` だけで入れる。アドレスで書いたときは、Wi-Fi のアドレスが変わったら HostName を直す
- **Wi-Fi だけで開発する**（2026-11-16 から。USB・UART の線なしで。電源は PWR IN から）: `export NOS_HOST=monocs.local` にすると、
  nos.py は ssh（鍵 `~/.ssh/id_ecdsa_monocs`。Monocs の `/root/.ssh/authorized_keys` に登録済み）で操作する。コマンドは ssh の exec
  （`ssh -i ~/.ssh/id_ecdsa_monocs monocs@192.168.1.50 'ls /'` と同じ。シェルの 1 行を、プロンプトで待つ間に動かす。打ち込まないので
  使っている最中でもよい）、ファイルはふつうの sftp（約 2〜3MB/s）、kernel・reboot は ssh がまたつながるまで待つ（約 11 秒）。
  - カーネルの入れ替え（2026-11-16 から）: `nos.py kernel` は試しの起動をする（新しいカーネルを /boot/kernel8.trial.img に
    置き、reboot tryboot。ssh が通って tryboot confirm できたら kernel8.img にする。90 秒たっても確認されない・固まったときは、
    ウォッチドッグがリセットして、ファームウェアが前のカーネルで起動し直す（約 2 分））。ただし、起動のごく初め（約 0.2 秒、
    tryboot_init より前: boot.S・MMU・メモリの用意など）で止まるカーネルは戻せない（SD カードを PC で直す）。
  - 気をつけること: 新しいカーネルは先に QEMU で確かめ、送る前に `nos.py cmd 'cp /boot/kernel8.img /tmp/kernel8.prev'`。起動の表示は見えない（`nos.py log`・dmesg で）。
    sshd は同時に 3 接続まで（対話の ssh を開いたままでも nos.py が使える。対話のシェルは 1 つまで）。
    アドレスは DHCP なので変わることがある（ルーターで固定するとよい）。USB の試験（hwcheck の一部）は線がいる。

## 4. よく使うコマンド（Pi 5 のリポジトリの一番上で）

```sh
make                                   # 標準のカーネル（slimcc 版）build/kslim/kernel8.img
make kernel-gcc                        # 比べる用の GCC 版 build/kernel8.img
make sdimage                           # SD カードのイメージ build/sdcard.img（QEMU 用・実機用。標準のカーネル）
make qemu                              # QEMU で起動（標準のカーネル。GCC 版は make qemu-gcc）

python3 tools/uart/nos.py kernel                      # 標準のカーネルを実機に送って再起動（/boot/kernel8.img）
python3 tools/uart/nos.py cmd 'ls /'                  # 実機でコマンド（終了の値はそのコマンドの値。$? と同じ）
python3 tools/uart/nos.py log                         # カーネルの記録（dmesg）を HTTP で読む（打ち込まない）
python3 tools/uart/nos.py push FILE /path             # ファイルを送る
python3 tools/uart/nos.py pushdir DIR /path           # フォルダを送る
python3 tools/uart/nos.py run samples/hello.c         # 送って作って動かす
python3 tools/uart/nos.py poweroff                    # 書き出して止める（シェルの poweroff。電源を入れ直すまで動かない）
# Wi-Fi だけ: export NOS_HOST=monocs.local（上の 3）。同じ書き方で ssh を使う（打ち込まないので、下の「止まる」もない）
#   コンソールでアプリ（top など）が動いていると、終わるまで待つ（2 秒で知らせが出る）。--stop-app を付けると止めてから動かす
# nos.py は、実機が使われている（アプリが動いている・telnet・ssh でつながっている）と、打ち込まずに止まる。
# 続けるなら --force（試験のスクリプトは NOS_FORCE=1）。様子は curl http://192.168.7.2/.status

sh tools/test/verify.sh quick          # QEMU の検証（cc-test、ld-test、セルフホストの一致。約 9 分。最後の行が verify: ok なら通過。標準のカーネルだけ。GCC=1 で GCC 版も）
sh tools/test/hwcheck.sh               # 実機の検証（標準の slimcc 版を送って確かめる。GCC 版も確かめるときはカーネルを並べる）
sh tools/ssh/test.sh                   # SSH のサーバー（Linux で動かして本物の ssh でつなぐ）
sh tools/inflate/test.sh               # 展開（gzip・zlib と比べる）
sh tools/inflate/tartest.sh            # tar・gunzip（GNU tar・gzip と比べる。xz・zstd も。先に sh tools/tls/mklib.sh）
sh tools/test/xzzst/run.sh            # xz・zstd のコマンドと tar（QEMU。Linux の xz・zstd と比べる）
sh tools/test/linuxapi.sh              # Linux の関数の互換（QEMU。Linux の出力と比べる）
sh tools/test/shell.sh                 # シェルの変数の展開・$?（bash と比べる）、timeout、dmesg（QEMU）
sh tools/test/netapi.sh                # ソケット・select・poll（実機。Linux の出力と比べる）
python3 tools/test/sockets/run.py example.com   # ソケット（実機と Pi 5。TCP・UDP・select のサーバー・DNS）
sh tools/make/test.sh                  # Makefile の解釈器（GNU make と比べる）
```

ほかの試験の一覧は `tools/test/README.md`。

変えたものを実機に置く:

| 変えたもの | 置き方 |
|---|---|
| カーネル（os/、cc/） | `make && nos.py kernel`（または下の「実機の上で作り直す」） |
| /usr/bin のコマンドと /usr/sbin のサービス | `sh tools/update_bin.sh`（ソースのまま入れ替えて、再起動） |
| 共有のライブラリ | `sh tools/tls/mklib.sh && nos.py pushdir build/lib /usr/lib` |
| ヘッダー（monocs.h など） | `nos.py push os/api/include/monocs.h /usr/include/monocs.h`（sys/socket.h などのフォルダのものは `/usr/include/sys/` などへ。picolibc の設定を変えたら `nos.py pushdir build/picolibc-install/include /usr/include` の後に os/api/include のものを送り直す） |
| 自分のアプリ（Linux のフォルダのまま） | `sh tools/apps/push.sh ~/dev/tools/NAME`（.c・.h・Makefile などを /root/apps/名前 に送る。ソースのまま、名前で動く。名前は Makefile のプログラムの名前。`-c` で先に実機のフォルダを消す）。mi は `sh tools/apps/mi.sh` |
| セルフホストの材料 | `make sdimage-self && nos.py pushdir build/selfsrc /usr/src/kernel`、実機で `cd /usr/src/kernel`、`cc -o buildlibc buildlibc.c && ./buildlibc`、`cc -o build-kernel build.c && ./build-kernel` |

実機の上で作り直して起動する（Monocs の中で完結。2026-11-16 に実機で確かめた: slimcc 版のカーネルの上で C ライブラリ 43 秒、カーネル 8 秒、どちらも Linux 上のビルドと一致。2026-11-21 にも Wi-Fi だけで、材料を送り直して `run buildlibc.c` 40.7 秒・`run build.c` 10.4 秒（3 コア）、どちらも Linux 上のビルドと SHA-256 が一致。2026-12-18 にも、今日の slimcc の改良の後の材料で `./buildlibc` 62 秒・`./build-kernel` 13 秒（3 コア）、どちらも一致。2026-12-22 にも、カーネルの整理の後の材料（0.1.5+9.gd944ebf）で 67 秒・33 秒、どちらも一致。カーネルは続けて作り直すと 31・25・21 秒、1 分休ませると 17〜18 秒: 大量に書いた直後は SD カードの書き込みが遅い。書き出しのコマンドの数は整理の前後で同じ。2026-12-22 からビルドのスクリプトは `monocs_cc_cache` を使うので、材料を新しくする前に、monocs.h とカーネルを先に入れ替える。同じ日の改良の後は、カーネル 13.6〜15.8 秒・C ライブラリ 31 秒、どちらも一致。2026-12-29 にも一致: 全部のコンパイルのすぐ後で、C ライブラリ 58 秒・カーネル 19 秒）:

```sh
cd /usr/src/kernel
cc -o buildlibc buildlibc.c && ./buildlibc       # C ライブラリ（picolibc）→ /usr/src/kernel/build/picolibc-slimcc/libc.a
cc -o build-kernel build.c && ./build-kernel     # カーネル → /usr/src/kernel/build/kslim/kernel8.img（libc.a はこれを使う）
cp /boot/kernel8.img /tmp/kernel8.prev   # 今のカーネルを残す（動かなければ SD カードを PC に差して戻す）
cp /usr/src/kernel/build/kslim/kernel8.img /boot/kernel8.img
sync
reboot
```

## 5. 変更したら確かめること

1. `make`（と、比べるなら `make kernel-gcc`）が警告なしで通る
2. `sh tools/test/verify.sh quick` の最後の行が `verify: ok`（2027-01-01 から。`verify: NG` なら、コミットも実機の入れ替えもしない。コンパイラ・C ライブラリを変えたら `quick` なしで）
3. `sh tools/test/hwcheck.sh`（実機。標準のカーネル。2026-12-15 から、GCC 版はリリースの前など必要なときだけ: `GCC=1 sh tools/test/verify.sh`、`sh tools/test/hwcheck.sh build/kernel8.img build/kslim/kernel8.img`）
4. **速さ**: コンパイル・起動・実行の道筋に手を入れたら、前後で実機の速さを比べる
   - 測る前に `clock` の measured が 1000 MHz であることを見る（`config.txt` の `force_turbo=1` で保っている）
   - 目安（3 コア）: 標準の slimcc 版のカーネルの上で（2026-11-16）カーネルのビルド 8 秒、C ライブラリ 43 秒、`primes.c` 44 ms、`primes_mc.c` 495 ms。2027-01-01（0.1.16+12）はカーネル 13 秒、C ライブラリ 27 秒。`primes_mc.c` は 2026-12-25 から 484 ms。GCC 版の上では（2026-11-14）カーネル 5.5〜5.9 秒、C ライブラリ 31〜36 秒、`ls /usr/bin` の往復 0.47 秒
   - SD カードの書き込みは同じ量でも 2〜3 倍揺れるので、何回か・交互に測る
5. Linux との互換の関数（os/libc/ の posix.c・signal.c・socket.c など）を変えたら、`linuxapi.sh`（QEMU）と `netapi.sh`・`sockets/run.py`（実機）で Linux の出力と比べる
6. 動作を確かめたら、ステップ単位でコミットする（メッセージは日本語、最後に `Co-Authored-By:` の行）

## 6. 気をつけること（実機を止めないために）

- **動かないカーネルを送ると、SD カードを PC に差して `boot/kernel8.img` を戻すことになる**。危ない変更の前に `nos.py cmd 'cp /boot/kernel8.img /tmp/kernel8.old'`
- **割り込みを新しく足すカーネルを送る前に、起動時にそれを使うサービスを外す**（`/etc/services.txt`）。上がり続ける割り込みは、USB も UART も効かなくする（2026-11-13 に Wi-Fi で起きた）
  - そのときの復旧: 電源を入れ直した直後に UART から、シェルに組み込みのコマンドだけを先に送る（`recv /etc/services.txt …` で一覧を置き換え、`reboot`）。CLAUDE.md の「内蔵 Wi-Fi の受信を割り込みで読む」
- SD カードのドライバを疑っているときは、そのドライバの上でカーネルをコピーしない
- コンパイラ（cc/）を変えたら、`make cc-test` に加えてカーネルとセルフホストの一致（verify.sh）も確かめる
- third_party は無改造（変更はパッチで）。足す・差し替えるときはユーザーに確認する
- 取り出した区画・古いカーネルの控えは Pi 5 の `build/sd-backup/`（git の外）
- **ユーザーが実機を使っている最中に、nos.py で打ち込まない**（2026-11-14 に、ユーザーが telnet・ssh で mi・less を開いている画面に、コマンドの文字を打ち込んでしまった）。nos.py は /.status を見て止まるが、`--force` を付けるときは気をつける
- picolibc の設定（Makefile の PICOLIBC_OPTS）を変えたら、`rm -rf build/picolibc build/picolibc-install build/picolibc-slimcc` してから作り直す（meson が古い設定のまま使う）

## 7. どこに何があるか

```
os/arch/aarch64/  CPU に頼る部分（boot.S、vectors.S、例外、MMU、TLS、pmu・perf、デバッガー、cpu.h）
os/board/board.h  基板に頼む関数の一覧（docs/board.md）
os/board/rpi3/    Zero 2 W に頼る部分（uart、usb、sdhost、sdio・wifi、timer、irq、mailbox、led、rng、qpu、
                  cores・power・info、clock・wifi のコマンド、linker.ld、config.txt）
os/kernel/    メモリ、マルチコア、ロック、アプリの実行、サービス、時計、記録、カーネルのコマンド（番地・アセンブリなし）
os/fs/ os/net/ os/libc/ os/slimcc/ os/api/    ファイル、ネットワーク、C ライブラリ、コンパイラの呼び出し、OS の関数表
              （ファイルごとの一覧は docs/os-files.md）
cc/           slimcc-a64（コンパイラ・アセンブラ・リンカ）
bin/ services/ lib/ samples/    SD カードの同じ名前のフォルダに入るもの（C のソース）
third_party/  picolibc、FatFs、slimcc、lwIP、curl、mbedTLS、ncurses、tcpdump など（一覧は THIRD_PARTY.ja.md）
tools/        Pi 5 で使う道具（uart/nos.py、test/、ssh/、tls/、inflate/、selfhost/、perf/、pi5/）
```

SD カード: `/boot`（カーネル）、`/usr/bin`、`/root/apps`（自分のアプリ。mi など）、`/usr/lib`（共有のライブラリ、`firmware/`、`slimcc/`）、
`/etc`（設定）、`/usr/include`、`/usr/sbin`、`/usr/share/samples`、`/usr/src/kernel`（セルフホストの材料）、`/tmp`（作業用）。

## 8. 決めてある方針（変えるときはユーザーに相談する）

- 速さが命。機能を足すときは速さを落とさない
- サブ OS として、つないで使うのを便利にしていく。HDMI・キーボード・Bluetooth は後
- カーネルに入れるのは起動に必要なドライバだけ。センサー・GPIO の部品は `/usr/lib` のライブラリ、常駐するもの（音、画面）は `/drivers`（仕組みは、最初の常駐型を作るときに一緒に作る）
- /usr/lib/tls（BearSSL）の TLS 1.3 は見送り（困ったときに見直す。curl は TLS 1.3・HTTP/2 とも使える）
- SD カードへの書き出しを遅らせすぎない（電源が切れたときに失われる量）

## 9. 次の候補（どれも、始める前にユーザーと相談する）

残っていることは `docs/todo.md`（次にやることリスト）にまとめてある（2026-12-11）。後回しにしたもの、足りない機能、速さ、原因がわかっていないもの、部品が届いたら確かめるもの、ほかのハードウェアへの移植、使い道を広げるもの。

## 10. 最近の大きな流れ

| 時期 | したこと |
|---|---|
| 2026-11-13〜20 | 内蔵 Wi-Fi、SSH、Linux の Makefile・ソケット・pthread・OpenMP、標準のカーネルを slimcc 版に、vim・Lua・SQLite |
| 2026-11-21〜30 | 名前を Monocs にして公開、awk・sed など Linux のコマンド、第一条件（ほかのハードウェアでもそのまま動く） |
| 2026-12-03〜11 | 起きる時刻の精度、GPU、入門（docs/tutorial）、デバッガー、epoll、本物の ncurses、`_Complex`、dup とループバック |
| 2026-12-13〜18 | 本物の curl、シェルを /usr/bin/sh に、ハードウェアに頼る部分を 1 か所に、英語の文書、iconv・mDNS・xz・zstd |
| 2026-12-22〜23 | IPv6・HTTP/2、カーネルとコンパイラの整理、出すコードを GCC -O2 と同じくらいに、ベクトル化、BASIC |
| 2026-12-24〜26 | リセットの後に起動しない件の直し、tcpdump、続けて落ちたパケットの送り直し、カーネルとコンパイラの 2 回目の整理（500 行を超えるファイルを分けた）、mdv、0.1.7、raylib、0.1.8 |
| 2026-12-26〜28 | データの実行禁止と読み出し専用のコード、jq・MicroPython、DOOM・Quake を物差しにした速さの直し、ssh の ChaCha20、`tools/bench/run.py`・`perf wait`、0.1.9〜0.1.13 |
| 2026-12-29〜31 | CoreMark・Lua・SQLite を物差しにしたコンパイラの直し、slimcc の本、パイプをメモリの中に、SD カードへの書き出しをサービスのコアで、通信の途切れの直し、0.1.14・0.1.15 |
| 2027-01-01 | 0.1.16・0.1.17、FTLC から取り入れたもの（`-fopt-info`・`cfix`・`optcheck`）、1 つのファイルの手分け（作って、やめた）、コンパイルのメモリを減らす |

細かい経緯と測った数字は `CLAUDE.md` にある。
