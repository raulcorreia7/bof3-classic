/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
#ifndef PSYQ_LIBPRESS_H
#define PSYQ_LIBPRESS_H

#include "_abi.h"

#include <stdint.h>

typedef struct
{
    uint8_t iq_y[64];
    uint8_t iq_c[64];
    int16_t dct[64];
} DECDCTENV;

PSYQ_ASSERT_SIZE(DECDCTENV, DECDCTENV, 256);

PSYQ_EXTERN_C_BEGIN

void DecDCTReset(int mode);
DECDCTENV* DecDCTGetEnv(DECDCTENV* env);
DECDCTENV* DecDCTPutEnv(DECDCTENV* env);
int DecDCTBufSize(psyq_ulong_t* bs);
int DecDCTvlc(psyq_ulong_t* bs, psyq_ulong_t* buf);
int DecDCTvlcSize(int size);
void DecDCTin(psyq_ulong_t* buf, int mode);
void DecDCTout(psyq_ulong_t* buf, int size);
int DecDCTinSync(int mode);
int DecDCToutSync(int mode);
int DecDCTinCallback(void (*func)(void));
int DecDCToutCallback(void (*func)(void));

PSYQ_EXTERN_C_END

#endif
