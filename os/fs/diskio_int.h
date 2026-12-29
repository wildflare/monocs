// diskio.c と writeback.c の中だけの宣言（ほかの部分は writeback.h を読む）

#pragma once

#include <stddef.h>
#include "ff.h"

// ---- diskio.c ----
uint8_t *sc_lookup(LBA_t sector);
extern FATFS *diskio_vol;

// ---- blockcache.c ----
bool bc_read(BYTE *buff, LBA_t sector, UINT count);
void bc_put(LBA_t sector, UINT count, const BYTE *data, bool create);
void bc_drop(LBA_t first, LBA_t last);
void bc_drop_all(void);
size_t bc_size(uint64_t *hit_sectors);
void *vfs_block_alloc(size_t size);     // fcache.c

// ---- writeback.c ----
UINT wb_total(void);                    // 重ねて見る表にあるセクタの数（書き終えたものも含む）
bool freed_any(void);
void freed_add(LBA_t first, LBA_t last);
bool freed_since_flush(LBA_t sector);
uint8_t *wb_lookup(LBA_t sector);
bool diskio_is_fat(LBA_t sector);
void wb_rotate(void);
bool wb_put(LBA_t sector, const BYTE *data, bool meta);
void wb_drop_range(LBA_t first, LBA_t last);
void wb_reset(void);
