# Quake で遊ぶ

日本語 | [English](en/quake.md)

ssh でつないだ端末の中で、3D のゲーム Quake が動きます。絵は [DOOM](doom.md) と同じく Sixel（対応していない端末では色付きの文字）で出します。音はまだありません。

遊ぶのは [LibreQuake](https://github.com/lavenderdotpet/LibreQuake) v0.09-beta の軽い版（自由に配れる、Quake と同じ形のゲームデータ）です。プログラムは [quakegeneric](https://github.com/erysdren/quakegeneric)（GPLv2。公開された Quake のソースから作られたもの）です。どちらも Monocs のリポジトリと公開しているイメージには入っていないので、自分で入れます。

## 入れる

PC（Raspberry Pi 5 など）で、このリポジトリから:

```sh
sh tools/port/quake.sh                                   # 取ってきて、build/port/quake-monocs に集める（約 50MB）
python3 tools/uart/nos.py pushdir build/port/quake-monocs /root/apps/quake
```

## 遊ぶ

```sh
ssh -t root@monocs.local quake      # または、ログインしてから quake
```

初めの 1 回だけ、コンパイルの時間がかかります。始まるとデモが流れるので、Esc → SOLO → NEW GAME と選びます。

| キー・マウス | すること |
|---|---|
| W S / ↑ ↓ | 進む・下がる |
| A D | 横に歩く |
| ← → / マウスを左右に | 向きを変える |
| マウスを上下に | 上・下を見る |
| 左ボタン / F / Ctrl | 撃つ |
| スペース / 右ボタン | 跳ぶ（水の中では上へ） |
| E / C | 水の中で上・下へ |
| Shift | 走る |
| 1〜8 / Q / ホイール | 武器を選ぶ・替える |
| Tab | 倒した敵の数など |
| F6 / F9 | すぐセーブ・そこから読む |
| Esc / Enter | メニュー・決定 |
| `` ` `` | コンソール（コマンドを打つ） |
| Ctrl-C | すぐ終わる |

扉は近づくと開き、スイッチは体で押すか撃ちます。セーブと設定は `~/.local/share/quake` に残ります。

- 絵は、窓に入るいちばん大きな大きさ（4:3）で出ます。計算する点の数は、Windows Terminal のように Sixel を縦に引き伸ばせる端末では窓に合わせて決まり（320×240 か、それより少し細かい）、ほかの端末では 320×240 です。`quake -width 640` のように横の点の数（320〜1280）を決めることもできます。`QUAKE_SCALE=2 quake` で、320×240 の何倍までに広げるかを決められます。
- USB でつないだ Zero 2 W で、縦 50 行の窓なら 1 秒に約 70 枚です（Quake 自身の上限が 72 枚。Sixel を引き伸ばせない端末では約 40 枚で、窓を小さくすると速くなります）。Wi-Fi では、回線の速さで決まります。`quake +timedemo demo1 | cat` で、絵を出さないときの速さを測れます（約 140 枚）。
- マウスの窓の端での動き、キーを離したことを知らせる端末かどうかは、[DOOM](doom.md) と同じです。
- 自分の持っている Quake のデータは、`id1/pak0.pak`（と `pak1.pak`）を入れたフォルダを `QUAKEDIR=フォルダ quake` で指定します（製品のデータでは試していません）。
