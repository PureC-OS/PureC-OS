#include <mm/vmm.h>
#include <arch/arch.h>
#include "../kernel/smp/smp.h"
#include "../kernel/sync/spinlock.h"
#include <kernel/klog.h>
#include "../lib/string.h"
#include <mm/kmalloc.h>
#include <mm/oom.h>
#include <mm/pmm.h>
#include <mm/page.h>
#include <mm/swap.h>

static spinlock_t vmm_lock = SPINLOCK_INIT;
static uint64_t vmm_create_address_space_locked(void);
static void vmm_destroy_address_space_locked(uint64_t address_space);
static bool range_valid(uint64_t address_space, uint64_t virtual_address,
                        uint64_t page_count);
static bool vmm_map_page_locked(uint64_t address_space,
                                uint64_t virtual_address,
                                uint64_t physical_address, uint64_t flags);
static bool vmm_map_new_pages_locked(uint64_t address_space,
                                     uint64_t virtual_address,
                                     uint64_t page_count, uint64_t flags);
static uint64_t vmm_user_page_count_locked(uint64_t address_space);
static uint64_t *user_slot_locked(uint64_t address_space,
                                  uint64_t virtual_address);
static uint64_t *user_slot_skip_locked(uint64_t address_space,
                                       uint64_t virtual_address,
                                       uint64_t *next);

#define PAGE_ADDRESS_MASK ARCH_PTE_ADDR_MASK
static bool cow_resolve_slot(uint64_t *slot, uint64_t virtual_address);
static bool swap_in_page(uint64_t address_space, uint64_t virtual_address);
static void space_register(uint64_t address_space);
static bool spaces_grow(void);
static bool spaces_full_locked(void);
static void space_unregister(uint64_t address_space);
#define SWAP_ENTRY_KEEP (VMM_PAGE_WRITABLE | VMM_PAGE_USER | VMM_PAGE_NX | \
                         VMM_PAGE_COW | VMM_PAGE_ANON)
#define SWAP_SLOT_OF(entry) ((swap_slot_t)(((entry) & PAGE_ADDRESS_MASK) >> 12))
#define VMM_PAGE_ACCESSED ARCH_PTE_ACCESSED
#define VMM_PAGE_DIRTY ARCH_PTE_DIRTY
#define VMM_SPACES_MIN 64U
#define USER_TOP ARCH_MMU_USER_TOP

#define VMM_PAGE_ABSORB (VMM_PAGE_ANON | VMM_PAGE_SHARED)

static bool entry_absorbed(uint64_t entry)
{
  return (entry & (VMM_PAGE_PRESENT | VMM_PAGE_ABSORB)) ==
         (VMM_PAGE_PRESENT | VMM_PAGE_ABSORB);
}

static bool entry_swapped(uint64_t entry)
{
  return (entry & (VMM_PAGE_PRESENT | VMM_PAGE_SWAPENT)) == VMM_PAGE_SWAPENT;
}

static uint64_t kernel_address_space;
static void kvmap_init(void);

static void tlb_flush_space(uint64_t address_space, uint64_t virtual_address)
{
  if (!address_space || address_space == kernel_address_space ||
      virtual_address >= 0xFFFF800000000000ULL)
    smp_tlb_shootdown();
  else
    smp_tlb_shootdown_space(address_space);
}
static bool nx_enabled;
#define CR0_WP (1ULL << 16)
void vmm_init(void)
{
  kernel_address_space = arch_mmu_read_root();
  nx_enabled = arch_mmu_enable_nx();
  arch_mmu_enable_write_protect();
  arch_mmu_enable_smep();
  klogf(KLOG_OK, "vmm: kernel cr3=0x%llx nx=%s", kernel_address_space,
        nx_enabled ? "on" : "unsupported");
  kvmap_init();
}

bool vmm_init_cpu(void)
{
  if (!kernel_address_space)
    return false;
  if (nx_enabled && !arch_mmu_enable_nx())
    return false;
  arch_mmu_enable_write_protect();
  arch_mmu_enable_smep();
  vmm_switch_address_space(kernel_address_space);
  return true;
}

uint64_t vmm_kernel_address_space(void) { return kernel_address_space; }
static bool cow_resolve_slot(uint64_t *slot, uint64_t virtual_address)
{
  uint64_t entry = *slot;
  if (!(entry & VMM_PAGE_PRESENT) || !(entry & VMM_PAGE_USER))
    return false;
  if (entry & VMM_PAGE_WRITABLE)
    return true;
  if (!(entry & VMM_PAGE_COW))
    return false;
  uint64_t frame = entry & PAGE_ADDRESS_MASK;
  if (!pmm_frame_shared(frame))
  {
    *slot = (entry & ~VMM_PAGE_COW) | VMM_PAGE_WRITABLE;
    arch_tlb_flush_page(virtual_address);
    return true;
  }
  uint64_t copy = pmm_allocate_page();
  if (!copy)
    return false;
  memcpy(pmm_physical_to_virtual(copy), pmm_physical_to_virtual(frame),
         PMM_PAGE_SIZE);
  page_mark_user(copy);
  *slot = (entry & ~(PAGE_ADDRESS_MASK | VMM_PAGE_COW)) | copy |
          VMM_PAGE_WRITABLE;
  arch_tlb_flush_page(virtual_address);
  pmm_free_page(frame);
  return true;
}
static bool leaf_clone(uint64_t *source, uint64_t *destination)
{
  uint64_t entry = *source;
  if (!(entry & VMM_PAGE_PRESENT))
  {
    if (entry & VMM_PAGE_SWAPENT)
    {
      if (!swap_dup(SWAP_SLOT_OF(entry)))
        return false;
      *destination = entry;
    }
    return true;
  }
  uint64_t frame = entry & PAGE_ADDRESS_MASK;
  if (entry & VMM_PAGE_DEVICE)
  {
    *destination = entry;
    return true;
  }
  if (!pmm_frame_ref(frame))
    return false;
  if (!(entry & VMM_PAGE_SHARED) &&
      (entry & (VMM_PAGE_WRITABLE | VMM_PAGE_USER)) ==
          (VMM_PAGE_WRITABLE | VMM_PAGE_USER))
  {
    entry = (entry & ~VMM_PAGE_WRITABLE) | VMM_PAGE_COW;
    *source = entry;
  }
  *destination = entry;
  return true;
}

static void leaf_release(uint64_t entry)
{
  if (entry & VMM_PAGE_PRESENT)
  {
    if (!(entry & VMM_PAGE_DEVICE))
      pmm_free_page(entry & PAGE_ADDRESS_MASK);
  }
  else if (entry & VMM_PAGE_SWAPENT)
    swap_free(SWAP_SLOT_OF(entry));
}

static const struct arch_mmu_leaf_ops leaf_ops = {leaf_clone, leaf_release};

static uint64_t *user_slot_locked(uint64_t address_space,
                                  uint64_t virtual_address)
{
  return arch_mmu_walk(address_space, virtual_address, false, 0);
}

static uint64_t *user_slot_skip_locked(uint64_t address_space,
                                       uint64_t virtual_address,
                                       uint64_t *next)
{
  return arch_mmu_walk_skip(address_space, virtual_address, next);
}

static uint64_t vmm_user_page_count_locked(uint64_t address_space)
{
  if (!address_space || address_space == kernel_address_space)
    return 0;
  return arch_mmu_count_user_pages(address_space);
}

static uint64_t vmm_create_address_space_locked(void)
{
  uint64_t physical = arch_mmu_root_new(kernel_address_space);
  if (!physical)
    return 0;
  space_register(physical);
  return physical;
}

static void vmm_destroy_address_space_locked(uint64_t address_space)
{
  if (!address_space || address_space == kernel_address_space)
    return;
  space_unregister(address_space);
  struct arch_mmu_detached detached;
  arch_mmu_detach_user(address_space, &detached);
  tlb_flush_space(address_space, 0); /* Acknowledge before returning any frame to PMM. */
  arch_mmu_free_detached(&detached, &leaf_ops);
  pmm_free_page(address_space);
}

static bool vmm_map_page_locked(uint64_t address_space,
                                uint64_t virtual_address,
                                uint64_t physical_address, uint64_t flags)
{
  if ((virtual_address & (PMM_PAGE_SIZE - 1)) ||
      (physical_address & (PMM_PAGE_SIZE - 1)))
    return false;
  uint64_t *slot = arch_mmu_walk(address_space, virtual_address, true, flags);
  if (!slot)
    return false;
  if (*slot & (VMM_PAGE_PRESENT | VMM_PAGE_SWAPENT))
    return false;
  if ((flags & (VMM_PAGE_USER | VMM_PAGE_DEVICE)) == VMM_PAGE_USER)
    page_mark_user(physical_address);
  *slot = (physical_address & PAGE_ADDRESS_MASK) | VMM_PAGE_PRESENT |
          (flags & (VMM_PAGE_WRITABLE | VMM_PAGE_USER | VMM_PAGE_ANON |
                    VMM_PAGE_SHARED | VMM_PAGE_DEVICE)) |
          ((flags & VMM_PAGE_DEVICE) ? (flags & VMM_PAGE_CACHE_BITS) : 0) |
          arch_mmu_nx_bits(flags);
  return true;
}

static bool vmm_map_new_pages_locked(uint64_t address_space,
                                     uint64_t virtual_address,
                                     uint64_t page_count, uint64_t flags)
{
  if (!page_count)
    return false;
  if ((flags & VMM_PAGE_USER) && !oom_user_can_alloc(page_count))
    return false;
  for (uint64_t page = 0; page < page_count; page++)
  {
    uint64_t physical = pmm_allocate_page();
    if (!physical)
      return false;
    if (!vmm_map_page_locked(address_space,
                             virtual_address + page * PMM_PAGE_SIZE, physical,
                             flags | ((flags & VMM_PAGE_USER) ? VMM_PAGE_ANON : 0)))
    {
      pmm_free_page(physical);
      return false;
    }
  }
  return true;
}

static bool vmm_protect_page_locked(uint64_t *slot, uint64_t flags)
{
  uint64_t entry = __atomic_load_n(slot, __ATOMIC_RELAXED);
  uint64_t updated;
  do
  {
    if (!(entry & VMM_PAGE_PRESENT))
      return false;
    updated = (entry & PAGE_ADDRESS_MASK) | VMM_PAGE_PRESENT |
              (entry & (VMM_PAGE_ANON | VMM_PAGE_SHARED | VMM_PAGE_ACCESSED |
                        VMM_PAGE_DIRTY)) |
              (flags & (VMM_PAGE_WRITABLE | VMM_PAGE_USER)) |
              arch_mmu_nx_bits(flags);
  } while (!__atomic_compare_exchange_n(slot, &entry, updated, false,
                                        __ATOMIC_ACQ_REL, __ATOMIC_RELAXED));
  return true;
}

void vmm_switch_address_space(uint64_t address_space)
{
  if (!address_space || arch_mmu_read_root() == address_space)
    return;
  smp_note_cr3(address_space);
  arch_mmu_activate(address_space);
}

bool vmm_protect_page(uint64_t address_space, uint64_t virtual_address,
                      uint64_t flags)
{
  if (virtual_address & (PMM_PAGE_SIZE - 1))
    return false;
  for (;;)
  {
    uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
    uint64_t *slot = arch_mmu_walk(address_space, virtual_address, false, 0);
    bool swapped = slot && entry_swapped(*slot);
    bool result = slot && !swapped && vmm_protect_page_locked(slot, flags);
    if (!swapped)
      tlb_flush_space(address_space, virtual_address);
    spin_unlock_irqrestore(&vmm_lock, irq_flags);
    if (!swapped)
      return result;
    if (!swap_in_page(address_space, virtual_address))
      return false;
  }
}

uint64_t vmm_create_address_space(void)
{
  for (;;)
  {
    uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
    bool full = spaces_full_locked();
    uint64_t result = full ? 0 : vmm_create_address_space_locked();
    spin_unlock_irqrestore(&vmm_lock, irq_flags);
    if (!full)
      return result;
    if (!spaces_grow())
      return 0;
  }
}

void vmm_destroy_address_space(uint64_t address_space)
{
  uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
  vmm_destroy_address_space_locked(address_space);
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
}

bool vmm_map_page(uint64_t address_space, uint64_t virtual_address,
                  uint64_t physical_address, uint64_t flags)
{
  uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
  bool result = vmm_map_page_locked(address_space, virtual_address,
                                    physical_address, flags);
  tlb_flush_space(address_space, virtual_address);
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
  return result;
}

bool vmm_map_new_pages(uint64_t address_space, uint64_t virtual_address,
                       uint64_t page_count, uint64_t flags)
{
  uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
  bool result = vmm_map_new_pages_locked(address_space, virtual_address,
                                         page_count, flags);
  tlb_flush_space(address_space, virtual_address);
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
  return result;
}

uint64_t vmm_translate(uint64_t address_space, uint64_t virtual_address)
{
  uint64_t offset = virtual_address & (PMM_PAGE_SIZE - 1);
  for (;;)
  {
    uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
    uint64_t *slot = arch_mmu_walk(address_space, virtual_address, false, 0);
    uint64_t entry = slot ? *slot : 0;
    spin_unlock_irqrestore(&vmm_lock, irq_flags);
    if (entry & VMM_PAGE_PRESENT)
      return (entry & PAGE_ADDRESS_MASK) | offset;
    if (!entry_swapped(entry) ||
        !swap_in_page(address_space, virtual_address - offset))
      return 0;
  }
}

bool vmm_user_range_accessible(uint64_t address_space, uint64_t address,
                               uint64_t size, bool writable)
{
  if (!size)
    return true;
  if (address >= USER_TOP || size > USER_TOP - address)
    return false;
  uint64_t page = address & ~(PMM_PAGE_SIZE - 1);
  uint64_t last = (address + size - 1) & ~(PMM_PAGE_SIZE - 1);
  for (;;)
  {
    bool swapped = false;
    bool ok = true;
    uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
    for (;; page += PMM_PAGE_SIZE)
    {
      uint64_t *slot = arch_mmu_walk(address_space, page, false, 0);
      uint64_t entry = slot ? *slot : 0;
      swapped = entry_swapped(entry);
      if (swapped)
        break;
      ok = (entry & VMM_PAGE_PRESENT) && (entry & VMM_PAGE_USER) &&
           (!writable || (entry & VMM_PAGE_WRITABLE) ||
            cow_resolve_slot(slot, page));
      if (!ok || page == last)
        break;
    }
    spin_unlock_irqrestore(&vmm_lock, irq_flags);
    if (!swapped)
      return ok;
    if (!swap_in_page(address_space, page))
      return false;
  }
}

uint64_t vmm_user_page_count(uint64_t address_space)
{
  uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
  uint64_t result = vmm_user_page_count_locked(address_space);
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
  return result;
}

bool vmm_user_address(uint64_t virtual_address)
{
  return virtual_address < USER_TOP;
}

uint64_t vmm_clone_address_space(uint64_t source)
{
  if (!source || source == kernel_address_space)
    return 0;
  uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
  while (spaces_full_locked())
  {
    spin_unlock_irqrestore(&vmm_lock, irq_flags);
    if (!spaces_grow())
      return 0;
    irq_flags = spin_lock_irqsave(&vmm_lock);
  }
  uint64_t root = vmm_create_address_space_locked();
  uint64_t result = 0;
  if (root)
  {
    bool ok = arch_mmu_clone_user(source, root, &leaf_ops);
    if (ok)
      result = root;
    else
      vmm_destroy_address_space_locked(root);
  }
  tlb_flush_space(source, 0);
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
  return result;
}

bool vmm_handle_cow_fault(uint64_t address_space, uint64_t virtual_address,
                          uint64_t error_code)
{
  if (!address_space || address_space == kernel_address_space ||
      virtual_address >= USER_TOP)
    return false;
  uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
  uint64_t *slot = user_slot_locked(address_space,
                                    virtual_address & ~(PMM_PAGE_SIZE - 1));
  if (slot && entry_swapped(*slot))
  {
    spin_unlock_irqrestore(&vmm_lock, irq_flags);
    return swap_in_page(address_space, virtual_address & ~(PMM_PAGE_SIZE - 1));
  }
  if (!(error_code & 1) || !(error_code & 2))
  {
    spin_unlock_irqrestore(&vmm_lock, irq_flags);
    return false;
  }
  bool result = slot && cow_resolve_slot(slot,
                                         virtual_address & ~(PMM_PAGE_SIZE - 1));
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
  return result;
}

bool vmm_page_is_cow(uint64_t address_space, uint64_t virtual_address)
{
  uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
  uint64_t *slot = user_slot_locked(address_space,
                                    virtual_address & ~(PMM_PAGE_SIZE - 1));
  bool result = slot && (*slot & VMM_PAGE_PRESENT) && (*slot & VMM_PAGE_COW) &&
                pmm_frame_shared(*slot & PAGE_ADDRESS_MASK);
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
  return result;
}

bool vmm_absorb_fault(uint64_t address_space, uint64_t page, bool write,
                      uint64_t *sink)
{
  if (!address_space || address_space == kernel_address_space ||
      page >= USER_TOP || (page & (PMM_PAGE_SIZE - 1)))
    return false;
  if (!*sink)
  {
    uint64_t frame = pmm_allocate_page();
    if (!frame)
      return false;
    memset(pmm_physical_to_virtual(frame), 0, PMM_PAGE_SIZE);
    *sink = frame;
  }
  uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
  uint64_t *slot = user_slot_locked(address_space, page);
  uint64_t entry = slot ? *slot : 0;
  uint64_t replaced = 0;
  bool ok = true;
  if (!(entry & (VMM_PAGE_PRESENT | VMM_PAGE_SWAPENT)))
  {
    ok = pmm_frame_ref(*sink);
    if (ok && !vmm_map_page_locked(address_space, page, *sink,
                                   VMM_PAGE_USER | VMM_PAGE_WRITABLE |
                                       VMM_PAGE_NX | VMM_PAGE_ABSORB))
    {
      pmm_free_page(*sink);
      ok = false;
    }
  }
  else if ((entry & VMM_PAGE_PRESENT) && write && !(entry & VMM_PAGE_WRITABLE))
  {
    uint64_t frame = entry & PAGE_ADDRESS_MASK;
    if (entry & VMM_PAGE_DEVICE)
      ok = false;
    else if ((entry & VMM_PAGE_ANON) && !pmm_frame_shared(frame))
      *slot = (entry & ~VMM_PAGE_COW) | VMM_PAGE_WRITABLE;
    else
    {
      uint64_t copy = pmm_allocate_page();
      ok = copy != 0;
      if (ok)
      {
        memcpy(pmm_physical_to_virtual(copy), pmm_physical_to_virtual(frame),
               PMM_PAGE_SIZE);
        page_mark_user(copy);
        *slot = (entry & ~(PAGE_ADDRESS_MASK | VMM_PAGE_COW | VMM_PAGE_SHARED)) |
                copy | VMM_PAGE_WRITABLE | VMM_PAGE_ANON;
        replaced = frame;
      }
    }
  }
  arch_tlb_flush_page(page);
  if (replaced)
  {
    tlb_flush_space(address_space, page);
    pmm_free_page(replaced);
  }
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
  return ok;
}

void vmm_release_absorbed(uint64_t address_space, uint64_t start, uint64_t end,
                          uint64_t sink)
{
  uint64_t held = 0;
  uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
  for (uint64_t address = start; address < end;)
  {
    uint64_t next;
    uint64_t *slot = user_slot_skip_locked(address_space, address, &next);
    if (slot && (*slot & VMM_PAGE_PRESENT) &&
        (*slot & PAGE_ADDRESS_MASK) == sink)
    {
      *slot = 0;
      arch_tlb_flush_page(address);
      held++;
    }
    address = next;
  }
  if (held)
    tlb_flush_space(address_space, start);
  while (held--)
    pmm_free_page(sink);
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
}

bool vmm_map_new_pages_lazy(uint64_t address_space, uint64_t virtual_address,
                            uint64_t page_count, uint64_t flags)
{
  uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
  bool result = vmm_map_new_pages_locked(address_space, virtual_address,
                                         page_count, flags);
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
  return result;
}

int vmm_map_shared_page(uint64_t address_space, uint64_t virtual_address,
                        uint64_t physical_address, uint64_t flags)
{
  if (!address_space || address_space == kernel_address_space ||
      virtual_address >= USER_TOP || (virtual_address & (PMM_PAGE_SIZE - 1)))
    return -1;
  uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
  uint64_t *slot = user_slot_locked(address_space, virtual_address);
  if (slot && (*slot & (VMM_PAGE_PRESENT | VMM_PAGE_SWAPENT)))
  {
    spin_unlock_irqrestore(&vmm_lock, irq_flags);
    return 0;
  }
  bool ok = vmm_map_page_locked(address_space, virtual_address, physical_address,
                                (flags & ~VMM_PAGE_ANON) | VMM_PAGE_SHARED);
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
  return ok ? 1 : -1;
}

bool vmm_map_device_range(uint64_t address_space, uint64_t virtual_address,
                          uint64_t physical_address, uint64_t page_count,
                          uint64_t flags)
{
  if (!address_space || address_space == kernel_address_space ||
      (virtual_address & (PMM_PAGE_SIZE - 1)) ||
      (physical_address & (PMM_PAGE_SIZE - 1)) ||
      !range_valid(address_space, virtual_address, page_count))
    return false;
  uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
  bool ok = true;
  uint64_t done = 0;
  for (; done < page_count; done++)
  {
    uint64_t va = virtual_address + done * PMM_PAGE_SIZE;
    if (!vmm_map_page_locked(address_space, va,
                             physical_address + done * PMM_PAGE_SIZE,
                             (flags & ~(VMM_PAGE_ANON | VMM_PAGE_SHARED)) |
                                 VMM_PAGE_DEVICE | VMM_PAGE_USER))
    {
      ok = false;
      break;
    }
  }
  if (!ok)
    for (uint64_t i = 0; i < done; i++)
    {
      uint64_t *slot = user_slot_locked(address_space,
                                        virtual_address + i * PMM_PAGE_SIZE);
      if (slot)
        *slot = 0;
      arch_tlb_flush_page(virtual_address + i * PMM_PAGE_SIZE);
    }
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
  return ok;
}

int vmm_map_zero_page(uint64_t address_space, uint64_t virtual_address,
                      uint64_t flags)
{
  if (!address_space || address_space == kernel_address_space ||
      virtual_address >= USER_TOP || (virtual_address & (PMM_PAGE_SIZE - 1)))
    return -1;
  uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
  uint64_t *slot = user_slot_locked(address_space, virtual_address);
  if (slot && (*slot & (VMM_PAGE_PRESENT | VMM_PAGE_SWAPENT)))
  {
    spin_unlock_irqrestore(&vmm_lock, irq_flags);
    return 0;
  }
  bool ok = vmm_map_new_pages_locked(address_space, virtual_address, 1, flags);
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
  return ok ? 1 : -1;
}
static void vmm_page_prot_locked(uint64_t *slot, uint64_t flags)
{
  uint64_t entry = __atomic_load_n(slot, __ATOMIC_RELAXED);
  uint64_t base;
  do
  {
    base = entry & ~(VMM_PAGE_WRITABLE | VMM_PAGE_USER | VMM_PAGE_NX);
    if (flags & VMM_PAGE_USER)
      base |= VMM_PAGE_USER;
    if (arch_mmu_nx_bits(flags))
      base |= VMM_PAGE_NX;
    if ((flags & VMM_PAGE_WRITABLE) && !(entry & VMM_PAGE_COW))
      base |= VMM_PAGE_WRITABLE;
  } while (!__atomic_compare_exchange_n(slot, &entry, base, false,
                                        __ATOMIC_ACQ_REL, __ATOMIC_RELAXED));
}

static bool range_valid(uint64_t address_space, uint64_t virtual_address,
                        uint64_t page_count)
{
  return address_space && address_space != kernel_address_space &&
         !(virtual_address & (PMM_PAGE_SIZE - 1)) &&
         virtual_address < USER_TOP &&
         page_count <= (USER_TOP - virtual_address) / PMM_PAGE_SIZE;
}

uint64_t vmm_unmap_range(uint64_t address_space, uint64_t virtual_address,
                         uint64_t page_count)
{
  if (!range_valid(address_space, virtual_address, page_count))
    return 0;
  uint64_t end = virtual_address + page_count * PMM_PAGE_SIZE;
  uint64_t freed = 0;
  uint64_t frames[64];
  uint64_t held = 0;
  uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
  uint64_t address = virtual_address;
  while (address < end)
  {
    uint64_t next;
    uint64_t *slot = user_slot_skip_locked(address_space, address, &next);
    if (slot && (*slot & VMM_PAGE_PRESENT))
    {
      bool device = (*slot & VMM_PAGE_DEVICE) != 0;
      bool charged = !device && !entry_absorbed(*slot);
      if (!device)
        frames[held++] = *slot & PAGE_ADDRESS_MASK;
      *slot = 0;
      arch_tlb_flush_page(address);
      if (charged)
        freed++;
    }
    else if (slot && (*slot & VMM_PAGE_SWAPENT))
    {
      swap_free(SWAP_SLOT_OF(*slot));
      *slot = 0;
      freed++;
    }
    address = next;
    if (held == 64 || (address >= end && held))
    {
      tlb_flush_space(address_space, virtual_address);
      for (uint64_t i = 0; i < held; i++)
        pmm_free_page(frames[i]);
      held = 0;
    }
  }
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
  return freed;
}

uint64_t vmm_present_count(uint64_t address_space, uint64_t virtual_address,
                           uint64_t page_count)
{
  if (!range_valid(address_space, virtual_address, page_count))
    return 0;
  uint64_t end = virtual_address + page_count * PMM_PAGE_SIZE;
  uint64_t present = 0;
  uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
  uint64_t address = virtual_address;
  while (address < end)
  {
    uint64_t next;
    uint64_t *slot = user_slot_skip_locked(address_space, address, &next);
    if (slot && (*slot & (VMM_PAGE_PRESENT | VMM_PAGE_SWAPENT)))
      present++;
    address = next;
  }
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
  return present;
}

bool vmm_protect_range(uint64_t address_space, uint64_t virtual_address,
                       uint64_t page_count, uint64_t flags, bool populate)
{
  if (!range_valid(address_space, virtual_address, page_count))
    return false;
  uint64_t end = virtual_address + page_count * PMM_PAGE_SIZE;
  bool ok = true;
  uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
  uint64_t address = virtual_address;
  while (address < end && ok)
  {
    uint64_t next;
    uint64_t *slot = user_slot_skip_locked(address_space, address, &next);
    if (slot && entry_swapped(*slot))
    {
      tlb_flush_space(address_space, virtual_address);
      spin_unlock_irqrestore(&vmm_lock, irq_flags);
      ok = swap_in_page(address_space, address);
      irq_flags = spin_lock_irqsave(&vmm_lock);
      continue;
    }
    if (slot && (*slot & VMM_PAGE_PRESENT))
    {
      vmm_page_prot_locked(slot, flags);
      arch_tlb_flush_page(address);
    }
    else if (populate)
    {
      ok = vmm_map_new_pages_locked(address_space, address, 1, flags);
      next = address + PMM_PAGE_SIZE;
    }
    address = next;
  }
  tlb_flush_space(address_space, virtual_address);
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
  return ok;
}

uint64_t vmm_page_flags(uint64_t address_space, uint64_t virtual_address)
{
  if (!range_valid(address_space, virtual_address & ~(PMM_PAGE_SIZE - 1), 1))
    return 0;
  uint64_t result = 0;
  uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
  uint64_t *slot = user_slot_locked(address_space,
                                    virtual_address & ~(PMM_PAGE_SIZE - 1));
  if (slot && (*slot & (VMM_PAGE_PRESENT | VMM_PAGE_SWAPENT)))
  {
    uint64_t entry = *slot;
    result = VMM_PAGE_PRESENT | (entry & (VMM_PAGE_USER | VMM_PAGE_NX));
    if (entry & (VMM_PAGE_WRITABLE | VMM_PAGE_COW))
      result |= VMM_PAGE_WRITABLE;
  }
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
  return result;
}


static uint64_t *vmm_spaces;
static uint32_t vmm_space_count;
static uint32_t vmm_space_capacity;
static uint32_t swap_cursor_space;
static uint64_t swap_cursor_address;
static uint64_t swap_cursor_laps;
static volatile uint32_t swap_pause_count;

static void space_register(uint64_t address_space)
{
  vmm_spaces[vmm_space_count++] = address_space;
}

static bool spaces_full_locked(void)
{
  return vmm_space_count == vmm_space_capacity;
}

static bool spaces_grow(void)
{
  uint32_t seen = __atomic_load_n(&vmm_space_capacity, __ATOMIC_ACQUIRE);
  uint32_t capacity = seen ? seen * 2 : VMM_SPACES_MIN;
  uint64_t *fresh = kmalloc(capacity * sizeof(*fresh));
  if (!fresh)
    return false;
  uint64_t *unused = fresh;
  uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
  if (vmm_space_capacity == seen)
  {
    memcpy(fresh, vmm_spaces, vmm_space_count * sizeof(*fresh));
    unused = vmm_spaces;
    vmm_spaces = fresh;
    vmm_space_capacity = capacity;
  }
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
  kfree(unused);
  return true;
}

static void space_unregister(uint64_t address_space)
{
  for (uint32_t i = 0; i < vmm_space_count; i++)
  {
    if (vmm_spaces[i] != address_space)
      continue;
    vmm_spaces[i] = vmm_spaces[--vmm_space_count];
    if (swap_cursor_space >= vmm_space_count)
    {
      swap_cursor_space = 0;
      swap_cursor_address = 0;
    }
    return;
  }
}

/* Своп.
 * На диск и с диска ходим ТОЛЬКО без vmm_lock. Драйвер диска сам зовёт
 * vmm_translate, и под замком kswapd вставал намертво, ожидая сам себя.
 *
 * Пока пишем, страница остаётся на месте и ей можно пользоваться. Лишняя
 * ссылка не даёт отдать кадр, а сброшенный DIRTY палит всех, кто успел туда
 * написать: тогда копия на диске протухла, и страница остаётся в памяти.
 */
#define SWAP_SCAN_BUDGET 1024U

struct swap_victim
{
  uint64_t address_space;
  uint64_t address;
  uint64_t entry;
  swap_slot_t id;
};

enum swap_pick
{
  SWAP_PICK_FOUND,
  SWAP_PICK_AGAIN,
  SWAP_PICK_STOP
};

static bool space_registered(uint64_t address_space)
{
  for (uint32_t i = 0; i < vmm_space_count; i++)
    if (vmm_spaces[i] == address_space)
      return true;
  return false;
}

/* Затаскивает страницу обратно. true значит «посмотри ещё раз»: пока читали,
 * страницу мог вернуть соседний поток или вообще отмапить.
 */
static bool swap_in_space(uint64_t address_space, uint64_t virtual_address,
                          bool foreign)
{
  uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
  uint64_t *slot = foreign && !space_registered(address_space)
                       ? 0
                       : user_slot_locked(address_space, virtual_address);
  uint64_t entry = slot ? *slot : 0;
  if (!entry_swapped(entry))
  {
    spin_unlock_irqrestore(&vmm_lock, irq_flags);
    return true;
  }
  swap_slot_t id = SWAP_SLOT_OF(entry);
  bool pinned = swap_dup(id); // чтоб слот не отдали другому, пока читаем
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
  if (!pinned)
    return false;

  uint64_t frame = pmm_allocate_page_nozero();
  if (!frame && vmm_swap_reclaim(1))
    frame = pmm_allocate_page_nozero();
  if (!frame)
  {
    swap_free(id);
    return false;
  }
  if (!swap_read(id, pmm_physical_to_virtual(frame)))
  {
    pmm_free_page(frame);
    swap_free(id);
    klogf(KLOG_ERROR, "swap: read of area %u page %u failed",
          swap_slot_area(id), swap_slot_page(id));
    return false;
  }

  irq_flags = spin_lock_irqsave(&vmm_lock);
  slot = foreign && !space_registered(address_space)
             ? 0
             : user_slot_locked(address_space, virtual_address);
  bool installed = slot && *slot == entry;
  if (installed)
    page_mark_user(frame);
  if (installed)
    *slot = (frame & PAGE_ADDRESS_MASK) | VMM_PAGE_PRESENT | VMM_PAGE_ACCESSED |
            (entry & SWAP_ENTRY_KEEP);
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
  if (installed)
    swap_free(id);
  else
    pmm_free_page(frame);
  swap_free(id);
  return true;
}

static bool swap_in_page(uint64_t address_space, uint64_t virtual_address)
{
  return swap_in_space(address_space, virtual_address, false);
}

bool vmm_swap_unuse(uint32_t area)
{
  uint32_t index = 0;
  uint64_t address = 0;
  uint32_t budget = SWAP_SCAN_BUDGET;
  uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
  while (index < vmm_space_count)
  {
    if (!budget--)
    {
      spin_unlock_irqrestore(&vmm_lock, irq_flags);
      budget = SWAP_SCAN_BUDGET;
      irq_flags = spin_lock_irqsave(&vmm_lock);
      continue;
    }
    if (address >= USER_TOP)
    {
      index++;
      address = 0;
      continue;
    }
    uint64_t address_space = vmm_spaces[index];
    uint64_t here = address;
    uint64_t next;
    uint64_t *slot = user_slot_skip_locked(address_space, here, &next);
    address = next;
    if (!slot || !entry_swapped(*slot) ||
        swap_slot_area(SWAP_SLOT_OF(*slot)) != area)
      continue;
    spin_unlock_irqrestore(&vmm_lock, irq_flags);
    if (!swap_in_space(address_space, here, true))
      return false;
    irq_flags = spin_lock_irqsave(&vmm_lock);
  }
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
  return true;
}

static enum swap_pick swap_pick_locked(struct swap_victim *victim)
{
  if (!swap_enabled() ||
      __atomic_load_n(&swap_pause_count, __ATOMIC_ACQUIRE) || !vmm_space_count)
    return SWAP_PICK_STOP;
  for (uint32_t budget = SWAP_SCAN_BUDGET; budget; budget--)
  {
    if (swap_cursor_space >= vmm_space_count)
    {
      swap_cursor_space = 0;
      swap_cursor_address = 0;
      swap_cursor_laps++;
    }
    if (swap_cursor_address >= USER_TOP)
    {
      swap_cursor_space++;
      swap_cursor_address = 0;
      continue;
    }
    uint64_t address_space = vmm_spaces[swap_cursor_space];
    uint64_t address = swap_cursor_address;
    uint64_t next;
    uint64_t *slot = user_slot_skip_locked(address_space, address, &next);
    swap_cursor_address = next;
    if (!slot)
      continue;
    uint64_t entry = *slot;
    const uint64_t need = VMM_PAGE_PRESENT | VMM_PAGE_USER | VMM_PAGE_ANON;
    if ((entry & need) != need)
      continue;
    uint64_t frame = entry & PAGE_ADDRESS_MASK;
    if (pmm_frame_shared(frame))
      continue;
    if (entry & VMM_PAGE_ACCESSED)
    {
      __atomic_fetch_and(slot, ~VMM_PAGE_ACCESSED, __ATOMIC_ACQ_REL);
      continue;
    }
    swap_slot_t id = swap_alloc();
    if (!id)
      return SWAP_PICK_STOP;
    if (!pmm_frame_ref(frame))
    {
      swap_free(id);
      continue;
    }
    entry = __atomic_and_fetch(slot, ~VMM_PAGE_DIRTY, __ATOMIC_ACQ_REL);
    arch_tlb_flush_page(address);
    tlb_flush_space(address_space, address);
    *victim = (struct swap_victim){address_space, address, entry, id};
    return SWAP_PICK_FOUND;
  }
  return SWAP_PICK_AGAIN;
}

/* Копия на диске готова. Меняем запись, только если страница та же самая и в
 * неё никто не писал.
 */
static bool swap_commit_locked(const struct swap_victim *victim)
{
  if (__atomic_load_n(&swap_pause_count, __ATOMIC_ACQUIRE) ||
      !space_registered(victim->address_space))
    return false;
  uint64_t *slot = user_slot_locked(victim->address_space, victim->address);
  if (!slot)
    return false;
  uint64_t expected = victim->entry & ~VMM_PAGE_ACCESSED;
  uint64_t entry = __atomic_load_n(slot, __ATOMIC_ACQUIRE);
  uint64_t swapped = VMM_PAGE_SWAPENT | (victim->id << 12) |
                     (victim->entry & SWAP_ENTRY_KEEP);
  do
  {
    if ((entry & ~VMM_PAGE_ACCESSED) != expected)
      return false;
  } while (!__atomic_compare_exchange_n(slot, &entry, swapped, false,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
  arch_tlb_flush_page(victim->address);
  tlb_flush_space(victim->address_space, victim->address);
  return true;
}

uint32_t vmm_swap_reclaim(uint32_t want_pages)
{
  uint32_t done = 0;
  uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
  uint64_t first_lap = swap_cursor_laps;
  while (done < want_pages)
  {
    struct swap_victim victim;
    enum swap_pick pick = swap_pick_locked(&victim);
    /* Первый круг только снимает ACCESSED, поэтому сдаёмся после двух полных */
    if (pick == SWAP_PICK_STOP || swap_cursor_laps - first_lap > 2)
    {
      if (pick == SWAP_PICK_FOUND)
      {
        swap_free(victim.id);
        pmm_free_page(victim.entry & PAGE_ADDRESS_MASK);
      }
      break;
    }
    spin_unlock_irqrestore(&vmm_lock, irq_flags);
    if (pick == SWAP_PICK_AGAIN)
    {
      irq_flags = spin_lock_irqsave(&vmm_lock);
      continue;
    }

    uint64_t frame = victim.entry & PAGE_ADDRESS_MASK;
    bool written = swap_write(victim.id, pmm_physical_to_virtual(frame));
    irq_flags = spin_lock_irqsave(&vmm_lock);
    bool evicted = written && swap_commit_locked(&victim);
    if (evicted)
    {
      pmm_free_page(frame); // ссылка, которую держала таблица страниц
      done++;
    }
    else if (written)
    {
      swap_free(victim.id);
    }
    pmm_free_page(frame); // наша
    if (!written)
    {
      swap_mark_bad(victim.id);
      klogf(KLOG_ERROR, "swap: write of area %u page %u failed, slot retired",
            swap_slot_area(victim.id), swap_slot_page(victim.id));
      break;
    }
  }
  spin_unlock_irqrestore(&vmm_lock, irq_flags);
  return done;
}

void vmm_swap_pause(void)
{
  __atomic_add_fetch(&swap_pause_count, 1, __ATOMIC_ACQ_REL);
}

void vmm_swap_resume(void)
{
  __atomic_sub_fetch(&swap_pause_count, 1, __ATOMIC_ACQ_REL);
}

/*
 * Виртуальные диапазоны ядра под страницы, которые лежат в физике где попало
 * (kvmap). Берём один пустой PML4-слот в ядерной половине и создаём его
 * ЗАРАНЕЕ, пока ни один процесс не клонировал корень: новые адресные
 * пространства копируют PML4 целиком, так что PDPT у всех общий и всё, что мы
 * потом намапим снизу, видят все. Дальше аллокатор: bump-указатель плюс
 * список свободных кусков (kmalloc, без статических лимитов).
 */
struct kvmap_hole
{
  uint64_t start;
  uint64_t pages;
  struct kvmap_hole *next;
};

static spinlock_t kvmap_lock = SPINLOCK_INIT;
static uint64_t kvmap_base, kvmap_cursor, kvmap_end;
static struct kvmap_hole *kvmap_holes;

static void kvmap_init(void)
{
  uint64_t *pml4 = (uint64_t *)pmm_physical_to_virtual(kernel_address_space);
  for (uint64_t index = 510; index > 256; index--)
  {
    if (pml4[index] & VMM_PAGE_PRESENT)
      continue;
    uint64_t table = pmm_allocate_page();
    if (!table)
      break;
    page_mark(table, 1, PAGE_TABLE);
    pml4[index] = table | VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE;
    kvmap_base = 0xFFFF000000000000ULL | (index << 39);
    kvmap_cursor = kvmap_base;
    kvmap_end = kvmap_base + (1ULL << 39);
    return;
  }
  klogf(KLOG_ERROR, "vmm: kvmap region unavailable%s", "");
}

static uint64_t kvmap_range_get(uint64_t pages)
{
  uint64_t irq_flags = spin_lock_irqsave(&kvmap_lock);
  uint64_t result = 0;
  for (struct kvmap_hole **link = &kvmap_holes; *link; link = &(*link)->next)
  {
    struct kvmap_hole *hole = *link;
    if (hole->pages < pages)
      continue;
    result = hole->start;
    hole->start += pages * PMM_PAGE_SIZE;
    hole->pages -= pages;
    if (!hole->pages)
    {
      *link = hole->next;
      spin_unlock_irqrestore(&kvmap_lock, irq_flags);
      kfree(hole);
      return result;
    }
    break;
  }
  if (!result && kvmap_cursor && pages <= (kvmap_end - kvmap_cursor) / PMM_PAGE_SIZE)
  {
    result = kvmap_cursor;
    kvmap_cursor += pages * PMM_PAGE_SIZE;
  }
  spin_unlock_irqrestore(&kvmap_lock, irq_flags);
  return result;
}

static void kvmap_range_put(uint64_t start, uint64_t pages)
{
  struct kvmap_hole *node = kmalloc(sizeof(*node));
  uint64_t irq_flags = spin_lock_irqsave(&kvmap_lock);
  if (start + pages * PMM_PAGE_SIZE == kvmap_cursor)
  {
    kvmap_cursor = start; // хвост просто возвращаем указателю
    spin_unlock_irqrestore(&kvmap_lock, irq_flags);
    kfree(node);
    return;
  }
  if (!node)
  {
    // памяти на запись о дырке нет: виртуальный кусок теряем, это не страшно
    spin_unlock_irqrestore(&kvmap_lock, irq_flags);
    return;
  }
  node->start = start;
  node->pages = pages;
  node->next = kvmap_holes;
  kvmap_holes = node;
  spin_unlock_irqrestore(&kvmap_lock, irq_flags);
}

// Снимает отображение и отдаёт кадры. Страницы, которых нет, пропускает.
static void kvmap_unmap(uint64_t start, uint64_t pages)
{
  uint64_t frames[64];
  uint64_t done = 0;
  while (done < pages)
  {
    uint64_t held = 0;
    uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
    while (done < pages && held < 64)
    {
      uint64_t address = start + done * PMM_PAGE_SIZE;
      uint64_t *slot = arch_mmu_walk(kernel_address_space, address, false, 0);
      if (slot && (*slot & VMM_PAGE_PRESENT))
      {
        frames[held++] = *slot & PAGE_ADDRESS_MASK;
        *slot = 0;
        arch_tlb_flush_page(address);
      }
      done++;
    }
    if (held)
      smp_tlb_shootdown(); // другие ядра не должны видеть старые кадры
    spin_unlock_irqrestore(&vmm_lock, irq_flags);
    for (uint64_t i = 0; i < held; i++)
      pmm_free_page(frames[i]);
  }
}

void *kvmap_alloc(uint64_t pages)
{
  if (!pages)
    return 0;
  uint64_t start = kvmap_range_get(pages);
  if (!start)
    return 0;
  uint64_t mapped = 0;
  while (mapped < pages)
  {
    // страницы берём по одной и без vmm_lock: pmm сам себя запирает
    uint64_t frame = pmm_allocate_page();
    bool ok = frame != 0;
    if (ok)
    {
      uint64_t irq_flags = spin_lock_irqsave(&vmm_lock);
      ok = vmm_map_page_locked(kernel_address_space,
                               start + mapped * PMM_PAGE_SIZE, frame,
                               VMM_PAGE_WRITABLE | VMM_PAGE_NX);
      spin_unlock_irqrestore(&vmm_lock, irq_flags);
      if (!ok)
        pmm_free_page(frame);
    }
    if (!ok)
    {
      kvmap_unmap(start, mapped);
      kvmap_range_put(start, pages);
      return 0;
    }
    mapped++;
  }
  return (void *)(uintptr_t)start;
}

void kvmap_free(void *address, uint64_t pages)
{
  if (!address || !pages)
    return;
  kvmap_unmap((uint64_t)(uintptr_t)address, pages);
  kvmap_range_put((uint64_t)(uintptr_t)address, pages);
}
