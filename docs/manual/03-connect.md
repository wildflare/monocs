# 3. つなぎ方

日本語 | [English](../en/manual/03-connect.md)

どのつなぎ方でも、同じ 1 つのシェルに入ります。USB からはパスワードなし、Wi-Fi からは要ります。

| つなぎ方 | コマンド |
|---|---|
| **SSH**（おすすめ） | `ssh monocs@monocs.local`（USB なら `ssh monocs@192.168.7.2`） |
| telnet | `telnet 192.168.7.2`（暗号化なし） |
| USB シリアル | `picocom /dev/serial/by-id/usb-Monocs_Monocs_console-if00`（終わりは Ctrl-A、Ctrl-X） |
| UART | `picocom -b 3000000 /dev/ttyAMA0` |
| HTTP | ブラウザで `http://192.168.7.2/`（ファイルの読み書き） |
| ブラウザの端末 | `http://192.168.7.2:22888/`（下の postty） |

終わるときは `exit`。

## Wi-Fi

`/etc/wpa_supplicant.conf` に書いて再起動すると、自動でつながります（2.4GHz、WPA2）。

```
country=JP
network={
    ssid="名前"
    psk="パスワード"
}
```

`network` はいくつでも書けます。`priority=数` の大きいものが先です。

```sh
wifi status                 # 様子とアドレス
wifi scan                   # 見えるネットワーク
wifi connect [SSID PASS]    # つなぐ
wifi disconnect             # 切る
```

## パスワードと鍵

Wi-Fi から入るには、先に USB から入って、どちらかを用意します。

```sh
passwd                      # Monocs で。ユーザー名は monocs
```

```sh
# PC で。鍵なら、パスワードなしで入れる（Ed25519・ECDSA・RSA）
ssh-keygen -t ed25519
scp ~/.ssh/id_ed25519.pub monocs@192.168.7.2:/tmp/key.pub
ssh monocs@192.168.7.2 'mkdir -p /root/.ssh; cat /tmp/key.pub >> /root/.ssh/authorized_keys'
```

5 回続けてまちがえると、30 秒断ります。

## SSH でできること

鍵を登録した後は、`monocs@` を省けます。

```sh
ssh monocs.local 'ls /root'         # コマンドを 1 つ
ssh -t monocs.local 'mi FILE'       # 画面を使うもの
scp FILE monocs.local:/tmp/         # 送る
sftp monocs.local
sshfs monocs.local:/ ~/monocs       # PC のフォルダのように開く
```

- 同時に 3 つまで。対話のシェルは 1 つだけで、使われていると「Take it over?」と聞きます。`y` で、動いているアプリごと引き継ぎます。
- 打ちかけの行を残して切れても、つなぎ直すとそのまま出ます（Enter を押すまで動きません）。
- コンソールでアプリが動いている間、`ssh … 'コマンド'` は待ちます。
- 自作の実装なので、インターネットには直接さらさないでください。

## HTTP

```sh
curl http://192.168.7.2/etc/services.txt                      # 読む
curl -T hello.c http://192.168.7.2/root/hello.c               # 書く
curl -X DELETE http://192.168.7.2/tmp/old.txt                 # 消す
curl --digest -u monocs http://monocs.local/                  # Wi-Fi から
```

## ブラウザの端末（postty）

Release のイメージに入っています。始めるまでは動きません。

```sh
passwd                     # まだなら。USB からつなぐときも要る
svc start /root/postty     # 始める（ポート 22888。変えるなら後ろに -p 番号）
svc stop postty            # 止める
```

- 起動のときに始めるには、`/etc/services.txt` の `# /root/postty` から `# ` を消します。
- `,files` で、ファイルを上げ下げするパネルが開きます。
- 暗号化なし。ブラウザを動かす PC には、インターネットへの接続が要ります（画面の部品を読むため）。

## 端末

xterm 互換・UTF-8 の端末を使います（Linux の端末、Windows Terminal など）。
