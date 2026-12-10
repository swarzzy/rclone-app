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

#define ArrayCount(a) (sizeof(a) / sizeof((a)[0]))
#define Kilobytes(n) ((u64)(n) << 10)
#define Megabytes(n) ((u64)(n) << 20)

#if BUILD_DEBUG
#define Assert(c) do { if (!(c)) __debugbreak(); } while (0)
#else
#define Assert(c) ((void)sizeof(!(c))) // NOTE: Keeps variables used only in asserts referenced in release (C4189).
#endif
#define InvalidPath Assert(!"invalid path")
