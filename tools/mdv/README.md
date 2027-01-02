# mdv

マークダウンを端末で読む。画像と、Mermaid の円グラフ・棒グラフ・折れ線も出す。自作 OS の Monocs に付いてくるコマンドで、Linux と Windows でも同じソースで動く。

```
mdv README.md
```

`h` で使い方、`q` で終わる（`Esc` は、選択を消す・前の文書へ戻る・終わる）。マウスでなぞるとコピー、コードはダブルクリックで全部（折り返しや飾りは入らない）。グラフの見本は [charts.md](charts.md)。

## 作り方

| | 要るもの | 作る |
|---|---|---|
| Linux | GCC 14 以降、make | `make`（`make install` で `~/.local/bin` に入れる） |
| Windows | MSYS2 の MINGW64 | MINGW64 のシェルで `make`、または `build.bat` |

Windows で要るパッケージ:

```
pacman -S --needed make mingw-w64-x86_64-gcc
```

できた `mdv.exe` は 1 つだけで動く（DLL は要らない）。PATH の通ったフォルダに置く。

## Windows で

- Windows 10 の 1903 以降。画像を点のまま（Sixel で）出せるのは Windows Terminal 1.22 以降で、ほかの端末では色付きの四角になる
- ファイルは引数で渡す。PowerShell の `type a.md | mdv` は、日本語が化けることがある（PowerShell が文字を変換するため）

## 中身

`src/` が mdv、`win/` が Windows に合わせる部分、`lib/` はほかの人が作った部品（MD4C: MIT、stb_image: MIT かパブリックドメイン）。元は Monocs のリポジトリの `bin/mdv` と `tools/mdv`。
