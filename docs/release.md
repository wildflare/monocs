# Release の作り方

GitHub の Releases に置く SD カードのイメージの作り方（2026-12-04 に決めた）。

## 置くもの

| ファイル | 中身 |
|---|---|
| `monocs-YYYYMMDD-sdcard.img.xz` | `make sdimage` のイメージ（64MB） |
| `monocs-YYYYMMDD-sdcard-apps.img.xz` | 上と同じ中身に、`/root/apps` の Linux のアプリ（ソースのまま）を足したもの（`make sdimage-apps`、256MB） |
| それぞれの `.sha256` | `sha256sum` の形 |

タグは `vYYYY.MM.DD`、Release の名前は `Monocs YYYY-MM-DD`。

## アプリ入りのイメージ

`tools/port/apps.sh` が作者の公開しているところから取ってきて、ハッシュ（Lua・vim・QuickJS は SHA-256、SQLite は
SHA3-256）か署名（nano）を確かめ、`build/apps/root` に集める。リポジトリには入れない。

| `/root/apps` | 版 | ライセンス |
|---|---|---|
| vim | 9.2.1373（runtime は `/root/.local/share/vim/vim92`） | Vim のライセンス |
| nano | 9.3 | GPLv3 |
| lua | 5.4.9（`make posix` の作り方を `.monocs-make` に） | MIT |
| sqlite3 | 3.54.1 | パブリックドメイン |
| qjs | QuickJS e585640f | MIT |

- vim の configure は Pi 5 で cross として流す（`tools/port/monocs-cc`）。できた `auto/` からは Pi 5 のパス・ユーザー名・
  機械の名前を消す（apps.sh が確かめる）。
- fd・mi（作者の別のプロジェクト）は、フォルダに LICENSE があるときだけ入れる（apps.sh の `FD_SRC`・`MI_SRC`、
  mkimg.sh の `MI_SRC`）。
- 版を上げるときは apps.sh の URL とハッシュを直し、QEMU で全部のアプリが動くことを確かめる。初回はどれもコンパイルが
  要る（QEMU で vim 約 80 秒、nano 約 40 秒、SQLite 約 40 秒）。

## 手順

1. 手元の main を push してから作る（イメージは push したコミットから作る）。
2. `make sdimage-apps && make sdimage`（順はこのとおり: sdimage-apps は sdcard.img を作り直して移す）。
3. QEMU で確かめる: アプリ入りのイメージの写しで `lua -v`、`sqlite3 -version`、`qjs -e …`、`nano --version`、
   `vim --version`（`tools/test/qdrive.py`）。
4. イメージに Pi 5 のパス・家のネットワークの情報が入っていないかを調べる:
   `grep -a -o -e '/home/[^" ]*' -e '192\.168\.3\.[0-9]*' build/sdcard*.img | sort | uniq -c`
   （vim・SQLite の説明書の中の例 `/home/user/.bashrc` などは作者のもの）。
5. `build/release` で名前を付けて `xz -T4 -9`、`sha256sum F > F.sha256`。
6. `gh release create vYYYY.MM.DD --target main --title "Monocs YYYY-MM-DD" --notes-file NOTES.md 4 つのファイル`
   （gh は `gh auth login` してあること）。説明は前の Release に合わせ、作ったコミット・アプリの一覧・初回の
   コンパイルの時間を書く。
