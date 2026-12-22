/* SPDX-License-Identifier: MIT */
#ifndef PSYQ_LIBGPU_H
#define PSYQ_LIBGPU_H

#include "_abi.h"

#include <stdint.h>

#ifndef OT_TYPE
typedef psyq_ot_tag_t OT_TYPE;
#endif
#ifndef O_TAG
typedef psyq_ot_tag_t O_TAG;
#endif

typedef struct
{
    int16_t x;
    int16_t y;
    int16_t w;
    int16_t h;
} RECT;

typedef struct
{
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
} RECT32;

typedef struct
{
    O_TAG tag;
    uint32_t code[15];
} DR_ENV;

typedef struct
{
    RECT clip;
    int16_t ofs[2];
    RECT tw;
    uint16_t tpage;
    uint8_t dtd;
    uint8_t dfe;
    uint8_t isbg;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    DR_ENV dr_env;
} DRAWENV;

typedef struct
{
    RECT disp;
    RECT screen;
    uint8_t isinter;
    uint8_t isrgb24;
    uint8_t pad0;
    uint8_t pad1;
} DISPENV;

#if defined(__GNUC__) || defined(__clang__)
typedef struct __attribute__((__may_alias__, __packed__, __aligned__(4)))
#else
typedef struct
#endif
{
    uint64_t addr : 56;
    uint64_t len : 8;
} P_TAG_HEAD;

#if defined(__GNUC__) || defined(__clang__)
typedef struct __attribute__((__may_alias__, __packed__, __aligned__(4)))
#else
typedef struct
#endif
{
    uint64_t addr : 56;
    uint64_t len : 8;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
} P_TAG;

typedef struct
{
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
} P_CODE;

typedef struct
{
    O_TAG tag;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
    int16_t x0;
    int16_t y0;
    int16_t x1;
    int16_t y1;
    int16_t x2;
    int16_t y2;
} POLY_F3;

typedef struct
{
    O_TAG tag;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
    int16_t x0;
    int16_t y0;
    int16_t x1;
    int16_t y1;
    int16_t x2;
    int16_t y2;
    int16_t x3;
    int16_t y3;
} POLY_F4;

typedef struct
{
    O_TAG tag;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
    int16_t x0;
    int16_t y0;
    uint8_t u0;
    uint8_t v0;
    uint16_t clut;
    int16_t x1;
    int16_t y1;
    uint8_t u1;
    uint8_t v1;
    uint16_t tpage;
    int16_t x2;
    int16_t y2;
    uint8_t u2;
    uint8_t v2;
    uint16_t pad1;
} POLY_FT3;

typedef struct
{
    O_TAG tag;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
    int16_t x0;
    int16_t y0;
    uint8_t u0;
    uint8_t v0;
    uint16_t clut;
    int16_t x1;
    int16_t y1;
    uint8_t u1;
    uint8_t v1;
    uint16_t tpage;
    int16_t x2;
    int16_t y2;
    uint8_t u2;
    uint8_t v2;
    uint16_t pad1;
    int16_t x3;
    int16_t y3;
    uint8_t u3;
    uint8_t v3;
    uint16_t pad2;
} POLY_FT4;

typedef struct
{
    O_TAG tag;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
    int16_t x0;
    int16_t y0;
    uint8_t r1;
    uint8_t g1;
    uint8_t b1;
    uint8_t pad1;
    int16_t x1;
    int16_t y1;
    uint8_t r2;
    uint8_t g2;
    uint8_t b2;
    uint8_t pad2;
    int16_t x2;
    int16_t y2;
} POLY_G3;

typedef struct
{
    O_TAG tag;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
    int16_t x0;
    int16_t y0;
    uint8_t r1;
    uint8_t g1;
    uint8_t b1;
    uint8_t pad1;
    int16_t x1;
    int16_t y1;
    uint8_t r2;
    uint8_t g2;
    uint8_t b2;
    uint8_t pad2;
    int16_t x2;
    int16_t y2;
    uint8_t r3;
    uint8_t g3;
    uint8_t b3;
    uint8_t pad3;
    int16_t x3;
    int16_t y3;
} POLY_G4;

typedef struct
{
    O_TAG tag;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
    int16_t x0;
    int16_t y0;
    uint8_t u0;
    uint8_t v0;
    uint16_t clut;
    uint8_t r1;
    uint8_t g1;
    uint8_t b1;
    uint8_t p1;
    int16_t x1;
    int16_t y1;
    uint8_t u1;
    uint8_t v1;
    uint16_t tpage;
    uint8_t r2;
    uint8_t g2;
    uint8_t b2;
    uint8_t p2;
    int16_t x2;
    int16_t y2;
    uint8_t u2;
    uint8_t v2;
    uint16_t pad2;
} POLY_GT3;

typedef struct
{
    O_TAG tag;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
    int16_t x0;
    int16_t y0;
    uint8_t u0;
    uint8_t v0;
    uint16_t clut;
    uint8_t r1;
    uint8_t g1;
    uint8_t b1;
    uint8_t p1;
    int16_t x1;
    int16_t y1;
    uint8_t u1;
    uint8_t v1;
    uint16_t tpage;
    uint8_t r2;
    uint8_t g2;
    uint8_t b2;
    uint8_t p2;
    int16_t x2;
    int16_t y2;
    uint8_t u2;
    uint8_t v2;
    uint16_t pad2;
    uint8_t r3;
    uint8_t g3;
    uint8_t b3;
    uint8_t p3;
    int16_t x3;
    int16_t y3;
    uint8_t u3;
    uint8_t v3;
    uint16_t pad3;
} POLY_GT4;

typedef struct
{
    O_TAG tag;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
    int16_t x0;
    int16_t y0;
    int16_t x1;
    int16_t y1;
} LINE_F2;

typedef struct
{
    O_TAG tag;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
    int16_t x0;
    int16_t y0;
    uint8_t r1;
    uint8_t g1;
    uint8_t b1;
    uint8_t p1;
    int16_t x1;
    int16_t y1;
} LINE_G2;

typedef struct
{
    O_TAG tag;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
    int16_t x0;
    int16_t y0;
    int16_t x1;
    int16_t y1;
    int16_t x2;
    int16_t y2;
    uint32_t pad;
} LINE_F3;

typedef struct
{
    O_TAG tag;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
    int16_t x0;
    int16_t y0;
    uint8_t r1;
    uint8_t g1;
    uint8_t b1;
    uint8_t p1;
    int16_t x1;
    int16_t y1;
    uint8_t r2;
    uint8_t g2;
    uint8_t b2;
    uint8_t p2;
    int16_t x2;
    int16_t y2;
    uint32_t pad;
} LINE_G3;

typedef struct
{
    O_TAG tag;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
    int16_t x0;
    int16_t y0;
    int16_t x1;
    int16_t y1;
    int16_t x2;
    int16_t y2;
    int16_t x3;
    int16_t y3;
    uint32_t pad;
} LINE_F4;

typedef struct
{
    O_TAG tag;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
    int16_t x0;
    int16_t y0;
    uint8_t r1;
    uint8_t g1;
    uint8_t b1;
    uint8_t p1;
    int16_t x1;
    int16_t y1;
    uint8_t r2;
    uint8_t g2;
    uint8_t b2;
    uint8_t p2;
    int16_t x2;
    int16_t y2;
    uint8_t r3;
    uint8_t g3;
    uint8_t b3;
    uint8_t p3;
    int16_t x3;
    int16_t y3;
    uint32_t pad;
} LINE_G4;

typedef struct
{
    O_TAG tag;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
    int16_t x0;
    int16_t y0;
    uint8_t u0;
    uint8_t v0;
    uint16_t clut;
    int16_t w;
    int16_t h;
} SPRT;

typedef struct
{
    O_TAG tag;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
    int16_t x0;
    int16_t y0;
    uint8_t u0;
    uint8_t v0;
    uint16_t clut;
} SPRT_16;

typedef struct
{
    O_TAG tag;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
    int16_t x0;
    int16_t y0;
    uint8_t u0;
    uint8_t v0;
    uint16_t clut;
} SPRT_8;

typedef struct
{
    O_TAG tag;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
    int16_t x0;
    int16_t y0;
    int16_t w;
    int16_t h;
} TILE;

typedef struct
{
    O_TAG tag;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
    int16_t x0;
    int16_t y0;
} TILE_16;

typedef struct
{
    O_TAG tag;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
    int16_t x0;
    int16_t y0;
} TILE_8;

typedef struct
{
    O_TAG tag;
    uint8_t r0;
    uint8_t g0;
    uint8_t b0;
    uint8_t code;
    int16_t x0;
    int16_t y0;
} TILE_1;

typedef struct
{
    O_TAG tag;
    uint32_t code[2];
} DR_MODE;

typedef struct
{
    O_TAG tag;
    uint32_t code[2];
} DR_TWIN;

typedef struct
{
    O_TAG tag;
    uint32_t code[2];
} DR_AREA;

typedef struct
{
    O_TAG tag;
    uint32_t code[2];
} DR_OFFSET;

typedef struct
{
    O_TAG tag;
    uint32_t code[5];
} DR_MOVE;

typedef struct
{
    O_TAG tag;
    uint32_t code[3];
    uint32_t p[13];
} DR_LOAD;

typedef struct
{
    O_TAG tag;
    uint32_t code[1];
} DR_TPAGE;

typedef struct
{
    O_TAG tag;
    uint32_t code[2];
} DR_STP;

typedef struct
{
    O_TAG tag;
    uint32_t code[2];
} DR_MASK;

typedef struct
{
    uint32_t mode;
    RECT* crect;
    uint32_t* caddr;
    RECT* prect;
    uint32_t* paddr;
} TIM_IMAGE;

typedef struct
{
    char c;
    O_TAG t;
} psyq_ot_align_probe_t;

enum
{
    PSYQ_OT_ALIGN = (sizeof(psyq_ot_align_probe_t) - sizeof(O_TAG))
};

#define PSYQ_OT_SIZE(n) (((n) + PSYQ_OT_ALIGN - 1u) & ~(PSYQ_OT_ALIGN - 1u))

PSYQ_ASSERT_SIZE(OT_TYPE, OT_TYPE, 8);
PSYQ_ASSERT_SIZE(O_TAG, O_TAG, 8);
PSYQ_ASSERT_SIZE(RECT, RECT, 8);
PSYQ_ASSERT_SIZE(RECT32, RECT32, 16);
PSYQ_ASSERT_SIZE(DR_ENV, DR_ENV, PSYQ_OT_SIZE(68));
PSYQ_ASSERT_SIZE(DRAWENV, DRAWENV, PSYQ_OT_SIZE(PSYQ_OT_SIZE(28) + PSYQ_OT_SIZE(68)));
PSYQ_ASSERT_SIZE(DISPENV, DISPENV, 20);
PSYQ_ASSERT_SIZE(P_TAG, P_TAG, PSYQ_OT_SIZE(12));
PSYQ_ASSERT_SIZE(P_CODE, P_CODE, 4);
PSYQ_ASSERT_SIZE(POLY_F3, POLY_F3, PSYQ_OT_SIZE(24));
PSYQ_ASSERT_SIZE(POLY_F4, POLY_F4, PSYQ_OT_SIZE(28));
PSYQ_ASSERT_SIZE(POLY_FT3, POLY_FT3, PSYQ_OT_SIZE(36));
PSYQ_ASSERT_SIZE(POLY_FT4, POLY_FT4, PSYQ_OT_SIZE(44));
PSYQ_ASSERT_SIZE(POLY_G3, POLY_G3, PSYQ_OT_SIZE(32));
PSYQ_ASSERT_SIZE(POLY_G4, POLY_G4, PSYQ_OT_SIZE(40));
PSYQ_ASSERT_SIZE(POLY_GT3, POLY_GT3, PSYQ_OT_SIZE(44));
PSYQ_ASSERT_SIZE(POLY_GT4, POLY_GT4, PSYQ_OT_SIZE(56));
PSYQ_ASSERT_SIZE(LINE_F2, LINE_F2, PSYQ_OT_SIZE(20));
PSYQ_ASSERT_SIZE(LINE_G2, LINE_G2, PSYQ_OT_SIZE(24));
PSYQ_ASSERT_SIZE(LINE_F3, LINE_F3, PSYQ_OT_SIZE(28));
PSYQ_ASSERT_SIZE(LINE_G3, LINE_G3, PSYQ_OT_SIZE(36));
PSYQ_ASSERT_SIZE(LINE_F4, LINE_F4, PSYQ_OT_SIZE(32));
PSYQ_ASSERT_SIZE(LINE_G4, LINE_G4, PSYQ_OT_SIZE(44));
PSYQ_ASSERT_SIZE(SPRT, SPRT, PSYQ_OT_SIZE(24));
PSYQ_ASSERT_SIZE(SPRT_16, SPRT_16, PSYQ_OT_SIZE(20));
PSYQ_ASSERT_SIZE(SPRT_8, SPRT_8, PSYQ_OT_SIZE(20));
PSYQ_ASSERT_SIZE(TILE, TILE, PSYQ_OT_SIZE(20));
PSYQ_ASSERT_SIZE(TILE_16, TILE_16, PSYQ_OT_SIZE(16));
PSYQ_ASSERT_SIZE(TILE_8, TILE_8, PSYQ_OT_SIZE(16));
PSYQ_ASSERT_SIZE(TILE_1, TILE_1, PSYQ_OT_SIZE(16));
PSYQ_ASSERT_SIZE(DR_MODE, DR_MODE, PSYQ_OT_SIZE(16));
PSYQ_ASSERT_SIZE(DR_TWIN, DR_TWIN, PSYQ_OT_SIZE(16));
PSYQ_ASSERT_SIZE(DR_AREA, DR_AREA, PSYQ_OT_SIZE(16));
PSYQ_ASSERT_SIZE(DR_OFFSET, DR_OFFSET, PSYQ_OT_SIZE(16));
PSYQ_ASSERT_SIZE(DR_MOVE, DR_MOVE, PSYQ_OT_SIZE(28));
PSYQ_ASSERT_SIZE(DR_LOAD, DR_LOAD, PSYQ_OT_SIZE(72));
PSYQ_ASSERT_SIZE(DR_TPAGE, DR_TPAGE, PSYQ_OT_SIZE(12));
PSYQ_ASSERT_SIZE(DR_STP, DR_STP, PSYQ_OT_SIZE(16));
PSYQ_ASSERT_SIZE(DR_MASK, DR_MASK, PSYQ_OT_SIZE(16));

#define PSYQ_OT_TERM_ADDR 0x00ffffffffffffffULL
#ifndef PSYQ_OT_ENCODE_ADDR
PSYQ_INLINE uint64_t psyq_ot_encode_addr_default(uintptr_t addr)
{
    return (uint64_t)addr & PSYQ_OT_TERM_ADDR;
}

  #define PSYQ_OT_ENCODE_ADDR psyq_ot_encode_addr_default
#endif
#ifndef PSYQ_OT_DECODE_ADDR
PSYQ_INLINE void* psyq_ot_decode_addr_default(uint64_t addr)
{
    return (void*)(uintptr_t)addr;
}

  #define PSYQ_OT_DECODE_ADDR psyq_ot_decode_addr_default
#endif

PSYQ_INLINE void setlen(void* p, unsigned int len)
{
    ((P_TAG_HEAD*)p)->len = (uint64_t)len & 0xffULL;
}

PSYQ_INLINE uint8_t getlen(const void* p)
{
    return (uint8_t)((const P_TAG_HEAD*)p)->len;
}

PSYQ_INLINE uint64_t getaddr(const void* p)
{
    return (uint64_t)((const P_TAG_HEAD*)p)->addr;
}

PSYQ_INLINE void setcode(void* p, unsigned int code)
{
    ((P_TAG*)p)->code = (uint8_t)code;
}

PSYQ_INLINE uint8_t getcode(const void* p)
{
    return (uint8_t)((const P_TAG*)p)->code;
}

PSYQ_INLINE void setaddr(void* p, const void* addr)
{
    ((P_TAG_HEAD*)p)->addr = PSYQ_OT_ENCODE_ADDR((uintptr_t)addr) & PSYQ_OT_TERM_ADDR;
}

PSYQ_INLINE void* nextPrim(const void* p)
{
    uint64_t addr = getaddr(p);
    return addr == PSYQ_OT_TERM_ADDR ? (void*)0 : PSYQ_OT_DECODE_ADDR(addr);
}

PSYQ_INLINE int isendprim(const void* p)
{
    return getaddr(p) == PSYQ_OT_TERM_ADDR;
}

PSYQ_INLINE void termPrim(void* p)
{
    ((P_TAG_HEAD*)p)->addr = PSYQ_OT_TERM_ADDR;
}

PSYQ_INLINE void addPrim(void* ot, void* p)
{
    ((P_TAG_HEAD*)p)->addr = getaddr(ot) & PSYQ_OT_TERM_ADDR;
    setaddr(ot, p);
}

PSYQ_INLINE void addPrims(void* ot, void* p0, void* p1)
{
    ((P_TAG_HEAD*)p1)->addr = getaddr(ot) & PSYQ_OT_TERM_ADDR;
    setaddr(ot, p0);
}

PSYQ_INLINE void catPrim(void* p0, const void* p1)
{
    setaddr(p0, p1);
}

PSYQ_INLINE void setSemiTrans(void* p, int abe)
{
    uint8_t code = getcode(p);
    setcode(p, abe ? (code | 0x02u) : (code & ~0x02u));
}

PSYQ_INLINE void setShadeTex(void* p, int tge)
{
    uint8_t code = getcode(p);
    setcode(p, tge ? (code | 0x01u) : (code & ~0x01u));
}

PSYQ_INLINE uint16_t getTPage(int tp, int abr, int x, int y)
{
    uint32_t utp = (uint32_t)tp;
    uint32_t uabr = (uint32_t)abr;
    uint32_t ux = (uint32_t)x;
    uint32_t uy = (uint32_t)y;
    return (uint16_t)(((utp & 0x3u) << 7) | ((uabr & 0x3u) << 5) | ((uy & 0x100u) >> 4) |
                      ((ux & 0x3ffu) >> 6) | ((uy & 0x200u) << 2));
}

PSYQ_INLINE uint16_t getClut(int x, int y)
{
    return (uint16_t)(((uint32_t)y << 6) | (((uint32_t)x >> 4) & 0x3fu));
}

PSYQ_INLINE void setDrawTPage(DR_TPAGE* p, int dfe, int dtd, int tpage)
{
    setlen(p, 1);
    p->code[0] =
        0xe1000000u | (dtd ? 0x0200u : 0u) | (dfe ? 0x0400u : 0u) | ((uint32_t)tpage & 0x09ffu);
}

PSYQ_INLINE void setPolyF3(POLY_F3* p)
{
    setlen(p, 4);
    setcode(p, 0x20u);
}

PSYQ_INLINE void setPolyFT3(POLY_FT3* p)
{
    setlen(p, 7);
    setcode(p, 0x24u);
}

PSYQ_INLINE void setPolyG3(POLY_G3* p)
{
    setlen(p, 6);
    setcode(p, 0x30u);
}

PSYQ_INLINE void setPolyGT3(POLY_GT3* p)
{
    setlen(p, 9);
    setcode(p, 0x34u);
}

PSYQ_INLINE void setPolyF4(POLY_F4* p)
{
    setlen(p, 5);
    setcode(p, 0x28u);
}

PSYQ_INLINE void setPolyFT4(POLY_FT4* p)
{
    setlen(p, 9);
    setcode(p, 0x2cu);
}

PSYQ_INLINE void setPolyG4(POLY_G4* p)
{
    setlen(p, 8);
    setcode(p, 0x38u);
}

PSYQ_INLINE void setPolyGT4(POLY_GT4* p)
{
    setlen(p, 12);
    setcode(p, 0x3cu);
}

PSYQ_INLINE void setSprt8(SPRT_8* p)
{
    setlen(p, 3);
    setcode(p, 0x74u);
}

PSYQ_INLINE void setSprt16(SPRT_16* p)
{
    setlen(p, 3);
    setcode(p, 0x7cu);
}

PSYQ_INLINE void setSprt(SPRT* p)
{
    setlen(p, 4);
    setcode(p, 0x64u);
}

PSYQ_INLINE void setTile1(TILE_1* p)
{
    setlen(p, 2);
    setcode(p, 0x68u);
}

PSYQ_INLINE void setTile8(TILE_8* p)
{
    setlen(p, 2);
    setcode(p, 0x70u);
}

PSYQ_INLINE void setTile16(TILE_16* p)
{
    setlen(p, 2);
    setcode(p, 0x78u);
}

PSYQ_INLINE void setTile(TILE* p)
{
    setlen(p, 3);
    setcode(p, 0x60u);
}

PSYQ_INLINE void setLineF2(LINE_F2* p)
{
    setlen(p, 3);
    setcode(p, 0x40u);
}

PSYQ_INLINE void setLineG2(LINE_G2* p)
{
    setlen(p, 4);
    setcode(p, 0x50u);
}

PSYQ_INLINE void setLineF3(LINE_F3* p)
{
    setlen(p, 5);
    setcode(p, 0x48u);
    p->pad = 0x55555555u;
}

PSYQ_INLINE void setLineG3(LINE_G3* p)
{
    setlen(p, 7);
    setcode(p, 0x58u);
    p->pad = 0x55555555u;
}

PSYQ_INLINE void setLineF4(LINE_F4* p)
{
    setlen(p, 6);
    setcode(p, 0x4cu);
    p->pad = 0x55555555u;
}

PSYQ_INLINE void setLineG4(LINE_G4* p)
{
    setlen(p, 9);
    setcode(p, 0x5cu);
    p->pad = 0x55555555u;
}

PSYQ_INLINE void setRECT(RECT* r, int x, int y, int w, int h)
{
    r->x = (int16_t)x;
    r->y = (int16_t)y;
    r->w = (int16_t)w;
    r->h = (int16_t)h;
}

#define setTPage(p, tp, abr, x, y) ((p)->tpage = getTPage((tp), (abr), (x), (y)))
#define setClut(p, x, y) ((p)->clut = getClut((x), (y)))

#define setRGB0(p, _r0, _g0, _b0)                                                                  \
    ((p)->r0 = (uint8_t)(_r0), (p)->g0 = (uint8_t)(_g0), (p)->b0 = (uint8_t)(_b0))
#define setRGB1(p, _r1, _g1, _b1)                                                                  \
    ((p)->r1 = (uint8_t)(_r1), (p)->g1 = (uint8_t)(_g1), (p)->b1 = (uint8_t)(_b1))
#define setRGB2(p, _r2, _g2, _b2)                                                                  \
    ((p)->r2 = (uint8_t)(_r2), (p)->g2 = (uint8_t)(_g2), (p)->b2 = (uint8_t)(_b2))
#define setRGB3(p, _r3, _g3, _b3)                                                                  \
    ((p)->r3 = (uint8_t)(_r3), (p)->g3 = (uint8_t)(_g3), (p)->b3 = (uint8_t)(_b3))

#define setXY0(p, _x0, _y0) ((p)->x0 = (int16_t)(_x0), (p)->y0 = (int16_t)(_y0))
#define setXY2(p, _x0, _y0, _x1, _y1)                                                              \
    ((p)->x0 = (int16_t)(_x0), (p)->y0 = (int16_t)(_y0), (p)->x1 = (int16_t)(_x1),                 \
     (p)->y1 = (int16_t)(_y1))
#define setXY3(p, _x0, _y0, _x1, _y1, _x2, _y2)                                                    \
    ((p)->x0 = (int16_t)(_x0), (p)->y0 = (int16_t)(_y0), (p)->x1 = (int16_t)(_x1),                 \
     (p)->y1 = (int16_t)(_y1), (p)->x2 = (int16_t)(_x2), (p)->y2 = (int16_t)(_y2))
#define setXY4(p, _x0, _y0, _x1, _y1, _x2, _y2, _x3, _y3)                                          \
    ((p)->x0 = (int16_t)(_x0), (p)->y0 = (int16_t)(_y0), (p)->x1 = (int16_t)(_x1),                 \
     (p)->y1 = (int16_t)(_y1), (p)->x2 = (int16_t)(_x2), (p)->y2 = (int16_t)(_y2),                 \
     (p)->x3 = (int16_t)(_x3), (p)->y3 = (int16_t)(_y3))
#define setXYWH(p, _x0, _y0, _w, _h)                                                               \
    ((p)->x0 = (int16_t)(_x0), (p)->y0 = (int16_t)(_y0), (p)->x1 = (int16_t)((_x0) + (_w)),        \
     (p)->y1 = (int16_t)(_y0), (p)->x2 = (int16_t)(_x0), (p)->y2 = (int16_t)((_y0) + (_h)),        \
     (p)->x3 = (int16_t)((_x0) + (_w)), (p)->y3 = (int16_t)((_y0) + (_h)))
#define setWH(p, _w, _h) ((p)->w = (int16_t)(_w), (p)->h = (int16_t)(_h))

#define setUV0(p, _u0, _v0) ((p)->u0 = (uint8_t)(_u0), (p)->v0 = (uint8_t)(_v0))
#define setUV3(p, _u0, _v0, _u1, _v1, _u2, _v2)                                                    \
    ((p)->u0 = (uint8_t)(_u0), (p)->v0 = (uint8_t)(_v0), (p)->u1 = (uint8_t)(_u1),                 \
     (p)->v1 = (uint8_t)(_v1), (p)->u2 = (uint8_t)(_u2), (p)->v2 = (uint8_t)(_v2))
#define setUV4(p, _u0, _v0, _u1, _v1, _u2, _v2, _u3, _v3)                                          \
    ((p)->u0 = (uint8_t)(_u0), (p)->v0 = (uint8_t)(_v0), (p)->u1 = (uint8_t)(_u1),                 \
     (p)->v1 = (uint8_t)(_v1), (p)->u2 = (uint8_t)(_u2), (p)->v2 = (uint8_t)(_v2),                 \
     (p)->u3 = (uint8_t)(_u3), (p)->v3 = (uint8_t)(_v3))
#define setUVWH(p, _u0, _v0, _w, _h)                                                               \
    ((p)->u0 = (uint8_t)(_u0), (p)->v0 = (uint8_t)(_v0), (p)->u1 = (uint8_t)((_u0) + (_w)),        \
     (p)->v1 = (uint8_t)(_v0), (p)->u2 = (uint8_t)(_u0), (p)->v2 = (uint8_t)((_v0) + (_h)),        \
     (p)->u3 = (uint8_t)((_u0) + (_w)), (p)->v3 = (uint8_t)((_v0) + (_h)))

#define setVector(v, _x, _y, _z) ((v)->vx = (_x), (v)->vy = (_y), (v)->vz = (_z))

PSYQ_EXTERN_C_BEGIN

int ResetGraph(int mode);
int SetGraphDebug(int level);
void SetDispMask(int mask);
int DrawSync(int mode);
uintptr_t DrawSyncCallback(void (*func)(void));

int ClearImage(RECT* rect, uint8_t r, uint8_t g, uint8_t b);
int ClearImage2(RECT* rect, uint8_t r, uint8_t g, uint8_t b);
int LoadImage(RECT* rect, uint32_t* p);
int StoreImage(RECT* rect, uint32_t* p);
int MoveImage(RECT* rect, int x, int y);

OT_TYPE* ClearOTag(OT_TYPE* ot, int n);
OT_TYPE* ClearOTagR(OT_TYPE* ot, int n);
void DrawPrim(void* p);
void DrawOTag(OT_TYPE* p);
void DrawOTag2(OT_TYPE* p);
void DrawOTagEnv(OT_TYPE* p, DRAWENV* env);

DRAWENV* PutDrawEnv(DRAWENV* env);
DISPENV* PutDispEnv(DISPENV* env);
DRAWENV* GetDrawEnv(DRAWENV* env);
DISPENV* GetDispEnv(DISPENV* env);
DRAWENV* SetDefDrawEnv(DRAWENV* env, int x, int y, int w, int h);
DISPENV* SetDefDispEnv(DISPENV* env, int x, int y, int w, int h);

uint16_t GetTPage(int tp, int abr, int x, int y);
uint16_t GetClut(int x, int y);
uint16_t LoadTPage(uint32_t* pix, int tp, int abr, int x, int y, int w, int h);
uint16_t LoadClut(uint32_t* clut, int x, int y);
uint16_t LoadClut2(uint32_t* clut, int x, int y);

void AddPrim(void* ot, void* p);
void AddPrims(void* ot, void* p0, void* p1);
void CatPrim(void* p0, void* p1);
void TermPrim(void* p);
void SetSemiTrans(void* p, int abe);
void SetShadeTex(void* p, int tge);

void SetPolyF3(POLY_F3* p);
void SetPolyFT3(POLY_FT3* p);
void SetPolyG3(POLY_G3* p);
void SetPolyGT3(POLY_GT3* p);
void SetPolyF4(POLY_F4* p);
void SetPolyFT4(POLY_FT4* p);
void SetPolyG4(POLY_G4* p);
void SetPolyGT4(POLY_GT4* p);

void SetSprt8(SPRT_8* p);
void SetSprt16(SPRT_16* p);
void SetSprt(SPRT* p);

void SetTile1(TILE_1* p);
void SetTile8(TILE_8* p);
void SetTile16(TILE_16* p);
void SetTile(TILE* p);

void SetLineF2(LINE_F2* p);
void SetLineG2(LINE_G2* p);
void SetLineF3(LINE_F3* p);
void SetLineG3(LINE_G3* p);
void SetLineF4(LINE_F4* p);
void SetLineG4(LINE_G4* p);

void SetDrawMode(DR_MODE* p, int dfe, int dtd, int tpage, RECT* tw);
void SetTexWindow(DR_TWIN* p, RECT* tw);
void SetDrawArea(DR_AREA* p, RECT* r);
void SetDrawOffset(DR_OFFSET* p, uint16_t* ofs);
void SetDrawMove(DR_MOVE* p, RECT* rect, int x, int y);
void SetDrawLoad(DR_LOAD* p, RECT* rect);
void SetDrawStp(DR_STP* p, int pbw);
void SetDrawEnv(DR_ENV* dr_env, DRAWENV* env);

int OpenTIM(uint32_t* addr);
TIM_IMAGE* ReadTIM(TIM_IMAGE* timimg);

void FntLoad(int tx, int ty);
int FntOpen(int x, int y, int w, int h, int isbg, int n);
int FntPrint(int id, ...);
uint32_t* FntFlush(int id);

PSYQ_EXTERN_C_END

#endif
