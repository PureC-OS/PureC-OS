# Внутри самой PureC OS компилятор родной и зовётся просто gcc, без приставки.
# export нужен, чтобы пустой CROSS дошёл и до вложенных make.
HOST_OS := $(shell uname -s)
ifeq ($(HOST_OS),PureC)
export CROSS ?=
endif

include mk/main.mk
include mk/kernel-package.mk
