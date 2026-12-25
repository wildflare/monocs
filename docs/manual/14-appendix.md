# 14. 付録

日本語 | [English](../en/manual/14-appendix.md)

## 上限

| もの | 上限 |
|---|---|
| ヒープ | 約 400MB |
| スタック | 8MB |
| スレッド | 64 |
| 開けるファイル（ソケットも） | 253 |
| ソケット | 32（TCP の接続は 16、UDP は 8） |
| ssh の接続 | 3（対話のシェルは 1） |
| `system()` の入れ子 | 8 段 |

## ないもの

- `fork`・`exec`・`&`、共有ライブラリ（`dlopen`）
- C++、`_Complex int`
- AF_UNIX の SOCK_DGRAM、HTTP/3、ssh のポートの転送
- HDMI、USB キーボード、Bluetooth、音、GPIO の割り込み

## 関連する文書

| 文書 | 中身 |
|---|---|
| [入門](../tutorial/README.md) | はじめての C から電子工作まで |
| [プログラミングの手引き](../programming-guide.md) | 使える関数、クセ、落とし穴 |
| [GPU の手引き](../qpu.md) | QPU と OpenMP の target |
| [resume.md](../resume.md)・`CLAUDE.md` | 開発の再開、経緯と記録 |

## ライセンス

Monocs は MIT ライセンスです。ほかのプロジェクトから来たものは、それぞれのライセンスに従います（[一覧](../../THIRD_PARTY.ja.md)。SD カードでは `/usr/share/licenses/`）。
