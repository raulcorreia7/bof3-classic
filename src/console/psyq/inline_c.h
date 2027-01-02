/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
#ifndef PSYQ_INLINE_C_H
#define PSYQ_INLINE_C_H

#include "_abi.h"

#include <stdint.h>

PSYQ_EXTERN_C_BEGIN

void PsxBackend_GteDataWrite(unsigned reg, unsigned int value);
unsigned int PsxBackend_GteDataRead(unsigned reg);
void PsxBackend_GteCommand(unsigned int cmd);

PSYQ_EXTERN_C_END

PSYQ_INLINE uint32_t psyq_gte_word(const void* p, unsigned i)
{
    return ((const uint32_t*)p)[i];
}

PSYQ_INLINE void gte_ldv0(const void* r0)
{
    PsxBackend_GteDataWrite(0, psyq_gte_word(r0, 0));
    PsxBackend_GteDataWrite(1, psyq_gte_word(r0, 1));
}

PSYQ_INLINE void gte_ldv3c(const void* r0)
{
    PsxBackend_GteDataWrite(0, psyq_gte_word(r0, 0));
    PsxBackend_GteDataWrite(1, psyq_gte_word(r0, 1));
    PsxBackend_GteDataWrite(2, psyq_gte_word(r0, 2));
    PsxBackend_GteDataWrite(3, psyq_gte_word(r0, 3));
    PsxBackend_GteDataWrite(4, psyq_gte_word(r0, 4));
    PsxBackend_GteDataWrite(5, psyq_gte_word(r0, 5));
}

PSYQ_INLINE void gte_rtps(void)
{
    PsxBackend_GteCommand(0x0180001u);
}

PSYQ_INLINE void gte_rtpt(void)
{
    PsxBackend_GteCommand(0x0280030u);
}

PSYQ_INLINE void gte_stsxy2(void* r0)
{
    *(uint32_t*)r0 = PsxBackend_GteDataRead(14);
}

PSYQ_INLINE void gte_stsxy(void* r0)
{
    *(uint32_t*)r0 = PsxBackend_GteDataRead(14);
}

PSYQ_INLINE void gte_stsxy3(void* r0, void* r1, void* r2)
{
    *(uint32_t*)r0 = PsxBackend_GteDataRead(12);
    *(uint32_t*)r1 = PsxBackend_GteDataRead(13);
    *(uint32_t*)r2 = PsxBackend_GteDataRead(14);
}

PSYQ_INLINE void gte_stszotz(void* r0)
{
    *(int32_t*)r0 = (int32_t)PsxBackend_GteDataRead(19) >> 2;
}

#endif
