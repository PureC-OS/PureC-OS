ROOT_DIR ?= $(abspath ../../..)
include $(ROOT_DIR)/mk/toolchain.mk

OBJ_DIR := $(BIN_DIR)/obj/io/storage
MODULE_DIR := $(BIN_DIR)/modules
AHCI_SO := $(MODULE_DIR)/ahci.so
ATA_SO := $(MODULE_DIR)/ata.so

CPPFLAGS += -I$(ROOT_DIR)/src

.PHONY: all module clean
all: module

module: $(AHCI_SO) $(ATA_SO)

$(OBJ_DIR)/%.o: $(ROOT_DIR)/src/io/storage/%.c
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(DEPFLAGS) $(KMOD_SO_CFLAGS) -c $< -o $@

$(AHCI_SO): $(OBJ_DIR)/ahci.o $(KMOD_SO_LDSCRIPT)
	@mkdir -p $(@D)
	$(LD) $(KMOD_SO_LINK) -soname ahci.so -o $@ $(OBJ_DIR)/ahci.o
	@echo "ahci module -> $@"

$(ATA_SO): $(OBJ_DIR)/ata_pio.o $(KMOD_SO_LDSCRIPT)
	@mkdir -p $(@D)
	$(LD) $(KMOD_SO_LINK) -soname ata.so -o $@ $(OBJ_DIR)/ata_pio.o
	@echo "ata module -> $@"

clean:
	rm -rf $(OBJ_DIR) $(AHCI_SO) $(ATA_SO)

-include $(OBJ_DIR)/ahci.d $(OBJ_DIR)/ata_pio.d
