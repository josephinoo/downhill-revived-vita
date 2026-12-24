/* The Vita's guest address translation (finding 299): no room for an 8 GiB reservation and no aliased
   mappings, so each 4 MiB of guest address has a host base in a table and every view of RAM names the
   one 32 MiB block. Included by memory_access.h and guest.h; guest_memory_vita.c fills the table. */
#ifndef DHD_MEMORY_ACCESS_VITA_H
#define DHD_MEMORY_ACCESS_VITA_H
#include <stdint.h>
enum { VITA_PAGE_SHIFT = 22, VITA_PAGES = 1024 };
/* host address = vita_pages[address >> 22] + address. A window with no memory leads to the first
   4 MiB of the address space, which is never mapped: the access faults. */
extern uintptr_t vita_pages[VITA_PAGES];
uint32_t vita_guest_address(uintptr_t host);
static inline __attribute__((always_inline)) uint8_t *vita_host(uint32_t address)
{
    return (uint8_t *)(vita_pages[address >> VITA_PAGE_SHIFT] + address);
}
#endif
