# Release の作り方

GitHub の Releases に置く SD カードのイメージの作り方（2026-12-04 にユーザーと決めた）。

## 置くもの

| ファイル | 中身 |
|---|---|
| `monocs-X.Y.Z-sdcard.img.xz` | `make sdimage-release` のイメージ（128MB。2026-12-26 から。64MB では、nano・mdv・raylib・curl を一度ずつ使うとコンパイルのキャッシュで一杯になった）: `make sdimage` と同じ中身（エディタ mi は `/usr/bin/mi`）に、エディタ GNU nano・MicroPython（2026-12-27 から）・ファイルマネージャー fd を `/root/apps` に足したもの |
| `monocs-X.Y.Z-sdcard.img.xz.sha256` | `sha256sum` の形 |

タグは `vX.Y.Z`、Release の名前は `Monocs X.Y.Z (YYYY-MM-DD)`（2026-12-15 から。それまでの 3 つはタグ
`vYYYY.MM.DD`・名前 `Monocs YYYY-MM-DD`・ファイル `monocs-YYYYMMDD-sdcard.img.xz` で、公開したまま残す）。

## 版

セマンティック バージョニング（2026-12-15、ユーザーと合意。semver.org）。前のリリースと比べて:

- 1.0 の前（今）: ふつうのリリースは右を上げる（0.1.4 → 0.1.5。ユーザーの「まだ 0.1.4 ぐらいでいい」から）。
  真ん中は大きな区切りのとき（何を区切りにするかはユーザーと決める）。1.0 の前は、約束した関数も変わることがある。
- 1.0 は、約束した関数（C の規格・POSIX の部分と monocs.h などの Monocs の関数。CLAUDE.md の「第一条件」）の一覧を
  固めたときにする（いつにするかはユーザーと決める）。1.0 の後は、約束した関数の互換を壊したら左、関数・機能を
  足したら真ん中、直しだけなら右。
- 日付のタグだったリリースは、順に 0.1.1（v2026.11.29）・0.1.2（v2026.12.04）・0.1.3（v2026.12.11）と見なす（次は 0.1.4）
  （tools/version.sh が読み替える。公開したタグは書き換えない）。

Monocs の版はタグから決まる（`tools/version.sh` が make のたびに `git describe` で `build/gen/version.h` を作り、
`os/kernel/version.c` だけが読む）。タグのコミットなら `0.1.4`、その後なら `0.1.4+17.g65295e4`（タグから 17 コミット
先）、未コミットの変更があれば後ろに `.dirty`。出るところは起動の表示・シェルの案内・`uname -r`・`/etc/os-release`
（起動のときにカーネルの版から書き直す。VERSION_ID は「+」の前だけ）。README のバッジは shields.io が最新の
Release を見て出す。

そのため **イメージを作る前に、手元でタグを付ける**（付けないと、イメージの版が前のタグの「+N.g…」になる）。

## nano・mi・fd・postty・MicroPython

- 初めての人がすぐに C を書けるように、エディタを 1 つ入れる。前は自作の mi を `/usr/bin/mi` に入れていたが、
  mi のフォルダに LICENSE がなく入らなかったので、nano にした（README・入門・マニュアルも nano）。2026-12-04 に mi・fd の
  リポジトリに LICENSE（MIT）をコミットしたので、mi（mkimg.sh の `MI_SRC`、`/usr/bin/mi`）と fd（apps.sh の `FD_SRC`、
  git が管理しているファイル、`/root/apps/fd`）も入る。fd の e は PATH の mi を呼ぶ。
  2026-12-26 から、もとは公開用のフォルダ（`~/dev/tools/miniedit-public`・`filedeck-public`。GitHub のものと同じ）。作る前に、
  元のフォルダの直しが公開用にも入っているかを確かめる。
  フォルダが手元になければ GitHub（wildflare/miniedit・filedeck・postty）から取ってきて、`MI_SRC=… FD_SRC=… POSTTY_SRC=…
  make sdimage-release` で渡す。
- 置き場所は `/root/apps/nano`（ソースのまま。GPLv3、COPYING も入れる）。初めて打ったときに nano 自身をコンパイルする
  （実機で約 13 秒、QEMU で約 40 秒）。
- ブラウザの端末 postty（2026-12-26 から。ユーザーの希望）: `/root/postty` と `/root/apps/,files.c`。apps.sh の `POSTTY_SRC`（既定は
  公開用のフォルダ `~/dev/tools/postty-public`）のコミットから写し、ページ（build/page.h）は作っておく。暗号化のない入口なので
  自動では始めない（/etc/services.txt にコメントの行だけ）。
- MicroPython（2026-12-27 から。ユーザーと合意: 標準のコマンドにはせず、Release のイメージにだけ入れる）: `/root/apps/micropython`。
  `tools/port/micropython.sh` が、決めた版（コミットのハッシュ）を取ってきて作る。初めの 1 回のコンパイルは実機で約 18 秒。
- nano を取ってきて署名を確かめ、集めるのは `tools/port/nano.sh`（`tools/port/apps.sh` から）。リポジトリには入れない。
- vim・Lua・SQLite・QuickJS も `APPS='vim lua sqlite3 qjs' sh tools/port/apps.sh DIR` で同じ形に集められる（作者の公開して
  いるハッシュで確かめる。Release には入れないことにした、2026-12-04）。入れたイメージは
  `SIZE_MB=256 APPS=DIR tools/mkimg.sh`（vim の runtime だけで約 30MB）。

## 手順

1. 手元の main を push してから作る（イメージは push したコミットから作る）。
   その前に、比べる用の GCC 版のカーネルでも確かめる: `GCC=1 sh tools/test/verify.sh quick`（2026-12-15 から、ふだんの検証は標準の slimcc 版だけ。docs/simplify.md の B6）。
   作業ツリーに変更がないこと（あると版が `.dirty` になる）。
2. `git tag vX.Y.Z` してから `make sdimage-release`（できるのは `build/sdcard-release.img`。sdcard.img を作り直して移す）。
3. QEMU で確かめる: イメージの写しで `nano --version`・`micropython -c "print(1)"` と `run /usr/share/samples/hello.c` など（`tools/test/qdrive.py`）。
   起動の表示・`uname -r` が `X.Y.Z` だけ（「+」・`.dirty` がない）ことも確かめる。
4. イメージに Pi 5 のパス・家のネットワークの情報が入っていないかを調べる:
   `grep -a -o -e '/home/[^" ]*' -e '192\.168\.3\.[0-9]*' build/sdcard-release.img | sort | uniq -c`
5. `build/release` に `monocs-X.Y.Z-sdcard.img` の名前で写して `xz -T4 -9`、`sha256sum F > F.sha256`。
6. `git push origin vX.Y.Z` してから `gh release create vX.Y.Z --target main --title "Monocs X.Y.Z (YYYY-MM-DD)" --notes-file NOTES.md F F.sha256`
   （gh は `gh auth login` してあること）。説明は前の Release に合わせ、作ったコミット・主な変更・nano の初回の
   コンパイルの時間を書く。
