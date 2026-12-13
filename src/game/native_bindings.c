#include "hooks/runtime.h"
#include "menu/save_data.h"
#include "slus/exports.h"
#include "sys/cd.h"

int Bof3IsTitleLoad(u8 site)
{
    return site == HOOK_RESUME_FIRST_LOAD || site == HOOK_RESUME_GAME_LOAD ||
           site == HOOK_RESUME_TITLE_LOAD;
}

u32* Bof3NativeEmiStepPtr(void)
{
    return &g_EmiStep;
}

void* Bof3NativeSeqStateA(void)
{
    return D_80148A50;
}

void* Bof3NativeSeqStateB(void)
{
    return D_8018E268;
}

unsigned long Bof3NativeSeqStride(void)
{
    return (unsigned long)SS_SEQ_TABSIZ;
}

unsigned long Bof3NativeSeqCount(void)
{
    return (unsigned long)(sizeof(D_80148A50) / SS_SEQ_TABSIZ);
}
