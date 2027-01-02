/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
#ifndef PSYQ_LIBGTE_H
#define PSYQ_LIBGTE_H

#include "_abi.h"

#include <stdint.h>

enum
{
    ONE = 4096
};

typedef struct
{
    int16_t m[3][3];
    int32_t t[3];
} MATRIX;

typedef struct
{
    int32_t vx, vy, vz, pad;
} VECTOR;

typedef struct
{
    int16_t vx, vy, vz, pad;
} SVECTOR;

typedef struct
{
    uint8_t r, g, b, cd;
} CVECTOR;

typedef struct
{
    int16_t vx, vy;
} DVECTOR;

PSYQ_ASSERT_SIZE(MATRIX, MATRIX, 32);
PSYQ_ASSERT_SIZE(VECTOR, VECTOR, 16);
PSYQ_ASSERT_SIZE(SVECTOR, SVECTOR, 8);
PSYQ_ASSERT_SIZE(CVECTOR, CVECTOR, 4);
PSYQ_ASSERT_SIZE(DVECTOR, DVECTOR, 4);

PSYQ_EXTERN_C_BEGIN

void InitGeom(void);

MATRIX* MulMatrix(MATRIX* m0, MATRIX* m1);
MATRIX* MulMatrix2(MATRIX* m0, MATRIX* m1);
MATRIX* SetMulMatrix(MATRIX* m0, MATRIX* m1);
VECTOR* ApplyMatrix(MATRIX* m, SVECTOR* v0, VECTOR* v1);
VECTOR* ApplyRotMatrix(SVECTOR* v0, VECTOR* v1);
VECTOR* ApplyMatrixLV(MATRIX* m, VECTOR* v0, VECTOR* v1);
SVECTOR* ApplyMatrixSV(MATRIX* m, SVECTOR* v0, SVECTOR* v1);
MATRIX* RotMatrix(SVECTOR* r, MATRIX* m);
MATRIX* RotMatrixYXZ(SVECTOR* r, MATRIX* m);
MATRIX* RotMatrixZYX(SVECTOR* r, MATRIX* m);
MATRIX* RotMatrixX(psx_long_t r, MATRIX* m);
MATRIX* RotMatrixY(psx_long_t r, MATRIX* m);
MATRIX* RotMatrixZ(psx_long_t r, MATRIX* m);
MATRIX* TransMatrix(MATRIX* m, VECTOR* v);
MATRIX* ScaleMatrix(MATRIX* m, VECTOR* v);
MATRIX* TransposeMatrix(MATRIX* m0, MATRIX* m1);
MATRIX* CompMatrix(MATRIX* m0, MATRIX* m1, MATRIX* m2);

void MatrixNormal(MATRIX* m, MATRIX* n);
void MatrixNormal_0(MATRIX* m, MATRIX* n);
void MatrixNormal_1(MATRIX* m, MATRIX* n);
void MatrixNormal_2(MATRIX* m, MATRIX* n);

void SetRotMatrix(MATRIX* m);
void SetLightMatrix(MATRIX* m);
void SetColorMatrix(MATRIX* m);
void SetTransMatrix(MATRIX* m);
void PushMatrix(void);
void PopMatrix(void);
void ReadRotMatrix(MATRIX* m);
void ReadLightMatrix(MATRIX* m);
void ReadColorMatrix(MATRIX* m);
void SetBackColor(psx_long_t rbk, psx_long_t gbk, psx_long_t bbk);
void SetFarColor(psx_long_t rfc, psx_long_t gfc, psx_long_t bfc);
void SetGeomOffset(psx_long_t ofx, psx_long_t ofy);
void SetGeomScreen(psx_long_t h);
void ReadGeomOffset(int32_t* ofx, int32_t* ofy);
psx_long_t ReadGeomScreen(void);
void SetFogNear(psx_long_t a, psx_long_t h);
void SetFogNearFar(psx_long_t a, psx_long_t b, psx_long_t h);

void RotTrans(SVECTOR* v0, VECTOR* v1, int32_t* flag);
psx_long_t RotTransPers(SVECTOR* v0, int32_t* sxy, int32_t* p, int32_t* flag);
psx_long_t RotTransPers3(SVECTOR* v0, SVECTOR* v1, SVECTOR* v2, int32_t* sxy0, int32_t* sxy1,
                         int32_t* sxy2, int32_t* p, int32_t* flag);
psx_long_t RotTransPers4(SVECTOR* v0, SVECTOR* v1, SVECTOR* v2, SVECTOR* v3, int32_t* sxy0,
                         int32_t* sxy1, int32_t* sxy2, int32_t* sxy3, int32_t* p, int32_t* flag);
psx_long_t RotAverage3(SVECTOR* v0, SVECTOR* v1, SVECTOR* v2, int32_t* sxy0, int32_t* sxy1,
                       int32_t* sxy2, int32_t* p, int32_t* flag);
psx_long_t RotAverage4(SVECTOR* v0, SVECTOR* v1, SVECTOR* v2, SVECTOR* v3, int32_t* sxy0,
                       int32_t* sxy1, int32_t* sxy2, int32_t* sxy3, int32_t* p, int32_t* flag);
psx_long_t NormalClip(psx_long_t sxy0, psx_long_t sxy1, psx_long_t sxy2);
psx_long_t AverageZ3(psx_long_t sz0, psx_long_t sz1, psx_long_t sz2);
psx_long_t AverageZ4(psx_long_t sz0, psx_long_t sz1, psx_long_t sz2, psx_long_t sz3);

void DpqColor(CVECTOR* v0, psx_long_t p, CVECTOR* v1);
void NormalColorDpq(SVECTOR* v0, CVECTOR* v1, psx_long_t p, CVECTOR* v2);
void NormalColorCol(SVECTOR* v0, CVECTOR* v1, CVECTOR* v2);

void OuterProduct0(VECTOR* v0, VECTOR* v1, VECTOR* v2);
void OuterProduct12(VECTOR* v0, VECTOR* v1, VECTOR* v2);
psx_long_t SquareRoot0(psx_long_t a);
psx_long_t SquareRoot12(psx_long_t a);
int32_t Psyq_VectorNormal(VECTOR* v0, VECTOR* v1);
#define VectorNormal Psyq_VectorNormal
psx_long_t VectorNormalS(VECTOR* v0, SVECTOR* v1);
psx_long_t VectorNormalSS(SVECTOR* v0, SVECTOR* v1);

int32_t rsin(int32_t a);
int32_t rcos(int32_t a);
int32_t Psyq_csqrt(int32_t a);
#define csqrt Psyq_csqrt
psx_long_t ratan2(psx_long_t y, psx_long_t x);

PSYQ_EXTERN_C_END

#endif
