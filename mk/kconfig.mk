KCONFIG_TOOL   := $(ROOT_DIR)/mk/kconfig/kconfig.py
KCONFIG_CONFIG ?= $(ROOT_DIR)/.config
KCONFIG_OUT    := $(BIN_DIR)/config
KCONFIG_AUTO   := $(KCONFIG_OUT)/auto.conf
KCONFIG_HEADER := $(KCONFIG_OUT)/autoconf.h

KCONFIG_SAVED_GOAL := $(.DEFAULT_GOAL)
.PHONY: kconfig-force
kconfig-force:
$(KCONFIG_AUTO): kconfig-force
	@python3 $(KCONFIG_TOOL) sync --root $(ROOT_DIR) --config $(KCONFIG_CONFIG) --out $(KCONFIG_OUT)
.DEFAULT_GOAL := $(KCONFIG_SAVED_GOAL)

include $(KCONFIG_AUTO)

KERNEL_CFLAGS  += -I$(ROOT_DIR)/include -include $(KCONFIG_HEADER)
KMOD_SO_CFLAGS += -I$(ROOT_DIR)/include -include $(KCONFIG_HEADER)
