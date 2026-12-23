# Monocs リファレンスマニュアル

日本語 | [English](../en/manual/README.md)

Raspberry Pi Zero 2 W で動く、C で書いたシンプルなベアメタル OS「Monocs」の使い方と仕組みを、初めて使う人にもわかるようにまとめたものです。
しばらく触っていなくて使い方や作りを忘れたときも、ここから読めば思い出せるようにしています。

内容は 2026-11-21 の時点のものです。OS を変えたら、このマニュアルも直します。

## 目次

| 章 | 内容 | こんなときに |
|---|---|---|
| [1. Monocs とは](01-overview.md) | 考え方、できること・できないこと、Linux との違い | まず全体をつかみたい |
| [2. 用意と最初の起動](02-setup.md) | 要るもの、SD カードの作り方、配線（UART・USB・電源）、起動の確かめ方 | 初めて動かす |
| [3. つなぎ方](03-connect.md) | USB シリアル、UART、USB イーサネット、Wi-Fi、telnet、SSH、パスワードと鍵、ファイルの転送 | PC からつなぎたい |
| [4. シェル](04-shell.md) | 行の編集、書き方（パイプ・変数・if・for など）、環境変数、Ctrl のキー | コマンドを打つ |
| [5. ファイルとフォルダ](05-files.md) | フォルダの役割、FAT32 の性質、書き込みの遅れ、電源の切り方 | ファイルを扱う・電源を切る |
| [6. プログラムを作って動かす](06-programs.md) | run、名前で動かす、make、cc、キャッシュ、ライブラリ、Linux のソースを動かす | C を書いて動かす |
| [7. サービス](07-services.md) | 裏で動くプログラム（HTTP・telnet・SSH・Wi-Fi・時刻）、自分のサービスの書き方 | 裏で何か動かしたい |
| [8. ネットワーク](08-network.md) | アドレス、DNS、時刻合わせ、curl、HTTP サーバー、ソケット | ネットにつなぐ |
| [9. ハードウェア（GPIO など）](09-hardware.md) | ピン配置、GPIO・I2C・SPI・UART・PWM のコマンドとライブラリ | 電子工作 |
| [10. Pi 5 からの開発](10-development.md) | nos.py、カーネルの入れ替え（試しの起動）、更新、試験、セルフホスト | OS 自体を直す |
| [11. 調べる・困ったとき](11-troubleshooting.md) | dmesg、top、mem、perf、固まった・起動しないときの戻し方、非常用のシェル `rescue>` | うまく動かない |
| [12. OS の中身](12-internals.md) | 起動の順番、メモリの配置、コアの使い分け、ドライバ、VFS、シェルとカーネルの境目（`monocs_shell.h`）、コンパイラの組み込み、ソースの場所 | 作りを知りたい・直したい |
| [13. コマンド一覧](13-commands.md) | 組み込みのコマンドと /usr/bin のコマンド | コマンドを探す |
| [14. 付録](14-appendix.md) | 上限の数、ないもの、用語、関連する文書 | 細かいことを確かめる |
| [BASIC](basic.md) | N88-BASIC 風の BASIC（`basic`）の使い方 | BASIC で遊びたい |
| [BASIC リファレンス](basic-reference.md) | BASIC の文・関数・エラーを 1 つずつ、例と一緒に | 書き方を調べたい |

## ほかの文書との関係

- `docs/programming-guide.md`: Monocs の上でプログラムを書く人向けの詳しい手引き（使える関数、クセ、落とし穴）。第 6 章はその入口です。
- `docs/hardware-test.md`: 実機を最初に確かめたときの手順（LED での確かめ方など）。
- `docs/resume.md`: 開発を再開するときの短い手引き（よく使うコマンド、気をつけること、次の候補）。
- `CLAUDE.md`: 開発の経緯・測った数字・直した不具合のすべての記録。
- `docs/slimcc-codegen.md`・`docs/slimcc-compile-speed.md`: コンパイラ slimcc を良くする作業の手引き。

## 30 秒でわかる Monocs

```
$ ssh monocs                      # Pi 5 から Wi-Fi で入る（第 3 章）
/root> nano hello.c               # エディタで C を書く
/root> run hello.c                # その場でコンパイルして動かす（第 6 章）
Hello, Monocs!
/root> gpio readall               # GPIO の様子（第 9 章）
/root> poweroff                   # 書き出して止める（第 5 章）
```
