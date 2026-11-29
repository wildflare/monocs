# Monocs

Raspberry Pi Zero 2 W で動く、C で書いたシンプルなベアメタル OS です。電源を入れるとすぐシェルが出て、その場で C を書き、コンパイルして動かせます。

A simple bare-metal OS written in C for the Raspberry Pi Zero 2 W: boot straight into a shell, write C, compile it on the device and run it right away.
The documentation is in Japanese.

```
$ ssh monocs
/root> mi hello.c          # ミニエディタ mi で書く
/root> run hello.c         # その場でコンパイルして動かす。2 回目からはキャッシュを使う
Hello, Monocs!
/root> gpio readall        # 40 ピンの GPIO の様子
```

## 特徴

- **ソースのまま動かす**: OS の中に C23 のコンパイラ slimcc-a64 とリンカが入っていて、C のソースをメモリの上でコンパイルして動かします。付いてくるコマンドもサービスも C のソースのままです。
- **セルフホスト**: Monocs の上で、Monocs 自身の C ライブラリ picolibc と、コンパイラとリンカを含むカーネルを作り直せます。できたものは Linux 上のビルドと 1 バイトも違いません。
- **速さが命**: カーネルが動き出してからシェルまで約 1.5 秒、Wi-Fi で ssh できるまで約 6 秒です。小さなプログラムは 0.1 秒前後でコンパイルできます。
- **シンプルな作り**: 同時に動くアプリは 1 つです。ふつうのアプリは OS と同じアドレス空間・同じ特権で動き、システムコールを通さずに OS の関数を直接呼びます。4 つのコアのうち 1 つは裏で動くサービス用で、アプリはほかのコアを独り占めできます。
- **Linux に合わせた使い勝手**: bash に近いシェルと、Linux と同じ書き方で使える C ライブラリ・端末・ソケット・pthread・OpenMP があります。Lua・SQLite・vim・QuickJS をソースのまま動かしています。
- **つないで使う**: USB のシリアルとイーサネット、UART、内蔵 Wi-Fi、SSH、telnet、HTTP・HTTPS でつなげます。SSH では sftp・scp・sshfs も使え、HTTPS のページは curl で取れます。
- **電子工作**: GPIO・I2C・SPI・ソフトウェアの UART・PWM のコマンドとライブラリがあります。
- **実験: サンドボックスと C の Web**: ほかの人が作った C のプログラムを、安心して試せる仕組みを実験として作ってみました。`sandbox FILE.c` で動かすと、プログラムは画面に書く・キーを読むなどの限られたことしかできず、ファイル・ネットワーク・ハードウェアには触れません。
  この仕組みの上に、HTML の代わりに C のプログラムがページになっている小さな Web も試しに作りました。`cweb URL` で開き、リンクでほかのページに移れます。取ってきたページは、中身が変わっていないかを確かめてから動かします。詳しくは [docs/cweb.md](docs/cweb.md) を見てください。

## 動かす

要るもの:

- Raspberry Pi Zero 2 W、microSD カード、データも通る micro-B の USB ケーブル
- Zero 2 W をつなぐ PC。Linux なら USB シリアルと USB イーサネットの両方が使えます

試すだけなら、[Releases](https://github.com/wildflare/monocs/releases) にある `monocs-日付-sdcard.img.xz` を Raspberry Pi Imager などで SD カードに書き込めば済みます。

自分で作るときは Linux の機械が要ります。確かめているのは、Raspberry Pi OS 64 ビットを入れた Raspberry Pi 5 です。
x86 の PC でも `make CROSS_COMPILE=aarch64-linux-gnu-` で作れるようにしてありますが、まだ試していません。

```sh
git clone --recursive https://github.com/wildflare/monocs
cd monocs
sudo apt install build-essential gdb qemu-system-arm qemu-user picocom mtools
make             # カーネル build/kslim/kernel8.img を slimcc-a64 で作る
make qemu        # まず QEMU の raspi3b で試す
make sdimage     # SD カードのイメージ build/sdcard.img を作る
```

`build/sdcard.img` か配っているイメージを SD カードに書き込み、Zero 2 W の「USB」と書かれた内側の端子を PC につなぎます。電源もこの端子から入ります。
PC からは USB シリアルと USB イーサネットに見えます。Monocs のアドレスは 192.168.7.2 なので、PC の側には 192.168.7.1 を付けます。

イメージには、作者が作ったミニエディタ mi（mini editor）も入っています。端末で動く小さなテキストエディタで、Monocs の上でソースを書くのに使えます。
`mi FILE.c` で開き、保存は Ctrl-S、終了は Ctrl-Q です。Esc でメニューが出ます。

いちばん簡単な入り方は telnet です。USB からつないだときは、パスワードも鍵も要らず、そのままシェルになります。

```sh
telnet 192.168.7.2
```

ssh でも、USB からならパスワードなしで入れます。ホスト鍵は最初の起動で作られるので、カードを書き直すたびに変わります。

```sh
ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null root@192.168.7.2
```

USB シリアルなら `picocom /dev/serial/by-id/usb-Monocs_Monocs_console-if00` です。終えるときは Ctrl-A、Ctrl-X を押します。
詳しくは [マニュアルの第 2 章](docs/manual/02-setup.md) と [第 3 章](docs/manual/03-connect.md) を見てください。

## 文書

| 文書 | 中身 |
|---|---|
| [docs/manual/](docs/manual/README.md) | リファレンスマニュアル。使い方と仕組みの全体で、まずここから |
| [docs/programming-guide.md](docs/programming-guide.md) | Monocs でプログラムを書くための手引き |
| [docs/resume.md](docs/resume.md) | 開発を再開するときの手引き |
| [CLAUDE.md](CLAUDE.md) | 開発の経緯・測った数字・不具合の記録 |

## ライセンス

Monocs 自身は [MIT ライセンス](LICENSE)です。Copyright (c) 2026 asamizu。
ほかのプロジェクトから来た slimcc、picolibc、FatFs、lwIP、BearSSL、The One True Awk、Wi-Fi のファームウェアは、それぞれのライセンスに従います。一覧は [THIRD_PARTY.md](THIRD_PARTY.md) にあります。

コンパイラ slimcc-a64 は、MIT ライセンスの [slimcc](https://github.com/fuhsnn/slimcc) をもとに、AArch64 向けに作り直したものです。

## 作者

asamizu です。GitHub では [wildflare](https://github.com/wildflare) です。Anthropic の Claude と一緒に作っています。
