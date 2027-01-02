# 開発マシン（Pi 5、AArch64）ではネイティブの GCC をそのまま使う。
# x86 などで作業するときは make CROSS_COMPILE=aarch64-linux-gnu- とする。
CROSS_COMPILE ?=
CC      := $(CROSS_COMPILE)gcc
LD      := $(CROSS_COMPILE)ld
OBJCOPY := $(CROSS_COMPILE)objcopy
GDB     := gdb

BUILD   := build
ELF     := $(BUILD)/kernel.elf
IMG     := $(BUILD)/kernel8.img
# 標準のカーネル（slimcc 版。下の「カーネルを slimcc-a64 でビルドする」）。規則の前提で使うので先に決める
KSLIM          := $(BUILD)/kslim
KSLIM_IMG      := $(KSLIM)/kernel8.img
# CPU と基板（docs/board.md）。カーネルの中の CPU に頼る部分は os/arch/$(ARCH)、基板に頼る部分は os/board/$(BOARD)。
# ほかの部分は、そこのヘッダーを名前だけで読む（下の BOARD_INC。セルフホストの tools/selfhost/build.c も同じ）
ARCH     := aarch64
BOARD    := rpi3
BOARD_INC := -Ios/arch/$(ARCH) -Ios/board/$(BOARD) -Ios/board
LDSCRIPT := os/board/$(BOARD)/linker.ld

# picolibc（third_party/picolibc を build/ 以下でビルドしてインストールする）
PICOLIBC_SRC   := third_party/picolibc
PICOLIBC_BUILD := $(BUILD)/picolibc
PICOLIBC       := $(BUILD)/picolibc-install
PICOLIBC_LIB   := $(PICOLIBC)/lib/libc.a
# io-long-double: printf・scanf の long double（%Lg など）に対応する
# single-thread=false: ロック（__retarget_lock_*）を os/kernel/lock.c に任せる（マルチコア）
# thread-local-storage: errno・strtok・rand などをコアごとにする（TLS の初期化は os/arch/aarch64/tls.c）
# fstat-bufsiz: FILE のバッファの大きさを fstat の st_blksize にする（VFS は 16KB）。fast-bufio: 大きな fread・fwrite はバッファを通さない
# stdio-locking: printf などは呼び出しごとに 1 回だけファイルのロックを取る（false だと 1 文字ごとに取り、遅い）
# （オプションを変えたら rm -rf build/picolibc build/picolibc-install で作り直す）
PICOLIBC_OPTS  := -Dmultilib=false -Dpicocrt=false -Dsemihost=false \
                  -Dtests=false -Dthread-local-storage=true -Dthread-local-storage-api=false -Dsingle-thread=false -Dstdio-locking=true \
                  -Dfstat-bufsiz=true -Dfast-bufio=true \
                  -Dio-long-double=true -Dmb-capable=true -Dio-wchar=true \
                  -Dspecsdir=none -Dprefix=/ -Dincludedir=include -Dlibdir=lib \
                  --buildtype=release
LIBGCC         := $(shell $(CC) -print-libgcc-file-name)

# FatFs（third_party/fatfs を build/fatfs にコピーし、公式パッチと ffconf.h を当てる）
FATFS_SRC      := third_party/fatfs/source
FATFS_PATCHES  := $(sort $(wildcard third_party/patches/fatfs/*.diff))
FATFS          := $(BUILD)/fatfs
FATFS_STAMP    := $(FATFS)/.prepared
FATFS_OBJS     := $(FATFS)/ff.o $(FATFS)/ffunicode.o

# lwIP（TCP/IP。third_party/lwip は無改造。設定は os/net/port/lwipopts.h）
LWIP           := third_party/lwip/src
LWIP_SRCS      := core/init core/def core/inet_chksum core/ip core/mem core/memp core/netif core/pbuf \
                  core/raw core/stats core/sys core/tcp core/tcp_in core/tcp_out core/timeouts core/udp \
                  core/dns core/ipv4/dhcp core/ipv4/etharp core/ipv4/icmp core/ipv4/ip4 core/ipv4/ip4_addr core/ipv4/ip4_frag \
                  core/ipv4/igmp core/ipv6/dhcp6 core/ipv6/ethip6 core/ipv6/icmp6 core/ipv6/inet6 core/ipv6/ip6 \
                  core/ipv6/ip6_addr core/ipv6/ip6_frag core/ipv6/mld6 core/ipv6/nd6 netif/ethernet apps/mdns/mdns apps/mdns/mdns_out apps/mdns/mdns_domain
LWIP_OBJS      := $(LWIP_SRCS:%=$(BUILD)/lwip/%.o)
LWIP_INC       := -I$(LWIP)/include -Ios/net/port

# slimcc-a64 をライブラリ（libslimcc）としてカーネルに組み込む（cc/libslimcc.h）
SLIMCC         := cc
SLIMCC_SRCS    := $(patsubst $(SLIMCC)/%.c,%,$(filter-out $(SLIMCC)/main%.c $(SLIMCC)/ld_main.c $(SLIMCC)/platform.c,\
                  $(sort $(wildcard $(SLIMCC)/*.c $(SLIMCC)/a64/*.c)))) platform/monocs
SLIMCC_OBJS    := $(SLIMCC_SRCS:%=$(BUILD)/slimcc/%.o)

SDIMG          := $(BUILD)/sdcard.img
# 配るイメージに入れるエディタ mi のソース（作者の別のプロジェクト。なければ入れない）
MI_SRC         ?= $(HOME)/dev/tools/miniedit-public
export MI_SRC

CFLAGS  := -std=c23 -mcpu=cortex-a53 -ffreestanding -nostdlib -nostartfiles \
           -mstrict-align -O2 -g -Wall -Wextra \
           -fno-pie -fno-stack-protector -mno-outline-atomics \
           -fno-asynchronous-unwind-tables -fno-tree-loop-distribute-patterns \
           -nostdinc -isystem $(PICOLIBC)/include -isystem $(shell $(CC) -print-file-name=include) \
           -I$(FATFS) $(LWIP_INC) $(BOARD_INC) \
           -MMD -MP
ASFLAGS := -mcpu=cortex-a53 -g -MMD -MP
# --no-warn-rwx-segments: 単一アドレス空間なので RWX は意図どおり
LDFLAGS := -nostdlib -T $(LDSCRIPT) --no-warn-rwx-segments

SRCS_S  := $(shell find os -name '*.S')
SRCS_C  := $(shell find os -name '*.c')
OBJS    := $(SRCS_S:%.S=$(BUILD)/%.o) $(SRCS_C:%.c=$(BUILD)/%.o)

# QEMU で動かすのは標準の slimcc 版のカーネル（qemu-gcc で GCC 版）
QEMU    := qemu-system-aarch64 -M raspi3b -kernel $(KSLIM)/kernel8.img -serial stdio -display none \
           -drive file=$(SDIMG),if=sd,format=raw

.PHONY: mdv mdv-pack install-mdv all qemu debug clean distclean picolibc sdcard sdimage sdimage-release sdimage-blink sdimage-self sdimage-self-auto sdimage-smp-auto picolibc-slimcc cc cc-test \
        kernel-slimcc qemu-slimcc ld-test kernel-gcc qemu-gcc

# 標準のカーネルは slimcc 版（build/kslim/kernel8.img。2026-11-16 から。Monocs の中で作り直せる、自作の
# コンパイラ・リンカで作ったもの）。GCC 版（build/kernel8.img）は比べるために kernel-gcc で作る
all: kernel-slimcc

kernel-gcc: $(IMG)

$(IMG): $(ELF) tools/perf/mksym.py
	$(OBJCOPY) -O binary $< $@
	python3 tools/perf/mksym.py $@ --elf $(ELF) -o $(BUILD)/kernel8.sym   # perf record の関数名（/boot/kernel8.sym）

$(ELF): $(OBJS) $(FATFS_OBJS) $(LWIP_OBJS) $(SLIMCC_OBJS) $(LDSCRIPT) $(PICOLIBC_LIB)
	$(LD) $(LDFLAGS) -o $@ $(OBJS) $(FATFS_OBJS) $(LWIP_OBJS) $(SLIMCC_OBJS) --start-group $(PICOLIBC_LIB) $(LIBGCC) --end-group

picolibc: $(PICOLIBC_LIB)

$(PICOLIBC_LIB): os/libc/picolibc-cross.txt
	rm -rf $(PICOLIBC_BUILD) $(PICOLIBC)
	meson setup $(PICOLIBC_BUILD) $(PICOLIBC_SRC) --cross-file $< $(PICOLIBC_OPTS)
	meson compile -C $(PICOLIBC_BUILD)
	DESTDIR=$(abspath $(PICOLIBC)) meson install -C $(PICOLIBC_BUILD) --quiet

$(FATFS_STAMP): $(wildcard $(FATFS_SRC)/*) $(FATFS_PATCHES) os/fs/ffconf.h
	rm -rf $(FATFS)
	mkdir -p $(FATFS)
	for f in ff.c ff.h diskio.h ffunicode.c; do sed 's/\r$$//' $(FATFS_SRC)/$$f > $(FATFS)/$$f; done
	for p in $(FATFS_PATCHES); do patch -s $(FATFS)/ff.c $$p; done
	cp os/fs/ffconf.h $(FATFS)/ffconf.h
	touch $@

$(FATFS)/ff.c $(FATFS)/ffunicode.c: $(FATFS_STAMP) ;

$(FATFS)/%.o: $(FATFS)/%.c | $(PICOLIBC_LIB)
	$(CC) $(CFLAGS) -c -o $@ $<

# lwIP も第三者のコードなので警告は出さない
$(BUILD)/lwip/%.o: $(LWIP)/%.c | $(PICOLIBC_LIB)
	@mkdir -p $(dir $@)
	$(CC) $(filter-out -Wall -Wextra,$(CFLAGS)) -w -c -o $@ $<

# 第三者のコードなので警告は出さない（改造しないため）
# slimcc-a64 は GNU C17 で書かれている。SLIMCC_LIBRARY でゾーン（cc/zone.c）を使う
$(BUILD)/slimcc/%.o: $(SLIMCC)/%.c $(wildcard $(SLIMCC)/*.h $(SLIMCC)/a64/*.h) | $(PICOLIBC_LIB)
	@mkdir -p $(dir $@)
	$(CC) $(filter-out -std=c23 -Wextra,$(CFLAGS)) -std=gnu17 -Wno-switch -DSLIMCC_LIBRARY -c -o $@ $<

# os/slimcc と、それを使うもの（デバッガー・perf・kcmd）は cc/libslimcc.h を使う
$(BUILD)/os/slimcc/%.o: CFLAGS += -I$(SLIMCC)
$(BUILD)/os/arch/%.o: CFLAGS += -I$(SLIMCC)
$(BUILD)/os/kernel/kcmd.o $(BUILD)/os/kernel/kcmd_%.o: CFLAGS += -I$(SLIMCC)

$(BUILD)/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) $(ASFLAGS) -c -o $@ $<

$(BUILD)/%.o: %.c | $(PICOLIBC_LIB) $(FATFS_STAMP)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

qemu: $(KSLIM_IMG) $(SDIMG)
	$(QEMU)

qemu-gcc: $(IMG) $(SDIMG)
	qemu-system-aarch64 -M raspi3b -kernel $(IMG) -serial stdio -display none \
	    -drive file=$(SDIMG),if=sd,format=raw

# 別の端末で: gdb build/kernel.elf -ex 'target remote :1234'
debug: $(IMG) $(SDIMG)
	$(QEMU) -s -S

# 実機用の SD カードの中身を build/sdcard/ に集める
sdcard: $(KSLIM_IMG)
	tools/mksd.sh

# SD カードイメージ（QEMU 用。実機用に Rufus などで書き込むこともできる）
sdimage: $(SDIMG)

$(SDIMG): $(KSLIM_IMG) os/board/$(BOARD)/config.txt tools/mksd.sh tools/mkimg.sh LICENSE THIRD_PARTY.md THIRD_PARTY.ja.md $(wildcard os/api/include/*.h os/api/include/*/*.h) $(wildcard samples/*) $(wildcard samples/*/*) $(wildcard bin/*) $(wildcard bin/*/*) $(wildcard third_party/awk/*) tools/awk/mkawk.sh $(wildcard third_party/grep/*) $(wildcard third_party/md4c/src/*) $(wildcard docs/manual/*) $(wildcard docs/tutorial/*) $(wildcard docs/en/*) $(wildcard docs/en/*/*) docs/programming-guide.md $(wildcard third_party/stb_image/*) $(wildcard third_party/patches/raylib/*) tools/raylib/mkraylib.sh $(wildcard tools/grep/*) tools/ncurses/mkncurses.sh tools/curl/mkcurl.sh tools/tcpdump/mktcpdump.sh tools/jq/mkjq.sh tools/port/sysroot.sh tools/tls/mklib.sh $(wildcard lib/*/*) $(wildcard cc/slimcc_headers/include/*) $(wildcard cc/slimcc_headers/include/*/*) $(wildcard services/*) $(wildcard services/*/*) $(wildcard $(MI_SRC)/*.c $(MI_SRC)/*.h $(MI_SRC)/Makefile $(MI_SRC)/LICENSE)
	tools/mksd.sh
	tools/mkimg.sh

# Release のイメージ build/sdcard-release.img: sdimage と同じ中身（128MB: 64MB ではコンパイルのキャッシュで一杯になる。mi は /usr/bin/mi）に、エディタ GNU nano・
# MicroPython・ファイルマネージャー fd（ソースのまま /root/apps/nano・micropython・fd。tools/port/apps.sh が取ってきて確かめ、build/apps に集める）。手順は docs/release.md
sdimage-release: $(SDIMG)
	APPS='nano micropython fd postty' sh tools/port/apps.sh $(BUILD)/apps
	tools/mksd.sh
	APPS=$(BUILD)/apps SIZE_MB=128 tools/mkimg.sh
	mv $(SDIMG) $(BUILD)/sdcard-release.img
	@echo "$(BUILD)/sdcard-release.img を作りました"

# 実機確認用: samples/blink.c を起動時に自動で実行するイメージ（UART なしで slimcc-a64 の動作を LED で確かめる）
sdimage-blink: $(KSLIM_IMG)
	tools/mksd.sh
	tools/mkimg.sh samples/blink.c
	mv $(SDIMG) $(BUILD)/sdcard-blink.img
	@echo "$(BUILD)/sdcard-blink.img を作りました"

# 実機でのマルチコアの確認用: 起動時に 4 コアで計算し、結果を LED で知らせる（tools/smp/autorun.c）
sdimage-smp-auto: $(KSLIM_IMG)
	tools/mksd.sh
	tools/mkimg.sh tools/smp/autorun.c
	mv $(SDIMG) $(BUILD)/sdcard-smp-auto.img
	@echo "$(BUILD)/sdcard-smp-auto.img を作りました"

# セルフホスト用: /usr/src/kernel にカーネルのソース一式とビルドスクリプトを入れたイメージ build/sdcard-self.img
# （Monocs 上で cd /usr/src/kernel、cc -o build-kernel build.c && ./build-kernel。結果は Linux 上の make kernel-slimcc と比べる）
# 128MB: C ライブラリとカーネルの両方の .o を書くので、64MB では足りない（2026-12-22）
sdimage-self: $(KSLIM_IMG) $(FATFS_STAMP) $(KSLIM_LIBC)
	tools/mksd.sh
	SIZE_MB=128 tools/mkimg.sh
	tools/selfhost/mksrc.sh $(BUILD)/selfsrc $(KSLIM_LIBC) $(KSLIM_OBJS)
	python3 tools/selfhost/mklibc.py $(BUILD)/selfsrc
	mmd -i "$(SDIMG)@@1048576" ::/usr/src/kernel
	mcopy -s -i "$(SDIMG)@@1048576" $(BUILD)/selfsrc/* ::/usr/src/kernel/
	mv $(SDIMG) $(BUILD)/sdcard-self.img
	@echo "$(BUILD)/sdcard-self.img を作りました"

# 実機でのセルフホストの確認用: 起動時に /usr/src/kernel のビルドを自動で行い、結果を LED で知らせる
# （tools/selfhost/autorun.c。手順は docs/hardware-test.md）
sdimage-self-auto: sdimage-self
	mv $(BUILD)/sdcard-self.img $(BUILD)/sdcard-self-auto.img
	mcopy -i "$(BUILD)/sdcard-self-auto.img@@1048576" tools/selfhost/autorun.c ::/autorun.c
	@echo "$(BUILD)/sdcard-self-auto.img を作りました"

# slimcc-a64（cc/。Pi 5 の Linux 上で動くコンパイラ）
# マークダウンを読む mdv を、Linux（この機械）でも使えるように作る。make install-mdv で ~/.local/bin に入れる
MDV_SRCS := $(wildcard bin/mdv/*.c)
mdv: $(BUILD)/linux/mdv
$(BUILD)/linux/mdv: $(MDV_SRCS) bin/mdv/mdv.h lib/stb_image/stb_image.c third_party/md4c/src/md4c.c third_party/md4c/src/entity.c
	@mkdir -p $(@D)
	gcc -std=gnu2x -O2 -D_GNU_SOURCE -Ithird_party/md4c/src -Ithird_party/stb_image -o $@ $(MDV_SRCS) \
	    lib/stb_image/stb_image.c third_party/md4c/src/md4c.c third_party/md4c/src/entity.c -lm
# Linux・Windows（MSYS2）で、これだけで make できるフォルダと zip（build/mdv）。中には、ここで作った mdv.exe も入る
mdv-pack:
	sh tools/mdv/pack.sh
install-mdv: mdv
	install -D -m 755 $(BUILD)/linux/mdv $(HOME)/.local/bin/mdv

cc:
	$(MAKE) -C cc slimcc

# カーネルを slimcc-a64 でビルドする（セルフホストの準備）
# 生成物は build/kslim/。C と .S をすべて cc/slimcc-monocs（Monocs 向けのクロスコンパイラ）でコンパイルし、
# cc/slimld（自作のリンカ。配置は os/board/rpi3/linker.ld と同じ）で kernel8.img を作る
KSLIM          := $(BUILD)/kslim
KSLIM_CC       := cc/slimcc-monocs
KSLIM_INC      := -nostdinc -isystem $(SLIMCC)/slimcc_headers/include -isystem $(PICOLIBC)/include
# libgcc の代わり（long double の演算、複素数の掛け算・割り算、__clear_cache。cc/rt/）
RT_SRCS        := softfp128 softfp128_conv complex clear_cache
KSLIM_OBJS     := $(SRCS_S:%.S=$(KSLIM)/%.o) $(SRCS_C:%.c=$(KSLIM)/%.o) \
                  $(KSLIM)/fatfs/ff.o $(KSLIM)/fatfs/ffunicode.o $(LWIP_SRCS:%=$(KSLIM)/lwip/%.o) \
                  $(SLIMCC_SRCS:%=$(KSLIM)/slimcc/%.o) $(RT_SRCS:%=$(KSLIM)/rt/%.o)
KSLIM_IMG      := $(KSLIM)/kernel8.img
SLIMLD         := cc/slimld
# slimcc でビルドした picolibc（tools/picolibc/build.py）
KSLIM_LIBC     := $(BUILD)/picolibc-slimcc/libc.a

kernel-slimcc: $(KSLIM_IMG)

$(KSLIM_IMG): $(KSLIM_OBJS) $(SLIMLD) $(KSLIM_LIBC)
	$(SLIMLD) -Map $(KSLIM)/kernel.map -o $@ $(KSLIM_OBJS) $(KSLIM_LIBC)
	python3 tools/perf/mksym.py $@ --map $(KSLIM)/kernel.map -o $(KSLIM)/kernel8.sym

picolibc-slimcc: $(KSLIM_LIBC)

# GCC で設定・ビルドした picolibc（build/picolibc）の compile_commands.json を使う
$(KSLIM_LIBC): $(PICOLIBC_LIB) $(KSLIM_CC) tools/picolibc/build.py
	python3 tools/picolibc/build.py

$(SLIMLD): $(wildcard $(SLIMCC)/ld*.c $(SLIMCC)/ld*.h $(SLIMCC)/a64/ld*.c) $(SLIMCC)/a64/elf_reloc.h
	$(MAKE) -C cc slimld

# slimld と GNU ld の結果を、GCC でビルドしたカーネルと slimcc でビルドしたカーネルで比べる
ld-test: $(ELF) $(KSLIM_OBJS) $(SLIMLD)
	rm -rf $(BUILD)/ld-test
	sh cc/test-a64/ld_test.sh $(BUILD)/ld-test gcc $(OBJS) $(FATFS_OBJS) $(LWIP_OBJS) $(SLIMCC_OBJS) $(PICOLIBC_LIB) $(LIBGCC)
	sh cc/test-a64/ld_test.sh $(BUILD)/ld-test slimcc $(KSLIM_OBJS) $(KSLIM_LIBC)

$(KSLIM_CC): $(wildcard $(SLIMCC)/*.c $(SLIMCC)/*.h $(SLIMCC)/a64/*.c $(SLIMCC)/a64/*.h $(SLIMCC)/platform/*.c)
	$(MAKE) -C cc slimcc-monocs

# 中のコンパイラの識別（run のコンパイルのキャッシュの鍵。os/slimcc/cache.c が読む）。コンパイラの出力に効くものから作る
COMPILER_ID_SRCS := $(sort $(wildcard $(SLIMCC)/*.c $(SLIMCC)/*.h $(SLIMCC)/a64/*.c $(SLIMCC)/a64/*.h)) $(SLIMCC)/platform/monocs.c \
                    $(sort $(wildcard lib/qpu/qpu_asm*)) lib/qpu/monocs_qpu.h \
                    os/slimcc/cache.c os/slimcc/cache.h os/slimcc/flags.c os/slimcc/build.c os/slimcc/run_int.h
COMPILER_ID      := $(BUILD)/gen/compiler_id.h
$(COMPILER_ID): $(COMPILER_ID_SRCS) tools/compiler_id.sh
	@sh tools/compiler_id.sh $@ $(COMPILER_ID_SRCS)
$(BUILD)/os/slimcc/cache.o $(KSLIM)/os/slimcc/cache.o: $(COMPILER_ID)

# Monocs の版（tools/version.sh。git のタグから。make のたびに調べ、変わったときだけ書き直すので、
# 版が同じなら version.o も作り直さない）
VERSION_H        := $(BUILD)/gen/version.h
_ := $(shell sh tools/version.sh $(VERSION_H))
$(BUILD)/os/kernel/version.o $(KSLIM)/os/kernel/version.o: $(VERSION_H)

# 依存関係（ヘッダーなど）は slimcc の -MMD で .d に書く
KSLIM_DEP       = -MMD -MP -MF $(@:.o=.d) -MT $@

# os/ はベクトル化しない: MMU を有効にする前はメモリがデバイス扱いで、境界のそろっていない 16 バイトの読み書きが例外に
# なる（GCC 版の -mstrict-align と同じ理由。tools/selfhost/build.c も同じ）
KSLIM_OSFLAGS   := -fno-tree-vectorize

$(KSLIM)/%.o: %.c $(KSLIM_CC) | $(PICOLIBC_LIB) $(FATFS_STAMP)
	@mkdir -p $(dir $@)
	$(KSLIM_CC) -std=c23 $(KSLIM_OSFLAGS) $(KSLIM_INC) -I$(FATFS) -I$(SLIMCC) $(LWIP_INC) $(BOARD_INC) $(KSLIM_DEP) -c -o $@ $<

$(KSLIM)/%.o: %.S $(KSLIM_CC)
	@mkdir -p $(dir $@)
	$(KSLIM_CC) $(KSLIM_DEP) -c -o $@ $<

$(KSLIM)/fatfs/%.o: $(FATFS)/%.c $(KSLIM_CC) | $(FATFS_STAMP)
	@mkdir -p $(dir $@)
	$(KSLIM_CC) -std=c23 $(KSLIM_INC) -I$(FATFS) $(KSLIM_DEP) -c -o $@ $<

$(KSLIM)/lwip/%.o: $(LWIP)/%.c $(KSLIM_CC) | $(PICOLIBC_LIB)
	@mkdir -p $(dir $@)
	$(KSLIM_CC) -std=c23 $(KSLIM_INC) $(LWIP_INC) $(KSLIM_DEP) -c -o $@ $<

$(KSLIM)/slimcc/%.o: $(SLIMCC)/%.c $(KSLIM_CC) | $(PICOLIBC_LIB)
	@mkdir -p $(dir $@)
	$(KSLIM_CC) -std=gnu17 -DSLIMCC_LIBRARY $(KSLIM_INC) $(KSLIM_DEP) -c -o $@ $<

$(KSLIM)/rt/%.o: $(SLIMCC)/rt/%.c $(KSLIM_CC) | $(PICOLIBC_LIB)
	@mkdir -p $(dir $@)
	$(KSLIM_CC) -std=gnu17 $(KSLIM_INC) $(KSLIM_DEP) -c -o $@ $<

# picolibc を作り直したら（設定を変えるとヘッダーの picolibc.h も変わる）、カーネルの .o も作り直す
# （-MMD はシステムヘッダーを依存に含めないため）
$(OBJS) $(FATFS_OBJS) $(LWIP_OBJS) $(SLIMCC_OBJS) $(KSLIM_OBJS): $(PICOLIBC_LIB)

-include $(KSLIM_OBJS:.o=.d)

qemu-slimcc: $(KSLIM_IMG) $(SDIMG)
	qemu-system-aarch64 -M raspi3b -kernel $(KSLIM_IMG) -serial stdio -display none \
	    -drive file=$(SDIMG),if=sd,format=raw

cc-test:
	$(MAKE) -C cc test-a64

# カーネルの生成物だけを消す（picolibc のビルド結果は残す）
clean:
	rm -rf $(BUILD)/os $(BUILD)/sdcard $(BUILD)/fatfs $(BUILD)/slimcc $(KSLIM) $(BUILD)/picolibc-slimcc $(BUILD)/ld-test $(SDIMG) $(BUILD)/sdcard-blink.img $(BUILD)/sdcard-self.img $(BUILD)/sdcard-self-auto.img $(BUILD)/sdcard-smp-auto.img $(BUILD)/selfsrc $(ELF) $(IMG)

distclean:
	rm -rf $(BUILD)

# FatFs・lwIP・組み込みの slimcc の .o も（設定のヘッダー（lwipopts.h など）を変えたら作り直す。
# 入れていなかったので、lwipopts.h に SO_REUSE を足しても lwIP が作り直されなかった）
-include $(OBJS:.o=.d) $(FATFS_OBJS:.o=.d) $(LWIP_OBJS:.o=.d) $(SLIMCC_OBJS:.o=.d)
