#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <uapi/drivers/disk.h>
#include <uapi/drivers/storage_types.h>

#define BLOCK_SECTOR_SIZE 512
#define BLOCK_MULTI_MAX_SECTORS 32

#define BLOCK_DRIVER_FIXED 1u
#define BLOCK_DRIVER_USB 2u

struct usb_scan_status;

struct block_partition
{
    uint32_t number;
    uint32_t lba;
    uint32_t sectors;
    bool gpt;
    uint8_t type[16];
};

typedef bool (*block_partition_fn)(const struct block_partition *partition,
                                   void *arg);

struct block_driver
{
    const char *name;
    uint32_t order;
    uint32_t flags;
    uint32_t max_run_sectors;
    bool (*init)(uint32_t name_base);
    uint32_t (*device_count)(void);
    bool (*get_device_info)(uint32_t index, struct storage_device_info *info);
    bool (*select_device)(uint32_t index);
    bool (*read_sectors)(uint32_t lba, void *buffer, uint32_t count);
    bool (*write_sectors)(uint32_t lba, const void *buffer, uint32_t count);
    bool (*flush)(void);
    const char *(*device_name)(void);
    bool (*rescan)(uint32_t name_base);
    bool (*topology_changed)(void);
    void (*report)(void);
    struct block_driver *next;
};

bool block_driver_register(struct block_driver *driver);
bool block_driver_unregister(struct block_driver *driver);
bool block_driver_register_usb_status(void (*fill)(struct usb_scan_status *status,
                                                    bool verbose));
void block_device_usb_status(struct usb_scan_status *status, bool verbose);
bool block_device_init(void);
bool block_device_is_ready(void);
uint32_t block_device_rescan_usb(void);
void block_device_poll_usb_hotplug(void);
void block_device_begin_exclusive_io(void);
void block_device_end_exclusive_io(void);
uint32_t block_device_count(void);
int32_t block_device_list(struct storage_device_info *devices, uint32_t capacity);
bool block_device_get_info(uint32_t index, struct storage_device_info *info);
int32_t block_device_find(const char *name);
bool block_device_select(uint32_t index);
bool block_device_read(uint32_t lba, void *buffer);
bool block_device_write(uint32_t lba, const void *buffer);

bool block_device_read_sectors(uint32_t lba, void *buffer, uint32_t count);
bool block_device_write_sectors(uint32_t lba, const void *buffer,
                                uint32_t count);
bool block_device_raw_run(uint32_t device_index, bool write, uint32_t lba,
                          void *buffer, uint32_t count);
bool block_device_flush(void);
bool block_device_raw_flush(uint32_t device_index);
const char *block_device_name(void);
bool block_partition_scan(uint32_t device_index, block_partition_fn visit,
                         void *arg);
