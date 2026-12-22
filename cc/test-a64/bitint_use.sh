#!/bin/sh
# _BitInt の補助の関数（bitint_builtins）は、要る書き方があるときだけ読む（preprocess.c の needs_bitint_builtins）。
# 書き方を 1 つだけ使うソースが、どれも通って正しく動くか（cc/ で実行する）。引数はコンパイラ
CC=${1:-./slimcc}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
fail=0
t() { # 期待する終了の値、ソース
    printf '%s\n' "$2" > "$T/t.c"
    "$CC" -std=gnu23 -o "$T/t" "$T/t.c" 2> "$T/err" || { echo "コンパイルできない: $2"; cat "$T/err"; fail=1; return; }
    "$T/t"; r=$?
    [ $r -eq "$1" ] || { echo "$r（期待は $1）: $2"; fail=1; }
}
t 42 'int v = 3; int main(void) { _BitInt(200) x = v; x *= 14; return (int)x; }'
t 42 'int v = 3; int main(void) { __int128 x = v; x *= 14; return (int)x; }'
t 42 'int v = 3; int main(void) { unsigned __int128 x = v; x *= 14; return (int)(x % 1000); }'
t 42 'int v = 3; int main(void) { __int128_t x = v; x *= 14; return (int)x; }'
t 42 'int v = 3; int main(void) { __uint128_t x = v; x *= 14; return (int)x; }'
t 42 'int v = 3; typedef int T128 __attribute__((mode(TI))); int main(void) { T128 x = v; x *= 14; return (int)x; }'
t 42 'int v = 3; int main(void) { typeof(100000000000000000000000000000000000000wb) x = v; x *= 14; return (int)x; }'
t 42 'int v = 3; int main(void) { typeof(100000000000000000000000000000000000000UWB) x = v; x *= 14; return (int)x; }'
t 1 'int v = 100; int main(void) { signed char r; return __builtin_add_overflow(v, v, &r); }'
t 1 'int v = 100; int main(void) { unsigned r; return __builtin_sub_overflow(1, v, &r); }'
t 1 'long v = 1L << 62; int main(void) { short r; return __builtin_mul_overflow(v, v, &r); }'
t 1 '#include <stdckdint.h>
int v = 100; int main(void) { signed char r; return ckd_mul(&r, v, v); }'
t 42 '#define P(a, b) a##b
int v = 3; int main(void) { P(_Bit, Int)(99) x = v; x *= 14; return (int)x; }'
t 42 'int v = 3; double d = 14; int main(void) { __int128 x = d; return (int)(double)(x * v); }'
exit $fail
