# 速さをまとめて測る

実機の速さを 20 項目、約 1 分半で測り、前の版と比べます（2026-12-28）。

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

## 使っているもの

`fetch.sh` が取ってきます（リポジトリには入れていません。どれもソースは変えていません）。

- [CoreMark](https://github.com/eembc/coremark)（EEMBC、Apache-2.0）: 整数の計算。計算が正しいかも自分で確かめます
- [STREAM](https://github.com/jeffhammond/STREAM)（J. McCalpin）: メモリの速さ。配列は 91MB、3 スレッド
- [iperf3](https://github.com/esnet/iperf)（ESnet、BSD 3 条項）: TCP の速さ。Monocs にない `pthread_cancel` の代わりは `iperf_monocs.h`

ほかは Monocs のもの（`dev/files.c`、`tools/timing/latency.c`、`cc/test-a64/bench/nbody.c`、`samples/primes_mc.c`、DOOM）です。
DOOM は、実機に入っているときだけ測ります（`docs/doom.md`）。

重い所を探すときは、これで当たりを付けてから、実機の `perf record` や `tools/slimcc/gamebench.sh` で関数ごとに見ます。
