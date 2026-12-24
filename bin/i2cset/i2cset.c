// i2cset: I2C の機器のレジスタに書く（i2c-tools の i2cset と同じ書き方・出力。/lib/i2c）
//   i2cset [-y] [-m MASK] [-r] [-a] I2CBUS CHIP-ADDRESS DATA-ADDRESS [VALUE] ... [MODE]
//   MODE: c（DATA-ADDRESS の 1 バイトだけ。VALUE なし）、b（byte data、既定）、w（word data）、i（I2C block data、VALUE を並べる）
//   -m MASK: MASK の立っているビットだけ変える（読んでから書く）。-r: 書いた後に読み直して比べる。
// Linux と違うところ: s（SMBus block）と PEC（p）はない。-f は受け付けるだけ。
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <monocs_i2c.h>
#include <monocs_i2c_tools.h>

static void usage(void)
{
    fprintf(stderr, "Usage: i2cset [-f] [-y] [-m MASK] [-r] [-a] I2CBUS CHIP-ADDRESS DATA-ADDRESS [VALUE] ... [MODE]\n"
                    "  I2CBUS is 0 (GPIO0/1) or 1 (GPIO2/3)\n"
                    "  ADDRESS is an integer (0x08 - 0x77, or 0x00 - 0x7f if -a is given)\n"
                    "  MODE is one of:\n"
                    "    c (byte, no value)\n"
                    "    b (byte data, default)\n"
                    "    w (word data)\n"
                    "    i (I2C block data)\n");
}

// 書くもの: b・w は value、i は block の n バイト、c は daddr の 1 バイトだけ
typedef struct {
    int bus, addr, daddr, mode;
    long value, mask;           // mask は -1 で全部のビット
    uint8_t block[32];
    int n;
} Job;

// 値の 16 進の桁の数
static int digits(const Job *j)
{
    return j->mode == 'w' ? 4 : 2;
}

static bool confirm(const Job *j)
{
    fprintf(stderr, "WARNING! This program can confuse your I2C bus, cause data loss and worse!\n");
    fprintf(stderr, "I will write to device file /dev/i2c-%d, chip address 0x%02x,\n", j->bus, j->addr);
    if (j->mode == 'c')
        fprintf(stderr, "data address 0x%02x, no data.\n", j->daddr);
    else if (j->mode == 'i')
        fprintf(stderr, "data address 0x%02x, %d bytes, mode i2c block.\n", j->daddr, j->n);
    else
        fprintf(stderr, "data address 0x%02x, data 0x%0*lx%s, mode %s.\n", j->daddr, digits(j), j->value,
                j->mask != -1 ? " (masked)" : "", j->mode == 'w' ? "word" : "byte");
    return i2ct_confirm(false);
}

// b・w のレジスタを読む（word は下位のバイトが先）。-1 = 失敗
static long read_value(const Job *j)
{
    uint8_t buf[2] = {0, 0};
    int n = j->mode == 'w' ? 2 : 1;
    if (i2c_read_regs(j->bus, j->addr, j->daddr, buf, n) != n)
        return -1;
    return buf[0] | buf[1] << 8;
}

static int do_write(const Job *j)
{
    uint8_t buf[2] = {(uint8_t)j->value, (uint8_t)(j->value >> 8)}, d = (uint8_t)j->daddr;
    switch (j->mode) {
    case 'c': return i2c_write(j->bus, j->addr, &d, 1);
    case 'b': return i2c_write_regs(j->bus, j->addr, j->daddr, buf, 1);
    case 'w': return i2c_write_regs(j->bus, j->addr, j->daddr, buf, 2);
    default:  return i2c_write_regs(j->bus, j->addr, j->daddr, j->block, j->n);
    }
}

// -r: 書いた後に読み直して比べる（c は、次の 1 バイトが書いた番地と同じか。本物と同じ）
static int check_written(const Job *j)
{
    long want = j->value, got;
    uint8_t b;
    if (j->mode == 'c') {
        want = j->daddr;
        got = i2c_read(j->bus, j->addr, &b, 1) == 1 ? b : -1;
    } else {
        got = read_value(j);
    }
    if (got < 0) {
        fprintf(stderr, "Warning - readback failed\n");
        return 1;
    }
    if (got != want) {
        fprintf(stderr, "Warning - data mismatch - wrote 0x%0*lx, read back 0x%0*lx\n", digits(j), want, digits(j), got);
        return 1;
    }
    fprintf(stderr, "Value 0x%0*lx written, readback matched\n", digits(j), want);
    return 0;
}

int main(int argc, char **argv)
{
    bool yes = false, all = false, readback = false;
    Job j = {.mask = -1};
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "-m")) {
            if (++i >= argc || !i2ct_num(argv[i], &j.mask)) {
                fprintf(stderr, "Error: Data value mask invalid!\n");
                return 1;
            }
            continue;
        }
        for (const char *o = argv[i] + 1; *o; o++) {
            if (*o == 'y')
                yes = true;
            else if (*o == 'a')
                all = true;
            else if (*o == 'r')
                readback = true;
            else if (*o == 'f')
                ;
            else if (*o == 'h') {
                usage();
                return 0;
            } else {
                fprintf(stderr, "Error: Unsupported option \"-%c\"!\n", *o);
                usage();
                return 1;
            }
        }
    }
    if (argc - i < 3) {
        usage();
        return 1;
    }
    if ((j.bus = i2ct_bus(argv[i++])) < 0 || (j.addr = i2ct_addr(argv[i++], all)) < 0)
        return 1;
    long daddr;
    if (!i2ct_num(argv[i++], &daddr) || daddr < 0 || daddr > 0xff) {
        fprintf(stderr, "Error: Data address invalid!\n");
        usage();
        return 1;
    }
    j.daddr = (int)daddr;
    // 終わりが文字なら MODE
    int end = argc;
    const char *last = argv[argc - 1];
    if (end - i > 0 && !(last[0] >= '0' && last[0] <= '9')) {
        bool bad;
        j.mode = i2ct_mode(last, "cbwi", "write", &bad);
        if (bad) {
            fprintf(stderr, "Error: Invalid mode '%s'!\n", last);
            usage();
        }
        if (!j.mode)
            return 1;
        end--;
    } else {
        j.mode = end - i == 0 ? 'c' : 'b';
    }
    j.n = end - i;
    if ((j.mode == 'c' && j.n != 0) || ((j.mode == 'b' || j.mode == 'w') && j.n != 1) ||
        (j.mode == 'i' && (j.n < 1 || j.n > 32))) {
        fprintf(stderr, j.n == 0 ? "Error: No data value specified!\n" : "Error: Too many arguments!\n");
        usage();
        return 1;
    }
    long maxv = j.mode == 'w' ? 0xffff : 0xff;
    for (int k = 0; k < j.n; k++) {
        if (!i2ct_num(argv[i + k], &j.value) || j.value < 0 || j.value > maxv) {
            fprintf(stderr, "Error: Data value invalid!\n");
            usage();
            return 1;
        }
        j.block[k] = (uint8_t)j.value;
    }
    if (j.mask != -1 && (j.mode == 'c' || j.mode == 'i')) {
        fprintf(stderr, "Error: Mask not supported for this mode!\n");
        return 1;
    }
    if (j.mask != -1 && (j.mask < 0 || j.mask > maxv)) {
        fprintf(stderr, "Error: Data value mask invalid!\n");
        return 1;
    }
    if (!yes && !confirm(&j)) {
        fprintf(stderr, "Aborting on user request.\n");
        return 0;
    }
    if (j.mask != -1) {
        long old = read_value(&j);
        if (old < 0) {
            fprintf(stderr, "Error: Failed to read old value\n");
            return 1;
        }
        j.value = (j.value & j.mask) | (old & ~j.mask);
    }
    if (do_write(&j) < 0) {
        fprintf(stderr, "Error: Write failed\n");
        return 1;
    }
    return readback && j.mode != 'i' ? check_written(&j) : 0;
}
