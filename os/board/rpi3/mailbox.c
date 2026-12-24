// メールボックスのプロパティインターフェース
// 出典: https://github.com/raspberrypi/firmware/wiki/Mailboxes
//       https://github.com/raspberrypi/firmware/wiki/Mailbox-property-interface
//       BCM2835 ARM Peripherals 1.2.4（バスアドレス 0xC0000000 = L2 キャッシュを通らない別名）

#include <string.h>
#include "mailbox.h"
#include "bcm2837.h"
#include "cpu.h"
#include "mmio.h"
#include "sysreg.h"
#include "../../kernel/lock.h"

#define MBOX_FULL           0x80000000U
#define MBOX_EMPTY          0x40000000U
#define MBOX_CH_PROPERTY    8

#define MBOX_REQUEST        0x00000000U
#define MBOX_RESPONSE_OK    0x80000000U     // メッセージ全体の答え（buf[1]）と、タグの答え（buf[4]）の印
#define MBOX_TAG_END        0

// VideoCore から見た SDRAM の別名（キャッシュを通らない）
// （実機で、この別名で応答が返ることを確認済み。2026-11-04）
#define BUS_ALIAS_UNCACHED  0xC0000000U

#define CACHE_LINE          64
#define MAX_WORDS           64              // 値の語の数の上限（コマンドラインの 256 バイト）

// バッファを VideoCore と共有する前後に、データキャッシュを書き戻して無効化する（buf はキャッシュラインの境界から）
static void dcache_clean_invalidate(volatile uint32_t *buf, uint32_t size)
{
    uintptr_t start = (uintptr_t)buf;
    for (uintptr_t a = start; a < start + size; a += CACHE_LINE)
        __asm__ volatile("dc civac, %0" :: "r"(a) : "memory");
    dsb_sy();
}

// メッセージを渡して、答えが buf に書かれるのを待つ
static bool call(volatile uint32_t *buf)
{
    uint32_t size = buf[0];
    uint32_t msg = ((uint32_t)(uintptr_t)buf | BUS_ALIAS_UNCACHED) | MBOX_CH_PROPERTY;

    dcache_clean_invalidate(buf, size);
    while (mmio_read32(MBOX_STATUS) & MBOX_FULL)
        ;
    mmio_write32(MBOX_WRITE, msg);
    do {
        while (mmio_read32(MBOX_STATUS) & MBOX_EMPTY)
            ;
    } while (mmio_read32(MBOX_READ) != msg);
    dcache_clean_invalidate(buf, size);
    return buf[1] == MBOX_RESPONSE_OK;
}

// mailbox は 1 つなので、コアどうしで同時に使わない（2026-11-19。ロックがなく、コア 0 の reboot tryboot（再起動の
// 印）とコア 3 の sshd の monocs_sysstat（温度・クロック）が重なると、一方がもう一方の返事を読んで捨て、取られた側が
// 来ない返事を待ち続けた。nos.py kernel の途中でシェルが止まり、電源を入れ直すしかなかった（3 回）。
// MMU の前（起動の始め。コアは 1 つ）は排他アクセスを使えないので、ロックを取らない（os/kernel/lock.c と同じ考え）
static struct klock mbox_lock = KLOCK_INIT;

static bool mmu_on(void)
{
    uint64_t v;
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(v));
    return v & 1;
}

bool mailbox_property(uint32_t tag, uint32_t *value, int words)
{
    alignas(CACHE_LINE) volatile uint32_t buf[5 + MAX_WORDS + 1];

    buf[0] = (uint32_t)(5 + words + 1) * sizeof(uint32_t);
    buf[1] = MBOX_REQUEST;
    buf[2] = tag;
    buf[3] = (uint32_t)words * sizeof(uint32_t);
    buf[4] = 0;             // 要求（答えでは、印と答えの長さ）
    for (int i = 0; i < words; i++)
        buf[5 + i] = value[i];
    buf[5 + words] = MBOX_TAG_END;

    bool locked = mmu_on();
    if (locked)
        klock_acquire(&mbox_lock);
    bool ok = call(buf);
    if (locked)
        klock_release(&mbox_lock);

    if (!ok || !(buf[4] & MBOX_RESPONSE_OK))
        return false;
    for (int i = 0; i < words; i++)
        value[i] = buf[5 + i];
    return true;
}

bool mailbox_get_value(uint32_t tag, uint32_t id, uint32_t *value)
{
    uint32_t v[2] = { id, 0 };
    if (!mailbox_property(tag, v, 2))
        return false;
    *value = v[1];
    return true;
}

uint32_t mailbox_get_clock_rate(uint32_t clock_id)
{
    uint32_t hz;
    return mailbox_get_value(MBOX_TAG_GET_CLOCK_RATE, clock_id, &hz) ? hz : 0;
}

uint32_t mailbox_set_clock_rate(uint32_t clock_id, uint32_t hz, bool skip_turbo)
{
    uint32_t v[3] = { clock_id, hz, skip_turbo };
    return mailbox_property(MBOX_TAG_SET_CLOCK_RATE, v, 3) ? v[1] : 0;
}

bool mailbox_set_reboot_flags(uint32_t flags)
{
    return mailbox_property(MBOX_TAG_SET_REBOOT_FLAGS, &flags, 1);
}

void mailbox_get_cmdline(char *out, size_t size)
{
    uint32_t v[MAX_WORDS] = { 0 };
    if (size == 0)
        return;
    size_t n = 0;
    if (mailbox_property(MBOX_TAG_GET_CMDLINE, v, MAX_WORDS))
        while (n < sizeof v && ((const char *)v)[n])
            n++;
    if (n >= size)
        n = size - 1;
    memcpy(out, v, n);
    out[n] = '\0';
}

uint32_t mailbox_set_sdhost_clock(uint32_t hz)
{
    uint32_t v[3] = { hz, 0, 0 };       // 要求: クロック、応答: クロック 2 つ
    if (!mailbox_property(MBOX_TAG_SET_SDHOST_CLOCK, v, 3))
        return 0;
    return v[1] > v[2] ? v[1] : v[2];
}

#define POWER_ON            (1U << 0)
#define POWER_WAIT          (1U << 1)

bool mailbox_power_on(uint32_t device_id)
{
    uint32_t v[2] = { device_id, POWER_ON | POWER_WAIT };   // 応答: ビット 0 = 電源、ビット 1 = デバイスがない
    return mailbox_property(MBOX_TAG_SET_POWER_STATE, v, 2) && (v[1] & POWER_ON);
}

bool mailbox_get_arm_memory(uint32_t *base, uint32_t *size)
{
    uint32_t v[2] = { 0, 0 };
    if (!mailbox_property(MBOX_TAG_GET_ARM_MEMORY, v, 2))
        return false;
    *base = v[0];
    *size = v[1];
    return true;
}
