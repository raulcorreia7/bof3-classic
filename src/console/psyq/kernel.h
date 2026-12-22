/* SPDX-License-Identifier: MIT */
#ifndef PSYQ_KERNEL_H
#define PSYQ_KERNEL_H

#include "_abi.h"

#include <stddef.h>
#include <stdint.h>

#if defined(__cplusplus) || (defined(__STDC_VERSION__) && __STDC_VERSION__ >= 202311L)
enum : uint32_t
#else
enum
#endif
{
    HwVBLANK = 0xf0000001u,
    HwGPU = 0xf0000002u,
    HwCdRom = 0xf0000003u,
    HwDMAC = 0xf0000004u,
    HwRTC0 = 0xf0000005u,
    HwRTC1 = 0xf0000006u,
    HwRTC2 = 0xf0000007u,
    HwCNTL = 0xf0000008u,
    HwSPU = 0xf0000009u,
    HwPIO = 0xf000000au,
    HwSIO = 0xf000000bu,
    HwCPU = 0xf0000010u,
    HwCARD = 0xf0000011u,
    HwCARD_0 = 0xf0000012u,
    HwCARD_1 = 0xf0000013u,
    SwCARD = 0xf4000001u,
    SwMATH = 0xf4000002u,
    DescEv = 0xf1000000u,
    RCntCNT0 = 0xf2000000u,
    RCntCNT1 = 0xf2000001u,
    RCntCNT2 = 0xf2000002u,
    RCntCNT3 = 0xf2000003u
};

enum
{
    EvSpINT = 0x00000002,
    EvSpIOE = 0x00000004,
    EvSpTIMOUT = 0x00000100,
    EvSpTRAP = 0x00001000,
    EvSpNEW = 0x00002000,
    EvSpERROR = 0x00008000
};

enum
{
    EvMdINTR = 0x1000,
    EvMdNOINTR = 0x2000
};

enum
{
    EvStUNUSED = 0x0000,
    EvStWAIT = 0x1000,
    EvStACTIVE = 0x2000,
    EvStALREADY = 0x4000
};

enum
{
    RCntMdINTR = 0x1000,
    RCntMdSC = 0x0001
};

#if defined(__cplusplus) || (defined(__STDC_VERSION__) && __STDC_VERSION__ >= 202311L)
enum : uint32_t
#else
enum
#endif
{
    CAUSE_BD = 0x80000000u,
    CAUSE_CEMASK = 0x30000000u,
    CAUSE_CESHIFT = 28,
    CAUSE_IPMASK = 0x0000ff00u,
    CAUSE_IPSHIFT = 8,
    CAUSE_EXCMASK = 0x0000003cu,
    CAUSE_EXCSHIFT = 2
};

struct ToT
{
    void* head;
    int32_t size;
};

struct TCB
{
    int32_t status;
    int32_t mode;
    uint32_t reg[40];
    int32_t system[6];
};

struct TCBH
{
    struct TCB* entry;
    int32_t flag;
};

struct EvCB
{
    uint32_t desc;
    int32_t status;
    int32_t spec;
    int32_t mode;
    int32_t (*FHandler)(void);
    int32_t system[2];
};

struct EXEC
{
    uint32_t pc0;
    uint32_t gp0;
    uint32_t t_addr;
    uint32_t t_size;
    uint32_t d_addr;
    uint32_t d_size;
    uint32_t b_addr;
    uint32_t b_size;
    uint32_t s_addr;
    uint32_t s_size;
    uint32_t sp;
    uint32_t fp;
    uint32_t gp;
    uint32_t ret;
    uint32_t base;
};

struct XF_HDR
{
    char key[8];
    uint32_t text;
    uint32_t data;
    struct EXEC exec;
    char title[60];
};

struct DIRENTRY
{
    char name[20];
    int32_t attr;
    int32_t size;
    struct DIRENTRY* next;
    int32_t head;
    char system[4];
};

PSYQ_ASSERT_SIZE(TCB, struct TCB, 192);
PSYQ_ASSERT_SIZE(EXEC, struct EXEC, 60);
PSYQ_ASSERT_SIZE(XF_HDR, struct XF_HDR, 136);

PSYQ_EXTERN_C_BEGIN

int32_t OpenEvent(uint32_t desc, int32_t spec, int32_t mode, int32_t (*func)(void));
int32_t CloseEvent(int32_t event);
int32_t EnableEvent(int32_t event);
int32_t DisableEvent(int32_t event);
int32_t WaitEvent(int32_t event);
int32_t TestEvent(int32_t event);
void DeliverEvent(uint32_t ev1, int32_t ev2);

void PS1_EnterCriticalSection(void);
void PS1_ExitCriticalSection(void);
#ifndef __cplusplus
  #undef EnterCriticalSection
  #undef ExitCriticalSection
  #define EnterCriticalSection PS1_EnterCriticalSection
  #define ExitCriticalSection PS1_ExitCriticalSection
#endif
void Exception(void);

int32_t OpenTh(int32_t (*func)(void), uint32_t sp, uint32_t gp);
int32_t CloseTh(int32_t thread);
int32_t ChangeTh(int32_t thread);

int32_t Load(char* name, struct EXEC* header);
int32_t Exec(struct EXEC* header, int32_t argc, char** argv);
int32_t LoadExec(char* name, uint32_t s_addr, uint32_t s_size);

uint32_t SetSp(uint32_t sp);
uint32_t GetSp(void);
void FlushCache(void);
void ChangeClearPAD(psx_long_t val);

void InitCARD(psx_long_t val);
psx_long_t StartCARD(void);
psx_long_t StopCARD(void);
void _bu_init(void);
int32_t _card_info(int32_t chan);
int32_t _card_load(int32_t chan);
int32_t _card_auto(int32_t val);
psx_long_t _card_clear(psx_long_t chan);
int32_t _card_read(int32_t chan, int32_t block, uint8_t* buf);
int32_t _card_write(int32_t chan, int32_t block, uint8_t* buf);
int32_t _card_status(int32_t drv);
int32_t _card_wait(int32_t drv);
void _new_card(void);

PSYQ_DECLARE_FILE_IO_FUNCS();
#ifndef __cplusplus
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
psx_long_t format(char* fs);
psx_long_t erase(char* name);
struct DIRENTRY* firstfile(char* name, struct DIRENTRY* dir);
struct DIRENTRY* nextfile(struct DIRENTRY* dir);
int32_t cd(char* name);

PSYQ_EXTERN_C_END

#endif
