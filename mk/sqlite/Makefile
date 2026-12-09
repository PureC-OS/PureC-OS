ROOT_DIR ?= $(abspath ../..)
include $(ROOT_DIR)/mk/toolchain.mk

SQLITE_SRC := $(ROOT_DIR)/sqlite
BUILD := $(BIN_DIR)/sqlite-build
STAGE := $(BIN_DIR)/sqlite-stage
PURE_CC := $(ROOT_DIR)/mk/cross/x86_64-purec-gcc
PROGRAM_DIR := $(BIN_DIR)/programs

SQLITE_DEFS := -DSQLITE_THREADSAFE=1 -DSQLITE_OMIT_LOAD_EXTENSION \
	-DSQLITE_MAX_MMAP_SIZE=0 -DSQLITE_ENABLE_FTS5 -DSQLITE_ENABLE_JSON1 \
	-DSQLITE_ENABLE_MATH_FUNCTIONS -DHAVE_USLEEP=1 -DHAVE_LOCALTIME_R=1
SQLITE_CFLAGS := -O2 -g $(SQLITE_DEFS)

.PHONY: all clean

all: $(STAGE)/lib/libsqlite3.a $(PROGRAM_DIR)/sqlite3

$(BUILD)/sqlite3.o: $(SQLITE_SRC)/sqlite3.c
	@mkdir -p $(BUILD)
	$(PURE_CC) $(SQLITE_CFLAGS) -c $< -o $@

$(STAGE)/lib/libsqlite3.a: $(BUILD)/sqlite3.o
	@mkdir -p $(STAGE)/lib $(STAGE)/include
	rm -f $@
	$(AR) rcs $@ $<
	install -m 644 $(SQLITE_SRC)/sqlite3.h $(SQLITE_SRC)/sqlite3ext.h $(STAGE)/include/

$(PROGRAM_DIR)/sqlite3: $(SQLITE_SRC)/shell.c $(STAGE)/lib/libsqlite3.a
	@mkdir -p $(PROGRAM_DIR)
	$(PURE_CC) $(SQLITE_CFLAGS) -I$(SQLITE_SRC) $< $(STAGE)/lib/libsqlite3.a -o $@
	$(CROSS)strip $@

clean:
	rm -rf $(BUILD) $(STAGE) $(PROGRAM_DIR)/sqlite3
