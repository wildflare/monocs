// MMU（恒等マップ）
#pragma once

// Normal メモリとしてマップする RAM の終わり（Zero 2 W の 512MB）
#define MMU_RAM_END     0x20000000UL

#include <stdbool.h>
#include <stdint.h>

void mmu_init(void);
void mmu_enable(void);
void mmu_map_page0(bool on);

// スタックのガードページ（各コアのスタックのいちばん下、64KB を無効にする。あふれたら例外になる）
#define MMU_STACK_GUARD_SIZE 0x10000UL
#include <stdint.h>
// RAM の [addr, addr + size)（2MB の倍数）の許可を変える（os/kernel/execmem.c）。どのコアが使っていてもよい。
// カーネルのコードのあるところには使わない
#define MMU_EXEC_BLOCK  0x200000UL
void mmu_protect(uint64_t addr, uint64_t size, bool exec, bool writable);
uint64_t mmu_stack_guard(int core);  // コア core のガードページの先頭
bool mmu_readable(uint64_t addr);   // EL1 で読めるか（AT S1E1R）
