#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <arch/arch.h>

#define VMM_PAGE_PRESENT ARCH_PTE_PRESENT
#define VMM_PAGE_WRITABLE ARCH_PTE_WRITABLE
#define VMM_PAGE_USER ARCH_PTE_USER
#define VMM_PAGE_COW ARCH_PTE_COW
#define VMM_PAGE_SWAPENT ARCH_PTE_SWAPENT
#define VMM_PAGE_ANON ARCH_PTE_ANON
#define VMM_PAGE_SHARED ARCH_PTE_SHARED
#define VMM_PAGE_DEVICE ARCH_PTE_DEVICE
#define VMM_PAGE_NX ARCH_PTE_NX
#define VMM_PAGE_CACHE_BITS (ARCH_PTE_PWT | ARCH_PTE_PCD | ARCH_PTE_PAT)

void vmm_init(void);
bool vmm_init_cpu(void);
uint64_t vmm_kernel_address_space(void);
uint64_t vmm_create_address_space(void);
void vmm_destroy_address_space(uint64_t address_space);
bool vmm_map_page(uint64_t address_space, uint64_t virtual_address,
                  uint64_t physical_address, uint64_t flags);
bool vmm_map_new_pages(uint64_t address_space, uint64_t virtual_address,
                       uint64_t page_count, uint64_t flags);
bool vmm_protect_page(uint64_t address_space, uint64_t virtual_address,
                      uint64_t flags);
uint64_t vmm_translate(uint64_t address_space, uint64_t virtual_address);
bool vmm_user_range_accessible(uint64_t address_space, uint64_t address,
                               uint64_t size, bool writable);
uint64_t vmm_user_page_count(uint64_t address_space);
void vmm_switch_address_space(uint64_t address_space);
uint64_t vmm_clone_address_space(uint64_t source);
bool vmm_page_is_cow(uint64_t address_space, uint64_t virtual_address);
bool vmm_absorb_fault(uint64_t address_space, uint64_t page, bool write,
                      uint64_t *sink);
void vmm_release_absorbed(uint64_t address_space, uint64_t start, uint64_t end,
                          uint64_t sink);
bool vmm_handle_cow_fault(uint64_t address_space, uint64_t virtual_address,
                          uint64_t error_code);
bool vmm_user_address(uint64_t virtual_address);
int vmm_map_shared_page(uint64_t address_space, uint64_t virtual_address,
                        uint64_t physical_address, uint64_t flags);
bool vmm_map_new_pages_lazy(uint64_t address_space, uint64_t virtual_address,
                            uint64_t page_count, uint64_t flags);
uint64_t vmm_unmap_range(uint64_t address_space, uint64_t virtual_address,
                         uint64_t page_count);
uint64_t vmm_present_count(uint64_t address_space, uint64_t virtual_address,
                           uint64_t page_count);
bool vmm_protect_range(uint64_t address_space, uint64_t virtual_address,
                       uint64_t page_count, uint64_t flags, bool populate);uint64_t vmm_page_flags(uint64_t address_space, uint64_t virtual_address);
int vmm_map_zero_page(uint64_t address_space, uint64_t virtual_address,
                      uint64_t flags);
bool vmm_map_device_range(uint64_t address_space, uint64_t virtual_address,
                          uint64_t physical_address, uint64_t page_count,
                          uint64_t flags);
uint32_t vmm_swap_reclaim(uint32_t want_pages);
bool vmm_swap_unuse(uint32_t area);
void vmm_swap_pause(void);
void vmm_swap_resume(void);
// Виртуально непрерывный буфер ядра из разбросанных страниц (нули внутри).
void *kvmap_alloc(uint64_t pages);
void kvmap_free(void *address, uint64_t pages);
