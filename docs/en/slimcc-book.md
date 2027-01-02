# The slimcc book: what we learned building a C compiler

[日本語](../slimcc-book.md) | English

This is what we learned while building Monocs's C compiler, slimcc-a64 (`cc/`), and bringing its speed close to GCC's, arranged by theme.
It is the first thing to read if you are going to change the compiler (including us, coming back to it after a while).

This English version is a translation of the Japanese document, which is the original. The dated records, and the comments in the source,
are in Japanese only.

- What is here: **how it works now, why it is that way, measured numbers, and what we gave up on**. The detailed records in date order are separate.
  - `docs/slimcc-codegen.md` (speed of the generated code): this book points to its sections as "record 12".
  - `docs/slimcc-compile-speed.md` (time taken to compile): pointed to as "compile-time record 5".
  - `docs/slimcc-history.md` (the history from the beginning, moved out of CLAUDE.md).
- Unless noted, numbers are from the real board (Raspberry Pi Zero 2 W, Cortex-A53, 1000 MHz). They were measured on the day each
  improvement went in, so today's values can differ.
- Checked against the source at `ca035bc`, 2026-12-29. Later changes (up to `5280bc0`, 2027-01-01) were updated only where something changed.

Contents:

1. [The whole flow](#1-the-whole-flow)
2. [The intermediate representation, and the rules to keep](#2-the-intermediate-representation-and-the-rules-to-keep)
3. [The optimizations](#3-the-optimizations)
4. [Register allocation and scheduling](#4-register-allocation-and-scheduling)
5. [Quirks of the Cortex-A53](#5-quirks-of-the-cortex-a53)
6. [What we tried and dropped](#6-what-we-tried-and-dropped)
7. [What the bugs taught us](#7-what-the-bugs-taught-us)
8. [How to measure and how to verify](#8-how-to-measure-and-how-to-verify)
9. [Remaining weak points and next candidates](#9-remaining-weak-points-and-next-candidates)

---

## 1. The whole flow

### 1.1 Where it came from and what it aims for

The starting point was slimcc, a C compiler for x86-64 only (MIT license; `cc/UPSTREAM.md`). The front half (lexer, preprocessor, parser, types)
is used almost as is; the back half (intermediate representation, code generation, assembler, linker) was newly written for AArch64.

What we care about:

- **There are two kinds of speed**: the speed of the generated code, and the speed of compiling. Monocs runs programs from source, so the user
  sees both. We do not make one much worse for the sake of the other.
- **Self-hosting.** On Monocs itself we rebuild the compiler, the OS and the C library, and the result must match the one built on Linux byte for
  byte. When the generated code gets better, the compiler itself gets faster too.
- **No outside tools.** Inside Monocs, the assembler and the linker are our own as well.

### 1.2 From one file to a running program

```
C source
  │ lexer            tokenize.c, tok_*.c      characters → tokens
  │ preprocessor     preprocess.c, pp_*.c     #include, macros
  │ parser, types    parse*.c, type*.c        tokens → syntax tree (Node) and variables (Obj)
  │ IR               ir_*.c                   per function: SSA instructions and blocks → optimize → allocate registers
  │ scheduling       sched_*.c                fit the Cortex-A53
  │ assembler        asm_*.c                  instruction records → machine code
  ▼
.o (asm_elf.c), or a result in memory (AsmObj)
  │ linking          memlink*.c (apps, in memory), ld*.c (the kernel; slimld)
  ▼
it runs
```

| Part | Files | Lines, roughly |
|---|---|---|
| Lexer, preprocessor, parser, types | tok\*, pp\_\*, parse\*, type\* | 12,600 |
| Intermediate representation (including optimization and AArch64 output) | ir_\*.c | 17,300 |
| The old code generator (functions the IR cannot handle) | codegen.c, gen_\*.c | 5,200 |
| Built-in assembler | asm_\*.c | 4,600 |
| Instruction scheduling | sched_\*.c | 1,000 |
| Linkers | ld\*.c, memlink\*.c | 2,000 |
| OpenMP and the GPU | omp\*.c, qpu_\*.c | 4,500 |

The most accurate guide to what is in which file is **the list at the top of each `cc/*_int.h`** (ir_int.h, gen_int.h, asm_int.h, parse_int.h
and so on). The parts for AArch64 are in `cc/a64/`, the parts shared by every CPU directly in `cc/` (`tools/test/board_check.sh` watches the
border). To find a function: `grep -n "^[a-zA-Z].*function_name(" cc/*.c cc/a64/*.c`.

### 1.3 Design points worth knowing

- **Functions are emitted as they are read.** As soon as a function has been read, it is turned into the makings of machine code and its syntax
  tree is thrown away. This is fast and uses little memory, but **nothing is known about what has not been read yet**: whether a static function
  has only one call site, or where a global variable defined later will be placed. Much of what still separates us from GCC comes from this
  (chapter 9).
- **There are two code generators.** Normally the IR (`ir_gen_fn`) is used. Only functions it cannot handle go to the old generator, which works
  directly from the syntax tree (`gen_fn_code`). Today those are: functions using long double, functions that receive `...`, functions that call
  setjmp, functions with variable-length arrays (VLAs), some inline assembly, and **everything when `-g` is given**. Set the environment variable
  `SLIMCC_IR_WHY=1` to see the reasons.
- **It can give up halfway.** If something unsupported turns up while building the IR, `ir_unsupported()` bails out and the old generator starts
  over. When in doubt you can refuse, so new optimizations can be added safely.
- **A path that skips text ("fragments").** At first we wrote assembly text and the built-in assembler read it back. Now instruction records
  (IrRec) are turned into machine code directly (asm_frag.c), which made compiling about 10% faster. The text path remains for `-S` and the like,
  and `tools/slimcc/cmp_o.sh` checks that **the two paths give the same result**.
- **It pretends to be GCC.** For Monocs, `__GNUC__` claims 4.2.1 (picolibc's headers need it). `__atomic_*` and some `__builtin_*` are
  provided as macros (`cc/platform/monocs.c`).
- **State is per core.** On Monocs three cores compile at the same time, so writable static variables are marked `TLS`.

### 1.4 Switches

Use these to narrow down a bug. They alone tell you half of which pass is at fault.

| Option | Turns off |
|---|---|
| `-fno-slimcc-ir` | The whole IR (only the old generator is used) |
| `-fno-schedule-insns2` | Scheduling (including the one before allocation, and moving work ahead of an if) |
| `-fno-unroll-loops` | Loop unrolling, including full unrolling, and the copies of switch dispatch |
| `-fno-tree-vectorize` | Vectorization (and merging of byte loads and stores) |
| `-fno-strict-aliasing` | Deciding "these do not overlap" from the types |
| `-fno-slimcc-direct` | The fragment path (goes through text instead) |

With `-fopt-info-all` the compiler prints, line by line, which loops were vectorized or unrolled and which functions were inlined, and why the others
were not (ir_report.c).

---

## 2. The intermediate representation, and the rules to keep

### 2.1 Its shape

For each function we build a list of basic blocks and SSA instructions (`cc/ir_inst.h`). In SSA each value is made exactly once; where control
flow joins, an `IR_PHI` picks the value according to where we came from.

It is built with the method of Braun et al., directly while walking the syntax tree. When a variable is read (`ir_read_var`) and the block has no
value for it, we ask the predecessors. A block whose predecessors are not all known yet is "unsealed" (sealed is false), and its phis are filled
in later. **This machinery can also be used afterwards**: when a block is copied in the middle of optimization (ir_fsm.c), the same `ir_read_var`
reconnects the values.

### 2.2 The path of one function

`ir_gen_fn_body` and `ir_optimize` in `cc/ir_gen.c`. The order has its reasons, so take care when moving things.

1. **Build**: statements and expressions to instructions. Inlining, loop unrolling, full unrolling, vectorization, the shape of switches and small
   memcpy calls are decided here.
2. **Repeat (up to 3 times)**: simplify → remove branches that always go the same way → merge identical computations → delete unused instructions
   → division by constants. We stop when the fingerprint of the IR (`ir_fingerprint`) is the same as the previous round's.
3. **Memory to values**: places in local structs and arrays whose address does not escape become SSA values (mem2reg).
4. **Loads and stores**: fold into addressing modes → drop repeated loads → merge identical computations again → merge byte accesses → form
   multiply-adds.
5. **Loops and branches**: skip the switch of state machines → rotate loops whose condition reads memory → move out of loops → ccmp → csel →
   loads at joins.
6. **Fit the registers**: move floating-point work ahead of ifs → mark where 32 bits are enough → shifted operands → leave SSA → schedule before
   allocation → mark compares fused with branches.
7. **Allocate**: live ranges → linear scan → redo if needed → placement of copies.
8. **Emit**: instruction records → scheduling inside loops → machine code.

### 2.3 How values are held

**Integers always live in 64-bit registers, extended according to their C type**: sign-extended if signed, zero-extended if unsigned. Then compares,
divisions and shifts can be done correctly with 64-bit instructions.

Left alone, though, every int computation would need an instruction to extend it again. So marks are added afterwards:

| Mark | Meaning |
|---|---|
| `wform` | Compute with a w-register instruction (the result is zero-extended) |
| `nsw` | No signed overflow (undefined in C), so the result is still a properly sign-extended 32-bit value |
| `low32` | Every user reads only the low 32 bits. No need to extend (**the upper bits are garbage**) |
| `w32` | This instruction may read its inputs as w registers |

These four are also where the most bugs came from (chapter 7).

### 2.4 Rules that break things when ignored

A checklist for adding a pass or changing the order. Each one was settled after it had hurt us once.

1. **Phis stand at the head of the block.** Put nothing between them (walkers stop at the first instruction that is not a phi).
2. **Decide a property before any pass that replaces inputs, and store it in the instruction.** `w32` used to be re-derived at emission; a pass in
   between had swapped the inputs, and the answer was wrong.
3. **Do not trust the upper 32 bits of a `low32` value.** When removing an extension, check that the users still compute in 32-bit form.
4. **Use flags immediately.** Put nothing that changes the flags between a compare (cmp) and the branch or csel using it. When moving a compare,
   move the whole ccmp chain from its head.
5. **Never delete, move, merge or change the width of `volatile` and atomic accesses.** Peripheral registers depend on it.
6. **Do not add loads or stores that would not have happened.** A load hoisted out of a condition may hit an unreadable address. Turning a
   conditional store into "write the old value back" can erase another thread's write.
7. **Floating-point work does not cross function calls or inline assembly.** The rounding mode can change there (fesetround). Nor do we compute
   on paths that would not have run (the exception flags would change).
8. **Types alone may decide "no overlap" only when dropping a repeated load.** When moving a store ahead of a load, check the addresses as well
   (`ir_may_clobber`), because reusing a place with another type after its last read is correct C.
9. **Loads and stores with a folded address do not have a local-address instruction (LADDR)** (`fp_base`). A pass that decides "this function does
   not use the stack" must look at both.
10. **When adding a block, count it in every loop that contains it.** We forgot the outer loop once, and a computation was moved ahead of its
    inputs.
11. **If you reorder blocks after the layout is decided, fix the boundary (`ir_nmain`) too.** The same block was emitted twice.
12. **In the kernel (os/), do not create unaligned accesses.** Before the MMU is on they fault. Vectorization and byte merging are off there.

---

## 3. The optimizations

"Effect" is the number for a program where the changed spot is hot. Other programs usually do not change.

### 3.1 What helped most overall

| What | Why it helps | Effect | Record |
|---|---|---|---|
| Rewriting around an IR (SSA) | Values stay in registers while computing | nbody 1,328 → 560 ms (Pi 5) | — |
| Using x0–x7 for values even in functions that make calls | No copies for arguments and return values | 10% fewer instructions, the compiler itself 3–4% faster | 12 |
| Inlining small functions | Calls and saves go away, constants fold inside | 10–20% on number parsing and base64 | 34, 55 |
| Structs as separate values (SROA, mem2reg) | Copies to memory go away | Ray tracing 124 → 43M cycles | 5.3, 31 |
| Telling overlaps apart by type and member | Fewer reloads after a store | Helped Quake | 51 |
| Reaching globals directly, not through the GOT | One load of an address goes away | DOOM 471 → 528 fps (this step alone, on top of the others) | 49 |
| Merging values joined by copies and allocating again | No shuffling to and from the stack in big interpreter loops | Stack accesses in SQLite's main function 3,520 → 1,049 | 55 |

Lesson: **removing needless copies, extensions and reloads helps every program more than flashy transformations do.**

### 3.2 How large a function to inline

Decided by the number of instructions after the function has been turned into IR and optimized (`cc/ir_call.c`, `cc/ir_inline.h`).

| Case | Limit |
|---|---|
| Normal | 12 |
| Static function given a constant argument | 24 |
| Called from inside a loop, and itself has no calls and no loops | 40 |
| Called from inside a loop, static, has a loop: the first call site only | 80 |
| `always_inline` | 150 |

Raising the limit across the board was tried three times and reverted three times (chapter 6). **The answer was to separate the cases and raise it
only where we know the body will shrink.** Functions with inline assembly are inlined if they are static and at most two instructions long (this
made the kernel's locks faster; record 47).

### 3.3 Integer computation

- **Division and remainder by a constant** (ir_div.c): multiply by the reciprocal and shift. `(x / 10) / 10` becomes `x / 100`. A pointer
  difference is known to divide evenly, so it gets a shorter form still.
- **Multiplication by a constant**: 3, 5, 24 and so on become shifted additions. For `n % 10` it is the reverse: keeping the constant in a register
  and using one msub is faster.
- **Fusing into one instruction**: shifted operands (`add x, a, b, lsl #3`), rotates (ror), multiply-adds (madd, msub, umaddl), bit extraction (ubfx,
  sbfiz), inverted operands (bic, orn, eon), logical immediates.
- **Range checks**: `x >= A && x <= B` is one subtraction and one unsigned compare.
- **Byte accesses** (ir_bytes.c): `b[0] << 24 | b[1] << 16 | …` becomes ldr and rev. Common in cryptography and networking code.

### 3.4 Branches

- **csel** (ir_ifcvt.c): a small if becomes a selection without a branch. A loop with unpredictable branches went from 396 to 186 ms. With
  predictable branches it costs a little.
- **ccmp**: `a && b` becomes a single branch.
- **tbz, tbnz**: branches on one bit. They reach only ±32 KB, so in large functions they are rewritten to jump over a b (`ir_relax_tbz`).
- **subs**: `while (n--)` and `c = a - b; if (c < 0)` branch on the flags of the subtraction.
- **`a ? (x = v, 1) : 0` inside a condition** becomes branches directly, without making a 1 or 0. Lua's function calls went from 370 to 165M cycles.
  Making a value and joining also joined old values of unrelated variables, and dozens of unused values were carried around.
- **Paths that never return (failed asserts, abort) go to the end of the function** (ir_layout.c).

### 3.5 switch

The shape is chosen from the case values (ir_switch.c; tried from the top):

1. Up to 3 targets, a span up to 64, at least 4 values → a bit table (`(constant >> x) & 1`)
2. At least 6 values, a span up to 3 times the number of values → a jump table
3. Otherwise → binary search (or compares from the top if there are few)

**State machines** (ir_fsm.c): in `for (…) switch (state)`, where the next state is known we jump straight to the next case without going through the
switch. This was 60% of the gap in CoreMark (one call of the function, 174k → 55–74k cycles).

**Interpreter loops** (ir_dispatch.c): in `for (;;) switch (*pc++)`, each branch back to the jump table is replaced by a copy of the code that fetches
the next value and jumps through the table. On the device a small interpreter loop is 11% faster and SQLite 3.3%. Only the output is copied, after
register allocation, so the flow of values does not change (record 56).

### 3.6 Loops

- **Moving out** (ir_licm.c): per loop, up to 12 integer computations, 6 floating-point loads and 4 floating-point computations. **Without limits the
  registers run out and it gets slower.** Nothing is moved out of a loop containing calls.
- **Condition at the bottom** (rotation): one branch per iteration. When the condition reads memory (`while (*p)`), this is done not while building
  but later, on the SSA after repeated loads have been dropped (ir_rotate.c). Merely changing the order turned a loss into a gain.
- **Two iterations at a time**, and **small loops of up to 8 iterations are unrolled completely** (ir_unroll_full.c): the 3×3 loop in the game of life went
  from 225 to 48M cycles. The big part is that conditions and subscripts become constants and vanish.
- **Stepping addresses by addition** (ir_strength.c): the multiplication in `a[i * n + j]` becomes an addition per iteration.
- **Fill and copy loops become memset and memcpy** (ir_idiom.c).
- **Overlapping the wait for division**: `while (v) { v % 10; v /= 10; }` is done two at a time, with the divisions started side by side
  (1,349 → 979M cycles).

### 3.7 Loads and stores

- **Dropping repeated loads** (ir_loadelim.c): each block keeps a table of "contents we know". It survives loops that only read.
- **Moving loads at a join forward** (ir_loadpre.c): if the target of a selected address has already been read, do not read it again. Helped the heap.
- **Keeping `*p += x` in a register during a loop** (`ir_promote` in ir_licm.c): only single-block loops that are sure to run once.
- **Small memcpy, memset and memcmp become instructions** (ir_libc.c): up to 32 bytes, as loads and stores. `memcpy(&v, p, 4)` is the correct way to
  read an unaligned address, and it is common.
- **Not building `*p = (T){…}` on the stack first** (ir_literal.c): the compiler's own token creation was exactly this.

### 3.8 Floating point

- **Dropping the check around sqrt**: in C, sqrt of a negative number sets errno, so a check and a call are needed. For a sum of squares, or inside
  `if (q > 0)`, we drop them. Once the write to errno is gone, loads can be moved out of the loop as well.
- **Merging identical computations**: the answer does not change as long as no call that could change the rounding mode lies in between.
- **Multiply-add (fmadd) comes late**: formed early, the same multiplication hides inside it and is computed twice. It is formed only under the GNU
  dialects (the default), as GCC does; the last digit can change.
- **float computations that merely pass through double** stay in float only in forms where the answer is provably the same (`f * 0.5` and the like;
  common in games).
- **Division by a power of two becomes multiplication by the reciprocal.** A division takes 13–22 cycles each.

### 3.9 Vectorization

The innermost counting loop is computed with NEON instructions, 16 bytes at a time, two vectors side by side (ir_vec\*.c; record 35). A plan is made
from the syntax tree, and if the loop can be handled, a vector loop is placed **in front of the existing loop**. Short runs, overlapping arrays and
the remainder are simply left to the existing loop.

| Cycles per element | Before | After | GCC -O3 |
|---|---|---|---|
| `y += a * x` in float | 11.5 | 2.3 | 3.8 |
| Average of u8 | 6.0 | 0.51 | 0.57 |
| Sum of int | 3.5 | 0.8 | 1.3 |
| Matrix multiplication (i, j, k order, 64×64) | 7.9 | 1.8 | 5.3 |

- It can beat GCC because **two vectors side by side** fill the A53's long waits (4 and 8 cycles).
- Floating-point sums are not vectorized, since the order of addition changes the answer. But placed along the outer loop, each element's order stays
  the same, so it can be done (ir_vec_nest.c; this is why matrix multiplication is fast).
- The lane width is chosen as narrow as possible by estimating the range of the values (ir_vec_range.c).

---

## 4. Register allocation and scheduling

### 4.1 The registers available

| Registers | Use |
|---|---|
| x0–x7 | Arguments and return values. Also values not live across calls, in functions with no instruction that uses x0–x7 as scratch |
| x9–x15 | Values not live across calls |
| x19–x28 | Values live across calls (others too). Saved on entry if used |
| x8, x16, x17 | Scratch (returning large structs, moving spilled values, breaking copy cycles) |
| v0–v7, v16–v29 | Floating-point values (not live across calls) |
| v8–v15 | Floating-point values live across calls (only the low 64 bits; no vectors) |
| v30, v31 | Scratch |

At most 25 for integers and 29 for floating point.

**One instruction can slow down a whole function**: inline assembly and atomic operations use x0–x7 as scratch, so those can no longer hold values
anywhere in that function. Just turning `__builtin_clz` from an inline-assembly macro into an IR instruction made the code that builds pictures for
the terminal 14% faster (record 52).

### 4.2 Linear scan

Live ranges (where a value is alive, including holes) are visited in order of their start, handing out free registers (ir_live.c, ir_regalloc.c).
It compiles fast, and when things go well the result is close to GCC's. What we added to make it better:

- **Hints**: both ends of a copy, arguments and return values try the same register first. When it works, the copy disappears.
- **Spill the value with the smallest "weight ÷ length of life"**. The weight is the number of uses, **times 8 per loop level**. It used to be "the value
  that lives furthest", and important values used throughout the function were spilled first. When the depth was ignored, the address in the
  innermost loop was spilled.
- **Constants and addresses of globals are rebuilt instead of spilled.**
- **Avoid registers that have just become free** (`IR_REUSE_GAP`): reusing them right away ties the hands of the scheduler afterwards.
- **A second try** (ir_coalesce.c): only in functions that spilled, values joined by copies that do not overlap are merged into one, and allocation
  is run again. The result is taken only if the estimate improved. Functions with enough registers do not change.

We do not split live ranges in the middle. That is why we cannot do what GCC does, "do not save registers on the path that returns early" (chapter 6).

### 4.3 Leaving SSA

Turning phis into copies (ir_outssa.c) is an important spot that determines how many instructions one loop iteration takes.

- The copies are arranged as if they happened "at the same time". Cycles (swapping a and b) are broken with a temporary.
- If the predecessor ends in a branch, a block is added on the edge. Left like that, a loop has two branches on the way back, so after allocation the
  copies are moved ahead of the branch (`ir_hoist_edge_copies`) or the block is placed right before the loop head (`ir_place_edge_copies`).
- For `p = p->next`, the next address is loaded into the same register. Waiting for a single copy slows down the whole chain of loads.

### 4.4 Scheduling

The A53 executes only in program order, so **filling the waits with other work is the compiler's job**. We do it twice.

| | Before allocation (ir_presched.c) | After allocation (sched_\*.c) |
|---|---|---|
| Works on | IR values | Lines of emitted instructions |
| Constrained by | Dependences between values, and overlapping addresses, only | Reuse of registers as well |
| Applied to | Blocks with a lot of floating point, integer loops of 16 or more instructions | Blocks inside loops |
| Watch out for | Not keeping too many values alive (17 floating point, 14 integer) | At most 64 instructions at a time |

Both **emit the original order if the same model does not say it got faster**. Adding the one before allocation took the FFT from 121 to 76M cycles
(together with other changes of the same day).

There are also moves across block boundaries: joining blocks that follow in a straight line (`ir_merge_blocks`), and moving floating-point work that
is sure to run after an if ahead of it (`ir_hoist_joins`). Ray tracing did not get faster by removing instructions; it passed GCC only once
**the four hit tests could start overlapped**.

---

## 5. Quirks of the Cortex-A53

ARM does not publish detailed tables for the A53. The values here were measured on the board with `tools/perf/a53lat.c`.

### 5.1 Latency (cycles)

| Instruction | Until the result can be used |
|---|---|
| Ordinary operations | 1 |
| Load (into an integer register) | 2 |
| Load (into a floating-point register), ldp | 3 |
| Multiply w, x, upper 64 bits (umulh) | 2, 3, 5 |
| Divide w, x | about 11, about 19 (3 for small values) |
| Floating-point add, multiply | 4 |
| Floating-point multiply-add | 8 (the addend may arrive 4 cycles late) |
| Floating-point divide, square root (float, double) | 13, 22 |

### 5.2 What can issue together

- Up to 2 instructions per cycle, but only one load or store.
- **ldp takes the same 2 cycles as two ldrs**, and cannot issue alongside a computation. Merging gains nothing.
- **stp takes 1 cycle, the same as one str.** Merging stores pays off.
- Two floating-point adds or multiplies at once, but only one multiply-add. Forming multiply-adds does not always make things faster.

### 5.3 Inputs needed one cycle early

**Load and store addresses**, inputs of shift and extend instructions, the shifted operand of an add, and the inputs of a multiply are needed one cycle
earlier than usual. Loading right after computing the address always waits one cycle. What follows from that:

- `i++; x = a[i];` loads from the address before the increment as `[p, #4]`, and increments afterwards (qsort 801 → 719M cycles).
- For an int subscript, extending while loading, `ldrb w, [x, w, sxtw]`, is 2 cycles faster than extending first.
- Building the address ahead of time and keeping it in a register beats building it at each load.

### 5.4 Do not trust speed on the Pi 5

The Pi 5 we develop on (Cortex-A76) reorders instructions by itself, so waits are hidden. Conversely, division of small values is fast on the A53, so
getting rid of divisions gains less there. **Counting instructions on the Pi 5 is fine; whether to keep a change is decided by cycles on the board.**
The results went opposite ways many times:

- Edit distance: 1.75 times GCC on the Pi 5, equal on the board.
- Mandelbrot: 19% fewer instructions on the Pi 5, no change on the board.
- The compiler's "walk the function fewer times" changes: faster on the Pi 5, slower on the board.

### 5.5 The luck of placement

- Branch-heavy code such as interpreter loops **changes by up to 27% with exactly the same instructions, just from the address it lands on** (measured in 16
  placements, shifted by 0 to 7 nops).
- The heads of small loops are aligned to 8 bytes (ir_emit_fn.c). Without it, some were 2–9% slower.
- One instruction fewer earlier on can make an unrelated loop look slower. Do not conclude "it got slower" from a single placement.

### 5.6 Memory

- A load from a random address takes about 155 cycles. Sequential addresses are prefetched, though, so in the compiler itself the actual wait per L2
  miss was about 60 cycles.
- An instruction cache miss costs about 13 cycles.
- The prefetch instruction (prfm) had no effect or was slower everywhere we tried it. Often the limit is bandwidth, not latency.

---

## 6. What we tried and dropped

This chapter is here so that we do not repeat ourselves. "Why it did not work" is material for the next decision.

### 6.1 Generated code

| What we tried | Result | Why |
|---|---|---|
| Raising the inlining limit across the board (20–60) | The compiler in the kernel 3% and jq 7% faster, but compiling 5–12% slower | The compiler's own code grows 7–15%, and so does the work. Raised case by case instead |
| Rotating loops whose condition reads memory, while building | 0.8% more instructions, 1.5–2% slower | The same load in the body can no longer be dropped. It went in later, as a pass on the SSA |
| Folding addresses of thread-local variables into the loads and stores | 0.6–1% slower | It loads through an address made just before, and waits a cycle |
| Post-indexed addresses (`ldr x, [p], #8`) | Only 4 places could use it | The address before and after the step end up in different registers |
| Two ldrs into an ldp | No faster | On the A53 it is the same 2 cycles, and nothing can issue alongside |
| Reloading a spilled value once per block and reusing it | Only 7,492 → 7,465 places | Few spilled values are used twice in the same block |
| Not saving registers on the early-return path (shrink-wrapping) | Not built | To work it needs an allocator that splits live ranges. GCC gains 1.8% from it |
| Prefetching linked lists, reordering their loads | Same or slower | Already near the limit of the memory |
| Aligning the head of every loop | Some faster, some slower | Only small loops are aligned, to 8 bytes |
| Not using registers that need saving in leaf functions | Array sum 20.6 → 28.4 ms | Not investigated (2026-11-15; now that x0–x7 can hold values, it might differ) |

### 6.2 Compile speed

| What we tried | Result | Why |
|---|---|---|
| Keeping lists of uses to avoid walking the function again | Faster on the Pi 5, 1% slower on the board | The same instructions get touched anyway. On the A53 the amount of computation counts |
| A separate array of just the fields allocation needs | No change | The gain had already been taken when the fields were reordered (below) |
| Placing hot functions together | 1% at best | Sorting by use is 1.4% slower (functions used together drift apart) |
| Shrinking a token from 80 to 64 bytes | About 2% expected | Estimated by making it fatter and measuring. Not worth the work |
| Counting newlines, or hashing, 8 bytes at a time | No change or slower | Tokens and names are mostly shorter than 8 bytes |
| Sharing one file among 3 cores | 30% faster, but only for one big file (sqlite3.c 6.4 → 4.4 s). Built, then removed | Programs with many files were already shared out file by file. Not worth about 1,000 lines of complexity and the extra memory (compile-time records 11–13) |

From these results we passed on the big plan of rebuilding the IR as arrays and indices. What **did go in and help**: **ordering the fields of the
instruction struct by how often they are read, and aligning it to cache lines** (-4 to -8%); **not looking at the same character twice** in the lexer
(-19% on a small program); and not reading a helper header that was not needed (it was 90% of compiling an empty file).

**A trick for estimating**: before building something, deliberately make things worse and measure. How much slower fatter tokens are tells you what
thinner ones would gain. How much slower GCC gets when you switch off one of its optimizations tells you the most you could gain by building the same.

### 6.3 Switching to another compiler

We looked into it on 2026-11-21 and decided to keep growing slimcc (record 7).

- GCC, Clang: written in C++, which slimcc cannot compile, so self-hosting would be lost. They assume separate processes, and need far more memory and
  time.
- TinyCC: compiles fast, but hardly optimizes.
- QBE: its goal is "70% of GCC and LLVM", which looked no different from slimcc at the time.
- MIR (c2m): the design fits, but it stops at C11. It cannot compile the kernel or SQLite.

---

## 7. What the bugs taught us

### 7.1 Cases of wrong code

With most of these there was no error, only a wrong answer. "Published" means it was in a published version.

| What happened | Cause | How it was found |
|---|---|---|
| `(a \| (long)b << 32) != 0` compared only the low 32 bits (published) | Whether 32 bits were enough was re-derived after the inputs had been replaced | A random test (written for another feature) |
| In nested loops, another element of a struct array was read (published) | An added block was not counted in the outer loop, and a computation moved ahead of its input | A random test |
| `s->next->arr[1]` used a stale value (published) | An intermediate load carried the tag of the last member | While using Quake as a yardstick |
| A stale value after writing a union through another type (published) | "No overlap" was decided from the types alone | Same |
| A loop swapping two floating-point variables did not compile (published) | The temporary that breaks the cycle was not marked as floating point | While using Lua as a yardstick |
| `add w10, wzr, #1` became sp + 1 | In add with an immediate, register number 31 is sp, not zero | QuickJS |
| Multi-precision multiplication was wrong | An input was placed in a register the inline assembly said it clobbers | mbedTLS (TLS connections failed) |
| A 128-bit integer became 4 bytes | `__attribute__((mode(TI)))` was read and ignored | mbedTLS's self-test |
| The caller's stack was corrupted | The pass that drops the frame overlooked folded addresses | A test comparing with GCC (before publishing) |

### 7.2 What we decided from them

- **Never silently ignore what you do not know.** Because unknown attributes were thrown away, `always_inline`, `noinline` and `mode` had no effect for a
  long time.
- **Decide properties early and store them; later passes only believe them** (rule 2 in 2.4).
- **When you find one, look for the same shape elsewhere.** While fixing the bug about types and overlap, we found another.
- **Compiling itself is one of the harshest tests.** Checking that the second generation (slimcc built by slimcc) matches the third caught errors, several times,
  that random tests did not. After changing block order or the order of computation, run this before the full verification.
- **Large real programs are tests too.** SQLite, Lua, vim, QuickJS, mbedTLS and Quake each found something different. Those that come with an official
  test suite are especially useful.
- **Limits inside the compiler break as well**: a 13,709-character string, a function with 10,540 blocks, a 270,000-line file.
- **A failed allocation always ends as an "out of memory" error** (`slimcc_out_of_memory` in `cc/zone.c`). When growing a table that lives until the next
  compilation, change its size only after the allocation has succeeded. Item 17 of cc-test checks this (every allocation from some point on fails, or just one fails).
- **Output written to memory can be cut short too.** Use `text_open` and `text_close` in `gen_core.c` (without the check, incomplete machine code is returned as a success).
- **Freeing in the zone does nothing.** Take large things that are dropped after each function from outside the zone (`heap_calloc`, `heap_free`). Doing so for
  the large IR tables brought the peak memory for sqlite3.c from 272 to 218 MB (Pi 5).

### 7.3 How to chase a bug

1. Switch off the options in 1.4 one at a time to narrow down the pass.
2. In a large program, **mix .o files made by slimcc one by one into those made by GCC** to find the bad file. The calling convention is the same, so they mix.
3. Once you know the function, compare its `-S` with that of the compiler before the change.
4. Reduce it to a short example and put it in `cc/test-a64/gccmatch/`, **after confirming that the compiler before the fix fails it**.
5. If it happens only on Monocs, suspect that `__GNUC__` makes the code take a different path (slimcc on Linux does not define `__GNUC__`).

---

## 8. How to measure and how to verify

### 8.1 Finding what is slow

The surest way is to **have GCC's code and slimcc's code do the same work on the board, and compare function by function**. We wrap the output of GCC's `-S` in
C's `__asm__` and send that, so the kernel does not have to be replaced and GCC need not exist on Monocs.

| Tool (`tools/slimcc/`) | Use |
|---|---|
| `gccbench.sh FILE.c…` | Compare a one-file program between GCC and slimcc (16 of them in `bench/`) |
| `gccapp.py DIR NAME` | Compare a whole program in a folder (SQLite, jq). `--tag` puts before and after side by side |
| `gamebench.sh` | Compare the computation of DOOM and Quake (`GAME=quake`) by function |
| `vecbench/run.sh` | Array loops, in cycles per element |
| `appcount.sh`, `appbench.sh` | Instruction counts on the Pi 5; cycles on the board (`-p N` shifts the placement) |
| `devbench.sh` | Speed of the compiler inside the kernel |

For overall speed there are `tools/bench/run.py` (compared with the previous version) and `tools/bench/linux.py` (compared with Linux on the same board).

**Change the yardstick and the next weak point shows.** Even after we had drawn level on small benchmarks, each switch, CoreMark → DOOM → Quake → primes and Lua →
SQLite and jq, revealed a new gap of 1.1 to 1.6 times, and each time the fixes helped other programs too.

### 8.2 Rules for measuring

- **Also compare with GCC without vectorization** (`-fno-tree-vectorize`). It tells you whether the gap is vectorization or some other waste. We were
  convinced nbody's gap was vectorization, and were wrong.
- Measure before and after **alternately**, several times, and take the fastest run. Do not decide from one difference.
- Check that `measured` in `clock` says 1000 MHz. Leave out the time right after boot, and the first run right after linking.
- For branch-heavy code, shift the placement and compare distributions (5.5).
- **Before building a change, check its effect with hand-edited assembly.** If it turns out not to help, you never have to build it.
- When comparing speed on slimcc's own source, look at the machine code size too. More code may mean the amount of work has changed.
- When the compiler gets slower, measure all four combinations of "source before and after" × "compiler that built it, before and after". That separates more work
  from worse code (record 55).
- **Run `sync` before measuring.** A program whose output goes to a file or a pipe may have to wait, inside its own time, while what earlier programs wrote is
  written out to the card (1 second after the first write), so a short program can look several times slower. This is what we had long listed as
  "cause unknown" (record 55).

### 8.3 Verifying correctness

After changing the code, run these in order:

1. **For changes that should not alter the output**: `tools/slimcc/cmp_s.sh` (`-S` is the same as before) and `cmp_o.sh` (the .o files of the two paths agree).
2. **`make cc-test`**: the original 106 tests, calls to and from GCC-compiled code, random tests, output identical to GCC's (52 files in gccmatch), the built-in
   assembler against GNU as, second and third generations identical, error messages, memory leaks.
3. **`sh tools/test/verify.sh`** (without quick): do the C library and kernel built on Monocs match those built on Linux byte for byte?
4. **QEMU tests**: shell, pthread, linuxapi and so on.
5. **The board**: `tools/test/compat_dev.sh`, and the speed before and after.

Running all sorts of files through a compiler built with sanitizers (`make -C cc slimcc-san`) finds undefined behavior in the compiler itself.

### 8.4 Writing random tests

This is the tool that found the most bugs. Each `cc/test-a64/*_gen.py` generates hundreds of functions of a chosen shape at random and compares the answers with GCC.

- **For each new optimization, add one test that concentrates on its shape.** It hits far more often than a test that generates anything at all.
- **Insert a bug on purpose and check that it is found.** One test had `& 63` on every subscript, so the transformation it aimed at never fired, and it passed with
  the bug in place.
- **Keep undefined behavior out.** With signed overflow, either answer is correct. Check with `-fsanitize=undefined` (without `-fwrapv`, which turns the
  overflow check off). Even multiplying two `unsigned short` values overflows in int.
- Mix in plenty of edge values: 0, 1, -1, the limits of the type, shift counts of 0 and width - 1.
- Also check that linking with .o files made by GCC works and gives the same answers (this finds garbage in the upper bits of arguments, and forgotten saves).
- Short functions get inlined, so call them with `noinline` or through a volatile function pointer.
- Do not change the source while tests are running. The second and third generations will differ, and it looks like a bug.

### 8.5 Steps for adding one optimization

1. Compare with GCC on the board and pick a function with a large gap.
2. Put the two assembly listings side by side, and see what there is too much of, or what is being waited for.
3. Edit by hand and measure the effect on the board. If it does not help, do not build it.
4. Decide which pass it goes in (2.2). Check that the passes before and after do not destroy the shape you made, and can use it.
5. Go through the rules in 2.4 from the top.
6. Make the **fragment path** of the built-in assembler encode any new instruction directly. If you forget, it goes through text and compiling gets slower.
   Add it to the scheduling table (sched_table.c) as well; an instruction that is missing cuts the schedule there.
7. Add a random test and a gccmatch file. Insert a bug and see that it is found.
8. Run 8.3, and check that other benchmarks have not slowed down and that compiling has not become much more work (so far, about 1% at most per round of
   improvements).
9. Write in the records what the effect was, what tripped you up, and what you left out.

---

## 9. Remaining weak points and next candidates

### 9.1 Where we stand (2026-12-29)

Cycles, with GCC -O2 (without vectorization) as 1. Smaller is faster.

| Small benchmarks | | Real programs | |
|---|---|---|---|
| Game of life, blur | 0.25–0.29 | Quake (demo2) | 1.01 |
| Linear equations, matrices | 0.49–0.63 | The game part of DOOM | about 1.07 |
| Digit extraction, filter | 0.73 | CoreMark | 1.11 |
| FFT, ray tracing, CRC, SHA | 0.85–0.92 | MicroPython | 0.97–1.24 |
| Sorting, Mandelbrot | 0.94–0.96 | SQLite | 1.20–1.33 |
| Strings, linked list | 1.00–1.04 | jq | 1.23–1.45 |
| Small memcpy | 1.12 | Lua | 1.07–1.23 |

(On the left, most of those below 0.7 are there because slimcc vectorizes, or unrolls small loops completely.)

In short, **loop computation is level with GCC. What remains is large programs with many small functions and many branches.**

Compiling takes 1/15 to 1/42 of the time of GCC -O2 on the Pi 5, and 1/5 to 1/6 of GCC -O0 (zlib and md4c; compile-time record 10).

### 9.2 Why it remains

- **Functions are emitted as they are read** (1.3). We cannot inline a fairly large function that is called from only one place (jq's scan, SQLite's
  insertCellFast and so on). Nor can we read the globals of a file from one shared address (GCC's section anchors).
- **Live ranges are not split** (4.2). Even the early-return path saves everything.
- **Nothing is inlined across files.** Small functions that are called often are written as `static inline` in a header.

### 9.3 Candidates

| Candidate | Expected gain | Work |
|---|---|---|
| Read the whole file before emitting functions (single-call inlining, placing globals) | A few percent up to 10% on larger programs (a guess) | Large. Uses more memory too |
| Tail calls as `b` | Small. One caller fewer is shown after a crash | Small |
| An allocator that splits live ranges | Helps small functions with many saves (GCC gains about 2%) | Large |
| `popcount` as an instruction | Only programs that use it | Small |
| long double and variadic functions in the IR | printf and the like. Long double was put off by agreement | Medium |

The list of remaining work is `docs/todo.md`. What has to change to move to another CPU is under "残る前提" (remaining assumptions) in record 0.1.

### 9.4 How to keep this book up to date

- After adding or dropping an optimization or fixing a bug, add a section with the details to the records, and here change **one row of a table** or **one line of the
  rules**.
- Of the numbers, only the current position (9.1) needs updating. The effects in chapter 3 stay as they were when each change went in.
- If this book and the source disagree, the source is right.
