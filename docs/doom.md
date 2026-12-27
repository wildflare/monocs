# DOOM で遊ぶ

日本語 | [English](en/doom.md)

ssh でつないだ端末の中で、DOOM が動きます。絵は Sixel（対応していない端末では色付きの文字）、音は端末の簡単な音で出します。

遊ぶのは [Freedoom](https://freedoom.github.io/) 0.13.0 のフェーズ 1（自由に配れる、DOOM と同じ形のゲームデータ）です。プログラムは [doomgeneric](https://github.com/ozkl/doomgeneric)（GPLv2。公開された DOOM のソースから作られたもの）です。どちらも Monocs のリポジトリと公開しているイメージには入っていないので、自分で入れます。

## 入れる

PC（Raspberry Pi 5 など）で、このリポジトリから:

```sh
sh tools/port/doom.sh                                    # 取ってきて、build/port/doom-monocs に集める（約 30MB）
python3 tools/uart/nos.py pushdir build/port/doom-monocs /root/apps/doom
```

## 遊ぶ

```sh
ssh -t root@monocs.local doom       # または、ログインしてから doom
```

初めの 1 回だけ、コンパイルの時間がかかります。端末は 1 マスが 10×20 点くらいで、80 桁・24 行より大きくしてください。Windows Terminal なら Sixel できれいに出ます。

| キー | すること |
|---|---|
| ↑ ↓ / W S | 進む・下がる |
| ← → / マウスを左右に | 向きを変える |
| A D / `,` `.` | 横に歩く |
| Ctrl / F / J / 左クリック | 撃つ |
| スペース / E / 右クリック | 扉を開ける・スイッチを押す |
| Shift | 走る |
| 1〜7 / ホイール | 武器を選ぶ |
| Esc / Enter | メニュー・決定（マウスなら、上下に動かして選び、左クリックで決定、右クリックで戻る） |
| Ctrl-C | すぐ終わる |

セーブと設定は `~/.local/share/doom` に残ります。

- キーを離したことを知らせる端末（Windows Terminal など）では、押している間だけ動き、同時に押すこともできます。知らせない端末では、0.15 秒打たれなければ離したとみなします。
- 端末はマウスの位置を窓の中でしか知らせません。大きく回るときは、窓の端まで動かすと、そこで最大 2 秒回り続けます。戻すときは、窓の外を回って反対側から入れば、向きは変わりません。マウスの速さは、メニューの Options → Mouse sensitivity で変えられます。
- 絵の大きさは、窓に合わせて 320×240 の 1 倍か 2 倍です。`DOOM_SCALE=1 doom` で小さくできます（遅い回線で）。
- 音は、昔の PC の内蔵スピーカー用の効果音です。Windows Terminal が鳴らします。音楽はありません。
- 自分の持っている WAD は `doom -iwad FILE.wad` で使えます。
