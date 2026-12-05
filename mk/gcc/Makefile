ROOT_DIR ?= $(abspath ../..)
include $(ROOT_DIR)/mk/toolchain.mk

GCC_SRC := $(ROOT_DIR)/gcc
BUILD := $(BIN_DIR)/gcc-build
PROGRAM_DIR := $(BIN_DIR)/programs/gcc
JOBS ?= $(shell nproc)

PUREC_CC := $(ROOT_DIR)/mk/cross/x86_64-purec-gcc
PUREC_CXX := $(ROOT_DIR)/mk/cross/x86_64-purec-g++
LIBS_STAMP := $(BIN_DIR)/lib/libpurec.a $(BIN_DIR)/lib/libpurefs.a $(BIN_DIR)/lib/crt0.o \
	$(BIN_DIR)/cxx-stage/lib/libc++.a $(PUREC_CC) $(PUREC_CXX)

CONFIGURE_FLAGS := --build=$$($(GCC_SRC)/config.guess) --host=x86_64-elf --target=x86_64-elf \
	--prefix=/usr --libexecdir=/usr/libexec --with-sysroot=/ --with-native-system-header-dir=/usr/include \
	--with-gnu-as --with-gnu-ld --with-as=/usr/bin/as --with-ld=/usr/bin/ld \
	--enable-languages=c,c++ --with-gxx-include-dir=/usr/include/c++/v1 --enable-initfini-array --disable-bootstrap --disable-nls --disable-multilib \
	--disable-shared --enable-static --disable-host-pie --disable-host-shared \
	--disable-lto --disable-plugin --without-isl --without-zstd \
	--disable-libssp --disable-libquadmath --disable-libgomp --disable-libatomic \
	--disable-libsanitizer --disable-libvtv --disable-libstdcxx --enable-threads=single \
	--disable-werror

CONFIGURE_TOOLS := CC="$(PUREC_CC)" CXX="$(PUREC_CXX)" \
	AR="$(CROSS)ar" RANLIB="$(CROSS)ranlib" NM="$(CROSS)nm" STRIP="$(CROSS)strip" \
	CFLAGS="-O2" CXXFLAGS="-O2" LDFLAGS="-Wl,-S" \
	CC_FOR_BUILD=gcc CXX_FOR_BUILD=g++ CFLAGS_FOR_BUILD=-O2 CXXFLAGS_FOR_BUILD=-O2 \
	CC_FOR_TARGET=$(CROSS)gcc AR_FOR_TARGET=$(CROSS)ar AS_FOR_TARGET=$(CROSS)as \
	LD_FOR_TARGET=$(CROSS)ld NM_FOR_TARGET=$(CROSS)nm RANLIB_FOR_TARGET=$(CROSS)ranlib \
	OBJDUMP_FOR_TARGET=$(CROSS)objdump STRIP_FOR_TARGET=$(CROSS)strip \
	MAKEINFO=true

.NOTPARALLEL:
.PHONY: all clean FORCE

all: $(BUILD)/.built
	@mkdir -p $(PROGRAM_DIR)
	cp $(BUILD)/gcc/xgcc $(PROGRAM_DIR)/gcc
	cp $(BUILD)/gcc/cc1 $(PROGRAM_DIR)/cc1
	cp $(BUILD)/gcc/collect2 $(PROGRAM_DIR)/collect2
	cp $(BUILD)/gcc/cpp $(PROGRAM_DIR)/cpp
	cp $(BUILD)/gcc/xg++ $(PROGRAM_DIR)/g++
	cp $(BUILD)/gcc/cc1plus $(PROGRAM_DIR)/cc1plus
	printf 'GROUP ( -lc++ -lc++abi -lunwind )\n' > $(PROGRAM_DIR)/libstdc++.a
	rm -f $(PROGRAM_DIR)/libm.a && $(AR) rcs $(PROGRAM_DIR)/libm.a

$(BUILD)/Makefile: $(GCC_SRC)/configure $(LIBS_STAMP)
	@mkdir -p $(BUILD)
	cd $(BUILD) && $(GCC_SRC)/configure $(CONFIGURE_FLAGS) $(CONFIGURE_TOOLS)

$(BUILD)/.built: $(BUILD)/Makefile FORCE
	$(MAKE) -C $(BUILD) -j$(JOBS) MAKEINFO=true all-gcc
	@touch $@

FORCE:

clean:
	rm -rf $(BUILD) $(PROGRAM_DIR)
