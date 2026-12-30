#include <arch/x86_64/include/portio.h>
#include "pci.h"
#include "../../kernel/sync/spinlock.h"
static spinlock_t pci_lock = SPINLOCK_INIT;
static uint32_t pci_read_config32_locked(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset);
static void pci_write_config32_locked(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset, uint32_t value);
static bool pci_update_command_locked(const struct pci_device_info *device, uint16_t set_bits, uint16_t clear_bits);
static uint64_t pci_read_bar_locked(uint8_t bus, uint8_t slot, uint8_t function, uint8_t bar_index);

#define PCI_CONFIG_ADDRESS 0xCF8
#define PCI_CONFIG_DATA 0xCFC
#define PCI_BAR_IO 0x01
#define PCI_BAR_MEMORY_64 0x04

static uint32_t pci_read_config32_locked(uint8_t bus, uint8_t slot, uint8_t function,
                                         uint8_t offset)
{
    uint32_t address = 0x80000000U | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) | ((uint32_t)function << 8) | (offset & 0xFC);
    outl(PCI_CONFIG_ADDRESS, address);
    return inl(PCI_CONFIG_DATA);
}

static void pci_write_config32_locked(uint8_t bus, uint8_t slot, uint8_t function,
                                      uint8_t offset, uint32_t value)
{
    uint32_t address = 0x80000000U | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) | ((uint32_t)function << 8) | (offset & 0xFC);
    outl(PCI_CONFIG_ADDRESS, address);
    outl(PCI_CONFIG_DATA, value);
}

static bool pci_update_command_locked(const struct pci_device_info *device,
                                      uint16_t set_bits, uint16_t clear_bits)
{
    if (!device)
        return false;
    uint32_t command_status = pci_read_config32_locked(
        device->bus, device->slot, device->function, 0x04);
    uint16_t command = (uint16_t)command_status;
    command = (uint16_t)((command | set_bits) & (uint16_t)~clear_bits);
    uint32_t address = 0x80000000U | ((uint32_t)device->bus << 16) | ((uint32_t)device->slot << 11) | ((uint32_t)device->function << 8) | 0x04;
    outl(PCI_CONFIG_ADDRESS, address);
    outw(PCI_CONFIG_DATA, command);
    uint16_t verified = (uint16_t)pci_read_config32_locked(
        device->bus, device->slot, device->function, 0x04);
    return (verified & set_bits) == set_bits && (verified & clear_bits) == 0;
}

static uint64_t pci_read_bar_locked(uint8_t bus, uint8_t slot, uint8_t function,
                                    uint8_t bar_index)
{
    if (bar_index >= 6)
        return 0;
    uint8_t offset = (uint8_t)(0x10 + bar_index * 4);
    uint32_t low = pci_read_config32_locked(bus, slot, function, offset);
    if (low == 0 || low == 0xFFFFFFFF)
        return 0;
    if (low & PCI_BAR_IO)
        return low & ~0x3U;

    uint64_t address = low & ~0xFU;
    if ((low & 0x06) == PCI_BAR_MEMORY_64 && bar_index < 5)
    {
        uint32_t high = pci_read_config32_locked(bus, slot, function, (uint8_t)(offset + 4));
        if (high == 0xFFFFFFFF)
            return 0;
        address |= (uint64_t)high << 32;
    }
    return address;
}

uint32_t pci_read_config32(uint8_t bus, uint8_t slot, uint8_t function,
                           uint8_t offset)
{
    uint64_t irq_flags = spin_lock_irqsave(&pci_lock);
    uint32_t result = pci_read_config32_locked(bus, slot, function, offset);
    spin_unlock_irqrestore(&pci_lock, irq_flags);
    return result;
}

void pci_write_config32(uint8_t bus, uint8_t slot, uint8_t function,
                        uint8_t offset, uint32_t value)
{
    uint64_t irq_flags = spin_lock_irqsave(&pci_lock);
    pci_write_config32_locked(bus, slot, function, offset, value);
    spin_unlock_irqrestore(&pci_lock, irq_flags);
}

bool pci_update_command(const struct pci_device_info *device,
                        uint16_t set_bits, uint16_t clear_bits)
{
    uint64_t irq_flags = spin_lock_irqsave(&pci_lock);
    bool result = pci_update_command_locked(device, set_bits, clear_bits);
    spin_unlock_irqrestore(&pci_lock, irq_flags);
    return result;
}

uint64_t pci_read_bar(uint8_t bus, uint8_t slot, uint8_t function,
                       uint8_t bar_index)
{
    uint64_t irq_flags = spin_lock_irqsave(&pci_lock);
    uint64_t result = pci_read_bar_locked(bus, slot, function, bar_index);
    spin_unlock_irqrestore(&pci_lock, irq_flags);
    return result;
}

static uint64_t pci_bar_size_locked(uint8_t bus, uint8_t slot, uint8_t function,
                                    uint8_t bar_index)
{
    if (bar_index >= 6)
        return 0;
    uint8_t offset = (uint8_t)(0x10 + bar_index * 4);
    uint32_t orig_lo = pci_read_config32_locked(bus, slot, function, offset);
    if (orig_lo == 0 || orig_lo == 0xFFFFFFFFU)
        return 0;
    bool is_io = (orig_lo & PCI_BAR_IO) != 0;
    bool is_64 = !is_io && ((orig_lo & 0x06) == PCI_BAR_MEMORY_64) && bar_index < 5;
    uint32_t orig_hi = 0;
    if (is_64)
        orig_hi = pci_read_config32_locked(bus, slot, function, (uint8_t)(offset + 4));
    pci_write_config32_locked(bus, slot, function, offset, 0xFFFFFFFFU);
    if (is_64)
        pci_write_config32_locked(bus, slot, function, (uint8_t)(offset + 4), 0xFFFFFFFFU);
    uint32_t mask_lo = pci_read_config32_locked(bus, slot, function, offset);
    uint32_t mask_hi = 0;
    if (is_64)
        mask_hi = pci_read_config32_locked(bus, slot, function, (uint8_t)(offset + 4));
    pci_write_config32_locked(bus, slot, function, offset, orig_lo);
    if (is_64)
        pci_write_config32_locked(bus, slot, function, (uint8_t)(offset + 4), orig_hi);
    uint64_t size;
    if (is_io) {
        uint32_t m = mask_lo & ~0x3U;
        if (m == 0)
            return 0;
        size = (uint64_t)(~m + 1) & 0xFFFFU;
    } else if (is_64) {
        uint64_t m = ((uint64_t)mask_hi << 32 | mask_lo) & ~0xFULL;
        if (m == 0)
            return 0;
        size = ~m + 1;
    } else {
        uint32_t m = mask_lo & ~0xFU;
        if (m == 0)
            return 0;
        size = (uint64_t)(~m + 1);
    }
    return size;
}

uint64_t pci_bar_size(uint8_t bus, uint8_t slot, uint8_t function,
                      uint8_t bar_index)
{
    uint64_t irq_flags = spin_lock_irqsave(&pci_lock);
    uint64_t result = pci_bar_size_locked(bus, slot, function, bar_index);
    spin_unlock_irqrestore(&pci_lock, irq_flags);
    return result;
}

void pci_write_config8(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset, uint8_t value)
{
    uint64_t flags = spin_lock_irqsave(&pci_lock);
    uint32_t address = 0x80000000U | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) | ((uint32_t)function << 8) | (offset & 0xFC);
    outl(PCI_CONFIG_ADDRESS, address);
    outb((uint16_t)(PCI_CONFIG_DATA + (offset & 3)), value);
    spin_unlock_irqrestore(&pci_lock, flags);
}
void pci_write_config16(uint8_t bus, uint8_t slot, uint8_t function, uint8_t offset, uint16_t value)
{
    if (offset & 1)
        return;
    uint64_t flags = spin_lock_irqsave(&pci_lock);
    uint32_t address = 0x80000000U | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) | ((uint32_t)function << 8) | (offset & 0xFC);
    outl(PCI_CONFIG_ADDRESS, address);
    outw((uint16_t)(PCI_CONFIG_DATA + (offset & 2)), value);
    spin_unlock_irqrestore(&pci_lock, flags);
}
