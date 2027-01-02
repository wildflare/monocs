# Monocs でプログラムを書くための手引き

日本語 | [English](en/programming-guide.md)

Monocs（Raspberry Pi Zero 2 W の、C で書いたシンプルなベアメタル OS）の上で動くプログラムを書く人・AI のための手引きです。
ふつうの Linux と違うところ（クセ・注意点）と、その理由・対処を、これだけ読めばわかるようにまとめています。
内容は 2026-11-12 の時点から書き足してきたもの（2026-11-21 に、全部ソースのままの形と今のフォルダの構成に合わせて見直した）で、実機と QEMU で動きを確かめたものです。OS の仕様を変えたら、この手引きも直します。仕組みの詳しい経緯は、リポジトリの `CLAUDE.md` にあります。

---

## 0. まず押さえる 15 のこと

1. **ソースのまま動かす**。C のソースを置いて `run hello.c`、または名前だけ（PATH の `/root/apps`・`/usr/bin` にある `名前.c` か `名前/` のフォルダ）で、その場でコンパイルして動かす。2 回目からはコンパイルのキャッシュ（`/var/cache/slimcc`）で速い。付いてくるコマンドもサービスもソースのまま。Linux と同じく `make`・`cc -o` で実行ファイルを作って `./hello` で動かすこともできる（2026-11-17〜）。コンパイラは Monocs の上で動く（Pi 5 は要らない）。実行ファイルは Monocs 独自の形で、動かすたびに OS の関数とつなぐ（カーネルを入れ替えても作り直さなくてよい）。
2. **同時に動くプログラムは 1 つだけ**（シングルタスク）。プロセス、fork、exec、パイプの同時実行はない。ただし `system("コマンド")` で別のプログラムを動かして、終わるのを待つことはできる（2026-11-14。→ 6.4）。シグナルはプログラムの中で使える（→ 6.5）。
3. **OS もアプリも同じ特権（EL1）・同じアドレス空間**で動く。アプリはハードウェアも OS のメモリも触れる。バグで OS を壊しうるが、よくある事故（NULL、カーネルのコードへの書き込み、スタックのあふれ）は例外で止まってシェルに戻る。
4. **使える C ライブラリの関数は「OS API の表」（`os/api/api.def`）にあるものだけ**。ヘッダー（picolibc）に宣言があっても、表になければ実行のときに `link error: undefined symbol 'fork'` のようになる。`fork`・`exec` はいつも失敗する形だけ（→ 5 章）。
5. **宣言していない関数を呼ぶとエラー**（警告ではない。既定の規格が C23 のため）。必要なヘッダーを必ず `#include` する（例: `isatty` は `<unistd.h>`）。
6. **キー入力は Linux の端末と同じ**（2026-11-12 から）。既定では打った文字が表示され、Backspace で直せ、Enter で 1 行が `'\n'` 付きで届く（`fgets`・`scanf` がそのまま使える）。キーを 1 つずつ受け取りたいときは、Linux と同じく `tcsetattr` で `ICANON`・`ECHO` を外す（→ 8.2）。画面の大きさは `ioctl(1, TIOCGWINSZ, &ws)`。
7. **Ctrl-C でアプリは止まり、シェルに戻る**（curses の `raw()` の間と、termios で `ISIG` を外した間は、Ctrl-C はキーとして届き、Ctrl-\ で止まる。`signal(SIGINT, 関数)` を登録すると、Ctrl-C で止まらずにその関数が呼ばれる（→ 6.5）。Ctrl-\ はいつも止める）。Ctrl-C で止まったときは、`atexit` で登録した関数は呼ばれない。
8. **アプリが終わると、OS が後始末をする**: 開いたファイル・TCP/UDP の接続は閉じ、malloc したメモリ（free しなかった分も）はまとめて捨てる。static の変数は、次に動かすときは初期値から始まる。
9. **static・グローバルの変数は `-fno-common`**。`int x;` を 2 つのファイルに書くと、リンクでエラーになる（GCC 10 以降と同じ）。
10. **`_Thread_local`（`thread_local`・`__thread`）の変数は使える**（アプリは 2026-12-11、サービスは 2026-12-18 から。スレッドごとに別の値、初期値から）。errno などの C ライブラリの状態は、OS がスレッドごとに持っている。
11. **ファイルシステムは FAT32**（SD カード）。大文字と小文字を区別しない、パーミッションも所有者もない、同時に開けるファイルは、ソケット・パイプと合わせて 253 個（fd 3〜255）。書き込みは最大約 1 秒遅れて SD カードに書かれる（その間に電源が切れると失われる）。
12. **時計（RTC）がない**。日時は Pi 5 から合わせてもらう（SNTP のサービス、または nos.py がつなぐたびに送る）。合うまでは「起動を 2026-01-01 00:00 UTC」として数える。
13. **ネットワークは USB でつないだ Pi 5（192.168.7.1）と、内蔵 Wi-Fi の先（インターネット）**と話せる（Monocs は USB では 192.168.7.2、Wi-Fi は DHCP）。IPv6 も使える（→ 11 章）。Wi-Fi がつながっていれば名前（DNS と、mDNS の `名前.local`）も、HTTPS（`curl`、libcurl の `-lcurl`。11 章）も使える。Linux と同じソケット（`socket`・`connect`・`select`・`getaddrinfo` など。2026-11-14 から）と、Monocs 独自の待つ形の API（`monocs_tcp_*`・`monocs_udp_*`）のどちらも使える。
14. **マルチコアは、pthread（空いたコアがあればスレッド 1 つに 1 つ、足りなければコア 1・2 で交代）か、コアに関数を任せる形**（`monocs_core_start`）。コアより多くのスレッドも作れる（2026-12-04 から。→ 10 章）。サービスがあるとコア 3 はサービス用で、アプリには 3 コアに見える。
15. **コンパイラは自作の slimcc-a64**（GCC ではない）。最適化はそれなりにし、簡単なループはベクトル化もする（4.2）。速さを調べるときは、シェルの `perf`・`perf record` で実機で測る。

---

## 1. Monocs の全体像

| 項目 | Monocs | ふつうの Linux |
|---|---|---|
| プログラムの形 | C のソースのまま（動かすときにコンパイル。キャッシュあり）。`cc -o` で Monocs 独自の形の実行ファイルも作れる | ELF の実行ファイル |
| 動かし方 | `run FILE.c`、名前だけ（PATH）、`./a.out` | `./a.out` |
| 同時に動くもの | アプリ 1 つ ＋ 裏のサービス（コア 3） | 多数のプロセス |
| 保護 | なし（EL1、単一アドレス空間）。よくある事故だけ例外で捕まえる | プロセスごとに分離 |
| C ライブラリ | picolibc（OS に組み込み）。使える関数は表にあるものだけ | glibc など |
| コンパイラ | slimcc-a64（OS に組み込み） | gcc・clang |
| 端末 | USB シリアル・UART・telnet（xterm 互換の端末ソフト） | tty |
| ファイル | SD カードの FAT32 | ext4 など |

ハードウェアは Cortex-A53 ×4（1GHz、ARMv8.0-A。LSE アトミック命令なし）、RAM 512MB（アプリが使えるヒープは約 400MB）。L1 データキャッシュはコアごと 32KB、L2 は共有の 512KB。

---

## 2. 最初のプログラム

```c
#include <stdio.h>

int main(int argc, char **argv)
{
    printf("Hello, Monocs!\n");
    for (int i = 0; i < argc; i++)
        printf("argv[%d] = %s\n", i, argv[i]);
    return 0;
}
```

- Monocs のシェルで: `cc -o hello /usr/share/samples/hello.c && ./hello a b`（`argv[0]` は打ったとおり（`./hello`。PATH の名前で動かしたものは名前だけ。Linux と同じ）、`argv[1]` から引数）。`make hello`（今のフォルダの hello.c から）でもよい。
- Pi 5 から送って動かす: `python3 tools/uart/nos.py run hello.c a b`（`/tmp` に送り、作って動かす）。
- 送るだけ: `nos.py push LOCAL /tmp/hello.c`、フォルダごと: `nos.py pushdir DIR /root/apps/名前`（/root/apps に置けば名前で動く）。
- Monocs の上で直接書く: エディタ `nano`・`mi`（`nano /root/apps/hello.c`）。
- `main` の戻り値（または `exit` の引数）が終了状態になり、シェルの `&&`・`||` で使える。

---

## 3. プログラムの置き場所と動かし方

### 3.1 フォルダの役割

| フォルダ | 中身 |
|---|---|
| `/root/apps` | 自分で作った・入れたアプリ。名前だけで動く（`/usr/bin` より先に探す） |
| `/usr/bin` | Monocs に付いてくるアプリ（ls、cat、cp、less、grep、curl、tar、top、gpio など。C のソースのまま）。更新で入れ替わる |
| `/usr/lib` | 共有のライブラリ（C のソースのまま。3.6） |
| `/usr/sbin` | 裏で動くプログラム（13 章。C のソースのまま）。起動時に始めるものは `/etc/services.txt` |
| `/usr/include`、`/usr/lib/slimcc/include` | アプリが使うヘッダー（picolibc、`monocs.h`、slimcc の標準ヘッダー。curses は /usr/lib/ncursesw） |
| `/etc` | 設定（`services.txt`、`wpa_supplicant.conf`、`htdigest`、`ssh/`、`ssl/certs/`） |
| `/boot` | カーネルと起動の材料（触らない。ルートの `bootcode.bin`・`start.elf`・`fixup.dat`・`config.txt` も） |
| `/usr/share/samples` | サンプル |
| `/usr/src/kernel` | Monocs 自身のソース一式（Monocs の上でカーネルを作り直すための材料） |
| `/tmp` | 作業用（nos.py の run もここに置く）。起動のたびに空になる |

### 3.2 名前だけで動かす（PATH）

組み込みのコマンドにない名前は、環境変数 PATH（既定 `/root/apps:/usr/bin`）のディレクトリから順に、`ディレクトリ/名前`（実行ファイルか、ソースのフォルダ）か `ディレクトリ/名前.c` を探して動かす（ソースならその場でコンパイル。2 回目からはキャッシュ）。例: `/root/apps/mi/`（フォルダ）があれば `mi file.txt`。組み込みのコマンド（cd、cc、make、svc、perf など。`help` で一覧）がいちばん先で、同じ名前のアプリは隠れる。`which 名前` でどれが動くかわかる。

`/` を含む名前（`./fd`、`/root/apps/mi`）は PATH を探さず、そこにある実行ファイル・フォルダのアプリ・.c を動かす。そこに何もなくても、親のフォルダの Makefile が作るプログラムの名前と同じなら、そのフォルダを動かす（Linux で make した後に `./mi` と打つのと同じ形）。

シェルの書き方（2026-11-15 から。bash・POSIX の sh と同じところ）:
- 構文: `;`・改行・`&&`・`||`・`|`・`!`、`if 条件; then …; elif …; then …; else …; fi`、`for NAME in 語…; do …; done`、`while 条件; do …; done`、`until`、`case 語 in パターン|パターン) …;; esac`、`break [N]`・`continue [N]`、`{ …; }`、`( … )`（中の変数・cd などは外に残らない）、関数 `NAME() { …; }`・`function NAME { …; }`（`local`・`return`・`$1`…・`$#`・`$@`）、ヒアドキュメント `<<WORD`・`<<-WORD`・`<<'WORD'`、`# 注釈`。スクリプトのファイルは `sh FILE [引数]`（別のシェルとして）・`source FILE`・`. FILE`（今のシェルで）。if・for などはリダイレクト・パイプの段にもなる（`for f in *.c; do …; done > list.txt`）。対話では、閉じていない行（if・for の途中、引用符、行の終わりの `\`・`|`・`&&`）の後に `> ` を出して続きを読む。`/root/.profile` と system() の文字列も複数の行でよい。
- 展開: `$NAME`・`${NAME}`・`$?`・`$1`〜`$9`・`${10}`・`$#`・`$@`・`$*`・`$0`（sh）・`$$`（いつも 1）、`${NAME:-語}`・`${NAME-語}`・`:=`・`=`・`:+`・`+`・`:?`・`?`、`${#NAME}`（文字の数）、`${NAME#パターン}`・`##`・`%`・`%%`、`${NAME/パターン/置き換え}`・`//`・`/#`・`/%`、`${NAME:位置:長さ}`、`{a,b}`・`{1..5}`・`{a..e}`・`{01..10..2}`、`~`・`~/…`（$HOME）、`$(...)`・`` `...` ``（中の行の標準出力。終わりの改行は除く。中の cd・export・代入は外に残らない）、`$((式))`（整数。+ - * / % ( )、比べる、&& ||、ビットの演算、? :。名前は変数の値）。引用符の外と `"..."` の中で展開し、`'...'` と `\$` はそのまま。そのコマンドを動かす直前に展開する（`false; echo $?` は 1）。
- 引用符の外で展開した値は、空白（スペース・タブ・改行）で語に分け直す（`X="a b"; prog $X` は 2 つの引数、`"$X"` は 1 つ）。そのあと、引用符の外の `*` `?` `[...]` をファイル名に展開する（名前の順。`.` で始まる名前はパターンも `.` で始まるときだけ。合うものがなければそのまま）。代入の形の語の値とリダイレクトの行き先は、分けず、ファイル名にもしない。
- 代入: `NAME=値 コマンド` は、そのコマンドの間だけ環境変数にする。`NAME=値` だけなら、シェルの変数（`export NAME` するまで、アプリ・system() の子には見えない）。
- 組み込みのコマンド: `:`、`set -- 引数…`（位置の引数。`set` だけなら変数の一覧。`-e` などのオプションはない）、`shift [N]`、`local`、`return [N]`、`unset -f NAME`、`eval 文字列…`（つないで今のシェルの文として動かす。中の break・return・exit は外に効く）、`test`・`[`（-e -f -d -s -n -z -r -w -x、= != < >、-eq -ne -lt -le -gt -ge、-nt -ot、! -a -o ( )）、`unset NAME`、`true`・`false`、`timeout [-s SIG] [-k 秒] [--preserve-status] 秒 コマンド`（期限を過ぎたら SIG（既定 TERM）を届ける。関数を登録していればその関数（コア 0 が待つところで呼ぶ）、既定の動きなら止める。`-s KILL` と `-k` の時間を過ぎたら必ず止める。期限を過ぎたら 124。組み込みのコマンドは止めない）、`dmesg`（カーネルの記録。HTTP の `GET /.log` でも読める）。
- Ctrl-S・Ctrl-Q: 流れている出力を止める・再開する（Linux の端末の IXON と同じ。2026-11-19）。止めている間もアプリは動いていて、出力しようとしたところで待つ。Ctrl-C でも再開してアプリを止める。curses のアプリ（raw）と、termios で IXON を外したアプリには、ふつうのキーとして渡る（mi の Ctrl-S は保存のまま）。
- Ctrl-C: アプリの実行中ならアプリを止め、行の残り（`;` の後、繰り返しの続き）も動かさない。組み込みのコマンドだけの繰り返し（`while true; do true; done`）も止まる（`$?` は 130）。
- ないもの: `&`（裏で動かす。Monocs は同時に 1 つのプログラムだけなので、書くと誤り）、`set -e` などのオプション、`$((i++))`・`$((x=1))` などの代入、`<<<`、`[[ … ]]`、配列、`trap`、`~名前`、`exec`・`read`・`printf`（組み込みのコマンドとしては。`read` は stdin が端末でないときに使うことが多い）。1 行（続きの行をつないだもの）は 8192 文字、1 つのコマンドの引数は 255 個まで。

### 3.2.1 すぐ試す（run）

- `run FILE.c [引数]`（`.c` は省ける: `run hello`）・`run DIR [引数]`・`run -`（打ち込んだ C。`.` だけの行か Ctrl-D で終わり）: その場でコンパイルして動かす。ファイルは作らない（Linux の `tcc -run` と同じ使い方）。オプションはファイルの前に（`run -std=c17 -DDEBUG -lgpio prog.c`）。`run -n` は動かさずにコンパイルだけする（同じオプションが使え、結果はキャッシュに残る）。
- コンパイルの結果は `/var/cache/slimcc` に覚え、ソースと読んだヘッダーの中身・オプションが同じなら、次からは読み込むだけ（中身で比べる。2026-11-21 から、大きさと FAT の日時が前と同じなら中身を読まない。時計を戻して同じ大きさで書き換えたときなどに見逃したら `cache clear NAME`）。`cache` で量、`cache clear` で全部消す。`cache clear vim`（名前はシェルが動かすものと同じ探し方）・`cache clear /root/apps/vim`・`cache clear hello.c` なら、そのプログラムのソースのものだけ（/usr/lib の共有のライブラリの分は残す）。消すとメモリに覚えたつないだ結果も捨てるので、次はコンパイルし直す。
- **最適化の理由**: `run -n -fopt-info-all prog.c` が、ループのベクトル化・展開・関数の埋め込みを、できたものと、できなかった理由と一緒に行ごとに出す（GCC の `-fopt-info` と同じ形）。`-fopt-info` はできたものだけ、`-fopt-info-missed` はできなかったものだけ。`cc`・`run` のどちらでも使える。付けている間はキャッシュを使わず、出すコードは変わらない。
- **誤りを直す**: `cfix prog.c` は、コンパイラが「直し方」を出せる誤り（`;`・`)` の忘れ、名前の打ちまちがい、標準のヘッダーの `#include` の忘れ）を 1 つずつ直し、元のファイルを `prog.c.orig` に残す。`-n` は書かずに出すだけ。足りない `}` は直さない。通るようになっても、意味が合っているかは読んで確かめる。直し方だけが要るなら `-fdiagnostics-parseable-fixits`（GCC と同じ形の `fix-it:` の行）。
- **最適化で結果が変わらないか**: `optcheck [オプション] prog.c [引数]` は、最適化なし（`run -g`）とありで動かして、標準出力と終わりの値を比べる。違えば、切ると同じになる最適化を探して、考えられる原因を言う。終わりの値は、同じ 0・違う 1・比べられない 2。プログラムは 2〜9 回動くので、ファイルを書き換えたり、機器を動かしたりするものには使わない。
- ちょっと書いて試すのは run、作って置く・名前で使うのは make・cc -o（下）。

- 2 回目からは、前につないだ結果をそのまま使う（2026-11-20 から。vim の起動 約 2 秒 → 0.01〜0.4 秒）。大域変数・static の変数は毎回最初の値に戻すので、Linux で毎回新しいプロセスを始めるのと同じ。ソース・ヘッダーを書き換えた、フォルダにファイルを足した・消した、オプションが違う、ときは作り直す。

### 3.3 1 つのファイル、複数のファイル（cc）

- `cc -o PROG FILE.c... [-std=…] [-D…] [-U…] [-I…] [-l名前] [-fopenmp …]`: いくつかの .c をコンパイルして、1 つの実行ファイルにする（gcc と同じ書き方。`-o` がなければ `a.out`。使えるコアで分担）。`-O2`・`-Wall`・`-g` などは読み捨てる。
- `cc -c FILE.c [-o FILE.o]`: .o を書く（Monocs のカーネルを Monocs の上で作るとき用。.o からは実行ファイルを作れない）。
- つなぐ規則は GNU ld と同じ: `static` はそのファイルの中だけ、グローバルは全体で 1 つ、強い定義が 2 つならエラー、弱い定義（`__attribute__((weak))`）は強い定義に負ける。足りない関数は、作るときに `link error: undefined symbol 'X'` と出る。

### 3.4 Linux の Makefile をそのまま使う

フォルダに `Makefile`（`GNUmakefile`・`makefile` も）があれば、Linux と同じ Makefile からコンパイルするものを決める（2026-11-14）。Linux 用のプロジェクトを、ソースも Makefile も変えずに置いて動かせる。

- 既定のゴール（`all` など）から規則をたどり、前提に .c か .o を持つ最初の目標をプログラムとする。その前提の .c（.o なら同じ名前の .c。`build/x.o` は `x.c` も探す）だけをコンパイルする（テスト用の main を持つファイルは、Makefile に書かれていなければ入らない）。
- オプションは `$(CPPFLAGS) $(CFLAGS)` の `-std=`・`-D`・`-U`・`-I`。ほか（`-Wall`、`-O2` など）は黙って使わない。`$(LDFLAGS) $(LDLIBS) $(LIBS)` の `-l名前` は、`/usr/lib/名前` があるものだけつなぐ（`-lncursesw`・`-lm` などは Monocs が持っている）。
- 読むのは GNU make の書き方（代入 `=`・`:=`・`+=`・`?=`、`ifeq`・`ifneq`・`ifdef`・`else`・`endif`、`define`、関数 `addprefix`・`patsubst`・`wildcard`・`filter`・`foreach`・`call` など、置き換え `$(SRCS:.c=.o)`）。規則のコマンドは動かさない。`$(shell ...)` は空になる（`ifneq ($(findstring mingw,$(shell $(CC) -dumpmachine)),)` などは Linux と同じ枝になる）。`include` は読む（2026-11-20 から。ないファイルは飛ばす）。.o の .c はその .o の規則の前提（`objects/x.o: src/x.c`）、なければパターンの規則（`%.o: %.c`）・同じ名前の .c。オプションは .o を作るコマンドの行から取る（コマンドの行がなければ `$(CPPFLAGS) $(CFLAGS)`）。`-include FILE` も使える。
- Makefile がなければ、`make NAME` は NAME.c から作る（GNU make の暗黙の規則）。
- Linux の GNU make と同じ展開になることは `sh tools/make/test.sh` で確かめている。

### 3.4.0 make（作り方を選ぶ。2026-11-16）

- **自分のアプリ**: ソースのフォルダ（か `名前.c`）を /root/apps に置けば、名前だけで動く（PATH は /root/apps:/usr/bin。その場でコンパイル、キャッシュあり）。Pi 5 のフォルダからは `sh tools/apps/push.sh DIR`。
- **/usr/bin とサービス**: /usr/bin のコマンドと /usr/sbin のサービスも C のソースのまま（2026-11-19 から。名前で動かすときにコンパイル、キャッシュあり）。Pi 5 から入れ替えるのは `sh tools/update_bin.sh`。/etc/services.txt にはソースの名前（`/usr/sbin/httpd.c`、フォルダなら `/usr/sbin/sshd`）を書く。
- **make（2026-11-19 から）**: 実行ファイルは作らない。`make`（Makefile のプログラム）・`make posix` など（目標・`変数=値` を選ぶ）・`make hello`（Makefile がなければ hello.c。GNU make の暗黙の規則）は、作り方をフォルダの `.monocs-make` に覚え、コンパイルして誤りがないかを確かめ、キャッシュに入れるだけ。動かすのは今までどおり名前・`./prog`・`run`（ソースから。キャッシュで速い）。`make clean` は選んだ作り方を消す。実行ファイルがほしいときは `cc -o PROG FILE.c...`（Monocs 独自の形。`./PROG` で動く。ソースを直しても作り直すまで古いまま）。

- Monocs は Makefile のコマンドを動かさない（読んで、プログラムとその .c・オプションを決めるだけ）。Linux で `make posix` のように目標や `変数=値` を選ぶときは、そのフォルダで `make`（2026-12-15 から /usr/bin/make。読んだ結果はフォルダの `.monocs-plan` に書き、Makefile などが変わったら動かす前に自動で書き直す）を使う: `make posix`、`make MYCFLAGS=-DX=1`、`make -C /root/apps/lua posix`。選んだものはフォルダの `.monocs-make` に覚え、コンパイルまで済ませる（誤りはここで出る。うまくいかなければ前の選び方のまま）。その後に名前・`./lua` で動かすと、その選び方でコンパイルしたもの（キャッシュ）が動く。`make clean` で選び方を消す（`make` だけなら既定に戻す）。
- 目標の前提からプログラムが見つからなければ、その目標（なければ前提の目標）のコマンドの中の `$(MAKE) 目標 変数=値`・`cd DIR && $(MAKE) …`・`make -C DIR …` を読んで、読み直す（4 段まで）。`make` だけ（目標を選んでいない）ときは、見つからなければ `all` を見る。
- `$(shell uname)`・`` `uname` `` は `Monocs`（Linux ではない。Linux と名乗ると dlopen などの要る作りになる）、`uname -m` は `aarch64`。ほかのシェルのコマンドは空。
- 例: Lua 5.4（lua.org の src をそのまま /root/apps/lua に置く）は、`make` だけなら汎用の C、`make posix` なら io.popen なども使える。`make linux` は dlopen（`dlfcn.h`）がないので通らない。

### 3.4.1 オプション（compile_flags.txt）

- /usr/lib のライブラリのフォルダは `compile_flags.txt`（clangd と同じ形式。1 行に 1 つ）を読む（3.6）。アプリのオプションは `cc` のコマンドか Makefile の `CFLAGS` に書く。使えるのは `-std=`・`-D名前[=値]`・`-U名前`・`-Iディレクトリ`（相対パスはフォルダから）・`-l名前`・`-fopenmp`・`-fno-schedule-insns2`・`-fno-unroll-loops`・`-fno-tree-vectorize`・`-fno-strict-aliasing`・`-ffp-contract=off`・`-fopt-info[-missed|-all]`（3.2.1）。ほかのオプション（`-O2`、`-Wall` など）は「unknown option (ignored)」と出して無視する。
- `cc` のコマンドでも同じものを付けられる: `cc -o prog -std=c17 -DDEBUG -I/usr/lib/x prog.c`。
- 既定の規格は `gnu23`。`-std=c17`・`c11`・`c99`・`gnu17` なども選べる（`c2x`・`gnu2x` のような、規格が出る前の名前も）。
- アプリには `_POSIX_MONOTONIC_CLOCK` が定義される（`CLOCK_MONOTONIC` を使えるように）。
- POSIX の関数（`strdup`、`strcasecmp`、`localtime_r`、`getline` など）の宣言は、picolibc のヘッダーでは規格によって隠れる。必要なら `-D_DEFAULT_SOURCE` か `-D_GNU_SOURCE`（`compile_flags.txt` に書く）。

### 3.5 除くファイル（.runignore）

（/usr/lib のライブラリのフォルダで使う。）テスト用の main を持つファイルなど、入れたくないものはフォルダの `.runignore` に 1 行に 1 つ書く（.gitignore と同じ考え方。`*`・`?`・`[]` が使える）。

```
# テスト用（main を持つ）
test_buffer.c
*_test.c
tests/
/tools/*.c
```

`/` を含まない名前はどのサブフォルダでも、`/` を含むものはフォルダからの位置で比べる。終わりの `/` はフォルダだけ、先頭の `/` はそのフォルダの直下だけ。`compile_flags.txt` に書かないのは、clangd がその行をすべてオプションとして読むため。

### 3.6 共有のライブラリ（/usr/lib）

- `/usr/lib/名前/` に C のソースとヘッダーを置く（サブフォルダも、`.runignore` も使える）。
- `run`・`cc` に `-l名前`（Makefile なら `LDLIBS`）を付けると、ライブラリの .c も一緒にコンパイルしてつなぐ（静的リンクと同じ）。`-I/usr/lib/名前` も足すので `#include <名前.h>` と書ける。
- ライブラリは、**ライブラリのフォルダの Makefile か `compile_flags.txt`（なければ既定の gnu23）でコンパイル**する。アプリのオプションはライブラリに効かず、ライブラリのオプションもアプリに効かない。
- ライブラリの `compile_flags.txt` の `-l別の名前` で、別のライブラリも使える（同じものは 1 回だけ、輪になってもよい、16 個まで）。
- 別のファイルとしてつなぐので、ライブラリとアプリで `static` の名前がぶつかっても問題ない。グローバルの名前はぶつかるとエラー。

### 3.7 速さの目安（実機）

- 初めて動かす（コンパイル）: mi（38 ファイル）を 3 コアで 約 1.2 秒、Lua（33 ファイル）約 2 秒。1 つのファイルなら 0.1 秒前後。
- 動かす（2 回目から）: キャッシュから読み込んで OS の関数とつなぐだけ。前につないだ結果も覚えておくので、小さなもの（ls など）は 0.01 秒前後、vim でも 0.4 秒以下。

---

## 4. コンパイラ（slimcc-a64）の特性

### 4.1 型と定義済みマクロ（実機で確かめた値）

| 項目 | 値 |
|---|---|
| `__STDC_VERSION__` | 202311（既定の gnu23） |
| `char` | **符号なし**（AArch64 の約束。`(char)-1 < 0` は偽） |
| `int` / `long` / ポインタ / `long long` | 4 / 8 / 8 / 8 バイト（LP64） |
| `long double` | 16 バイト（binary128。ソフトウェアで計算するので遅い） |
| `wchar_t` | 4 バイト、符号なし |
| 定義されるもの | `__aarch64__`、`__unix__`、`__ELF__`、`__MONOCS__`、`__GNUC__`=4・`__GNUC_MINOR__`=2・`__GNUC_PATCHLEVEL__`=1（picolibc のため。GCC の新しい機能はない） |
| 定義されないもの | `__linux__`、`__SIZEOF_INT128__`、`__ARM_NEON`、`__STDC_NO_COMPLEX__`（複素数は使える） |

Monocs かどうかを見分けるなら `#ifdef __MONOCS__`。

### 4.2 使えない・違うもの

- **`_Complex`（複素数）**: 使える（2026-12-11 から）。`float`・`double`・`long double` の `_Complex`、`<complex.h>`（`I`、`CMPLX`、`cexp`・`csqrt`・`cpow` など 69 の関数。picolibc）、`__real__`・`__imag__`（左辺値にもなる）、`~z`（共役。GNU の拡張）、虚数の定数（`2.0i`・`1.5fi`）。引数・戻り値・可変長引数（`va_arg(ap, double complex)`）の渡し方も、両方が複素数の `*`・`/` の結果（附属書 G の inf・NaN の扱い）も GCC と同じ。整数の複素数（`_Complex int`）と `_Imaginary` はない。大域・静的な変数の初期化子の中の複素数どうしの `*`・`/` は、コンパイラが計算するので、最後の 1 ビットが GCC と違うことがある。
- **`_Thread_local`**: アプリでは使える（2026-12-11 から。Linux と同じく、どのスレッドも初期値から始まる。pthread・OpenMP・`monocs_core_start` のコアも）。ほかのファイルの変数を `extern _Thread_local` で使うのもよい。1 つのスレッドの TLS は、system() の入れ子の合計で約 900KB まで。境界は 64 バイトまで。**サービス**でも使える（2026-12-18 から。サービスはみなコア 3 の 1 本のスレッドで動くので、サービスごとに 1 組の値。`service_start` の前に初期値になり、止めて始め直すとまた初期値から。動いているサービスの合計で約 900KB まで）。
- **NEON の組み込み関数（`arm_neon.h`）**: 使えない。インラインアセンブリなら NEON の命令も書ける。
- **`__int128`**: `_BitInt(128)` として扱う（使えるが、`__SIZEOF_INT128__` は定義されない）。
- **宣言のない関数の呼び出し**: エラー（`implicit declaration of function 'NAME'`。よく使う標準の関数なら、足りない `#include` を案内する）。
- **警告**: ほとんど出さない。GCC なら警告になる誤りもそのまま通ることがある。
- **最適化の指定**: `-O` はない（いつも同じ最適化をする）。
- **ループの最適化**（2026-11-15 から）: ループの中で変わらない計算（大域の配列の番地・定数・その組み合わせ）と、ループの中で書き換えられない場所の読み出し（大域変数・ポインタのメンバーなど。2026-11-16 から）を外に出す、for・while を「前で 1 回、後ろで 1 回調べる」形にする（条件がメモリを読むものは除く）、`for (i = a; i < n; i += s)` の形（符号つきの整数の i、ループを含まない小さな本体）を 2 回分ずつ回す（`-fno-unroll-loops` でしない）。配列の和のループで約 3 倍、nbody で約 1.5 倍速くなった。コンパイルは数 % 遅くなる。
- **ループのベクトル化**（2026-12-23 から）: `for (i = a; i < n; i++)` の形で、本体が続いた番地の整数（`char`・`short`・`int` とその `unsigned`）・`float`・`double` の配列の読み書きと、`+`・`-`・`*`・`&`・`|`・`^`・`~`、定数だけのずらし、整数の合計（`s += x[i]`・積の合計も）と最大・最小（`x > y ? x : y`）、比較で値を選ぶ形（`?:`、`if (x[i] > 0) s += x[i];`、`if (s[i] == c) k++;`）、大きさの違う整数の間と `int`・`float` の間の変換だけのとき、1 つの命令で 16 バイト分（`unsigned char` なら 16 個、`int`・`float` は 4 個、`double` は 2 個）ずつまとめて計算する（配列の足し算で約 3 倍、`y[i] += a * x[i]` で約 5 倍、`unsigned char` の平均や xor で約 10 倍）。答えは変わらない: 配列どうしが重なっているかは実行のときに調べる。行列の掛け算の内側（`c[i][j] += a[i][k] * b[k][j]` を j で回す形）は約 5 倍、ふつうの i・j・k の順（`s += a[i][k] * b[k][j]`）は j を何要素かまとめて進めて約 4 倍（内側の数えるループが 1 つで、その回数が外側の変数によらないとき。畳み込みも）。1 回に 2〜4 要素ずつ進む並び（RGB の画素の `s[i * 3 + 1]`、`p[i].x`、`i += 3` のループ）もする（約 4〜6 倍）。ただし、書くときはその並びの全部の要素に書くこと（RGBA の A だけを残すような形はしない）。しないもの: 関数の呼び出し・割り算の入った本体、`if` の中だけで配列に書く形（`if (x[i] < 0) x[i] = 0;`。`x[i] = x[i] < 0 ? 0 : x[i];` と書けばする）、`if` の中だけで読む配列、`float`・`double` の合計（足す順番で答えが変わるため。上の、外側をまとめて進める形を除く）、5 要素以上の間をあけた番地や `a[b[i]]` のような番地、大きさの違うメンバーの混ざった構造体の配列。しないようにするのは `-fno-tree-vectorize`。
- **型による別名の判定**（strict aliasing。2026-11-16 から。GCC・clang の `-O2` と同じ）: 型の違う読み書き（例: `int` を書く・ポインタを読む、`float` と `int`）は同じ場所でないとみなし、読み出しをまとめたり、ループの外に出したりする。C の規則どおり、`char`・`unsigned char` での読み書きは何とでも重なる、符号だけ違う整数どうしは重なる、共用体のメンバーで読み替えるのはよい。規則を破るコード（`*(int *)&f` で float のビットを読む、など）は、Linux の GCC と同じく正しく動かないことがある。その形のコードは `memcpy` で書き直すか、`-fno-strict-aliasing`（`run`・compile_flags.txt・Makefile の `CFLAGS`・シェルの `cc`）を付ける。
- **命令の並べ替え**（2026-11-15 から）: ループの中のブロックの命令を、Cortex-A53 で待ちが少なくなる順に並べ替える（GCC の `-fschedule-insns2` と同じ名前。浮動小数点の計算のループで約 1 割速くなる。整数・分岐の多いループはほとんど変わらない）。しないときは `-fno-schedule-insns2`（`run`・compile_flags.txt・Makefile の `CFLAGS`・シェルの `cc`）。動かさないもの: インラインアセンブリ、volatile・アトミックの読み書き（互いの順も、ほかの読み書きとの順も変わらない）。
- **浮動小数点の積和演算**: gnu の規格（既定）では `a*b+c` を fmadd（丸めが 1 回）にする。ISO の規格（`-std=c17` など）ではしない。結果の最後の桁が GCC の `-O0` と違うことがある。しないようにするのは `-ffp-contract=off`。
- **printf の精度**: double は 17 桁、long double は 34 桁より先を 0 で出す（規格の範囲）。

### 4.3 使えるもの

- C23 の機能（`nullptr`、`constexpr`、`typeof`、`auto`、`[[maybe_unused]]` などの属性、`_BitInt`、`#embed` など）、VLA、文の式 `({ ... })`、`__attribute__((weak/aligned/packed/always_inline/...))`、`__builtin_*` の主なもの、C11 のアトミック（`<stdatomic.h>`。LSE ではなく ldaxr/stlxr のループになる）、GCC の `__atomic_*`・`__sync_*`（2026-11-20 から。中身は C11 のアトミックと同じ。メモリの順序の引数は見ずにいつも seq_cst。nand の形はない）、数学関数の `__builtin_ceil`・`floor`・`trunc`・`round`・`fabs`・`sqrt`（と `f` の形）、`__builtin_memcpy`・`memmove`・`memset`・`strlen`（2026-11-27。同じ名前の関数を呼ぶ）。どれも動くことを確かめてある。
- インラインアセンブリ（制約 r、w、m、i、Z、g、X、数字、修飾子 w、x、s、d、q など）。条件フラグの出力（`=@cc…`）とビットフィールドへの出力は未対応。

### 4.4 エラーの見方

```
/root/p1.c:4:14: error: expected ',' or ';' before 'printf'
    4 |     int x = 3
      |              ^
      |              ;
```

コンパイルのエラーは GCC と同じ形（2026-12-03 から）: 「ファイル:行:桁: error: 文」、その行（行番号付き）と位置の印（`^~~`）。直し方の案があれば、その下に足す文字（例は「;」）。
- 「;」「)」「}」の書き忘れは、書き忘れた所（前の行の終わり）を指す。最後の「}」を忘れたら `expected '}' at end of input`。
- 名前の打ちまちがいは、近い名前を案内する（`'cuont' undeclared; did you mean 'count'?`、構造体のメンバー、関数）。
- `#include` を忘れた標準の関数（printf・malloc・strlen・sqrt など）は、`did you forget '#include <stdio.h>'?`。
- 引数の数の誤りは、関数の名前と引数の数（`too few arguments to function 'f' (it takes 2)`）。
- エラーは最初の 1 つで止まる（GCC は続けて探す）。マクロの中の誤りは、その後に `note: in expansion of macro` と使った所。

リンクのエラーは `link error: undefined symbol 'NAME'`（表にない関数か、定義を書き忘れた関数）、`multiple definition of 'NAME'`（同じグローバルが 2 つ）。

---

## 5. 使える関数（OS API の表）

アプリから呼べる関数・変数は `os/api/api.def` にあるものだけ（OS に組み込まれた picolibc・Monocs 独自の関数）。**ヘッダーに宣言があっても、表になければリンクでエラーになる**。正確な一覧は api.def を見ること。

### 5.1 ある（主なもの）

- **stdio**: printf 系（`printf` `fprintf` `sprintf` `snprintf` と v 版）、scanf 系、`puts` `fputs` `putchar` `fputc` `getchar` `fgetc` `fgets` `ungetc`、`fopen` `fdopen` `freopen` `fclose` `fread` `fwrite` `fflush` `fseek` `ftell` `rewind` `fgetpos` `fsetpos` `feof` `ferror` `clearerr` `fileno`、`remove` `rename` `perror` `setvbuf` `setbuf`、`getline` `getdelim`
- **stdlib**: `malloc` `calloc` `realloc` `free` `aligned_alloc` `posix_memalign`、`atoi` 系、`strto*`（`strtold` まで）、`abs` 系、`div` 系、`qsort` `bsearch` `rand` `srand`、`exit` `_Exit` `abort` `atexit`（32 個まで） `quick_exit` `at_quick_exit` `getenv`
- **string**: `mem*`、`str*`（`strdup` `strndup` `strcasecmp` `strtok_r` を含む）
- **ctype**、**math**（C の規格にある関数のすべて。double・float・long double。ほかに `sincos` `exp10` `j0` `lgamma_r` などの拡張。C23 で増えた `roundeven`・`sinpi`・`fmaximum` などは、既定の規格（gnu23）か `_GNU_SOURCE` で。狭い型に丸める `fadd`・`fmul` などは `-std=c23` か `_GNU_SOURCE` のときだけ宣言が見える。引数の型で関数を選ぶ `<tgmath.h>` も）、**ビットの操作**（C23 の `<stdbit.h>`。`stdc_count_ones`・`stdc_bit_width`・`stdc_bit_ceil` など）、`isnan` などのマクロ
- **fenv**（2026-12-27）: 丸めの向き `fesetround`、例外の印 `fetestexcept`、`feholdexcept` など。スレッドは作ったスレッドの向きを受け継ぎ、アプリが終わると元に戻る。例外で止める `feenableexcept` は、CPU にないのでいつも失敗する。`printf`・`strtod` は丸めの向きを見ない（いつもいちばん近い値。glibc は見る）
- **time**: `time` `clock` `difftime` `localtime(_r)` `gmtime(_r)` `mktime` `tzset` `strftime` `gettimeofday` `clock_gettime` `clock_getres` `clock_settime` `settimeofday` `nanosleep` `clock_nanosleep`
- **ファイル**: `open` `close` `read` `write` `pread` `pwrite` `lseek` `unlink` `rmdir` `mkdir` `chdir` `getcwd` `stat` `lstat`（`stat` と同じ。シンボリックリンクはない） `fstat` `isatty` `access` `realpath` `utime` `utimes` `statvfs` `ftruncate` `truncate` `fsync` `fdatasync`、`fcntl` のレコードのロック（`F_SETLK` など。いつも取れる → 9.1）、`chmod` `fchmod` `chown` `fchown`（何もしない → 9.1）、`readlink`（いつも EINVAL）、`symlink` `link`（EPERM）、`opendir` `readdir` `closedir`（readdir は Linux と同じく最初に `.` と `..` を返す。2026-11-14 から）、`nftw` `ftw`（`<ftw.h>`。glibc と同じ。2026-11-27 から）、`fstatat`（`dirfd` の値か `AT_FDCWD` から。`dirfd` の値は `*at` の関数にだけ使える）、`futimens` `utimensat`（FAT が持つのは書き換えた日時だけ）、`lchown`（何もしない）、`mkfifo`（EPERM）、`scandir` `alphasort` `versionsort`（2026-12-13）、フォルダを `open(DIR, O_RDONLY)` で開ける（Linux と同じ。fstat・fsync・fchdir・`openat` などの土台に使える。read は EISDIR、書き込みで開くと EISDIR、フォルダでないものに `O_DIRECTORY` は ENOTDIR。2026-12-18）、`mkdirat`、`unlinkat`（`AT_REMOVEDIR`。フォルダに付けないと EISDIR。Monocs の `unlink`・`rmdir` はファイルとフォルダのどちらも消す）、`getpriority` `setpriority`（覚えるだけ）
- **プログラムの実行**: `system`（→ 6.4）
- **形だけのもの**: `getpid`（動かすたびに変わる番号）、`kill`（今のアプリにだけ送れる。→ 6.5）、`getpgrp`・`getsid`・`tcgetpgrp`（自分の番号）、`setsid`（EPERM。もうセッションの頭なので、Linux でシェルから始めたときと同じ）
- **プログラムの実行**: `popen` `pclose`（一時ファイルを使う。→ 6.4）
- **シグナル**: `signal` `sigaction` `raise` `sigprocmask` `sigpending` `sigsuspend` `pause` `psignal`、`sigemptyset` など（→ 6.5）
- **ロケール**: `setlocale`（→ 8.4 の近く、%ls の説明）。受け付ける名前は `C`・`POSIX` と、文字の種類が UTF-8 のもの（`C.UTF-8`・`ja_JP.UTF-8` など。どれも小数点などは C と同じ）だけで、ほかは NULL（Linux でその言語のロケールを入れていないときと同じ。2026-11-20 から）
- **端末**: `ioctl(fd, TIOCGWINSZ, &ws)`（`<sys/ioctl.h>` だけで `struct winsize` も使える。Linux と同じ。2026-11-14 から）、`tcgetattr` `tcsetattr` `tcflush` `tcdrain` `tcflow` `tcsendbreak` `tcgetsid` `tcgetwinsize` `tcsetwinsize` `cfget/setispeed` `cfget/setospeed`、`ioctl`（`TIOCGWINSZ` だけ）。`cfmakeraw` はない（フラグを自分で外す）
- **文字（UTF-8）**: `wcwidth`、`mbrtowc` `mbrlen` `mbtowc` `mblen` `wcrtomb` `wctomb` `mbstowcs` `wcstombs` `mbsinit`、`MB_CUR_MAX`（4）。Linux の UTF-8 のロケールと同じ（RFC 3629。U+10FFFF より大きいものは誤り）
- **その他**: `setjmp` `longjmp`、`errno`、`assert`、`strcasestr`、`basename` `dirname`、`err` `errx` `warn` `warnx` と v 版（`<err.h>`。BSD・glibc と同じ形。2026-12-13）
- **端末の型（termcap。2026-11-20）**: `tgetent` `tgetflag` `tgetnum` `tgetstr` `tgoto` `tputs` `tparm` `tiparm`（`<termcap.h>`）。端末はどれも xterm と同じに扱い、どの名前でも xterm-256color の値（Pi 5 の ncurses と同じ。文字列は terminfo の形）。環境変数 `TERM` の既定は `xterm-256color`
- **プロセスの関数（形だけ）**: `fork` `vfork` `execv` `execvp` `execve` はいつも -1（ENOSYS）、`wait` `waitpid` は -1（ECHILD）。Linux のプログラムがつながるように置いてある。別のプログラムは `system`・`popen` で
- **dup（2026-12-11）**: `dup` `dup2` `dup3`、`fcntl` の `F_DUPFD` `F_DUPFD_CLOEXEC` `F_GETFD` `F_SETFD`。Linux と同じく、dup した fd は読み書きの位置・`O_NONBLOCK` を分け合い、最後の fd を閉じたときに閉じる（ファイル・ソケット・pipe・epoll・timerfd・/dev/null）。`dup2(fd, 1)` で printf も含めて標準出力を向けられ、`saved = dup(1); … dup2(saved, 1)` で戻せる（0・2 も同じ。`close(0); dup(fd)`・`close(0); open(…)` は 0 を返す）。0〜2 の付け替えはアプリの間だけ（Linux で子のプロセスの dup2 が親に残らないのと同じく、終わったらシェルの向け先に戻る。アプリの中の `system()` の子は引き継ぐ）。FD_CLOEXEC は覚えるだけ（exec がない）。Linux と違うところ: dup が残っている間、閉じた元の番号は次の open に使われない（Linux は使う）、その番号への `dup2` は EBUSY、カーネルの中の `fopen` などは 0〜2 を返さない。確かめ: `sh tools/test/dup/run.sh`
- **socketpair（2026-12-13）**: `socketpair(AF_UNIX, SOCK_STREAM, 0, sv)` は同じプログラムの中（スレッドの間）の双方向の口（中身は pipe 2 本。64KB ずつ）。`send` `recv` `sendmsg` `recvmsg`（`MSG_DONTWAIT` `MSG_NOSIGNAL`）、`shutdown`、`poll` `select` `epoll`、`fstat` は `S_IFSOCK`、`SOCK_NONBLOCK` `SOCK_CLOEXEC`。`sendmsg` の `SCM_RIGHTS` で fd を渡せる（受け取った側は dup した新しい番号。Linux と同じく、fd を運ぶメッセージのところで 1 回の読み込みが切れる。受け取らずに読んだ fd・入りきらなかった fd は閉じて `MSG_CTRUNC`）。ないもの: `SOCK_DGRAM` `SOCK_SEQPACKET`（EOPNOTSUPP）、`MSG_PEEK`、`SCM_CREDENTIALS`。確かめ: `sh tools/test/sockpair/run.sh`
- **名前を付けた AF_UNIX（2026-12-18）**: `socket(AF_UNIX, SOCK_STREAM, 0)` と `bind` `listen` `accept` `accept4` `connect`（`struct sockaddr_un`、`<sys/un.h>`）。つながった口は socketpair と同じ（上の関数がみな使える）。同じプログラムのスレッドの間でも、アプリとサービス（コア 3）の間でも使える（サービスが `/tmp/x.sock` で待ち、アプリがつなぐ）。Linux と同じところ: パスの名前は `bind` でファイルができ、閉じても残る（もう一度 `bind` すると EADDRINUSE なので、先に `unlink`。/tmp は起動のたびに空になる）、ファイルがなければ `connect` は ENOENT・待ち受けがなければ ECONNREFUSED、頭が `\0` の名前（抽象の名前）はファイルを作らない、名前なしの `bind` は `\0` と 16 進の 5 文字、`listen(fd, n)` は n + 1 個までたまり、それを超えた待たない `connect` は EAGAIN、`getsockname` `getpeername` の形と長さ、つなぐ前の `read` は EINVAL・`write` は ENOTCONN。違うところ: ファイルはふつうのファイル（`stat` で `S_IFSOCK` にならない）。確かめ: `sh tools/test/unix/run.sh`（34 行が Linux と同じ）
- **pipe（2026-11-21）**: `pipe` `pipe2` は同じプログラムの中の pipe（自分自身・pthread のスレッドの間。poll で待つ間に自分を起こす self-pipe など）。64KB、待つ・`O_NONBLOCK`、書く口がなくなれば読む側は 0（poll は `POLLHUP` だけ）、読む口がなくなれば `EPIPE` と `SIGPIPE`、`fstat` は `S_IFIFO`、`FIONREAD`。ほかのプログラムへはつながらない（プロセスがない。→ 6.4）。128 個まで
- **fd の数（2026-11-21）**: ファイル・ソケット・pipe で fd 3〜255 を分け合う（`sysconf(_SC_OPEN_MAX)`・`RLIMIT_NOFILE` は 256）。`select` の `fd_set` は Linux と同じ `FD_SETSIZE` 1024（Monocs がアプリに `-DFD_SETSIZE=1024` を渡す。picolibc の既定は 64）
- **struct tm の `tm_gmtoff`・`tm_zone`（2026-11-21）**: glibc と同じ（`localtime`・`gmtime`・`mktime`・`timegm` が埋める。`gmtime` は 0 と "GMT"）
- **glibc と同じく `_GNU_SOURCE` で宣言されるもの（2026-11-21）**: `environ`（`<unistd.h>`）、`malloc_usable_size`（`<stdlib.h>` にも。glibc は `<malloc.h>` だけ）。`setuid` `setgid`（0 だけ成功）
- **そのほか（2026-11-20）**: `umask`（覚えるだけ）、`getgrgid` `getgrnam`（root だけ）、`setitimer` `getitimer`（ITIMER_REAL だけ。alarm と同じく、アプリが待っているところで届く）、`environ`、`_exit`、`<utime.h>` の `utime`。`struct winsize` は Linux と同じ形（`ws_xpixel`・`ws_ypixel` は 0）。`SSIZE_MAX` は `#if` に書ける
- **SQLite などが使うもの**（2026-11-20）:
  - `mmap` `munmap` `msync` `mprotect` `madvise`: `MAP_ANONYMOUS` は 0 で埋めたメモリ。ファイルは、確保したメモリに中身を読んだもの（`MAP_SHARED` で `PROT_WRITE` なら `msync`・`munmap` のときに書き戻す。書いたそばからファイルに見えるわけではなく、同じところを 2 回 mmap すると別々のメモリ）。`MAP_FIXED` はない。アプリが終わると消える（書き戻さない）。自分で作った機械語を動かすには `PROT_EXEC` を付ける（`mprotect` でも。書いた後に `__builtin___clear_cache`。2026-12-26 から、付けないと実行できない）
  - `getrusage`（`ru_utime` はアプリを始めてからの、アプリのコアの CPU 時間。`ru_maxrss` はアプリ用のヒープ。`<sys/resource.h>` は Linux と同じ形）、`getrlimit` `setrlimit`（開けるファイル 256、スタック 8MB、ほかは上限なし）
  - ユーザー: `getuid` `geteuid` `getgid` `getegid`（いつも 0）、`getpwuid` `getpwnam`（root だけ。ホームは /root）。`struct passwd` は picolibc の形（`pw_gecos`・`pw_passwd` はない）
  - `dlopen` `dlsym` `dlclose` `dlerror`（`<dlfcn.h>`）: 共有ライブラリはないので、`dlopen` はいつも NULL を返し、理由を `dlerror` で返す（読み込めなかったときの道で動く）
  - GCC の `__atomic_*`・`__sync_*` の組み込み関数（コンパイラ。→ 4.3）
- **Linux のプログラムがよく使うもの**（2026-11-14）:
  - 引数: `getopt` `getopt_long` `getopt_long_only`（`optind` は Linux と同じく 1 から。アプリごとに初めに戻る。「-」だけの語は glibc と同じくオプションでない: picolibc はオプションとみなすので、OS の表で包んでいる。2026-11-27）、`getsubopt`
  - 環境変数: `setenv` `unsetenv` `putenv`（アプリが終わると元に戻る。Linux で子のプロセスの変更が親に残らないのと同じ。`putenv` は文字列の写しを入れる。サービスは変えられない: `EPERM`）
  - 待つ: `sleep` `usleep`
  - 文字列: `strsep` `stpcpy` `stpncpy` `strlcpy` `strlcat` `memmem` `memrchr` `strchrnul` `strverscmp` `strsignal` `strerror_r`（GNU 版と POSIX 版） `explicit_bzero` `bzero` `bcopy` `index` `rindex` `ffs`
  - 書式・ストリーム: `asprintf` `vasprintf` `dprintf` `vdprintf` `open_memstream` `fmemopen`
  - その他: `qsort_r`（GNU 版と BSD 版）、`reallocarray`、`mkstemp`、`random` `srandom` `rand_r` `drand48` `srand48` `lrand48`、`ctime(_r)` `asctime(_r)` `timegm` `strptime`
  - パターン: `fnmatch`、`glob` `globfree`（Linux と同じ形の `glob.h`。結果は glibc と同じ）、`regcomp` `regexec` `regerror` `regfree`（POSIX の BRE・ERE。文字は UTF-8 で、`.` や `[^a]` は日本語の 1 文字に合う。`\|` `\w` `\<` `\b` と拡張形の `\1` は GNU と同じ。フォルダの木をたどるのは `ftw` `nftw` と `fts_open` `fts_read` `fts_children` `fts_set` `fts_close`（`<fts.h>`。カレントディレクトリは変えない）。結果は glibc と比べて確かめた（拡張形の頭の `*` と、回数でない `{` は、誤りにせず GNU の `grep -E` と同じに扱う）。`[あ-ん]` のような範囲も使える（glibc は C.UTF-8 では断る））
  - ワイド文字: `wcslen` などの文字列の関数、`wcsto*`、`wmem*`、`swprintf` `swscanf`、`fgetwc` `fputws` などの入出力（ファイルの中は UTF-8。glibc と違い、同じストリームに printf と fputws を混ぜてもよい）、`isw*` `towupper` `towlower`（glibc の C.UTF-8 と同じ表。日本語・ラテン文字なども）、`wcswidth`
  - printf の `%ls`・`%lc`（2026-11-14 から）: Linux と同じく、ロケールが UTF-8 のときだけ日本語などを UTF-8 で出す（「C」のロケールでは ASCII だけ）。アプリは Linux と同じく「C」で始まり、`setlocale(LC_ALL, "")` で環境変数 `LC_ALL`・`LC_CTYPE`・`LANG` の順に選ぶ。Monocs の既定は `LANG=C.UTF-8`。`mbrtowc`・`wcrtomb`・`fputws` などはロケールを見ず、いつも UTF-8
  - 文字コードの変換 `iconv_open` `iconv` `iconv_close` は、Linux と違って `-liconv` が要る（Makefile なら `LDLIBS = -liconv`。付け忘れると案内が出る。2026-12-26 にカーネルから `/usr/lib/iconv` に出した）: UTF-8・UTF-16・UTF-32・UCS-2・UCS-4・WCHAR_T、ASCII、ISO-8859-1〜16、CP1250〜1254・1256・1257、KOI8-R・U、IBM437・850・866、SJIS（Shift_JIS）・CP932（Windows-31J）・EUC-JP・ISO-2022-JP。名前と別名（`utf8`・`SHIFT_JIS`・`latin1` など）、誤りのときの位置と errno、BOM、`//IGNORE` は glibc と同じ（すべての文字で比べた: `sh tools/libc/test_iconv.sh`）。違うところ: `//TRANSLIT` は書けない文字を `?` にするだけ（glibc は「€」を「EUR」になど）。中国語・韓国語の符号、CP1255・CP1258、UTF-7 はない
  - 動きは Linux（glibc）と比べてある: `sh tools/test/linuxapi.sh`
- **curses**（`-lncursesw`。8.4）、**Monocs 独自**（`monocs.h`。下の 5.3）

### 5.2 ない（よく使うのに無いもの）

`ualarm`、本物の `fork`・`exec*`（形だけ。→ 5.1）、`memalign`、`iconv` の中国語・韓国語の符号、共有ライブラリの読み込み（`dlopen` は形だけ。→ 5.1）、AF_UNIX の `SOCK_DGRAM`・`SOCK_SEQPACKET`（→ 11.1）。

対処: 小さなものは自分で書く。どうしても OS 側に要るなら、カーネルの `os/api/api.def` に足してカーネルを作り直す（picolibc にあるものなら 1 行。OS の変更なので相談のうえで）。

### 5.3 Monocs 独自の関数（`#include <monocs.h>`）

| 分類 | 関数 |
|---|---|
| 時間 | `timer_ticks()`（100Hz）、`timer_now_us()`、`timer_delay_us(us)` |
| LED | `led_set(on)`（OS の点滅は止まり、アプリが終わると戻る） |
| 端末 | `monocs_term_size(&rows, &cols)`、`monocs_term_cols()`、`uart_putc`、`uart_getc`、`uart_has_input` |
| TCP・UDP | `monocs_tcp_listen/listen_addr/accept/connect/send/recv/close/netif/peer`、`monocs_resolve`（名前から IP アドレス）、`monocs_udp_open/sendto/recvfrom/close`（11 章） |
| 日時 | `monocs_set_timezone(分)`、`monocs_clock_known()` |
| マルチコア | `monocs_cores()`、`monocs_core_start(core, fn, arg)`、`monocs_core_wait(core)`、`monocs_mutex`・`MONOCS_MUTEX_INIT`・`monocs_mutex_lock/unlock`（10 章） |
| SD カード | `monocs_disk_read/write/sync/discard`、`monocs_reboot`（ファイルシステムを壊しうる。普通は使わない） |
| コンソールの写し | `monocs_console_open/close/read/input/set_size`（telnet のサービス用） |
| システムの様子 | `monocs_sysstat`（コアごとの眠っていた時間・割り込みの数・様子、メモリ、サービスごとの時間、温度。`/usr/bin/top` が使う） |
| シェルの 1 行を動かしてもらう | `monocs_rexec_start/read/write/write_eof/status/release`、端末を付けるなら `monocs_rexec_start_tty/set_size`（sshd の exec 用。シェルがプロンプトで待つ間に動かす。出力・入力は輪で受け渡す） |
| コンパイラ | `monocs_cc(argc, argv)`、`monocs_ld(argc, argv)`（シェルの cc・ld と同じ。セルフホストのビルド用）、`monocs_cc_cache(on)`（on の間、読んだヘッダーを `monocs_cc` の間で使い回す。たくさんの .c をコンパイルするとき。その間にヘッダーを書き換えないこと）、`monocs_cc_load(name, text, flags)`・`monocs_cc_symbol(handle, 名前)`・`monocs_cc_unload(handle)`（C のソースをその場でコンパイルして、動いているプログラムの中に読み込む。`/usr/bin/basic` が使う。main から。読み込んだ C から OS の関数は名前で呼べるが、呼んだプログラムの関数・変数は番地で渡す。`_Thread_local` の変数は使えない） |


---

## 6. 実行のしくみと終わり方

### 6.1 動き方

1. シェルがソースをコンパイルし（キャッシュがあれば読むだけ）、または実行ファイルを読み込み、メモリの上で OS の関数とつなぐ（外の名前は OS API の表から探す）。
2. コア 0 で `main(argc, argv)` を呼ぶ。アプリはカーネルと同じスタック（8MB）を使う。
3. 終わったら（下の 6.2 のどれでも）シェルに戻る。

### 6.2 終わり方

| 終わり方 | 動き |
|---|---|
| `main` から戻る / `exit(n)` | 終了状態は戻り値 / n |
| 例外（NULL、変な番地、スタックのあふれなど） | `*** program stopped by exception: 原因 (address 番地)` と、止まった関数・ソースの行を標準エラーに出す。終了状態は 139（Linux のシェルで SIGSEGV のときと同じ）。レジスタの値（ESR・ELR・FAR、x0〜x30）は `dmesg` に残る |
| Ctrl-C | `^C at 番地, called from ...` を表示して止まる（Ctrl-C はタイマー割り込み（10ms ごと）で気づく。割り込みを止めて無限ループすると止められない）。終了状態は 130（Ctrl-\ は 131） |
| シェルの `timeout 秒 コマンド` の期限 | SIGTERM（`-s` で変えられる）が届く。関数を登録していなければ、何も表示せずに止まる（Ctrl-C と同じしくみ）。関数は、コア 0 が待つところ（sleep・入力・ソケットの待ちなど）で呼ばれる。`-k 秒` を付けると、その時間の後は必ず止まる。`timeout` の終了状態は 124 |
| curses の `raw()` の間、termios で `ISIG` を外した間 | Ctrl-C はキーとして届く。止めるのは Ctrl-\ |

止めるのを後回しにする場面: OS や C ライブラリのロックを持っている間（malloc、ファイル操作の途中）、アプリから呼んだコンパイル（`monocs_cc`）の途中。終わり次第止まる。

### 6.3 終わったときに OS がすること

- ほかのコアで動かした関数を止める。
- 開いたままのファイル・ディレクトリ・TCP/UDP の接続を閉じる（サービスのものは閉じない）。
- 端末のモード（代わりの画面、マウスなど）を、アプリが始まったときのものに戻す（endwin を呼ばずに終わっても）。
- **アプリ用のヒープを丸ごと捨てる**（7.2）。

`atexit` で登録した関数は、`main` から戻ったとき・`exit` のときに、登録の逆の順に呼ばれる（32 個まで。2026-11-14 から）。例外・Ctrl-C で止まったとき、`_Exit`・`abort` のときは呼ばれない。

`main` から戻ったとき・`exit` のときは、`fclose` していない FILE の中身も書き出される（Linux と同じ。2026-12-24 から）。例外・Ctrl-C で止まったとき、`_exit`・`abort` のときは書き出されない。`fflush(NULL)` も、開いている FILE をすべて書き出す。

しないこと: SD カードへの書き出しは待たない（約 1 秒後。→ 9.3）。

### 6.4 プロセスがないことの帰結

- `fork`・`exec` は使えない。
- `popen("コマンド", "r")`・`popen("コマンド", "w")`（2026-11-14）: Monocs のパイプと同じくメモリの中の一時ファイル（`/dev/tmp/.popenN`）を使う。`"r"` はその場でコマンドを最後まで動かして出力を読む（コマンドと同時には動かない）。`"w"` は書いたものを `pclose` のときにコマンドの標準入力にして動かす。`pclose` は `system()` と同じ形の終了状態。
- `system("コマンド")`（2026-11-14）: シェルの 1 行（`ls -l`、`less +g -- 'FILE'`、`a | b`、`&&`、リダイレクトなど）を動かし、終わるまで待つ。戻り値は Linux と同じ形（`WEXITSTATUS(r)` で終了の値。例外で止まったときは 139、Ctrl-C は 130、コマンドがないときは 127。2026-11-15 までは止まったときは 1）。`system(NULL)` は 1。
  - 動かしたプログラム（子）は、呼んだアプリ（親）の中で入れ子に動く。親の malloc したもの・開いたファイル・curses の画面・端末の設定・カレントディレクトリはそのまま残り、子が終わると戻る（子の chdir は親に残らない）。子のメモリ・ファイル・接続は子が終わると捨てる。入れ子は 8 段まで。
  - curses のアプリは ncurses と同じく `def_prog_mode(); endwin(); system(...); reset_prog_mode(); refresh();` で画面を明け渡して戻る。
  - Ctrl-C は子だけを止める（親は system から戻って続く）。子を動かす前のシェルの解析・コンパイルの間は、Ctrl-C は子の始まりまで待たされる。
  - 子の `cd`・`export`・`setenv` は、親に残らない。
  - コア 0 のアプリからだけ（ほかのコアの仕事・サービスからは -1、errno は ENOSYS）。
- アプリが `chdir` しても、終わるとシェルのカレントディレクトリは元に戻る（Linux と同じ。2026-11-14 から。それまではシェルに残った）。
- シェルのパイプ（`a | b`）は、a を最後まで動かしてメモリの中の一時ファイル（`/dev/tmp`。16MB を超えた分だけ SD カードの `/tmp`）に書き、それを b が読む（MS-DOS と同じ）。同時には動かない。
- アプリが `setenv` などで変えた環境変数は、アプリが終わると元に戻る（シェルには残らない。Linux と同じ）。今あるのは `PATH`（`/root/apps:/usr/bin`）、`HOME`（`/root`）、`TZ`（例 `JST-9`）など。`TZ` はいつも POSIX の形（`JST-9`）で入っている（Linux はふつう `TZ` がなく /etc/localtime）。IANA の名前（`Asia/Tokyo`）だけを読むプログラム（QuickJS の Intl など）は、`TZ` がそのまま名前として使われて違う時刻になるので、`env -u TZ` で動かす（そのときは UTC）。シェルの `export` で変え、残すなら `/root/.profile` に書く。
- アプリの static・グローバルの変数は、動かすたびに初期値から始まる（前の実行の値は残らない）。残したいものはファイルに書く。

### 6.5 シグナル（2026-11-14）

- `signal`・`sigaction` で関数を登録できる。アプリを始めるときはすべて `SIG_DFL`（`system()` の子が終わったら親の登録に戻る）。
- 届くもの: Ctrl-C（SIGINT。raw でないとき）、画面の大きさが変わったとき（SIGWINCH。→ 8.3）、`raise`・`kill(getpid(), sig)`（その場で）、`alarm`・`setitimer`（SIGALRM）、`timeout`（SIGTERM など）。子の終わり（SIGCHLD）、ほかから送られるものはない。
- **関数が呼ばれるのは、アプリが待っているところ**（キー入力・`sleep`・ネットワークの待ちなど）。割り込みの中からは呼ばない。待たずに計算し続けるアプリには、Ctrl-C を押しても届かない（Ctrl-\ で止める）。
- 待っていた読み込み（`read`・`getchar`・`fgets` など）は、`signal()` で登録した関数や SA_RESTART を付けた関数なら、呼んだ後も読み続ける。SA_RESTART なしの `sigaction` なら、何も読んでいなければ -1、EINTR で戻る（Linux と同じ）。`sleep`・`nanosleep` は Linux と同じく、関数を呼んだら残りを返して早く戻る（`nanosleep` は -1、EINTR）。
- `SIG_IGN` にすると、Ctrl-C を無視する。Ctrl-\ は、登録に関係なくいつもアプリを止める（Linux の SIGQUIT の既定と同じ。逃げ道）。
- 既定の動き（`SIG_DFL`）は Linux と同じ: SIGCHLD・SIGWINCH・SIGURG・SIGCONT は無視、ほかはアプリを終わらせる（シェルの $? は 128 + 番号。system() の戻り値は Linux（dash）と同じ: `system("./prog")` の prog がシグナルで終わっても、中のシェルはふつうに終わるので WIFEXITED で 128 + 番号、`kill -TERM $$` のようにシェルがシグナルで終わったときと、Ctrl-C・Ctrl-\ で中のコマンドを止めたときは WIFSIGNALED・WTERMSIG。2026-12-18）。例外・Ctrl-C で止まった知らせ（「*** program stopped by exception」・その場所）は標準エラーに出る（Linux のシェルの「Segmentation fault」と同じく、`> FILE` に混ざらない）。
- シグナルの番号は picolibc のもの（SIGINT 2・SIGTERM 15・SIGWINCH 28 は Linux と同じ。SIGUSR1 30・SIGUSR2 31・SIGCHLD 20 は違う）。名前で書けば問題ない。
- `sa_flags` の `SA_SIGINFO`（`si_signo`）・`SA_RESETHAND`・`SA_NODEFER`、`sa_mask`、`sigprocmask` での一時的な止め（止めている間に届いたものは、止めるのをやめたときに渡す）が使える。

---

## 7. メモリ

### 7.1 大きさ

- アプリが使えるヒープは、実機で最大 約 370〜390MB（全体 約 400MB からカーネルの使用分を引いたもの）。足りなければ malloc は NULL。
- static の大きな配列も、同じ約 400MB の中から取る（プログラムを始めるとき。足りなければ `link error: out of memory` で始まらない）。
- malloc は TLSF（O(1) で速い）。境界は 16 バイト。

### 7.2 アプリ用のヒープ（終わったら丸ごと捨てる）

- アプリの実行中（コア 0〜2 のアプリの仕事）の malloc は、カーネルとは別の「アプリ用のヒープ」から取る。アプリが終わったら丸ごと捨てるので、free し忘れても次のアプリに影響しない。
- 捨てた領域は 0 で塗る（終わってから次のアプリまで、アプリが使った 1MB あたり約 0.65ms。300MB で約 0.2 秒）。
- アプリ用が足りなくなったら、カーネル用の空きからも取る（それもアプリの終わりに解放する）。
- `free` はどちらのヒープのものでもよい（番地で判断する）。どちらのものでもない番地を free すると `free: invalid pointer ... (ignored)` と出して無視する。
- 注意: アプリが終わった後まで残るもの（サービスのデータなど）を、アプリから作ることはできない。

### 7.3 境界をそろえた確保

`aligned_alloc`・`posix_memalign` は使える（2026-12-04 から）。`memalign` はない。使わないなら余分に取ってそろえる:

```c
void *raw = malloc(size + 63);
void *p = (void *)(((uintptr_t)raw + 63) & ~(uintptr_t)63);   // 64 バイト境界。free するのは raw
```

### 7.4 スタック

- アプリは 8MB のスタック（カーネルと共用）。いちばん下の 64KB は触ると例外になる「ガードページ」で、再帰が深すぎると `*** stack overflow` と出て止まる。
- **64KB より大きな局所変数（配列・VLA）は、ガードページを飛び越えて下のメモリを壊すことがある**（捕まえられない）。大きなものは malloc か static にする。
- コア 1〜3 で動く関数も、それぞれ 8MB のスタック（同じくガードページ付き）。

### 7.5 守られるもの・守られないもの

- 例外で止まるもの: NULL（0 番地のページ）、コード・定数への書き込み（カーネルのものも、プログラムの文字列リテラル・`const` も）、ヒープ・スタック・変数に置いた機械語の実行（`mprotect` の `PROT_EXEC` で許せる）、スタックのあふれ（ガードページ）、プログラムの変数の前後と、使っていないメモリの大部分、実機に RAM がない番地。
- 守られないもの: カーネルのデータ・使っているヒープへの誤った書き込み、となりの変数や malloc したものへのはみ出し（静かに壊れることがある）。アプリは EL1 なので、わざとなら何でもできる。おかしくなったら `reboot`。

---

## 8. 入出力とコンソール

### 8.1 出力

- `stdout`・`stderr` はバッファなしで、書いたらすぐ端末に出る（`fflush` は要らない）。`'\n'` は `"\r\n"` にして送る。
- 端末は USB シリアル（`/dev/ttyACM0`）・UART（3Mbps）・telnet のどれでもよく、同じ出力がすべてに出る。表示は xterm 互換のエスケープシーケンス（ANSI）で行う。
- 速さの目安（実機）: USB で 200KB の表示が約 0.05 秒、UART で約 0.5 秒。大量に出すと、その分待つ。
- シェルのリダイレクト（`>`、`>>`、`2>`、`2>&1`、`/dev/null`）とパイプは stdout をファイルに向ける。`stderr` はリダイレクトしなければいつも画面。`isatty(1)` で向け先がわかる（stderr は `isatty(2)`。2026-11-21 から、`2>`・`2>&1`・ssh のコマンドの間は 0。それまではいつも 1 だった）。
- `/dev/null`・`/dev/zero`・`/dev/urandom`（`/dev/random` も同じ。乱数の回路から。約 110KB/s）はアプリからも開ける（`fopen`・`open`。書いたものは捨てる）。ほかの `/dev` は `/dev/tty` だけ。
- 複数のコアから同時に出力すると、文字の単位で混ざることがある。

### 8.2 入力（Linux の端末と同じ。termios）

2026-11-12 から、アプリの stdin（端末から読むとき）は Linux の端末の既定と同じに動く（POSIX の termios。`os/libc/termios.c`）。

- **既定（`ICANON`・`ECHO`・`ICRNL`・`ISIG`）**: 打った文字を表示し、Backspace（127。^H も）・Ctrl-U（行を消す）・Ctrl-W（単語を消す）で直せる。Enter で 1 行が確定し、`'\n'` 付きで届く。行の頭の Ctrl-D は EOF（途中なら、そこまでを改行なしで渡す）。**`fgets`・`scanf`・`getline` がそのまま使える**。日本語（UTF-8）も 1 文字ずつ消せる（全角は 2 桁分）。矢印キーなどは `^[[A` のように表示され、行にそのまま入る（Linux と同じ）。
- **キーを 1 つずつ受け取る（ゲーム、TUI など）**: Linux と同じく `ICANON` と `ECHO` を外す:

```c
#include <termios.h>
#include <unistd.h>

struct termios saved, raw;
tcgetattr(STDIN_FILENO, &saved);
raw = saved;
raw.c_lflag &= ~(tcflag_t)(ICANON | ECHO);   // 1 文字ずつ、表示なし
raw.c_cc[VMIN] = 1;                          // 1 文字来るまで待つ（0 にすると待たない）
raw.c_cc[VTIME] = 0;                         // VMIN = 0 なら、待つ時間（0.1 秒単位）
tcsetattr(STDIN_FILENO, TCSANOW, &raw);
int c = getchar();                           // Enter は '\n'（ICRNL を外すと '\r'）。矢印は ESC [ A〜D
tcsetattr(STDIN_FILENO, TCSANOW, &saved);    // 戻す（戻さずに終わっても、OS が既定に戻す）
```

- `ISIG` も外すと、Ctrl-C はキー（3）として届き、アプリを止めるのは Ctrl-\ になる。
- `VMIN`・`VTIME` は POSIX と同じ意味（`VMIN = 0, VTIME = 5` なら 0.5 秒待って、何も来なければ `read` は 0）。
- 出力の `OPOST`・`ONLCR`（`'\n'` を `"\r\n"` にする。既定はあり）も効く。
- 端末の設定は、アプリが終わると既定に戻る。前のアプリが読み残した入力（`scanf` が押し戻した文字など）も、次のアプリには渡さない。
- キー入力の値: Enter は `'\n'`（`ICRNL` を外すと `'\r'`）、Backspace は 127、Esc は 27、矢印は `ESC [ A`〜`D` の 3 文字、日本語は UTF-8 のバイト列。
- シェルのリダイレクト（`app < file`、パイプ）で stdin がファイルのときは、ファイルの中身がそのまま来て、終わりで EOF。`isatty(0)` で区別できる（端末の設定は効かない。`tcgetattr` は ENOTTY）。
- キー入力を待つ間、コア 0 は眠る（電気を使わない）。待たずに調べるなら `uart_has_input()`、または `VMIN = 0, VTIME = 0`。
- curses は端末を自分で扱う（`raw()`・`cbreak()`・`noecho()` など。termios とは別）。

### 8.3 端末の大きさ

Linux と同じく `ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws)`（`ws.ws_row`・`ws.ws_col`）か `tcgetwinsize`。中身は `monocs_term_size(&rows, &cols)` と同じで、端末に問い合わせる（`ESC [ 6 n`）。答えがなければ 24 行 80 桁で false。telnet なら、つないだ端末が知らせた大きさ（ウィンドウを変えると変わる）。USB シリアル・UART の端末は大きさの変更を知らせてこないので、`SIGWINCH` の関数を登録したアプリがキーなどを待っている間、Monocs が 1 秒ごとに聞き（`ESC [ 18 t`）、変わっていたら `SIGWINCH` を届ける（2027-01-01 から）。画面に出し続けている間は聞かず、答えない端末には 3 回でやめる。

### 8.4 curses（端末の画面を描くアプリ）

curses は本物の ncurses 6.6（/usr/lib/ncursesw）だけ（2026-12-15 から。それまでカーネルにあった ncurses 互換の小さな curses は消した。docs/simplify.md の B1）。Linux と同じく `-lncursesw` を付けてつなぐ（`-lncurses`・`-ltinfo`・`-ltinfow` も同じ。Makefile の `LDLIBS`・`compile_flags.txt`・`run -lncursesw`）。付け忘れると、`curses.h` が見つからないエラーに「-lncursesw を付ける」案内が付く。
- `<curses.h>`・`<ncurses.h>`・`<ncursesw/curses.h>`・`<term.h>` が使え、窓（`newwin`・`subwin`・`derwin`・pad）・スクロールなど、panel 以外の ncurses の全部が使える（Linux の ncurses のプログラムがそのまま動く。例: GNU nano、mi、fd、less、top）。
- `raw()` の間は Ctrl-C がキーになり、Ctrl-\ でアプリが止まる（termios の ISIG を外すのと同じ）。
- `def_prog_mode(); endwin(); system(...); reset_prog_mode(); refresh();` で画面を明け渡して戻る（→ 6.4）。
- endwin を呼ばずに終わっても（例外・Ctrl-\・timeout でも）、OS が端末のモード（代わりの画面・マウス・括弧付き貼り付け・キーパッド・カーソル）を、アプリが始まったときのものに戻す（os/kernel/contap.c の term_modes_restore）。
- 例: `samples/curses_demo.c`、`/usr/bin/less`、`/usr/bin/top`、エディタ mi（`/root/apps/mi`）。
- 標準入力がパイプ・ファイルのとき（`ls | less`）は、Linux と同じくキーを `/dev/tty` から読む（`newterm(NULL, stdout, fopen("/dev/tty", "r"))`。`/dev/tty` は 2026-12-15 から。端末そのもので、リダイレクトに関係なく読み書きする）。
- 端末の記述は xterm-256color だけをライブラリに組み込んでいる（Monocs に terminfo のデータベースはない。`TERM` がほかの名前でも xterm-256color として動く）。
- ワイド文字の関数（`get_wch`・`add_wch`・`mvaddwstr` など）は、ncurses と同じく `_XOPEN_SOURCE_EXTENDED`（か `_XOPEN_SOURCE` 500 以上、`NCURSES_WIDECHAR`）を定義したときに宣言される。
- 初めて使うときは ncurses の 162 ファイルをコンパイルする（実機で十数秒。2 回目からキャッシュ）。
- ncurses は `fileno(stdout)` の fd で端末を設定するので、標準入力・出力が端末のときに使う（Linux と同じ）。

### 8.5 絵と 3D（raylib）

本物の raylib 6.2（`-lraylib`。/usr/lib/raylib）。絵は raylib の CPU の描画（rlsw）がメモリに描き、変わった所だけを端末に送る。raylib の関数は変えていないので、Linux・Windows の raylib のプログラムがそのまま動く（下のものを使わなければ）。例は `samples/raylib/`。
- **端末**: Sixel を出せるかを端末に聞いて決め、出せなければ「▀」の文字と 24 ビットの色で（1 文字が横 1 点・縦 2 点）。環境変数 `RAYLIB_TERMINAL=sixel|blocks|none` で決められる（none は何も出さない）。シリアル（USB・UART）でも動くが、画面の大きさが変わったことはわからない。
- **大きさ**: 窓は端末のまん中に出る。入りきらない大きさなら縮める。端末いっぱいにするには `InitWindow(0, 0, "")`。端末の大きさに付いていくには `FLAG_WINDOW_RESIZABLE`。
- **速さ**: `SetTargetFPS(60)` でよい。端末が描くのに追いつかない間は絵を飛ばし、プログラムは待たせない。実機で 640×400 の 1 枚は、図形と文字で約 2 ms、かんたんな 3D で約 5 ms、約 3 万面の 3D で約 35 ms（送るまで。3 コアを使う）。画面いっぱいに写真のような絵や模様が動くと、1 枚が 300 KB ほどになり、ssh で送る速さ（約 1.6 MB/秒）で決まって 5 コマ/秒ほどになる。描いた所だけを消して比べるので、毎回画面全体に絵を張るより、`ClearBackground` の後に要るものだけを描くほうが速い。色は 1 枚 256 色まで（超えたら近い色と点の混ぜ合わせで）。
- **キー**: キーを離したことを知らせる端末（Windows Terminal・postty。win32-input-mode）では、`IsKeyDown` も 2 つのキーの同時押しも本物と同じに動く。ほかの端末は知らせないので、届き方から作っている: 押し続けは、端末のキーの繰り返しが始まるまで（約 0.5 秒）途切れて見え、同時押しはわからない（Shift・Ctrl・Alt と組み合わせたキーはわかる）。
- **終わり**: ESC（`SetExitKey` で変えられる）か Ctrl-C で `WindowShouldClose()` が真になる。それを見ないプログラムは、もう一度 Ctrl-C で終わる。
- **使えないもの**: 音（関数は呼べるが鳴らない。短い音なら、端末に鳴らしてもらう命令 DECPS を printf で送れる: `samples/raylib/block.c`）、シェーダー、ゲームパッド、クリップボード。初めから入っている字は英数字だけ（日本語は `LoadFontEx` で TTF を読む）。
- `printf` は絵を崩すので、`TraceLog` を使う（絵を出している間はためておき、終わってから標準エラーに出る。既定は WARNING 以上）。
- 初めて使うときは raylib をコンパイルする（実機で約 4 秒。2 回目からキャッシュ）。

### 8.6 結果をグラフで見る（mdv）

計算した結果をマークダウンの ` ```mermaid ` の形で `printf` で書き出し、`mdv` に渡すと、グラフで見られる。

````c
printf("```mermaid\nxychart-beta\n    x-axis [1月, 2月, 3月]\n    bar [%d, %d, %d]\n```\n", a, b, c);
````

```sh
./myprog | mdv
```

- 描けるのは円グラフ（`pie`）と、棒グラフ・折れ線（`xychart-beta` の `bar`・`line`）。書き方の見本は `/usr/share/samples/charts.md`、プログラムの例は `samples/chart.c`（`run /usr/share/samples/chart.c | mdv`）。
- `mdv` はプログラムが終わってから表示する（動いている途中の値を描き直す使い方はできない）。

---

## 9. ファイル

### 9.1 FAT32 の性質

- **大文字と小文字を区別しない**（`/Hello.TXT` と `/hello.txt` は同じファイル）。表示は作ったときの名前。
- 長い名前（255 文字まで）・日本語の名前は使える。パーミッション・所有者・シンボリックリンク・ハードリンクはない。`stat` の `st_mode` はいつも 0644（ディレクトリは 0755）。`chmod`・`chown` は、ファイルがあれば何もせずに成功する（Linux の vfat の quiet と同じ。読み出し専用の属性は `fatattr`）。
- `stat` の `st_ino` は、絶対パス（小文字にそろえたもの）のハッシュ（`st_dev` は 1）。同じファイルなら同じ、違うファイルならまず違う番号（SQLite はこれで同じファイルかを決める）。名前を変えると番号も変わる（Linux と違う）。
- ファイルの終わりより先への `lseek` は、大きさを変えない（POSIX と同じ）。そこで `write` すると、間は 0 になる。`ftruncate` で長くしたところも 0。
- `fcntl` のレコードのロック（`F_SETLK`・`F_SETLKW`・`F_GETLK`）は、いつも取れる（`F_GETLK` は `F_UNLCK`）。POSIX のロックはプロセスごとで、同じプロセスのロックはぶつからない。Monocs のアプリは 1 つなので、ぶつかる相手がいない。
- `fsync` は、そのファイルとたまっている書き込みを、SD カードに書き出してから戻る（下の 9.3 の 1 秒を待たない）。`sync()` は、書き込みで開いているすべてのファイルとたまっている書き込みを書き出す（2026-12-04 から）。
- カードがいっぱいのとき: `write`・`fflush`・`fclose` が失敗し、`errno` は `ENOSPC`（Linux と同じ）。`fwrite`・`printf` は中にためるだけで成功することがあるので、**保存したら `fclose` の戻り値を見る**。標準出力をファイルに向けていて、書けないまま 0 で終わろうとしたら、カーネルが「NAME: write error: …」と出して終了の値を 1 にする（Linux と違うところ）。
- 電源を急に切ったとき（2026-12-04 に、実機で電源を抜く・書き出しの途中を含むリセット、Linux の模擬ですべての切れ目を試した。tools/test/power）: fsync が戻ったものは残る。「PATH.tmp に書いて rename」で置き換えたファイルは、fsync してもしなくても、古いか新しいかのどちらかが丸ごと残る。fsync していない新しいファイルは、ないか、大きさ 0 で残ることがある。fsync の後に足した分は消える（最大 1 秒分）。SD カードへの書き出しは、ファイルの中身 → FAT（新しく使うクラスタ）→ フォルダ → FAT（空いたクラスタ）の順に書くので、FAT は壊れない。残りうるのは場所が無駄になるだけのもの: どのファイルにも属さないクラスタ（`fsck.fat -n` の「belong to no file (lost)」）、ファイルの鎖が大きさより 1 クラスタ長い（「has N clusters but its size needs M」。中身は大きさまで正しく読める。そのファイルを消すか書き直すと戻る）、2 つ目の FAT が少し古い（「the FATs differ」。FatFs は 1 つ目だけを使う）。これらは `fsck.fat -a` で直せる（動いたままでよい。直す間はファイルの操作が数秒待つ）。
- 日時は 2 秒単位、地方時（TZ）。日時が合う前に書いたファイルは 2026-01-01 00:00 になる。
- 同時に開けるファイルは、ソケット・パイプと合わせて 253 個（fd 3〜255。Linux と同じく、空いているいちばん小さい番号から。アプリの FD_SETSIZE は Linux と同じ 1024）、ディレクトリは 32 個。超えると開けない（errno は EMFILE）。シェルのリダイレクト（`> file`）は、向け先のファイルに fd を 1 つ使う（Linux は dup2 で fd 1 に付け替えるので使わない）。
- `rename` は POSIX と同じく、行き先のファイルを置き換える（安全に書き換えるなら「`PATH.tmp` に書いて `rename`」）。

### 9.2 読み出しのキャッシュ

- **読み出し専用で開いたファイル（4MB まで）は、最初に全体を読んでメモリに置く**（合計 64MB まで）。2 回目からは SD カードを読まない。最初の open は、ファイル全体を読む分だけ時間がかかる。
- ほかの fd で書いたものは、読み出し専用で開いている fd からも見える（Linux と同じ。2026-11-20 から。書いた fd の write・close・fsync・ftruncate の後、読む側の次の read・lseek・fstat で読み直す）。書き込みで開く・削除・名前の変更で、そのファイルのキャッシュは捨てる。削除・名前の変更の前に開いていた fd は、前の中身のまま読める。
- `O_APPEND` で開いた fd の write は、いつもファイルの終わりに書く（POSIX と同じ。前は開いたときだけ終わりに移していた）。
- ないファイルを探した結果も覚えている（同じものを何度探しても速い）。
- SD カードを PC で書き換えたら、Monocs を再起動すること（キャッシュが古いまま残るため）。

### 9.3 書き込み

- 書き込みはいったんメモリにためて、**最初の書き込みから約 1 秒後**（サービスのコアが裏で書く。その間もプログラムは待たない。2026-12-29）と、`sync`・`fsync` のときにまとめて SD カードに書く。**アプリの終わりには書き出しを待たない**（2026-12-03 から。Linux と同じ）。**電源が切れると、書き出す前の分（最大 約 1 秒）は失われる**。大事なものを書いたら、アプリの中で `fsync`（Linux と同じ書き方。そのファイルとたまっている書き込みを書き出してから戻る）か、シェルで `sync`。消したファイル・置き換えたファイル（rename の行き先）の、まだ書いていない分は SD カードに書かない（一時ファイルを書いて消すのは安い）。電源を切るときは、シェルで `poweroff`（書き出して止まる。電源を入れ直すと起動する）。
- 速さの目安（実機）: 小さなファイルの作成は 1 つ 0.1ms ほど、大きなファイルの書き込みは数 MB/s。

### 9.3.1 止まったとき・固まったとき（2026-11-20）

- カーネルが止まると（カーネルの中の例外など）、表示の 5 秒後に自分で再起動する。割り込みが止まって固まると、ウォッチドッグが約 16 秒で再起動する。アプリの例外・Ctrl-C は今までどおりアプリだけが止まる。
- 次の起動の `dmesg` の頭に「previous boot: …」（前の起動の終わり方）。ふつうに終わらなかったときは、止まる直前の記録が `/var/log/dmesg.crash` に残る（RAM に残っていたもの。電源を切ると消える）。
- 止まった様子を UART やデバッガで見たいときは、先にシェルで `watchdog off`。

### 9.4 SD カードを直接

`monocs_disk_read/write` は区画をそのまま読み書きする（FAT を壊しうる。HTTP のサービスの区画の取り出し・書き戻しのためのもの）。普通のアプリは使わない。

---

## 10. マルチコア

```c
#include <stdio.h>
#include <monocs.h>

static void work(void *arg) { int *n = arg; *n = 42; }

int main(void)
{
    int result = 0;
    if (monocs_cores() > 1 && monocs_core_start(1, work, &result))
        monocs_core_wait(1);        // 例外・中断なら false
    printf("%d\n", result);
    return 0;
}
```

- `monocs_cores()` は使えるコアの数（コア 0 を含む）。サービスが動いているとコア 3 はサービス用なので 3。
- `monocs_core_start(core, fn, arg)` でコア 1〜3 に関数を任せ、`monocs_core_wait` で待つ。まだ動いているコアや、サービス用に取ってあるコア 3 に頼むと、待たずに false を返す（任せられなかったら、自分で計算するなどの代わりを用意する）。
- ほかのコアの関数からも printf・malloc・ファイル操作を呼べる（C ライブラリと VFS の中はロックで守っている）。errno、strtok・rand などの状態はコアごと。
- 自分のデータを守るロックは `monocs_mutex`（`static monocs_mutex m = MONOCS_MUTEX_INIT;`、`monocs_mutex_lock(&m)`、`monocs_mutex_unlock(&m)`）。C11 のアトミック（`<stdatomic.h>`）も使える。
- アプリが終わると（Ctrl-C・例外でも）、ほかのコアの関数は止められる。
- ほかのコアで例外が起きたら、内容を表示してそのコアだけ止まり、`monocs_core_wait` が false を返す。
- 2 つのコアが同じ 64 バイトのキャッシュラインに書くと遅くなる（フォールス・シェアリング）。コアごとのデータは 64 バイトずつ離して置く。
- 例: `samples/primes_mc.c`（4 コアで約 3.3 倍）、`samples/libc_mc.c`。

### 10.1 pthread（2026-11-15 から。`#include <pthread.h>`）

Linux と同じ書き方で、空いたコアを使える。**空いたコアがあれば、スレッド 1 つにコアを 1 つまるごと渡す**（交代しないので、割り込まれずに走り続ける）。
- 空いたコア（サービスがあるとコア 1・2 の 2 つ）より多く作ると、足りない分はスレッドの少ないコアに足され、そのコアの上で交代で動く（2026-12-04 から。os/kernel/sched.c）。交代は、待つところ（mutex・条件変数・join・sleep・poll・epoll・ソケットの待ち・`sched_yield`）と、10ms ごとのタイマー。全員が待っていればコアは眠る。main のコア（コア 0）とサービスのコア（コア 3）では交代しない。作れる数は 64 本まで（とヒープの量）。
- 足したスレッドは、ヒープにスタックを取る（`pthread_attr_setstacksize` の大きさ、既定は 8MB か空きの 1/16 の小さいほう。取れなければ半分ずつ小さくして 64KB まで）。コアを丸ごと持つスレッドは、今までどおりコアのスタック（8MB）。
- 交代で動くスレッドは、ほかのスレッドが動く間（最大 10ms）止まる。周期の正確さ（tutorial の 5 章）が要るスレッドは、空いたコアの数までに。`sysconf(_SC_NPROCESSORS_ONLN)`・`get_nprocs()`（`<sys/sysinfo.h>`）はコア 0 を含むコアの数（3）なので、「コアの数 − 1 本のスレッド + main」で分けるとちょうど埋まる（例: `samples/primes_pthread.c`。実機で 3 スレッド 494ms、`primes_mc.c` と同じ）。
- 回って待つ（アトミックな変数を読み続ける）スレッドは、待つ相手が同じコアにいると、タイマーで交代するまで（10ms）進まない。待つなら mutex・条件変数を使うか、ループの中で `sched_yield()` を呼ぶ。
- ある: `pthread_create`・`join`・`detach`・`exit`・`self`・`equal`・`setname_np`、attr（detachstate、stacksize（コアより多く作って交代で動くスレッドのスタック））、mutex（NORMAL・RECURSIVE・ERRORCHECK、trylock・timedlock）、条件変数（timedwait。CLOCK_REALTIME・CLOCK_MONOTONIC）、`pthread_once`、key（`pthread_key_create`・`setspecific`、スレッドの終わりに destructor）、`pthread_cleanup_push`・`pop`、読み書きのロック、バリア、スピンロック、セマフォ（`<semaphore.h>` の `sem_init`・`sem_wait`・`sem_timedwait`・`sem_post` など。名前を付ける `sem_open` はない）、`sched_yield`、`pthread_sigmask`・`pthread_kill`、優先度（`pthread_setschedparam`・`sched_setscheduler` など。受け付けて覚えるだけ: コアを丸ごと持つスレッドは割り込まれないので、いつもいちばん高い優先度で動いているのと同じ。交代で動くスレッドは同じ順に回る。`mlockall` も何もしない）、`pthread_cancel`（2027-01-01 から。眠る・読む・待つ関数と `pthread_testcancel` で効く。`PTHREAD_CANCEL_ASYNCHRONOUS` にしたスレッドは計算の途中でも止まる。main だけは待つところでだけ）。同じものを C の規格の `<threads.h>`（`thrd_create`・`mtx_lock`・`cnd_wait`・`tss_create`・`call_once`）でも使える。アプリの `_Thread_local`・`__thread` の変数はスレッドごと（2026-12-11 から。→ 4.2）。
- 待つ関数（mutex・条件変数・join など）は、コアを wfe で眠らせて待つ。条件変数の signal は、待っているもの全部を起こす（POSIX が認める「余分に起きる」）。
- スレッドの中の `exit()`・例外（NULL への書き込みなど）は、アプリ全体を終わらせる（Linux と同じ。例外なら `$?` は 139）。main から戻ると、動いているスレッドは止まる。シグナル（Ctrl-C など）は main のスレッドに届く。
- スレッドの中では system()・popen・curses・`monocs_core_start` は使えない（コア 0 のもの）。サービスからはスレッドを作れない。
- 型の中身は glibc と違う（ソースの互換だけ）。`_POSIX_THREADS` が定義される。

### 10.2 OpenMP（2026-11-15 から。`-fopenmp`）

GCC と同じく `-fopenmp` を付けたときだけ `#pragma omp` が効き、`_OPENMP`（201511）が定義される。付け方: `cc -fopenmp -o PROG FILE.c`、Makefile の `CFLAGS` に `-fopenmp`。関数は `#include <omp.h>`。
- 中身はコンパイラ（slimcc）が `#pragma omp parallel` の文を関数に切り出し、pthread（10.1）でチームを作って動かす。チームは「空いたコアの数 + 1」（サービスがあれば 3）まで（`omp_get_max_threads`。`OMP_NUM_THREADS`・`omp_set_num_threads`・`num_threads(n)` で減らせる）。入れ子の parallel は 1 人のチーム。
- 使える指示: `parallel`・`for`・`parallel for`（`simd` は付けてもよい）、`critical`・`atomic`（どちらも 1 つのロック）、`barrier`、`single`、`master`・`masked`、`flush`、`task`（その場で動かす）・`taskwait`。`simd`・`declare`・`ordered` は読み捨てる。
- 使える節: `num_threads`、`if`、`private`・`lastprivate`（private と同じ）、`firstprivate`、`shared`・`default`（変数は既定で共有）、`reduction`（+ - * & | ^ && || max min）、`schedule(static[,n])`・`schedule(dynamic[,n])`（guided・auto・runtime は dynamic）、`nowait`、`collapse`（外側の繰り返しだけを分ける）。
- `target`（2026-12-04）: `target`・`target teams distribute parallel for` などの組み合わせ、`target data`・`target enter data`・`exit data`・`update` を受け付ける。繰り返しを分ける語（`distribute`・`for`・`loop`）があれば `parallel for` と同じに分け、なければ文を 1 回 CPU で動かす。メモリは CPU と共有なので `map`・`device` などの節は何もしない（target の中のスカラーへの書き込みも外に残る）。
  - **GPU で動く**（Zero 2 W）: `target … for` のループが下の形なら、コンパイラが GPU（QPU）の機械語も作り、実行のときに GPU と CPU のどちらが速いかを Monocs が決める（docs/qpu.md の「OpenMP の target」）。形: `for (int i = LB; i < UB; i++)`（`<=`、`++i`、`i += 1` も）、`collapse(2)` なら内側が `for (int x = 0; x < W; x++)`。本体は宣言・代入・if・else・for・while・do・break・continue（要素ごとに回数の違うループも）。読み書きは外の配列・ポインタの `P[i + c]`（`collapse(2)` は `P[y * W + x + c]`。4 バイトの float・int・unsigned）、外の変数（読むだけ）、本体の変数、`reduction`（+ * min max & | ^）・`private` の変数。計算は float の + - * / と単項の -、`sqrtf`・`fabsf`・`fminf`・`fmaxf`、int・unsigned の + - * / % & | ^ ~ << >>（C と同じ答え）、int ↔ float、比較・`!`・`&&`・`||`・`?:`。ばらばらの番地の読み書き（`P[k[i]]`・`P[j] = v` など。ポインタなら `map(to: P[0:n])`・`map(tofrom: P[0:n])` で範囲を書く。書き込みは 1 語ずつで遅い）もできる。読むだけの配列と書く配列が重なると CPU で動く。int・unsigned ↔ float の変換は C と同じ丸め。ほかの関数の呼び出し・switch・firstprivate はまだ（CPU で動く）。`#pragma omp` の行のマクロは展開する（`map(to: p[0:N])`）。
  - **GPU の float は正しく丸めない**（1 回の演算で約 1 ulp。実機で測った）。target を付けることは「答えが少し違ってもよい」という印。double の計算は GPU に出さない（`2.0` のような double の定数を float の式に使うと、double で計算して float に戻す 1 回だけの形なら出す）。
  - 選び方: GPU はメモリの読み書きの速さで決まるので、繰り返しが 8192 より少ないか、配列の読み書き 1 回あたりの演算が 2 個より少なければ CPU（ばらばらの番地への書き込みは 1 回を 16 回と数える）。`OMP_TARGET_OFFLOAD=DISABLED` でいつも CPU、`MANDATORY` で（形が合えば）いつも GPU（合わなければ止まる）、`MONOCS_OMP_REPORT=1` でどちらで動いたか・CPU にした理由を標準エラーに。
  - `omp_get_num_devices()` は 0（GPU は CPU とメモリを共有し、ループの一部を代わりに計算するだけなので、デバイスとしては数えない）。
- `omp for` の繰り返しは `for (int i = A; i < B; i++)` の形（比べるのは < <= > >= !=、増やし方は ++ -- += -= `i = i + s`）。繰り返しの変数は整数（ポインタは使えない）。
- ない: `sections`、`threadprivate`、`copyin`、`ordered` の中身、`task` の依存、parallel の外の関数の中の VLA を中で使うこと。
- 例: `samples/primes_omp.c`（`#pragma omp parallel for reduction(+ : count) schedule(dynamic, 1000)`。実機で 3 スレッド 391ms、1 スレッドの 3.0 倍。pthread で均等に分けた primes_pthread.c の 497ms より速い）。

---

## 11. ネットワーク

- つながる相手は、USB でつないだ Pi 5（192.168.7.1。Monocs は 192.168.7.2）と、内蔵 Wi-Fi（2.4GHz、WPA2。アドレスは DHCP）の先（家の LAN とインターネット）。IPv4 だけ。Wi-Fi がつながっていれば名前（DNS）も使える（下）。外から Monocs へは、USB からはそのまま、Wi-Fi からはパスワードを確かめて受ける（HTTP・telnet のサービス。パスワードは Monocs の `passwd` で決める。決めるまでは Wi-Fi からは断る）。SSH は暗号化されるが、telnet・HTTP は暗号化しないので、中身は Wi-Fi の中をそのまま流れる。
- Linux と同じソケットが使える（→ 11.1）。下は Monocs 独自の、待つ形の API（`timeout_ms`: 0 = 待たない、負 = いつまでも）。短く書けるので、Monocs のためだけのプログラムには便利。

```c
int h = monocs_tcp_connect("192.168.7.1", 8000, 3000);     // つなぐ（3 秒まで待つ）
if (h >= 0) {
    const char *req = "GET / HTTP/1.0\r\n\r\n";
    monocs_tcp_send(h, req, (int)strlen(req), -1);         // 長さは数字で書かない（文字列を変えたときにずれる）
    char buf[1024];
    int n;
    while ((n = monocs_tcp_recv(h, buf, sizeof buf, 5000)) > 0)   // 0 = 相手が閉じた、-1 = 時間切れ、-2 = エラー
        fwrite(buf, 1, n, stdout);
    monocs_tcp_close(h);
}
```

- TCP: 接続は全部で 16 個まで、接続ごとに 64KB の受信バッファ。待ち受けは `monocs_tcp_listen(port)` → `monocs_tcp_accept(l, timeout)`。`monocs_tcp_listen` は USB と Wi-Fi のどちらからも受ける。**認証のないサーバーは `monocs_tcp_listen_addr("192.168.7.2", port)`（USB から届いたものだけ）を使う**。Wi-Fi からも受けるサーバーは、受け付けた接続ごとに `monocs_tcp_netif(h)`（`MONOCS_NETIF_USB`・`MONOCS_NETIF_WIFI`）を見て、Wi-Fi からのものはパスワードを確かめる（`#include <monocs_auth.h>`: `/etc/htdigest` を読む `monocs_auth_load`、打たれたものから同じ値を作る `monocs_auth_ha1`、比べる `monocs_auth_equal`、MD5。例は `services/telnetd.c` のログインと `services/httpd.c` のダイジェスト認証）。コンソールにつなぐサービス（`monocs_console_open` など）は、`monocs_console_hangup()` が true を返したら（シェルで `exit` が打たれた）、残りの出力を送り切ってから接続を閉じる。相手のアドレスは `monocs_tcp_peer(h, ip, &port)`。
- 内蔵 Wi-Fi と名前（DNS）: `/etc/wpa_supplicant.conf`（Linux と同じ形）にネットワークを書いておくと、起動時にサービス wifid が自動でつなぎ（約 10 秒）、切れたらつなぎ直す。様子はシェルの `wifi status`。つながっていれば、`monocs_tcp_connect("example.com", 80, 5000)` のように名前でつなげる（待つのは timeout まで）。名前だけ引くなら `monocs_resolve(name, ip, sizeof ip, timeout_ms)`（0 で成功。ip は 16 バイト以上）、シェルでは `host 名前`。`monocs_udp_sendto` に名前を渡したときは待たない（まだ引けていなければ -1。引けたら覚えているので、少し後にもう一度送る。待ちたいなら先に `monocs_resolve`）。USB だけ（Wi-Fi なし）では名前は引けない。
- HTTP・HTTPS をアプリから（2026-12-13）: libcurl（本物の curl 8.24.0。`-lcurl`、`#include <curl/curl.h>`。Linux と同じ。easy・multi・URL の関数、`curl_easy_setopt` の全部）。TLS は mbedTLS 3.6（TLS 1.2・1.3）。シェルの `curl` も本物（8.3）。HTTP/2 も使う（nghttp2。https でサーバーが対応していれば）。gzip・deflate の展開は zlib で、`curl --compressed` も使える。初めての 1 回は libcurl と mbedTLS のコンパイルに 1 分ほど。TLS・暗号を直接使うなら mbedTLS（`-lmbedtls`、`#include <mbedtls/ssl.h>`。乱数は getentropy）。
- HTTPS・TLS（BearSSL の薄い層）: アプリからは共有のライブラリ `-ltls`（`cc -ltls`）と `#include <monocs_tls.h>`: `monocs_tls_connect(host, 443, timeout_ms)`（NULL なら `monocs_tls_error()`）→ `monocs_tls_send`・`monocs_tls_recv`（戻り値は `monocs_tcp_recv` と同じ）→ `monocs_tls_close`。相手の証明書を `/etc/ssl/certs/ca-certificates.crt` で確かめ、名前と期限も見る（時計が合っていること）。TLS 1.2 まで。中身は BearSSL（`/usr/lib/bearssl`。直接使うなら `-lbearssl` と `#include <inc/bearssl.h>`。入っているのは TLS のクライアントに要る 86 ファイルだけ）。使うアプリは、最初の 1 回（とカーネルを更新した直後）にライブラリのコンパイルで 6〜9 秒かかり、その後は約 1 秒で始まる。
- libtls の形（2026-12-13）: OpenBSD の libtls（LibreSSL）と同じ関数の名前と動き（`#include <tls.h>`、`-ltls`）を BearSSL の上に作った（`/usr/lib/tls/libtls.c`）。クライアントだけ: `tls_init` `tls_config_new` `tls_config_set_*`（ca_file・protocols・ciphers は受け付けるだけ、keypair_file・keypair_mem でクライアントの証明書（RSA・EC。PEM））、`tls_config_insecure_noverifycert` `noverifyname` `noverifytime`、`tls_client` `tls_configure` `tls_connect` `tls_connect_socket` `tls_connect_fds` `tls_connect_servername` `tls_handshake` `tls_read` `tls_write`（`TLS_WANT_POLLIN`・`TLS_WANT_POLLOUT` で待たない fd にも）`tls_close` `tls_free` `tls_error`、`tls_peer_cert_provided` `tls_peer_cert_hash`（"SHA256:" と証明書の DER の SHA-256。TOFU に）`tls_conn_version` `tls_conn_cipher` `tls_load_file`。TLS 1.2 まで、サーバーの側（`tls_server` `tls_accept_*`）はない。確かめ: `sh tools/tls/libtls_test.sh`（Linux）
- イベントのライブラリ libevent（2026-12-04）: 2.1.12 をそのまま `/usr/lib/event` に入れてある。`-levent`（Linux の `-levent_core`・`-levent_extra`・`-levent_pthreads` も同じもの）で、`#include <event2/event.h>`・`<event2/http.h>`・古い形の `<event.h>`・`<evhttp.h>` も Linux と同じに使える（例: `run -levent server.c`、Makefile なら `LDLIBS = -levent`）。待つ仕組みは poll（epoll はない）。evhttp で HTTP のサーバー、bufferevent・evbuffer・タイマー・pipe のイベント・evdns が動く。IPv6 も使える（`evhttp_bind_socket(h, "::", …)`）。ないもの: OpenSSL の bufferevent。初めての 1 回はライブラリ（23 ファイル）のコンパイルに時間がかかり、その後はキャッシュで速い（読み込み約 0.5 秒）。
- epoll・timerfd・SO_REUSEPORT（2026-12-04）: Linux と同じ形と値（`<sys/epoll.h>`・`<sys/timerfd.h>`）。epoll はソケット・pipe・timerfd・ほかの epoll・端末を見張れる（ふつうのファイルは EPERM。Linux と同じ）。EPOLLET・EPOLLONESHOT・EPOLLRDHUP も使える。SO_REUSEPORT は同じポートの待ち受けを何本も作れるが、届いた接続は先に accept したものが受け取る（Linux のようにカーネルが振り分けない）。「コアの数だけワーカーのスレッドを作る」Linux のサーバーも、そのまま動く（2 本を超えた分はコア 1・2 の上で交代。10.1）。スレッドの中の epoll・poll・ソケットの待ちは眠る（コアを使い切らない）。
- `/dev/null` はファイルとして開ける（`fopen("/dev/null", "w")`。書いたものを捨て、読むとすぐ終わり）。
- 圧縮されたもの: シェルでは `gunzip FILE.gz`・`zcat`・`tar xf FILE.tar.gz`（`tar tf` で一覧、`curl -sL URL | tar xz` も）。`curl --compressed`。`.tar.xz`・`.tar.zst` も `tar xf` で（中身で決める）。`xz`・`zstd`（`unxz`・`xzcat`・`unzstd`・`zstdcat`）は本物で、圧縮もできる（xz の -9 は約 674MB 要るので -6 まで。2026-12-18）。アプリからは liblzma（`-llzma`、`#include <lzma.h>`）と Zstandard（`-lzstd`、`#include <zstd.h>`）。zlib 1.4 も使える（`-lz`、`#include <zlib.h>`。圧縮も展開も、gzopen などのファイルの関数も Linux と同じ）。アプリからは共有のライブラリ `-linflate` と `#include <monocs_inflate.h>`: `monocs_inflate(MONOCS_INFLATE_GZIP, 読む関数, ctx, 書く関数, ctx, &err)`（gzip・zlib・DEFLATE だけ・自動。入力も出力も少しずつでよい）。gzip の圧縮のコマンドと tar の作成はない（zlib・xz・zstd で圧縮はできる）。
- 乱数: 当てられては困るもの（鍵・nonce）は `getentropy(buf, len)`（`<unistd.h>`。256 バイトまで。ハードウェアの乱数生成器）。`rand()` は当てられる。
- UDP: ソケット 8 個、それぞれ受け取って未読のデータグラムは 8 個まで（あふれたら捨てる）、1 つ 1472 バイトまで。

### 11.1 Linux と同じソケット（2026-11-14）

`#include <sys/socket.h>`・`<netinet/in.h>`・`<netinet/tcp.h>`・`<arpa/inet.h>`・`<netdb.h>`・`<poll.h>`・`<sys/select.h>` で、Linux のネットワークのプログラムがそのままコンパイルできる（構造体の並び・定数の値は Linux の glibc と同じ。中身は上の Monocs の API）。

- 使えるもの: `socket`（`AF_INET` の `SOCK_STREAM`・`SOCK_DGRAM`、`SOCK_NONBLOCK`）、`bind`・`listen`・`accept`・`accept4`・`connect`・`send`・`recv`・`sendto`・`recvfrom`・`sendmsg`・`recvmsg`（iov を集める・配る。制御の情報は `IP_RECVTTL` の `IP_TTL` だけ）・`shutdown`・`close`、`read`・`write`・`readv`・`writev`、`getsockname`・`getpeername`、`setsockopt`・`getsockopt`（`SO_RCVTIMEO`・`SO_SNDTIMEO` は効く。`SO_ERROR`・`SO_TYPE` を返す。`SO_REUSEADDR`・`TCP_NODELAY` などは受け取るだけ）、`fcntl(F_SETFL, O_NONBLOCK)`・`ioctl(FIONBIO / FIONREAD)`。
- 名前とアドレス: `getaddrinfo`・`freeaddrinfo`・`gai_strerror`（`ai_socktype` が 0 なら TCP・UDP・RAW の 3 つ。glibc と同じ）、`getnameinfo`（逆引きはせず数字を返す）、`gethostbyname`、`getservbyname`（よく使うサービスだけ）、`gethostbyname2`・`inet_pton`・`inet_ntop`・`inet_aton`・`inet_addr`・`inet_ntoa`、`htons` など、`gethostname`（`/etc/hostname`、なければ "monocs"。2026-12-18）。`.local` で終わる名前は mDNS で引く（`getaddrinfo("pi-5.local", …)`。2026-12-18）。
- まとめて待つ: `select`・`pselect`・`poll`。キー入力（fd 0）・ソケット・ファイルをまとめて待てる（待つ間は眠る）。fd 0 は、termios の行の入力（ICANON）でも 1 文字届けば「読める」とする（Linux は行が終わるまで読めない）。
- ソケットの fd はファイルと同じ番号の並び（3〜255。空いているいちばん小さい番号から）。アプリが閉じ忘れたものは、アプリの終わりに閉じる。
- ループバック（2026-12-11）: `127.0.0.1`（`localhost`）と、自分のアドレス（192.168.7.2・Wi-Fi のアドレス）あては Monocs の中で折り返す（口 `lo`。Linux と同じ）。同じアプリのスレッドどうし、アプリとサービス（`curl http://127.0.0.1/` で httpd など）でつなげる。折り返したもの（この機械の中のプログラムから）は USB と同じく信用する（`monocs_tcp_netif` は `MONOCS_NETIF_USB`。httpd・telnet・ssh はパスワードを聞かない）。QEMU でも使える（USB の機器がないので、口は lo だけ）。確かめ: `sh tools/test/loopback/run.sh`
- `bind(INADDR_ANY)` は USB と Wi-Fi（とループバック）のどちらからも受ける（Linux と同じ）。**Wi-Fi の LAN に守りなしで開く**ので、USB からだけ受けたいサーバーは `192.168.7.2` に bind する。
- 待つ操作は、待たない形（`O_NONBLOCK`・`MSG_DONTWAIT`）なら EAGAIN（connect はいつも EINPROGRESS。ループバックでも Linux と同じく、結果は poll と `SO_ERROR` で）。待つ間に SA_RESTART のないシグナルの関数が呼ばれたら EINTR。つながっていない TCP に送ると EPIPE と SIGPIPE（`MSG_NOSIGNAL` がなければ。Linux と同じ）。
- `alarm` も使える（SIGALRM。ほかのシグナルと同じく、アプリが待っているところで届く）。
- `uname`（`<sys/utsname.h>`。2026-11-27）: sysname "Monocs"、nodename "monocs"、release は Monocs の版（2026-12-15 から。`0.1.4` の形（セマンティック バージョニング）、リリースの後のビルドなら `0.1.4+17.g65295e4`）、machine "aarch64"。Makefile の `$(shell uname)` は前から Monocs。
- ping のソケット（2026-11-27）: `socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP)`。Linux と同じく、ICMP の頭（`<netinet/ip_icmp.h>` の `struct icmphdr`。type は `ICMP_ECHO` だけ、ほかは EINVAL）と中身を `sendto` で送り、識別子（`bind` の `sin_port`。なければ空いている番号。`getsockname` で見られる）の合う echo の応答を `recvfrom`・`recvmsg` で受け取る（IP の頭は除く）。識別子とチェックサムはソケットが入れる。`IP_TTL` で送る TTL、`IP_RECVTTL` で受けた TTL（`recvmsg` の制御の情報）。例: `/usr/bin/ping.c`。同時に 4 つまで。
- IPv6（2026-12-22）: `AF_INET6` の TCP・UDP・ping（`IPPROTO_ICMPV6`、`<netinet/icmp6.h>`）が Linux と同じに使える（`::1`、`::` は IPv4 も受ける、`IPV6_V6ONLY`、`::ffff:a.b.c.d`、`fe80::1%wlan0`・`sin6_scope_id`、`IPV6_UNICAST_HOPS`、`IPV6_RECVHOPLIMIT`）。書き方のおすすめは、`getaddrinfo` を `AF_UNSPEC` で呼び、返ったアドレスを**順に全部試す**こと（`localhost` は `::1` が先で、IPv4 だけで待つ相手にはその次の 127.0.0.1 でつながる。Linux と同じ）。インターネットに出られる IPv6 のアドレスがなければ IPv4 が先に返る。Linux と違うところ: LAN の外から新しくつなぎに来た TCP と、最近（3 分）こちらから送っていない相手の UDP は、`::` で待っていても届かない（`os/net/net_ip6.c` の net_ip6_filter）。`monocs_tcp_listen` は IPv4 と IPv6 の両方で待つ（`monocs_tcp_peer` は、相手が IPv6 なら ip を "" にする。アドレスが要るならソケットの `accept`・`getpeername` で）。`monocs_tcp_connect`・`monocs_udp_*` もどちらでも使える（名前は IPv4 が先、なければ IPv6。IPv4 で外に出られないときは IPv6 が先。`monocs_udp_recvfrom` の ip は、相手が IPv6 なら ""）。`monocs_resolve` は IPv4 だけ（ip が 16 バイトの約束のため）。口とアドレスの一覧は `monocs_netif6_list`（`<monocs_netinfo.h>`）。
- ないもの: AF_UNIX の `SOCK_DGRAM`・`SOCK_SEQPACKET`（`SOCK_STREAM` と `socketpair` は使える → 5.1）、`SOCK_RAW`、マルチキャスト。数の上限は上の Monocs の API と同じ（TCP 16・UDP 8。サービスと分け合う）。
- `<endian.h>` の `be32toh`・`htobe16` など、`<byteswap.h>` の `bswap_32` などは Linux と同じに使える（2026-12-11 から。slimcc の `__builtin_bswap16・32・64`。定数を渡せば定数の式になり、`static` の初期化子や `case` にも書ける）。
- 確かめ方: `sh tools/test/netapi.sh`（相手のいらないもの。実機で Linux と出力を比べる）、`python3 tools/test/sockets/run.py example.com`（Pi 5 を相手に TCP・UDP・select のサーバー・DNS と HTTP）。
- 使われているポート: 80（HTTP のサービス）、23（telnet のサービス）、22（SSH のサービス。`ssh ユーザー名@アドレス`。USB からはパスワードなし、Wi-Fi からは `passwd` のパスワードか `/root/.ssh/authorized_keys` の公開鍵（ECDSA・RSA・Ed25519））、5353（mDNS）、7（カーネルの TCP エコー）。123（SNTP）は問い合わせる側。
- アプリが終わると、開いたままの接続は閉じる。
- 速さの目安（実機）: TCP で片方向 約 15〜18MB/s。
- 例: `samples/tcp_echo.c`（サーバー）、`samples/http_get.c`（クライアント）。

---

## 12. 時刻と待ち

- `time()`・`clock_gettime(CLOCK_REALTIME)` は日時。Pi 5 から合わせてもらうまでは 2026-01-01 00:00 UTC から数える（`monocs_clock_known()` で合ったかわかる）。合わせるのは SNTP のサービス（起動の直後と 1 時間ごと。Pi 5 に聞き、答えがなければ Wi-Fi の先の pool.ntp.org）と、nos.py がつなぐたび。
- `clock_gettime(CLOCK_MONOTONIC)` は起動からの時間（時計の刻み 52ns の精度。`clock_getres` で 53ns。戻らない。2026-12-03 まではマイクロ秒）。`timer_now_us()` はマイクロ秒。時間を測るのはこちら。
- `localtime` は TZ（既定は JST、`date -z +0900` で変える）。
- 待つ: `nanosleep`・`clock_nanosleep`（`TIMER_ABSTIME` で決まった時刻まで。CLOCK_MONOTONIC・CLOCK_REALTIME）・`timer_delay_us(us)`。`nanosleep` などはどのコアでも、終わりの約 10µs まで眠り（短い待ちでは約 7µs ごとに起きて時計を見る。2026-12-26 から）、残りは時計を見て回って待つ。`timer_delay_us` は、コア 0 で 10ms より長い分だけ眠り、ほかは回って待つ。
- 起きる時刻の精度（2026-12-03、実機、`tools/timing/latency.c` で 1ms ごと 30 秒）: pthread のスレッド（コア 1・2）も main（コア 0）も、Pi 5 から scp で送り続けている間でも遅れは最大 1µs 未満。アプリが動いている間は、Wi-Fi の受信の処理（チップからの読み出しと lwIP）をサービスのコア（3）がするため（シェルが待っているだけのときはコア 0 の割り込みでする）。代わりに、アプリの間に Monocs へ大きなファイルを送ると遅くなる（scp で 3 分の 1 くらい）。コア 0 には 10ms ごとのタイマーが残る（2026-12-10 から、アプリの間は Wi-Fi の受信の割り込みもコア 0 に来ない。代わりにサービスのコアが約 0.85ms ごとに見回るので、受信に気づくのが最大 約 0.85ms 遅れうる。ping の往復の平均で 0.3〜0.7ms 増えた）。同じ Zero 2 W の Linux との比べは docs/timing.md。
- タイマーの割り込みは 100Hz（`timer_ticks()`）。

---

## 13. サービス（裏で動き続けるプログラム）

アプリの実行中も動き続けるもの（HTTP サーバーなど）は、サービスとして書く。コア 3 で、すべてのサービスを順に呼び続ける（協調型）。

```c
#include <monocs.h>

int service_start(int argc, char **argv)   // 始めるとき（0 で成功。なくてもよい）
{
    return 0;
}

int service_poll(void)                     // 何度も呼ばれる。待たずにすぐ戻る。仕事をしたら 0 以外
{
    return 0;
}

void service_stop(void)                    // 止めるとき（なくてもよい）
{
}
```

- `main` の代わりに上の 3 つを書く。`svc start FILE.c [引数]`（またはフォルダ）で始め、`svc stop 名前`（ファイル名から .c を除いたもの）で止める、`svc` で一覧。起動時に始めるものは `/etc/services.txt` に 1 行ずつ（`/usr/sbin/httpd.c` のように。引数も書ける。`#` で始まる行は飛ばす）。
- **`service_poll` の中で待たない**（ほかのサービスが止まる）。TCP・UDP は `timeout_ms` を 0 にして使う。
- サービスの関数が 5 秒たっても戻らないとき、またその中で例外が起きたときは、Monocs がそのサービスだけを止める（`dmesg` に場所。2026-12-04）。カーネルのロックを持っている間（`printf`・ファイル・`malloc` の中）は止められない。どれだけ待っているかは `svc` の longest poll で見られる。
- サービスのメモリは、止めるまで残る（アプリのように捨てられない）。free を忘れると、そのまま減っていく。
- サービスが開いたファイル・接続は、そのサービスを止めたときに閉じる（アプリの終わりでは閉じない）。
- サービスの出力（printf）は画面に出るが、シェルの行に割り込むので、ふだんは出さない。
- 例: `services/httpd.c`、`services/telnetd.c`、`services/sntp.c`、`services/wifid.c`（内蔵 Wi-Fi に自動でつなぐ）。

---

## 14. ハードウェアを直接触る

- アプリも EL1 なので、周辺機器のレジスタ（`0x3F000000` から。GPIO は `0x3F200000`）を直接読み書きできる。`volatile` のポインタで 32 ビットずつ触る。
- OS が使っているもの（UART、USB、SD、タイマー、割り込み、メールボックス、LED）は触らないこと。壊れたら `reboot`（効かなければ電源を入れ直す）。
- LED は `led_set(on)` を使う（アプリが終わると OS の点滅に戻る）。
- **ピン・バスは名前で選ぶ**（2026-12-04。ふつうの書き方）: GPIO・I2C・PWM は、ピンやバスを名前（`"GPIO17"`、`"i2c-1"`）で開いて、返る手（`gpio_line *` など。`FILE *` と同じ使い方）で読み書きする。ほかのハードウェアの Monocs に移っても、名前を変えるだけで同じに動く（名前はプログラムの頭に `#define` で置くか、引数で受けるとよい）。下の番号で指定する関数は「Zero 2 W のための書き方」で、いつか外す。
  - GPIO: `gpio_line *l = gpio_open("GPIO17", GPIO_OUTPUT)`（出力は Low で始まる）、`gpio_open("GPIO27", GPIO_INPUT | GPIO_PULL_UP)`、`gpio_set(l, 0/1)`、`gpio_get(l)`、`gpio_wait(l, GPIO_EDGE_FALLING, timeout_ms)`、`gpio_watch(l, edge)` と `gpio_watched(l)`（待たずに見張る: 前に聞いてからエッジが起きたか）、`gpio_close(l)`（入力に戻す）、`gpio_line_name(i)`（使える名前の一覧。終わりは NULL）。失敗は NULL で、errno は ENOENT（ない名前）・EBUSY（OS が使っている）・EINVAL。
  - I2C: `i2c_device *d = i2c_device_open(NULL, 0x76, 400000)`（NULL はその基板のふつうのバス。Zero 2 W では "i2c-1"）、`i2c_device_read_reg(d, reg)`・`i2c_device_read_regs(d, reg, buf, len)`・`i2c_device_write_reg`・`i2c_device_write_regs`・`i2c_device_write`・`i2c_device_read`、`i2c_device_close`、`i2c_bus_probe(bus, addr)`、`i2c_bus_name(i)`。
  - PWM: `pwm_channel *c = pwm_open("GPIO18")`、`pwm_set_period(c, period_ns, duty_ns)`、`pwm_servo_us(c, us)`、`pwm_close(c)`（止める）。
  - 確かめる: `tools/test/device/named.c`（何もつながない実機。compat_dev.sh の 8）。
- **GPIO**（Zero 2 W のための書き方。BCM の番号で）は共有のライブラリ `/usr/lib/gpio`（`-lgpio`、`#include <monocs_gpio.h>`。2026-11-16）を使う:
  - `gpio_mode(pin, GPIO_IN / GPIO_OUT / GPIO_ALT0〜5)`、`gpio_pull(pin, GPIO_PULL_OFF / DOWN / UP)`、`gpio_write(pin, 0/1)`、`gpio_read(pin)`、`gpio_toggle`、`gpio_read_all()`・`gpio_write_mask(mask, value)`（GPIO0〜31 をまとめて）、`gpio_get_mode`、`gpio_pin_ok`。
  - `gpio_wait_edge(pin, GPIO_EDGE_RISING / FALLING / BOTH, timeout_ms)`: 起きたエッジ（RISING・FALLING）か 0（時間切れ）。ピンのエッジの印（GPEDS）で拾うので、待つ間の短いパルスも落とさない。待つ間は CPU を使い続ける（Ctrl-C で止まる）。割り込みは使わない。
  - 番号は BCM の GPIO の番号（ヘッダーの 11 番 = GPIO17。`pinctrl -p get` で対応がわかる）。変えられるのは GPIO0〜27 のうち、コンソールの UART（14・15）を除くもの（ほかは -1、errno は EBUSY・EINVAL）。読むのは 0〜53 のどれでも。
  - 設定はアプリが終わっても残る（Linux の pinctrl・pigpio と同じ）。プルは読み出せない（BCM2837 にその仕組みがない）。電源を入れたときは全部入力で、GPIO0〜8 はプルアップ、9〜27 はプルダウン。
  - 例: `samples/gpio_blink.c`（`cc -o blink -lgpio /usr/share/samples/gpio_blink.c && ./blink`。LED の点滅、ボタンで止める）。3.3V、ピンあたり 16mA まで。5V をつながない。
  - シェルの **`pinctrl`**（/usr/bin。Raspberry Pi OS の pinctrl と同じ書き方）: `pinctrl get [GPIO]`、`pinctrl set 17 op dh`、`pinctrl set 27 ip pu`、`pinctrl lev 27`、`pinctrl funcs 18`、`pinctrl poll 27`（変わるたびに 1 行）、`-p`（ヘッダーのピンの番号）、`-e`（set の後に状態を出す）。プルの欄はいつも `--`。Pi 5 からは `nos.py cmd 'pinctrl set 17 op dh'`。
- **I2C**（Zero 2 W のための書き方。バスの番号で）は共有のライブラリ `/usr/lib/i2c`（`-li2c`、`#include <monocs_i2c.h>`。2026-11-16。中で /usr/lib/gpio を使う）:
  - バス 1 = GPIO2（SDA、ヘッダーの 3 番）・GPIO3（SCL、5 番）。基板に 1.8kΩ のプルアップがある。バス 0 = GPIO0・1（27・28 番。HAT の ID の EEPROM 用で、基板のプルアップがない。外に付ける）。
  - `i2c_open(bus, hz)`（省くと最初に使うときに 100kHz で開く）、`i2c_read_reg(bus, addr, reg)`・`i2c_write_reg`・`i2c_read_regs(bus, addr, reg, buf, len)`・`i2c_write_regs`、`i2c_write`・`i2c_read`、`i2c_write_read`（リピーテッドスタート。書くのは 16 バイトまで）、`i2c_probe`、`i2c_close`。失敗は -1 で、errno は ENXIO（応答がない）・ETIMEDOUT・EINVAL・EIO。
  - BCM2835 の I2C は、相手のクロックストレッチ（SCL の引き伸ばし）を正しく扱えない（ハードウェアの誤り。Linux の Raspberry Pi でも同じ）。そういう機器は遅いクロックで。
  - アプリが `monocs_gpio.h` も読むなら `-lgpio` も書く（ライブラリが使うライブラリのヘッダーは、アプリには見えない）。
  - シェルの **`i2cdetect`・`i2cget`・`i2cset`**（/usr/bin。Linux の i2c-tools と同じ書き方・出力）: `i2cdetect -y 1`、`i2cget -y 1 0x76 0xd0`、`i2cset -y 1 0x76 0xf4 0x27`。i2cdetect はどのアドレスも 1 バイト読んで調べる（`-r` と同じ。`-q` はない）。SMBus block（s）・PEC はない。
- **SPI** は共有のライブラリ `/usr/lib/spi`（`-lspi`、`#include <monocs_spi.h>`。2026-11-16。中で /usr/lib/gpio を使う）:
  - SPI0: GPIO11（SCLK、ヘッダーの 23 番）・10（MOSI、19 番）・9（MISO、21 番）・8（CE0、24 番）・7（CE1、26 番）。補助の SPI1・2 はない。
  - ふつうの書き方（2026-12-18。名前で選ぶ）: `spi_device *d = spi_device_open(NULL, hz, mode)`（NULL はふつうの機器 "spi0.0"。名前は Linux と同じ "spi0.0"・"spi0.1"）、`spi_device_transfer(d, tx, rx, len)`・`spi_device_write`・`spi_device_read`・`spi_device_write_read`・`spi_device_get_hz`、`spi_device_close`、`spi_device_name(i)`。
  - Zero 2 W のための書き方（CS の番号で。いつか外す）: `spi_open(cs, hz, mode)`（cs は 0・1。省くと最初に使うときに 1MHz・モード 0）、`spi_transfer(cs, tx, rx, len)`（全二重。tx が NULL なら 0x00 を送る、rx が NULL なら捨てる）、`spi_write`・`spi_read`、`spi_write_read(cs, tx, txlen, rx, rxlen)`（送ってから受ける。その間 CS はつけたまま）、`spi_get_hz`、`spi_close`。
  - mode は Linux の spidev と同じ値（`SPI_MODE_0`〜`3`、`SPI_CS_HIGH`、`SPI_NO_CS`（CE のピンを使わない。ほかの GPIO を CS にするなら自分で動かす））。8 ビット、上位のビットが先。速さは 400MHz の偶数分の 1（近い遅いほう）。
  - シェルの **`spi`**（/usr/bin。Monocs のコマンド）: `spi 9f -r 3`（0x9F を送って 3 バイト受け、受けたもの全部を 16 進で出す）。`-c 0|1`・`-s HZ`・`-m 0〜3`・`-H`（CS が High でつく）・`-N`。バイトは 16 進。
- **UART**（2026-11-16）: Zero 2 W の本物の UART は、ヘッダーに出せるのが GPIO14・15 だけで、Monocs のコンソールが使っている。そのため、ソフトウェアの UART の共有のライブラリ `/usr/lib/softuart`（`-lsoftuart`、`#include <monocs_softuart.h>`。中で /usr/lib/gpio を使う）を使う:
  - ふつうの書き方（2026-12-18。ピンを名前で選ぶ）: `softuart_port *u = softuart_port_open("GPIO17", "GPIO27", 9600)`（TX・RX。NULL は使わない）、`softuart_port_write`・`softuart_port_putc`・`softuart_port_read(u, buf, len, timeout_ms)`・`softuart_port_getc`・`softuart_port_available`・`softuart_port_errors`、`softuart_port_close`。
  - Zero 2 W のための書き方（ピンの番号で）: `int u = softuart_open(tx_pin, rx_pin, baud)`（好きな GPIO。-1 で使わない。8N1、300〜115200bps）、`softuart_write`・`softuart_putc`、`softuart_read(u, buf, len, timeout_ms)`（届いた分。0 = 時間切れ）・`softuart_getc`・`softuart_available`、`softuart_errors`（フレームの誤り・あふれ）、`softuart_close`。4 つまで。
  - 受信は空いたコア（1〜3）を 1 つ使って裏で受け続ける（4KB の輪）。空いたコアがなければ、read・getc を呼んでいる間だけ受ける（`softuart_rx_background` でわかる）。pthread・OpenMP・`monocs_core_start` とコアを取り合うことに注意。
  - 送信は呼んだコアで行い、1 バイトの間は割り込みを止める（9600bps で約 1ms）。
  - TX と RX を同じピンにすると、送ったものを自分で受ける（線なしの試験）。電圧は 3.3V（5V の機器の TX を直接つながない）。
  - シェルの **`softuart`**（/usr/bin。Monocs のコマンド）: `softuart [-b BAUD] TX RX`（端末のように使う。Ctrl-] で終わる）、`softuart -b 115200 -x "AT\r\n" -w 500 17 27`（送って、返ってきたものを出して終わる。Pi 5 から nos.py で使える）。
- **PWM**（Zero 2 W のための書き方。BCM の番号で）は共有のライブラリ `/usr/lib/pwm`（`-lpwm`、`#include <monocs_pwm.h>`。2026-11-16。中で /usr/lib/gpio を使う）。ハードウェアが波を出し続ける（CPU を使わない）:
  - ピン: チャンネル 0 = GPIO12（ヘッダーの 32 番）・18（12 番）、チャンネル 1 = GPIO13（33 番）・19（35 番）。同じチャンネルの 2 本は同じ波になる。
  - `pwm_set(pin, freq_hz, duty)`（duty は 0.0〜1.0。1Hz〜4.8MHz）、`pwm_set_ns(pin, period_ns, duty_ns)`（Linux の /sys/class/pwm と同じ形）、`pwm_servo(pin, pulse_us)`（50Hz）、`pwm_set_polarity`、`pwm_off`（ピンは休みの値の出力にする）、`pwm_get`（今の設定をレジスタから）。
  - PWM のクロックは 9.6MHz（水晶 19.2MHz の 1/2）に決める。細かさは 9.6MHz ÷ 周波数 段（1kHz で 9600 段、20kHz で 480 段）。
  - **アプリが終わっても波は止まらない**（`pwm_off` か、シェルの `pwm PIN off` で止める）。
  - 例: `samples/servo.c`（サーボ SG90: `cc -o servo -lpwm /usr/share/samples/servo.c && ./servo` で端から端へ。つなぎ方はファイルの頭）。
  - シェルの **`pwm`**（/usr/bin。Monocs のコマンド）: `pwm`（今の設定）、`pwm 18 1000 25`（1kHz・25%）、`pwm 18 servo 1500`、`pwm 18 invert on`、`pwm 18 off`。
  - ほかのピンで PWM が要るときは、GPIO をソフトウェアで切り替える（ライブラリはない）。
- **GPU（QPU）** は共有のライブラリ `/usr/lib/qpu`（`-lqpu`、`#include <monocs_qpu.h>`。2026-12-04）。**Zero 2 W のための関数で、約束の外**（ほかのハードウェアにはない）:
  - `qpu_open()`（QPU の数 12、-1 は使えない: EBUSY・ENODEV）、`qpu_assemble(src)`・`qpu_assemble_file(path)`（失敗は NULL と `qpu_error()`）、`qpu_alloc(size)`（GPU と共有するメモリ。ふつうの malloc のメモリは渡せない）、`qpu_bus(p)`・`qpu_float(f)`（ユニフォームに入れる値）、`qpu_execute(p, nqpu, uniforms, nunif, timeout_ms)`、`qpu_close()`。
  - 同時に 1 つのプログラムだけ。終わると（Ctrl-C でも）電源を切る。計算が多くメモリの読み書きが少ないものに向く（マンデルブロ集合で ARM の 1 コアの約 21 倍。読んで少し計算して書くだけのものは ARM と同じ）。
  - アセンブリの書き方・決まり（regfile は A・B から 1 つずつ、前の命令が書いた ra・rb はすぐ読めない、分岐の後の 3 命令、VPM と DMA の手順）は `docs/qpu.md`。例: `samples/qpu_mandel.c`・`samples/qpu_vec.c`。
- 起動に関係ないドライバは、カーネルに入れずに C のソースとして置く。
  - I2C・SPI のセンサー、ボタン・LED などの GPIO の部品のように、呼ばれたときにレジスタを読み書きするだけのものは、共有のライブラリ（`/usr/lib/名前`、`-l名前`。3.6）として書く。使うアプリと一緒にコンパイルされ、2 回目からはキャッシュで速い。
  - 音や HDMI の画面のように、常駐して割り込みを受けたり、アプリをまたいで状態を持ったりするものは `/drivers` に置く方針（仕組みはまだない。最初のそういうドライバを作るときに作る）。

---

## 15. 速くするコツ

- **時間を測る**: シェルの `time コマンド`（bash と同じく予約語でパイプライン全体に掛かる。`time -p` は POSIX の形）。real は経った時間、user はアプリが使えるコア（0〜2）が動いていた時間の合計（3 コアで動けば real より大きい）、sys はいつも 0（Monocs はアプリと OS を分けて数えない）。
- **様子を見る**: シェルの `top`（コアごとの忙しさ・割り込みの数・何が動いているか、メモリ、サービスごとの CPU と「仕事をした」回数）。`top -b -n 2` で文字だけ（2 回目が直近の値）。アプリからは `monocs_sysstat(&st)`（`monocs_sysstat.h`）。

- **まず測る**: シェルの `perf コマンド`（命令数、L1・L2 のキャッシュのアクセスとミスなど）、`perf record [-e cycles] [-g] コマンド`（どの関数で時間・ミスが多いか、呼び出し元も）。アプリを動かすときは、コンパイルを除いてアプリの実行中だけを数える。QEMU ではサイクルしか数えないので、実機で測る。
- **サービスのコアも測る**（2026-12-28）: `perf -s コマンド`・`perf record -s -e cycles コマンド`。アプリの間に、サービス（ssh・HTTP など）がコア 3 で何をしていたかが、サービスの名前付きで出る。端末への出力の多いアプリは、ssh の暗号の時間がここに見える。割り込みを止めている間の分は、入れ直した所にまとめて付く。
- **待っている時間を見る**（2026-12-28）: `perf wait コマンド`。`perf record` は動いている時間しか見えないので、CPU を使っていないのに遅いときはこちら。待った場所ごとに、合計・回数・平均・最大と、アプリの中の呼び出し元（ファイル:行）を出す。`[lock malloc]` はほかのコアが持っているロック、`[SD card write]` などは SD カードの読み書き。`tick` は、コア 0 の待ちのうち 10ms ごとのタイマーで目を覚まして終わった割合で、`!` が付いたら、届いたのに気づくのが遅れたか、時間切れ。複数のコアの待ちは足し合わせるので、割合の合計は 100% を超えることがある。
- **Cortex-A53 の性質**: 命令を順に実行する（アウトオブオーダーでない）。64 ビットの割り算は遅いので、`int`（32 ビット）で足りるなら `int` を使う。
- **slimcc の性質**: ベクトル化（NEON）するのは簡単なループだけ（4.2）、レジスタに置ける変数に限りがある、インライン展開は小さな関数だけ。整数の計算は GCC -O2 と数 % しか違わない（primes 1071ms・GCC 1006ms、strhash 402ms・397ms）が、浮動小数点の重い計算では 1.5 倍ほどかかる（nbody 443ms・301ms。どれも Pi 5 で測った値）。内側のループは単純に書く。
- **`long double` は遅い**（ソフトウェアで計算。足し算 1 回が数百命令）。必要なときだけ。
- **キャッシュ**: L1 は 32KB、L2 は 512KB。それより大きなデータを何度もなめると L2 のミスが増える。
- **ファイル**: 小さな read/write を何度も呼ぶより、FILE（fread/fwrite）か大きめのバッファでまとめる。読み出し専用で開いたファイルは 2 回目からメモリから読める。
- **表示**: 大量の printf は端末の速さで待つ。必要な分だけ出す。

---

## 16. デバッグ

- **コンパイル・リンクのエラー**: 4.4。
- **例外**: 原因（`NULL pointer`、`write to read-only memory ...`（コード・文字列リテラル・`const` への書き込み）、`tried to run data as code ...`、`no memory there ...`（壊れたポインタか、変数・ヒープの外）、`stack overflow`）と触ろうとした番地（`(address 0x10)`）を出し、続けて止まった場所を関数名で出す（`at outer+0x3c`、呼び出し元の `from main+0x6c`。OS の関数の中なら `strlen+0xc [kernel]`。2026-11-16 から）。アプリの関数なら、ソースのファイルと行（`at outer+0x3c (prog.c:13)`）とその行も出す（2026-12-03 から。コンパイラが命令ごとに行を覚え、行の表を作る。コンパイルの速さは変わらない）。`run -g` なら最適化せずにコンパイルし、止まった関数と呼び出し元の局所変数の値も出す（`parse_line: p = 0x0 (struct item *), total = 3 (int)`。2026-12-03。止まったときのスタックを写しておき、コンパイラが出した変数の表（名前・型・フレームの中の位置）で読む）。小さな関数はインライン展開されて、呼び出し元の関数の中に見える。Ctrl-C で止めたときも同じ。レジスタの値（`ESR`・`ELR`（止まった命令の番地）・`FAR`・x0〜x30）は画面には出さず、`dmesg` に残す。記録（dmesg・`/var/log/dmesg`）にも止まった関数が残る。
- **デバッガー（`run -d`、2026-12-04）**: gdb と同じ名前のコマンド（break・run・next・step・finish・continue・print・info locals・bt・up・down・list・quit）で、止めて調べる。止める場所の命令を BRK に書き換え（アプリは EL1 で OS と同じアドレス空間なので、OS が直接書ける）、BRK の例外の中でコマンドを受ける。最適化せずにコンパイルする（`run -g` と同じ表で変数を読む）。止まるのはコア 0 だけで、ほかのコアのスレッドは止まらない。使い方はマニュアルの 6 章。
- **止まらない・遅い**: Ctrl-C で止めると、止めた番地と呼び出し元の番地を出す。`perf record -e cycles` なら、アプリの関数名で、どこで時間を使っているかがわかる。
- **一時ファイル**: `tmpnam`・`tmpfile` は `/tmp` に作る（なければ作る。2026-11-16）。`tmpfile` のファイルは、FAT が開いたままのファイルを消せないので、アプリの終わりに消す。`L_tmpnam` は 20、`P_tmpdir` は `"/tmp"`（Linux と同じ）。
- **前の起動の記録**: `/var/log/dmesg`（今の起動）、`/var/log/dmesg.1`（前の起動。固まって再起動したときに、何が起きたかを見る。最後の 5 秒ほどは入らないことがある）。
- **メモリ**: `mem`（ヒープ、最後のアプリのヒープの大きさと free されなかった量、ファイルのキャッシュ、SD カードの読み書き）。
- **QEMU**（`make qemu`）: USB・ネットワークはない（`usb: not available`）、PMU はサイクルだけ、速さは実機と違う。動きの確認は QEMU でもよいが、速さ・ネットワーク・USB は実機で。

---

## 17. よくある落とし穴（チェックリスト）

- [ ] キーを 1 つずつ読みたいのに、既定のまま `getchar` している → Enter を押すまで届かない（行の単位）。`tcsetattr` で `ICANON`・`ECHO` を外す（8.2）。
- [ ] ヘッダーを `#include` していない関数がある → エラー。
- [ ] `fork`・`exec`・`memalign` などを使っている → `undefined symbol` か、いつも失敗する形だけ。5.2。
- [ ] SIGINT の関数を登録して、待たずに計算し続けている → Ctrl-C が届かない。Ctrl-\ で止める（6.5）。
- [ ] POSIX の関数の宣言が見えない → `-D_DEFAULT_SOURCE` を `compile_flags.txt` に。
- [ ] `atexit` に後始末を任せている → Ctrl-C・例外で止まったときは呼ばれない（`main` から戻る・`exit` のときは呼ばれる）。
- [ ] 大きな配列を局所変数にしている（64KB 超） → malloc か static に。
- [ ] `char` を符号つきだと思っている → 符号なし。必要なら `signed char`。
- [ ] 2 つのファイルに同じグローバル（`int x;`）がある → `multiple definition`。片方を `extern` に。
- [ ] テスト用の main が同じフォルダにある → Makefile があればそれに従う。なければ `.runignore` に書く。
- [ ] ファイル名の大文字・小文字で区別しようとしている → FAT は区別しない。
- [ ] 書いたらすぐ電源を切る → 最大 1 秒分失われる。`sync`。
- [ ] サービスの `service_poll` の中で待っている → ほかのサービスが止まる（5 秒を超えると、そのサービスが止められる）。
- [ ] `__DATE__`・`__TIME__` を使っている → 毎回コンパイルし直すので起動が遅い。
- [ ] 同時に 253 個を超えるファイルを開いている → 開けない（EMFILE）。
- [ ] 実行のたびに前の値が残ると思って static 変数を使っている → 毎回初期値から。ファイルに書く。

---

## 18. 開発の流れ

- **Pi 5 で書いて送る**: `nos.py run prog.c [引数]`（送って作って動かす）、`nos.py push`・`pushdir`（置く）、`nos.py cmd 'シェルのコマンド'`。HTTP でも送れる（`curl -T FILE http://192.168.7.2/root/apps/x.c`）。ssh なら `scp FILE monocs:/root/apps/`。
- **Monocs の上で書く**: `mi ファイル`。ssh・telnet でつなぐと、ウィンドウの大きさも伝わる。PC のエディタで直接書くなら `sshfs monocs:/ ~/monocs`。Monocs で `run -w FILE.c|DIR` を動かしておくと、保存するたびに動かし直す（動いていれば止めて。コンパイルのエラーなら次の保存を待つ。Ctrl-C で終わり。2026-12-03）。
- **Pi 5 のエディタ（clangd）**: フォルダの `compile_flags.txt` はそのまま clangd が読める。`-I` に Monocs のヘッダー（リポジトリの `os/api/include`、picolibc のヘッダー）を足すと補完が効く。
- **QEMU で試す**: `make sdimage` のイメージに入れて `make qemu`（または `tools/test/qdrive.py`）。
- **OS の側を変えたくなったら**（使える関数を増やすなど）: リポジトリの `CLAUDE.md` の作業ルールに従う（`make`、`tools/test/verify.sh`、実機は `tools/test/hwcheck.sh`）。

---

## 19. 参考にするファイル

| 知りたいこと | ファイル |
|---|---|
| 使える関数の一覧 | `os/api/api.def` |
| 独自の API の説明 | `os/api/include/monocs.h` |
| サンプル | `samples/`（hello、primes_mc、libc_mc、tcp_echo、http_get、tui、curses_demo、crash） |
| 付いてくるアプリ（書き方の例） | `bin/`（ls、less、grep など） |
| サービスの例 | `services/`（httpd、telnetd、sntp、wifid） |
| 仕組みと経緯 | `CLAUDE.md` |
| 実機の手順 | `docs/hardware-test.md` |
| OS の全体 | [リファレンスマニュアル](manual/README.md) |
| 順に学ぶ | [入門](tutorial/README.md) |
