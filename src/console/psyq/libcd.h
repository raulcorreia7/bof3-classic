/* SPDX-License-Identifier: MIT */
#ifndef PSYQ_LIBCD_H
#define PSYQ_LIBCD_H

#include "_abi.h"

#include <stdint.h>

enum
{
    CdlNop = 0x01,
    CdlSetloc = 0x02,
    CdlPlay = 0x03,
    CdlForward = 0x04,
    CdlBackward = 0x05,
    CdlReadN = 0x06,
    CdlStandby = 0x07,
    CdlStop = 0x08,
    CdlPause = 0x09,
    CdlMute = 0x0b,
    CdlDemute = 0x0c,
    CdlSetfilter = 0x0d,
    CdlSetmode = 0x0e,
    CdlGetparam = 0x0f,
    CdlGetlocL = 0x10,
    CdlGetlocP = 0x11,
    CdlGetTN = 0x13,
    CdlGetTD = 0x14,
    CdlSeekL = 0x15,
    CdlSeekP = 0x16,
    CdlReadS = 0x1b
};

enum
{
    CdlNoIntr = 0x00,
    CdlDataReady = 0x01,
    CdlComplete = 0x02,
    CdlAcknowledge = 0x03,
    CdlDataEnd = 0x04,
    CdlDiskError = 0x05
};

enum
{
    CdlStatError = 0x01,
    CdlStatStandby = 0x02,
    CdlStatSeekError = 0x04,
    CdlStatShellOpen = 0x10,
    CdlStatRead = 0x20,
    CdlStatSeek = 0x40,
    CdlStatPlay = 0x80
};

enum
{
    CdlModeDA = 0x01,
    CdlModeAP = 0x02,
    CdlModeRept = 0x04,
    CdlModeSF = 0x08,
    CdlModeSize0 = 0x10,
    CdlModeSize1 = 0x20,
    CdlModeRT = 0x40,
    CdlModeSpeed = 0x80,
    CdlModeStream = 0x100,
    CdlModeStream2 = 0x120
};

typedef struct
{
    uint8_t minute;
    uint8_t second;
    uint8_t sector;
    uint8_t track;
} CdlLOC;

typedef struct
{
    uint8_t file;
    uint8_t chan;
    uint16_t pad;
} CdlFILTER;

typedef struct
{
    CdlLOC pos;
    uint32_t size;
    char name[16];
} CdlFILE;

typedef struct
{
    uint8_t val0;
    uint8_t val1;
    uint8_t val2;
    uint8_t val3;
} CdlATV;

typedef void (*CdlCB)(uint8_t status, uint8_t* result);

PSYQ_ASSERT_SIZE(CdlLOC, CdlLOC, 4);
PSYQ_ASSERT_SIZE(CdlFILTER, CdlFILTER, 4);
PSYQ_ASSERT_SIZE(CdlFILE, CdlFILE, 24);
PSYQ_ASSERT_SIZE(CdlATV, CdlATV, 4);

PSYQ_EXTERN_C_BEGIN

int CdInit(void);
int CdReset(int mode);
int CdStatus(void);
int CdMode(void);
int CdLastCom(void);
CdlLOC* CdLastPos(void);

int CdControl(uint8_t com, uint8_t* param, uint8_t* result);
int CdControlB(uint8_t com, uint8_t* param, uint8_t* result);
int CdControlF(uint8_t com, uint8_t* param);
int CdSync(int mode, uint8_t* result);
int CdReady(int mode, uint8_t* result);

CdlCB CdSyncCallback(CdlCB func);
CdlCB CdReadyCallback(CdlCB func);
CdlCB CdReadCallback(CdlCB func);

int CdGetSector(void* madr, int size);
int CdGetSector2(void* madr, int size);
int CdDataSync(int mode);

int CdRead(int sectors, uint32_t* buf, int mode);
int CdRead2(int32_t mode);
int CdReadSync(int mode, uint8_t* result);

CdlFILE* CdSearchFile(CdlFILE* fp, char* name);
int CdPosToInt(CdlLOC* p);
CdlLOC* CdIntToPos(int i, CdlLOC* p);
int CdMix(CdlATV* vol);
int CdSetDebug(int level);

void StSetRing(uint32_t* ring_addr, uint32_t ring_size);
void StClearRing(void);
void StUnSetRing(void);
uint32_t StFreeRing(uint32_t* base);
void StSetStream(uint32_t mode, uint32_t start_frame, uint32_t end_frame, void (*func1)(void),
                 void (*func2)(void));
void StSetMask(uint32_t mask, uint32_t start, uint32_t end);
void StCdInterrupt(void);
int32_t StGetNext(uint32_t** addr, uint32_t** header);
int32_t StGetNextS(uint32_t** addr, uint32_t** header);

PSYQ_EXTERN_C_END

PSYQ_INLINE int CdPause(void)
{
    return CdControl(CdlPause, (uint8_t*)0, (uint8_t*)0);
}

PSYQ_INLINE int CdSeekP(void* p)
{
    return CdControl(CdlSeekP, (uint8_t*)p, (uint8_t*)0);
}

#endif
