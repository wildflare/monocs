// GPU（VideoCore IV の QPU）で計算する（2026-12-03。試しの段階: 実機で動かせるかを確かめる）。
//
// 出典:
//   - VideoCore IV 3D Architecture Reference Guide（Broadcom、VideoCoreIV-AG100-R、2013-09-16）
//     Section 3（QPU の命令の形式・レジスタの番地）、Section 7（VPM と VCD・VDW の設定）、Section 10（V3D のレジスタ）
//   - QPU の電源を入れるメールボックスのタグ 0x30012 は、raspberrypi/userland の hello_fft の mailbox.c（qpu_enable）。
//     ファームウェアの wiki（Mailbox property interface）には載っていない
//   - レジスタから直接動かす手順（割り込みを止める → キャッシュを消す → SRQCS を戻す → SRQUA・SRQPC）は、同じ hello_fft の
//     gpu_fft_base.c（gpu_fft_base_exec_direct）
//
// メモリは ARM の RAM をそのまま使い、バスアドレスはキャッシュを通らない別名（物理アドレス | 0xC0000000。mailbox.c と同じ）。
// ARM のキャッシュは、渡す前に書き戻し、受け取る前に捨てる。
#include <stdint.h>
#include <stdbool.h>

#include <errno.h>
#include <limits.h>
#include <stdatomic.h>

#include "qpu.h"
#include "svc.h"
#include "../drivers/mailbox.h"
#include "../drivers/timer.h"

#define V3D_BASE      0x3FC00000UL      // 周辺機器 0x3F000000 + 0xC00000（hello_fft の 0xC00000 の位置）
#define V3D_IDENT0    0x000
#define V3D_IDENT1    0x004
#define V3D_L2CACTL   0x020             // ビット 2: L2 を消す
#define V3D_SLCACTL   0x024             // 各スライスのキャッシュを消す
#define V3D_SRQPC     0x430             // プログラムの番地（書くと要求が入る）
#define V3D_SRQUA     0x434             // ユニフォームの番地
#define V3D_SRQUL     0x438             // ユニフォームの長さ（0 なし、1023 より大きいと無制限）
#define V3D_SRQCS     0x43C             // 23:16 終わった数、15:8 要求の数、7 誤り
#define V3D_DBCFG     0xE00
#define V3D_DBQITE    0xE2C
#define V3D_DBQITC    0xE30

#define TAG_ENABLE_QPU 0x00030012

static inline uint32_t v3d_read(uint32_t off) { return *(volatile uint32_t *)(V3D_BASE + off); }
static inline void v3d_write(uint32_t off, uint32_t v) { *(volatile uint32_t *)(V3D_BASE + off) = v; }

bool qpu_enable(bool on)
{
    alignas(64) volatile uint32_t buf[8];
    buf[0] = 7 * sizeof(uint32_t);
    buf[1] = 0;
    buf[2] = TAG_ENABLE_QPU;
    buf[3] = 4;
    buf[4] = 0;
    buf[5] = on;
    buf[6] = 0;
    // 答えは 0 が成功（実機。hello_fft は答えをそのまま返す）。QEMU は 1 を返し、V3D もない
    return mailbox_call(buf) && (buf[4] & 0x80000000U) && buf[5] == 0;
}

// QPU を nqpu 個動かして、終わるまで待つ（最大 timeout_ms）。code・unifs[q] はバスアドレス。
// 要求の FIFO は 16 個まで（Table 65）。待つ間は眠らずに調べる（終わりの割り込みは使っていない）
static bool qpu_run_direct(uint32_t code, const uint32_t *unifs, int nqpu, int timeout_ms)
{
    v3d_write(V3D_DBCFG, 0);            // 割り込みを使わない
    v3d_write(V3D_DBQITE, 0);
    v3d_write(V3D_DBQITC, 0xFFFFFFFFU);
    v3d_write(V3D_L2CACTL, 1u << 2);    // L2 を消す
    v3d_write(V3D_SLCACTL, 0xFFFFFFFFU);
    v3d_write(V3D_SRQCS, 1u << 7 | 1u << 8 | 1u << 16);
    for (int q = 0; q < nqpu; q++) {
        v3d_write(V3D_SRQUL, 1024);
        v3d_write(V3D_SRQUA, unifs[q]);
        v3d_write(V3D_SRQPC, code);
    }
    uint64_t end = timer_now_us() + (uint64_t)timeout_ms * 1000;
    while (((v3d_read(V3D_SRQCS) >> 16) & 0xFF) != (uint32_t)nqpu)
        if (timer_now_us() > end)
            return false;
    return true;
}

// ---- アプリ・サービスから（OS の関数 monocs_qpu_*。Zero 2 W のための関数で、約束の外。2026-12-03） ----
// 使えるのは同時に 1 つの持ち主（svc_owner）。持ち主が終わったら電源を切る（動いたままの QPU も止まる）
#define NO_HOLDER INT_MIN
static _Atomic int holder = NO_HOLDER;

int qpu_open(void)
{
    int me = svc_owner();
    int none = NO_HOLDER;
    if (!atomic_compare_exchange_strong(&holder, &none, me) && none != me) {
        errno = EBUSY;
        return -1;
    }
    if (!qpu_enable(true) || (v3d_read(V3D_IDENT0) & 0xFFFFFF) != 0x443356) {
        qpu_enable(false);
        atomic_store(&holder, NO_HOLDER);
        errno = ENODEV;
        return -1;
    }
    uint32_t id1 = v3d_read(V3D_IDENT1);
    return (int)((id1 >> 8 & 0xF) * (id1 >> 4 & 0xF));    // QUPS × NSLC（Table 80）
}

static void release(void)
{
    v3d_write(V3D_SRQCS, 1u << 0 | 1u << 7);    // 待っている要求を消す
    qpu_enable(false);
    atomic_store(&holder, NO_HOLDER);
}

void qpu_close(void)
{
    if (atomic_load(&holder) == svc_owner())
        release();
}

void qpu_close_owner(int owner)
{
    if (atomic_load(&holder) == owner)
        release();
}

int qpu_execute(uint32_t code, const uint32_t *unifs, int nqpu, int timeout_ms)
{
    if (atomic_load(&holder) != svc_owner()) {
        errno = EPERM;      // qpu_open していない
        return -1;
    }
    if (nqpu < 1 || nqpu > 16 || !unifs) {
        errno = EINVAL;
        return -1;
    }
    if (timeout_ms <= 0)
        timeout_ms = 10000;
    if (!qpu_run_direct(code, unifs, nqpu, timeout_ms)) {
        errno = ETIMEDOUT;
        return -1;
    }
    return 0;
}
