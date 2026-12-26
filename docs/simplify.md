# カーネルを小さく・簡単にする（候補の一覧）

2026-12-15 にユーザーの「とにかくカーネルをシンプルにすることでもっと柔軟にしたい」「複雑さもなるべくなくしたい」から作った一覧。**まだ何も変えていない**。ユーザーに見てもらい、6 章の「決めること」を相談してから、1 つずつ進める。

## 1. 目的

- **柔軟にする**: カーネルの外（SD カードのソース）に出したものは、実機の上で直してすぐ試せる（カーネルの作り直し・再起動・壊す危なさがない）。要らない人は消せる。ほかのハードウェアに移すときに直す量も減る（第一条件）。
- **複雑さを減らす**: 外に出すだけでは複雑さは減らない（ソースの場所が変わるだけ）。減らすには、**同じことをする道が 2 つあるところを 1 つにする**、**役目を終えたもの・使っていないものを消す**。

## 2. 方針（案）

**カーネルに残すのは「電源を入れて、C をソースからコンパイルして動かすのに要る最小限」と、起動に要るドライバだけ。**
ほかは SD カードにソースのまま置き、ほかのコマンドと同じに扱う（/usr/bin・/usr/lib・/usr/sbin）。今の「全部ソースのまま」と「仕組みはカーネル、サービスはプログラム」の延長。

- カーネルに残るもの: 起動・例外・メモリ・MMU・割り込み・タイマー・マルチコア・TLS・アプリの文脈・サービスの仕組み・VFS と FatFs・起動に要るドライバ（UART・USB・SD・メールボックス・LED）・ネットワーク（lwIP・Wi-Fi。例外として決めてある）・コンパイラとリンカ・OS の関数の表・C ライブラリの土台（picolibc とそのつなぎ）・非常用の小さなシェル（5 の後）。
- 外に出したものに要る、カーネルの情報を返す関数は、第一条件に合わせてハードウェアに縛られない形で足す（縛られるものは「約束の外」と書く）。

## 3. 今の大きさ（2026-12-15）

- カーネル: 標準（slimcc 版）1,938,252 バイト、GCC 版 1,666,096 バイト。
- 部品ごと（slimcc 版の .o の .text + .data）: コンパイラ（cc/）744KB、os/libc 184KB、os/slimcc 120KB、os/shell 113KB、lwIP 99KB、os/drivers 70KB、os/kernel 66KB、rt 41KB、os/api 36KB、os/fs 32KB、os/curses 23KB、FatFs 21KB、os/net 18KB。ほかに picolibc。
- 自作のソースの行数（os/）: 約 5 万行。os/libc 15,400、os/slimcc 7,700、os/shell 7,200、os/drivers 6,900、os/kernel 6,600、os/fs 3,300、os/net 1,800、os/curses 1,600。
- 組み込みのコマンド（shell.c）: run make svc cache cd pwd write sync help history which export env unset set sh source test true false timeout local return shift break continue exit logout mem clock usb wifi date uptime dmesg perf watchdog wbtrace reboot poweroff halt baud recv tryboot sbtest qputest sdtest cc ld sandbox cweb。

### 3.1 進み具合（1 つ終わるごとに足す）

| 段 | 日付 | 標準のカーネル | GCC 版 | 中身 |
|---|---|---|---|---|
| 始める前 | 2026-12-15 | 1,938,252 | 1,666,096（作り直すと 1,682,032） | — |
| ① B6 | 2026-12-15 | 同じ | 同じ | 試験の道具だけ（verify.sh・hwcheck は標準だけ、GCC=1 で GCC 版も。libctest は tools/picolibc/libctest.expect と比べる） |
| ② B8・C1・C5 | 2026-12-15 | 1,929,356 | 1,674,800 | `wifi offload`・`wifi irq`・`wifi perf`（と SDIO の時間の計測）、Wi-Fi の受信の途切れの記録（diag）、要因のない割り込みの調べ、`wifi events` の調べの行、遅い起動の記録のコアの番地の集め（stall_*。遅い起動の 1 行の記録は残す）、sshd の入力の記録、`baud` を消した（418 行減）。`wbtrace` は、残すと決めた書き出しの順番（4.D）を実機で確かめる道具（tools/test/power/run.sh）なので残した |
| ③ B2 | 2026-12-15 | 1,915,660 | 1,646,960 | SD カードは SDHOST だけ。予備の EMMC のドライバ（sd_emmc.c）、それで SDHOST を試す `sdtest`（sd_test.c）、選ぶ部品（sd.c・sd_backend.h）、SDHOST の試験用の口（直しを外す・数）を消した（約 1,000 行減）。SDHOST の関数を sd_init・sd_read などの名前に。SDHOST のドライバを直すときは、git の履歴の sd_emmc.c・sd_test.c を戻して確かめる |
| ④ C4 | 2026-12-15 | 1,894,476 | 1,630,960 | サンドボックスと C の Web を消した: EL0 で動かす仕組み（例外の入口の EL0 の出入り・MMU の EL0 の形・sandbox.c）、`sandbox`・`cweb`・`sbtest`、/usr/lib/sandbox、samples/cweb、httpd の公開のフォルダ /root/share。カーネルの SHA-256（`monocs_sha256`）は使うのが /usr/bin/sha256sum だけになったので、その中に移した。`cc --report` は残した（⑤ で /usr/bin へ）。docs/sandbox.md・cweb.md は「消した」と書いて残した |
| ⑤ A1 の一部 | 2026-12-15 | 1,891,340 | 1,629,296 | `qputest` と、カーネルの中の QPU の試しのプログラム（命令を手で組み立てる部分）を消した。QPU は samples と OpenMP の target の試験で確かめる |
| ⑤ A1 の残り | 2026-12-15 | — | — | 決めた（ユーザーと合意）: `mem`・`clock`・`usb`・`wifi`・`perf`・`cache`・`cc --report`・`wbtrace` はカーネルに残す。外に出すには中の様子を渡す関数が要り、中身が Zero 2 W そのもの（SDHOST・メールボックス・DWC2・Wi-Fi のチップ・A53 の PMU）なので、約束の関数にすると第一条件に反する。約束の外にしても表示が動くだけでカーネルは小さくならず、関数が増えて複雑になる。cc --report は外に出すとアプリ用の定義を二重に持ち、ライブラリの中の関数が漏れる |
| ⑥ A2 | 2026-12-15 | 1,862,924 | 1,601,456 | make を /usr/bin/make に出した（Makefile の読み方 1,984 行と make のコマンド）。make は結果と読んだもの（中身のハッシュ・あるか・フォルダの名前の並び・環境変数）を .monocs-plan に書き、カーネル（os/slimcc/plan.c、約 250 行）は読むだけ。読んだものが変わっていたら、シェルが動かす前に `make --plan DIR` で書き直させる。make のコンパイルは `run -n` |
| ⑥ A3 | 2026-12-15 | — | — | 決めた（ユーザーと合意）: デバッガー `run -d` はカーネルに残す。外に出すには、例外のフック・行と変数の表・レジスタ・raw のキーを渡す関数が 10 個ほど要り、どれも AArch64 そのもので約束にできない（⑤ と同じ理由） |
| ⑦ A5 | 2026-12-15 | — | — | 見送った（ユーザーと合意）: Linux のプログラムは epoll・glob・termcap などを `-l` なしで使うので、外に出すには「いつも読む」か「足りない名前でライブラリを探す」仕組みをカーネルに足す必要があり、減る約 2,500 行に比べて得るものが小さい。glob（シェル）とワイド文字の表（表示の幅）はどのみちカーネルに残る |
| ⑧ B1・A4 | 2026-12-15 | 1,836,748 | 1,578,992 | curses を本物の ncurses に 1 本化した: Monocs の小さな curses（os/curses 1,609 行）、関数表の curses、/usr/include の curses.h・ncurses.h を消した。curses は Linux と同じく `-lncursesw`（付け忘れると案内が出る）。less・top はフォルダのアプリにして `-lncursesw`、curses のアプリに `setlocale(LC_ALL, "")`（本物の ncurses は付けないと UTF-8 を出さない。Linux と同じ）。アプリの終わり・落ちたときの後片付けは、端末のモードの記録（contap.c）でアプリが始まったときのモードに戻す（term_modes_restore）。測った（実機）: 2 回目からの起動は同じ（小さな curses 7〜8ms、ncurses 9ms）、ncurses の初めの 1 回は 12.2 秒（162 ファイル。コンパイラが変わるたび） |
| ⑨-1 | 2026-12-15 | 1,837,836 | 1,580,080 | カーネルのコマンド（run・cc・svc・cache・mem・clock・usb・wifi・date・uptime・dmesg・perf・watchdog・wbtrace・reboot・poweroff・recv・tryboot・sync）と PATH の探し方を os/shell/shell.c から os/kernel/kcmd.c に移した（表 kcmd_table。シェルは名前で引く）。動きは変えていない（表が 2 つになった分だけ少し大きい） |
| ⑨-2 | 2026-12-15 | 1,839,692 | 1,581,680 | シェルを外に出す準備: アプリの文脈に「シェル」の印（os/kernel/app.c の app_user_running。シェルが動かすプログラムを前の外側のアプリと同じに扱う: つないだ結果の覚え・perf・Wi-Fi の受信・/.status・top）、malloc の外側の段（シェルの子はカーネル用の空きも使える。試験 test_malloc.c にシェルの場合）、シェルのための関数 monocs_shell.h（monocs_kcmd・monocs_run・monocs_shell_wait_input・monocs_interrupt_count・monocs_timeout_push/pop・monocs_shell_set_status・monocs_console_logout）。ssh の exec を /usr/bin/sh -c で動かす kcmd_rexec_poll（まだ使っていない）。ついでに直した前からの不具合: 入れ子の子のアプリが終わると、外側のアプリがカーネル用から取ったもの（F_APP）まで解放していた |
| ⑨-3・4 | 2026-12-17 | 1,769,228 | 1,520,944 | シェルを /usr/bin/sh（bin/sh。sh.c 4,800 行・lineedit.c）に出し、カーネルのシェル（os/shell/shell.c・lineedit.c、約 5,100 行）を消した。カーネルに残したもの（os/kernel/kshell.c、約 280 行）: 起動の最後（/tmp・時刻・サービス・/autorun.c）と sh を動かし続けること、非常用のシェル（rescue>）、system()・popen（sh -c）、1 行の読み込み（run -・(mdb)）。ssh の exec は sh -c（kcmd_rexec_poll）、make --plan はカーネルが直接（kcmd_plan_refresh）、perf CMD はシェルなしで（kshell_run_argv）。sh のリダイレクトは dup2（そのときに見つけた不具合: dup2 で 0 を付け替えても、カーネルの stdin の先読みの残りを次のファイルで読んでいた → 捨てる）。/root/.profile はサービスの後に動くようになった。QEMU の試験はすべて通る（shell 165 行・timeout・coreutils 389・curl・linuxapi など、verify 全部一致） |
| ⑨-5 | 2026-12-17 | 1,770,636 | 1,522,288 | 実機の互換の試験で見つけた: sh がリダイレクトの控えに dup を、行の編集に /dev/tty を使い、動かすプログラムの open の番号が 3 からでなかった（Linux ではシェルの fd は子に見えない）。0〜2 の向け先を番号を使わずに控える monocs_fd_hold・put（put しないで終わった持ち主の分はカーネルが返す）、0〜2 に直接開く monocs_fd_open、/dev/tty は入力を待つ間は閉じる。`prog > file` も Linux と同じく 3 から。実機で compat_dev.sh がすべて通り、再起動から ssh まで 19 秒、ssh のコマンドの往復 約 0.19 秒、2 回目からの ls 2ms・mi 6ms・lua 3ms、primes 44ms（前と同じ） |
| ⑩ | 2026-12-22 | 1,965,372 | 1,707,400 | 全体の見直し（ユーザーの依頼）: 使われていない関数・重複の整理、カーネル用のヒープのリークの直し（環境変数）、長いファイル 12 個を役割ごとに分割（vfs.c 2,390 行など。中だけの宣言は `*_int.h`）、長い関数の整理。大きさの差の多くは、⑨-5 の後に足した機能（iconv・IPv6・mDNS・TLS のサービスなど） |
| ⑪ | 2026-12-26 | 1,999,628 | 1,782,216 | iconv（表が約 77KB）をカーネルから /usr/lib/iconv（-liconv）に出した。2,078,668 → 1,999,628 バイト。使っているプログラムはなかった |

## 4. 候補

各候補の「失う」は、変えた後にできなくなること・遅くなること。行数はおおよそ。

### 4.A 外に出す（柔軟にする）

| # | 候補 | 行数 | 行き先 | 得る | 失う・気をつけること |
|---|---|---|---|---|---|
| A1 | 診断・試験の組み込みのコマンド: `sdtest`（sd_test.c 388）、`sbtest`、`qputest`、`wbtrace`（wbtrace.c 122）、`perf`（perf.c 375）、`wifi`（wifi_cmd.c 380）、`mem`・`clock`・`usb`・`uptime`・`cache` | 約 1,500 | /usr/bin | 直しやすい。カーネルから試験の道がなくなる | 情報を返す関数を足す。`sdtest` はカーネルの中でロックを持って SD カードを直接読み書きするので、外に出すと「アプリから SD カードを直接触る」関数が要る（今の `monocs_disk_read` などの延長）。perf は PMU の割り込みとつながっているので、カーネルに口が残る |
| A2 | make（makefile.c 1,984） | 約 2,000 | /usr/bin/make | Makefile の読み方を実機で直せる | シェルの `make`・`run DIR`・`./prog`・svc が Makefile を読むので、カーネルはプログラムの決め方を「make に聞く」形になる。起動の道に make のコンパイルが入らないよう、キャッシュの効き方を確かめる |
| A3 | デバッガー `run -d`（debug.c 1,897） | 約 1,900 | /usr/bin（`run -d` は残す） | 大きな部品がカーネルから出る | カーネルに「BRK で止める・レジスタとメモリを読む・続ける」の口を残す（exception.c のフック）。外のプログラムがアプリを止めて調べる形は、今の Monocs にない新しい形（設計が要る） |
| A4 | Monocs の小さな curses（curses.c 1,609） | 約 1,600 | /usr/lib/curses（`-lcurses` なしでも読む） | — | 今はカーネルの中にあり、コンパイルなしで使えるので速い。外に出すと、curses を使うアプリの初めの 1 回にコンパイルが入る。system() の入れ子の控え（curses_push）とつながっている。B1 と一緒に考える |
| A5 | os/libc の大きな部品: OpenMP（omp.c 694）・epoll と timerfd（589）・glob（395）・termcap（258 と表）・ワイド文字の入出力と分類（表 3,800 行・約 32KB） | 約 2,500 + 表 | /usr/lib | アプリが使うときだけ入る | Linux のプログラムは `-l` を付けずに使う（glob・epoll・termcap は libc の一部）ので、「いつも読むライブラリ」の仕組みが要る。カーネルの中でも使うもの（glob はシェル、wctype は表示の幅）は残る。OpenMP はコンパイラ（`-fopenmp`）とつながる |
| A6 | サンドボックスと C の Web（sandbox.c 323、sandbox_cmd・fetch・cweb_cmd・report 862） | 約 1,200 | /usr/bin（EL0 に入る口はカーネル） | — | EL0 に入る・システムコールを受けるところはカーネルに残る。C 4 で「止める」とどちらにするか決める |
| A7 | シェルそのもの（shell.c 5,640・lineedit.c 731） | 約 6,400 | /usr/bin/sh | いちばん大きな部品が出る。シェルを実機で直せる | いちばん大きな仕事。system()・popen・rexec（ssh の exec）・サービスの起動・`/root/.profile` がシェルを呼ぶ。起動のたびにシェルの読み込みが入る（キャッシュから。速さを測る）。壊したときのため、カーネルに非常用の小さなシェル（1 行を読んで動かすだけ）を残す |

### 4.B 2 つの道を 1 つにする（複雑さを減らす）

| # | 候補 | 今 | 1 つにする案 | 失う・気をつけること |
|---|---|---|---|---|
| B1 | curses | Monocs の小さな curses と、本物の ncurses（/usr/lib/ncursesw） | どちらかに寄せる | ncurses に寄せると、curses のアプリの初めの 1 回に約 160 ファイルのコンパイル、つなぐ時間も増える（測ってから）。Monocs の curses に寄せると、nano・Telescope が動かない |
| B2 | SD カードのドライバ | SDHOST と、失敗したときの EMMC（sd_emmc.c 441）、試験 sd_test.c 388 | SDHOST だけ | SDHOST が初期化に失敗したときの逃げ道がなくなる（2026-11-13 から失敗は一度もない）。EMMC のドライバを使う SDIO（Wi-Fi）の部分は残る |
| B3 | ハードウェアの関数 | 番号の関数（Zero 2 W 用。gpio_mode など）と、名前で選ぶ関数 | 名前の関数だけ | 第一条件で「いつか外す。2 台目で整理する」と決めてある。サンプル・入門は名前の形。/usr/bin の pinctrl・gpio・i2cdetect などは番号を使うので、名前の形に直す |
| B4 | プログラムの動かし方 | ソースのまま（run・名前・キャッシュ）と、実行ファイル（cc -o・./prog・MONOCSX） | 方針はソースのまま（2026-11-19）。実行ファイルを残すか | 実行ファイルを消すと、`cc -o`・`./prog` が使えない（Linux と違う）。残すなら今のまま |
| B5 | キャッシュの段 | コンパイルのキャッシュ（SD カード）、つないだ結果の覚え（メモリ 64MB）、ソースのハッシュの覚え、FAT の日時による確かめ | 段を減らせるか測る → **測った（2026-12-17）。どの段も効いているので残す**（8 章） | どれも速さのために足したもの（vim の起動 5.9 → 0.4 秒など）。減らすと遅くなりうる。測って、効いていない段だけ外す |
| B6 | カーネルの作り方 | slimcc 版（標準）と GCC 版（比べる用）。verify.sh・hwcheck は両方を作って試す | 毎回の試験は slimcc 版だけ。GCC 版は `make kernel-gcc` で必要なときだけ | ソースは変わらない（Makefile と試験の道具だけ）。GCC だけで出る不具合（警告・未定義動作）に気づきにくくなる |
| B7 | nos.py の送り方 | シリアル（recv）・HTTP（PUT）・ssh（sftp）の 3 通り（723 行） | **しない**（2026-12-15、ユーザー: Wi-Fi だけで使うわけではないので今までどおり） | — |
| B8 | Wi-Fi の受信 | コア 0 の割り込みと、アプリの間はコア 3（`wifi offload on|off`、`wifi irq on|off`） | 比べる用の切り替えを外す | 比べられなくなる（調べるときは足し直す） |

### 4.C 消す・止める（役目を終えたもの）

| # | 候補 | 行数 | 理由 | 失う |
|---|---|---|---|---|
| C1 | 調べるために足した記録: `wifi perf`・`wifi events` の数・遅い起動の記録（MONOCS_SLOW_MS とコアの番地の記録）・`wbtrace`・sshd の入力の記録（-DSSHD_INPUT_TRACE） | 数百 | 調べ終わったもの | 同じことが起きたときに調べ直す道具（git の履歴には残る） |
| C2 | つなぎ直しの手当て（contap.c のモードの送り直し・「1 行少ない大きさ」） | 約 200 | 無理をしている仕組み（docs/panes.md） | つなぎ直したときに mi・fd・Telescope の画面が戻らない、マウス・キーがおかしくなる（2026-12-14 に直したもの）。画面の分割を保留にしたので、**今は残す**のがおすすめ |
| C3 | GPU（QPU）とOpenMP の target | qpu.c 268、cc/omp_qpu.inc | 使う場面が決まっていない | `-lqpu` と `#pragma omp target` の GPU。コンパイラの omp_qpu.inc も大きい |
| C4 | サンドボックスと C の Web（A6） | 約 1,200 + EL0 の道 | 「単一の特権」の例外。使っていなければ | `sandbox`・`cweb` |
| C5 | `baud`（UART の速さの変更） | 小 | UART はつながず、ssh で使っている | UART の速さを変える |

### 4.D 残すもの（減らせない・減らさない）

- **コンパイラの今までのコード生成**（中間表現を通らない関数用。long double・`run -g`）: 中間表現で long double を扱うのは見送ったので、残る。
- **ディスクの書き出しの順番**（diskio.c）: 電源を急に切っても FAT を壊さないためのもので、複雑でも要る。
- **tryboot とウォッチドッグ**: Wi-Fi だけで開発するときに、起動しないカーネルから戻るため。
- **サービスの見張り**（svc.c）: 止まったサービスで ssh に入れなくなるのを防ぐ。
- **Wi-Fi のドライバ**（例外としてカーネルに置くと決めてある）。

## 5. 進め方と確かめ方

- 小さく 1 つずつ。1 つ終わるごとに: make cc-test（コンパイラに触れたとき）、verify.sh（セルフホストの一致）、shell.sh・linuxapi.sh などの QEMU の試験、実機の compat_dev.sh。
- 速さ: 起動（電源を入れてからシェルが出るまで、ssh が使えるまで）、`run /usr/share/samples/primes.c`・`primes_mc.c`、ssh の 1 行の往復、外に出したものの初めの 1 回と 2 回目。前のカーネルと交互に測る。
- 外に出したものは、`tools/mkimg.sh`・`tools/update_bin.sh` で SD カードに入れ、手引き（docs/programming-guide.md）・マニュアル（docs/manual/）も直す。
- カーネルの大きさと os/ の行数を、1 つ終わるごとに記録する（この文書の 3 章に足す）。

おすすめの順（危なさの小さい順）: B6・B8・C1（試験の道具と調べた跡）→ B2（SD の EMMC の道）→ A1（診断のコマンド）→ C4（サンドボックスと C の Web を削除）→ A2・A3 → A5 → B1・A4 → A7（シェル）。

## 6. 決めること（ユーザーと）

1. （決めた、2026-12-15）2 章の方針（Claude のおすすめ）でよい。
2. （決めた、2026-12-15）C5（baud）は消す。UART のドライバと起動のときの 3Mbps（`UART_BAUD`）は残るので、非常用の UART（`picocom -b 3000000 /dev/ttyAMA0`・`nos.py --uart`・recv）は今と同じに使える。できなくなるのは動いている途中で速さを変えることだけ（要るときは `UART_BAUD` を変えたカーネルを作る）。
   - **この作業ではコンパイラ（cc/）は変えない**（2026-12-15、ユーザー「カーネルのカーネル機能をシンプルに柔軟にしたいけど、コンパイラは今までのままでいいかも。コンパイラのシンプル化はまた別なときで」）。そのため C3（GPU と OpenMP の target）は今のまま残す（コンパイラの GPU のコード生成 cc/omp_qpu.inc・qpu_asm.c と、それが使うカーネルの qpu.c・os/libc/omp.c の target の部分）。コンパイラのシンプル化は、別のときに改めて考える。
   - C4（サンドボックスと C の Web）は**削除する**（2026-12-15、ユーザー。一度「将来のために残したい」で A6 の形（コマンドだけ外へ）を考えたが、EL0 の 2 つ目の道がカーネルに残るので、削除にした）。消すもの: カーネルの EL0 の部分（例外の入口の EL0、MMU の EL0 の許可、os/kernel/sandbox.c、`sbtest`）、`sandbox`・`cweb` のコマンドと取ってくる部分（os/slimcc/sandbox_cmd.c・sandbox_fetch.c・cweb_cmd.c）、lib/sandbox（/usr/lib/sandbox）、samples/cweb、httpd の公開のフォルダ /root/share、マニュアル・手引きの説明。残すもの: `cc --report`（/usr/bin に出す。A1 と一緒に）、docs/sandbox.md・docs/cweb.md（頭に「削除した。作り直すときの設計として残す」と書く）。得るもの: カーネルが「単一の特権」に戻り、例外の入口が簡単になる。約 1,200 行減る。curses が本当に 1 つになる（B1）。
   - B（2 つの道を 1 つに）は 2026-12-15 にユーザーと決めた（ユーザー「1 つにする案でいいと思う」の後、Claude の考えで分けた）:
     - **する**: B1（ncurses に 1 本化。速さを測ってから。下の 3）、B2（SD カードは SDHOST だけ。SDHOST で動かないカードでは起動できなくなるが、2026-11-13 から失敗は一度もない）、B6（毎回の試験は slimcc 版だけ。リリースの前には GCC 版も作る）、B8（Wi-Fi の受信の切り替えを外す）。
     - **測ってから**: B5（キャッシュの段。どれも測って効いたので入れたもの。効いていない段が見つかったときだけ外す）。
     - **しない**: B3（番号のハードウェアの関数。SPI・softuart に名前の形がなく、pinctrl・gpio readall は Linux の道具に合わせて番号で書くもの。第一条件の決まりどおり 2 台目のハードウェアで整理する。今は手引きで番号の形を目立たなくするだけ）、B4（実行ファイル。`cc -o`・`./prog` は Linux と同じ使い方で、Linux のプログラムの Makefile・configure も前提にしている。部分は小さい）、B7（nos.py の送り方）。
3. B1・A4（curses）: **本物の ncurses に 1 本化する方向**（2026-12-15、ユーザー「1 がいいかも」。まだ決定ではない）。小さな curses（os/curses、1,609 行）を消し、`#include <curses.h>` はいつも /usr/lib/ncursesw を使う。決める前に測る: ncurses を使うアプリの初めの 1 回（約 160 ファイルのコンパイル）、2 回目からの起動、`less`・`top` の起動（今の小さな curses と比べる）。C の Web（C4）は削除するので、サンドボックスのための小さな curses も要らない（上の 2）。
   - 小さな curses を今使っているもの: /usr/bin の less・top、samples/curses_demo.c、samples/tutorial/catch.c（入門 9 章）、samples/cweb/ のページ（サンドボックスの中で os/curses/curses.c をコンパイル）、`-lncursesw` なしで curses.h を読むアプリ。mi・fd は Makefile に `-lncursesw` があるので、今は本物の ncurses のはず（実機で確かめていない）。
   - カーネルの中でつながっているところ: system() の入れ子の控え（curses_push・pop）、アプリの終わりの後片付け（curses_app_exit・curses_emergency_restore）、つなぎ直しの描き直し（redraw_gen）。ncurses のアプリの後片付けは、今は termios の戻しと端末のモードの戻しで足りているかを確かめる。
4. （決めた、2026-12-15）A7: シェルを外に出す（ユーザー「シェルを外に出したい」）。いちばん大きく、起動の道に入るので、最後に。カーネルには非常用の小さなシェルを残す。
5. （決めた、2026-12-15）順はユーザー「Claude さんが一番やりやすい順番で」: ① B6（試験の道具だけ）→ ② B8・C1・C5（切り替え・調べた跡・baud を消す）→ ③ B2（SD の EMMC の道）→ ④ C4（サンドボックスと C の Web を消す）→ ⑤ A1（診断のコマンドを外へ、cc --report も）→ ⑥ A2・A3（make・デバッガー）→ ⑦ A5（libc の大きな部品）→ ⑧ B1・A4（curses を ncurses に。速さを測ってから）→ ⑨ A7（シェル）。B5 は ⑧ の後に測る。1 つ終わるごとにコミットし、カーネルの大きさと os/ の行数を 3 章に足す。実機にカーネルを送るのはユーザーに聞いてから。

## 7. ⑨ シェルを外に出す（設計の案。2026-12-15、ユーザーに見てもらう前）

### 7.1 形

- シェルの言語（字句・構文の木・展開・if・for・関数・リダイレクト・パイプ・行の編集・履歴）を `/usr/bin/sh`（bin/sh/。今の
  os/shell/shell.c の言語の部分と lineedit.c）に出す。Linux の /bin/sh と同じく、ふつうの C のプログラム（ソースのまま。
  コンパイルのキャッシュから動く）。
- 起動の最後に、カーネルが `/usr/bin/sh` を**いちばん外側のアプリ**として動かす（今の shell_main の代わり）。sh が終わったら
  （シリアルのコンソールで `exit`）、もう一度動かす。
- sh が動かすプログラムは、sh の中の入れ子のアプリ（今の system() と同じ道）。ただし、カーネルは sh を「シェル」として扱い、
  sh が動かすプログラムを今の「外側のアプリ」と同じに扱う（下の 7.4）。

### 7.2 カーネルに残すもの

- **カーネルのコマンド**（⑤・⑥ でカーネルに残すと決めたもの）: run、cc、ld、svc、cache、mem、clock、usb、wifi、date、uptime、
  dmesg、perf、watchdog、wbtrace、reboot、poweroff、recv、tryboot、sync。shell.c から os/kernel/kcmd.c に移し、sh からは
  1 つの関数 `monocs_kcmd(argc, argv)` で呼ぶ（約束の外。名前がカーネルのコマンドでなければ -1）。sh はコマンドを
  「sh の組み込み → カーネルのコマンド → PATH のプログラム」の順に探す。
- **プログラムを動かす関数** `monocs_run(path, argc, argv)`（入れ子のアプリとして動かし、終了の値を返す。今の
  slimcc_run_source。Makefile の .monocs-plan の確かめもここ）。
- **非常用の小さなシェル**（約 200 行）: `/usr/bin/sh` を読み込めない（消した・壊した・コンパイルの誤り）ときだけ。1 行を
  空白で分け、カーネルのコマンドか、プログラムのパス（`/usr/bin/cp` など）を動かすだけ（引用符・変数・パイプ・リダイレクトは
  ない）。これで `recv`・`nos.py push` で sh を直せる。
- **待つ間の仕事** `monocs_shell_idle()`: sh が入力を待つ間に呼ぶ。カーネルは、ssh の exec の行（今の shell_rexec_poll）を
  `/usr/bin/sh -c 行` の入れ子で動かし（入出力は今の exec の輪）、dmesg の書き足し・時刻の保存・サービスの見張り
  （svc_check）をする（今 lineedit.c の read_byte_wait がしていること）。
- **system()・popen**: カーネルが `/usr/bin/sh -c 行` を入れ子で動かす（リダイレクトは今と同じ）。

### 7.3 sh がカーネルの機能に頼らずに書けるもの

- リダイレクト: Linux と同じく `dup2` で 0〜2 を付け替える（2026-12-11 からある。子のアプリは付け替えを受け継ぎ、子が終わると
  run.c が戻す）。パイプは今と同じ一時ファイル（/tmp/.pipeN）。
- cd・export・変数・関数: sh のアプリの中の状態（chdir・setenv。子は受け継ぎ、子の変更は子が終わると戻る。今と同じ）。
- 履歴（/root/.shell_history）、行の編集（termios で 1 文字ずつ、エコーなし）、端末の大きさ（TIOCGWINSZ）、Tab の補完
  （readdir）、ファイル名の展開（glob）、timeout（alarm・SIGALRM と、子に送るシグナル）、time（getrusage・clock_gettime）。
- Ctrl-C: プロンプトの間は ISIG を外して 1 文字として読む。子のアプリの間は今どおりカーネルが子を止める。sh 自身の
  `while` などの間は、SIGINT の関数で止める（カーネルがシグナルを届けるのは待つところだけなので、ループの間は
  `monocs_interrupt_count()`（今の uart_shell_interrupts）を見る）。

### 7.4 カーネルの中で変えること（いちばん気をつけるところ）

- アプリの入れ子の数え方: 今は「アプリが動いていない（シェル）」と「入れ子のアプリ（system()）」で扱いが違う（つないだ結果の
  覚え（2 回目からの起動 2〜5ms）、perf、Wi-Fi の受信をサービスのコアで、top のアプリの名前、/.status の app 0|1
  （nos.py が実機を使っているかを見る）、入れ子は 8 段まで）。sh を「シェル」として印を付け、sh が動かすプログラムを今の
  「外側のアプリ」と同じに扱う。ここを誤ると、すべてのプログラムの起動が遅くなる（つないだ結果の覚えが効かない）。
- アプリの終わりの片付け（ファイル・接続・ヒープ・端末のモード）は、sh が動かした子の分だけ（今の system() の子と同じ）。
- sh のヒープ: 子が動いている間は広がらない（今の system() の親と同じ）。シェルの変数・履歴は小さいので問題ない見込み。

### 7.5 大きさと速さの見込み

- カーネルから出るもの: 言語と行の編集 約 5,100 行。足すもの: kcmd.c への移し替えの継ぎ・非常用のシェル・API・7.4 の印で
  約 600 行。差し引き約 4,500 行減る。
- 起動: カーネル（かコンパイラ）を入れ替えた後の最初の起動で sh をコンパイルする（約 6,000 行。実機で 2〜4 秒の見込み。
  ncurses の 162 ファイルが 12 秒）。2 回目の起動からはコンパイルのキャッシュから読んでつなぐ（0.1 秒前後の見込み）。
- コマンドを打ってから動くまで: 今と同じ見込み（子のアプリの読み込みは今と同じ道）。system() は sh の読み込みが加わる
  （つないだ結果の覚えから数 ms）。
- 測るもの: 起動からプロンプトまで、`ls` の往復、system() を多く呼ぶアプリ（fd）、ssh の exec の往復、シェルのスクリプト
  （shell.sh の 165 行）。

### 7.6 段階（1 つずつコミット・確かめ）

1. カーネルのコマンドを os/kernel/kcmd.c に移す（動きは変えない）。
2. `monocs_kcmd`・`monocs_run`・`monocs_shell_idle`・`monocs_interrupt_count` と、7.4 の「シェル」の印を足す。
3. bin/sh を作る（今のシェルの言語を移し、カーネルの関数の呼び出しを 7.2・7.3 の形に）。この段では、カーネルのシェルと
   並べて、`/usr/bin/sh` をふつうのコマンドとして試す（shell.sh の 165 行を両方で比べる）。
4. 起動・system()・popen・ssh の exec を `/usr/bin/sh` に切り替え、非常用のシェルを入れ、カーネルのシェルを消す。
5. 速さを測る（7.5）。実機で確かめる（ssh・nos.py・hwcheck・compat_dev）。

### 7.7 決めてほしいこと

1. カーネルのコマンド（7.2 の一覧）は、sh から `monocs_kcmd` で呼ぶ形でよいか（カーネルに残すと決めたものを、名前で呼ぶ口）。
2. 非常用のシェルは 7.2 の最小のもの（引用符・パイプなし）でよいか。
3. カーネルを入れ替えた後の最初の起動で、sh のコンパイルの数秒を待つのを受け入れるか。

## 8. B5 キャッシュの段を測った（2026-12-17）

測るためだけの切り替え（環境変数 MONOCS_CACHE_OFF の文字で段を外す。o: コンパイルのキャッシュ、d: ハッシュの覚え、
s: FAT の日時の確かめ、i: つないだ結果の覚え）を入れたカーネルで、実機（Zero 2 W、Wi-Fi の ssh）の `time` の real を
測った。切り替えは測った後で外した（コミットしていない）。温まった状態は 3 回の最小、再起動の直後は 2 回で同じ値。

温まった状態（同じ起動の中で 2 回目から）:

| 外した段 | ls（1 ファイル） | mi（38） | Lua（34） | vim（134） |
|---|---|---|---|---|
| なし | 4ms | 4ms | 5ms | 14ms |
| i | 5ms | 162ms | 35ms | 914ms |
| i・d | 6ms | 255ms | 50ms | 1,042ms |
| i・d・s | 9ms | 676ms | 72ms | 1,707ms |

再起動の直後（ファイルのキャッシュも、つないだ結果も、ハッシュの覚えも空。それぞれの最初の 1 回）:

| 外した段 | ls | mi | Lua | vim |
|---|---|---|---|---|
| なし | 10ms | 1,199ms | 228ms | 2,195ms |
| s | 10ms | 1,756ms | 238ms | 2,890ms |
| d | 11ms | 4,297ms | 255ms | 3,434ms |

コンパイルのキャッシュ（o）がないとき（コンパイルし直す）: mi 15.0 秒、Lua 1.7 秒、vim 27.4 秒。

わかったこと:
- **つないだ結果の覚え（i）**がいちばん効く（2 回目からの vim 0.91 秒 → 14ms、mi 162 → 4ms）。
- **ハッシュの覚え（d）**は、1 回の読み込みの中でも効く（ほかの .c が同じヘッダーを読む）。再起動の直後の mi 4.3 → 1.2 秒。
- **FAT の日時（s）**は、再起動の直後に中身を読み直さずに済む（vim 2.9 → 2.2 秒、mi 1.8 → 1.2 秒）。
- 1 ファイルの小さなコマンド（ls）は、どの段でもほとんど変わらない（ソースが小さい）。
- 外せる段はない（B5 は「何も変えない」で終わり）。どの段もカーネルの中では小さい（cache.c 615 行、run.c の覚えの部分）。
