# 1. Monocs とは

日本語 | [English](../en/manual/01-overview.md)

電源を入れるとすぐシェルが出て、その場で C を書いて動かせる OS です。PC から USB か Wi-Fi でつないで使います。
名前は Mono + Computing System から。動くアプリは 1 つ、アドレス空間も特権も 1 つの、シンプルな作りです。

## できること

| 分野 | 内容 |
|---|---|
| プログラム | C23 をその場でコンパイル。pthread、OpenMP、curses。OS 自身も Monocs の上で作り直せる |
| シェル | bash に近い書き方、履歴、Tab の補完 |
| つなぐ | USB、Wi-Fi、SSH（sftp・scp・sshfs）、telnet、HTTP |
| ネットワーク | IPv4・IPv6、HTTPS、Linux と同じソケット |
| ハードウェア | GPIO、I2C、SPI、PWM、UART、GPU |
| Linux のソフト | Lua、SQLite、vim、nano、QuickJS、curl などがソースのまま動く |

## Linux と違うところ

- **動くアプリは 1 つだけ**。`fork`・`exec`・`&` はない。`system()` で呼んで待つことはできる。
- **アプリも OS と同じ特権で動く**。ハードウェアを直接触れる。バグ（NULL の参照など）は捕まえてシェルに戻るが、悪意のあるプログラムからは守れない。
- **コアは役目で分ける**。コア 0 はシェルとアプリ、コア 1・2 はアプリが借りる、コア 3 はサービス。
- **SD カードは FAT32**。パーミッションはなく、大文字と小文字を区別しない。
- **時計がない**。時刻はネットワークで合わせる。

## 得意・不得意

| 得意 | 不得意 |
|---|---|
| 起動が速い（電源を入れて約 4.3 秒でシェル） | 同時にいくつも動かす |
| 書いてすぐ動かす（小さなものは 0.1 秒でコンパイル） | C++ や、`fork`・`exec` を使うソフト |
| 時間に正確な処理（1ms ごとに起きる遅れが 1µs 未満。[Linux との比べ](../timing.md)） | HDMI の画面、USB キーボード、音、Bluetooth（ない） |

## ハードウェア

Raspberry Pi Zero 2 W（Cortex-A53 × 4、1GHz、メモリ 512MB、2.4GHz の Wi-Fi）。QEMU の `raspi3b` でも試せます。
