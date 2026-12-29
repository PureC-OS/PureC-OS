---
тип: заметка
тема: ядро
статус: в работе
обновлено: 2026-12-17
суть: '2026-12-17 aarch64 в Dev: веха 1 (UART, исключения, GICv3, таймер) в QEMU РАБОТАЕТ; clang+lld, .S'
раньше: project_arm64_port
---
# Порт на ARM64

2026-11-18 пользователь решил портировать ОС на ARM64. Ветки: PureC-OS-ARM64-Dev (от Dev) → сливается в Dev → Dev в main только при релизе.
На 2026-11-18 origin/main отстаёт от Dev на 270 коммитов и имеет 4 своих — свести перед релизом.

План (мой, принят как направление): сначала вынести x86-специфику в arch/x86_64 с общим интерфейсом (связано с Kconfig по подсистемам, ARCH=), затем aarch64 в QEMU virt (Limine aarch64 UEFI, GIC, generic timer, PSCI, svc, DT+PCIe ECAM), libc asm и загрузчик .so, кросс-тулчейн; Raspberry Pi в последнюю очередь. pkg уже поддерживает Architecture/-any.

**How to apply:** ARM-работа в ветке PureC-OS-ARM64-Dev; регулярно подтягивать в неё Dev.

2026-11-22 (V2.1.0): шаг 1 СДЕЛАН — x86-код в src/arch/x86_64 за src/arch/arch.h (ARCH= в mk, arch_mmu, portio.h), проверено в ВМ. Остаток шага 1: драйверы на портах, syscall_regs/panic_registers, GS-смещения percpu, gdt_current_cpu_id. Дальше aarch64 в QEMU virt.

**2026-12-17 старт aarch64 (решения пользователя):** работаем ПРЯМО В Dev (не в PureC-OS-ARM64-DEV), каталог src/arch/aarch64 (ARCH=aarch64), компилятор clang --target=aarch64-none-elf + ld.lld (стоят на хосте), ассемблер для aarch64 — файлы .S (GAS) ТОЛЬКО в src/arch/aarch64, x86 остаётся на NASM. На хосте есть qemu-system-aarch64, /usr/share/edk2/aarch64/QEMU_EFI.fd, /usr/share/limine/BOOTAA64.EFI.
**2026-12-17 веха 1 ПРОВЕРЕНА в QEMU:** src/arch/aarch64 (start.S SPSel=1 + свой стек, vectors.S, mmu.c окно MMIO в L0 508, PL011, GICv3, CNTV 100 Гц, ramfb), Limine base revision 6 обязателен. make ARCH=aarch64 kernel/qemu, make -C src/arch/aarch64 qemu-headless → bin/aarch64/serial.log. Адреса QEMU virt захардкожены; DTB нет при ACPI-прошивке. Дальше: ACPI/DTB, PMM, vmm, перенос общего ядра.
**2026-12-17:** purec.py: пункт меню 7 «ARM64 test» / `./purec.py arm64` (те же 6 режимов, что Debug: ramfb вместо -vga std, virtio-gpu-pci вместо vmware, TCG, -smp 10 -m 2G, логи в bin/aarch64/), цель `build arm64`. Проверено: лог в файл с -smp 10 доходит до milestone OK.
**2026-12-17 веха 2 ПРОВЕРЕНА:** железо из ACPI (acpi.c: SPCR/MADT/GTDT/FADT; RSDP от Limine приходит HHDM-адресом; таблицы мапить Normal WB — mmu_map_memory; GICR кадры по одному). Адреса QEMU — fallback. Дальше PMM/vmm, перенос общего ядра, SMP через PSCI (HVC на QEMU).
