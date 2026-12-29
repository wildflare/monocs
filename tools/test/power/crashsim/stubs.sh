# os/fs の SD カードの部分を Linux でコンパイルする用意（. で読む。$R・$W がいる）: ソースを $W/fs に写し、カーネルのヘッダーの
# 代わりを $W/inc・$W/kernel に作る
mkdir -p "$W/inc" "$W/fs" "$W/kernel"
cp "$R/os/fs/diskio.c" "$R/os/fs/writeback.c" "$R/os/fs/blockcache.c" "$R/os/fs/diskio_int.h" "$W/fs/"
cat > "$W/inc/sd.h" <<'E'
#pragma once
#include <stdint.h>
#include <stdbool.h>
#define SD_SECTOR_SIZE 512
bool sd_init(void);
bool sd_read(uint32_t, uint32_t, void *);
bool sd_write(uint32_t, uint32_t, const void *);
bool sd_write_start(uint32_t, uint32_t, const void *);
int sd_write_poll(void);
E
printf '#pragma once\n#include <stdint.h>\nuint64_t timer_now_us(void);\n' > "$W/inc/timer.h"
cat > "$W/kernel/lock.h" <<'E'
#pragma once
#include <stdatomic.h>
#include <stdbool.h>
struct klock { int n; };
#define KLOCK_INIT { 0 }
static inline void klock_acquire(struct klock *l) { l->n++; }
static inline void klock_release(struct klock *l) { l->n--; }
static inline bool klock_try(struct klock *l) { return l->n ? false : ++l->n; }
E
