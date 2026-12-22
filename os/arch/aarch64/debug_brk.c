// デバッガーのブレークポイントの命令: メモリの読み書き、BRK を置く・外す、置いたままの元の命令を別の場所で動かす

#include <stdlib.h>
#include <string.h>
#include "exception.h"
#include "../../kernel/memory.h"
#include "mmu.h"
#include "../../kernel/spin.h"
#include "debug_int.h"

void __clear_cache(void *begin, void *end);
#define BRK_BACK    (0xD4200000u | (0x7D1u << 5))   // brk #0x7d1: dbg_slot で元の命令を動かした後
Inserted *dbg_ins;
int dbg_nins, dbg_capins;     // 足りなければ dbg_grow で広げる
static atomic_flag ins_lock = ATOMIC_FLAG_INIT;

// 元の命令を別の場所で動かす（コアごと。元の命令、brk #0x7d1）
uint32_t dbg_slot[SMP_MAX_CORES][4] __attribute__((aligned(16)));
uint64_t dbg_slot_pc[SMP_MAX_CORES];

// ---- メモリ ----

bool dbg_readable(uint64_t a, uint64_t n)
{
    if (a < 0x80000 || a + n < a || a + n > memory_heap_end())
        return false;
    for (uint64_t p = a & ~4095ull; p < a + n; p += 4096)
        if (!mmu_readable(p))
            return false;
    return true;
}

bool dbg_mem_read(uint64_t a, void *buf, uint64_t n)
{
    if (!dbg_readable(a, n))
        return false;
    memcpy(buf, (const void *)a, n);
    return true;
}

bool dbg_in_image(uint64_t a)
{
    return a >= dbg.lo && a + 4 <= dbg.hi;
}

static void put_insn(uint64_t a, uint32_t v)
{
    *(volatile uint32_t *)a = v;
    __clear_cache((void *)a, (void *)(a + 4));
}

// 配列 *p（1 つ size バイト、今の大きさ *cap）を、n 個より多く入るように広げる。取れなければ false（中身はそのまま）
bool dbg_grow(void *p, int n, int *cap, size_t size)
{
    if (n < *cap)
        return true;
    int want = *cap ? *cap * 2 : 256;
    void *q;
    memcpy(&q, p, sizeof q);    // どの型のポインタの変数でも受け取れるように
    q = realloc(q, (size_t)want * size);
    if (!q) {
        printf("(out of memory)\n");
        return false;
    }
    memcpy(p, &q, sizeof q);
    *cap = want;
    return true;
}

static int ins_find(uint64_t a)
{
    for (int i = 0; i < dbg_nins; i++)
        if (dbg_ins[i].addr == a)
            return i;
    return -1;
}

static void insert(uint64_t a)
{
    if (!dbg_in_image(a) || (a & 3) || ins_find(a) >= 0)
        return;
    if (!dbg_grow(&dbg_ins, dbg_nins, &dbg_capins, sizeof *dbg_ins))
        return;
    dbg_ins[dbg_nins] = (Inserted){a, *(volatile uint32_t *)a};
    dbg_nins++;
    put_insn(a, BRK_STOP);
}

void dbg_remove_all(void)
{
    spin_lock(&ins_lock);
    for (int i = dbg_nins - 1; i >= 0; i--)
        put_insn(dbg_ins[i].addr, dbg_ins[i].orig);
    dbg_nins = 0;
    spin_unlock(&ins_lock);
}

// 予定の一時的な BRK と、有効なブレークポイントを置く
void dbg_apply(void)
{
    spin_lock(&ins_lock);
    for (int i = 0; i < dbg.nbps; i++)
        if (dbg.bps[i].enabled)
            insert(dbg.bps[i].addr);
    for (int i = 0; i < dbg.ntemps; i++)
        insert(dbg.temps[i].addr);
    spin_unlock(&ins_lock);
}

// 元の命令（置いた BRK の下にあるもの）。置いていなければ今の中身
bool dbg_orig_at(uint64_t a, uint32_t *out)
{
    spin_lock(&ins_lock);
    int k = ins_find(a);
    if (k >= 0)
        *out = dbg_ins[k].orig;
    spin_unlock(&ins_lock);
    if (k >= 0)
        return true;
    *out = *(volatile uint32_t *)a;
    return false;
}

// ---- 元の命令を動かして先へ ----

int64_t dbg_sext(uint64_t v, int bits)
{
    return (int64_t)(v << (64 - bits)) >> (64 - bits);
}

static uint64_t reg(const struct trap_frame *f, int r)
{
    return r == 31 ? 0 : f->x[r];
}

static bool cond_holds(int cond, uint64_t spsr)
{
    bool n = spsr >> 31 & 1, z = spsr >> 30 & 1, c = spsr >> 29 & 1, v = spsr >> 28 & 1;
    bool r;
    switch (cond >> 1) {
    case 0: r = z; break;
    case 1: r = c; break;
    case 2: r = n; break;
    case 3: r = v; break;
    case 4: r = c && !z; break;
    case 5: r = n == v; break;
    case 6: r = n == v && !z; break;
    default: r = true; break;
    }
    if ((cond & 1) && cond != 15)
        r = !r;
    return r;
}

// pc の命令 insn を、f のレジスタで動かした（ことにする）。f->elr を次の命令に
void dbg_run_insn(struct trap_frame *f, uint64_t pc, uint32_t i)
{
    if ((i & 0x7C000000) == 0x14000000) {               // b・bl
        if (i & 0x80000000)
            f->x[30] = pc + 4;
        f->elr = pc + (uint64_t)(dbg_sext(i & 0x3FFFFFF, 26) * 4);
        return;
    }
    if ((i & 0xFF000010) == 0x54000000) {               // b.cond
        f->elr = cond_holds(i & 15, f->spsr) ? pc + (uint64_t)(dbg_sext(i >> 5 & 0x7FFFF, 19) * 4) : pc + 4;
        return;
    }
    if ((i & 0x7E000000) == 0x34000000) {               // cbz・cbnz
        uint64_t v = reg(f, i & 31);
        if (!(i & 0x80000000))
            v &= 0xFFFFFFFF;
        bool take = (v == 0) != ((i >> 24 & 1) != 0);
        f->elr = take ? pc + (uint64_t)(dbg_sext(i >> 5 & 0x7FFFF, 19) * 4) : pc + 4;
        return;
    }
    if ((i & 0x7E000000) == 0x36000000) {               // tbz・tbnz
        int bit = (int)((i >> 31) << 5 | (i >> 19 & 31));
        bool set = reg(f, i & 31) >> bit & 1;
        bool take = set == ((i >> 24 & 1) != 0);
        f->elr = take ? pc + (uint64_t)(dbg_sext(i >> 5 & 0x3FFF, 14) * 4) : pc + 4;
        return;
    }
    if ((i & 0xFFDFFC1F) == 0xD61F0000 || (i & 0xFFFFFC1F) == 0xD65F0000) {   // br・blr・ret
        uint64_t t = reg(f, i >> 5 & 31);
        if (i & 0x00200000)
            f->x[30] = pc + 4;
        f->elr = t;
        return;
    }
    if ((i & 0x1F000000) == 0x10000000) {               // adr・adrp
        uint64_t imm = (i >> 29 & 3) | (uint64_t)(i >> 5 & 0x7FFFF) << 2;
        uint64_t v = (i & 0x80000000) ? (pc & ~0xFFFull) + (uint64_t)(dbg_sext(imm, 21) << 12)
                                      : pc + (uint64_t)dbg_sext(imm, 21);
        if ((i & 31) != 31)
            f->x[i & 31] = v;
        f->elr = pc + 4;
        return;
    }
    if ((i & 0x3B000000) == 0x18000000) {               // ldr（リテラル）
        uint64_t a = pc + (uint64_t)(dbg_sext(i >> 5 & 0x7FFFF, 19) * 4);
        int opc = (int)(i >> 30), rt = (int)(i & 31);
        if (i & 0x04000000) {                           // s・d・q
            int n = opc == 0 ? 4 : opc == 1 ? 8 : 16;
            __uint128_t v = 0;
            memcpy(&v, (const void *)a, (size_t)n);
            f->q[rt] = v;
        } else if (opc != 3 && rt != 31) {
            if (opc == 0)
                f->x[rt] = *(const uint32_t *)a;
            else if (opc == 1)
                f->x[rt] = *(const uint64_t *)a;
            else
                f->x[rt] = (uint64_t)(int64_t)*(const int32_t *)a;
        }
        f->elr = pc + 4;
        return;
    }
    // ほかの命令: dbg_slot で動かし、brk #0x7d1 で戻る
    int c = (int)cpu_id();
    dbg_slot[c][0] = i;
    dbg_slot[c][1] = BRK_BACK;
    __clear_cache(&dbg_slot[c][0], &dbg_slot[c][2]);
    dbg_slot_pc[c] = pc;
    f->elr = (uint64_t)&dbg_slot[c][0];
}

// pc に BRK を置いたまま先へ進める（置いていなければそのまま）
void dbg_step_over(struct trap_frame *f)
{
    uint64_t pc = f->elr;
    uint32_t i;
    if (dbg_orig_at(pc, &i))
        dbg_run_insn(f, pc, i);
}
