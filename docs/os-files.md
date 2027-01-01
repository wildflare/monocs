# カーネル（os/）のどのファイルに何があるか

2026-12-24 の時点。直すところを探すときの地図です。仕組みの説明は `docs/manual/12-internals.md`、各ファイルの頭の注釈に
もう少し詳しい説明と出典があります。コンパイラ（cc/）の一覧は `docs/slimcc-codegen.md` の 0.1。

## 決まり

- .c は役割ごとに分け、1 つを 500 行くらいまでにする（いちばん長い malloc.c で約 550 行）。同じ部品の .c だけで使う宣言は
  `*_int.h` に置き、共有する名前には部品の名前を頭に付ける（`vfs_`・`tcp_`・`cache_` など）。
- .c を足すだけでビルドに入る（Makefile が os/ を探す。セルフホストの材料も同じ一覧から）。例外は、コンパイルの結果に効くもの:
  os/slimcc の flags.c・build.c・cache.c・cache.h・run_int.h（Makefile の `COMPILER_ID_SRCS`。足したらここにも足す。
  忘れると、古いキャッシュを使い続ける）。
- arch と board のほかは、周辺機器の番地・アセンブリを持たない（`tools/test/board_check.sh` が確かめる）。
- slimcc はファイルをまたいで展開しない。よく呼ぶ小さな関数は、ヘッダーの `static inline` にする。
- 関数を別のファイルに移すときは、`_DEFAULT_SOURCE` などの定義も一緒に（picolibc の宣言・定数が変わる）。
- 分けたファイルを Linux で直接コンパイルする試験がある: tools/picolibc（test_malloc.c・test_ldtoa.c・test_mbchar.c）、
  tools/libc（regex・inet6・fts・glob・wctype）、tools/test/power/crashsim、cc/test-a64/run.sh の 14。

## os/arch/aarch64（CPU）

| ファイル | 中身 |
|---|---|
| boot.S・vectors.S・sched_switch.S | 起動、例外の入口、スレッドの切り替え |
| exception.c・fault.c | 例外の振り分けと表示、アプリが止まった場所の記録 |
| app_fenv.c | `<fenv.h>` の、状態をまとめて扱う関数（picolibc のものは丸めの向きを入れていない） |
| mmu.c・tls.c | ページ表（恒等マップ）、コアごとの `_Thread_local` |
| pmu.c・perf.c | 性能カウンタと、シェルの perf（`perf wait` は os/kernel/waitprof.c） |
| debug.c・debug_brk・line・value・expr・cmd.c | デバッガー（run -d）: 止める・進める、BRK、番地と行、値の表示、式、コマンド |
| cpu.h・sysreg.h | CPU の小さな操作（ほかのフォルダはこれを使う） |

## os/board（基板）

| ファイル | 中身 |
|---|---|
| board.h | カーネルが基板に頼む関数の一覧 |
| rpi3/uart.c・uart_rx.c | UART の送信と設定、受信バッファと止めるキー（USB・telnet・ssh の入力もここに集まる） |
| rpi3/usb.c・usb_ep0・serial・eth.c | USB の機器側: 割り込み、制御転送、シリアル、イーサネット |
| rpi3/sdhost.c・sd_card.c | SD カード: 読み書き・やり直し・リセットの前の待ち、初期化と High Speed |
| rpi3/sdio.c | Wi-Fi のチップとの SDIO |
| rpi3/wifi.c・wifi_bus・chip・fw・scan・join.c | Wi-Fi のドライバ: 送り受け、バス、チップ、ファームウェア、スキャン、イベントと接続 |
| rpi3/wifi_auto.c・wifi_conf.c・wifi_cmd.c | 自動の接続、設定ファイル、wifi コマンド |
| rpi3/timer・irq・mailbox・led・rng・qpu.c | タイマー、割り込みの振り分け、ファームウェアへの頼み、LED、乱数、GPU |
| rpi3/cores.c・power.c・info.c・cmds.c | コアを起こす・知らせる、リセットとウォッチドッグ、温度など、clock などのコマンド |
| rpi3/bcm2837.h・mmio.h・pins.h・le.h | 番地の一覧、レジスタの読み書き、ピンの機能とプル、バイト列と 16・32 ビットの値 |

カーネルの外のドライバ（アプリと一緒にコンパイルする。`/usr/lib/名前`、`-l名前`）は `lib/`:

| フォルダ | 中身 |
|---|---|
| lib/gpio・i2c・spi・pwm・softuart | それぞれ 1 つの .c。名前で選ぶ関数（後ろの短い関数）が、番号の関数を呼ぶ。ピンの名前と番号の表は gpio だけが持つ |
| lib/qpu | qpu.c（メモリ・キャッシュ・実行）、qpu_asm.c・qpu_asm_opnd.c（アセンブラ。cc/ のコンパイラも同じものを使う） |

## os/kernel

| ファイル | 中身 |
|---|---|
| main.c・kshell.c | 起動の順番、起動の最後（サービス・sh）・`system()`・非常用のシェル |
| app.c・apptls.c | アプリの実行と戻り（終わり・例外・Ctrl-C・入れ子）、アプリの `_Thread_local` |
| smp.c・sched.c・lock.c・spin.h | コア 1〜3 の仕事、コアより多いスレッドの交代、ロック |
| svc.c・svc_run.c | サービス: 始める・止める・一覧、コア 3 で回す側と見張り |
| contap.c・termtrack.c・term.c・rexec.c・ttydev.c | telnet・ssh へのコンソールの写し、端末のモードとマウスの覚え、画面の大きさ（シリアルの端末にときどき聞く）、ssh のコマンド、端末の相手（コンソールか `ssh -t`） |
| kcmd.c・kcmd_run・sys・boot・app・date.c | カーネルのコマンドの表と中身、sh を支える関数 |
| waitprof.c | `perf wait`: 待っていた時間を場所ごとに集めて出す |
| klog.c・klog_file.c・watchdog.c・tryboot.c | 記録（dmesg）、ウォッチドッグと固まりの調べ、試しの起動 |
| memory.c・reclaim.c・execmem.c・clock.c・sysstat.c・ksym.c・version.c | ヒープの領域、足りないときにキャッシュを捨てて縮める、使っていないところの無効、プログラムの機械語・定数・変数の置き場所（書けない・実行できる塊、前後が無効な変数）、日時、top の数字、カーネルの関数名、版 |

## os/fs

| ファイル | 中身 |
|---|---|
| vfs.c | open・read・write など POSIX の入口とロック |
| vfs_fd.c・vfs_console.c | fd の表と dup・fcntl、0〜2 の付け替え（アプリの dup2・sh のリダイレクト） |
| vfs_open.c・vfs_file.c | 開く・閉じる、読む・書く・切り詰める、ほかの fd で書いたものを見せる |
| vfs_path.c・vfs_attr.c | stat・削除・名前の変更・フォルダ、日時・属性・空きの量 |
| memfile.c | メモリの中の一時ファイル /dev/tmp/名前（パイプ・$(...)・popen）。16MB から先は SD カードに |
| vfs_sync.c | fsync・sync、fsck.fat の独り占め |
| fcache.c | ファイルのキャッシュ、ないパスの覚え。書き換えを、コンパイルのキャッシュ（os/slimcc/cache_dep.c）にも知らせる |
| diskio.c・writeback.c | 先読みとセクタのキャッシュ、書き込みのまとめ（電源が切れても壊れない順番。表は 2 つで、書き出しはサービスのコア） |
| blockcache.c | 大きなファイルの、読んだ所のキャッシュ（32MB まで） |

## os/net

| ファイル | 中身 |
|---|---|
| net.c・net_wifi.c | lwIP と USB・Wi-Fi の口のつなぎ |
| net_lock.c | lwIP のロックと折り返し（127.0.0.1） |
| net_ip6・dns・mdns・info.c | IPv6 と外からの守り、DNS のサーバー、NAME.local、一覧 |
| tcp_api.c・tcp_info.c・tcp_loss.c | TCP の API、様子を調べる、落ちたパケットの早めの送り直し（続けて落ちた分・ひとまとまりの終わり） |
| udp_api・icmp_api・dns_api.c | UDP、ping、名前を引く |
| capture.c・wbtrace.c | tcpdump のためのパケットの写し、SD カードの書き出しの記録 |

## os/libc

| ファイル | 中身 |
|---|---|
| syscalls.c・console.c | picolibc が求める関数、stdin・stdout・stderr と向け先 |
| malloc.c・malloc_app.c・memstream.c・fclose.c | 確保と解放（TLSF）、アプリ用のヒープの始めと終わり・統計、open_memstream、書けなかったことを返す fclose |
| posix.c・posix_file・proc・time.c・env.c・popen.c・applocale.c | POSIX の補い: アプリごとの状態と getopt、ファイル、プロセス、時刻、環境変数、popen、ロケール |
| signal.c・termios.c・termcap.c | シグナル、端末の設定と行の入力、termcap |
| pthread.c・pthread_wait・sync・rwlock・sched.c・semaphore.c・threads.c | スレッド（取り消しは pthread.c）、セマフォ、C11 の `<threads.h>` |
| math23.c・math23_type.h | C23 で増えた数学関数（math23_type.h を float・double・long double で 3 回読む） |
| omp.c・omp_target.c | OpenMP、GPU に渡すループ |
| socket.c・sockio・sockopt・sockpoll・sockaddr.c | ソケット: 作る・つなぐ、送る・受ける、オプション、select などへの答え、アドレス |
| pipe.c・pipesock.c・unixsock.c | pipe、socketpair、名前を付けた AF_UNIX |
| select.c・epoll.c・timerfd.c | select・poll、epoll、timerfd |
| netdb.c・inet.c・inet6.c・protodb.c・ifreq.c | 名前からアドレス、アドレスの文字列、サービスとプロトコルの名前、口の ioctl |
| ldtoa.c・strtold.c・decimal.c | printf の小数、strtod など、その計算 |
| regcomp・regparse・regexec.c・glob・fts・ftw.c・dirent.c | 正規表現、フォルダをたどる |
| mbchar・wctype・wcwidth・wstdio.c | UTF-8 とワイド文字 |
| mman.c・linuxextra.c | mmap、getrandom・syslog などの小さな関数 |

## os/slimcc

| ファイル | 中身 |
|---|---|
| run.c・watch.c・ccload.c | プログラムを動かす、run -w、動いているプログラムへの読み込み（BASIC が使う） |
| sources.c・plan.c・flags.c | ファイルを集める、Makefile の計画を読む、オプション |
| build.c・exefile.c・imgcache.c | コンパイルとリンク、実行ファイル、つないだ結果の覚え |
| cache.c・cache_dep.c・cache_clear.c | コンパイルのキャッシュ: 使う・保存する、読んだファイルのハッシュ、消す |
| cmd.c・report.c・faultprint.c | cc・ld のコマンド、cc --report、止まったアプリの表示 |

## os/api

`api.def` が、アプリから呼べる関数の表です。`include/` はアプリ用のヘッダー（SD カードの `/usr/include` に入る）。
