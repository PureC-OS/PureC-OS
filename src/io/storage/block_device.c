#include "block_device.h"
#include "../io_sched.h"
#include "../../lib/string.h"
#include "../../kernel/diagnostics/klog.h"
#include "../../kernel/sync/sleeplock.h"
#include "../../drivers/interrupts/timer.h"
#include "../../mm/kmalloc.h"

typedef void (*usb_status_fn)(struct usb_scan_status *status, bool verbose);

static struct block_driver *drivers;
static struct block_driver *active_driver;
static uint32_t active_index;
static bool initialization_complete;
static bool initialization_result;
static struct sleeplock usb_rescan_busy = SLEEPLOCK_INIT;
static volatile uint32_t exclusive_io_count;
static uint64_t next_hotplug_scan;
static bool preferred_usb_valid;
static char preferred_usb_serial[STORAGE_SERIAL_CAPACITY];
static usb_status_fn *usb_status_hooks;
static uint32_t usb_status_count;

static void usb_rescan_lock(void)
{
    sleeplock_lock(&usb_rescan_busy);
}

static void usb_rescan_unlock(void)
{
    sleeplock_unlock(&usb_rescan_busy);
}

static uint8_t usb_bounce[BLOCK_MULTI_MAX_SECTORS * BLOCK_SECTOR_SIZE]
    __attribute__((aligned(65536)));

static bool driver_usb(const struct block_driver *driver)
{
    return driver && (driver->flags & BLOCK_DRIVER_USB);
}

static uint32_t driver_count(const struct block_driver *driver)
{
    return driver->device_count ? driver->device_count() : 0;
}

static uint32_t driver_base(const struct block_driver *driver)
{
    uint32_t base = 0;
    for (const struct block_driver *d = drivers; d && d != driver; d = d->next)
        base += driver_count(d);
    return base;
}

static struct block_driver *locate(uint32_t index, uint32_t *local)
{
    for (struct block_driver *d = drivers; d; d = d->next)
    {
        uint32_t count = driver_count(d);
        if (index < count)
        {
            *local = index;
            return d;
        }
        index -= count;
    }
    return 0;
}

static bool usb_write_run(struct block_driver *driver, uint32_t lba,
                          const uint8_t *src, uint32_t count)
{
    while (count)
    {
        uint32_t n = count > BLOCK_MULTI_MAX_SECTORS
                         ? BLOCK_MULTI_MAX_SECTORS
                         : count;
        memcpy(usb_bounce, src, (uint64_t)n * BLOCK_SECTOR_SIZE);
        if (!driver->write_sectors(lba, usb_bounce, n))
            return false;
        lba += n;
        src += (uint64_t)n * BLOCK_SECTOR_SIZE;
        count -= n;
    }
    return true;
}

static bool usb_read_run(struct block_driver *driver, uint32_t lba,
                         uint8_t *dst, uint32_t count)
{
    while (count)
    {
        uint32_t n = count > BLOCK_MULTI_MAX_SECTORS
                         ? BLOCK_MULTI_MAX_SECTORS
                         : count;
        if (!driver->read_sectors(lba, usb_bounce, n))
            return false;
        memcpy(dst, usb_bounce, (uint64_t)n * BLOCK_SECTOR_SIZE);
        lba += n;
        dst += (uint64_t)n * BLOCK_SECTOR_SIZE;
        count -= n;
    }
    return true;
}

void block_device_begin_exclusive_io(void)
{
    usb_rescan_lock();
    (void)__atomic_add_fetch(&exclusive_io_count, 1, __ATOMIC_ACQ_REL);
    usb_rescan_unlock();
}

void block_device_end_exclusive_io(void)
{
    uint32_t count = __atomic_load_n(&exclusive_io_count, __ATOMIC_ACQUIRE);
    if (count)
        (void)__atomic_sub_fetch(&exclusive_io_count, 1,
                                 __ATOMIC_ACQ_REL);
}

static bool block_device_exclusive_io_active(void)
{
    return __atomic_load_n(&exclusive_io_count, __ATOMIC_ACQUIRE) != 0;
}

bool block_device_is_ready(void)
{
    return initialization_complete;
}

static bool driver_start(struct block_driver *driver)
{
    bool available = false;
    if (driver->init)
    {
        klogf(KLOG_INFO, "storage init: probing %s", driver->name);
        available = driver->init(driver_base(driver));
        klogf(KLOG_INFO, "storage init: %s complete, disks=%u", driver->name,
              driver_count(driver));
    }
    return available && driver_count(driver) > 0;
}

static void select_default(struct block_driver *driver)
{
    if (active_driver || !driver)
        return;
    active_driver = driver;
    active_index = 0;
    if (driver->select_device)
        (void)driver->select_device(0);
}

bool block_driver_register(struct block_driver *driver)
{
    if (!driver || !driver->name || !driver->read_sectors ||
        !driver->write_sectors)
        return false;
    for (struct block_driver *d = drivers; d; d = d->next)
        if (d == driver)
            return false;
    struct block_driver **link = &drivers;
    while (*link && (*link)->order <= driver->order)
        link = &(*link)->next;
    driver->next = *link;
    *link = driver;
    klogf(KLOG_OK, "storage: registered block driver %s", driver->name);
    if (initialization_complete)
    {
        bool available = driver_start(driver);
        if (available)
        {
            initialization_result = true;
            select_default(driver);
        }
        if (driver->report)
            driver->report();
    }
    return true;
}

bool block_driver_unregister(struct block_driver *driver)
{
    for (struct block_driver **link = &drivers; *link; link = &(*link)->next)
    {
        if (*link != driver)
            continue;
        if (active_driver == driver)
            return false;
        *link = driver->next;
        driver->next = 0;
        return true;
    }
    return false;
}

bool block_driver_register_usb_status(void (*fill)(struct usb_scan_status *status,
                                                    bool verbose))
{
    if (!fill)
        return false;
    usb_status_fn *grown = krealloc(usb_status_hooks,
                                    (usb_status_count + 1) * sizeof(*grown));
    if (!grown)
        return false;
    usb_status_hooks = grown;
    usb_status_hooks[usb_status_count++] = fill;
    return true;
}

void block_device_usb_status(struct usb_scan_status *status, bool verbose)
{
    for (uint32_t i = 0; i < usb_status_count; i++)
        usb_status_hooks[i](status, verbose);
}

bool block_device_init(void)
{
    if (initialization_complete)
        return initialization_result;
    bool any = false;
    for (struct block_driver *d = drivers; d; d = d->next)
    {
        bool available = driver_start(d);
        if (available)
        {
            any = true;
            select_default(d);
        }
    }
    initialization_result = any;
    initialization_complete = true;
    for (struct block_driver *d = drivers; d; d = d->next)
        if (d->report)
            d->report();
    return initialization_result;
}

static uint32_t usb_device_total(void)
{
    uint32_t total = 0;
    for (struct block_driver *d = drivers; d; d = d->next)
        if (driver_usb(d))
            total += driver_count(d);
    return total;
}

static bool select_in(struct block_driver *driver, uint32_t index)
{
    return driver->select_device && driver->select_device(index);
}

static void remember_usb(struct block_driver *driver, uint32_t index)
{
    struct storage_device_info info;
    if (driver->get_device_info && driver->get_device_info(index, &info))
    {
        memset(preferred_usb_serial, 0, sizeof(preferred_usb_serial));
        strncpy(preferred_usb_serial, info.serial,
                sizeof(preferred_usb_serial) - 1);
        preferred_usb_valid = true;
    }
}

uint32_t block_device_rescan_usb(void)
{
    if (block_device_exclusive_io_active())
    {
        klog(KLOG_INFO, "usb: rescan deferred during exclusive disk I/O");
        return usb_device_total();
    }
    bool active_is_usb = driver_usb(active_driver);
    bool restore_usb = active_is_usb || preferred_usb_valid;
    if (active_is_usb)
    {
        uint32_t count = block_device_count();
        for (uint32_t index = 0; index < count; index++)
        {
            struct storage_device_info info;
            if (block_device_get_info(index, &info) && info.selected)
            {
                memset(preferred_usb_serial, 0, sizeof(preferred_usb_serial));
                strncpy(preferred_usb_serial, info.serial,
                        sizeof(preferred_usb_serial) - 1);
                preferred_usb_valid = true;
                break;
            }
        }
    }
    usb_rescan_lock();
    if (block_device_exclusive_io_active())
    {
        uint32_t count = usb_device_total();
        usb_rescan_unlock();
        return count;
    }
    for (struct block_driver *d = drivers; d; d = d->next)
        if (driver_usb(d) && d->rescan)
            (void)d->rescan(driver_base(d));
    bool restored_usb = false;
    if (restore_usb)
    {
        active_driver = 0;
        active_index = 0;
        uint32_t count = block_device_count();
        for (uint32_t index = 0; index < count; index++)
        {
            struct storage_device_info info;
            uint32_t local;
            struct block_driver *d = locate(index, &local);
            if (d && driver_usb(d) && block_device_get_info(index, &info) &&
                strcmp(info.serial, preferred_usb_serial) == 0)
            {
                (void)block_device_select(index);
                restored_usb = true;
                break;
            }
        }
    }
    if (!active_driver && (!restore_usb || restored_usb))
    {
        for (struct block_driver *d = drivers; d; d = d->next)
        {
            if (driver_usb(d) && driver_count(d))
            {
                active_driver = d;
                active_index = 0;
                (void)select_in(d, 0);
                break;
            }
        }
    }
    uint32_t result = usb_device_total();
    usb_rescan_unlock();
    return result;
}

void block_device_poll_usb_hotplug(void)
{
    if (block_device_exclusive_io_active())
        return;
    uint64_t now = timer_ticks();
    if (now < next_hotplug_scan)
        return;
    next_hotplug_scan = now + 1000;
    bool changed = false;
    for (struct block_driver *d = drivers; d; d = d->next)
        if (d->topology_changed && d->topology_changed())
            changed = true;
    if (!changed)
        return;
    klog(KLOG_INFO, "usb: port topology changed, rescanning controllers");
    uint32_t count = block_device_rescan_usb();
    klogf(KLOG_INFO, "usb: hotplug rescan complete, storage devices=%u", count);
}

uint32_t block_device_count(void)
{
    (void)block_device_init();
    uint32_t total = 0;
    for (struct block_driver *d = drivers; d; d = d->next)
        total += driver_count(d);
    return total;
}

bool block_device_get_info(uint32_t index, struct storage_device_info *info)
{
    if (!info)
        return false;
    (void)block_device_init();
    uint32_t local;
    struct block_driver *driver = locate(index, &local);
    if (!driver || !driver->get_device_info)
        return false;
    bool status = driver->get_device_info(local, info);
    if (status)
    {
        if (info->sector_size == 0)
        {
            klogf(KLOG_WARN, "storage: device %s reported zero sector size, using %u",
                  info->name, BLOCK_SECTOR_SIZE);
            info->sector_size = BLOCK_SECTOR_SIZE;
        }
        info->selected = active_driver == driver && active_index == local;
    }
    return status;
}

int32_t block_device_find(const char *name)
{
    if (!name)
        return -1;
    uint32_t count = block_device_count();
    for (uint32_t index = 0; index < count; index++)
    {
        struct storage_device_info info;
        if (block_device_get_info(index, &info) && strcmp(info.name, name) == 0)
        {
            return (int32_t)index;
        }
    }
    return -1;
}

int32_t block_device_list(struct storage_device_info *devices, uint32_t capacity)
{
    if (!devices || capacity == 0 || capacity > 0x7FFFFFFF)
        return -1;
    (void)block_device_init();
    uint32_t available = block_device_count();
    uint32_t count = 0;
    while (count < available && count < capacity)
    {
        if (!block_device_get_info(count, &devices[count]))
            return -1;
        count++;
    }
    return (int32_t)count;
}

bool block_device_select(uint32_t index)
{
    (void)block_device_init();
    uint32_t local;
    struct block_driver *driver = locate(index, &local);
    if (!driver || !select_in(driver, local))
        return false;
    active_driver = driver;
    active_index = local;
    if (driver_usb(driver))
        remember_usb(driver, local);
    else
        preferred_usb_valid = false;
    return true;
}

static bool fixed_run(struct block_driver *driver, bool write, uint32_t lba,
                      uint8_t *buffer, uint32_t count)
{
    uint32_t limit = driver->max_run_sectors ? driver->max_run_sectors
                                             : IO_LOCK_CHUNK_SECTORS;
    while (count)
    {
        uint32_t chunk = count > limit ? limit : count;
        bool held = io_dev_lock();
        bool ok = write ? driver->write_sectors(lba, buffer, chunk)
                        : driver->read_sectors(lba, buffer, chunk);
        io_dev_unlock(held);
        if (!ok)
            return false;
        io_account(write, chunk);
        io_throttle(chunk);
        lba += chunk;
        buffer += chunk * BLOCK_SECTOR_SIZE;
        count -= chunk;
    }
    return true;
}

static bool usb_run(struct block_driver *driver, bool write, uint32_t lba,
                    void *buffer, uint32_t count)
{
    usb_rescan_lock();
    bool ok = write ? usb_write_run(driver, lba, buffer, count)
                    : usb_read_run(driver, lba, buffer, count);
    usb_rescan_unlock();
    if (ok)
    {
        io_account(write, count);
        io_throttle(count);
    }
    return ok;
}

static bool block_run(bool write, uint32_t lba, void *buffer, uint32_t count)
{
    if (!count)
        return true;
    if (!buffer || !active_driver)
        return false;
    if (driver_usb(active_driver))
        return usb_run(active_driver, write, lba, buffer, count);
    return fixed_run(active_driver, write, lba, (uint8_t *)buffer, count);
}

bool block_device_read(uint32_t lba, void *buffer)
{
    return block_run(false, lba, buffer, 1);
}

bool block_device_write(uint32_t lba, const void *buffer)
{
    return block_run(true, lba, (void *)buffer, 1);
}

bool block_device_read_sectors(uint32_t lba, void *buffer, uint32_t count)
{
    return block_run(false, lba, buffer, count);
}

bool block_device_write_sectors(uint32_t lba, const void *buffer,
                                uint32_t count)
{
    return block_run(true, lba, (void *)buffer, count);
}

bool block_device_raw_run(uint32_t device_index, bool write, uint32_t lba,
                          void *buffer, uint32_t count)
{
    if (!buffer || !count)
        return false;
    uint32_t local;
    struct block_driver *driver = locate(device_index, &local);
    if (!driver)
        return false;
    struct block_driver *saved_driver = active_driver;
    uint32_t saved_index = active_index;
    bool ok;
    if (driver_usb(driver))
    {
        usb_rescan_lock();
        saved_driver = active_driver;
        saved_index = active_index;
        ok = select_in(driver, local);
        if (ok)
        {
            ok = write ? usb_write_run(driver, lba, buffer, count)
                       : usb_read_run(driver, lba, buffer, count);
            if (driver_usb(saved_driver))
                (void)select_in(saved_driver, saved_index);
        }
        active_driver = saved_driver;
        active_index = saved_index;
        usb_rescan_unlock();
        if (ok)
            io_account(write, count);
        return ok;
    }
    bool held = io_dev_lock();
    saved_driver = active_driver;
    saved_index = active_index;
    ok = select_in(driver, local);
    if (ok)
    {
        uint32_t limit = driver->max_run_sectors ? driver->max_run_sectors
                                                 : IO_LOCK_CHUNK_SECTORS;
        uint32_t done = 0;
        while (done < count && ok)
        {
            uint32_t chunk = count - done > limit ? limit : count - done;
            ok = write ? driver->write_sectors(lba + done,
                                               (uint8_t *)buffer +
                                                   (uint64_t)done * BLOCK_SECTOR_SIZE,
                                               chunk)
                       : driver->read_sectors(lba + done,
                                              (uint8_t *)buffer +
                                                  (uint64_t)done * BLOCK_SECTOR_SIZE,
                                              chunk);
            done += chunk;
        }
        active_driver = saved_driver;
        active_index = saved_index;
        if (saved_driver && !driver_usb(saved_driver))
            (void)select_in(saved_driver, saved_index);
    }
    io_dev_unlock(held);
    if (ok)
        io_account(write, count);
    return ok;
}

bool block_device_raw_flush(uint32_t device_index)
{
    uint32_t local;
    struct block_driver *driver = locate(device_index, &local);
    if (!driver)
        return false;
    if (!driver->flush)
        return true;
    struct block_driver *saved_driver;
    uint32_t saved_index;
    bool ok;
    if (driver_usb(driver))
    {
        usb_rescan_lock();
        saved_driver = active_driver;
        saved_index = active_index;
        ok = select_in(driver, local) && driver->flush();
        if (saved_driver && driver_usb(saved_driver))
            (void)select_in(saved_driver, saved_index);
        active_driver = saved_driver;
        active_index = saved_index;
        usb_rescan_unlock();
        return ok;
    }
    bool held = io_dev_lock();
    saved_driver = active_driver;
    saved_index = active_index;
    ok = select_in(driver, local) && driver->flush();
    active_driver = saved_driver;
    active_index = saved_index;
    if (saved_driver && !driver_usb(saved_driver))
        (void)select_in(saved_driver, saved_index);
    io_dev_unlock(held);
    return ok;
}

bool block_device_flush(void)
{
    if (!active_driver)
        return true;
    if (!active_driver->flush)
        return true;
    if (!driver_usb(active_driver))
    {
        bool held = io_dev_lock();
        bool ok = active_driver->flush();
        io_dev_unlock(held);
        return ok;
    }
    return active_driver->flush();
}

const char *block_device_name(void)
{
    if (active_driver && active_driver->device_name)
        return active_driver->device_name();
    return "none";
}

static uint32_t partition_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t partition_le64(const uint8_t *p)
{
    return (uint64_t)partition_le32(p) | ((uint64_t)partition_le32(p + 4) << 32);
}

bool block_partition_scan(uint32_t device_index, block_partition_fn visit,
                          void *arg)
{
    struct storage_device_info info;
    if (!visit || !block_device_get_info(device_index, &info))
        return false;
    uint8_t sector[BLOCK_SECTOR_SIZE];
    struct block_partition part;
    memset(&part, 0, sizeof(part));
    bool has_gpt =
        block_device_raw_run(device_index, false, 1, sector, 1) &&
        memcmp(sector, "EFI PART", 8) == 0;
    if (has_gpt)
    {
        uint64_t entries_lba = partition_le64(sector + 72);
        uint32_t entry_count = partition_le32(sector + 80);
        uint32_t entry_size = partition_le32(sector + 84);
        if (!entry_count || entry_size != 128 || entries_lba > UINT32_MAX)
            return false;
        uint32_t per = BLOCK_SECTOR_SIZE / 128;
        for (uint32_t i = 0; i < entry_count; i++)
        {
            if (i % per == 0 &&
                !block_device_raw_run(device_index, false,
                                      (uint32_t)entries_lba + i / per, sector, 1))
                break;
            const uint8_t *entry = sector + (i % per) * 128;
            bool used = false;
            for (int b = 0; b < 16; b++)
                if (entry[b])
                    used = true;
            if (!used)
                continue;
            uint64_t first = partition_le64(entry + 32);
            uint64_t last = partition_le64(entry + 40);
            if (first > UINT32_MAX || last < first || last > UINT32_MAX)
                continue;
            part.number = i + 1;
            part.lba = (uint32_t)first;
            part.sectors = (uint32_t)(last - first + 1);
            part.gpt = true;
            memcpy(part.type, entry, 16);
            if (visit(&part, arg))
                return true;
        }
        return false;
    }
    part.number = 0;
    part.lba = 0;
    part.sectors =
        info.sector_count > UINT32_MAX ? UINT32_MAX : (uint32_t)info.sector_count;
    if (visit(&part, arg))
        return true;
    if (!block_device_raw_run(device_index, false, 0, sector, 1))
        return false;
    for (uint32_t i = 0; i < 4; i++)
    {
        const uint8_t *entry = sector + 446 + i * 16;
        if (entry[4] != 0x83)
            continue;
        uint32_t lba = partition_le32(entry + 8);
        if (!lba)
            continue;
        part.number = i + 1;
        part.lba = lba;
        part.sectors = partition_le32(entry + 12);
        part.gpt = false;
        memset(part.type, 0, sizeof(part.type));
        if (visit(&part, arg))
            return true;
    }
    return false;
}
