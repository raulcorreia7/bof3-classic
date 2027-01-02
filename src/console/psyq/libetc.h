/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
#ifndef PSYQ_LIBETC_H
#define PSYQ_LIBETC_H

#include "_abi.h"

#include <stdint.h>

enum
{
    MODE_NTSC = 0,
    MODE_PAL = 1
};

enum
{
    PADL2 = (1u << 0),
    PADR2 = (1u << 1),
    PADL1 = (1u << 2),
    PADR1 = (1u << 3),
    PADRup = (1u << 4),
    PADRright = (1u << 5),
    PADRdown = (1u << 6),
    PADRleft = (1u << 7),
    PADselect = (1u << 8),
    PADstart = (1u << 11),
    PADLup = (1u << 12),
    PADLright = (1u << 13),
    PADLdown = (1u << 14),
    PADLleft = (1u << 15)
};

PSYQ_EXTERN_C_BEGIN

int ResetCallback(void);
int StopCallback(void);
int RestartCallback(void);
int CheckCallback(void);

int VSync(int mode);
intptr_t VSyncCallback(void (*func)(void));

psx_long_t GetVideoMode(void);
psx_long_t SetVideoMode(psx_long_t mode);

void PadInit(int mode);
uint32_t PadRead(int id);
void PadStop(void);

PSYQ_EXTERN_C_END

#endif
