# 5. ファイルとフォルダ

日本語 | [English](../en/manual/05-files.md)

`/root` は自分のもの、`/usr` は Monocs に付いてくるもの（更新で入れ替わる）です。

| フォルダ | 中身 |
|---|---|
| `/root` | ホーム |
| `/root/apps` | 自分のコマンド。置くと名前だけで動く |
| `/tmp` | 作業用。**起動のたびに空になる** |
| `/etc` | 設定（下） |
| `/usr/bin`・`/usr/sbin` | コマンド・サービス（C のソースのまま） |
| `/usr/lib`・`/usr/include` | ライブラリ・ヘッダー |
| `/usr/share/samples`・`/usr/share/doc/monocs` | サンプル・この説明書（`mdv` で読む） |
| `/usr/src/kernel` | Monocs 自身のソース |
| `/boot` | カーネル |
| `/var/log` | 記録 |

| 設定 | 中身 |
|---|---|
| `/etc/services.txt` | 起動時に始めるサービス |
| `/etc/wpa_supplicant.conf` | Wi-Fi |
| `/etc/htdigest` | パスワード（`passwd` で作る） |
| `/etc/hostname` | 名前（`名前.local`） |

## 電源の切り方

書いたものは、約 1 秒後にまとめて SD カードに書かれます。**`poweroff` と打ち、LED が消えてから**電源を切ります。
すぐ書き出したいときは `sync`。

## FAT32 の決まり

- 大文字と小文字を区別しない。パーミッションもリンクもない。
- 日時は 2 秒刻み。
- 隠しファイルは `ls -a` で見える。属性は `fatattr` で変える。

## PC で読む

電源を切ってから SD カードを PC に差すと、ふつうの FAT32 として読み書きできます。

## 大きなカードを全部使う

イメージの区画は 128MB です。広げるには、PC でファイルを控え、区画を広げて `mkfs.vfat -F 32 -s 64` で作り直し、戻します。`-s 64`（32KB のクラスタ）にしないと、起動が数秒遅くなります。
