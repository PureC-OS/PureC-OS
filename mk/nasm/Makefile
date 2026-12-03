ROOT_DIR ?= $(abspath ../..)
include $(ROOT_DIR)/mk/toolchain.mk

NASM_SRC := $(ROOT_DIR)/nasm
BUILD := $(BIN_DIR)/nasm-build
HOSTED := $(LIBC_DIR)/include/hosted
LIBGCC := $(shell $(CC) -print-libgcc-file-name)
PROGRAM_DIR := $(BIN_DIR)/programs

NASM_CFLAGS := $(filter-out -O1 -g,$(USER_CFLAGS)) -O2 -D__unix__ -isystem $(HOSTED)
NASM_LDFLAGS := -nostdlib -static -Wl,-T,$(ROOT_DIR)/linker-userspace.ld -Wl,-S $(BIN_DIR)/lib/crt0.o
NASM_LIBS := -Wl,--start-group $(BIN_DIR)/lib/libpurefs.a $(BIN_DIR)/lib/libpurec.a $(LIBGCC) -Wl,--end-group
LIBS_STAMP := $(BIN_DIR)/lib/libpurec.a $(BIN_DIR)/lib/libpurefs.a $(BIN_DIR)/lib/crt0.o

.NOTPARALLEL:
.PHONY: all clean

all: $(PROGRAM_DIR)/nasm $(PROGRAM_DIR)/ndisasm

$(BUILD)/Makefile: $(NASM_SRC)/configure $(LIBS_STAMP)
	@mkdir -p $(BUILD)
	cd $(BUILD) && $(NASM_SRC)/configure --host=x86_64-elf --build=$$($(NASM_SRC)/autoconf/helpers/config.guess) \
		--prefix=/usr --disable-werror --disable-gdb --disable-pedantic \
		CC="$(CC)" AR="$(AR)" RANLIB="$(CROSS)ranlib" STRIP="$(CROSS)strip" \
		CFLAGS="$(NASM_CFLAGS)" LDFLAGS="$(NASM_LDFLAGS)" LIBS="$(NASM_LIBS)"

$(BUILD)/nasm $(BUILD)/ndisasm: $(BUILD)/Makefile FORCE
	@for l in $(LIBS_STAMP); do [ $(BUILD)/nasm -nt $$l ] || rm -f $(BUILD)/nasm $(BUILD)/ndisasm; done
	$(MAKE) -C $(BUILD) nasm ndisasm

$(PROGRAM_DIR)/%: $(BUILD)/%
	@mkdir -p $(PROGRAM_DIR)
	cp $< $@

.PHONY: FORCE
FORCE:

clean:
	rm -rf $(BUILD) $(PROGRAM_DIR)/nasm $(PROGRAM_DIR)/ndisasm
