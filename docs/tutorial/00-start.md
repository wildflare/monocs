# 0. 始める前に

日本語 | [English](../en/tutorial/00-start.md)

この章では、Monocs を起動して PC からつなぎ、作業のフォルダを用意します。

## 0.1 要るもの

- Raspberry Pi Zero 2 W と、Monocs を書いた microSD カード（作り方は [マニュアルの 2 章](../manual/02-setup.md)）
- PC（Linux・Mac・Windows。ssh が使えるもの）
- Zero 2 W の電源（USB）

## 0.2 つなぐ

いちばん簡単なのは USB です。Zero 2 W の「USB」と書いてある端子（内側のほう）を PC につなぐと、電源もそこから入り、PC からはネットワークの機器に見えます。

```sh
ssh monocs@192.168.7.2
```

Wi-Fi でつなぐときは、先に USB でつないで Wi-Fi の設定とパスワードを決めておきます（[マニュアルの 3 章](../manual/03-connect.md)）。Monocs のアドレスは `wifi status` でわかります。`monocs.local` の名前でもつながります。

```sh
ssh monocs@monocs.local
```

つながると、プロンプトが出ます。

```
/root>
```

ここで打つのは Monocs のシェルのコマンドです。使い方は Linux の bash とほぼ同じです（`ls`、`cd`、`cat`、`|`、`>` など）。

## 0.3 作業のフォルダ

自分のファイルは `/root`（ホーム）の下に置きます。入門のサンプルを写して、そこで作業しましょう。

```sh
cp -r /usr/share/samples/tutorial /root/tut
cd /root/tut
ls
```

## 0.4 ファイルを書く道具

2 つのやり方があります。

- **Monocs の上のエディタ `nano`**: `nano hello.c` で開き、Ctrl-O で保存（Enter で決める）、Ctrl-X で終わります。初めて動かすときは nano 自身のコンパイルで約 20 秒待ちます。
- **PC のエディタ**: PC で `sshfs` を使うと、Monocs のファイルを PC のフォルダのように開けます。

  ```sh
  mkdir -p ~/monocs
  sshfs monocs@monocs.local:/ ~/monocs
  # ~/monocs/root/tut/ のファイルを、ふだんのエディタで開く
  ```

  1 章で出てくる `run -w` と組み合わせると、PC で保存するたびに Monocs で動かし直せます。

## 0.5 電源の切り方

Monocs は、書いたファイルを約 1 秒後にまとめて SD カードに書きます。書いた直後でなければ、いつ電源を抜いてもかまいません。確実にしたいときは、`sync` を打つか、`poweroff` で止めてから抜きます。

次は [1. はじめての C](01-hello.md) です。
