ROOT_DIR ?= $(abspath ../../..)
BIN_DIR ?= $(ROOT_DIR)/bin
ARCH := aarch64
include $(ROOT_DIR)/src/arch/aarch64/arch.mk

OUT := $(BIN_DIR)/aarch64
OBJ := $(OUT)/obj
KERNEL := $(OUT)/kernel.elf
ESP := $(OUT)/esp

CC := $(ARCH_CC)
LD := $(ARCH_LD)

CFLAGS := -std=gnu11 -O1 -g -ffreestanding -fno-stack-protector -fno-pic \
	-fno-omit-frame-pointer $(ARCH_KERNEL_CFLAGS) -Wall -Wextra \
	-I$(ROOT_DIR)/src -MMD -MP \
	-ffile-prefix-map=$(ROOT_DIR)/src/=src/
ASFLAGS := -g -I$(ROOT_DIR)/src -MMD -MP
LDFLAGS := -nostdlib -static -z max-page-size=0x1000 -T linker.ld

C_SOURCES := boot/boot.c console.c fbcon.c mem.c mmu.c acpi.c exceptions.c gic.c timer.c
S_SOURCES := start.S vectors.S
# Общие файлы ядра, которые уже не зависят от архитектуры.
SHARED_SOURCES := drivers/display/vt_font.c
OBJECTS := $(C_SOURCES:%.c=$(OBJ)/%.o) $(S_SOURCES:%.S=$(OBJ)/%.S.o) $(SHARED_SOURCES:%.c=$(OBJ)/shared/%.o)

QEMU ?= qemu-system-aarch64
QEMU_FIRMWARE ?= /usr/share/edk2/aarch64/QEMU_EFI.fd
LIMINE_SHARE ?= /usr/share/limine
QEMU_FLAGS := -M virt,gic-version=3 -cpu cortex-a72 -smp 1 -m 1G \
	-bios $(QEMU_FIRMWARE) -device ramfb -no-reboot \
	-device qemu-xhci -device usb-kbd -device usb-tablet \
	-drive file=fat:rw:$(ESP),format=raw,if=virtio

.PHONY: all esp qemu qemu-headless clean

all: $(KERNEL)

$(KERNEL): $(OBJECTS) linker.ld
	@mkdir -p $(@D)
	$(LD) $(LDFLAGS) -o $@ $(OBJECTS)

$(OBJ)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(OBJ)/shared/%.o: $(ROOT_DIR)/src/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(OBJ)/%.S.o: %.S
	@mkdir -p $(@D)
	$(CC) $(ASFLAGS) -c $< -o $@

esp: $(KERNEL) limine.conf
	@mkdir -p $(ESP)/EFI/BOOT $(ESP)/boot
	cp $(LIMINE_SHARE)/BOOTAA64.EFI $(ESP)/EFI/BOOT/BOOTAA64.EFI
	cp limine.conf $(ESP)/limine.conf
	cp $(KERNEL) $(ESP)/boot/kernel.elf

# С окном (ramfb виден в окне QEMU), serial в терминал.
qemu: esp
	$(QEMU) $(QEMU_FLAGS) -serial stdio

# Без окна: serial в файл $(OUT)/serial.log, для автопроверки.
qemu-headless: esp
	$(QEMU) $(QEMU_FLAGS) -display none -serial file:$(OUT)/serial.log

clean:
	rm -rf $(OUT)

-include $(OBJECTS:.o=.d)
