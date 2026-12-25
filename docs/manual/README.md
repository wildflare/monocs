# Monocs リファレンスマニュアル

日本語 | [English](../en/manual/README.md)

Raspberry Pi Zero 2 W で動く、C で書いたシンプルな OS「Monocs」の使い方です。

```
$ ssh monocs@monocs.local  # PC から入る
/root> nano hello.c        # C を書く
/root> run hello.c         # その場でコンパイルして動かす
Hello, Monocs!
/root> poweroff            # 止める
```

| 章 | 内容 |
|---|---|
| [1. Monocs とは](01-overview.md) | できること、Linux との違い |
| [2. 用意と最初の起動](02-setup.md) | SD カード、配線 |
| [3. つなぎ方](03-connect.md) | USB、Wi-Fi、SSH、ファイルの転送 |
| [4. シェル](04-shell.md) | キー、書き方 |
| [5. ファイルとフォルダ](05-files.md) | フォルダの役割、電源の切り方 |
| [6. プログラムを作って動かす](06-programs.md) | run、make、ライブラリ、デバッガー |
| [7. サービス](07-services.md) | 裏で動くプログラム |
| [8. ネットワーク](08-network.md) | Wi-Fi、curl、ソケット |
| [9. ハードウェア](09-hardware.md) | GPIO、I2C、SPI、UART、PWM、GPU |
| [10. OS の開発](10-development.md) | ビルド、カーネルの入れ替え、試験 |
| [11. 困ったとき](11-troubleshooting.md) | 落ちた、固まった、つながらない |
| [12. OS の中身](12-internals.md) | メモリ、コア、ソースの場所 |
| [13. コマンド一覧](13-commands.md) | 全部のコマンド |
| [14. 付録](14-appendix.md) | 上限、ないもの、ライセンス |
| [BASIC](basic.md)・[BASIC リファレンス](basic-reference.md) | N88-BASIC 風の `basic` |

プログラムを書くときの詳しい説明は [プログラミングの手引き](../programming-guide.md)、初めての人は [入門](../tutorial/README.md) からどうぞ。
