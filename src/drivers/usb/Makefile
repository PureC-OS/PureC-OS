ROOT_DIR ?= $(abspath ../../..)
include $(ROOT_DIR)/mk/toolchain.mk

OBJ_DIR := $(BIN_DIR)/obj/drivers/usb
MODULE_DIR := $(BIN_DIR)/modules
XHCI_SO := $(MODULE_DIR)/xhci.so
EHCI_SO := $(MODULE_DIR)/ehci.so

CPPFLAGS += -I$(ROOT_DIR)/src

.PHONY: all module clean
all: module

module: $(XHCI_SO) $(EHCI_SO)

$(OBJ_DIR)/%.o: $(ROOT_DIR)/src/drivers/usb/%.c
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(DEPFLAGS) $(KMOD_SO_CFLAGS) -c $< -o $@

$(XHCI_SO): $(OBJ_DIR)/xhci.o $(KMOD_SO_LDSCRIPT)
	@mkdir -p $(@D)
	$(LD) $(KMOD_SO_LINK) -soname xhci.so -o $@ $(OBJ_DIR)/xhci.o
	@echo "xhci module -> $@"

$(EHCI_SO): $(OBJ_DIR)/ehci.o $(KMOD_SO_LDSCRIPT)
	@mkdir -p $(@D)
	$(LD) $(KMOD_SO_LINK) -soname ehci.so -o $@ $(OBJ_DIR)/ehci.o
	@echo "ehci module -> $@"

clean:
	rm -rf $(OBJ_DIR) $(XHCI_SO) $(EHCI_SO)

-include $(OBJ_DIR)/xhci.d $(OBJ_DIR)/ehci.d
