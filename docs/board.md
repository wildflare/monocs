# ハードウェアに頼る部分を 1 か所にまとめる（2026-12-17、ユーザーと合意。段 1〜4 済み）

ユーザーの希望（2026-12-17）: 第一条件の仕上げ（docs/todo.md の 6）のうち、「カーネルの中のハードウェアに頼る部分
（UART・タイマー・割り込み・SD・USB・Wi-Fi・メールボックス）を 1 か所にまとめる」を先にやる。

## 1. 前に決めていたこととの関係

CLAUDE.md の第一条件には「抽象化の層は先回りして作らない。層は 2 台目が来たときに、要る分だけ作る」とある
（2026-11-30、ユーザーと合意）。この案はそれとぶつからないように、**まとめるだけで、層は作らない**:

- 関数の表（ドライバのモデル、関数のポインタ）や、使わない一般の形は作らない。今ある関数を、置き場所と名前で
  分けるだけ。実装は 1 つ（Zero 2 W）のまま。
- 呼び出しはふつうの関数とインライン関数なので、速さは変わらない見込み（実機で測って確かめる）。
- 2 台目のハードウェアが来たときは、`os/board/` のフォルダを 1 つ足し、`os/arch/` に CPU が違えば 1 つ足す、という
  形にしておく。そのときに足りない関数は、そのときに足す。

## 2. 今の様子（2026-12-17）

ハードウェアに頼るものは 2 種類ある。

**A. 基板（BCM2837 と Zero 2 W の周辺機器）**: 周辺機器の番地・レジスタ・ファームウェアのメールボックス。

| 置き場所 | 中身 |
|---|---|
| `os/drivers/`（5,168 行） | uart・timer・irq・mailbox・led・rng・sdhost・usb（DWC2）・sdio・wifi（CYW43436）・wifi_auto・wifi_conf、bcm2837.h（番地）・mmio.h |
| `os/kernel/` の中で、レジスタを直接触るもの | smp.c（スピンテーブル 0xD8、ARM ローカルのメールボックスでコアを起こす・止める）、sched.c・svc.c（コア間の知らせ）、pmu.c（PMU の割り込みの配送）、watchdog.c・kcmd.c（PM のレジスタ: リセット・電源を切る・ウォッチドッグ。kcmd.c は UART の FR も）、exception.c（割り込みの要因）、memory.c（メモリの量をメールボックスで）、sysstat.c・kcmd.c（温度・クロック）、tryboot.c（コマンドライン）、qpu.c（GPU）、mmu.c（周辺機器の範囲、RAM の量） |
| `os/boot/` | config.txt（Raspberry Pi のファームウェアの設定）、linker.ld の 0x80000 |

**B. CPU（AArch64・Cortex-A53）**: システムレジスタ、例外、MMU、命令（バリア・wfe・sev・キャッシュの操作）。

| 置き場所 | 中身 |
|---|---|
| `os/boot/boot.S`、`os/kernel/vectors.S`・`sched_switch.S` | 起動、例外の入口、スレッドの切り替え |
| `os/kernel/mmu.c`・`exception.c`・`tls.c`・`lock.c`・`sysreg.h` | ページ表、例外の処理、TLS、ロック（ldaxr・stlxr） |
| あちこちのインラインアセンブリ（約 40 ファイル） | `dsb`・`dmb`・`sev`・`sevl; wfe`・`dc civac`、`daif`（割り込みを止める・戻す）、`cntpct_el0`・`cntfrq_el0`（時計）、`tpidr_el0`。libc（pthread・posix・epoll・pipe・omp・syscalls）、net（net・tcp_api・udp_api）、slimcc（run・debug）、kernel（app・contap・klog など） |

ほかに: カーネルの外の `/usr/lib` のハードウェアのライブラリ（gpio・i2c・spi・pwm・softuart・qpu）は、アプリから
レジスタを直接触る。名前で選ぶ関数（gpio_open など）が約束の側で、中身は Zero 2 W 用。

## 3. 案

```
os/
├── arch/aarch64/      CPU に頼るもの（B）
│   ├── boot.S  vectors.S  sched_switch.S
│   ├── mmu.c  exception.c（の CPU の部分）  tls.c
│   └── cpu.h          インラインの小さな関数: cpu_dmb()・cpu_dsb()・cpu_sev()・cpu_wait_event()・
│                      cpu_irq_save()・cpu_irq_restore()・cpu_counter()・cpu_counter_hz()・cpu_clean_dcache() など
├── board/rpi3/        基板に頼るもの（A）。今の os/drivers/ をここへ（名前は下の 6 で決める）
│   ├── uart.c timer.c irq.c mailbox.c led.c rng.c sdhost.c usb.c sdio.c wifi*.c qpu.c
│   ├── power.c        リセット・電源を切る・ウォッチドッグのレジスタ（watchdog.c・kcmd.c から）
│   ├── cores.c        ほかのコアを起こす（スピンテーブル）・コア間の知らせ（ローカルのメールボックス）・PMU の配送
│   ├── info.c         メモリの量・温度・クロック・コマンドライン（メールボックス）
│   ├── bcm2837.h  mmio.h
│   └── config.txt  linker.ld（読み込む番地）
├── board.h            カーネルが基板に頼む関数の一覧（下の 4）。ここに名前があるものだけを、kernel/ などから呼ぶ
└── kernel/ fs/ net/ libc/ slimcc/ api/   ハードウェアに頼らない（周辺機器の番地・mmio・インラインアセンブリを持たない）
```

決まり（まとめた後に守るもの）:
- `os/kernel/`・`fs/`・`net/`・`libc/`・`slimcc/`・`api/` は、`bcm2837.h`・`mmio.h`・`mailbox.h` を読まず、
  インラインアセンブリを書かない（`cpu.h` の関数を使う）。これを確かめる grep を試験に入れる
  （`tools/test/board_check.sh`）。
- ドライバの中身（USB・Wi-Fi・SD）はそのまま移すだけで、書き直さない。

## 4. board.h（カーネルが基板に頼むもの）

今のコードから拾った、カーネル側が使っている分だけ（新しく足すものはない）:

| 分け | 関数（今の名前 → まとめた後） |
|---|---|
| コンソール | uart_init・uart_putc・uart_getc・uart_has_input・uart_wait_input など（今のまま。uart.h） |
| 時計・割り込み | timer_init・timer_now_us など、irq_init・irq_dispatch（今のまま） |
| コア | smp.c の中の番地の操作 → `board_core_start(core, entry)`・`board_ipi_send(core, bit)`・`board_ipi_take(core)`・`board_pmu_route(core)` |
| 電源 | `board_reset()`・`board_poweroff()`・`board_watchdog_start(sec)`・`board_watchdog_feed()`・`board_watchdog_stop()` |
| 情報 | `board_memory(&base, &size)`・`board_temperature()`・`board_clock(...)`・`board_cmdline(buf)`・`board_set_reboot_flags(...)` |
| 記憶・通信 | sd_*（sd.h）、usb_*、wifi_*（今のまま） |
| その他 | led_*、getentropy の中身（rng）、qpu_*（今のまま） |

「今のまま」のものは、置き場所が変わるだけで名前も変えない（呼ぶ側を書き換えない）。

## 5. 進め方（1 つずつコミット）

1. **CPU の小さな関数**: `os/arch/aarch64/cpu.h` を作り、kernel・libc・net・slimcc のインラインアセンブリを置き換える。
   出す命令は同じ（試験と、カーネルの逆アセンブルで確かめる）。
2. **kernel/ の中のレジスタ操作を外へ**: smp・sched・svc・pmu・watchdog・kcmd・memory・sysstat・tryboot・exception の
   番地の操作を、`board/` の関数（cores.c・power.c・info.c）に移す。
3. **フォルダを分ける**: `os/drivers/` → `os/board/rpi3/`、boot.S・vectors.S・sched_switch.S・mmu.c など →
   `os/arch/aarch64/`。Makefile、セルフホストの材料（tools/selfhost/build.c・mksrc.sh）、slimld の配置の表、
   マニュアルのソースの場所を直す。
4. **決まりを試験に**: `tools/test/board_check.sh`（3 の決まりを grep で確かめる）を verify.sh に入れる。

確かめ方（どの段も）: QEMU の試験一式、verify.sh（セルフホストの一致）、実機の compat_dev.sh、速さ（primes・
primes_mc・ssh の往復・アプリの起動）を前後で比べる。カーネルを実機に送る前に聞く。

済み（2026-12-17）: 段 1（3efbf07）、段 2（0d099cf）、段 3・4（同じコミット）。段 3 で決めたこと: ヘッダーは
名前だけで読む（`-Ios/arch/aarch64 -Ios/board/rpi3 -Ios/board`。Makefile の BOARD_INC、tools/selfhost/build.c）。
os/shell/ はなくした（perf.c → arch、wifi_cmd.c → board）。今のファイルの一覧は docs/os-files.md。os/slimcc/debug.c（BRK を書くデバッガー）は arch へ。
GPU（qpu.c）は基板へ。段 2 で、PMU の割り込みの配送は irq.c、UART の送り終わりの待ちは uart_wait_sent に。
残り（今は直さない）: os/libc・os/net の中の、基板のドライバの関数（timer_now_us・uart_putc など）の呼び出しは
そのまま（名前は基板によらない形。番地は持たない）。
2026-12-24 に os/board/rpi3 の中を整理した（ピンの設定は pins.h、ファームウェアへの頼みは mailbox_property の 1 か所に）。

見込み: 1 は機械的で小さい。2 は 10 ファイルほどで中くらい。3 はファイルの移動が大きい（git の履歴は追える）。
行数はほとんど変わらない（減るのは重複したインラインアセンブリだけ）。

## 6. 決めたこと（2026-12-17、ユーザー「はい」= 勧めたとおり）

1. **フォルダの名前**: `os/board/rpi3/`（BCM2837 の Pi 3 の系統。QEMU の raspi3b もこれ）か `os/board/zero2w/` か。
   Pi 3B・Zero 2 W は同じ SoC なので `rpi3` を勧める。
2. **範囲**: カーネルだけにするか、`/usr/lib` のハードウェアのライブラリ（gpio・i2c・spi・pwm・softuart・qpu）も
   「基板ごとのフォルダ」にするか。勧めるのは**カーネルだけ**（ライブラリはもう名前で選ぶ関数が約束の側にあり、
   中身はライブラリの中に閉じているため）。
3. **段 3（フォルダの移動）までやるか**: 1・2 だけでも「kernel/ などはハードウェアに頼らない」は達成できる。
   3 は見た目を揃えるもので、ファイルの移動が大きい。勧めるのは**やる**（どこがハードウェアかが、フォルダで一目でわかるため）。

## 6.1 別の CPU に移すとき（2027-01-02。仮の相手は RISC-V。移植はしていない）

| | 移すときに書くもの | そのまま使うもの |
|---|---|---|
| カーネル | `os/arch/<CPU>/`（起動・例外・MMU・TLS・交代・デバッガー・perf）、`os/board/<基板>/` | `os/` のほかのフォルダ |
| コンパイラ | `cc/<CPU>/`（`docs/slimcc-codegen.md` の 0.1）、`cc/rt/clear_cache.c` | `cc/` の直下 |
| ライブラリ | `lib/` の gpio・i2c・spi・pwm・softuart・qpu（BCM2837 の部品を直接触る。割り込みを止める・時計を読む命令もこの中） | ほかの `lib/`・`bin/`・`services/`（sshd の NEON の暗号は、ほかの CPU では C の版になる） |

`tools/test/board_check.sh` が境目を見張る。RISC-V の GCC があれば、共通の部分を読ませて確かめる（`os/libc/math23.c` だけは、
ARM 用に作った picolibc のヘッダーでは読めないので除く）。

## 7. 通信の割り込みを受けるコア（2 台目で決め直すこと。2026-12-27）

今は、アプリが動いている間はコア 3、動いていない間はコア 0 が受ける（os/board/rpi3/wifi.c の offload_update、
irq.c の irq_route_devices）。アプリの間は main を止めないため。動いていない間もコア 3 にすると、ssh の暗号と受け取りを
1 つのコアが両方することになり、コア 0 は眠ったままで、ファイルの受け取りが遅くなる。

| 転送（実機。USB は 2026-12-27、Wi-Fi は 2026-12-03） | 今（アプリなし = コア 0） | 全部コア 3 |
|---|---|---|
| USB の sftp で Monocs へ送る | 11.8 MB/s | 8.7 MB/s |
| USB の HTTP で Monocs から取る | 28.7 MB/s | 28.8 MB/s |
| Wi-Fi の scp で Monocs へ送る | 2.0 MB/s | 0.6 MB/s |

測り方: アプリ（`sleep 60`）を動かしている間は「全部コア 3」と同じ状態になるので、その間と、何も動かしていないときを比べる。

**CPU が速い機械なら、いつもコア 3 で受ける形にできる見込み**。上の USB の数字からの見積もり（CPU が速くなった分だけ
全部の処理が速くなるとした計算で、確かめてはいない）:

- 今の 2 つのコアの分担に、コア 3 だけで追いつく: 今の約 1.4 倍の速さ
- ssh でも、暗号のない HTTP（約 29 MB/s）と同じくらい出す: 約 3.3 倍

CPU の速さのほかに効くもの:

- **AES の命令**: Zero 2 W の CPU にはなく、ssh の暗号をふつうの計算で解いている。Pi 5 の CPU にはある（使うには sshd の
  暗号の部品も、その命令を使うものにする）。
- **DMA**: 今は USB も SDIO（Wi-Fi）も、CPU が FIFO を読んでいる。この時間は通信路の速さで決まり、CPU が速くなっても
  あまり縮まない。Zero 2 W でも作れる見込みだが、まだ調べていない。

気をつけること:

- 通信路も速くなる（有線 LAN の 1 Gbps など）と、届く量も増える。足りるかは、その機械で上の表を測って決める。
- いつもコア 3 にしても、サービスを止めたとき・コア 3 が答えないときにコア 0 が受ける仕組み（irq.c の route_check など）は要る。

Zero 2 W は、今の切り替えのままにする（ユーザーと合意）。
