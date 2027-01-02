# 10. OS の開発

日本語 | [English](../en/manual/10-development.md)

Monocs 自身を直すときの手順です。Linux の機械で行います（確かめているのは Raspberry Pi 5）。

## 作る

```sh
git clone --recursive https://github.com/wildflare/monocs
cd monocs
sudo apt install build-essential gdb qemu-system-arm qemu-user picocom \
    mtools dosfstools fdisk meson ninja-build autoconf automake libtool bison flex
```

| コマンド | すること |
|---|---|
| `make` | カーネル `build/kslim/kernel8.img` |
| `make qemu` | QEMU で動かす（終わりは Ctrl-A、X） |
| `make sdimage` | SD カードのイメージ `build/sdcard.img`（Raspberry Pi のファームウェアを `/boot/firmware` から写す） |
| `make sdimage-release` | 配布と同じイメージ（mi・fd・postty・nano・MicroPython 入り） |
| `make install-mdv` | マークダウンを読む `mdv` を Linux 用に作り、`~/.local/bin` に入れる |
| `make mdv-pack` | `mdv` だけを Linux・Windows（MSYS2）で作れるフォルダと zip を `build/` に作る |

- `sdimage-release` には、別のリポジトリの [miniedit](https://github.com/wildflare/miniedit)・[filedeck](https://github.com/wildflare/filedeck)・[postty](https://github.com/wildflare/postty) が要ります。clone して、`MI_SRC=… FD_SRC=… POSTTY_SRC=…` でそのフォルダを渡します。
- x86 の PC では `make CROSS_COMPILE=aarch64-linux-gnu-` で作れるはずですが、まだ試していません。

## 実機を操作する（nos.py）

```sh
export NOS_HOST=monocs.local       # ssh で。なければ USB シリアル
alias nos='python3 tools/uart/nos.py'

nos cmd 'ls /'                     # コマンド
nos push FILE /path                # ファイル
nos pushdir DIR /path              # フォルダ
nos run hello.c                    # 送って動かす
nos kernel                         # カーネルを入れ替えて再起動
nos log                            # dmesg
```

実機でアプリが動いていると、待つか止まります。`--stop-app` でアプリを止めて続けます（エディタの保存していない編集は消えます）。

## カーネルを入れ替える

`make && nos kernel`。ssh のときは、新しいカーネルを 1 回だけ試し、つながらなければ約 2 分で前のカーネルに戻ります。
起動のごく初めで止まるカーネルだけは戻せないので、SD カードを PC に差して `boot/kernel8.img` を戻します。

## ほかのものを入れ替える

| もの | 方法 |
|---|---|
| コマンド・サービス | `sh tools/update_bin.sh` |
| ライブラリ | `sh tools/tls/mklib.sh && nos pushdir build/lib /usr/lib` |
| 自分のアプリ | `sh tools/apps/push.sh DIR` |

新しい OS の関数を使うものは、先にカーネルとヘッダー（`/usr/include/monocs.h` など）を入れます。

## 試験

| コマンド | 中身 |
|---|---|
| `sh tools/test/verify.sh quick` | 検証一式（QEMU。数分） |
| `make cc-test` | コンパイラ |
| `sh tools/test/hwcheck.sh` | 実機 |

ほかは `tools/test/README.md`。

## Monocs の上で Monocs を作る

```sh
make sdimage-self && nos pushdir build/selfsrc /usr/src/kernel      # Linux で
```

```sh
cd /usr/src/kernel                                                  # Monocs で
cc -o buildlibc buildlibc.c && ./buildlibc                          # C ライブラリ
cc -o build-kernel build.c && ./build-kernel                        # カーネル
```

できたものは、Linux で作ったものと 1 バイトも違いません。
