#pragma once

#include "Base.h"

#include <math.h>

// NOTE: Ported from factory-game-2's Math.h. Not named Math.h: src is on the include path, so <math.h> would find this file.

typedef union Vector2
{
    struct
    {
        f32 x;
        f32 y;
    };
    f32 data[2];
} Vector2;

typedef union Vector3
{
    struct
    {
        f32 x;
        f32 y;
        f32 z;
    };
    f32 data[3];
} Vector3;

typedef union Vector4
{
    struct
    {
        f32 x;
        f32 y;
        f32 z;
        f32 w;
    };
    f32 data[4];
} Vector4;

// NOTE: Column-major; _RC names the element at row R, column C.
typedef union Matrix4x4
{
    Vector4 columns[4];
    f32 data[16];
    struct
    {
        f32 _11, _21, _31, _41;
        f32 _12, _22, _32, _42;
        f32 _13, _23, _33, _43;
        f32 _14, _24, _34, _44;
    };
} Matrix4x4;

static inline Vector2 MakeVector2(f32 x, f32 y)
{
    Vector2 v = {0};
    v.x = x;
    v.y = y;
    return v;
}

static inline Vector2 MakeVector2u(u32 x, u32 y)
{
    return MakeVector2((f32)x, (f32)y);
}

static inline Vector2 MakeVector2i(i32 x, i32 y)
{
    return MakeVector2((f32)x, (f32)y);
}

static inline Vector3 MakeVector3(f32 x, f32 y, f32 z)
{
    Vector3 v = {0};
    v.x = x;
    v.y = y;
    v.z = z;
    return v;
}

static inline Vector4 MakeVector4(f32 x, f32 y, f32 z, f32 w)
{
    Vector4 v = {0};
    v.x = x;
    v.y = y;
    v.z = z;
    v.w = w;
    return v;
}

static inline f32 fAbs(f32 a)
{
    return fabsf(a);
}

static inline f32 fMin(f32 a, f32 b)
{
    return fminf(a, b);
}

static inline f32 fMax(f32 a, f32 b)
{
    return fmaxf(a, b);
}

static inline i32 iMin(i32 a, i32 b)
{
    return a < b ? a : b;
}

static inline i32 iMax(i32 a, i32 b)
{
    return a > b ? a : b;
}

static inline f32 fClamp(f32 min, f32 v, f32 max)
{
    return fMin(max, fMax(min, v));
}

static inline i32 iClamp(i32 min, i32 v, i32 max)
{
    return iMin(max, iMax(min, v));
}

static inline f32 fLerp(f32 a, f32 t, f32 b)
{
    return (1.0f - t) * a + t * b;
}

static inline f32 fFloor(f32 a)
{
    return floorf(a);
}

static inline f32 fCeil(f32 a)
{
    return ceilf(a);
}

static inline f64 dFloor(f64 a)
{
    return floor(a);
}

static inline f32 fPow(f32 a, f32 p)
{
    return powf(a, p);
}

static inline Vector2 v2Lerp(Vector2 a, f32 t, Vector2 b)
{
    return MakeVector2(fLerp(a.x, t, b.x), fLerp(a.y, t, b.y));
}

static inline Vector2 v2Add(Vector2 a, Vector2 b)
{
    return MakeVector2(a.x + b.x, a.y + b.y);
}

static inline Vector2 v2Sub(Vector2 a, Vector2 b)
{
    return MakeVector2(a.x - b.x, a.y - b.y);
}

static inline Vector2 v2Scale(Vector2 a, f32 s)
{
    return MakeVector2(a.x * s, a.y * s);
}

static inline Vector4 v4Scale(Vector4 a, f32 s)
{
    return MakeVector4(a.x * s, a.y * s, a.z * s, a.w * s);
}

static inline Vector2 v2Hadamard(Vector2 a, Vector2 b)
{
    return MakeVector2(a.x * b.x, a.y * b.y);
}

static inline Vector2 v2Min(Vector2 a, Vector2 b)
{
    return MakeVector2(fMin(a.x, b.x), fMin(a.y, b.y));
}

static inline Vector2 v2Max(Vector2 a, Vector2 b)
{
    return MakeVector2(fMax(a.x, b.x), fMax(a.y, b.y));
}

static inline Matrix4x4 MakeMatrix4x4(void)
{
    Matrix4x4 m = {0};
    m._11 = 1.0f;
    m._22 = 1.0f;
    m._33 = 1.0f;
    m._44 = 1.0f;
    return m;
}

// NOTE: Parameters are not named near/far: windows.h defines those as empty macros.
static inline Matrix4x4 OrthoGLRH(f32 left, f32 right, f32 bottom, f32 top, f32 zNear, f32 zFar)
{
    Matrix4x4 m = {0};
    m._11 = 2.0f / (right - left);
    m._22 = 2.0f / (top - bottom);
    m._33 = 2.0f / (zFar - zNear);
    m._14 = -(right + left) / (right - left);
    m._24 = -(top + bottom) / (top - bottom);
    m._34 = -(zFar + zNear) / (zFar - zNear);
    m._44 = 1.0f;
    return m;
}
