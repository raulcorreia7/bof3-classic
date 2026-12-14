// Retain PsyQ entry points from libpsyz.a in bof3-classic so the dynamically loaded game module
// resolves them from the host executable without pulling in unimplemented upstream stubs.
#include <stddef.h>

extern void InitCARD(void);
extern void SpuGetKeyStatus(void);
extern void SpuGetVoiceVolume(void);
extern void SpuQuit(void);
extern void SpuSetTransferMode(void);
extern void SpuSetVoiceVolume(void);
extern void SsEnd(void);
extern void SsInit(void);
extern void SsIsEos(void);
extern void SsSepClose(void);
extern void SsSepOpenJ(void);
extern void SsSepPlay(void);
extern void SsSepSetCrescendo(void);
extern void SsSepSetVol(void);
extern void SsSetMVol(void);
extern void SsSetMono(void);
extern void SsSetReservedVoice(void);
extern void SsSetSerialAttr(void);
extern void SsSetSerialVol(void);
extern void SsSetStereo(void);
extern void SsSetTableSize(void);
extern void SsSetTickMode(void);
extern void SsStart2(void);
extern void SsUtAllKeyOff(void);
extern void SsUtAutoPan(void);
extern void SsUtKeyOffV(void);
extern void SsUtKeyOnV(void);
extern void SsUtReverbOff(void);
extern void SsUtReverbOn(void);
extern void SsUtSetDetVVol(void);
extern void SsUtSetReverbType(void);
extern void SsVabClose(void);
extern void SsVabOpenHeadSticky(void);
extern void SsVabTransBodyPartly(void);
extern void SsVabTransCompleted(void);
extern void StartCARD(void);
extern void StopCARD(void);
extern void _card_clear(void);
extern void ratan2(void);

typedef void (*Bof3PsyqExportFn)(void);

#if defined(__GNUC__) || defined(__clang__)
__attribute__((used))
#endif
const Bof3PsyqExportFn g_bof3_psyq_module_exports[] = {
    &InitCARD,
    &SpuGetKeyStatus,
    &SpuGetVoiceVolume,
    &SpuQuit,
    &SpuSetTransferMode,
    &SpuSetVoiceVolume,
    &SsEnd,
    &SsInit,
    &SsIsEos,
    &SsSepClose,
    &SsSepOpenJ,
    &SsSepPlay,
    &SsSepSetCrescendo,
    &SsSepSetVol,
    &SsSetMVol,
    &SsSetMono,
    &SsSetReservedVoice,
    &SsSetSerialAttr,
    &SsSetSerialVol,
    &SsSetStereo,
    &SsSetTableSize,
    &SsSetTickMode,
    &SsStart2,
    &SsUtAllKeyOff,
    &SsUtAutoPan,
    &SsUtKeyOffV,
    &SsUtKeyOnV,
    &SsUtReverbOff,
    &SsUtReverbOn,
    &SsUtSetDetVVol,
    &SsUtSetReverbType,
    &SsVabClose,
    &SsVabOpenHeadSticky,
    &SsVabTransBodyPartly,
    &SsVabTransCompleted,
    &StartCARD,
    &StopCARD,
    &_card_clear,
    &ratan2,
    NULL,
};
