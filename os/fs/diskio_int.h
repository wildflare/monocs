// diskio.c と writeback.c の中だけの宣言（ほかの部分は writeback.h を読む）

#pragma once

#include "ff.h"

// ---- diskio.c ----
uint8_t *sc_lookup(LBA_t sector);
extern FATFS *diskio_vol;

// ---- writeback.c ----
extern UINT wb_count;
bool freed_any(void);
void freed_add(LBA_t first, LBA_t last);
bool freed_since_flush(LBA_t sector);
uint8_t *wb_lookup(LBA_t sector);
bool diskio_is_fat(LBA_t sector);
bool wb_flush(void);
bool wb_put(LBA_t sector, const BYTE *data, bool meta);
void wb_drop_range(LBA_t first, LBA_t last);
void wb_reset(void);
