# 速さをまとめて測る

実機の速さを 21 項目、約 1 分半で測り、前の版と比べます（2026-12-28）。

```sh
sh tools/bench/fetch.sh                                 # 初めの 1 回だけ（先に make sdimage）
NOS_HOST=192.168.7.2 python3 tools/bench/run.py         # 測って、覚えて、前の版と比べる
python3 tools/bench/run.py --history doom               # 1 つの項目を、版ごとに
```

| 書き方 | すること |
|---|---|
| `--only cpu,ssh` | 一部だけ測る（cpu memory cores doom tools files ssh network wake） |
| `--no-save` | 覚えない（試すとき） |
| `--push` | 実機の `/root/bench` のソースを送り直す |
| `--force` | アプリが動いていても測る |

終了の値は、0 = 問題なし、1 = 測れなかった項目がある、2 = 遅くなった項目がある。

## 読み方

- 「遅い ←」は、前の版の中央値より、ふだんの揺れを超えて遅いときだけ付きます。もう一度測って、続けて出るかを見てください。
- 揺れの幅は `run.py` の `ITEMS` に書いてあります。SD カードの書き込みは、カードの中の状態で大きく変わるので広くしてあります。
- 小さなファイルは、2 回 × 5 回のうちいちばん速い回です（2026-12-29 から。前は 2 回のうちの速いほうで、カードの待ちで 4 倍揺れました）。
  カードの待ち（終わりの `sync`）は、中央値を別の項目に出します。
- 数字は `history.tsv` に足していきます。USB と Wi-Fi は別々に比べます。同じ版を何度か測ると、中央値がしっかりします。
- 測っている間は、ほかの端末で実機を使わないでください。Pi 5 で重い試験を流しているときも、ssh と iperf3 の数字が下がります。

## Linux と比べる

同じ Zero 2 W で動く Linux と、同じソースで比べます（`linux.py`。約 2 分）。Linux の側は、ssh の鍵で入れて gcc があれば使えます。

```sh
NOS_HOST=192.168.7.2 python3 tools/bench/linux.py user@192.168.1.60 --wifi 192.168.1.50
```

- `--wifi` は Monocs の Wi-Fi のアドレスです。ssh と iperf3 は、どちらも Wi-Fi で比べます（書かなければ飛ばします）。
- 並列は 3 スレッドどうしで比べます（Monocs のアプリは 3 コア）。Linux の 4 スレッドは別の行に出ます。
- 計算の差は、ほとんどがコンパイラの差（slimcc と gcc -O2）です。SD カードは別のカードなので、目安です。
- Linux のコアが切り離されている（`isolcpus`）とき、Zero 2 W でないとき、ほかのものが動いているときは止まります（`--force` で続ける）。
- Linux の側の `~/bench` に置きます。結果は覚えません。

測った結果（2026-12-29。Monocs 0.1.12+50、Raspberry Pi OS Lite（カーネル 6.18）。どちらも 1000MHz）:

| 項目 | Monocs | Linux |
|---|---|---|
| CoreMark | 2,129 | 3,338 回/秒 |
| nbody | 3.05 | 3.33 秒 |
| 素数（1・3 スレッド） | 1,120・486 | 933・406 ms |
| STREAM Triad（3 スレッド） | 2,289 | 2,142 MB/s |
| 小さなコマンドの起動 | 0.33 | 3.55 ms |
| SD カードに書く・読む | 9.7・19.7 | 18.8・21.5 MB/s |
| 小さなファイル | 337 | 4,198 個/秒 |
| 1ms ごとに起きる遅れの最大（main） | 1.21 | 86 us（SCHED_FIFO 80 で 30） |
| ssh でつないで 1 行 | 71 | 311 ms |

この結果から 2 つを直し、同じ日の 0.1.13+7 では CoreMark 3,020 回/秒、小さなファイル 3,895 個/秒になりました（`run.py` で測った値）。
2026-12-30 の 0.1.15+3 では CoreMark 3,021 回/秒、素数（3 スレッド）408 ms、小さなファイル 約 3,700 個/秒です。
2027-01-01 の 0.1.16+12 では CoreMark 3,015 回/秒、素数（3 スレッド）408 ms、小さなファイル 2,996 個/秒です（小さなファイルは、SD カードの中の場所でも変わります）。

Wi-Fi の速さは、置き場所の電波の強さが違った（Monocs -51dBm、Linux -69dBm）ので載せていません。

## 使っているもの

`fetch.sh` が取ってきます（リポジトリには入れていません。どれもソースは変えていません）。

- [CoreMark](https://github.com/eembc/coremark)（EEMBC、Apache-2.0）: 整数の計算。計算が正しいかも自分で確かめます
- [STREAM](https://github.com/jeffhammond/STREAM)（J. McCalpin）: メモリの速さ。配列は 91MB、3 スレッド
- [iperf3](https://github.com/esnet/iperf)（ESnet、BSD 3 条項）: TCP の速さ。Monocs にない `pthread_cancel` の代わりは `iperf_monocs.h`

ほかは Monocs のもの（`dev/files.c`、`tools/timing/latency.c`、`cc/test-a64/bench/nbody.c`、`samples/primes_mc.c`、DOOM）です。
DOOM は、実機に入っているときだけ測ります（`docs/doom.md`）。

重い所を探すときは、これで当たりを付けてから、実機の `perf record` や `tools/slimcc/gamebench.sh` で関数ごとに見ます。

**「小さなファイル」だけが毎回同じだけ遅いとき**は、まず sync の行を見る。2027-01-01 に 3,625 → 2,980 個/秒になったが、遅くなったのは
終わりの sync だけ（13.8 → 25.8 ミリ秒）で、同じカーネル・同じ書き込みの回数でも、別のフォルダ（/tmp の下）なら 5 ミリ秒だった。
SD カードの中の、フォルダのある場所の違いで、カーネルの違いではない。
