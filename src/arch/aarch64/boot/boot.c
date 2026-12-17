#include "../include/aarch64.h"
#include "../../x86_64/boot/limine.h"

/* Пока адреса железа QEMU virt захардкожены, следующим шагом — из DTB. */
#define QEMU_VIRT_PL011 0x09000000ull
#define QEMU_VIRT_GICD 0x08000000ull
#define QEMU_VIRT_GICR 0x080a0000ull

__attribute__((used, section(".requests_start_marker")))
static volatile LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".requests")))
static volatile LIMINE_BASE_REVISION(6);

__attribute__((used, section(".requests")))
static volatile struct limine_hhdm_request hhdm_request = { .id = LIMINE_HHDM_REQUEST, .revision = 0 };

__attribute__((used, section(".requests")))
static volatile struct limine_kernel_address_request kaddr_request = { .id = LIMINE_KERNEL_ADDRESS_REQUEST, .revision = 0 };

__attribute__((used, section(".requests")))
static volatile struct limine_memmap_request memmap_request = { .id = LIMINE_MEMMAP_REQUEST, .revision = 0 };

__attribute__((used, section(".requests")))
static volatile struct limine_framebuffer_request fb_request = { .id = LIMINE_FRAMEBUFFER_REQUEST, .revision = 0 };

__attribute__((used, section(".requests")))
static volatile struct limine_dtb_request dtb_request = { .id = LIMINE_DTB_REQUEST, .revision = 0 };

__attribute__((used, section(".requests_end_marker")))
static volatile LIMINE_REQUESTS_END_MARKER;

struct aarch64_boot_info boot_info;

static const char *memmap_type_name(uint64_t type)
{
    switch (type) {
    case LIMINE_MEMMAP_USABLE: return "usable";
    case LIMINE_MEMMAP_RESERVED: return "reserved";
    case LIMINE_MEMMAP_ACPI_RECLAIMABLE: return "acpi-reclaimable";
    case LIMINE_MEMMAP_ACPI_NVS: return "acpi-nvs";
    case LIMINE_MEMMAP_BAD_MEMORY: return "bad";
    case LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE: return "bootloader-reclaimable";
    case LIMINE_MEMMAP_KERNEL_AND_MODULES: return "kernel+modules";
    case LIMINE_MEMMAP_FRAMEBUFFER: return "framebuffer";
    default: return "?";
    }
}

static void report_memory(void)
{
    struct limine_memmap_response *mm = memmap_request.response;
    if (!mm) {
        kputs("memmap: no response\n");
        return;
    }
    uint64_t usable = 0;
    for (uint64_t i = 0; i < mm->entry_count; i++) {
        struct limine_memmap_entry *e = mm->entries[i];
        const char *name = memmap_type_name(e->type);
        if (name[0] == '?')
            kprintf("  %016lx-%016lx type %lu\n", e->base, e->base + e->length, e->type);
        else
            kprintf("  %016lx-%016lx %s\n", e->base, e->base + e->length, name);
        if (e->type == LIMINE_MEMMAP_USABLE)
            usable += e->length;
    }
    kprintf("memmap: %lu entries, usable %lu MiB\n", mm->entry_count, usable >> 20);
}

static void framebuffer_console(void)
{
    struct limine_framebuffer_response *r = fb_request.response;
    if (!r || r->framebuffer_count == 0)
        return;
    struct limine_framebuffer *fb = r->framebuffers[0];
    fbcon_init(fb->address, fb->width, fb->height, fb->pitch, fb->bpp);
}

static void report_framebuffer(void)
{
    struct limine_framebuffer_response *r = fb_request.response;
    if (!r || r->framebuffer_count == 0) {
        kputs("fb: no framebuffer (run QEMU with -device ramfb)\n");
        return;
    }
    struct limine_framebuffer *fb = r->framebuffers[0];
    kprintf("fb: %lux%lu bpp=%u pitch=%lu at %p, text console %lux%lu\n", fb->width, fb->height, fb->bpp,
            fb->pitch, fb->address, fb->width / 8, fb->height / 16);
}

__attribute__((noreturn)) void aarch64_entry(void)
{
    if (!LIMINE_BASE_REVISION_SUPPORTED || !hhdm_request.response || !kaddr_request.response)
        halt_forever();

    boot_info.hhdm_offset = hhdm_request.response->offset;
    boot_info.kernel_phys_base = kaddr_request.response->physical_base;
    boot_info.kernel_virt_base = kaddr_request.response->virtual_base;
    boot_info.dtb = dtb_request.response ? dtb_request.response->dtb_ptr : NULL;

    if (!mmu_init())
        halt_forever();
    uintptr_t uart = mmu_map_device(QEMU_VIRT_PL011, 0x1000);
    if (!uart)
        halt_forever();
    console_init(uart);
    framebuffer_console();

    kputs("\nPureC OS aarch64: hello from EL1\n");
    kprintf("CurrentEL=%lu MIDR_EL1=%016lx MPIDR_EL1=%016lx\n", (SYSREG_READ(CurrentEL) >> 2) & 3,
            SYSREG_READ(midr_el1), SYSREG_READ(mpidr_el1));
    kprintf("HHDM=%016lx kernel phys=%016lx virt=%016lx\n", boot_info.hhdm_offset,
            boot_info.kernel_phys_base, boot_info.kernel_virt_base);
    if (boot_info.dtb) {
        uint32_t magic = __builtin_bswap32(*(volatile uint32_t *)boot_info.dtb);
        kprintf("dtb: %p magic=%08x%s\n", boot_info.dtb, magic, magic == 0xd00dfeed ? " (ok)" : " (bad)");
    } else {
        kputs("dtb: none (ACPI-only firmware?)\n");
    }
    mmu_init(); /* второй раз — чтобы строчка про TCR/MAIR попала в лог */

    report_memory();
    report_framebuffer();

    exceptions_init();
    __asm__ volatile("brk #0x42");

    if (!gic_init(QEMU_VIRT_GICD, QEMU_VIRT_GICR))
        halt_forever();
    timer_init(100);
    irq_enable();

    uint64_t last = 0;
    while (timer_ticks() < 300) {
        uint64_t t = timer_ticks();
        if (t / 100 != last / 100) {
            kprintf("timer: %lu ticks (%lu s)\n", t, t / 100);
            last = t;
        }
        wfi();
    }
    kputs("aarch64 milestone 1: UART, MMIO mapping, exceptions, GICv3 and timer OK\n");
    halt_forever();
}
