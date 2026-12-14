#include "game/game.h"

#include "engine/area/map/map.h"
#include "hooks/runtime.h"
#include "menu/save_data.h"
#include "slus/exports.h"
#include "sys/cd.h"

#include <stddef.h>

// A record may contain 0xff operands. Only an opcode at a record boundary
// can terminate a stream. Carry any partial record into the next region.
int Bof3SetupPartEndsStream(const u8* bytes, size_t size, size_t* offset)
{
    while (*offset < size)
    {
        const u8 op = bytes[*offset];
        if (op == AREA_SETUP_CONTROL_STREAM_END)
        {
            return 1;
        }
        if (op < AREA_SETUP_CONTROL_IF)
        {
            *offset += s_ScriptOpcodeLengths[op >> 4];
        }
        else if (op == AREA_SETUP_CONTROL_IF || op == AREA_SETUP_CONTROL_IF_NOT)
        {
            *offset += 3;
        }
        else if (op == AREA_SETUP_CONTROL_IF_CHAIN || op == AREA_SETUP_CONTROL_CHAIN_ELSE_IF ||
                 op == AREA_SETUP_CONTROL_SET_SCENARIO_ID_BYTE)
        {
            *offset += 2;
        }
        else
        {
            ++*offset;
        }
    }
    *offset -= size;
    return 0;
}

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
