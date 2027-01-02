#!/bin/sh
# ハードウェアに頼る部分が 1 か所にまとまっていること（docs/board.md）。Linux で grep するだけ
#   sh tools/test/board_check.sh
# os/arch/<CPU>・os/board/<基板> の外（kernel・fs・net・libc・slimcc・api）は、
#   - インラインアセンブリとシステムレジスタを直接書かない（os/arch/aarch64/cpu.h の関数を使う）
#   - 周辺機器の番地・mmio・ファームウェアのメールボックスのヘッダーを読まない（os/board/board.h の関数を使う）
# コンパイラ（cc/）は、AArch64 のための部分が cc/a64/ にまとまっていること（docs/slimcc-codegen.md の 0.1）:
#   - cc/*.c（GPU の qpu_* を除く）に、AArch64 の命令・レジスタ・リロケーションの番号を書かない
# riscv64-linux-gnu-gcc があれば（apt の gcc-riscv64-linux-gnu）、共通の部分を読ませる（-fsyntax-only）。移すつもりの
# 仮の相手で、大きさや型の決めつけ、ARM だけの組み込み関数に気づくため
cd "$(dirname "$0")/../.." || exit 1
DIRS="os/kernel os/fs os/net os/libc os/slimcc os/api"
fail=0
bad=$(grep -rnE '__asm__ *(volatile)? *\(|\basm *(volatile)? *\(|(read|write)_sysreg\(' $DIRS --include=*.c --include=*.h |
      grep -v '__asm__("[A-Za-z_]*")' |      # 記号の別名（extern char x[] __asm__("name")）はよい
      grep -v 'strcmp(word, "' || true)       # cc --report の、ソースの中の asm を探す文字列
[ -n "$bad" ] && { echo "NG: CPU の外でアセンブリ・システムレジスタ:"; echo "$bad"; fail=1; }
bad=$(grep -rnE '#include "[^"]*(bcm2837|mmio|mailbox|sysreg)\.h"' $DIRS --include=*.c --include=*.h || true)
[ -n "$bad" ] && { echo "NG: 基板・CPU のヘッダーを直接読んでいる:"; echo "$bad"; fail=1; }
bad=$(grep -nE '"[^"]*\b(x%d|w%d|[xw][0-9]+|adrp|ldr|ldp|stp|movz|movk|blr|cset|csel|xzr|wzr)\b[^"]*"|R_AARCH64|#include "a64/(ir_emit|sched|asm_)' cc/*.c cc/*.h |
      grep -vE '^cc/(qpu_|gen_debug\.c:[0-9]+: *dt_put\(b, "x0"\))' || true)     # gen_debug.c のは文字の書き方 \x0
[ -n "$bad" ] && { echo "NG: cc/a64/ の外で AArch64 の命令:"; echo "$bad"; fail=1; }

RV=riscv64-linux-gnu-gcc
P=build/picolibc-install/include
if command -v $RV > /dev/null && [ -d $P ]; then
    # math23.c は、ARM 用に作った picolibc の fenv.h（FE_* の定義）では読めない
    F="-std=c23 -ffreestanding -fsyntax-only -w -nostdinc -isystem $P -isystem $($RV -print-file-name=include)
       -Ibuild/fatfs -Ithird_party/lwip/src/include -Ios/net/port -Ios/arch/aarch64 -Ios/board/rpi3 -Ios/board -Icc"
    bad=$({ find os/kernel os/fs os/net os/libc os/slimcc -name '*.c' ! -name math23.c | xargs -P3 -n6 $RV $F
            ls cc/*.c | grep -vE '^cc/(main|platform)' | xargs -P3 -n6 $RV -std=gnu17 -fsyntax-only -w -DSLIMCC_LIBRARY; } 2>&1 | grep 'error' || true)
    [ -n "$bad" ] && { echo "NG: RISC-V の GCC で読めない:"; echo "$bad" | head -20; fail=1; }
fi
[ $fail = 0 ] && echo "board_check: ok"
exit $fail
