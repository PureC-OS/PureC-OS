# Filesystems.
# Included by src/kernel/Makefile (with FS_KBUILD=1): fills fs-y with the
# built-in sources. Run directly (make -C src/fs): builds the =m modules.
ROOT_DIR ?= $(abspath ../..)
FS_DIR := $(ROOT_DIR)/src/fs

include $(FS_DIR)/Kconfig

fs-y :=
include $(FS_DIR)/vfs/Makefile
include $(FS_DIR)/devfs/Makefile
include $(FS_DIR)/procfs/Makefile
include $(FS_DIR)/sysfs/Makefile
include $(FS_DIR)/tmpfs/Makefile
include $(FS_DIR)/initramfs/Makefile

fs-builtin-only := CONFIG_DEVFS CONFIG_PROC_FS CONFIG_SYSFS CONFIG_TMPFS CONFIG_INITRAMFS
$(foreach k,$(fs-builtin-only),$(if $(filter y,$($(k))),,$(error $(k)=$($(k)): only y is supported for now)))

fs-mod-m :=
fs-mod-$(CONFIG_EXT2_FS) += ext
fs-mod-$(CONFIG_FAT32_FS) += fat
fs-module-only := CONFIG_EXT2_FS CONFIG_FAT32_FS
$(foreach k,$(fs-module-only),$(if $(filter m n,$($(k))),,$(error $(k)=$($(k)): only m or n is supported for now)))

ifeq ($(FS_KBUILD),)
.PHONY: all modules clean
all: modules

modules:
	@for d in $(fs-mod-m); do $(MAKE) -C $(FS_DIR)/$$d || exit 1; done

clean:
	@for d in ext fat; do $(MAKE) -C $(FS_DIR)/$$d clean; done
endif
