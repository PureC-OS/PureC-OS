ROOT_DIR ?= $(abspath ../../..)
include $(ROOT_DIR)/mk/toolchain.mk

OBJ_DIR := $(BIN_DIR)/obj/fs/ext2
MODULE_DIR := $(BIN_DIR)/modules
TARGET_SO := $(MODULE_DIR)/ext2.so

SOURCES := block.c bcache.c super.c inode.c dir.c file.c format.c meta.c ext2.c debug.c vfs_ops.c ext2_module.c
SO_OBJ_DIR := $(OBJ_DIR)/pic
SO_OBJECTS := $(SOURCES:%.c=$(SO_OBJ_DIR)/%.o)
SO_DEPS := $(SO_OBJECTS:.o=.d)

CPPFLAGS += -I$(ROOT_DIR)/src

.PHONY: all clean
all: $(TARGET_SO)

$(SO_OBJ_DIR)/%.o: $(ROOT_DIR)/src/fs/ext/ext2/%.c
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(DEPFLAGS) $(KMOD_SO_CFLAGS) -c $< -o $@

$(TARGET_SO): $(SO_OBJECTS) $(KMOD_SO_LDSCRIPT)
	@mkdir -p $(@D)
	$(LD) $(KMOD_SO_LINK) -soname ext2.so -o $@ $(SO_OBJECTS)
	@echo "ext2 module -> $@"

clean:
	rm -rf $(OBJ_DIR) $(TARGET_SO)

-include $(SO_DEPS)
