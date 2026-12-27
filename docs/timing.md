# 起きる時刻の精度: Monocs と Linux の比べ（2026-12-03）

日本語 | [English](en/timing.md)

「決まった時刻に起きて仕事をする」プログラム（制御・計測）で、予定の時刻からどれだけ遅れて起きるかを、
同じ Raspberry Pi Zero 2 W の Monocs と Linux（Raspberry Pi OS Lite）で比べた。

## 1. 測り方

- `tools/timing/latency.c`（POSIX の関数だけ。Monocs と Linux で同じソース）。Linux の cyclictest と同じ考え方:
  1ms ごとの時刻を決め、`clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME)` で眠り、起きた時刻との差（遅れ）を数える。
  30 秒（3 万回）ずつ。`-b` は眠らずに時計を見て回って待つ。`-t 2` はスレッド 2 つで同時に測る。
- Linux では latency.c と cyclictest の結果が合う（どちらも、何もしないとき最大 23〜24µs）ことを確かめた。
- 負荷: Pi 5 から scp で 4MB のファイルを送り続ける（Wi-Fi の受信、ssh の暗号、SD カードへの書き込み）。
- どちらも Wi-Fi だけでつなぎ、CPU は 1000MHz に固定（config.txt の force_turbo=1）。
- 機械: どちらも Zero 2 W（Cortex-A53 × 4、1000MHz）。
  - Monocs: ab5e93a の標準のカーネル。
  - Linux: Raspberry Pi OS Lite 64 ビット 2026-12-03 版（Debian 13、カーネル 6.18、PREEMPT。PREEMPT_RT ではない）。

外の測定器（ロジックアナライザなど）は使っていない。どちらも自分の時計（CNTPCT）で測った値で、ピンに出るまでの遅れは含まない。

## 2. 結果

遅れの平均・最大（µs）。「10^4 回に 1 回」は p99.99（1 万回に 1 回はこれ以上遅れる）。

| | 何もしないとき | scp の負荷の中 | 負荷の中の p99.99 |
|---|---|---|---|
| Monocs main（コア 0） | 0.10・0.16 | 0.11・0.73 | 1 未満 |
| Monocs スレッド 2 つ（コア 1・2） | 0.10・0.10 | 0.10・0.31 | 1 未満 |
| Linux、そのまま（優先度なし） | 63・102 | 68・5,234（間に合わなかった回 36） | 1,000 以上 |
| Linux、SCHED_FIFO 80 + mlockall | 9.0・23 | 12・397 | 171 |
| Linux、上 + コアの切り離し（isolcpus=1-3、irqaffinity=0。切り離したコアで測る） | 8.4・23 | 10・78 | 72 |
| 同じく、スレッド 2 つ | 8.3・21〜33 | 9.4〜10・47〜63 | 40〜53 |
| 同じく、回って待つ（-b） | 0.05・21 | 0.22・86 | 48 |

- 負荷の中で送れた速さは、どちらも約 1.3〜1.4MB/s。
- Linux の切り離しは、cmdline.txt に `isolcpus=1,2,3 nohz_full=1,2,3 rcu_nocbs=1,2,3 irqaffinity=0` を足した。

## 3. 読み方

- **眠り方の違い**: 上の表のとき、Monocs は 10ms より短い眠りを、そのコアで時計を見て回って待っていた。
  2026-12-26 からは、約 7µs ごとに起きて時計を見ながら眠り、回って待つのは終わりの約 10µs だけ（1ms ごとなら時間の約 98% は眠る）。
  遅れは変わらない: 測り直して、負荷の中の最大は main 0.47µs（15 秒）、スレッド 0.10µs（10 秒）。
  Linux は本当に眠り、タイマーの割り込みで起きてスケジューラが戻すので、そのたびに 7〜9µs かかる（最小の遅れ）。
  眠り方をそろえるなら、Linux の `-b`（回って待つ）と比べる。そろえても、最大の遅れは Linux 21〜86µs、Monocs 1µs 未満。
- **Linux の大きな遅れのもと**: 割り込みと、ほかのプロセス・カーネルのスレッド。切り離しで 397 → 78µs まで縮んだが、
  次の 2 つはこのカーネルの設定で外せなかった。
  - Wi-Fi（SDIO、mmc1）の割り込みは、4 つのコアすべてで数えられ、1 つのコアに寄せる設定（`/proc/irq/N/smp_affinity`）は
    「Operation not permitted」で断られた（BCM2837 の GPU 側の割り込み。どの経路でそうなるかは確かめていない）。
  - 切り離したコアのタイマーの割り込みを止める nohz_full は、Raspberry Pi のカーネルが対応していない
    （起動の記録に「Housekeeping: nohz unsupported. Build with CONFIG_NO_HZ_FULL」）。
- **Monocs が速い理由**: プロセス・スケジューラがなく、アプリのスレッドはコアを独り占めする。コア 1・2 に
  割り込みは届かない。アプリが動いている間は、Wi-Fi の受信の処理（チップからの読み出しと lwIP）もサービスのコア（3）が
  するので（`wifi offload`。2026-12-03）、コア 0 の main に残るのは、10ms ごとのタイマーと受信の知らせの割り込み（1 回 1µs ほど）だけ。
  移す前は、main は scp の負荷の中で最大 7.6ms 遅れていた。
- **Monocs の代わりに失うもの**:
  - アプリの間は、HTTP でファイルを取るのが約 15% 遅い（USB で 17.2 → 14.7MB/s）。2026-12-26 から、USB・UART の割り込みもサービスのコアが受けるため。その代わり、USB で通信し続けても main は 1µs 未満。`tools/timing/usbload.sh` で 1ms ごと 10 秒ずつ、main の最大の遅れ:
    TCP のエコー 233 → 0.57µs、HTTP の PUT 111 → 0.68µs、GET 256 → 0.26µs。ただし、起きる時刻が OS の 10ms ごとのタイマーとちょうど重なると、ネットワークの鍵が空くのを main が待ち、数〜36µs 遅れることがあった（2026-12-27 に見つけた。鍵を待たない形に直した）。1ms の間隔とタイマーは同じ時計で動くので、重なるかは始めた時刻で決まり、重ならなければ 10 分測っても出ない（60 万回で最大 0.21µs）。間隔を 1001µs にして重なりを順に通すと、1 分で必ず出る: `tools/timing/usblong.py -i 1001 60`。もう 1 つ、返事の来ない TCP の送り直しを同じタイマーがまとめてするとき、200〜320µs 遅れた（`-i 201` で見つけた）。アプリの間は、このタイマーの仕事もサービスのコアがするようにした。直した後は、どちらの間隔でも最大 1.7µs（201µs で 12 秒を 6 回、1001µs で 1 分を 2 回）。
  - アプリが動いている間に Monocs へ大きなファイルを送ると遅くなる（サービスのコアが Wi-Fi の受信と sshd の暗号を両方する）。
  - 同時に動くプログラムは 1 つ。

## 4. 試していないもの

- Linux の PREEMPT_RT。Raspberry Pi 用のパッケージはなく、Debian の汎用の linux-image-rt-arm64（6.12）だけ。
  Zero 2 W の Wi-Fi が動くかわからない（動かないと ssh で入れなくなる）ので試していない。
  Raspberry Pi のカーネルを PREEMPT_RT でビルドする道もある（Pi 5 で数時間）。PREEMPT_RT は最大の遅れを縮めるが、
  眠りから起きる 7〜9µs と、外せない割り込みは残る見込み。
- ピンの出力で測る（GPIO を切り替え、外の測定器で見る）。2 台目の Zero 2 W はあるが、測定器はない。
- もっと長い時間（何時間）の最大。

## 5. 同じ測り方をやり直すには

- Monocs: `cc -o latency tools/timing/latency.c`（実機で）、`./latency -D 30`・`-b`・`-t 2`。負荷は Pi 5 から scp。
- Linux: `gcc -O2 -o latency latency.c -lpthread`、`sudo ./latency -D 30 -p 80 -m [-a 3] [-b] [-t 2 -a 2]`、
  `sudo cyclictest -q -m -p 80 -i 1000 -D 30 -t 2 -a 1`（rt-tests）。
- 2 台目（Linux）のカード: Raspberry Pi OS Lite に cloud-init の user-data（ユーザー・鍵・パッケージ）と network-config
  （Wi-Fi）を起動の区画に置いた。元の cmdline.txt は cmdline.txt.orig。
