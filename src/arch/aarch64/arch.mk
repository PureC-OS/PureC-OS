# aarch64: пока отдельная сборка (src/arch/aarch64/Makefile), общий kernel_main
# ещё по уши в x86. Компилятор — clang, линкер — ld.lld, асм — .S (только тут).
ARCH_CLANG_TARGET := aarch64-none-elf
ARCH_CROSS :=
ARCH_CC := clang --target=$(ARCH_CLANG_TARGET)
ARCH_LD := ld.lld
ARCH_AR := llvm-ar
ARCH_NM := llvm-nm
ARCH_OBJCOPY := llvm-objcopy
ARCH_COMMON_CFLAGS :=
ARCH_KERNEL_CFLAGS := -mgeneral-regs-only -mcmodel=small
ARCH_USER_CFLAGS := -mcmodel=small
ARCH_LINKER_SCRIPT := $(ROOT_DIR)/src/arch/aarch64/linker.ld
ARCH_EFI_NAME := BOOTAA64.EFI
