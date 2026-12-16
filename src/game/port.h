#ifndef BOF3_PORT_H
#define BOF3_PORT_H

#include <_abi.h>
#include <_backend.h>
#include <stdint.h>

#ifndef OT_TYPE
  #define OT_TYPE psyq_ot_tag_t
#endif
#ifndef O_TAG
  #define O_TAG psyq_ot_tag_t
#endif

void* bof3_host_ptr(uint32_t address);
uint32_t bof3_guest_addr(const void* host);
uint64_t bof3_ot_encode_addr(uintptr_t addr);
void* bof3_ot_decode_addr(uint64_t addr);
#define PSX_ADDR(address) bof3_host_ptr((uint32_t)(address))
#define PSX_GUEST_ADDR(host) bof3_guest_addr((const void*)(host))
#define PSYQ_OT_ENCODE_ADDR(addr) bof3_ot_encode_addr((uintptr_t)(addr))
#define PSYQ_OT_DECODE_ADDR(addr) bof3_ot_decode_addr((uint64_t)(addr))

int Port_PlayLogoMovie(void);
void Port_OnFrameBoundary(void);
void Port_SetResumeSite(uint8_t site);
int Port_ActivateOverlay(uint32_t load_arg, uint32_t first_word, uint32_t bytes_left);
void Port_OnEmiNextEntry(int emi_slot, int entry_slot, uint32_t type, uint32_t load_arg,
                         uint32_t first_word, uint32_t size);
uint32_t Port_HookEmiSlotLba(uint32_t slot, uint32_t fallback);
#define HOOK_LOGO_MOVIE() Port_PlayLogoMovie()
#define HOOK_FRAME_BOUNDARY() Port_OnFrameBoundary()
#define HOOK_RESUME_SITE(site) Port_SetResumeSite((uint8_t)(site))
#define HOOK_EMI_LOAD_ENTRY(load_arg, first_word, sz)                                              \
    Port_ActivateOverlay((uint32_t)(load_arg), (uint32_t)(first_word), (uint32_t)(sz))
#define HOOK_EMI_NEXT_ENTRY(emi_slot, entry_slot, type, load_arg, first_word, size)                \
    Port_OnEmiNextEntry((int)(emi_slot), (int)(entry_slot), (uint32_t)(type),                      \
                        (uint32_t)(load_arg), (uint32_t)(first_word), (uint32_t)(size))
#define HOOK_EMI_SLOT_LBA(slot, fallback)                                                          \
    Port_HookEmiSlotLba((uint32_t)(slot), (uint32_t)(fallback))

#include "platform/mem.h"

#undef KERNEL_RAM
#define KERNEL_RAM(offset) MEM_PTR(u8, 0x80000100u + (u32)(offset))

void PS1_EnterCriticalSection(void);
void PS1_ExitCriticalSection(void);
#undef EnterCriticalSection
#undef ExitCriticalSection
#define EnterCriticalSection PS1_EnterCriticalSection
#define ExitCriticalSection PS1_ExitCriticalSection

PSYQ_DECLARE_FILE_IO_FUNCS();
#undef open
#undef close
#undef read
#undef write
#undef lseek
#define open PsxBackend_Open
#define close PsxBackend_Close
#define read PsxBackend_Read
#define write PsxBackend_Write
#define lseek PsxBackend_Lseek

#endif
