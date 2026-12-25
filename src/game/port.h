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

PSYQ_EXTERN_C_BEGIN

void* bof3_host_ptr(uint32_t address);
uint32_t bof3_guest_addr(const void* host);
uint64_t bof3_ot_encode_addr(uintptr_t addr);
void* bof3_ot_decode_addr(uint64_t addr);
#define PSX_ADDR bof3_host_ptr
#define PSX_GUEST_ADDR(host) bof3_guest_addr((const void*)(host))
#define PSYQ_OT_ENCODE_ADDR bof3_ot_encode_addr
#define PSYQ_OT_DECODE_ADDR bof3_ot_decode_addr

int Port_PlayLogoMovie(void);
void Port_OnFrameBoundary(void);
void Port_SetResumeSite(uint8_t site);
void Port_RunAreaSetupRecords(uint8_t* script);
int Port_ActivateOverlay(uint32_t load_arg, uint32_t first_word, uint32_t bytes_left);
void Port_OnEmiNextEntry(uint32_t emi_slot, uint32_t entry_slot, uint32_t type, uint32_t load_arg,
                         uint32_t first_word, uint32_t size);
#define HOOK_LOGO_MOVIE Port_PlayLogoMovie
#define HOOK_FRAME_BOUNDARY Port_OnFrameBoundary
#define HOOK_RESUME_SITE Port_SetResumeSite
#define HOOK_AREA_SETUP_RECORDS Port_RunAreaSetupRecords
#define HOOK_EMI_LOAD_ENTRY Port_ActivateOverlay
#define HOOK_EMI_NEXT_ENTRY Port_OnEmiNextEntry

void PS1_EnterCriticalSection(void);
void PS1_ExitCriticalSection(void);

PSYQ_DECLARE_FILE_IO_FUNCS();

PSYQ_EXTERN_C_END

#include "platform/mem.h"

PSYQ_INLINE uint8_t* bof3_kernel_ram(uint32_t offset)
{
    return (uint8_t*)bof3_host_ptr(0x80000100u + offset);
}

#undef KERNEL_RAM
#define KERNEL_RAM bof3_kernel_ram

#undef EnterCriticalSection
#undef ExitCriticalSection
#define EnterCriticalSection PS1_EnterCriticalSection
#define ExitCriticalSection PS1_ExitCriticalSection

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
