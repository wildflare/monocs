FROZEN_MANIFEST ?= $(VARIANT_DIR)/manifest.py
MICROPY_PY_THREAD_GIL = 1
MICROPY_PY_FFI = 0
# 文字列の圧縮は、コンパイラが strcmp の長い並びを消せることが前提（slimcc はしない）
MICROPY_ROM_TEXT_COMPRESSION = 0
