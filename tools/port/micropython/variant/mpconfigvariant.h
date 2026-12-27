// MicroPython（ports/unix）の、Monocs の設定（tools/port/micropython.sh）。中身は standard と同じで、違うところだけ書く
#define MICROPY_CONFIG_ROM_LEVEL (MICROPY_CONFIG_ROM_LEVEL_EXTRA_FEATURES)

#define MICROPY_PY_SYS_PLATFORM "monocs"
// GIL を渡す間隔（VM の分岐の数）。渡すたびに、スタックの控えと Ctrl-C の確かめをする（mpthreadport.c）
#define MICROPY_PY_THREAD_GIL_VM_DIVISOR (256)

#include "../mpconfigvariant_common.h"
