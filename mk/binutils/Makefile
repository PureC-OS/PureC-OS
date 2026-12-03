ROOT_DIR ?= $(abspath ../..)
include $(ROOT_DIR)/mk/toolchain.mk

BINUTILS_SRC := $(ROOT_DIR)/binutils
BUILD := $(BIN_DIR)/binutils-build
PROGRAM_DIR := $(BIN_DIR)/programs/binutils
TOOLS := as ld ar ranlib nm objdump objcopy strip readelf size strings addr2line c++filt

PUREC_CC := $(ROOT_DIR)/mk/cross/x86_64-purec-gcc
LIBS_STAMP := $(BIN_DIR)/lib/libpurec.a $(BIN_DIR)/lib/libpurefs.a $(BIN_DIR)/lib/crt0.o $(PUREC_CC)

CONFIGURE_FLAGS := --host=x86_64-elf --target=x86_64-elf \
	--build=$$($(BINUTILS_SRC)/config.guess) \
	--prefix=/usr --with-sysroot=/ --disable-nls --disable-werror \
	--disable-shared --enable-static --disable-plugins --disable-lto \
	--disable-gdb --disable-gdbserver --disable-gprofng --disable-gprof \
	--disable-sim --disable-gold --disable-libctf --disable-readline \
	--without-zstd --without-debuginfod --without-msgpack --without-system-zlib \
	--disable-libdecnumber --disable-multilib --disable-separate-code \
	--enable-new-dtags=no --enable-default-hash-style=sysv

.NOTPARALLEL:
.PHONY: all clean FORCE

all: $(BUILD)/.built
	@mkdir -p $(PROGRAM_DIR)
	cp $(BUILD)/gas/as-new $(PROGRAM_DIR)/as
	cp $(BUILD)/ld/ld-new $(PROGRAM_DIR)/ld
	cp $(BUILD)/binutils/ar $(PROGRAM_DIR)/ar
	cp $(BUILD)/binutils/ranlib $(PROGRAM_DIR)/ranlib
	cp $(BUILD)/binutils/nm-new $(PROGRAM_DIR)/nm
	cp $(BUILD)/binutils/objdump $(PROGRAM_DIR)/objdump
	cp $(BUILD)/binutils/objcopy $(PROGRAM_DIR)/objcopy
	cp $(BUILD)/binutils/strip-new $(PROGRAM_DIR)/strip
	cp $(BUILD)/binutils/readelf $(PROGRAM_DIR)/readelf
	cp $(BUILD)/binutils/size $(PROGRAM_DIR)/size
	cp $(BUILD)/binutils/strings $(PROGRAM_DIR)/strings
	cp $(BUILD)/binutils/addr2line $(PROGRAM_DIR)/addr2line
	cp $(BUILD)/binutils/cxxfilt $(PROGRAM_DIR)/c++filt

$(BUILD)/Makefile: $(BINUTILS_SRC)/configure $(LIBS_STAMP)
	@mkdir -p $(BUILD)
	cd $(BUILD) && $(BINUTILS_SRC)/configure $(CONFIGURE_FLAGS) \
		CC="$(PUREC_CC)" AR="$(AR)" RANLIB="$(CROSS)ranlib" NM="$(CROSS)nm" STRIP="$(CROSS)strip" \
		CFLAGS="-O2" LDFLAGS="-Wl,-S" \
		CC_FOR_BUILD=gcc CFLAGS_FOR_BUILD=-O2 LDFLAGS_FOR_BUILD= \
		MAKEINFO=true

$(BUILD)/.built: $(BUILD)/Makefile FORCE
	$(MAKE) -C $(BUILD) MAKEINFO=true all-gas all-ld all-binutils
	@touch $@

FORCE:

clean:
	rm -rf $(BUILD) $(PROGRAM_DIR)
