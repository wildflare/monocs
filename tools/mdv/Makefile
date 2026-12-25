# mdv: マークダウンを端末で読む。Linux でも、Windows（MSYS2 の MINGW64 のシェル）でも、同じ make で作れる
#   make            mdv（Windows なら mdv.exe）
#   make install    ~/.local/bin に入れる（Linux）
# Windows で要るもの: pacman -S --needed make mingw-w64-x86_64-gcc
# Windows かどうかは、コンパイラの向き先で決める（CC=x86_64-w64-mingw32-gcc で、Linux からも mdv.exe を作れる）
CC := gcc
CFLAGS := -std=gnu2x -O2 -D_GNU_SOURCE
SRCS := $(wildcard src/*.c lib/*.c)
MACHINE := $(shell $(CC) -dumpmachine)

ifneq ($(findstring mingw,$(MACHINE)),)
PROG := mdv.exe
SRCS := $(filter-out src/tty.c,$(SRCS)) win/tty.c win/win.c
CFLAGS += -DUNICODE -include win/win.h
LDFLAGS := -static -s
WINDRES := $(patsubst %gcc,%windres,$(CC))
RES := build/res.o
else
PROG := mdv
endif
OBJS := $(patsubst %.c,build/%.o,$(SRCS)) $(RES)

$(PROG): $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $^ -lm

build/%.o: %.c $(wildcard src/*.h lib/*.h win/*.h)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -Ilib -c -o $@ $<

build/res.o: win/mdv.rc win/mdv.manifest
	@mkdir -p $(@D)
	$(WINDRES) -Iwin $< $@

install: $(PROG)
	install -D -m 755 $(PROG) $(HOME)/.local/bin/$(PROG)

clean:
	rm -rf build mdv mdv.exe

.PHONY: install clean
