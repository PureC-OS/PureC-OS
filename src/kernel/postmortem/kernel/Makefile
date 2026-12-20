ROOT_DIR ?= $(abspath ../../../..)
include $(ROOT_DIR)/mk/toolchain.mk
include $(ROOT_DIR)/src/kernel/kconfig

PM_REGION_BASE ?= 0x4000000
SRC_DIR := $(ROOT_DIR)/src/kernel/postmortem/kernel
OUT_DIR := $(BIN_DIR)/obj/kernel/postmortem/mini
ELF := $(OUT_DIR)/bugcheck.elf
BIN := $(OUT_DIR)/bugcheck.bin
OBJCOPY := $(CROSS)objcopy

MINI_CFLAGS := -O2 -g -ffreestanding -fno-stack-protector -fno-pic -fno-pie \
	-m64 -mno-red-zone -mcmodel=large -mgeneral-regs-only \
	-fno-omit-frame-pointer -fno-tree-loop-distribute-patterns -Wall -Wextra
OBJECTS := $(OUT_DIR)/entry.o $(OUT_DIR)/mini_kernel.o

.DELETE_ON_ERROR:
.PHONY: all
all: $(BIN)

$(OUT_DIR)/entry.o: $(SRC_DIR)/entry.asm
	@mkdir -p $(@D)
	$(NASM) -f elf64 $< -o $@

$(OUT_DIR)/mini_kernel.o: $(SRC_DIR)/mini_kernel.c $(SRC_DIR)/../pm_abi.h
	@mkdir -p $(@D)
	$(CC) $(MINI_CFLAGS) -c $< -o $@

$(ELF): $(OBJECTS) $(SRC_DIR)/mini.ld $(ROOT_DIR)/src/kernel/kconfig
	$(LD) -nostdlib -T $(SRC_DIR)/mini.ld --defsym=PM_LOAD_ADDR=$(PM_REGION_BASE)+0x1000 -o $@ $(OBJECTS)

$(BIN): $(ELF)
	$(OBJCOPY) -O binary $< $@
	@size=$$(stat -c %s $@); if [ $$size -gt 262144 ]; then echo "bugcheck.bin is $$size bytes, over 256 KiB" >&2; exit 1; fi
