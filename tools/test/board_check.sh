#!/bin/sh
# ハードウェアに頼る部分が 1 か所にまとまっていること（docs/board.md）。Linux で grep するだけ
#   sh tools/test/board_check.sh
# os/arch/<CPU>・os/board/<基板> の外（kernel・fs・net・libc・slimcc・api）は、
#   - インラインアセンブリとシステムレジスタを直接書かない（os/arch/aarch64/cpu.h の関数を使う）
#   - 周辺機器の番地・mmio・ファームウェアのメールボックスのヘッダーを読まない（os/board/board.h の関数を使う）
cd "$(dirname "$0")/../.." || exit 1
DIRS="os/kernel os/fs os/net os/libc os/slimcc os/api"
fail=0
bad=$(grep -rnE '__asm__ *(volatile)? *\(|\basm *(volatile)? *\(|(read|write)_sysreg\(' $DIRS --include=*.c --include=*.h |
      grep -v '__asm__("[A-Za-z_]*")' |      # 記号の別名（extern char x[] __asm__("name")）はよい
      grep -v 'strcmp(word, "' || true)       # cc --report の、ソースの中の asm を探す文字列
[ -n "$bad" ] && { echo "NG: CPU の外でアセンブリ・システムレジスタ:"; echo "$bad"; fail=1; }
bad=$(grep -rnE '#include "[^"]*(bcm2837|mmio|mailbox|sysreg)\.h"' $DIRS --include=*.c --include=*.h || true)
[ -n "$bad" ] && { echo "NG: 基板・CPU のヘッダーを直接読んでいる:"; echo "$bad"; fail=1; }
[ $fail = 0 ] && echo "board_check: ok"
exit $fail
