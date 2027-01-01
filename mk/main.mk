ROOT_DIR := $(CURDIR)
ARCH ?= x86_64
include $(ROOT_DIR)/src/arch/$(ARCH)/arch.mk

BIN_DIR             ?= $(ROOT_DIR)/bin
override BIN_DIR    := $(abspath $(BIN_DIR))
KERNEL_DIR          := $(BIN_DIR)/kernel
PROGRAM_DIR         := $(BIN_DIR)/programs
ISO_ROOT            := $(BIN_DIR)/iso_root
ISO_IMAGE           := $(BIN_DIR)/purec_limine.iso
LIMINE_CONFIG       := $(BIN_DIR)/staged/limine.conf

LIBC_DIR            := $(ROOT_DIR)/PureC-LibC
CRYPT_DIR           := $(ROOT_DIR)/libxcrypt
ACPI_DIR            := $(ROOT_DIR)/acpi
CRYPT_BUILD         ?= $(CRYPT_DIR)/build
ACPI_BUILD          ?= $(ACPI_DIR)/build/obj
export CRYPT_BUILD ACPI_BUILD

export ROOT_DIR BIN_DIR

# Значение из src/kernel/kconfig силами самого make: sed в PureC OS нет.
# Годится только для значений без пробелов.
kernel_option = $(patsubst $(1)=%,%,$(filter $(1)=%,$(file < $(ROOT_DIR)/src/kernel/kconfig)))

.DEFAULT_GOAL := all
.PHONY: all libraries programs stage kernel io iso clean help

all: iso

SYSCALL_TBL := $(ROOT_DIR)/src/arch/$(ARCH)/entry/syscalls/syscall_64.tbl

syscalls:
	python3 mk/syscalltbl.py $(SYSCALL_TBL) \
		--nr include/uapi/kernel/syscall_nr.h \
		--proto src/kernel/syscall/syscall_table.h \
		--table src/arch/$(ARCH)/entry/syscall_table.c

headers: syscalls
	@sh mk/headers.sh install include/uapi $(LIBC_DIR)/include/purec/abi

check-abi: syscalls
	@sh mk/headers.sh check include/uapi $(LIBC_DIR)/include/purec/abi

.PHONY: headers check-abi syscalls

KCONFIG_CONFIG ?= $(ROOT_DIR)/.config

menuconfig defconfig olddefconfig:
	@python3 mk/kconfig/kconfig.py $@ --root "$(ROOT_DIR)" --config "$(KCONFIG_CONFIG)"

.PHONY: menuconfig defconfig olddefconfig

libraries: headers
	$(MAKE) -C $(LIBC_DIR)
	$(MAKE) -C src/libfs

programs: libraries
	$(MAKE) -C programs/PureC-OS-Core-Programs

stage: programs
	python3 $(ROOT_DIR)/mk/stage_core.py --root "$(ROOT_DIR)" --bin "$(BIN_DIR)" --stage "$(BIN_DIR)/stage"

io:
	$(MAKE) -C src/io

ifeq ($(ARCH),aarch64)
kernel:
	$(MAKE) -C src/arch/aarch64

qemu:
	$(MAKE) -C src/arch/aarch64 qemu

.PHONY: qemu
else
kernel:
	@test -f "$(CRYPT_DIR)/src/sha512.c" || \
	  { echo "ERROR: libxcrypt/ not found. Run: ./purec.py setup"; exit 1; }
	@test -f "$(ACPI_DIR)/src/acpi.c" || \
	  { echo "ERROR: acpi/ not found. Run: ./purec.py setup"; exit 1; }
	$(MAKE) -C src/io
	$(MAKE) -C src/kernel
	$(MAKE) -f mk/kmod.mk
	$(MAKE) -C $(CRYPT_DIR)             module BUILD=$(CRYPT_BUILD)
	$(MAKE) -C $(CRYPT_DIR)             BIN_DIR=$(BIN_DIR) BUILD=$(CRYPT_BUILD)
	@mkdir -p $(BIN_DIR)/lib
	cp $(CRYPT_BUILD)/libpurecrypt.a $(BIN_DIR)/lib/libpurecrypt.a
	$(MAKE) -C $(ACPI_DIR)              module BUILD=$(ACPI_BUILD)
endif

ISO_KERNEL_VERSION := $(call kernel_option,KERNEL_VERSION)

iso: kernel programs stage
	@set -eu; \
	limine_share=""; \
	for candidate in /usr/share/limine /tmp/limine-pkg/usr/share/limine; do \
		if [ -f "$$candidate/limine-bios-cd.bin" ]; then limine_share="$$candidate"; break; fi; \
	done; \
	limine_bin=""; \
	for candidate in /usr/bin/limine /tmp/limine-pkg/usr/bin/limine; do \
		if [ -x "$$candidate" ]; then limine_bin="$$candidate"; break; fi; \
	done; \
	if [ -z "$$limine_share" ] || [ -z "$$limine_bin" ]; then \
		echo "ERROR: Limine not found in /usr or /tmp/limine-pkg" >&2; exit 1; \
	fi; \
	rm -rf "$(ISO_ROOT)"; \
	mkdir -p "$(ISO_ROOT)/boot/limine" "$(ISO_ROOT)/EFI/BOOT" \
		"$(ISO_ROOT)/bin/program" "$(ISO_ROOT)/lib/modules/$(ISO_KERNEL_VERSION)" \
		"$(ISO_ROOT)/lib/firmware"; \
	command -v python3 >/dev/null || { echo "python3 required (mk/gen_assets.py)" >&2; exit 1; }; \
	python3 "$(ROOT_DIR)/mk/gen_assets.py" --root "$(ROOT_DIR)" --iso "$(ISO_ROOT)" --staged "$(BIN_DIR)/staged" --modules "$(BIN_DIR)/modules" --module-list "$(BIN_DIR)/config/modules.list" --stage "$(BIN_DIR)/stage"; \
	cp "$(KERNEL_DIR)/kernel-limine.elf"    "$(ISO_ROOT)/boot/kernel.elf"; \
	cp "$(KERNEL_DIR)/kernel-fallback.elf"  "$(ISO_ROOT)/boot/kernel-fallback.elf"; \
	[ -f "$(KERNEL_DIR)/kernel.map" ] && cp "$(KERNEL_DIR)/kernel.map" "$(ISO_ROOT)/boot/kernel.map" || true; \
	for mod in crypt acpi; do \
		for ext in elf ko; do \
			f="$(BIN_DIR)/modules/$$mod.$$ext"; \
			[ -f "$$f" ] && cp "$$f" "$(ISO_ROOT)/lib/modules/$$mod.$$ext" || true; \
		done; \
	done; \
	for mod in $$(cat "$(BIN_DIR)/config/modules.list"); do \
		cp "$(BIN_DIR)/modules/$$mod.so" "$(ISO_ROOT)/lib/modules/$(ISO_KERNEL_VERSION)/"; \
	done; \
	cp "$$limine_share/$(ARCH_EFI_NAME)"              "$(ISO_ROOT)/EFI/BOOT/$(ARCH_EFI_NAME)"; \
	sh "$(ROOT_DIR)/mk/make_esp_image.sh" "$(ISO_ROOT)" "$(ISO_ROOT)/boot/esp.img"; \
	cp "$(LIMINE_CONFIG)"                        "$(ISO_ROOT)/boot/limine/limine.conf"; \
	cp "$(LIMINE_CONFIG)"                        "$(ISO_ROOT)/limine.conf"; \
	cp "$$limine_share/limine-bios.sys"          "$(ISO_ROOT)/boot/limine/"; \
	cp "$$limine_share/limine-bios-cd.bin"       "$(ISO_ROOT)/boot/limine/"; \
	cp "$$limine_share/limine-uefi-cd.bin"       "$(ISO_ROOT)/boot/limine/"; \
	cp "$$limine_share/$(ARCH_EFI_NAME)"              "$(ISO_ROOT)/EFI/BOOT/$(ARCH_EFI_NAME)"; \
	[ -f "$$limine_share/BOOTIA32.EFI" ] && cp "$$limine_share/BOOTIA32.EFI" "$(ISO_ROOT)/EFI/BOOT/" || true; \
	xorriso -as mkisofs \
		-b boot/limine/limine-bios-cd.bin -no-emul-boot -boot-load-size 4 -boot-info-table \
		--efi-boot boot/limine/limine-uefi-cd.bin -efi-boot-part --efi-boot-image \
		--protective-msdos-label "$(ISO_ROOT)" -o "$(ISO_IMAGE)"; \
	"$$limine_bin" bios-install "$(ISO_IMAGE)"; \
	echo "ISO created: $(ISO_IMAGE)"

clean:
	$(MAKE) -C src/kernel      clean 2>/dev/null || true
	$(MAKE) -C $(LIBC_DIR)     clean 2>/dev/null || true
	$(MAKE) -C src/libfs       clean 2>/dev/null || true
	$(MAKE) -C programs/PureC-OS-Core-Programs clean 2>/dev/null || true
	$(MAKE) -C src/io          clean 2>/dev/null || true
	$(MAKE) -C src/fs          clean 2>/dev/null || true
	$(MAKE) -C src/io/storage  clean 2>/dev/null || true
	$(MAKE) -C src/drivers/usb clean 2>/dev/null || true
	rm -rf $(BIN_DIR)/iso_root $(BIN_DIR)/staged $(BIN_DIR)/stage
	@echo "Clean done."

help:
	@echo ""
	@echo "  make                build kernel + core programs + ISO"
	@echo "  make menuconfig     choose drivers and kernel options (.config)"
	@echo "  make defconfig      write .config with the default options"
	@echo "  make olddefconfig   update .config after new options appear"
	@echo "  make kernel         build the kernel, drivers and modules"
	@echo "  make libraries      build libc and libfs"
	@echo "  make programs       build the core command line programs"
	@echo "  make stage          lay out the core root file system in bin/stage"
	@echo "  make iso            assemble the ISO image"
	@echo "  make syscalls       regenerate the system call tables"
	@echo "  make headers        copy the ABI headers (include/uapi) into libc"
	@echo "  make check-abi      check that libc has the same ABI headers"
	@echo "  make clean          remove build artefacts"
	@echo ""
