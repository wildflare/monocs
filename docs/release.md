# Release の作り方

GitHub の Releases に置く SD カードのイメージの作り方（2026-12-04 にユーザーと決めた）。

## 置くもの

| ファイル | 中身 |
|---|---|
| `monocs-YYYYMMDD-sdcard.img.xz` | `make sdimage-release` のイメージ（64MB）: `make sdimage` と同じ中身（エディタ mi は `/usr/bin/mi`）に、エディタ GNU nano と ファイルマネージャー fd を `/root/apps` に足したもの |
| `monocs-YYYYMMDD-sdcard.img.xz.sha256` | `sha256sum` の形 |

タグは `vYYYY.MM.DD`、Release の名前は `Monocs YYYY-MM-DD`。

## 版

Monocs の版はこのタグから決まる（2026-12-15。`tools/version.sh` が make のたびに `git describe` で
`build/gen/version.h` を作り、`os/kernel/version.c` だけが読む）。タグのコミットなら `2026.12.11`、その後なら
`2026.12.11+17.g65295e4`（タグから 17 コミット先）、未コミットの変更があれば後ろに `.dirty`。出るところは
起動の表示・シェルの案内・`uname -r`・`/etc/os-release`（起動のときにカーネルの版から書き直す。VERSION_ID は
「+」の前だけ）。README のバッジは shields.io が最新の Release を見て出す。

そのため **イメージを作る前に、手元でタグを付ける**（付けないと、イメージの版が前のタグの「+N.g…」になる）。

## nano・mi・fd

- 初めての人がすぐに C を書けるように、エディタを 1 つ入れる。前は自作の mi を `/usr/bin/mi` に入れていたが、
  mi のフォルダに LICENSE がなく入らなかったので、nano にした（README・入門・マニュアルも nano）。2026-12-04 に mi・fd の
  リポジトリに LICENSE（MIT）をコミットしたので、mi（mkimg.sh の `MI_SRC`、`/usr/bin/mi`）と fd（apps.sh の `FD_SRC`、
  git が管理しているファイル、`/root/apps/fd`）も入る。fd の e は PATH の mi を呼ぶ。
- 置き場所は `/root/apps/nano`（ソースのまま。GPLv3、COPYING も入れる）。初めて打ったときに nano 自身をコンパイルする
  （実機で約 20 秒、QEMU で約 40 秒）。
- 取ってきて署名を確かめ、集めるのは `tools/port/nano.sh`（`tools/port/apps.sh` から）。リポジトリには入れない。
- vim・Lua・SQLite・QuickJS も `APPS='vim lua sqlite3 qjs' sh tools/port/apps.sh DIR` で同じ形に集められる（作者の公開して
  いるハッシュで確かめる。Release には入れないことにした、2026-12-04）。入れたイメージは
  `SIZE_MB=256 APPS=DIR tools/mkimg.sh`（vim の runtime だけで約 30MB）。

## 手順

1. 手元の main を push してから作る（イメージは push したコミットから作る）。
   作業ツリーに変更がないこと（あると版が `.dirty` になる）。
2. `git tag vYYYY.MM.DD` してから `make sdimage-release`（できるのは `build/sdcard-release.img`。sdcard.img を作り直して移す）。
3. QEMU で確かめる: イメージの写しで `nano --version` と `run /usr/share/samples/hello.c` など（`tools/test/qdrive.py`）。
   起動の表示・`uname -r` が `YYYY.MM.DD` だけ（「+」・`.dirty` がない）ことも確かめる。
4. イメージに Pi 5 のパス・家のネットワークの情報が入っていないかを調べる:
   `grep -a -o -e '/home/[^" ]*' -e '192\.168\.3\.[0-9]*' build/sdcard-release.img | sort | uniq -c`
5. `build/release` に `monocs-YYYYMMDD-sdcard.img` の名前で写して `xz -T4 -9`、`sha256sum F > F.sha256`。
6. `git push origin vYYYY.MM.DD` してから `gh release create vYYYY.MM.DD --target main --title "Monocs YYYY-MM-DD" --notes-file NOTES.md F F.sha256`
   （gh は `gh auth login` してあること）。説明は前の Release に合わせ、作ったコミット・主な変更・nano の初回の
   コンパイルの時間を書く。
