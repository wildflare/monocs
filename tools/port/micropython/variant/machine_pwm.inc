// machine.PWM（Monocs の /usr/lib/pwm の上。extmod/machine_pwm.c が読み込む）。使えるピンは GPIO12・13・18・19
#include <errno.h>
#include <stdio.h>
#include <monocs_pwm.h>
#include "py/mphal.h"
#include "variants/monocs/monocs_machine.h"

struct _machine_pwm_obj_t {
    mp_obj_base_t base;
    int pin;
    pwm_channel *ch;
    int freq;               // 0 = まだ
    int duty_kind;          // DUTY_*
    int duty;
    bool invert;
};
enum { DUTY_NONE, DUTY_U16, DUTY_NS };

static uint64_t duty_ns_of(machine_pwm_obj_t *self) {
    uint64_t period = 1000000000u / self->freq;
    uint64_t ns = self->duty_kind == DUTY_U16 ? period * self->duty / 65535 : (uint64_t)self->duty;
    return ns < period ? ns : period;
}

static void pwm_apply(machine_pwm_obj_t *self) {
    if (!self->freq || !self->duty_kind) {
        return;             // freq と duty の両方が決まってから出す
    }
    if (!self->ch) {
        char name[12];
        snprintf(name, sizeof name, "GPIO%d", self->pin);
        self->ch = pwm_open(name);
        if (!self->ch) {
            mp_raise_ValueError(MP_ERROR_TEXT("PWM is on GPIO12, 13, 18 and 19"));
        }
    }
    uint64_t period = 1000000000u / self->freq, high = duty_ns_of(self);
    if (pwm_set_period(self->ch, period, self->invert ? period - high : high) != 0) {
        mp_raise_ValueError(MP_ERROR_TEXT("invalid freq or duty"));
    }
}

static void mp_machine_pwm_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind) {
    (void)kind;
    machine_pwm_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_printf(print, "PWM(\"GPIO%d\", freq=%d, duty_%s=%d)", self->pin, self->freq, self->duty_kind == DUTY_NS ? "ns" : "u16", self->duty);
}

static void set_duty(machine_pwm_obj_t *self, int kind, mp_int_t v) {
    if (v < 0 || (kind == DUTY_U16 && v > 65535)) {
        mp_raise_ValueError(MP_ERROR_TEXT("invalid duty"));
    }
    self->duty_kind = kind;
    self->duty = v;
}

static void set_freq(machine_pwm_obj_t *self, mp_int_t f) {
    if (f < 1 || f > PWM_CLOCK_HZ / 2) {
        mp_raise_ValueError(MP_ERROR_TEXT("freq must be 1 to 4800000"));
    }
    self->freq = f;
}

static void mp_machine_pwm_init_helper(machine_pwm_obj_t *self, size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_freq, ARG_duty_u16, ARG_duty_ns, ARG_invert };
    static const mp_arg_t allowed[] = {
        { MP_QSTR_freq, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = -1} },
        { MP_QSTR_duty_u16, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = -1} },
        { MP_QSTR_duty_ns, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = -1} },
        { MP_QSTR_invert, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = -1} },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed), allowed, args);
    if (args[ARG_freq].u_int != -1) {
        set_freq(self, args[ARG_freq].u_int);
    }
    if (args[ARG_duty_u16].u_int != -1) {
        set_duty(self, DUTY_U16, args[ARG_duty_u16].u_int);
    }
    if (args[ARG_duty_ns].u_int != -1) {
        set_duty(self, DUTY_NS, args[ARG_duty_ns].u_int);
    }
    if (args[ARG_invert].u_int != -1) {
        self->invert = args[ARG_invert].u_int != 0;
    }
    pwm_apply(self);
}

static mp_obj_t mp_machine_pwm_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args) {
    mp_arg_check_num(n_args, n_kw, 1, 1, true);
    machine_pwm_obj_t *self = mp_obj_malloc(machine_pwm_obj_t, type);
    self->pin = mp_hal_get_pin_obj(args[0]);
    self->ch = NULL;
    self->freq = self->duty_kind = self->duty = 0;
    self->invert = false;
    if (self->pin != 12 && self->pin != 13 && self->pin != 18 && self->pin != 19) {
        mp_raise_ValueError(MP_ERROR_TEXT("PWM is on GPIO12, 13, 18 and 19"));
    }
    mp_map_t kw;
    mp_map_init_fixed_table(&kw, n_kw, args + n_args);
    mp_machine_pwm_init_helper(self, 0, args + 1, &kw);
    return MP_OBJ_FROM_PTR(self);
}

static void mp_machine_pwm_deinit(machine_pwm_obj_t *self) {
    if (self->ch) {
        pwm_close(self->ch);
        self->ch = NULL;
    }
    self->freq = self->duty_kind = self->duty = 0;
}

static mp_obj_t mp_machine_pwm_freq_get(machine_pwm_obj_t *self) {
    return MP_OBJ_NEW_SMALL_INT(self->freq);
}

static void mp_machine_pwm_freq_set(machine_pwm_obj_t *self, mp_int_t freq) {
    set_freq(self, freq);
    pwm_apply(self);
}

static mp_obj_t mp_machine_pwm_duty_get_u16(machine_pwm_obj_t *self) {
    if (self->duty_kind != DUTY_NS || !self->freq) {
        return MP_OBJ_NEW_SMALL_INT(self->duty);
    }
    return MP_OBJ_NEW_SMALL_INT(duty_ns_of(self) * 65535 / (1000000000u / self->freq));
}

static void mp_machine_pwm_duty_set_u16(machine_pwm_obj_t *self, mp_int_t v) {
    set_duty(self, DUTY_U16, v);
    pwm_apply(self);
}

static mp_obj_t mp_machine_pwm_duty_get_ns(machine_pwm_obj_t *self) {
    return MP_OBJ_NEW_SMALL_INT(self->freq ? duty_ns_of(self) : 0);
}

static void mp_machine_pwm_duty_set_ns(machine_pwm_obj_t *self, mp_int_t v) {
    set_duty(self, DUTY_NS, v);
    pwm_apply(self);
}
