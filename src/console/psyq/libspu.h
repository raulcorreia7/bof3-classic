/* SPDX-License-Identifier: MIT */
#ifndef PSYQ_LIBSPU_H
#define PSYQ_LIBSPU_H

#include "_abi.h"

#include <stdint.h>

enum
{
    SPU_OFF = 0,
    SPU_ON = 1,
    SPU_ON_ENV_OFF = 2,
    SPU_RESET = 3
};

enum
{
    SPU_TRANSFER_BY_DMA = 0,
    SPU_TRANSFER_BY_IO = 1
};

PSYQ_INLINE uint32_t SPU_KEYCH(int channel)
{
    return 1u << channel;
}

enum
{
    SPU_0CH = 1u << 0,
    SPU_1CH = 1u << 1,
    SPU_2CH = 1u << 2,
    SPU_3CH = 1u << 3,
    SPU_4CH = 1u << 4,
    SPU_5CH = 1u << 5,
    SPU_6CH = 1u << 6,
    SPU_7CH = 1u << 7,
    SPU_8CH = 1u << 8,
    SPU_9CH = 1u << 9,
    SPU_10CH = 1u << 10,
    SPU_11CH = 1u << 11,
    SPU_12CH = 1u << 12,
    SPU_13CH = 1u << 13,
    SPU_14CH = 1u << 14,
    SPU_15CH = 1u << 15,
    SPU_16CH = 1u << 16,
    SPU_17CH = 1u << 17,
    SPU_18CH = 1u << 18,
    SPU_19CH = 1u << 19,
    SPU_20CH = 1u << 20,
    SPU_21CH = 1u << 21,
    SPU_22CH = 1u << 22,
    SPU_23CH = 1u << 23,
    SPU_ALLCH = 0x00ffffffu
};

enum
{
    SPU_VOICE_VOLL = 1u << 0,
    SPU_VOICE_VOLR = 1u << 1,
    SPU_VOICE_VOLMODEL = 1u << 2,
    SPU_VOICE_VOLMODER = 1u << 3,
    SPU_VOICE_PITCH = 1u << 4,
    SPU_VOICE_NOTE = 1u << 5,
    SPU_VOICE_SAMPLE_NOTE = 1u << 6,
    SPU_VOICE_WDSA = 1u << 7,
    SPU_VOICE_ADSR_AMODE = 1u << 8,
    SPU_VOICE_ADSR_SMODE = 1u << 9,
    SPU_VOICE_ADSR_RMODE = 1u << 10,
    SPU_VOICE_ADSR_AR = 1u << 11,
    SPU_VOICE_ADSR_DR = 1u << 12,
    SPU_VOICE_ADSR_SR = 1u << 13,
    SPU_VOICE_ADSR_RR = 1u << 14,
    SPU_VOICE_ADSR_SL = 1u << 15,
    SPU_VOICE_LSAX = 1u << 16,
    SPU_VOICE_ADSR_ADSR1 = 1u << 17,
    SPU_VOICE_ADSR_ADSR2 = 1u << 18
};

enum
{
    SPU_COMMON_MVOLL = 1u << 0,
    SPU_COMMON_MVOLR = 1u << 1,
    SPU_COMMON_MVOLMODEL = 1u << 2,
    SPU_COMMON_MVOLMODER = 1u << 3,
    SPU_COMMON_RVOLL = 1u << 4,
    SPU_COMMON_RVOLR = 1u << 5,
    SPU_COMMON_CDVOLL = 1u << 6,
    SPU_COMMON_CDVOLR = 1u << 7,
    SPU_COMMON_CDREV = 1u << 8,
    SPU_COMMON_CDMIX = 1u << 9,
    SPU_COMMON_EXTVOLL = 1u << 10,
    SPU_COMMON_EXTVOLR = 1u << 11,
    SPU_COMMON_EXTREV = 1u << 12,
    SPU_COMMON_EXTMIX = 1u << 13
};

enum
{
    SPU_REV_MODE = 1u << 0,
    SPU_REV_DEPTHL = 1u << 1,
    SPU_REV_DEPTHR = 1u << 2,
    SPU_REV_DELAYTIME = 1u << 3,
    SPU_REV_FEEDBACK = 1u << 4
};

typedef struct
{
    int16_t left;
    int16_t right;
} SpuVolume;

typedef struct
{
    uint32_t voice;
    uint32_t mask;
    SpuVolume volume;
    SpuVolume volmode;
    SpuVolume volumex;
    uint16_t pitch;
    uint16_t note;
    uint16_t sample_note;
    int16_t envx;
    uint32_t addr;
    uint32_t loop_addr;
    int32_t a_mode;
    int32_t s_mode;
    int32_t r_mode;
    uint16_t ar;
    uint16_t dr;
    uint16_t sr;
    uint16_t rr;
    uint16_t sl;
    uint16_t adsr1;
    uint16_t adsr2;
} SpuVoiceAttr;

typedef struct
{
    uint32_t mask;
    int32_t mode;
    SpuVolume depth;
    int32_t delay;
    int32_t feedback;
} SpuReverbAttr;

typedef struct
{
    SpuVolume volume;
    int32_t reverb;
    int32_t mix;
} SpuExtAttr;

typedef struct
{
    uint32_t mask;
    SpuVolume mvol;
    SpuVolume mvolmode;
    SpuVolume mvolx;
    SpuExtAttr cd;
    SpuExtAttr ext;
} SpuCommonAttr;

typedef struct
{
    uint32_t mask;
    uint32_t queueing;
} SpuEnv;

typedef struct
{
    int8_t status;
    int8_t pad1;
    int8_t pad2;
    int8_t pad3;
    int32_t last_size;
    uint32_t buf_addr;
    uint32_t data_addr;
} SpuStVoiceAttr;

typedef struct
{
    int32_t size;
    int32_t low_priority;
    SpuStVoiceAttr voice[24];
} SpuStEnv;

typedef void (*SpuIRQCallbackProc)(void);
typedef void (*SpuTransferCallbackProc)(void);

PSYQ_ASSERT_SIZE(SpuVolume, SpuVolume, 4);
PSYQ_ASSERT_SIZE(SpuVoiceAttr, SpuVoiceAttr, 64);
PSYQ_ASSERT_SIZE(SpuReverbAttr, SpuReverbAttr, 20);
PSYQ_ASSERT_SIZE(SpuExtAttr, SpuExtAttr, 12);
PSYQ_ASSERT_SIZE(SpuCommonAttr, SpuCommonAttr, 40);
PSYQ_ASSERT_SIZE(SpuEnv, SpuEnv, 8);
PSYQ_ASSERT_SIZE(SpuStVoiceAttr, SpuStVoiceAttr, 16);
PSYQ_ASSERT_SIZE(SpuStEnv, SpuStEnv, 392);

PSYQ_EXTERN_C_BEGIN

void SpuInit(void);
void SpuInitHot(void);
void SpuStart(void);
void SpuQuit(void);
int32_t SpuSetMute(int32_t on_off);
int32_t SpuGetMute(void);

psx_long_t SpuSetTransferMode(psx_long_t mode);
psx_long_t SpuGetTransferMode(void);
psyq_ulong_t SpuSetTransferStartAddr(psyq_ulong_t addr);
uint32_t SpuGetTransferStartAddr(void);
psyq_ulong_t SpuWrite(uint8_t* addr, psyq_ulong_t size);
psyq_ulong_t SpuWrite0(psyq_ulong_t size);
psyq_ulong_t SpuRead(uint8_t* addr, psyq_ulong_t size);
psx_long_t SpuIsTransferCompleted(psx_long_t flag);
SpuTransferCallbackProc SpuSetTransferCallback(SpuTransferCallbackProc func);

psx_long_t SpuSetIRQ(psx_long_t on_off);
int32_t SpuGetIRQ(void);
psyq_ulong_t SpuSetIRQAddr(psyq_ulong_t addr);
uint32_t SpuGetIRQAddr(void);
SpuIRQCallbackProc SpuSetIRQCallback(SpuIRQCallbackProc func);

void SpuSetVoiceAttr(SpuVoiceAttr* arg);
void SpuGetVoiceAttr(SpuVoiceAttr* arg);
void SpuSetKey(psx_long_t on_off, psyq_ulong_t voice_bit);
void SpuSetKeyOnWithAttr(SpuVoiceAttr* attr);
psx_long_t SpuGetKeyStatus(psyq_ulong_t voice_bit);
void SpuGetAllKeysStatus(char* status);
psyq_ulong_t SpuFlush(psyq_ulong_t ev);

void SpuSetCommonAttr(SpuCommonAttr* attr);
void SpuGetCommonAttr(SpuCommonAttr* attr);
void SpuSetCommonMasterVolume(int16_t mvol_left, int16_t mvol_right);
void SpuSetCommonCDVolume(int16_t cd_left, int16_t cd_right);
void SpuSetCommonCDMix(int32_t cd_mix);
void SpuSetCommonCDReverb(int32_t cd_reverb);

void SpuSetVoiceVolume(int vNum, int16_t volL, int16_t volR);
void SpuGetVoiceVolume(int vNum, int16_t* volL, int16_t* volR);
void SpuSetVoicePitch(int vNum, uint16_t pitch);
void SpuGetVoicePitch(int vNum, uint16_t* pitch);
void SpuSetVoiceStartAddr(int vNum, uint32_t startAddr);
void SpuGetVoiceStartAddr(int vNum, uint32_t* startAddr);
void SpuSetVoiceADSR(int vNum, uint16_t ar, uint16_t dr, uint16_t sr, uint16_t rr, uint16_t sl);
void SpuSetVoiceADSRAttr(int vNum, uint16_t ar, uint16_t dr, uint16_t sr, uint16_t rr, uint16_t sl,
                         int32_t a_mode, int32_t s_mode, int32_t r_mode);

psx_long_t SpuSetReverb(psx_long_t on_off);
int32_t SpuGetReverb(void);
psx_long_t SpuSetReverbModeParam(SpuReverbAttr* attr);
void SpuGetReverbModeParam(SpuReverbAttr* attr);
psx_long_t SpuSetReverbDepth(SpuReverbAttr* attr);
int32_t SpuReserveReverbWorkArea(int32_t on_off);
psx_long_t SpuClearReverbWorkArea(psx_long_t mode);
psyq_ulong_t SpuSetReverbVoice(psx_long_t on_off, psyq_ulong_t voice_bit);
uint32_t SpuGetReverbVoice(void);
psyq_ulong_t SpuSetNoiseVoice(psx_long_t on_off, psyq_ulong_t voice_bit);
uint32_t SpuGetNoiseVoice(void);
psx_long_t SpuSetNoiseClock(psx_long_t n_clock);
psyq_ulong_t SpuSetPitchLFOVoice(psx_long_t on_off, psyq_ulong_t voice_bit);

psx_long_t SpuInitMalloc(psx_long_t num, char* top);
psx_long_t SpuMalloc(psx_long_t size);
psx_long_t SpuMallocWithStartAddr(psx_ulong_t addr, psx_long_t size);
void SpuFree(psx_ulong_t addr);

PSYQ_EXTERN_C_END

#endif
