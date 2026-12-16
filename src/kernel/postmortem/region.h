#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "pm_abi.h"

struct limine_memmap_response;

void pm_region_reserve(const struct limine_memmap_response *memmap, uint64_t hhdm_offset);
void pm_region_init(void);
bool pm_region_ready(void);
struct pm_info *pm_region_info(uint32_t *capacity);
__attribute__((noreturn)) void pm_region_enter(uint32_t reboot_seconds);

const struct pm_dump_header *pm_region_last_dump(void);
void pm_region_clear_dump(void);
