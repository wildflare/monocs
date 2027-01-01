# 他のプロジェクトから来たもの（Third-party components）

[English](THIRD_PARTY.md) | 日本語

Monocs 自身は MIT ライセンス（`LICENSE`、Copyright (c) 2026 asamizu）です。次のものは、それぞれのライセンスに従います。
カーネル（`kernel8.img`）と SD カードのイメージには、このうち slimcc（`cc/`）・picolibc・FatFs・lwIP が入っています。
BearSSL は SD カードの `/usr/lib/bearssl`、mbedTLS は `/usr/lib/mbedtls`、zlib は `/usr/lib/z`、nghttp2 は `/usr/lib/nghttp2`、MD4C は `/usr/lib/md4c`、stb_image は `/usr/lib/stb_image`、raylib は `/usr/lib/raylib`、libcurl は `/usr/lib/curl`、curl のコマンドは `/usr/bin/curl`、libpcap は `/usr/lib/pcap`、tcpdump は `/usr/bin/tcpdump`、jq は `/usr/bin/jq`、libevent は `/usr/lib/event`、ncurses は `/usr/lib/ncursesw`、XZ Utils は `/usr/lib/lzma`・`/usr/lib/xzcli`、Zstandard は `/usr/lib/zstd`・`/usr/lib/zstdcli`（どれもソースのまま）、awk は `/usr/bin/awk`（ソースのまま）、Wi-Fi のファームウェアは `/usr/lib/firmware/brcm` に入ります。
SD カードのイメージには、それぞれのライセンスの文を `/usr/share/licenses/名前/` に入れています（`tools/mksd.sh`）。

エディタ mi とファイルマネージャー fd は作者の別のプロジェクトで、Monocs と同じ MIT ライセンスです（Copyright (c) 2026 asamizu）。SD カードのイメージの `/usr/bin/mi` と `/root/apps/fd`（fd は Release のイメージだけ）に、ライセンスの文 `LICENSE` と一緒にソースのまま入ります。
イメージを作るときに、Makefile の `MI_SRC`・`tools/port/apps.sh` の `FD_SRC` のフォルダから写します。リポジトリには入れていないので、そのフォルダがなければ入らないイメージになります。

Release のイメージには、同じ作者のブラウザの端末 [postty](https://github.com/wildflare/postty)（MIT）も、`/root/postty` にソースのまま `LICENSE` と一緒に入ります。ページに入っているフォントの字のライセンスは `/root/postty/web/css/OFL.txt`（SIL Open Font License）です。

Release のイメージ（`make sdimage-release`。`docs/release.md`）には、エディタ GNU nano 9.3 も入ります。nano は GPLv3 です。`/root/apps/nano` にソースのまま、ライセンスの文 `COPYING` と一緒に入れています（`tools/port/nano.sh` が gnu.org から取ってきて署名を確かめる。リポジトリには入れていない）。nano は別のプログラムとして並べて入れているだけで、Monocs 自身のライセンスは MIT のままです。

| もの | 場所 | ライセンス | ライセンスの文 |
|---|---|---|---|
| slimcc（コンパイラ slimcc-a64 の元） | `cc/`（書き換えたもの）、`third_party/slimcc`（元のまま） | MIT（Copyright (c) 2019 Rui Ueyama、2023-2026 Hsiang-Ying Fu） | `cc/LICENSE` |
| picolibc（C ライブラリ） | `third_party/picolibc` | BSD 系（ファイルごとに複数） | `third_party/picolibc/COPYING.picolibc` |
| FatFs（FAT ファイルシステム） | `third_party/fatfs` | FatFs のライセンス（BSD 1 条項相当） | `third_party/fatfs/LICENSE.txt` |
| lwIP（TCP/IP） | `third_party/lwip` | BSD 3 条項 | `third_party/lwip/COPYING` |
| BearSSL（TLS・暗号） | `third_party/bearssl` | MIT | `third_party/bearssl/LICENSE.txt` |
| curl・libcurl（8.24.0。HTTP・HTTPS などの転送。2026-12-13 に、それまでの自作の小さな curl と置き換えた） | `third_party/curl`（元のまま。configure と版の番号は `tools/curl/mkcurl.sh`） | curl のライセンス（MIT 型） | `third_party/curl/COPYING` |
| Mbed TLS（TLS・暗号。3.6.8、長期サポート版。curl の TLS） | `third_party/mbedtls`（元のまま。設定は `lib/mbedtls/mbedtls_config.h`） | Apache-2.0 か GPL-2.0-or-later（Monocs は Apache-2.0 で使う） | `third_party/mbedtls/LICENSE` |
| zlib（圧縮と展開。1.4。curl の `--compressed` と `-lz`） | `third_party/zlib`（元のまま。zconf.h は zlib の configure と同じ書き換えを `tools/tls/mklib.sh` がする） | zlib のライセンス | `third_party/zlib/LICENSE` |
| nghttp2（HTTP/2。1.72.0。curl の HTTP/2 と `-lnghttp2`） | `third_party/nghttp2`（元のまま。使うのは `lib/` だけ。nghttp2ver.h の版は configure と同じものを `tools/tls/mklib.sh` が入れる） | MIT | `third_party/nghttp2/COPYING` |
| MD4C（マークダウンの読み取り。0.6.0。`mdv` と `-lmd4c`） | `third_party/md4c`（元のまま。使うのは `src/` だけ） | MIT | `third_party/md4c/LICENSE.md` |
| stb_image（画像の読み込み。2.34、nothings/stb の 1da9ade1。`mdv` と `-lstb_image`） | `third_party/stb_image`（元のまま） | パブリックドメインか MIT | `third_party/stb_image/stb_image.h` の終わり |
| raylib（C の 2D・3D のグラフィックス。6.2。`-lraylib`） | `third_party/raylib`（元のまま。`tools/raylib/mkraylib.sh` が写すときに `third_party/patches/raylib/0001-monocs.patch` を当てる。端末に出す部分は自作の `lib/raylib/`） | zlib | `third_party/raylib/LICENSE`（raylib が読み込む `src/external/` の 1 ファイルのライブラリは、それぞれのファイルの中に。パブリックドメイン・MIT など） |
| libpcap（パケットの写しを取る。1.11.1。`-lpcap`） | `third_party/libpcap`（元のまま。機種ごとの部分は自作の `lib/pcap/pcap-monocs.c`。autoconf・configure・bison・flex は `tools/tcpdump/mktcpdump.sh`） | BSD 3 条項・4 条項など（各ファイルの頭に。bison が作る grammar.c は、bison の例外付きの GPL） | `third_party/libpcap/LICENSE` |
| tcpdump（4.99.7） | `third_party/tcpdump`（元のまま。libcrypto なしで作るので、ESP の復号はしない） | BSD 3 条項・4 条項など（各ファイルの頭に） | `third_party/tcpdump/LICENSE` |
| jq（JSON を扱うコマンド。1.8.2） | `third_party/jq`（元のまま。autoconf・configure は `tools/jq/mkjq.sh`。10 進の計算の decNumber を含む） | MIT（decNumber は ICU のライセンス） | `third_party/jq/COPYING`、`third_party/jq/vendor/decNumber/ICU-license.html` |
| Oniguruma（正規表現。jq が使う。jq 1.8.2 が指す版） | `third_party/oniguruma`（元のまま） | BSD 2 条項 | `third_party/oniguruma/COPYING` |
| libevent（イベントのライブラリ。2.1.12） | `third_party/libevent`（元のまま） | BSD 3 条項 | `third_party/libevent/LICENSE` |
| ncurses（端末の画面のライブラリ。6.6。作者の公式のリポジトリ ThomasDickey/ncurses-snapshots の v6_6。GNU の配布物と中身が同じことを確かめた） | `third_party/ncurses`（元のまま。configure と生成するソースは `tools/ncurses/mkncurses.sh`） | X11 型（MIT 相当） | `third_party/ncurses/COPYING` |
| The One True Awk（awk。上流の bsd-features 版 20250804 を FreeBSD の contrib/one-true-awk（b45a181a）から写した。上流の github.com/onetrue-awk/awk は 2026-11-27 に取れなかった） | `third_party/awk`（元のまま） | Lucent Technologies の許諾（MIT 相当） | `third_party/awk/LICENSE` |
| FreeBSD の grep（grep。「2.6.0-FreeBSD」、freebsd-src の usr.bin/grep、a74c77cc） | `third_party/grep`（元のまま。動かすための部品は `tools/grep`） | BSD 2 条項 | `third_party/grep/LICENSE` |
| XZ Utils（xz・unxz・xzcat と liblzma。5.8.5） | `third_party/xz`（元のまま。config.h とファイルの一覧は `lib/lzma`・`lib/xzcli`） | liblzma は 0BSD。xz のコマンドは 0BSD と、一部が GPLv2+・LGPLv2.1+ | `third_party/xz/COPYING`・`COPYING.0BSD`・`COPYING.GPLv2` |
| Zstandard（zstd・unzstd・zstdcat と libzstd。1.6.0） | `third_party/zstd`（元のまま） | BSD 3 条項か GPLv2（どちらかを選べる） | `third_party/zstd/LICENSE`・`COPYING` |
| Telescope（Gemini・Gopher のブラウザ。0.11。イメージには入れない） | `third_party/telescope`（元のまま。`tools/port/telescope.sh` が写すときに `third_party/patches/telescope/` のパッチを当てる） | ISC など（各ファイルの頭に） | `third_party/telescope/LICENSE` |
| Wi-Fi のファームウェア（CYW43436s） | `third_party/firmware` | Synaptics・Cypress のバイナリの再配布の許諾（変更・逆アセンブルは禁止） | `third_party/firmware/brcm/LICENCE.cypress`・`LICENCE.synaptics`、`third_party/firmware/README.md` |
| Raspberry Pi のファームウェア・デバイスツリー | SD カードのルートと `/boot`（イメージを作る Pi 5 の `/boot/firmware` から写す。リポジトリには入れない） | Broadcom の再配布の許諾 | `/boot/LICENCE.broadcom` |
| GNU nano（エディタ。9.3。Release のイメージだけ） | SD カードの `/root/apps/nano`（ソースのまま。`tools/port/nano.sh`。リポジトリには入れない） | GPLv3 | `/root/apps/nano/COPYING` |
| LibreQuake（ゲームデータ。v0.09-beta の軽い版。画面の動画だけ） | `docs/images/quake.webp`（データはリポジトリにもイメージにも入れない。`tools/port/quake.sh` が取ってくる） | BSD 3 条項 | https://github.com/lavenderdotpet/LibreQuake の Release の書庫の中の `id1/docs/COPYING` |
| MicroPython（1.29.0。Release のイメージだけ） | SD カードの `/root/apps/micropython`（ソースのまま。設定・スレッド・machine の部分は `tools/port/micropython/` のもの。`tools/port/micropython.sh`。リポジトリには入れない） | MIT。中の littlefs・re1.5 は BSD 3 条項、FatFs は BSD 1 条項相当、uzlib は zlib、Berkeley DB 1.xx は BSD | `/root/apps/micropython/LICENSE`・`LICENSE.micropython-lib`・`lib/berkeley-db-1.xx/README.Impt.License.Change`、各ソースの頭 |
| 認証局の証明書 | SD カードの `/etc/ssl/certs/ca-certificates.crt`（イメージを作る機械のものを写す。リポジトリには入れない） | Mozilla の一覧（MPL 2.0） | Debian の ca-certificates |
