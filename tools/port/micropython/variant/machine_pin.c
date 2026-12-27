// machine.Pin（Monocs の /usr/lib/gpio の上）と、machine.bitstream（NeoPixel など）
#include "py/runtime.h"
#include "py/mphal.h"

#if MICROPY_MONOCS_HW

#include <errno.h>
#include <string.h>
#include <monocs.h>
#include "extmod/modmachine.h"
#include "extmod/virtpin.h"
#include "shared/runtime/mpirq.h"
#include "monocs_machine.h"

#define PINS (GPIO_PIN_MAX + 1)
enum { MODE_IN, MODE_OUT, MODE_OPEN_DRAIN };

typedef struct {
    mp_obj_base_t base;
    int8_t pin;
} machine_pin_obj_t;

static machine_pin_obj_t pins[PINS];
static bool open_drain[PINS];
static uint8_t irq_edge[PINS], irq_flags[PINS];
uint32_t monocs_pin_watching;       // 見張っているピン（monocs_events.c）

MP_REGISTER_ROOT_POINTER(void *machine_pin_irqs[28]);

// Pin・"GPIO17"・17 のどれか
static int pin_number(mp_obj_t o) {
    int pin;
    if (mp_obj_is_type(o, &machine_pin_type)) {
        return ((machine_pin_obj_t *)MP_OBJ_TO_PTR(o))->pin;
    }
    if (mp_obj_is_str(o)) {
        pin = gpio_pin_of(mp_obj_str_get_str(o));
    } else {
        pin = mp_obj_get_int(o);
    }
    if (pin < 0 || pin >= PINS) {
        mp_raise_ValueError(MP_ERROR_TEXT("no such pin (use \"GPIO17\" or 17)"));
    }
    if (!gpio_pin_ok(pin)) {
        mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("GPIO%d is used by the system"), pin);
    }
    return pin;
}

int monocs_pin_of(void *obj) {
    return pin_number((mp_obj_t)obj);
}

mp_obj_t monocs_pin_obj(int pin) {
    pins[pin].base.type = &machine_pin_type;
    pins[pin].pin = pin;
    return MP_OBJ_FROM_PTR(&pins[pin]);
}

void monocs_pin_open_drain(int pin) {
    gpio_mode(pin, GPIO_IN);
    gpio_write(pin, 0);
    open_drain[pin] = true;
}

static void set_value(int pin, int v) {
    if (open_drain[pin]) {
        gpio_mode(pin, v ? GPIO_IN : GPIO_OUT);
    } else {
        gpio_write(pin, v);
    }
}

static int get_mode(int pin) {
    int f = gpio_get_mode(pin);
    return open_drain[pin] && (f == GPIO_IN || f == GPIO_OUT) ? MODE_OPEN_DRAIN : f == GPIO_IN ? MODE_IN : f == GPIO_OUT ? MODE_OUT : -1;
}

static void machine_pin_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind) {
    (void)kind;
    machine_pin_obj_t *self = MP_OBJ_TO_PTR(self_in);
    int m = get_mode(self->pin);
    mp_printf(print, "Pin(\"GPIO%d\", mode=%s)", self->pin, m == MODE_IN ? "IN" : m == MODE_OUT ? "OUT" : m < 0 ? "ALT" : "OPEN_DRAIN");
}

// Pin.init(mode=-1, pull=None, *, value=None)
static void init_pin(int pin, size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_mode, ARG_pull, ARG_value };
    static const mp_arg_t allowed[] = {
        { MP_QSTR_mode, MP_ARG_INT, {.u_int = -1} },
        { MP_QSTR_pull, MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_value, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed), allowed, args);
    int mode = args[ARG_mode].u_int;
    mp_obj_t pull = args[ARG_pull].u_obj, value = args[ARG_value].u_obj;
    if (mode < -1 || mode > MODE_OPEN_DRAIN) {
        mp_raise_ValueError(MP_ERROR_TEXT("invalid mode"));
    }
    if (value == mp_const_none) {
        value = MP_OBJ_NULL;
    }
    int p = pull == MP_OBJ_NULL || pull == mp_const_none ? GPIO_PULL_OFF : mp_obj_get_int(pull);
    if (p < GPIO_PULL_OFF || p > GPIO_PULL_UP) {
        mp_raise_ValueError(MP_ERROR_TEXT("invalid pull"));
    }
    if (mode == MODE_OPEN_DRAIN) {
        monocs_pin_open_drain(pin);
    } else if (mode >= 0) {
        open_drain[pin] = false;
    }
    if (value != MP_OBJ_NULL) {
        set_value(pin, mp_obj_is_true(value));  // 出力にする前に決める（途中の値を出さない）
    }
    if (mode == MODE_IN || mode == MODE_OUT) {
        gpio_mode(pin, mode == MODE_IN ? GPIO_IN : GPIO_OUT);
    }
    if (mode >= 0 || pull != MP_OBJ_NULL) {
        gpio_pull(pin, p);
    }
}

mp_obj_t mp_pin_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args) {
    (void)type;
    mp_arg_check_num(n_args, n_kw, 1, MP_OBJ_FUN_ARGS_MAX, true);
    int pin = pin_number(args[0]);
    if (n_args > 1 || n_kw > 0) {
        mp_map_t kw;
        mp_map_init_fixed_table(&kw, n_kw, args + n_args);
        init_pin(pin, n_args - 1, args + 1, &kw);
    }
    return monocs_pin_obj(pin);
}

static mp_obj_t machine_pin_call(mp_obj_t self_in, size_t n_args, size_t n_kw, const mp_obj_t *args) {
    mp_arg_check_num(n_args, n_kw, 0, 1, false);
    machine_pin_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (n_args == 0) {
        return MP_OBJ_NEW_SMALL_INT(gpio_read(self->pin));
    }
    set_value(self->pin, mp_obj_is_true(args[0]));
    return mp_const_none;
}

static mp_obj_t machine_pin_init(size_t n_args, const mp_obj_t *args, mp_map_t *kw_args) {
    init_pin(pin_number(args[0]), n_args - 1, args + 1, kw_args);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(machine_pin_init_obj, 1, machine_pin_init);

static mp_obj_t machine_pin_value(size_t n_args, const mp_obj_t *args) {
    return machine_pin_call(args[0], n_args - 1, 0, args + 1);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(machine_pin_value_obj, 1, 2, machine_pin_value);

static mp_obj_t machine_pin_off(mp_obj_t self) {
    set_value(pin_number(self), 0);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(machine_pin_off_obj, machine_pin_off);

static mp_obj_t machine_pin_on(mp_obj_t self) {
    set_value(pin_number(self), 1);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(machine_pin_on_obj, machine_pin_on);

static mp_obj_t machine_pin_toggle(mp_obj_t self) {
    int pin = pin_number(self);
    set_value(pin, !gpio_read(pin));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(machine_pin_toggle_obj, machine_pin_toggle);

static mp_obj_t machine_pin_mode(size_t n_args, const mp_obj_t *args) {
    int pin = pin_number(args[0]);
    if (n_args == 1) {
        return MP_OBJ_NEW_SMALL_INT(get_mode(pin));
    }
    mp_map_t kw;
    mp_map_init(&kw, 0);
    init_pin(pin, 1, args + 1, &kw);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(machine_pin_mode_obj, 1, 2, machine_pin_mode);

// ---- irq ----

static mp_uint_t pin_irq_trigger(mp_obj_t self, mp_uint_t edge) {
    int pin = pin_number(self);
    if (gpio_watch_edge(pin, edge) != 0) {
        mp_raise_ValueError(MP_ERROR_TEXT("invalid trigger"));
    }
    irq_edge[pin] = edge;
    if (edge) {
        monocs_pin_watching |= 1u << pin;
    } else {
        monocs_pin_watching &= ~(1u << pin);
    }
    return 0;
}

static mp_uint_t pin_irq_info(mp_obj_t self, mp_uint_t type) {
    int pin = pin_number(self);
    return type == MP_IRQ_INFO_FLAGS ? irq_flags[pin] : type == MP_IRQ_INFO_TRIGGERS ? irq_edge[pin] : 0;
}

static const mp_irq_methods_t pin_irq_methods = {
    .trigger = pin_irq_trigger,
    .info = pin_irq_info,
};

void monocs_pin_events(uint32_t mask) {
    for (int pin = 0; pin < PINS; pin++) {
        mp_irq_obj_t *irq = MP_STATE_PORT(machine_pin_irqs)[pin];
        if ((mask >> pin & 1) && irq) {
            irq_flags[pin] = irq_edge[pin] != GPIO_EDGE_BOTH ? irq_edge[pin] : gpio_read(pin) ? GPIO_EDGE_RISING : GPIO_EDGE_FALLING;
            mp_irq_handler(irq);
        }
    }
}

// Pin.irq(handler=None, trigger=IRQ_FALLING | IRQ_RISING, hard=False)。hard は受け付けるだけ（いつも、Python の区切りで呼ぶ）
static mp_obj_t machine_pin_irq(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_handler, ARG_trigger, ARG_hard };
    static const mp_arg_t allowed[] = {
        { MP_QSTR_handler, MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE} },
        { MP_QSTR_trigger, MP_ARG_INT, {.u_int = GPIO_EDGE_BOTH} },
        { MP_QSTR_hard, MP_ARG_BOOL, {.u_bool = false} },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed)];
    mp_arg_parse_all(n_args - 1, pos_args + 1, kw_args, MP_ARRAY_SIZE(allowed), allowed, args);
    int pin = pin_number(pos_args[0]);
    mp_irq_obj_t *irq = MP_STATE_PORT(machine_pin_irqs)[pin];
    if (!irq) {
        irq = mp_irq_new(&pin_irq_methods, pos_args[0]);
        MP_STATE_PORT(machine_pin_irqs)[pin] = irq;
    }
    if (n_args > 1 || kw_args->used != 0) {
        irq->handler = args[ARG_handler].u_obj;
        pin_irq_trigger(pos_args[0], irq->handler == mp_const_none ? 0 : args[ARG_trigger].u_int);
    }
    return MP_OBJ_FROM_PTR(irq);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(machine_pin_irq_obj, 1, machine_pin_irq);

static mp_uint_t machine_pin_ioctl(mp_obj_t self_in, mp_uint_t request, uintptr_t arg, int *errcode) {
    (void)errcode;
    machine_pin_obj_t *self = MP_OBJ_TO_PTR(self_in);
    switch (request) {
        case MP_PIN_READ:
            return gpio_read(self->pin);
        case MP_PIN_WRITE:
            set_value(self->pin, arg != 0);
            return 0;
    }
    return -1;
}

static const mp_rom_map_elem_t machine_pin_locals_dict_table[] = {
    { MP_ROM_QSTR(MP_QSTR_init), MP_ROM_PTR(&machine_pin_init_obj) },
    { MP_ROM_QSTR(MP_QSTR_value), MP_ROM_PTR(&machine_pin_value_obj) },
    { MP_ROM_QSTR(MP_QSTR_off), MP_ROM_PTR(&machine_pin_off_obj) },
    { MP_ROM_QSTR(MP_QSTR_on), MP_ROM_PTR(&machine_pin_on_obj) },
    { MP_ROM_QSTR(MP_QSTR_low), MP_ROM_PTR(&machine_pin_off_obj) },
    { MP_ROM_QSTR(MP_QSTR_high), MP_ROM_PTR(&machine_pin_on_obj) },
    { MP_ROM_QSTR(MP_QSTR_toggle), MP_ROM_PTR(&machine_pin_toggle_obj) },
    { MP_ROM_QSTR(MP_QSTR_mode), MP_ROM_PTR(&machine_pin_mode_obj) },
    { MP_ROM_QSTR(MP_QSTR_irq), MP_ROM_PTR(&machine_pin_irq_obj) },
    { MP_ROM_QSTR(MP_QSTR_IN), MP_ROM_INT(MODE_IN) },
    { MP_ROM_QSTR(MP_QSTR_OUT), MP_ROM_INT(MODE_OUT) },
    { MP_ROM_QSTR(MP_QSTR_OPEN_DRAIN), MP_ROM_INT(MODE_OPEN_DRAIN) },
    { MP_ROM_QSTR(MP_QSTR_PULL_DOWN), MP_ROM_INT(GPIO_PULL_DOWN) },
    { MP_ROM_QSTR(MP_QSTR_PULL_UP), MP_ROM_INT(GPIO_PULL_UP) },
    { MP_ROM_QSTR(MP_QSTR_IRQ_RISING), MP_ROM_INT(GPIO_EDGE_RISING) },
    { MP_ROM_QSTR(MP_QSTR_IRQ_FALLING), MP_ROM_INT(GPIO_EDGE_FALLING) },
};
static MP_DEFINE_CONST_DICT(machine_pin_locals_dict, machine_pin_locals_dict_table);

static const mp_pin_p_t machine_pin_pin_p = {
    .ioctl = machine_pin_ioctl,
};

MP_DEFINE_CONST_OBJ_TYPE(
    machine_pin_type,
    MP_QSTR_Pin,
    MP_TYPE_FLAG_NONE,
    make_new, mp_pin_make_new,
    print, machine_pin_print,
    call, machine_pin_call,
    protocol, &machine_pin_pin_p,
    locals_dict, &machine_pin_locals_dict
    );

// machine.reset: 基板を再起動する
static mp_obj_t machine_reset(void) {
    monocs_reboot(true);
    return mp_const_none;
}
MP_DEFINE_CONST_FUN_OBJ_0(monocs_machine_reset_obj, machine_reset);

// machine.bitstream: High の長さで 0・1 を表す波（WS2812 = NeoPixel など）。時刻は始めから通しで決めるので、ずれが積もらない
void machine_bitstream_high_low(mp_hal_pin_obj_t pin, uint32_t *timing_ns, const uint8_t *buf, size_t len) {
    uint64_t freq, t, now;
    __asm__ volatile ("mrs %0, cntfrq_el0" : "=r" (freq));
    uint64_t high[2], total[2];         // カウンタの 65536 分の 1 の単位
    for (int b = 0; b < 2; b++) {
        high[b] = (freq << 16) / 1000 * timing_ns[b * 2] / 1000000;
        total[b] = (freq << 16) / 1000 * (timing_ns[b * 2] + timing_ns[b * 2 + 1]) / 1000000;
    }
    mp_uint_t state = monocs_quiet_enter();
    __asm__ volatile ("isb\n mrs %0, cntpct_el0" : "=r" (t));
    t = (t + 2) << 16;
    for (size_t i = 0; i < len; i++) {
        for (int k = 7; k >= 0; k--) {
            int b = buf[i] >> k & 1;
            do {
                __asm__ volatile ("isb\n mrs %0, cntpct_el0" : "=r" (now));
            } while (now < t >> 16);
            gpio_write(pin, 1);
            uint64_t fall = t + high[b];
            do {
                __asm__ volatile ("isb\n mrs %0, cntpct_el0" : "=r" (now));
            } while (now < fall >> 16);
            gpio_write(pin, 0);
            t += total[b];
        }
    }
    monocs_quiet_exit(state);
}

#endif
