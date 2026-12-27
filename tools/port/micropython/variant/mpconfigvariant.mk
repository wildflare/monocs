FROZEN_MANIFEST ?= $(VARIANT_DIR)/manifest.py
MICROPY_PY_THREAD_GIL = 1
MICROPY_PY_FFI = 0
# 文字列の圧縮は、コンパイラが strcmp の長い並びを消せることが前提（slimcc はしない）
MICROPY_ROM_TEXT_COMPRESSION = 0
ifeq ($(MONOCS_HW),1)      # machine の部品（比べる用の Linux 版にはない）
SRC_C += drivers/bus/softspi.c drivers/dht/dht.c
SHARED_SRC_C_EXTRA += runtime/mpirq.c runtime/softtimer.c
endif
