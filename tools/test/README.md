# tools/test — 確かめるための道具

リポジトリの一番上で使う。

## まとめて確かめる

| コマンド | 内容 | 時間の目安 |
|---|---|---|
| `sh tools/test/verify.sh` | QEMU だけで検証一式（cc-test、picolibc、ld-test、セルフホストの一致、2 世代目、libctest（`tools/picolibc/libctest.expect` と比べる）、ベンチマーク）。標準の slimcc 版のカーネルだけ。`GCC=1` で GCC 版のカーネルでも流す（2026-12-15 から。docs/simplify.md の B6） | 約 20 分 |
| `sh tools/test/verify.sh quick` | 上からライブラリのビルドと libctest・ベンチマークを除いたもの（カーネルだけを変えたとき） | 約 9 分 |
| `sh tools/test/hwcheck.sh [KERNEL...]` | 実機に送って確かめる（既定は標準のカーネルだけ）（シェル、telnet、HTTP、USB イーサネット、アプリの TCP、4 コア、セルフホストのビルド、mi、USB シリアルの読み手が途中で止まった後に戻るか（`device/flood.c`）、Linux との互換（下の `compat_dev.sh`）） | 1 つ約 4 分 |
| `sh tools/test/compat_dev.sh [WEB_HOST]` | 実機で Linux との互換をまとめて（24 項目）: linuxapi（と入れ子）、netapi.sh、sockets/run.py、SIGWINCH（telnet で大きさを変える。`device/winch.c`。Wi-Fi のときは飛ばす）、pthread（コアより多いスレッドも）、OpenMP と target の GPU、同時に開ける fd、名前で選ぶ GPIO・I2C・PWM、libevent、epoll・timerfd・SO_REUSEPORT、dup・dup2、ループバック、アプリの `_Thread_local`、`_Complex`。hwcheck がカーネルごとに呼ぶ。Wi-Fi だけ（NOS_HOST）でも動く | 約 5 分 |

実機にカーネルを送る `nos.py kernel` と `hwcheck.sh` は、Claude Code の許可のルールを `.claude/settings.local.json`（コミットしない）に足してある（2026-11-14、ユーザーの許可）。
| `sh tools/apps/push.sh [-c] DIR [NAME]` | Pi 5 のプログラムのフォルダ（Linux 用のソースと Makefile のまま）を実機の /root/apps/名前 に送る（名前は Makefile のプログラムの名前） | 数秒 |
| `sh tools/apps/mi.sh` | 端末のエディタ mi（~/dev/tools/miniedit）を実機の /root/apps/mi に送る（push.sh を呼ぶ） | 数秒 |

部分ごとのテスト（Linux だけで動く。変えたときに流す）:

| コマンド | 内容 |
|---|---|
| `sh tools/ssh/test.sh` | SSH のサーバー（`services/sshd`）を Linux 用にコンパイルし、本物の ssh でつなぐ（認証、鍵の交換し直し、大きな出力、壊れた入力、exec（`ssh host 'コマンド'`: 出力と終了の値、3MB を標準入力から標準出力へ、途中で切った後））。暗号の 2 つの方式と、`chachapoly_test.py`（ChaCha20-Poly1305 が RFC 8439 の例・OpenSSL と同じ）も |
| `sh tools/inflate/test.sh` | 展開のライブラリ（`lib/inflate`）を gzip・zlib の出力と比べる。壊した入力でも落ちないこと |
| `sh tools/inflate/tartest.sh` | `tar`・`gunzip`・`zcat` を GNU の tar・gzip と比べる |
| `sh tools/tls/files.sh` | `/usr/lib/bearssl` に入れるファイルの一覧を作り直す |
| `sh tools/make/test.sh` | Makefile の解釈器（`bin/make/makefile.c`。/usr/bin/make）を GNU make と比べる（式の展開、プログラムの決め方、壊した Makefile） |
| `sh tools/test/make_plan.sh` | QEMU で /usr/bin/make と .monocs-plan（make → ./prog、Makefile・環境変数が変わったら書き直す、make clean、暗黙の規則） |
| `sh tools/test/rescue.sh` | QEMU で非常用のシェル `rescue>`（/usr/bin/sh がない・コンパイルできないとき。カーネルのコマンド、プログラムのパス、cd、Ctrl-C、直して exit すると sh に戻る） |
| `sh tools/libc/test_glob.sh` | `glob`（`os/libc/glob.c`）を glibc と 404 通りで比べる（検査付きでも） |
| `sh tools/libc/test_wctype.sh` | ワイド文字の分類・大文字小文字（`os/libc/wctype.c`）を、すべての文字で glibc と比べる |
| `gcc -std=c23 -O2 -o /tmp/tm tools/picolibc/test_malloc.c && /tmp/tm` | malloc（入れ子のアプリのヒープを含む） |
| `sh tools/test/fsck/test.sh` | `/usr/bin/fsck.fat`（`bin/fsck.fat.c`）を dosfstools と比べる。`-a` で直したイメージを dosfstools が問題なしと言うか、直せない壊れ方ではイメージが変わらないか |
| `sh tools/test/power/crashsim/test.sh [ITER] [CLUSTER_SECTORS]` | 電源断の模擬: FatFs と `os/fs/diskio.c`・`writeback.c` をそのまま使い、すべての書き込みの切れ目で切ったイメージを fsck.fat と中身で調べる（`REPAIR=1` で `fsck.fat -a` の後も。`WORKER=N` でサービスのコアが操作の途中に割り込む形） |
| `sh tools/test/writeback/run.sh` | サービスのコアが書き出している間の、3 コアの並行した読み書き（QEMU。終わった後の FAT と、次の起動での中身も） |
| `sh tools/slimcc/appcount.sh [SLIMCC...]` | slimcc の出すコードの命令の数を GCC -O2 と比べる（Pi 5。出力も確かめる。速さの本当の比べは実機の `appbench.sh`。docs/slimcc-codegen.md の 27） |

Linux のプログラムとの互換（同じソースを Linux と Monocs で動かして、出力を比べる）:

| コマンド | 内容 | 動かす場所 |
|---|---|---|
| `sh tools/test/linuxapi.sh` | `linuxapi.c`: getopt・環境変数・文字列・書式・正規表現・glob・ワイド文字・ロケールと `%ls`・シグナル・popen・ファイルの関数・mmap・時計・`<endian.h>` など。`linuxapi_nest.c`: system() の子の変更が親に残らない | QEMU（先に `make sdimage`） |
| `sh tools/test/board_check.sh` | 基板・CPU に頼らないフォルダ（os/kernel など）に、周辺機器の番地・アセンブリが入っていないか。コンパイラの `cc/a64/` の外に AArch64 の命令がないか。RISC-V の GCC があれば、共通の部分を読ませる（verify.sh の最初にも流れる） | Linux |
| `sh tools/test/shell.sh` | `shell/lines.sh` の 222 行（case・関数・local・return・shift・set --・`( )`・`{ }`・`{a,b}`・`~`・`${V/a/b}`・`${V:0:5}`・ヒアドキュメント・`sh script.sh`（タブで字下げした関数・`<<-` などのスクリプトのファイル）も。変数の展開・`$?`・値の分け直し・代入・シェルの変数と export・`$(...)`・`${…}` の形・`$((式))`・if・for・while・until・break・continue・test・`[`・複数の行・ファイル名の展開・注釈）を bash と比べる（1 行ずつ打つので、続きの行を読むところも試す）。timeout（終わらないアプリ、system() の中、外の timeout が入れ子をまとめて止める）、例外・Ctrl-C の `$?`（139・130）、timeout のシグナル（TERM を関数で受ける・無視して -k・-s KILL・--preserve-status）、組み込みのコマンドだけの while を Ctrl-C で止める、dmesg（起動の表示・サービス・例外・時刻の形） | QEMU（先に `make sdimage`） |
| `sh tools/test/openmp.sh` | `openmp/omptest.c`（parallel・for・reduction・schedule・private・firstprivate・critical・atomic・single・master・barrier・nowait・num_threads・if・入れ子・omp_lock）を GCC の -fopenmp と比べる。Linux の slimcc（+ os/libc/omp.c）でスレッド 1・2・3・既定、QEMU の Monocs | Linux と QEMU（先に `make sdimage`） |
| `sh tools/test/gpio.sh` | `gpio/gpiotest.c`（/usr/lib/gpio の機能・出力・値・まとめての読み書き・使えないピンを断る）と `pinctrl` の get・set・lev・funcs・-p。プルとエッジは実機で `nos.py push tools/test/gpio/gpiotest.c /tmp/gpiotest.c; nos.py cmd 'run -lgpio /tmp/gpiotest.c hw'`（GPIO5・6 を使う。何もつないでいないこと） | QEMU（先に `make sdimage`） |
| `sh tools/test/i2c.sh` | `i2c/i2ctest.c`（/usr/lib/i2c）と i2cdetect・i2cget・i2cset を、QEMU のバス 1 に EEPROM（at24c、0x50）と温度センサー（tmp105、0x48）をつないで試す（`QEMU_EXTRA` で qterm.py に -device を渡す）。QEMU はリピーテッドスタートを真似ない（止めて始め直す）ので、`i2c_write_read` の本当の確認は実機で。実機の何もつないでいないバス 1 は `run -li2c -lgpio /tmp/i2ctest.c empty`（応答がないこと・SCL の速さを GPIO3 の値で測る） | QEMU（先に `make sdimage`） |
| `sh tools/test/spi.sh` | `spi/spitest.c`（/usr/lib/spi）と `spi` コマンドを、QEMU の SPI0 に SPI フラッシュ（w25q32）をつないで試す（JEDEC ID。QEMU は CS を動かさないので、フラッシュに通じるのは起動ごとに最初の命令だけ。起動を 2 回に分ける）。実機は `run -lspi -lgpio /tmp/spitest.c hw`（何もつながない。コア 1 が SCLK・MOSI・CE0 の値を読み続け、モード 0〜3・CS の極性・速さを波形で確かめる） | QEMU（先に `make sdimage`） |
| `sh tools/test/softuart.sh` | `softuart/sutest.c`（/usr/lib/softuart）と `softuart` コマンドの使い方（引数の誤り、ブレーク、時間切れ、空いたコアがないとき）。QEMU は 2 つのコアの時間が合わないので、受けたものの正しさは見ない。実機は `run -lsoftuart -lgpio /tmp/sutest.c hw`（線なし。TX と RX を同じ GPIO5 にして、9600・38400・115200bps で 256 種類の値を送って受け、送る時間も確かめる） | QEMU（先に `make sdimage`） |
| `sh tools/test/pwm.sh` | `pwm/pwmtest.c`（/usr/lib/pwm）と `pwm` コマンドの引数・ピン・クロックマネージャーの設定（QEMU は PWM そのものを真似ていない。CPRMAN は真似ている）。実機は `run -lpwm -lgpio /tmp/pwmtest.c hw`（何もつながない。割り込みを止めてピンの値を読み続け、周波数・High の割合・サーボのパルス・極性・同じチャンネルの 2 本・duty 0 と 1 を測る） | QEMU（先に `make sdimage`） |
| `sh tools/test/debug.sh` | `run -d` のデバッガー: `debug/*.c` を `debug/*.cmd` のコマンド（標準入力）で動かし、出力を `debug/*.expect` と比べる（番地は 0xADDR に。break・run・next・step・finish・print・bt・up・list・tbreak・quit・落ちたとき・スレッドのブレークポイント）。端末から Ctrl-C（ループの中・usleep の中）。`UPDATE=1` で期待する出力を作り直す | QEMU（先に `make sdimage`。古いイメージだと kernel8.sym が合わず、落ちたときの表示が変わる） |
| `sh tools/test/pthread.sh` | `pthread/pthtest.c`（戻り値・mutex・条件変数・once・key・バリア・rwlock・時間切れ・detach など）と `pthread/oversub.c`（コアより多いスレッドが交代で動く）を Linux（gcc -pthread）と比べる。スレッドの exit(5)・例外 139 | QEMU（先に `make sdimage`） |
| `sh tools/test/svcguard.sh` | 止まる・落ちるサービスを、そのサービスだけ止めて、ほかのサービスは動き続けるか（`os/kernel/svc_run.c` の見張り。OS のロックを待つ・持つ間は止めない） | QEMU（先に `make sdimage`） |
| `sh tools/test/fault/run.sh` | 落ちたときの表示: 画面には原因と行だけ、レジスタの値は dmesg に。ほかのコアの仕事・サービスが落ちても、アプリの落ちた場所と取り違えない | QEMU（先に `make sdimage`） |
| `sh tools/test/runn/run.sh` | `run -n`（コンパイルだけ）: 動かないこと、オプション、終了の値、結果が `run` と同じキャッシュに残ること | QEMU（先に `make sdimage`） |
| `sh tools/test/ccheck/run.sh` | `cfix`（誤りを直す）・`optcheck`（最適化ありとなしの比べ）・`-fopt-info` が、決まった出力と同じか。Linux（GCC・slimcc）と Monocs。`UPDATE=1` で作り直す（中身は目で見て確かめる） | Linux と QEMU（先に `make sdimage`） |
| `sh tools/test/cstd/run.sh` | C の規格・POSIX の関数の抜けを埋めたもの（`<math.h>` の残り、`<fenv.h>`、`pthread_cleanup_push`、`pathconf`、ワイド文字の printf など）が Linux と同じか。丸めの向きと pthread のキーが次のアプリに残らないか | QEMU（先に `make sdimage`）、`hw` で実機 |
| `sh tools/test/c23/run.sh` | `<threads.h>`・`quick_exit`・C23 の数学関数・`<tgmath.h>`・`<stdbit.h>`・`pthread_cancel`・待っている recv・accept が `shutdown` で起きるか（Linux と比べる）。malloc の途中の取り消しでロックが残らないか（`async.c`） | QEMU（先に `make sdimage`）、`hw` で実機 |
| `sh tools/libc/test_math23.sh` | C23 の数学関数の正しさ（glibc と、128 ビット以上の計算。mpmath が要る） | Linux、約 20 秒 |
| `sh tools/test/sersize/run.sh` | シリアルの端末の大きさの変更が SIGWINCH と `ls` の幅に伝わるか。キーが混ざらないか | QEMU（先に `make sdimage`） |
| `sh tools/test/telnet/run.sh` | telnet の画面を別の telnet が引き継ぐ | QEMU（先に `make sdimage`） |
| `sh tools/test/jq/run.sh` | jq: 公式の試験 879 個と、コマンドとしての使い方が Linux の jq と同じか | QEMU（先に `make sdimage`）、`hw` で実機 |
| `sh tools/test/micropython/run.sh` | MicroPython の公式の試験 1,107 個が Linux 版と同じか（先に `LINUX=1 sh tools/port/micropython.sh`）。`extmod/machine_timer.py` は 10ms の精度を見るので、QEMU では時間の揺れでよく落ちる（2027-01-02 に前のカーネルと比べて同じ割合。実機の結果を見る） | QEMU（先に `make sdimage`。約 6 分）、`hw` で実機 |
| `sh tools/test/micropython/machine.sh` | MicroPython の machine（ピン・I2C・SPI・タイマー。実機では irq・PWM・UART・NeoPixel の波も） | QEMU、`hw` で実機（何もつながない） |
| `python3 tools/bench/run.py` | 速さをまとめて測り、前の版と比べる（`tools/bench/README.md`） | 実機 |
| `sh tools/test/basic/run.sh [hw]` | BASIC（`bin/basic`）: 文・関数・エラーの出力、インタプリタと C に直したものの一致、絵。説明書の例は `basic/doc_test.py` | Linux、`hw` で実機 |
| `sh tools/test/nx/run.sh [KERNEL\|hw]` | データの実行禁止と、機械語・定数の書き込み禁止。どこで例外になるかが Linux と同じか | QEMU（先に `make sdimage`）、`hw` で実機 |
| `sh tools/test/nestsh/run.sh` | 引数なしの `sh`（プログラムの中で開くシェル）: `exit`・Ctrl-D で戻る、Ctrl-C、終了の値、履歴 | QEMU（先に `make sdimage`） |
| `sh tools/test/ctrlc/run.sh` | アプリの終わりと重なった Ctrl-C が、消えずにシェルの行を止めるか | QEMU（先に `make sdimage`） |
| `NOS_HOST=… python3 tools/test/reconnect/run.py` | つなぎ直したとき、切れる前に打ちかけていた行が動かないか（ssh・telnet） | 実機 |
| `sh tools/test/sysret/run.sh` | `system()` の戻り値（WIFEXITED・WIFSIGNALED）を Linux と比べる | QEMU（先に `make sdimage`） |
| `sh tools/test/unix/run.sh` | 名前を付ける AF_UNIX のソケットを Linux と比べる | QEMU（先に `make sdimage`） |
| `sh tools/test/iconv/run.sh` | `iconv`（`-liconv`）を glibc と比べる | QEMU（先に `make sdimage`） |
| `sh tools/test/xzzst/run.sh` | `xz`・`zstd` と、`tar` の .tar.xz・.tar.zst を Linux と比べる | QEMU（先に `make sdimage`） |
| `sh tools/test/perfsvc/run.sh [KERNEL\|hw]` | `perf -s`: サービスの関数が名前付きで出るか | QEMU（先に `make sdimage`）、`hw` で実機 |
| `NOS_HOST=… sh tools/test/mdns/run.sh` | mDNS（`monocs.local`）: 名前・サービスの問い合わせ、名前での ssh | 実機と Pi 5 |
| `python3 tools/test/doom/play.py OUTDIR -- COMMAND…` | DOOM を端末のまねの中で遊び、絵の数・送る量を出す。Quake は `quake/play.py` | 実機か Linux |
| `NOS_HOST=… python3 tools/test/soak/fdsoak.py [分 [種]]` | fd を操作し続けて、固まらないか | 実機 |
| `sh tools/test/reclaim/run.sh` | 大きなコンパイルの後（途中でアプリが落ちても）、アプリが空きのほとんどを 1 回で確保できるか。大きな配列を持つプログラムが 1 回目で始まるか | QEMU（先に `make sdimage`） |
| `sh tools/test/reclaim/tight.sh` | コンパイルの途中でメモリが足りなくなったら、キャッシュを捨てて続けるか | QEMU（先に `make sdimage`） |
| `sh tools/test/blockcache/run.sh` | SD カードの読み出しのキャッシュ（`os/fs/diskio.c`・`writeback.c`・`blockcache.c`）を乱数の読み書きで。フォルダを行き来しても読み直さないか | Linux |
| `sh tools/test/memfile/run.sh` | メモリの中の一時ファイル（パイプ・`$(...)`・popen）。16MB を超えるもの、パイプの中のパイプ | QEMU（先に `make sdimage`） |
| `sh tools/test/negcache/run.sh` | VFS の「ないとわかっているパス」の覚えと、ファイルのキャッシュ（中身・日時）。作る・消す・ファイルやフォルダの名前を変えるを乱数で | QEMU（先に `make sdimage`） |
| `sh tools/test/waitprof/run.sh [KERNEL\|hw]` | `perf wait`: わかっている待ちが、正しい場所と長さで出るか。別のスレッドが pipe に書いたら main がすぐ起きるか | QEMU か実機 |
| `sh tools/test/ttyintr/run.sh` | 端末の read とシグナル（EINTR・SA_RESTART）、短い眠りだけを繰り返すプログラムへのシグナルが Linux と同じ | QEMU（先に `make sdimage`） |
| `sh tools/test/filelock/run.sh` | `fopen` したまま終わるアプリを繰り返しても・64 個より多く開いても、コアどうしがロックを待ち合って止まらないか（`os/kernel/lock.c`） | QEMU（先に `make sdimage`） |
| `sh tools/test/date/run.sh` | `date +書式` が GNU の date と同じか（`os/kernel/kcmd_date.c`） | QEMU（先に `make sdimage`） |
| `sh tools/test/leak/run.sh` | カーネル用のヒープが、同じ操作（コマンド・`make`・例外・`timeout`・入れ子・サービスの開始と停止など 23 項目）の繰り返しで増え続けないか。約 2 分 | QEMU（先に `make sdimage`） |
| `sh tools/test/epoll/run.sh` | `epoll/eptest.c`（epoll・timerfd、pipe・入れ子・EPOLLET・EPOLLONESHOT）を Linux と比べる。SO_REUSEPORT とソケットは実機で `epoll/net.sh` | QEMU（先に `make sdimage`） |
| `sh tools/test/dup/run.sh` | `dup/duptest.c`（dup・dup2・dup3・F_DUPFD、0〜2 の付け替え）を Linux と比べる。終わった後のシェルの出力が戻るか | QEMU（先に `make sdimage`） |
| `sh tools/test/sockpair/run.sh [KERNEL]` | `sockpair/sptest.c`（socketpair(AF_UNIX, SOCK_STREAM)、SCM_RIGHTS で fd を渡す、shutdown・poll・スレッドの間の 1.2MB）を Linux と比べる | QEMU（先に `make sdimage`） |
| `sh tools/test/curl/run.sh [KERNEL\|hw]` | 本物の curl（`/usr/bin/curl`・`-lcurl`）: QEMU は 127.0.0.1 の httpd で GET・HEAD・PUT・DELETE・`-w`・`-f`・file://・つながらない・名前が引けない・libcurl のアプリ（`curl/easy.c`）・mbedTLS の自己試験・zlib の example.c と minigzip.c、hw は https（TLS 1.2・1.3）・`-L`・証明書の誤りを断る・`-k`・`--compressed` | QEMU（先に `make sdimage`）・実機 |
| `sh tools/test/sshexec/run.sh` | ssh の exec（`ssh HOST コマンド`）の標準入力: 届く前は poll・select が 0、届いたら読める、終わりで EOF（`ssh HOST telescope` が止まった不具合の試験） | 実機（NOS_HOST） |
| `sh tools/tls/libtls_test.sh` | libtls の形の層（lib/tls/libtls.c）を Linux で: Gemini のサーバー、証明書のハッシュ、HTTPS の確かめ、誤った証明書を断る（手元の tlssrv.py）、クライアントの証明書（RSA・EC） | Linux（インターネット） |
| `sh tools/test/loopback/run.sh [KERNEL\|hw]` | `loopback/lotest.c`（127.0.0.1 の TCP・UDP、ECONNREFUSED、待たない connect）を Linux と比べる | QEMU か実機 |
| `sh tools/test/ipv6/run.sh [KERNEL\|hw]` | `ipv6/ip6test.c`（::1 の TCP・UDP・ping、IPv4 も受ける口、アドレスの文字列、getaddrinfo）を Linux と比べる。QEMU では ping・ip・ss・nc・host も。文字列だけは `sh tools/libc/test_inet6.sh`（Linux で glibc と） | QEMU か実機 |
| `sh tools/test/tls/run.sh [KERNEL\|hw]` | アプリの `_Thread_local` 変数（初期値・.tbss・スレッド・system() の子・ほかのファイルの extern）を Linux と比べる。サービスでは使えないこと | QEMU か実機 |
| `sh tools/test/extvar/run.sh [KERNEL\|hw]` | ほかのファイル・OS の変数と関数の番地（`run` と `cc -o`、ない弱い参照は 0）を Linux と比べる | QEMU か実機 |
| `sh tools/test/complex/run.sh [KERNEL\|hw]` | `_Complex`（演算・inf と NaN・変換・* / の結果の指紋・GCC との呼び合い・`<complex.h>`）を Linux と比べる | QEMU か実機 |
| `sh tools/test/tcpdump/run.sh [KERNEL]` | tcpdump・libpcap: 公式の試験 606 通りが Linux と同じ、`lo` から取る（-D・-c・-w・-r・Ctrl-C・`-lpcap` のプログラム） | QEMU |
| `sh tools/test/mdv/run.sh [KERNEL\|hw\|linux]` | マークダウンを読む `mdv`: 出した文字が Linux と Monocs で同じ、乱数の文書とキーで「送った画面」と「描き直した画面」が同じ（端末の代わり `mdv/screen.py`。画面を PNG に書ける）、手元の文書を全部読む | 約 1 分 |
| `sh tools/test/raylib/run.sh [quick\|monocs\|hw]` | `-lraylib`: 無改造の raylib と同じ絵か、乱数の絵が端末に正しく出るか（Sixel・▀・縮小・遅い端末。端末の代わり `raylib/term.py`）、キー・マウス・大きさの変更・終わり方（検査付き）。monocs・hw は Monocs で描いた絵が Linux と同じか | 約 1 分。QEMU・実機も |
| `sh tools/test/diskfull/run.sh [update]` | SD カードがいっぱいのとき、書けなかったことがプログラム・コマンドの終了の値と文でわかるか、元のファイルが残るか | QEMU |
| `sh tools/test/exitflush/run.sh [KERNEL]` | fclose しないで終わったときの FILE の書き出し、fflush(NULL)、書いている途中のファイルを読む・stat する（Linux と比べる） | QEMU |
| `tools/test/tcploss/gap.c` | TCP で流し続け、データの来なかった区間を測る（パケットを落とす所は、頭の注釈） | QEMU・実機 |
| `sudo python3 tools/test/wifi/tcpgap.py 口 アドレス 分 [回数]` | Wi-Fi で流している TCP（`STREAM=1 stall.py`）が止まった前後のパケットを、Pi 5 で取って出す | 実機と Pi 5 |
| `sh tools/test/event/run.sh` | libevent（`/usr/lib/event`）: `event/evtest.c` が Linux と同じ、evhttp のサーバーに Pi 5 から curl | 実機と Pi 5 |
| `NOS_HOST=… sh tools/test/power/run.sh soft\|pull N` | 書いている途中に電源を切る（`soft` はウォッチドッグ、`pull` は人がケーブルを抜く）。起動したら fsck.fat と中身で調べる | 実機 |
| `VBUS=1 NOS_HOST=192.168.7.2 sh tools/test/power/rststate.sh N 状態…` | SD カードを決まった状態（書き込みの途中・長く待たせている所など）にしてリセットし、次に起動するかを数える。起動しなければ、Pi 5 の USB の電源を入れ直す（`VBUS=1`）。書くのは空いている所だけ。状態は `rststate.c` の頭 |
| `sh tools/slimcc/appbench.sh [-p N] [-b NAME,...] [KERNEL...]` | slimcc の出すコードの速さ（アプリの実行中のサイクル）。`-p N` でコードの置き場所を N 通りにずらして min/max | 実機 |
| `sh tools/libc/test_fts.sh` | `<fts.h>`（os/libc/fts.c）を glibc と比べる（検査付き） | Linux |
| `sh tools/libc/test_regex.sh [wild] [回数 [種]]` | regcomp・regexec（os/libc の regcomp.c など）を、乱数のパターンと文字列で glibc と比べる（検査付き）。`wild` は何でもありの書き方で、違いの数を見るだけ（glibc の不具合が混ざる） | Linux |
| `sh tools/test/coreutils/run.sh [NAME…]` | /usr/bin のコマンド（bin/*.c）を Pi 5 の gcc でコンパイルし、GNU の本物（・iputils・procps・netcat-openbsd）と標準出力と終了の値を比べる（`cases/NAME.txt` の 1 行が 1 つ。`NAME.expect` があればそれと比べる: xxd） | Linux |
| `sh tools/test/coreutils/monocs.sh` | 同じ試験を QEMU の Monocs のシェルで動かして GNU と比べる（bash にしかない書き方・FAT と違う結果の行は飛ばす） | QEMU（先に `make sdimage`） |
| `sh tools/test/netapi.sh` | `netapi.c`: ソケット・getaddrinfo・inet_*・select・poll・alarm のうち、相手のいらないもの | 実機（QEMU は USB の機器がなくネットワークが動かない） |
| `python3 tools/test/sockets/run.py [WEB_HOST]` | Pi 5 を相手に: TCP の 1MB のエコー、待たない connect、断られる、UDP と時間切れ、DNS と HTTP、select のサーバーに 3 つ同時 | 実機と Pi 5 |

`verify.sh` は、最後の行が `verify: ok` なら通過。`verify: NG`（終了の値 1）なら、その前の行に失敗した所がある。
`cc-test` が `test/macro.c の .o が一致しない` で失敗することがある（`__TIME__` を使うので、2 回のコンパイルの
間に秒が変わると違う）。もう一度流して通れば問題ない。
コード生成を変えたときは `picolibc: CHANGED` になってよい（`libctest: IDENTICAL` で確かめる）。

## 端末の代わり（画面を再現する）

curses のアプリやシェルの行の編集のように、エスケープシーケンスで画面を書き直すものを確かめる。
出力を `vt.py`（小さな端末の再現: カーソルの移動、消去、折り返しの保留、全角、代わりの画面）に通して、
画面の文字を表示する。端末の大きさの問い合わせ（ESC [ 6 n）には、指定した大きさで答える。

| スクリプト | つなぎ方 |
|---|---|
| `qterm.py KERNEL IMAGE ROWS COLS STEP...` | QEMU を起動する |
| `hwterm.py ROWS COLS STEP...` | 実機の USB シリアル |
| `tnterm.py ROWS COLS STEP...` | 実機の telnet（`naws:行:桁` で大きさの変更も送れる。つないだ直後はプロンプトが出ないので、最初に `keys:\r`） |

`until` は、最後に `keys` を送り始めたところから探す（速い応答は送った直後に届くので。2026-11-14 に tnterm.py も qterm.py と同じにした）。
STEP: `wait:秒`、`keys:文字列`（`\x1b[A` などのエスケープ可）、`until:文字列:秒`（出るまで待ち、時間を表示）、
`screen:名前`（画面を表示）、`rawtail:バイト数`（送られたバイト列の最後）。

例（QEMU で mi を起動して画面を見る。/root/apps/mi を入れたイメージが要る）:

```sh
python3 tools/test/qterm.py build/kslim/kernel8.img build/sdcard.img 24 80 'until:/> :20' \
    'keys:mi /usr/share/samples/hello.c\r' 'until:ESC=Menu:120' 'screen:mi' 'keys:\x11'
```

注意: `vt.py` は確かめるための小さなものなので、本物の端末と違うことがある。表示がおかしいときは、
まず `rawtail` で送られたバイト列を見る（今までに 2 回、おかしかったのはスクリプトの方だった）。

## そのほか

| スクリプト | 内容 |
|---|---|
| `qdrive.py KERNEL IMAGE [TIMEOUT] -- CMD...` | QEMU にコマンドを順に送り、プロンプトを待つ（verify.sh が使う） |
| `telnet_check.py` | telnet の挨拶・コマンド・NAWS・Ctrl-C・200KB の表示（実機の /tmp に device/*.c が要る） |
| `echotest.py [MB]` | カーネルの TCP エコー（ポート 7）で速さと一致 |
| `appecho.py` | アプリの TCP（samples/tcp_echo.c）を作って動かし、 2MB を送り、Ctrl-C で止める |
| `device/*.c` | 実機で動かす小さなプログラム（端末の大きさ、無限ループ、200KB の表示） |
