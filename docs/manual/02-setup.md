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

SD カードのルートにあり、Raspberry Pi のファームウェアが起動のたびに読みます。

| 行 | 意味 |
|---|---|
| `arm_64bit=1` | 64 ビットで起動する（消さない） |
| `os_prefix=boot/` | カーネルなどを `/boot` から読む（消さない） |
| `kernel=kernel8.img` | 起動するカーネル（消さない） |
| `force_turbo=1` | CPU をいつも 1GHz にする |
| `enable_uart=1` | UART を使う |
| `dtoverlay=disable-bt` | UART（PL011）を Bluetooth から外し、8・10 番ピンに出す |
| `init_uart_clock=48000000` | UART の元のクロック（3Mbps に要る） |
| `uart_2ndstage=1` | ファームウェアの記録も UART に出す |

## tryboot.txt

書き方は config.txt と同じで、`reboot tryboot` の次の 1 回だけ、config.txt の代わりに読まれます。その次の再起動では config.txt に戻ります。

設定を 1 回だけ試す（例: CPU を 900MHz に）:

```sh
cp /config.txt /tryboot.txt
echo 'arm_freq=900' >> /tryboot.txt
reboot tryboot
```

`nos.py kernel`（ssh でつなぐとき）も、新しいカーネルを試すのに使います。毎回作り直すので、手で書いた中身は残りません。新しいカーネルに ssh でつながれば本番にし、つながらなければ約 2 分で前のカーネルに戻ります。起動のごく初めで止まると、自動では戻りません（電源の入れ直しで戻るかは未確認。戻らなければ、PC で `boot/kernel8.img` と `config.txt` を戻す）。
