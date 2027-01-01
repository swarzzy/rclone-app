#pragma once

#include <stdint.h>

typedef int8_t   i8;   typedef uint8_t  u8;
typedef int16_t  i16;  typedef uint16_t u16;
typedef int32_t  i32;  typedef uint32_t u32;
typedef int64_t  i64;  typedef uint64_t u64;
typedef int32_t  b32;
typedef float    f32;
typedef double   f64;
typedef uintptr_t uptr;

_Static_assert(sizeof(u8) == 1 && sizeof(u16) == 2 && sizeof(u32) == 4 && sizeof(u64) == 8, "integer sizes");
_Static_assert(sizeof(f32) == 4 && sizeof(f64) == 8, "float sizes");

// UTF-8 with a length, not NUL-terminated. The only string type (STYLE.md, Memory and strings).
typedef struct Str8
{
    u8* data;
    uptr size;
} Str8;

#define Str8Lit(s) ((Str8){(u8*)(s), sizeof(s) - 1})

#define ArrayCount(a) (sizeof(a) / sizeof((a)[0]))
#define Kilobytes(n) ((u64)(n) << 10)
#define Megabytes(n) ((u64)(n) << 20)
#define Gigabytes(n) ((u64)(n) << 30)
// NOTE: valueToAlign (a size, an offset or a pointer) rounded up to a multiple of type's alignment, as a uptr.
#define AlignTo(valueToAlign, type) (((uptr)(valueToAlign) + _Alignof(type) - 1) / _Alignof(type) * _Alignof(type))

#if defined(__clang__)
#define PrintfFormat(formatIndex, argsIndex) __attribute__((format(printf, formatIndex, argsIndex)))
#else
#define PrintfFormat(formatIndex, argsIndex) // NOTE: MSVC checks printf formats only under /analyze.
#endif

#if BUILD_DEBUG
#define Assert(c) do { if (!(c)) __debugbreak(); } while (0)
#else
#define Assert(c) ((void)sizeof(!(c))) // NOTE: Keeps variables used only in asserts referenced in release (C4189).
#endif
#define InvalidPath Assert(!"invalid path")

// NOTE: For HRESULT calls that fail only on programmer error. HRESULT is a long, so this needs no windows.h.
#define Win32Call(x) do { long win32CallResult = (x); Assert(win32CallResult >= 0); } while (0)
