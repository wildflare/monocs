#!/bin/sh
# 測る道具（tools/bench/run.py）が使うベンチマークを取ってきて、Monocs のソースのフォルダにする（2026-12-28）。
# どれもリポジトリには入れない（build/bench）。ソースは変えない:
#   CoreMark  EEMBC、Apache-2.0。決めた版（コミット）
#   STREAM    J. McCalpin。公式のサイトは証明書の期限が切れていたので、GitHub の写し jeffhammond/STREAM の決めた版
#   iperf3    ESnet、BSD 3 条項。3.22.2
#   sh tools/bench/fetch.sh     → build/bench/monocs/{coremark,stream,iperf3} と、比べる用の Linux 版 build/bench/iperf3-linux
set -e
cd "$(dirname "$0")/../.."
R=$PWD W=$PWD/build/bench; mkdir -p "$W/dl"
get() {     # 名前 URL コミット [タグ]
    [ -d "$W/dl/$1" ] || git clone -q ${4:+-c advice.detachedHead=false -b "$4"} "$2" "$W/dl/$1"
    git -C "$W/dl/$1" cat-file -e "$3" 2>/dev/null || git -C "$W/dl/$1" fetch -q origin "$3"
    rm -rf "$W/src/$1"; mkdir -p "$W/src/$1"
    git -C "$W/dl/$1" archive "$3" | tar x -C "$W/src/$1"
}
get coremark https://github.com/eembc/coremark 96a71e474305e2ba177bcc5427a46f5429582bc8
get stream https://github.com/jeffhammond/STREAM 6703f7504a38a8da96b353cadafa64d3c2d7a2d3
get iperf https://github.com/esnet/iperf ab79e91524349878e0aae209be436606a4676aa4 3.22.2
O=$W/monocs; rm -rf "$O"; mkdir -p "$O/coremark" "$O/stream" "$O/iperf3"

S=$W/src/coremark
cp "$S"/core_*.c "$S/coremark.h" "$S/LICENSE.md" "$S"/posix/core_portme*.[ch] "$O/coremark/"
# 回数を書かなければ、自分で 10 秒以上になる回数を決める（CoreMark の決まり）。1 スレッド
printf '%s\n' -std=gnu17 -DPERFORMANCE_RUN=1 -DITERATIONS=0 '-DFLAGS_STR="slimcc"' '-DCOMPILER_VERSION="slimcc"' > "$O/coremark/compile_flags.txt"

S=$W/src/stream
cp "$S/stream.c" "$S/LICENSE.txt" "$O/stream/"
# 配列は 3 つで 91MB（L2 の 512KB の 4 倍以上、という STREAM の決まりを満たす）。スレッドは OpenMP（空いたコアの数）
printf '%s\n' -std=gnu17 -fopenmp -DSTREAM_ARRAY_SIZE=4000000 -DNTIMES=10 > "$O/stream/compile_flags.txt"

S=$W/src/iperf B=$W/iperf-build
[ -d build/monocs-root ] || { echo "$0: 先に make sdimage（build/monocs-root）" >&2; exit 1; }
rm -rf "$B"; mkdir -p "$B"
(cd "$B" && "$S/configure" --host=aarch64-none-elf --build=aarch64-unknown-linux-gnu CC="$R/tools/port/monocs-cc" \
    CPPFLAGS="-D_GNU_SOURCE" --disable-shared --without-openssl --without-sctp --disable-dependency-tracking > configure.log 2>&1) ||
    { echo "$0: configure（$B/configure.log）" >&2; exit 1; }
cp "$S"/src/*.c "$S"/src/*.h "$B/src/iperf_config.h" "$B/src/version.h" "$S/LICENSE" tools/bench/iperf_monocs.h "$O/iperf3/"
rm -f "$O"/iperf3/t_*.c
printf '%s\n' -std=gnu17 -D_GNU_SOURCE -I. -include iperf_monocs.h > "$O/iperf3/compile_flags.txt"

L=$W/iperf-linux
if [ ! -x "$W/iperf3-linux" ]; then
    rm -rf "$L"; mkdir -p "$L"
    (cd "$L" && "$S/configure" --disable-shared --without-openssl --without-sctp > configure.log 2>&1 && make -j4 > make.log 2>&1) ||
        { echo "$0: Linux の iperf3（$L）" >&2; exit 1; }
    cp "$L/src/iperf3" "$W/iperf3-linux"
fi
echo "$O: coremark, stream, iperf3"
