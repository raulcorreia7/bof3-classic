/* SPDX-License-Identifier: MIT */
#ifndef PSYQ_LIBPAD_H
#define PSYQ_LIBPAD_H

#include "_abi.h"

#include <stdint.h>

enum
{
    PadStateDiscon = 0,
    PadStateFindPad = 1,
    PadStateFindCTP1 = 2,
    PadStateFindCTP2 = 3,
    PadStateReqInfo = 4,
    PadStateExecCmd = 5,
    PadStateStable = 6
};

enum
{
    InfoModeCurID = 1,
    InfoModeCurExID = 2,
    InfoModeCurExOffs = 3,
    InfoModeIdTable = 4
};

PSYQ_EXTERN_C_BEGIN

void PadInitDirect(uint8_t* pad1, uint8_t* pad2);
void PadInitMtap(uint8_t* pad1, uint8_t* pad2);
void PadInitGun(uint8_t* pad1, int len);
void PadStartCom(void);
void PadStopCom(void);
int PadGetState(int port);
int PadInfoMode(int port, int term, int offs);
int PadInfoAct(int port, int actno, int term);
int PadInfoComb(int port, int listno, int offs);
int PadSetMainMode(int port, int offs, int lock);
void PadSetAct(int port, uint8_t* data, int len);
int PadSetActAlign(int port, uint8_t* data);

PSYQ_EXTERN_C_END

#endif
