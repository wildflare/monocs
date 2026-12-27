// machine.UART（Monocs の /usr/lib/softuart の上。extmod/machine_uart.c が読み込む）。好きなピン 2 本で、300〜115200bps の 8N1。
// 本物の UART（GPIO14・15）は、システムのコンソールが使っている
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <monocs_softuart.h>
#include "py/mphal.h"
#include "variants/monocs/monocs_machine.h"

struct _machine_uart_obj_t {
    mp_obj_base_t base;
    softuart_port *port;
    int id, tx, rx, baud;
    int timeout, timeout_char;
};

static void mp_machine_uart_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind) {
    (void)kind;
    machine_uart_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_printf(print, "UART(%d, baudrate=%d, bits=8, parity=None, stop=1, tx=%d, rx=%d, timeout=%d, timeout_char=%d)",
        self->id, self->baud, self->tx, self->rx, self->timeout, self->timeout_char);
}

static void mp_machine_uart_deinit(machine_uart_obj_t *self) {
    if (self->port) {
        softuart_port_close(self->port);
        self->port = NULL;
    }
}

static void mp_machine_uart_init_helper(machine_uart_obj_t *self, size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_baudrate, ARG_bits, ARG_parity, ARG_stop, ARG_tx, ARG_rx, ARG_timeout, ARG_timeout_char };
    static const mp_arg_t allowed[] = {
        { MP_QSTR_baudrate, MP_ARG_INT, {.u_int = -1} },
        { MP_QSTR_bits, MP_ARG_INT, {.u_int = 8} },
        { MP_QSTR_parity, MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE} },
        { MP_QSTR_stop, MP_ARG_INT, {.u_int = 1} },
        { MP_QSTR_tx, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE} },
        { MP_QSTR_rx, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE} },
        { MP_QSTR_timeout, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = -1} },
        { MP_QSTR_timeout_char, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = -1} },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed), allowed, args);
    if (args[ARG_bits].u_int != 8 || args[ARG_parity].u_obj != mp_const_none || args[ARG_stop].u_int != 1) {
        mp_raise_ValueError(MP_ERROR_TEXT("only bits=8, parity=None, stop=1"));
    }
    if (args[ARG_baudrate].u_int != -1) {
        self->baud = args[ARG_baudrate].u_int;
    }
    if (args[ARG_tx].u_obj != mp_const_none) {
        self->tx = mp_hal_get_pin_obj(args[ARG_tx].u_obj);
    }
    if (args[ARG_rx].u_obj != mp_const_none) {
        self->rx = mp_hal_get_pin_obj(args[ARG_rx].u_obj);
    }
    if (args[ARG_timeout].u_int != -1) {
        self->timeout = args[ARG_timeout].u_int;
    }
    if (args[ARG_timeout_char].u_int != -1) {
        self->timeout_char = args[ARG_timeout_char].u_int;
    }
    if (self->tx < 0 && self->rx < 0) {
        mp_raise_ValueError(MP_ERROR_TEXT("tx= and rx= are needed (any two pins)"));
    }
    mp_machine_uart_deinit(self);
    char tx[12], rx[12];
    snprintf(tx, sizeof tx, "GPIO%d", self->tx);
    snprintf(rx, sizeof rx, "GPIO%d", self->rx);
    self->port = softuart_port_open(self->tx < 0 ? NULL : tx, self->rx < 0 ? NULL : rx, self->baud);
    if (!self->port) {
        mp_raise_OSError(errno);
    }
}

static mp_obj_t mp_machine_uart_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args) {
    mp_arg_check_num(n_args, n_kw, 1, MP_OBJ_FUN_ARGS_MAX, true);
    machine_uart_obj_t *self = mp_obj_malloc(machine_uart_obj_t, type);
    self->id = mp_obj_get_int(args[0]);     // 番号は何でもよい（ピンで決まる）
    self->port = NULL;
    self->tx = self->rx = -1;
    self->baud = 9600;
    self->timeout = self->timeout_char = 0;
    mp_map_t kw;
    mp_map_init_fixed_table(&kw, n_kw, args + n_args);
    mp_machine_uart_init_helper(self, n_args - 1, args + 1, &kw);
    return MP_OBJ_FROM_PTR(self);
}

static mp_int_t mp_machine_uart_any(machine_uart_obj_t *self) {
    return self->port && self->rx >= 0 ? softuart_port_available(self->port) : 0;
}

static bool mp_machine_uart_txdone(machine_uart_obj_t *self) {
    (void)self;
    return true;            // 書く関数が、送り終わってから戻る
}

static mp_uint_t mp_machine_uart_read(mp_obj_t self_in, void *buf_in, mp_uint_t size, int *errcode) {
    machine_uart_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (!self->port || self->rx < 0) {
        *errcode = EIO;
        return MP_STREAM_ERROR;
    }
    if (size == 0) {
        return 0;
    }
    // 初めの 1 バイトは timeout、次からは timeout_char（1 文字分より短くしない）まで待つ
    uint8_t *p = buf_in;
    mp_uint_t got = 0;
    int next = 1 + 13000 / self->baud;
    if (self->timeout_char > next) {
        next = self->timeout_char;
    }
    MP_THREAD_GIL_EXIT();
    while (got < size) {
        int n = softuart_port_read(self->port, p + got, size - got, got ? next : self->timeout);
        if (n <= 0) {
            break;
        }
        got += n;
    }
    MP_THREAD_GIL_ENTER();
    if (got == 0) {
        *errcode = EAGAIN;
        return MP_STREAM_ERROR;
    }
    return got;
}

static mp_uint_t mp_machine_uart_write(mp_obj_t self_in, const void *buf, mp_uint_t size, int *errcode) {
    machine_uart_obj_t *self = MP_OBJ_TO_PTR(self_in);
    int n = -1;
    if (self->port && self->tx >= 0) {
        MP_THREAD_GIL_EXIT();
        n = softuart_port_write(self->port, buf, size);
        MP_THREAD_GIL_ENTER();
    }
    if (n < 0) {
        *errcode = EIO;
        return MP_STREAM_ERROR;
    }
    return n;
}

static mp_uint_t mp_machine_uart_ioctl(mp_obj_t self_in, mp_uint_t request, uintptr_t arg, int *errcode) {
    machine_uart_obj_t *self = MP_OBJ_TO_PTR(self_in);
    switch (request) {
        case MP_STREAM_POLL: {
            mp_uint_t ret = 0;
            if ((arg & MP_STREAM_POLL_RD) && mp_machine_uart_any(self) > 0) {
                ret |= MP_STREAM_POLL_RD;
            }
            return ret | (arg & MP_STREAM_POLL_WR);
        }
        case MP_STREAM_FLUSH:
            return 0;
    }
    *errcode = EINVAL;
    return MP_STREAM_ERROR;
}
