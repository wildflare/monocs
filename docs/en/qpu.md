# Computing on the GPU (QPU)

[日本語](../qpu.md) | English

The Zero 2 W's GPU (VideoCore IV) has 12 processors for computation called QPUs. One QPU computes 16 values with one instruction (16-element SIMD). On Monocs, you either hand a C loop to the GPU by adding OpenMP's `#pragma omp target`, or write QPU assembly and run it from a C program (since 2026-12-04).

**The functions for writing assembly (monocs_qpu.h) are functions for the Zero 2 W.** They are outside Monocs's promise (that code using only the C standard and the promised functions runs unchanged on other hardware). QPUs exist only in this GPU.

This English version is a translation of the Japanese document, which is the original. When the two differ, the Japanese version is the newer one.

## What it suits

These numbers were measured on the real board (Zero 2 W, 1000 MHz).

| Calculation | 12 QPUs | 1 ARM core (slimcc) |
|---|---|---|
| Mandelbrot set 640×480, at most 256 iterations (`samples/qpu_mandel.c`) | 23 ms | 483 ms (about 21 times) |
| `x * 2 + 1` on 780,000 floats (`samples/qpu_vec.c`) | 11 ms | 10 ms |

- **Suited**: work with a lot of computation per value and little memory traffic (calculations with many iterations, per-pixel image calculations, the same formula over many values).
- **Not suited**: reading, computing a little and writing. It is limited by memory speed and is no faster than the ARM.
- QPU floats round slightly differently from the ARM. In the Mandelbrot example, the iteration count differed in 0.6% of the pixels, near the boundary.

## Using OpenMP target (without writing assembly)

Add `#pragma omp target teams distribute parallel for` (`-fopenmp`) to a C loop, and the compiler also produces GPU machine code for the loop; at run time, Monocs decides whether to run it on the GPU or the CPU. The same source also runs unchanged (on the CPU) on other hardware and with GCC on Linux.

```c
#pragma omp target teams distribute parallel for
for (int i = 0; i < n; i++) {
    float t = x[i];
    y[i] = ((t * 0.1f + 0.2f) * t + 0.3f) * t * t - t;
}
```

- Forms that can go to the GPU: `for (int i = LB; i < UB; i++)`. With `collapse(2)`, a double loop `for (int y = …) for (int x = 0; x < W; x++)` (per-pixel image calculations; the 16 elements line up x values, crossing rows).
  - Body: declarations, assignments, compound assignments, `++`, `--`, `if`, `else`, `for`, `while`, `do`, `break`, `continue`. Loops whose iteration count differs per element can be written too (they loop until no element is still looping).
  - Reads and writes: `P[i]` and `P[i + c]` on outside arrays and pointers (`P[y * W + x]` with `collapse(2)`). Elements are 4-byte float, int and unsigned. c is a constant or an outside int variable. Outside variables are read only (`reduction` and `private` variables can be written).
  - Reads and writes at scattered addresses (`P[k[i]]`, `P[n - 1 - i]`, `P[i * 7919 % n] = v` and so on) work too. Reads go through the GPU's TMU, 16 at a time; writes go one word per element by DMA (slow, so the CPU is chosen unless the loop computes a lot). If P is a pointer, give the range with `map(to: P[0:n])` (`map(tofrom: P[0:n])` if it is written) (so the ARM cache for that range is written out before and after handing it to the GPU; in OpenMP, too, ranges handed to the GPU are given with map).
  - Arithmetic: float + - * / and unary -, `sqrtf`, `fabsf`, `fminf`, `fmaxf`; int and unsigned + - * / % & | ^ ~ << >>; int ↔ float; comparisons; `!`, `&&`, `||`; `?:`. Float / and `sqrtf` take the SFU's approximations (of 1/x and 1/√x) and correct them with Newton's method and the remainder; on the board, / is within 2 ulp and `sqrtf` within 1 ulp (dividing by 0 gives NaN; C gives inf). Int * is three 24-bit multiplications, and / and % estimate the quotient in float and then correct it with integers, giving the same answers as C (16.8 million divisions compared with the CPU on the board, all identical).
  - `reduction` (+ * min max & | ^; * for float only, & | ^ for int only) and `private`.
  - Conversions between int/unsigned and float round as in C (the QPU's conversion instruction truncates towards 0, so values are rounded while still integers and then converted; for the loop variable, the runtime checks that it is below 2^24 and converts it directly).
  - Writes to scattered addresses are done with one DMA when the 16 addresses go up 4 bytes at a time in a row.
  - Still run on the CPU: calls to other functions, `switch`, `firstprivate`, `collapse` of 3 or more levels.
- A remainder not divisible by 16 is handled by the CPU.
- If an array that is only read and an array that is written (`map` ranges) overlap, it runs on the CPU (the GPU's read cache does not see writes made during the same run).
- How it chooses: with fewer than 8192 iterations, or fewer than 2 operations per array read or write, the CPU (as the table below shows, GPU time is determined by memory speed). If the body contains a loop, it is assumed to compute a lot.
- Environment variables: `OMP_TARGET_OFFLOAD=DISABLED` (always the CPU), `MANDATORY` (always the GPU if the form matches; otherwise the program stops), `MONOCS_OMP_REPORT=1` (reports to standard error where it ran and, for the CPU, why).

| 2^20 floats (1 read, 1 write) | GPU | CPU, 3 cores | Chosen automatically |
|---|---|---|---|
| `x * 2 + 1` (2 operations) | about 6 ms | 5.7 ms | CPU |
| A cubic polynomial (7 operations) | 6.1 ms | 11.6 ms | GPU |
| Two polynomials (28 operations) | 6.2 ms | 42.3 ms | GPU |

GPU memory speed (real board, 2^22 floats): read only 1.8 GB/s, write only 0.66 GB/s, 1 read and 1 write 1.3 GB/s. The compiler reads read-only arrays through the TMU, requesting the next 16 values in advance. Write-only arrays are collected in the VPM, 2–4 blocks at a time, and written out with one DMA, without waiting for the write-out to finish until the next write (before this improvement on 2026-12-04, reads and writes each waited for a 16-value DMA every time, and every example took 17–19 ms on the GPU).

The Mandelbrot set written in C (`samples/omp_mandel.c`; 640×480, at most 256 iterations, `collapse(2)`) takes 23.6 ms on the GPU and 338 ms on 3 CPU cores (14.3 times), about the same as `samples/qpu_mandel.c` written in assembly (23 ms). The compiler does the following:
- If the same calculation (+ - * of variables and constants) appears twice or more in the loop, it is computed once and reused (for example, `zx * zx` from the loop condition is reused in the body).
- Instructions are reordered, and add-side and mul-side operations are combined into one instruction. For that, registers read together nearby are placed in different regfiles, A and B.
- The 3 instructions after the loop's backward branch (which always run, before the branch takes effect) are filled with copies of the first instructions of the loop.

The GPU's floats do not round correctly (about 1 ulp per operation; measured on the board). Adding target is a marker meaning "a slightly different answer is acceptable". The tests are in `tools/test/openmp/target.c` (on the board, `./target gpu`; speed with `./target bench`). How it works: `cc/qpu_*.c` (turns the loop body into QPU assembly and assembles it into machine code at compile time) and `__monocs_omp_target` in `os/libc/omp_target.c`.

## Usage (writing assembly)

```c
#include <monocs_qpu.h>          // run -lqpu prog.c, cc -lqpu …

int n = qpu_open();              // power on; the number of QPUs (12); -1 if unusable (another program is using it, QEMU, …)
QpuProgram *p = qpu_assemble(src);         // assemble; NULL and qpu_error() ("line 3: ...") on failure
float *buf = qpu_alloc(16 * sizeof(float));   // memory shared with the GPU
uint32_t unif[2] = { qpu_bus(buf), qpu_float(1.5f) };   // uniforms: values the QPU reads in order from unif
qpu_execute(p, 1, unif, 2, 1000);          // run on 1 QPU and wait until it finishes (up to 1000 ms)
qpu_close();
```

- `qpu_execute(p, nqpu, uniforms, nunif, timeout_ms)` runs the same program on nqpu QPUs. QPU number q reads nunif values starting at `uniforms[q * nunif]`.
- Put addresses for the GPU into uniforms with `qpu_bus(pointer)`, and float values with `qpu_float(f)`.
- Memory from `qpu_alloc` is synchronized with the ARM cache before and after `qpu_execute`. Ordinary `malloc` memory cannot be passed to the GPU.
- Only one program can use it at a time. When the program ends (also by Ctrl-C), the power is turned off, and QPUs still running are stopped.
- Assembly can also be read from a file: `qpu_assemble_file("prog.qasm")`.

## Writing the assembly

One instruction per line. Everything after `#` or `//` is a comment, and `NAME:` is a label. The sections below cover what you need; a complete list of the syntax is at the top of `/usr/lib/qpu/monocs_qpu.h` (its comments are in Japanese).

```
mov ra0, unif                  # read one uniform
mov r1, elem_num               # element number 0..15
itof r1, r1                    # integer → float
fmul r0, r1, ra3 ; mov rb2, 1  # add side and mul side separated by ; (two in one instruction)
fsub.setf -, r2, 4.0           # discard the result, update only the flags (Z, N, C)
fadd.ifn ra9, r0, ra8          # write only the elements whose N flag is set
ldi r2, 0x80904000             # a 32-bit value (when it does not fit a small immediate)
sub.setf ra12, ra12, 1
brr.anynz -, loop              # go to loop if any element is non-zero (the next 3 instructions always run)
nop
nop
nop
nop ; thrend                   # end (followed by 2 nops)
nop
nop
```

- **Registers**: the accumulators `r0`–`r5` (r4 is read only, holding SFU and TMU results) and the regfiles `ra0`–`ra31` and `rb0`–`rb31`. Each QPU has its own.
- **Rules for one instruction**: at most one regfile read from A (ra) and one from B (rb) (the same one can be read any number of times). Small immediates use the B slot. ra and rb written by the previous instruction cannot be read by the very next one. The assembler reports both as errors.
- **Small immediates**: integers -16..15; floats 1.0, 2.0, 4.0 … 128.0 and 1/256 … 0.5. For float operations, write them with a decimal point, as in `1.0` (`1` is the bits of the integer 1). Anything else needs `ldi`.
- **Conditions**: `.ifz .ifnz .ifn .ifnn .ifc .ifnc`. Branch conditions over all 16 elements: `.allz .anyz .allnz .anynz .alln .anyn .allnn .anynn .allc .anyc .allnc .anync`.
- **Memory reads and writes** go through the VPM (12 KB of memory inside the GPU) and DMA. The steps are fixed, so the quickest way is to copy `samples/qpu_vec.c`.
  - Reading: write the DMA read setup to `vr_setup` and the address to `vr_addr`, and read `vr_wait` to wait. Then write the VPM read setup to `vr_setup` and (after 3 or more instructions) read `vpm`.
  - Writing: write the VPM write setup to `vw_setup` and write to `vpm`. Then write the DMA write-out setup to `vw_setup` and the address to `vw_addr`, and read `vw_wait` to wait.
  - Give each QPU its own VPM rows (use `qpu_num` as the row number).
- **SFU** (1/x, 1/√x, 2^x, log2): write to `sfu_recip` and the like, and the result appears in `r4` two instructions later.
- **Rotation**: the mul-side result can be rotated, as in `v8min r1, r0, r0 ; rot 3` (element 0 goes to element 3; `rot r5` rotates by the value of element 0 of r5). The mul inputs must be r0–r3. DMA takes the address only from element 0, so this is used to write to a different address per element.
- **Integer multiplication** `mul24` gives the low 32 bits of the product of the low 24 bits of each operand. Shifts look only at the low 5 bits (`shl r1, r1, -16` shifts by 16). Both were checked on the board.

The detailed instruction formats are in Broadcom's "VideoCore IV 3D Architecture Reference Guide" (VideoCoreIV-AG100-R, 2013).

## How it works

- The power is turned on with mailbox tag 0x30012 (based on mailbox.c in hello_fft from raspberrypi/userland; it is not in the firmware's official list).
- Programs are run directly through the V3D registers (0x3FC00000): requests for each QPU go into SRQUL, SRQUA and SRQPC, and the "finished count" in SRQCS is waited on (the same steps as gpu_fft_base_exec_direct in hello_fft). The OS functions are `monocs_qpu_open`, `close` and `execute` (os/board/rpi3/qpu.c).
- Memory is the ARM's RAM as it is. Addresses seen by the GPU are an alias that bypasses the cache (physical address | 0xC0000000).
- The assembler (`lib/qpu/qpu_asm.c` and `qpu_asm_opnd.c`) is C that runs inside Monocs, and can be tested on Linux too (`sh tools/qpu/test.sh`).
- Checks are `samples/qpu_vec.c`, `qpu_mandel.c` and the OpenMP target tests (`tools/test/openmp/target.c`) (the shell command `qputest` was removed on 2026-12-15).
