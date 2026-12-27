// アプリが止まった場所の記録（os/arch/aarch64/fault.h）
#include "fault.h"
#include "exception.h"
#include "../../kernel/memory.h"
#include "sysreg.h"
#include "mmu.h"
#include <string.h>

static FaultRecord rec;

// 止まったときのスタックの写し（x29 の下 16KB から 64KB。run -g の変数の値。ページごとに読めたか）
#define SNAP_PAGE 4096
#define SNAP_PAGES 16
static uint8_t snap[SNAP_PAGE * SNAP_PAGES];
static uint64_t snap_lo;
static uint16_t snap_ok;

static bool ram_page_ok(uint64_t a)
{
    return a >= 0x80000 && a + SNAP_PAGE <= memory_heap_end() && mmu_readable(a);
}

static void snapshot(uint64_t fp)
{
    snap_ok = 0;
    snap_lo = (fp & ~(uint64_t)(SNAP_PAGE - 1)) - 4 * SNAP_PAGE;
    for (int i = 0; i < SNAP_PAGES; i++) {
        uint64_t a = snap_lo + (uint64_t)i * SNAP_PAGE;
        if (fp >= 0x80000 && ram_page_ok(a)) {
            memcpy(snap + i * SNAP_PAGE, (const void *)a, SNAP_PAGE);
            snap_ok |= 1u << i;
        }
    }
}

bool fault_read(uint64_t addr, void *buf, uint64_t n)
{
    uint8_t *out = buf;
    while (n) {
        uint64_t page = addr & ~(uint64_t)(SNAP_PAGE - 1);
        uint64_t k = page + SNAP_PAGE - addr;
        if (k > n)
            k = n;
        if (page >= snap_lo && page < snap_lo + sizeof snap) {
            int i = (int)((page - snap_lo) / SNAP_PAGE);
            if (!(snap_ok & (1u << i)))
                return false;
            memcpy(out, snap + (addr - snap_lo), k);
        } else {
            if (!ram_page_ok(page))
                return false;
            memcpy(out, (const void *)addr, k);
        }
        out += k;
        addr += k;
        n -= k;
    }
    return true;
}

void fault_clear(void)
{
    rec.valid = false;
}

void fault_record(const struct trap_frame *f, const char *cause, bool has_addr)
{
    if (rec.valid)
        return;
    rec.core = cpu_id();
    rec.cause = cause;
    rec.has_addr = has_addr;
    rec.addr = f->far;
    rec.pc = f->elr;
    rec.lr = f->x[30];
    rec.nframes = 0;
    // フレームポインタをたどる（[fp] = 前の fp、[fp + 8] = 戻り先）。RAM の中で、8 バイトにそろい、上に向かうときだけ
    uint64_t fp = f->x[29];
    rec.fps[0] = fp;
    while (rec.nframes < FAULT_FRAMES && fp >= 0x80000 && fp < memory_heap_end() && !(fp & 7) && mmu_readable(fp)) {
        const uint64_t *frame = (const uint64_t *)fp;
        rec.fps[rec.nframes + 1] = frame[0];
        rec.frames[rec.nframes++] = frame[1];
        if (frame[0] <= fp)
            break;
        fp = frame[0];
    }
    snapshot(f->x[29]);
    rec.valid = true;
}

const FaultRecord *fault_get(void)
{
    return rec.valid ? &rec : nullptr;
}
