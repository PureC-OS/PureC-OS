ROOT_DIR ?= $(abspath $(CURDIR))
include $(ROOT_DIR)/mk/toolchain.mk
include $(ROOT_DIR)/mk/kconfig.mk

CRYPT_DIR ?= $(ROOT_DIR)/libxcrypt
KMOD_OBJ := $(BIN_DIR)/obj/modules
KMOD_DIR := $(BIN_DIR)/modules
KMOD_LIST := $(KCONFIG_OUT)/modules.list

include $(ROOT_DIR)/src/fs/Kbuild
include $(ROOT_DIR)/src/io/storage/Kbuild
include $(ROOT_DIR)/src/drivers/Kbuild

.PHONY: all
all: $(kmod-m:%=$(KMOD_DIR)/%.so)
	@mkdir -p $(dir $(KMOD_LIST))
	@printf '%s\n' $(kmod-m) > $(KMOD_LIST)

define KMOD_RULES
$(1)-objs := $$($(1)-y:%.c=$(KMOD_OBJ)/$(1)/%.o)

$(KMOD_OBJ)/$(1)/%.o: $(ROOT_DIR)/src/%.c
	@mkdir -p $$(@D)
	$$(CC) $$(CPPFLAGS) $$($(1)-cppflags) $$(DEPFLAGS) $$(KMOD_SO_CFLAGS) -c $$< -o $$@

$(KMOD_OBJ)/$(1)/libxcrypt/%.o: $(CRYPT_DIR)/%.c
	@mkdir -p $$(@D)
	$$(CC) $$(CPPFLAGS) $$($(1)-cppflags) $$(DEPFLAGS) $$(KMOD_SO_CFLAGS) -c $$< -o $$@

$(KMOD_DIR)/$(1).so: $$($(1)-objs) $(KMOD_SO_LDSCRIPT)
	@mkdir -p $$(@D)
	$$(LD) $$(KMOD_SO_LINK) -soname $(1).so -o $$@ $$($(1)-objs)
	@echo "$(1) module -> $$@"

-include $$($(1)-objs:.o=.d)
endef

$(foreach m,$(kmod-m),$(eval $(call KMOD_RULES,$(m))))
