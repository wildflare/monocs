// MicroPython（ports/unix）の、Monocs の設定（tools/port/micropython.sh）。standard に、machine（ピン・I2C・SPI・PWM・UART・
// タイマー）を足したもの。比べる用の Linux 版（同じファイルでコンパイルする）では machine は standard と同じ
#define MICROPY_CONFIG_ROM_LEVEL (MICROPY_CONFIG_ROM_LEVEL_EXTRA_FEATURES)

#define MICROPY_PY_SYS_PLATFORM "monocs"
// GIL を渡す間隔（VM の分岐の数）。渡すたびに、スタックの控えと、Ctrl-C・Pin.irq・Timer の確かめをする（mpthreadport.c）
#define MICROPY_PY_THREAD_GIL_VM_DIVISOR (256)

#ifdef __MONOCS__
#define MICROPY_MONOCS_HW 1
#define MICROPY_MPHALPORT_H "variants/monocs/mphalport_monocs.h"
#define MICROPY_PY_MACHINE_BITSTREAM (1)
#define MICROPY_PY_MACHINE_DHT_READINTO (1)
#define MICROPY_PY_ONEWIRE (1)
#define MICROPY_PY_MACHINE_I2C (1)
#define MICROPY_PY_MACHINE_I2C_TRANSFER_WRITE1 (1)
#define MICROPY_PY_MACHINE_SOFTI2C (1)
#define MICROPY_PY_MACHINE_SPI (1)
#define MICROPY_PY_MACHINE_SOFTSPI (1)
#define MICROPY_PY_MACHINE_PWM (1)
#define MICROPY_PY_MACHINE_PWM_INCLUDEFILE "ports/unix/variants/monocs/machine_pwm.inc"
#define MICROPY_PY_MACHINE_UART (1)
#define MICROPY_PY_MACHINE_UART_INCLUDEFILE "ports/unix/variants/monocs/machine_uart.inc"
#define MICROPY_PY_MACHINE_UART_CLASS_CONSTANTS
#define MICROPY_PY_MACHINE_TIMER (1)
#define MICROPY_PY_MACHINE_EXTRA_GLOBALS \
    { MP_ROM_QSTR(MP_QSTR_reset), MP_ROM_PTR(&monocs_machine_reset_obj) }, \
    { MP_ROM_QSTR(MP_QSTR_Pin), MP_ROM_PTR(&machine_pin_type) }, \
    { MP_ROM_QSTR(MP_QSTR_Timer), MP_ROM_PTR(&machine_timer_type) },
// タイマーの表は GIL を持つスレッドだけが触る
#define MICROPY_PY_PENDSV_ENTER
#define MICROPY_PY_PENDSV_EXIT
#endif

#include "../mpconfigvariant_common.h"
