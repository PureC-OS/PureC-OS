CROSS ?= x86_64-elf-
KCONFIG             := $(ROOT_DIR)/src/kernel/kconfig
KERNEL_PKG_VERSION  := $(call kernel_option,KERNEL_VERSION)
KERNEL_PKG_RELEASE  := $(call kernel_option,KERNEL_RELEASE)
KERNEL_PKG_FULL     := $(KERNEL_PKG_VERSION)-$(KERNEL_PKG_RELEASE)
KERNEL_PKG_OUT      := $(BIN_DIR)/kernel-pkg
KERNEL_PKG_DIR      := usr/lib/kernel/$(KERNEL_PKG_FULL)
KERNEL_PKG_FILE     := $(KERNEL_PKG_OUT)/kernel-$(KERNEL_PKG_FULL)-x86_64.pkg.tar.gz
KERNEL_PKG_SIGN_KEY ?= $(HOME)/.config/purec-pkg/signing.pem

# В PureC OS программы и ISO не собираем: mkinitcpio берём тот, что уже стоит.
ifeq ($(HOST_OS),PureC)
KERNEL_PKG_NEEDS      := kernel
KERNEL_PKG_MKINITCPIO := $(firstword $(wildcard /sbin/mkinitcpio /usr/sbin/mkinitcpio))
else
KERNEL_PKG_NEEDS      := iso
KERNEL_PKG_MKINITCPIO := $(PROGRAM_DIR)/mkinitcpio
endif

.PHONY: kernel-package
kernel-package: $(KERNEL_PKG_NEEDS)
	@mkdir -p "$(KERNEL_PKG_OUT)/stage"
	rm -f "$(KERNEL_PKG_OUT)"/kernel-*.pkg.tar.gz*
	$(CROSS)strip --strip-debug -o "$(KERNEL_PKG_OUT)/stage/kernel.elf" "$(KERNEL_DIR)/kernel-limine.elf"
	python3 "$(ROOT_DIR)/mk/pkg/mkpkg.py" --name kernel --version $(KERNEL_PKG_FULL) \
		--desc "PureC OS kernel and its modules" -o "$(KERNEL_PKG_OUT)" \
		--file $(KERNEL_PKG_DIR)/kernel.elf="$(KERNEL_PKG_OUT)/stage/kernel.elf" \
		--file $(KERNEL_PKG_DIR)/kconfig="$(KCONFIG)" \
		--file $(KERNEL_PKG_DIR)/manifest.conf="$(ROOT_DIR)/rootfs/etc/kernel/manifest.conf" \
		--file $(KERNEL_PKG_DIR)/mkinitcpio="$(KERNEL_PKG_MKINITCPIO)" \
		$$(for m in $$(cat "$(BIN_DIR)/config/modules.list"); do echo --file "$(KERNEL_PKG_DIR)/modules/$$m.so=$(BIN_DIR)/modules/$$m.so"; done) \
		$(foreach f,crypt.elf crypt.ko acpi.elf acpi.ko,--file $(KERNEL_PKG_DIR)/modules/$(f)="$(BIN_DIR)/modules/$(f)") \
		--hook post-install="$(ROOT_DIR)/mk/kernel/kernel.hook" \
		--hook post-upgrade="$(ROOT_DIR)/mk/kernel/kernel.hook"
	if [ -f "$(KERNEL_PKG_SIGN_KEY)" ]; then python3 "$(ROOT_DIR)/mk/pkg/pkgsign.py" sign "$(KERNEL_PKG_SIGN_KEY)" "$(KERNEL_PKG_FILE)" "$(KERNEL_PKG_FILE).sig"; fi
	@ls -l "$(KERNEL_PKG_OUT)"/kernel-*
