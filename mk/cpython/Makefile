ROOT_DIR ?= $(abspath ../..)
include $(ROOT_DIR)/mk/toolchain.mk

CPYTHON_SRC := $(ROOT_DIR)/cpython
BUILD := $(BIN_DIR)/cpython-build
STAGE := $(BIN_DIR)/cpython-stage
BUILD_PYTHON ?= $(shell command -v python3.14)

SQLITE_STAGE := $(BIN_DIR)/sqlite-stage

CPYTHON_ENV := PKG_CONFIG=/bin/false MODULE_BUILDTYPE=static \
	LIBSQLITE3_CFLAGS="-I$(SQLITE_STAGE)/include" \
	LIBSQLITE3_LIBS="$(SQLITE_STAGE)/lib/libsqlite3.a" \
	CONFIG_SITE=$(ROOT_DIR)/mk/cpython/config.site \
	CC=$(ROOT_DIR)/mk/cross/x86_64-purec-gcc AR=$(AR) \
	RANLIB=$(CROSS)ranlib READELF=$(CROSS)readelf

CPYTHON_OPTS := --host=x86_64-pc-linux-musl --build=x86_64-pc-linux-gnu \
	--with-build-python=$(BUILD_PYTHON) --disable-shared --prefix=/usr \
	--without-ensurepip --disable-test-modules --without-mimalloc --with-libm=no

.PHONY: all configure install clean

all: $(BUILD)/Makefile
	$(MAKE) -C $(BUILD)

install: all
	$(MAKE) -C $(BUILD) install DESTDIR=$(STAGE)

configure $(BUILD)/Makefile: $(ROOT_DIR)/mk/cpython/config.site $(SQLITE_STAGE)/lib/libsqlite3.a
	@mkdir -p $(BUILD)
	cd $(BUILD) && $(CPYTHON_ENV) $(CPYTHON_SRC)/configure $(CPYTHON_OPTS)

clean:
	rm -rf $(BUILD) $(STAGE)
