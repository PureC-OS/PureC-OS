#include <arch/arch.h>
#include <uapi/drivers/storage_types.h>
#include "ahci.h"

#include "block_device.h"
#include "storage_probe.h"
#include "../../drivers/pci/pci.h"
#include "../../arch/x86_64/mmio.h"
#include "../../kernel/diagnostics/klog.h"
#include "../../mm/vmm.h"
#include "../../lib/string.h"

#define AHCI_DEVICE_LIMIT 8
#define AHCI_PORT_LIMIT 32
#define AHCI_COMMAND_SLOT_LIMIT 32
#define AHCI_TIMEOUT 10000000U
#define AHCI_MAX_SECTORS 256U
#define AHCI_MMIO_MAP_SIZE 0x2000U

#define AHCI_GHC_AE (1U << 31)
#define AHCI_CAP_64_BIT (1U << 31)
#define AHCI_PORT_CMD_ST (1U << 0)
#define AHCI_PORT_CMD_FRE (1U << 4)
#define AHCI_PORT_CMD_FR (1U << 14)
#define AHCI_PORT_CMD_CR (1U << 15)
#define AHCI_PORT_IS_TFES (1U << 30)
#define AHCI_TFD_BUSY 0x80
#define AHCI_TFD_DRQ 0x08
#define AHCI_SSTS_DET_PRESENT 0x03
#define AHCI_SSTS_IPM_ACTIVE 0x01
#define AHCI_SIGNATURE_ATA 0x00000101
#define AHCI_FIS_HOST_TO_DEVICE 0x27
#define ATA_COMMAND_IDENTIFY 0xEC
#define ATA_COMMAND_READ_DMA 0xC8
#define ATA_COMMAND_WRITE_DMA 0xCA
#define ATA_COMMAND_READ_DMA_EXT 0x25
#define ATA_COMMAND_WRITE_DMA_EXT 0x35
#define ATA_COMMAND_FLUSH 0xE7
#define ATA_COMMAND_FLUSH_EXT 0xEA
#define AHCI_NO_DEVICE 0xFF

#define HBA_CAP 0
#define HBA_GHC 1
#define HBA_PI 3
#define PORT_CLB 0
#define PORT_CLBU 1
#define PORT_FB 2
#define PORT_FBU 3
#define PORT_IS 4
#define PORT_IE 5
#define PORT_CMD 6
#define PORT_TFD 8
#define PORT_SIG 9
#define PORT_SSTS 10
#define PORT_SERR 12
#define PORT_CI 14

struct ahci_command_header
{
    uint16_t flags;
    uint16_t prdt_length;
    uint32_t transferred_bytes;
    uint32_t command_table_base;
    uint32_t command_table_base_upper;
    uint32_t reserved[4];
};

struct ahci_prdt_entry
{
    uint32_t data_base;
    uint32_t data_base_upper;
    uint32_t reserved;
    uint32_t byte_count;
};

struct ahci_command_table
{
    uint8_t command_fis[64];
    uint8_t atapi_command[16];
    uint8_t reserved[48];
    struct ahci_prdt_entry prdt[1];
};

struct ahci_device
{
    struct storage_device_info info;
    volatile uint32_t *port;
    bool lba48;
    bool running;
};

struct ahci_padded_table
{
    struct ahci_command_table table;
    uint8_t padding[112];
};

_Static_assert(sizeof(struct ahci_command_header) == 32, "AHCI command header size");
_Static_assert(sizeof(struct ahci_prdt_entry) == 16, "AHCI PRDT entry size");
_Static_assert(sizeof(struct ahci_command_table) == 144, "AHCI command table size");

_Static_assert(sizeof(struct ahci_padded_table) == 256, "AHCI padded table size");

static struct ahci_device devices[AHCI_DEVICE_LIMIT];
static struct ahci_command_header command_lists[AHCI_DEVICE_LIMIT][AHCI_COMMAND_SLOT_LIMIT]
    __attribute__((aligned(1024)));
static uint8_t received_fises[AHCI_DEVICE_LIMIT][256] __attribute__((aligned(256)));
static struct ahci_padded_table command_tables[AHCI_DEVICE_LIMIT] __attribute__((aligned(128)));
static uint16_t identify_words[256] __attribute__((aligned(512)));
static uint8_t dma_buffer[AHCI_MAX_SECTORS * 512] __attribute__((aligned(4096)));
static struct ahci_probe_stats probe_stats;
static uint8_t device_count;
static uint8_t selected_device = AHCI_NO_DEVICE;
static bool probe_complete;

static uint64_t kernel_pointer_physical(const void *pointer)
{
    return vmm_translate(vmm_kernel_address_space(), (uint64_t)(uintptr_t)pointer);
}

static volatile uint32_t *port_registers(volatile uint32_t *hba, uint8_t port)
{
    return hba + (0x100 + port * 0x80) / sizeof(uint32_t);
}

static bool stop_port(volatile uint32_t *port)
{
    port[PORT_CMD] &= ~AHCI_PORT_CMD_ST;
    for (uint32_t wait = 0; wait < AHCI_TIMEOUT; wait++)
    {
        if (!(port[PORT_CMD] & AHCI_PORT_CMD_CR))
            break;
        if (wait + 1 == AHCI_TIMEOUT)
            return false;
    }
    port[PORT_CMD] &= ~AHCI_PORT_CMD_FRE;
    for (uint32_t wait = 0; wait < AHCI_TIMEOUT; wait++)
    {
        if (!(port[PORT_CMD] & AHCI_PORT_CMD_FR))
            return true;
    }
    return false;
}

static bool start_port(volatile uint32_t *port)
{
    for (uint32_t wait = 0; wait < AHCI_TIMEOUT; wait++)
    {
        if (!(port[PORT_CMD] & AHCI_PORT_CMD_CR))
        {
            port[PORT_CMD] |= AHCI_PORT_CMD_FRE;
            port[PORT_CMD] |= AHCI_PORT_CMD_ST;
            return true;
        }
    }
    return false;
}

static bool port_has_sata_disk(volatile uint32_t *port)
{
    uint32_t status = port[PORT_SSTS];
    uint8_t detection = (uint8_t)(status & 0x0F);
    uint8_t power = (uint8_t)((status >> 8) & 0x0F);
    return detection == AHCI_SSTS_DET_PRESENT && power == AHCI_SSTS_IPM_ACTIVE && port[PORT_SIG] == AHCI_SIGNATURE_ATA;
}

static bool is_addressed_command(uint8_t command)
{
    return command == ATA_COMMAND_READ_DMA || command == ATA_COMMAND_WRITE_DMA || command == ATA_COMMAND_READ_DMA_EXT || command == ATA_COMMAND_WRITE_DMA_EXT;
}

static bool setup_port(uint8_t index, volatile uint32_t *port)
{
    struct ahci_device *device = &devices[index];
    device->running = false;
    if (!stop_port(port))
        return false;
    memset(command_lists[index], 0, sizeof(command_lists[index]));
    memset(received_fises[index], 0, sizeof(received_fises[index]));
    memset(&command_tables[index], 0, sizeof(command_tables[index]));
    uint64_t list_physical = kernel_pointer_physical(command_lists[index]);
    uint64_t fis_physical = kernel_pointer_physical(received_fises[index]);
    port[PORT_CLB] = (uint32_t)list_physical;
    port[PORT_CLBU] = (uint32_t)(list_physical >> 32);
    port[PORT_FB] = (uint32_t)fis_physical;
    port[PORT_FBU] = (uint32_t)(fis_physical >> 32);
    port[PORT_IE] = 0;
    port[PORT_IS] = 0xFFFFFFFF;
    port[PORT_SERR] = 0xFFFFFFFF;
    __sync_synchronize();
    if (!start_port(port))
        return false;
    device->port = port;
    device->running = true;
    return true;
}

static bool wait_idle(volatile uint32_t *port)
{
    for (uint32_t wait = 0; wait < AHCI_TIMEOUT; wait++)
    {
        if (!(port[PORT_TFD] & (AHCI_TFD_BUSY | AHCI_TFD_DRQ)))
            return true;
        arch_cpu_relax();
    }
    return false;
}

static bool issue_command(uint8_t index, uint8_t command, uint32_t lba,
                          uint32_t sectors, uint32_t bytes, bool write, bool lba48)
{
    struct ahci_device *device = &devices[index];
    volatile uint32_t *port = device->port;
    if (!device->running && !setup_port(index, port))
        return false;
    if (!wait_idle(port))
    {
        (void)setup_port(index, port);
        if (!wait_idle(port))
            return false;
    }
    struct ahci_command_header *header = &command_lists[index][0];
    struct ahci_command_table *table = &command_tables[index].table;
    memset(header, 0, sizeof(*header));
    memset(table, 0, sizeof(*table));
    uint64_t table_physical = kernel_pointer_physical(table);
    header->flags = (uint16_t)(5 | (write ? 1 << 6 : 0));
    header->prdt_length = bytes ? 1 : 0;
    header->command_table_base = (uint32_t)table_physical;
    header->command_table_base_upper = (uint32_t)(table_physical >> 32);
    table->command_fis[0] = AHCI_FIS_HOST_TO_DEVICE;
    table->command_fis[1] = 0x80;
    table->command_fis[2] = command;
    if (is_addressed_command(command))
    {
        table->command_fis[4] = (uint8_t)lba;
        table->command_fis[5] = (uint8_t)(lba >> 8);
        table->command_fis[6] = (uint8_t)(lba >> 16);
        table->command_fis[7] = 0x40;
        if (lba48)
            table->command_fis[8] = (uint8_t)(lba >> 24);
        else
            table->command_fis[7] |= (uint8_t)((lba >> 24) & 0x0F);
        table->command_fis[12] = (uint8_t)sectors;
        table->command_fis[13] = lba48 ? (uint8_t)(sectors >> 8) : 0;
    }
    if (bytes)
    {
        uint64_t data_physical = kernel_pointer_physical(dma_buffer);
        table->prdt[0].data_base = (uint32_t)data_physical;
        table->prdt[0].data_base_upper = (uint32_t)(data_physical >> 32);
        table->prdt[0].byte_count = (1U << 31) | (bytes - 1);
    }
    port[PORT_IS] = 0xFFFFFFFF;
    __sync_synchronize();
    port[PORT_CI] = 1;
    for (uint32_t wait = 0; wait < AHCI_TIMEOUT; wait++)
    {
        if (port[PORT_IS] & AHCI_PORT_IS_TFES)
        {
            klogf(KLOG_WARN, "ahci: command 0x%x lba=%u count=%u failed tfd=0x%x, resetting port",
                  command, lba, sectors, port[PORT_TFD]);
            (void)setup_port(index, port);
            return false;
        }
        if (!(port[PORT_CI] & 1))
        {
            __sync_synchronize();
            return true;
        }
        arch_cpu_relax();
    }
    klogf(KLOG_WARN, "ahci: command 0x%x lba=%u count=%u timed out, resetting port",
          command, lba, sectors);
    (void)setup_port(index, port);
    return false;
}

static bool issue_identify(uint8_t index)
{
    memset(dma_buffer, 0, 512);
    if (!issue_command(index, ATA_COMMAND_IDENTIFY, 0, 1, 512, false, false))
        return false;
    memcpy(identify_words, dma_buffer, sizeof(identify_words));
    return true;
}

static void copy_identify_text(char *output, uint32_t capacity,
                               uint16_t first_word, uint16_t word_count)
{
    uint32_t length = (uint32_t)word_count * 2;
    if (length >= capacity)
        length = capacity - 1;
    for (uint32_t index = 0; index < length; index++)
    {
        uint16_t word = identify_words[first_word + index / 2];
        output[index] = (char)(index & 1 ? word & 0xFF : word >> 8);
    }
    while (length > 0 && output[length - 1] == ' ')
        length--;
    output[length] = '\0';
}

static void fill_device_info(struct ahci_device *device, uint8_t name_index,
                             uint8_t controller, uint8_t port_index,
                             volatile uint32_t *port)
{
    struct storage_device_info *info = &device->info;
    memset(info, 0, sizeof(*info));
    info->name[0] = '/';
    info->name[1] = 'd';
    info->name[2] = 'e';
    info->name[3] = 'v';
    info->name[4] = '/';
    info->name[5] = 's';
    info->name[6] = 'd';
    info->name[7] = (char)('a' + name_index);
    info->sector_count = (uint32_t)identify_words[60] | ((uint32_t)identify_words[61] << 16);
    if (identify_words[83] & (1 << 10))
    {
        uint64_t lba48 = (uint64_t)identify_words[100] | ((uint64_t)identify_words[101] << 16) | ((uint64_t)identify_words[102] << 32) | ((uint64_t)identify_words[103] << 48);
        if (lba48)
            info->sector_count = lba48;
    }
    info->sector_size = 512;
    info->transport = STORAGE_TRANSPORT_AHCI;
    info->controller = controller;
    info->port = port_index;
    info->writable = 1;
    info->operational = 1;
    device->port = port;
    device->lba48 = (identify_words[83] & (1 << 10)) != 0;
    copy_identify_text(info->serial, STORAGE_SERIAL_CAPACITY, 10, 10);
    copy_identify_text(info->model, STORAGE_MODEL_CAPACITY, 27, 20);
    if (!info->serial[0])
    {
        const char *hex = "0123456789ABCDEF";
        memcpy(info->serial, "AHCI-", 5);
        for (uint8_t i = 0; i < 4; i++)
            info->serial[5 + i] = hex[(controller >> (12 - i * 4)) & 0xF];
        info->serial[9] = '-';
        for (uint8_t i = 0; i < 4; i++)
            info->serial[10 + i] = hex[(port_index >> (12 - i * 4)) & 0xF];
        info->serial[14] = '-';
        info->serial[15] = 'P';
        info->serial[16] = hex[(port_index >> 4) & 0xF];
        info->serial[17] = hex[port_index & 0xF];
        info->serial[18] = 0;
    }
    if (!info->model[0])
        memcpy(info->model, "AHCI Disk", 10);
}

bool ahci_init(uint32_t linux_name_base)
{
    if (probe_complete)
        return device_count > 0;
    probe_complete = true;

    struct storage_controller_info controllers[8];
    int32_t count = storage_controller_list(controllers, 8);
    if (count < 0)
        return false;
    uint8_t ahci_index = 0;
    for (int32_t index = 0; index < count && device_count < AHCI_DEVICE_LIMIT; index++)
    {
        if (controllers[index].type != STORAGE_CONTROLLER_AHCI)
            continue;
        probe_stats.controllers++;
        uint64_t abar = controllers[index].register_base;
        if (abar == 0)
        {
            ahci_index++;
            continue;
        }

        uint32_t pci_command = pci_read_config32(controllers[index].bus,
                                                 controllers[index].slot,
                                                 controllers[index].function, 0x04);
        pci_write_config32(controllers[index].bus, controllers[index].slot,
                           controllers[index].function, 0x04, pci_command | 0x06);
        volatile uint32_t *hba = (volatile uint32_t *)mmio_map(abar, AHCI_MMIO_MAP_SIZE);
        if (!hba)
        {
            klogf(KLOG_ERROR, "ahci%u: cannot map BAR 0x%llx", ahci_index, abar);
            probe_stats.identify_failures++;
            ahci_index++;
            continue;
        }
        klogf(KLOG_INFO, "ahci%u: BAR phys=0x%llx mapped=%p", ahci_index, abar,
              (void *)hba);
        uint64_t dma_addresses = kernel_pointer_physical(command_lists) | kernel_pointer_physical(received_fises) | kernel_pointer_physical(command_tables) | kernel_pointer_physical(&dma_buffer[sizeof(dma_buffer) - 1]);
        if ((dma_addresses >> 32) != 0 && !(hba[HBA_CAP] & AHCI_CAP_64_BIT))
        {
            ahci_index++;
            continue;
        }
        hba[HBA_GHC] |= AHCI_GHC_AE;
        uint32_t implemented_ports = hba[HBA_PI];
        for (uint8_t port_index = 0; port_index < AHCI_PORT_LIMIT && device_count < AHCI_DEVICE_LIMIT; port_index++)
        {
            if (!(implemented_ports & (1U << port_index)))
                continue;
            probe_stats.implemented_ports++;
            volatile uint32_t *port = port_registers(hba, port_index);
            if (!port_has_sata_disk(port))
                continue;
            probe_stats.sata_ports++;
            devices[device_count].port = port;
            if (!setup_port(device_count, port) || !issue_identify(device_count))
            {
                probe_stats.identify_failures++;
                devices[device_count].running = false;
                continue;
            }
            fill_device_info(&devices[device_count],
                             (uint8_t)(linux_name_base + device_count),
                             ahci_index, port_index, port);
            if (devices[device_count].info.sector_count)
                device_count++;
        }
        ahci_index++;
    }
    return device_count > 0;
}

uint32_t ahci_device_count(void) { return device_count; }

bool ahci_get_device_info(uint32_t index, struct storage_device_info *info)
{
    if (!info || index >= device_count)
        return false;
    *info = devices[index].info;
    return true;
}

bool ahci_select_device(uint32_t index)
{
    if (index >= device_count)
        return false;
    selected_device = (uint8_t)index;
    return true;
}

static bool transfer(bool write, uint32_t lba, void *buffer, uint32_t count)
{
    if (!buffer || !count || selected_device >= device_count)
        return false;
    struct ahci_device *device = &devices[selected_device];
    uint8_t *bytes = (uint8_t *)buffer;
    while (count)
    {
        uint32_t chunk = count > AHCI_MAX_SECTORS ? AHCI_MAX_SECTORS : count;
        if (!device->lba48 && chunk > 255)
            chunk = 255;
        if ((uint64_t)lba + chunk > device->info.sector_count)
            return false;
        if (!device->lba48 && (uint64_t)lba + chunk > 0x0FFFFFFFULL)
            return false;
        uint32_t length = chunk * 512;
        uint8_t command;
        if (write)
        {
            memcpy(dma_buffer, bytes, length);
            command = device->lba48 ? ATA_COMMAND_WRITE_DMA_EXT : ATA_COMMAND_WRITE_DMA;
        }
        else
        {
            command = device->lba48 ? ATA_COMMAND_READ_DMA_EXT : ATA_COMMAND_READ_DMA;
        }
        if (!issue_command(selected_device, command, lba, chunk, length, write, device->lba48))
            return false;
        if (!write)
            memcpy(bytes, dma_buffer, length);
        bytes += length;
        lba += chunk;
        count -= chunk;
    }
    return true;
}

bool ahci_read_sectors(uint32_t lba, void *buffer, uint32_t count)
{
    return transfer(false, lba, buffer, count);
}

bool ahci_write_sectors(uint32_t lba, const void *buffer, uint32_t count)
{
    return transfer(true, lba, (void *)buffer, count);
}

bool ahci_read_sector(uint32_t lba, void *buffer)
{
    return transfer(false, lba, buffer, 1);
}

bool ahci_write_sector(uint32_t lba, const void *buffer)
{
    return transfer(true, lba, (void *)buffer, 1);
}

bool ahci_flush(void)
{
    if (selected_device >= device_count)
        return false;
    struct ahci_device *device = &devices[selected_device];
    uint8_t command = device->lba48 ? ATA_COMMAND_FLUSH_EXT : ATA_COMMAND_FLUSH;
    return issue_command(selected_device, command, 0, 0, 0, false, device->lba48);
}

const char *ahci_device_name(void)
{
    return selected_device < device_count ? devices[selected_device].info.name : "none";
}

void ahci_get_probe_stats(struct ahci_probe_stats *stats)
{
    if (stats)
        *stats = probe_stats;
}

static void ahci_report(void)
{
    struct ahci_probe_stats stats;
    ahci_get_probe_stats(&stats);
    klogf(KLOG_INFO, "ahci: %u SATA disk(s) identified", ahci_device_count());
    klogf(KLOG_DEBUG,
          "ahci: controllers=%u ports=%u sata=%u identify_failures=%u",
          stats.controllers, stats.implemented_ports, stats.sata_ports,
          stats.identify_failures);
}

static struct block_driver ahci_driver = {
    .name = "ahci",
    .order = 1,
    .flags = BLOCK_DRIVER_FIXED,
    .max_run_sectors = AHCI_MAX_SECTORS,
    .init = ahci_init,
    .device_count = ahci_device_count,
    .get_device_info = ahci_get_device_info,
    .select_device = ahci_select_device,
    .read_sectors = ahci_read_sectors,
    .write_sectors = ahci_write_sectors,
    .flush = ahci_flush,
    .device_name = ahci_device_name,
    .report = ahci_report,
};

void module_init(void)
{
    (void)block_driver_register(&ahci_driver);
}
