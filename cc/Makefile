# ソース: slimcc（Linux のコマンド）は main*.c と共通の部分、libslimcc（カーネルに組み込む・slimcc-jit）は libslimcc.c・
# memlink*.c・zone.c と共通の部分。ld*.c は別のコマンド slimld（カーネルには入る）
LD_SRCS=$(sort $(wildcard ld*.c))
LIB_ONLY=libslimcc.c zone.c $(sort $(wildcard memlink*.c))
COMMON_SRCS=$(filter-out $(LD_SRCS) $(LIB_ONLY) $(wildcard main*.c), $(sort $(wildcard *.c)))
SRCS=$(COMMON_SRCS) $(sort $(wildcard main*.c))
HDRS=$(wildcard *.h)

TEST_SRCS!=ls test/*.c

STG2_FLAGS=

SAN_FLAGS=-fsanitize=address,undefined -fno-sanitize=alignment -fno-sanitize-recover=undefined

.SUFFIXES: .exe .stage2.o .stage2.exe .san.o .san.exe

# Stage 1

OBJS=$(SRCS:.c=.o)

slimcc: $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDFLAGS)

$(OBJS): $(HDRS)
# qpu_asm*.c は lib/qpu/ の同じ名前のもの（/usr/lib/qpu と共有するアセンブラ）を取り込む
$(foreach f,qpu_asm qpu_asm_opnd,$(f).o $(f).lib.o $(f).stage2.o $(f).san.o): $(wildcard ../lib/qpu/qpu_asm*) ../lib/qpu/monocs_qpu.h

TESTS=$(TEST_SRCS:.c=.exe)

test/host/common.o: test/host/common.c
	$(CC) -o $@ -c $<

$(TESTS): slimcc test/host/common.o

.c.exe:
	$(SHELL) scripts/test_helper.sh ./slimcc $< $@

test: $(TESTS)
	for i in $(TESTS); do echo $$i; ./$$i || exit 1; done
	$(SHELL) scripts/test_driver.sh $(PWD)/slimcc $(CC)
	./slimcc -hashmap-test

# libslimcc（メモリ上でのコンパイル・リンク）と、Linux 上で確かめる slimcc-jit
LIB_SRCS=$(COMMON_SRCS) $(LIB_ONLY)
LIB_OBJS=$(LIB_SRCS:.c=.lib.o)

%.lib.o: %.c $(HDRS)
	$(CC) $(CFLAGS) -DSLIMCC_LIBRARY -c -o $@ $<

slimcc-jit: $(LIB_OBJS) test-a64/jit_main.c test-a64/par_threads.h test/host/common.c
	$(CC) $(CFLAGS) -DSLIMCC_LIBRARY -rdynamic -o $@ test-a64/jit_main.c test/host/common.c $(LIB_OBJS) -ldl -lgcc

# 2 つ以上の関数があれば、いつも手分けする slimcc-jit（gen_jobs.c の試験。test-a64/run.sh の 19。SLIMCC_THREADS=N と使う）
LIB_OBJS_PAR=$(filter-out gen_jobs.lib.o,$(LIB_OBJS)) gen_jobs.par.o

gen_jobs.par.o: gen_jobs.c $(HDRS)
	$(CC) $(CFLAGS) -DSLIMCC_LIBRARY -DPAR_MIN=1 -c -o $@ gen_jobs.c

slimcc-jit-par: $(LIB_OBJS_PAR) test-a64/jit_main.c test/host/common.c
	$(CC) $(CFLAGS) -DSLIMCC_LIBRARY -rdynamic -o $@ test-a64/jit_main.c test/host/common.c $(LIB_OBJS_PAR) -ldl -lgcc

slimcc-jit-par-monocs: $(filter-out platform.lib.o,$(LIB_OBJS_PAR)) platform/monocs.lib.o test-a64/jit_main.c test/host/common.c
	$(CC) $(CFLAGS) -DSLIMCC_LIBRARY -DSLIMCC_JIT_MONOCS -rdynamic -o $@ $(filter-out %.h,$^) -ldl -lgcc

# メモリリークの試験（test-a64/leak_main.c）
slimcc-leak: $(LIB_OBJS_PAR) test-a64/leak_main.c test-a64/par_threads.h
	$(CC) $(CFLAGS) -fno-builtin -DSLIMCC_LIBRARY -rdynamic -o $@ test-a64/leak_main.c $(LIB_OBJS_PAR) -ldl

# 途中で落ちた後の次のコンパイルの試験（test-a64/abort_main.c）
slimcc-abort: $(LIB_OBJS_PAR) test-a64/abort_main.c test-a64/par_threads.h
	$(CC) $(CFLAGS) -DSLIMCC_LIBRARY -rdynamic -Wl,--wrap=zone_malloc,--wrap=zone_calloc,--wrap=zone_realloc,--wrap=slimcc_vformat,--wrap=gen_expr,--wrap=gen_addr,--wrap=malloc,--wrap=calloc,--wrap=realloc \
	    -o $@ test-a64/abort_main.c $(LIB_OBJS_PAR) -ldl

# 作る側（ir_*.c）が、展開する関数の構文木に書かないかの試験（alloc.c の SLIMCC_GUARD_AST。test-a64/run.sh の 18）
OBJS_GUARD=$(OBJS:.o=.guard.o)

%.guard.o: %.c $(HDRS)
	$(CC) $(CFLAGS) -DSLIMCC_GUARD_AST -c -o $@ $<

slimcc-guard: $(OBJS_GUARD)
	$(CC) $(CFLAGS) -o $@ $(OBJS_GUARD) $(LDFLAGS)

# Monocs のプラットフォーム（platform/monocs.c）で動かす slimcc-jit（picolibc のヘッダーとの組み合わせの確認用）
LIB_OBJS_MONOCS=$(filter-out platform.lib.o,$(LIB_OBJS)) platform/monocs.lib.o

slimcc-jit-monocs: $(LIB_OBJS_MONOCS) test-a64/jit_main.c test/host/common.c
	$(CC) $(CFLAGS) -DSLIMCC_LIBRARY -DSLIMCC_JIT_MONOCS -rdynamic -o $@ test-a64/jit_main.c test/host/common.c $(LIB_OBJS_MONOCS) -ldl -lgcc

# Monocs 向けのクロスコンパイラ（Linux で動き、Monocs のプラットフォームで .o を作る。リンクはしない）
OBJS_MONOCS=$(filter-out platform.o,$(OBJS)) platform/monocs.o

slimcc-monocs: $(OBJS_MONOCS)
	$(CC) $(CFLAGS) -o $@ $(OBJS_MONOCS) $(LDFLAGS)

platform/monocs.o: $(HDRS)

# Monocs のカーネル用の静的リンカ（ld.c。make ld-test で GNU ld と比べる）
slimld: $(LD_SRCS) ld.h ld_int.h
	$(CC) $(CFLAGS) -o $@ $(LD_SRCS)

# slimcc-a64: AArch64 向けフロントエンドのテスト（test-a64/run.sh）
.PHONY: test-a64
test-a64: slimcc
	$(SHELL) test-a64/run.sh

# Stage 2

OBJS_S2=$(SRCS:.c=.stage2.o)

$(OBJS_S2): slimcc $(HDRS)

.c.stage2.o:
	./slimcc $(STG2_FLAGS) -o $@ -c $<

slimcc-stage2: $(OBJS_S2)
	./slimcc $(STG2_FLAGS) -o $@ $(OBJS_S2) $(LDFLAGS)

TESTS_S2=$(TEST_SRCS:.c=.stage2.exe)

$(TESTS_S2): slimcc-stage2 test/host/common.o

.c.stage2.exe:
	$(SHELL) scripts/test_helper.sh ./slimcc-stage2 $< $@

test-stage2: $(TESTS_S2)
	for i in $(TESTS_S2); do echo $$i; ./$$i || exit 1; done
	$(SHELL) scripts/test_driver.sh $(PWD)/slimcc-stage2 $(CC)
	./slimcc-stage2 -hashmap-test

# -fsanitize build

OBJS_SAN=$(SRCS:.c=.san.o)

$(OBJS_SAN): $(HDRS)

.c.san.o:
	$(CC) $(SAN_FLAGS) -g -fno-omit-frame-pointer -o $@ -c $<

slimcc-san: $(OBJS_SAN)
	$(CC) $(SAN_FLAGS) -g -fno-omit-frame-pointer -o $@ $(OBJS_SAN)

TESTS_SAN=$(TEST_SRCS:.c=.san.exe)

$(TESTS_SAN): slimcc-san test/host/common.o

.c.san.exe:
	$(SHELL) scripts/test_helper.sh ./slimcc-san $< $@

test-san: $(TESTS_SAN)
	for i in $(TESTS_SAN); do echo $$i; ./$$i || exit 1; done
	$(SHELL) scripts/test_driver.sh $(PWD)/slimcc-san $(CC)
	./slimcc-san -hashmap-test

test-misc: slimcc-san test/host/common.o
	$(SHELL) scripts/test_abi.sh $(PWD)/slimcc-san $(CC)
	$(SHELL) scripts/test_abi.sh $(CC) $(PWD)/slimcc-san
	$(SHELL) scripts/test_include_next.sh $(PWD)/slimcc-san
	FILE=file $(SHELL) scripts/test_linker.sh $(PWD)/slimcc-san

# Misc.

test-all: test test-stage2

format:
	$(CLANG_FORMAT) -i $(SRCS) slimcc.h platform/*.c
	perl -i -p0e 's|\:[ ]+\{\n|: {\n|g' $(SRCS) slimcc.h platform/*.c

clean:
	rm -f slimcc slimcc-stage2 slimcc-san
	rm -f *.o test/*.o test/*.exe test/host/*.o test/abi/*.o

.PHONY: clean test test-stage2 test-all test-san

# slimcc のソースの一覧（test-a64/run.sh・bench.sh が使う）
print-srcs:
	@echo $(SRCS)

.PHONY: print-srcs
