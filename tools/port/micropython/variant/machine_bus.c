// machine.I2C・machine.SPI（Monocs の /usr/lib/i2c・/usr/lib/spi の上）
#include "py/runtime.h"
#include "py/mphal.h"

#if MICROPY_MONOCS_HW

#include <errno.h>
#include <string.h>
#include <monocs_i2c.h>
#include <monocs_spi.h>
#include "extmod/modmachine.h"
#include "monocs_machine.h"

// scl=・sck= などで渡されたピンが、そのバスのものか（ピンは選べない）
static void check_pin(mp_obj_t o, int want) {
    if (o != MP_OBJ_NULL && o != mp_const_none && mp_hal_get_pin_obj(o) != want) {
        mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("this pin of the bus is GPIO%d (use SoftI2C or SoftSPI for other pins)"), want);
    }
}

// ---- I2C ----

typedef struct {
    mp_obj_base_t base;
    int bus;
    int hz;
    int held_addr;              // stop=False で書いたもの: 次の読み出しと、止めずに（リピーテッドスタートで）送る
    int held;
    uint8_t held_buf[I2C_FIFO];
} machine_i2c_obj_t;

static void machine_i2c_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind) {
    (void)kind;
    machine_i2c_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_printf(print, "I2C(%d, freq=%d)", self->bus, self->hz);
}

static void i2c_start(machine_i2c_obj_t *self, int hz) {
    self->hz = hz;
    self->held = 0;
    if (i2c_open(self->bus, hz) != 0) {
        mp_raise_ValueError(MP_ERROR_TEXT("invalid freq"));
    }
}

// I2C(id=1, *, freq=400000, scl=None, sda=None, timeout=...)。id は 1 か "i2c-1"
static mp_obj_t machine_i2c_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *all_args) {
    (void)type;
    enum { ARG_id, ARG_freq, ARG_scl, ARG_sda, ARG_timeout };
    static const mp_arg_t allowed[] = {
        { MP_QSTR_id, MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_freq, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = 400000} },
        { MP_QSTR_scl, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_sda, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_timeout, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = 0} },     // 受け付けるだけ
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed)];
    mp_arg_parse_all_kw_array(n_args, n_kw, all_args, MP_ARRAY_SIZE(allowed), allowed, args);
    int bus = 1;
    mp_obj_t id = args[ARG_id].u_obj;
    if (id != MP_OBJ_NULL && mp_obj_is_str(id)) {
        const char *s = mp_obj_str_get_str(id);
        bus = !strcmp(s, "i2c-0") ? 0 : !strcmp(s, "i2c-1") ? 1 : -1;
    } else if (id != MP_OBJ_NULL) {
        bus = mp_obj_get_int(id);
    }
    if (bus != 0 && bus != 1) {
        mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("I2C(%d) doesn't exist"), bus);
    }
    check_pin(args[ARG_sda].u_obj, bus ? 2 : 0);
    check_pin(args[ARG_scl].u_obj, bus ? 3 : 1);
    machine_i2c_obj_t *self = mp_obj_malloc(machine_i2c_obj_t, &machine_i2c_type);
    self->bus = bus;
    i2c_start(self, args[ARG_freq].u_int);
    return MP_OBJ_FROM_PTR(self);
}

static void machine_i2c_init(mp_obj_base_t *self_in, size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    machine_i2c_obj_t *self = (machine_i2c_obj_t *)self_in;
    static const mp_arg_t allowed[] = {
        { MP_QSTR_freq, MP_ARG_INT, {.u_int = 400000} },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed), allowed, args);
    i2c_start(self, args[0].u_int);
}

static void machine_i2c_deinit(mp_obj_base_t *self_in) {
    i2c_close(((machine_i2c_obj_t *)self_in)->bus);
}

static int i2c_error(void) {
    return errno == ENXIO ? -ENODEV : -errno;       // 相手が応えない: ほかの MicroPython と同じ番号
}

// 書いてから止めずに読む。先に書けるのは I2C_FIFO バイトまで
static int write_read(int bus, int addr, const uint8_t *w, size_t wlen, uint8_t *r, size_t rlen) {
    if (wlen == 0) {
        return i2c_read(bus, addr, r, rlen) < 0 ? i2c_error() : 0;
    }
    if (wlen > I2C_FIFO) {
        return -EINVAL;
    }
    return i2c_write_read(bus, addr, w, wlen, r, rlen) < 0 ? i2c_error() : 0;
}

static int machine_i2c_transfer_single(mp_obj_base_t *self_in, uint16_t addr, size_t len, uint8_t *buf, unsigned int flags) {
    machine_i2c_obj_t *self = (machine_i2c_obj_t *)self_in;
    int held = self->held;
    self->held = 0;
    if (flags & MP_MACHINE_I2C_FLAG_READ) {
        if (len == 0) {
            return 0;
        }
        if (held && self->held_addr == addr) {
            return write_read(self->bus, addr, self->held_buf, held, buf, len);
        }
        return i2c_read(self->bus, addr, buf, len) < 0 ? i2c_error() : 0;
    }
    if (held && i2c_write(self->bus, self->held_addr, self->held_buf, held) < 0) {
        return i2c_error();
    }
    if (len == 0) {         // 相手がいるか（scan）
        int r = i2c_probe(self->bus, addr);
        return r > 0 ? 0 : r == 0 ? -ENODEV : i2c_error();
    }
    if (!(flags & MP_MACHINE_I2C_FLAG_STOP) && len <= I2C_FIFO) {
        memcpy(self->held_buf, buf, len);
        self->held = len;
        self->held_addr = addr;
        return len;
    }
    return i2c_write(self->bus, addr, buf, len) < 0 ? i2c_error() : (int)len;
}

static int machine_i2c_transfer(mp_obj_base_t *self_in, uint16_t addr, size_t n, mp_machine_i2c_buf_t *bufs, unsigned int flags) {
    machine_i2c_obj_t *self = (machine_i2c_obj_t *)self_in;
    if ((flags & MP_MACHINE_I2C_FLAG_WRITE1) && n == 2) {      // readfrom_mem: レジスタの番号を書いてから読む
        self->held = 0;
        return write_read(self->bus, addr, bufs[0].buf, bufs[0].len, bufs[1].buf, bufs[1].len);
    }
    return mp_machine_i2c_transfer_adaptor(self_in, addr, n, bufs, flags);
}

static const mp_machine_i2c_p_t machine_i2c_p = {
    .transfer_supports_write1 = true,
    .init = machine_i2c_init,
    .deinit = machine_i2c_deinit,
    .transfer = machine_i2c_transfer,
    .transfer_single = machine_i2c_transfer_single,
};

MP_DEFINE_CONST_OBJ_TYPE(
    machine_i2c_type,
    MP_QSTR_I2C,
    MP_TYPE_FLAG_NONE,
    make_new, machine_i2c_make_new,
    print, machine_i2c_print,
    protocol, &machine_i2c_p,
    locals_dict, &mp_machine_i2c_locals_dict
    );

// ---- SPI（CS は使う人が Pin で動かす。ほかの MicroPython と同じ） ----

typedef struct {
    mp_obj_base_t base;
    spi_device *dev;
    int hz;
    uint8_t polarity, phase;
} machine_spi_obj_t;

static void machine_spi_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind) {
    (void)kind;
    machine_spi_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_printf(print, "SPI(0, baudrate=%d, polarity=%d, phase=%d)", self->hz, self->polarity, self->phase);
}

enum { ARG_baudrate, ARG_polarity, ARG_phase, ARG_bits, ARG_firstbit, ARG_sck, ARG_mosi, ARG_miso };
static const mp_arg_t spi_args[] = {
    { MP_QSTR_baudrate, MP_ARG_INT, {.u_int = -1} },
    { MP_QSTR_polarity, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = -1} },
    { MP_QSTR_phase, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = -1} },
    { MP_QSTR_bits, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = 8} },
    { MP_QSTR_firstbit, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = MICROPY_PY_MACHINE_SPI_MSB} },
    { MP_QSTR_sck, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
    { MP_QSTR_mosi, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
    { MP_QSTR_miso, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
};

static void spi_deinit(mp_obj_base_t *self_in) {
    machine_spi_obj_t *self = (machine_spi_obj_t *)self_in;
    if (self->dev) {
        spi_device_close(self->dev);
        self->dev = NULL;
    }
}

static void spi_init(mp_obj_base_t *self_in, size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    machine_spi_obj_t *self = (machine_spi_obj_t *)self_in;
    mp_arg_val_t args[MP_ARRAY_SIZE(spi_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(spi_args), spi_args, args);
    check_pin(args[ARG_sck].u_obj, 11);
    check_pin(args[ARG_mosi].u_obj, 10);
    check_pin(args[ARG_miso].u_obj, 9);
    if (args[ARG_bits].u_int != 8 || args[ARG_firstbit].u_int != MICROPY_PY_MACHINE_SPI_MSB) {
        mp_raise_ValueError(MP_ERROR_TEXT("only bits=8, firstbit=SPI.MSB (SoftSPI has LSB)"));
    }
    if (args[ARG_baudrate].u_int >= 0) {
        self->hz = args[ARG_baudrate].u_int;
    }
    if (args[ARG_polarity].u_int >= 0) {
        self->polarity = args[ARG_polarity].u_int != 0;
    }
    if (args[ARG_phase].u_int >= 0) {
        self->phase = args[ARG_phase].u_int != 0;
    }
    spi_deinit(self_in);
    self->dev = spi_device_open(NULL, self->hz, (self->polarity ? SPI_CPOL : 0) | (self->phase ? SPI_CPHA : 0) | SPI_NO_CS);
    if (!self->dev) {
        mp_raise_OSError(errno);
    }
    self->hz = spi_device_get_hz(self->dev);        // 実際の速さ
}

static mp_obj_t machine_spi_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args) {
    (void)type;
    mp_arg_check_num(n_args, n_kw, 0, MP_OBJ_FUN_ARGS_MAX, true);
    if (n_args > 0) {
        if (mp_obj_is_str(args[0]) ? strcmp(mp_obj_str_get_str(args[0]), "spi0") : mp_obj_get_int(args[0]) != 0) {
            mp_raise_ValueError(MP_ERROR_TEXT("only SPI(0) exists"));
        }
        n_args--;
        args++;
    }
    machine_spi_obj_t *self = mp_obj_malloc(machine_spi_obj_t, &machine_spi_type);
    self->dev = NULL;
    self->hz = 1000000;
    self->polarity = self->phase = 0;
    mp_map_t kw;
    mp_map_init_fixed_table(&kw, n_kw, args + n_args);
    spi_init(&self->base, n_args, args, &kw);
    return MP_OBJ_FROM_PTR(self);
}

static void spi_transfer_bytes(mp_obj_base_t *self_in, size_t len, const uint8_t *src, uint8_t *dest) {
    machine_spi_obj_t *self = (machine_spi_obj_t *)self_in;
    if (!self->dev) {
        mp_raise_OSError(ENODEV);
    }
    if (len && spi_device_transfer(self->dev, src, dest, len) < 0) {
        mp_raise_OSError(errno);
    }
}

static const mp_machine_spi_p_t machine_spi_p = {
    .init = spi_init,
    .deinit = spi_deinit,
    .transfer = spi_transfer_bytes,
};

MP_DEFINE_CONST_OBJ_TYPE(
    machine_spi_type,
    MP_QSTR_SPI,
    MP_TYPE_FLAG_NONE,
    make_new, machine_spi_make_new,
    print, machine_spi_print,
    protocol, &machine_spi_p,
    locals_dict, &mp_machine_spi_locals_dict
    );

#endif
