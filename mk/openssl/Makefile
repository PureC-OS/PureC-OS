ROOT_DIR ?= $(abspath ../..)
include $(ROOT_DIR)/mk/toolchain.mk

OPENSSL_SRC := $(ROOT_DIR)/openssl
BUILD := $(BIN_DIR)/openssl-build
STAGE := $(BIN_DIR)/ns-stage
HOSTED := $(LIBC_DIR)/include/hosted
LIBGCC := $(shell $(CC) -print-libgcc-file-name)
PROGRAM_DIR := $(BIN_DIR)/programs

OPENSSL_CPPFLAGS := -isystem $(HOSTED)
OPENSSL_LDFLAGS := -Wl,-T,$(ROOT_DIR)/linker-userspace.ld -Wl,-S $(BIN_DIR)/lib/crt0.o
OPENSSL_LIBS := -Wl,--start-group $(BIN_DIR)/lib/libpurefs.a $(BIN_DIR)/lib/libpurec.a $(LIBGCC) -Wl,--end-group

OPENSSL_OPTS := no-shared no-module no-dso no-async no-ktls \
	no-tests no-docs no-uplink no-secure-memory \
	--prefix=/usr --openssldir=/etc/ssl --libdir=lib

.NOTPARALLEL:
.PHONY: all configure clean

all: $(BUILD)/Makefile
	$(MAKE) -C $(BUILD) build_libs
	$(MAKE) -C $(BUILD) build_programs
	@mkdir -p $(STAGE)/lib $(STAGE)/include $(PROGRAM_DIR)
	@mkdir -p $(STAGE)/include/openssl
	install -m 644 $(BUILD)/libcrypto.a $(BUILD)/libssl.a $(STAGE)/lib/
	install -m 644 $(OPENSSL_SRC)/include/openssl/*.h $(BUILD)/include/openssl/*.h $(STAGE)/include/openssl/
	install -m 755 $(BUILD)/apps/openssl $(PROGRAM_DIR)/openssl

configure $(BUILD)/Makefile: $(ROOT_DIR)/mk/openssl/purec.conf
	@mkdir -p $(BUILD)
	cd $(BUILD) && $(OPENSSL_SRC)/Configure purec-x86_64 \
		--config=$(ROOT_DIR)/mk/openssl/purec.conf \
		$(OPENSSL_OPTS) \
		CPPFLAGS="$(OPENSSL_CPPFLAGS)" \
		LDFLAGS="$(OPENSSL_LDFLAGS)" \
		LDLIBS="$(OPENSSL_LIBS)"

clean:
	rm -rf $(BUILD)
