#include "include/aarch64.h"

/* Железо из ACPI: RSDP -> XSDT -> SPCR (UART), MADT (GIC и CPU), GTDT (таймер),
 * FADT (флаги PSCI). Таблицы мапим как обычную память: в них невыровненные
 * поля, а невыровненный доступ к Device-памяти на ARM — сразу data abort.
 * Полей читаем побайтово через rd*, чтобы не думать о выравнивании вообще. */

struct aarch64_platform platform;

static const uint8_t *madt;
static uint32_t madt_length;

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)rd16(p) | ((uint32_t)rd16(p + 2) << 16); }
static uint64_t rd64(const uint8_t *p) { return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32); }

static bool sig_is(const uint8_t *p, const char *sig)
{
    for (int i = 0; i < 4; i++)
        if (p[i] != (uint8_t)sig[i])
            return false;
    return true;
}

static bool checksum_ok(const uint8_t *p, uint32_t len)
{
    uint8_t sum = 0;
    for (uint32_t i = 0; i < len; i++)
        sum = (uint8_t)(sum + p[i]);
    return sum == 0;
}

/* Сначала мапим заголовок (36 байт), узнаём длину и мапим уже целиком. */
static const uint8_t *map_table(uint64_t phys)
{
    const uint8_t *hdr = (const uint8_t *)mmu_map_memory(phys, 36);
    if (!hdr)
        return NULL;
    uint32_t len = rd32(hdr + 4);
    if (len < 36)
        return NULL;
    const uint8_t *t = (const uint8_t *)mmu_map_memory(phys, len);
    if (!t || !checksum_ok(t, len)) {
        kprintf("acpi: bad checksum in %c%c%c%c at %016lx\n", hdr[0], hdr[1], hdr[2], hdr[3], phys);
        return NULL;
    }
    return t;
}

static void parse_spcr(const uint8_t *t)
{
    /* +36 interface type, +40 Generic Address Structure: +4 в ней адрес */
    platform.uart_type = t[36];
    if (t[40] == 0) /* address space: system memory */
        platform.uart_phys = rd64(t + 44);
}

static void parse_madt(const uint8_t *t)
{
    uint32_t len = rd32(t + 4);
    madt = t;
    madt_length = len;
    for (uint32_t off = 44; off + 2 <= len;) {
        uint8_t type = t[off];
        uint8_t size = t[off + 1];
        if (size < 2 || off + size > len)
            break;
        const uint8_t *e = t + off;
        switch (type) {
        case 0x0b: /* GICC: +12 flags, +60 GICR base, +68 MPIDR */
            if (rd32(e + 12) & 1) {
                platform.cpu_count++;
                if (!platform.gicr_phys && size >= 76 && rd64(e + 60))
                    platform.gicr_phys = rd64(e + 60); /* GICR на CPU, если нет общего региона */
            }
            break;
        case 0x0c: /* GICD: +8 base, +20 version */
            platform.gicd_phys = rd64(e + 8);
            platform.gic_version = e[20];
            break;
        case 0x0e: /* GICR discovery range: +4 base, +12 length */
            platform.gicr_phys = rd64(e + 4);
            platform.gicr_length = rd32(e + 12);
            break;
        default:
            break;
        }
        off += size;
    }
}

bool acpi_cpu_mpidr(uint32_t index, uint64_t *mpidr)
{
    if (!madt)
        return false;
    uint32_t seen = 0;
    for (uint32_t off = 44; off + 2 <= madt_length;) {
        uint8_t size = madt[off + 1];
        if (size < 2 || off + size > madt_length)
            break;
        const uint8_t *e = madt + off;
        if (e[0] == 0x0b && size >= 76 && (rd32(e + 12) & 1)) {
            if (seen++ == index) {
                *mpidr = rd64(e + 68);
                return true;
            }
        }
        off += size;
    }
    return false;
}

static void parse_gtdt(const uint8_t *t)
{
    /* +64 Virtual EL1 Timer GSIV */
    if (rd32(t + 4) >= 68)
        platform.timer_virt_gsiv = rd32(t + 64);
}

static void parse_fadt(const uint8_t *t)
{
    /* +129 ARM boot architecture flags (ACPI 5.1+) */
    if (rd32(t + 4) >= 131)
        platform.arm_boot_flags = rd16(t + 129);
}

bool acpi_init(uint64_t rsdp_phys)
{
    if (!rsdp_phys)
        return false;
    const uint8_t *rsdp = (const uint8_t *)mmu_map_memory(rsdp_phys, 36);
    if (!rsdp || !(rsdp[0] == 'R' && rsdp[1] == 'S' && rsdp[2] == 'D' && rsdp[3] == ' ')) {
        kputs("acpi: no RSDP signature\n");
        return false;
    }
    if (rsdp[15] < 2) {
        kputs("acpi: RSDP revision < 2, no XSDT\n");
        return false;
    }
    const uint8_t *xsdt = map_table(rd64(rsdp + 24));
    if (!xsdt || !sig_is(xsdt, "XSDT")) {
        kputs("acpi: no XSDT\n");
        return false;
    }

    uint32_t count = (rd32(xsdt + 4) - 36) / 8;
    for (uint32_t i = 0; i < count; i++) {
        uint64_t phys = rd64(xsdt + 36 + i * 8);
        const uint8_t *t = map_table(phys);
        if (!t)
            continue;
        kprintf("acpi: %c%c%c%c at %016lx len %u\n", t[0], t[1], t[2], t[3], phys, rd32(t + 4));
        if (sig_is(t, "SPCR"))
            parse_spcr(t);
        else if (sig_is(t, "APIC"))
            parse_madt(t);
        else if (sig_is(t, "GTDT"))
            parse_gtdt(t);
        else if (sig_is(t, "FACP"))
            parse_fadt(t);
    }
    platform.from_acpi = true;
    return true;
}

void acpi_report(void)
{
    kprintf("platform: UART %016lx (SPCR type 0x%x)\n", platform.uart_phys, platform.uart_type);
    kprintf("platform: GICv%u GICD %016lx GICR %016lx len %lx\n", platform.gic_version, platform.gicd_phys,
            platform.gicr_phys, platform.gicr_length);
    kprintf("platform: %u CPUs, virtual timer GSIV %u, PSCI %s%s\n", platform.cpu_count, platform.timer_virt_gsiv,
            (platform.arm_boot_flags & 1) ? "yes" : "no", (platform.arm_boot_flags & 2) ? " (HVC)" : " (SMC)");
    for (uint32_t i = 0; i < platform.cpu_count; i++) {
        uint64_t mpidr;
        if (acpi_cpu_mpidr(i, &mpidr))
            kprintf("  cpu%u MPIDR %016lx\n", i, mpidr);
    }
}
