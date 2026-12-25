# 2. 用意と最初の起動

日本語 | [English](../en/manual/02-setup.md)

## 要るもの

- Raspberry Pi Zero 2 W、microSD カード
- データも通る micro-B の USB ケーブル（電源と通信に使う）
- PC（Linux がおすすめ）

## 1. SD カードに書く

[Releases](https://github.com/wildflare/monocs/releases) の `monocs-版-sdcard.img.xz` を、Raspberry Pi Imager の「カスタムイメージを使う」で書き込みます。カードの中身はすべて消えます。

自分で作るときは [第 10 章](10-development.md)。

## 2. USB でつなぐ

Zero 2 W の **「USB」と書かれた内側の端子**を PC につなぎます。電源もここから入ります。外側の「PWR IN」には何もつなぎません。

## 3. PC の準備（初めてだけ）

PC の USB イーサネットに 192.168.7.1/24 を付けます。NetworkManager のある Linux なら、リポジトリのスクリプトで済みます。

```sh
sh tools/pi5/setup-usbnet.sh
```

USB シリアルだけで使うなら要りません。

## 4. 入る

```sh
telnet 192.168.7.2
```

`/root> ` と出たら使えます。`help` でコマンドの一覧が出ます。Wi-Fi の設定は [第 3 章](03-connect.md)。

## 緑の LED

| LED | 意味 |
|---|---|
| 1 秒に 1 回の点滅 | 動いている |
| 速い点滅 | SD カードを読めない |
| 点いたまま・消えたまま | 起動していない（[第 11 章](11-troubleshooting.md)） |

## UART（なくてもよい）

起動の表示を見たいとき、USB も Wi-Fi も使えなくなったときの線です。信号は 3.3V、速さは 3Mbps。

| Zero 2 W | 相手（Pi 5 や 3.3V の USB シリアル変換器） |
|---|---|
| 8 番ピン（TXD） | RXD |
| 10 番ピン（RXD） | TXD |
| 6 番ピン（GND） | GND |

Pi 5 では `/boot/firmware/config.txt` に `dtparam=uart0=on` を足して、`picocom -b 3000000 /dev/ttyAMA0`。

## config.txt

SD カードのルートにあります。消してはいけない行は `arm_64bit=1`・`os_prefix=boot/`・`kernel=kernel8.img`。`force_turbo=1` は CPU をいつも 1GHz にします。
