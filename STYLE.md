# C style guide

Plain C17, structs and functions. C++ only where an API truly needs it; D3D11 works from C through `COBJMACROS`. References at the end.

## Naming

No snake\_case except constants. Every function starts with its module prefix (`ui`, `rc`, `mm`, `sys`; 2-4 chars), so a module's API sorts and searches together. Layer prefixes keep the name of the OS or API they wrap (`win32`, `d3d11`).

| Kind | Style | Example |
| --- | --- | --- |
| Types (struct, enum, union) | PascalCase | `SyncJob`, `UiContext` |
| Functions | `moduleVerbNoun` | `uiButton`, `rcJobStart`, `mmStackPush` |
| Variables, fields, params | camelCase | `bytesDone` |
| Globals | `g_` + PascalCase | `g_App` |
| Enum values and flags | `Type_Value` | `JobState_Running`, `JobFlag_DryRun` |
| Enum count | `Type_Count`, last value | `JobState_Count` |
| Constants | UPPER\_SNAKE | `MAX_JOBS` |
| Function-like macros | PascalCase | `Assert`, `ArrayCount`, `PushStruct` |
| Platform and backend code | layer prefix + VerbNoun | `win32OpenWindow`, `d3d11CreateDevice` |
| Files | PascalCase | `Memory.c`, `Win32Platform.c` |

A reader must understand a name without reading the code around it. Never shorten a name to save typing or tokens; long is fine.

- Full words that say what the thing is or holds: `dirFirstBlock`, not `found`; `fileListScroll`, not `files`.
- A function name has a verb after the prefix: `fiGetFileEntrySize`, `fiAllocDirBlock`; not `fiEntrySize`, `fiNewBlock`, `fiBlockDir`.
- Units in the name: `Size` is bytes, `Length` is characters, `Count` is items, `Offset` is bytes from a start: `keyLength`, `nextEntryOffset`. (`Str8.size` and `Str32.size` are the old exception: bytes and characters.)
- A link says where it leads: `nextThisDirBlock`, `nextAnotherDirBlock`; not `next`, `nextDir`.
- Booleans read as a question: `isDirRow`, `hasParentRow`, `shouldNavigate`.
- A comment says what a name can't: the unit or the invariant, never a restatement of the name.

## Base types, macros and asserts

`Base.h` defines them; nothing else redefines them.

```c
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
#define AlignTo(valueToAlign, type) (((uptr)(valueToAlign) + _Alignof(type) - 1) / _Alignof(type) * _Alignof(type))

#if BUILD_DEBUG
#define Assert(c) do { if (!(c)) __debugbreak(); } while (0)
#else
#define Assert(c) ((void)sizeof(!(c))) // NOTE: Keeps variables used only in asserts referenced in release (C4189).
#endif
#define InvalidPath Assert(!"invalid path")
```

- Use these typedefs everywhere. `int`, `size_t`, `DWORD` and friends appear only at CRT and Win32 call sites.
- Sizes, byte counts and offsets are `uptr`. Write sizes as `Kilobytes(n)` or `Megabytes(n)`, not shifts.
- `b32` is true when nonzero; never compare it with `== 1`.
- `Assert` is for programmer errors only. Anything from outside (rclone exit codes and output, files, the network, user input) is checked and shown in the UI, never asserted.
- A function that can fail returns `b32` and fills out-params, or returns a small result struct with an error `Str8`. No error-code enums unless the caller actually branches on them.
- Named constants, no magic numbers.
- Formatting goes through stb_sprintf (`stbsp_snprintf`), not the CRT's `snprintf`.
- Constants in headers are `#define` or `static const`. A plain `const` in a C header has external linkage.
- A header holds only what callers use. Module-private types and functions stay in its `.c`; a struct callers only pass around is opaque (`typedef struct UiContext UiContext;`). Internals a sibling file or the tests need go in a private header that says so (`Input.h`, `UiInternal.h`).
- Pass state as a parameter when that is convenient; don't reach for a global. A global system (`g_App`, a backend's device) is the exception, to be avoided.
- Functions defined in headers are `static inline`. A C `inline` without `static` emits no definition.
- `Win32Call(x)` wraps `HRESULT` calls and breaks into the debugger on failure.

## Formatting

4 spaces, no tabs. Return type, name and parameters on one line; braces on their own lines.

```c
b32 rcJobStart(RcloneJob* job, Str8 src, Str8 dst)
{
    if (job->state != JobState_Idle)
    {
        return 0;
    }

    for (i32 i = 0; i < job->argCount; i += 1)
    {
        // NOTE: rclone wants one argument per argv slot, no shell quoting.
        ...
    }
    return 1;
}
```

- Every `if`, `for`, `while`, `switch` case and function body is in braces on its own lines, even one statement.
- Separate logical steps inside a function with blank lines.
- No heavy one-liners; split a long expression into named locals.
- No inline compound literals such as `x = (Rect){f(a, b), c, d};`. Use a local with designated initialisers, one field per line:

```c
DrawRect clip =
{
    .x0 = 0,
    .y0 = 0,
    .x1 = (i32)width,
    .y1 = (i32)height,
};
rListReset(&list, clip);
```
- The `*` sticks to the type: `u8* data`. One pointer declaration per line.
- Declare variables at first use. Zero-initialise with `= {0}` (`{}` in C++).
- `//` comments only. They say why, not what. Markers: `// TODO:` and `// NOTE:`.
- No hard line limit; break a line when it stops fitting a laptop screen.

## Memory and strings

No `malloc` or `free`. Memory is `VirtualAlloc` pages carved by stacks, arenas and pools.

- The main tool is a stack: a bump allocator over reserved pages, committed as it grows, with mark and rewind. One permanent stack, one frame stack rewound every frame, one per rclone job that dies with it. Scratch work is a mark and rewind on the frame stack.
- Every `.c` file that takes stack marks defines `MM_SCOPE_NAME` at the top and undefines it at the end. Use the same subsystem name across related files. Use `mmStackGetMark` for small allocations (shown as "uncategorized") and `mmStackGetMarkNamed` for allocations above roughly 1 KB.
- Create memory structs (stacks and block allocators) only at the app root (appInit in App.c, or in the test for tests) and pass them down to the modules that use them, so every allocation is easy to trace. A module never reserves its own. The platform layer's startup stack is exempt.
- A zeroed struct is a valid empty state, so `= {0}` is all most things need.
- Prefer fixed-capacity arrays where a hard limit makes sense (jobs, remotes). No container library.
- Strings have a length, no NUL terminator.
- Text shown or worked on is UTF-32 (`Str32`, `Str32Lit`), converted where it enters the app (JSON parse, OS call, file read): UI, remote listings and paths on screen, edit fields, clipboard, typed input. UTF-8 (`Str8`) lives only in storage and at OS, file and network boundaries (`utf8ToStr32`, `utf8FromStr32`). No code steps through UTF-8 bytes.
- Internal text that is never shown to the user or translated, and is always ASCII (command-line flags, JSON keys, rc method names, log format strings), stays one-byte `Str8` or `char*`: one byte is one character, no conversion.
- The platform layer converts to UTF-16 at the call site and uses only `W` Win32 functions, so non-ASCII paths work.

## Layers

Layers talk through a few plain functions and structs.

- **Platform** (`Win32Platform.c`) is the only file that includes `windows.h`: `WinMain`, window, input, clock, file dialogs, processes. App code calls a short platform API (`sysReadFile`, `sysSpawnProcess`). Input is read through `sysGetKeyDown` and friends, never raw `keys[]`. Machine constants known at startup (page size) go in `SysInfo`, given to `appInit`.
- **Renderer** sees only a draw list: vertices, indices, commands with a clip rect and texture id (`Renderer.h`). A backend is a file picked at build time; no vtables.
- **D3D11 backend** (`D3D11Renderer.c`) is C with `COBJMACROS`, its own translation unit. Shaders are precompiled (`fxc /Fh`) into byte arrays in the exe.
- **UI**: see the comment at the top of `Ui.h`.

## Compiler warnings

None. Every target compiles with `/W4 /WX` and links with `/WX`; the C# build program also treats warnings as errors.

- Fix the cause. A warning that is truly noise is disabled in the build program, one at a time (`/wdNNNN`, or a define like `_CRT_SECURE_NO_WARNINGS`).
- No `#pragma warning(disable)` in our code. Only a vendored header may be wrapped in `#pragma warning(push, 0)` / `pop`.

## Dependencies

All third-party code is vendored as source in `ext/` (on the include path: `#include <stb/stb_truetype.h>`). Nothing is downloaded at build time.

- One `.c` owns each single-header lib: it defines the allocator hooks (`STBI_MALLOC`, `STBTT_malloc`; free is a no-op, memory comes from a stack), then `*_IMPLEMENTATION`, then includes the header.
- Vendor only the headers we use. `ext/README` lists each with its version.

## Sources

Handmade Hero is private, so its row comes from its well-known public style.

| Repo | Taken | Skipped |
| --- | --- | --- |
| [Handmade Hero](https://github.com/HandmadeHero/cpp) | Platform layer that owns the OS, arenas, sized typedefs and `b32`, `Assert` | snake\_case type names, `internal`/`global` keyword macros, unity build |
| [4coder](https://github.com/4coder-archive/4coder) | Arenas and temp memory, length strings, `Type_Value` enums | snake\_case functions, return type on its own line, C++ overloads |
| [Dear ImGui](https://github.com/ocornut/imgui) | Immediate-mode API, draw list plus backend split, C++ D3D11 backend in its own file, `T* p` pointer style, `g`-prefixed globals | Classes and templates in the core |
| [raylib](https://github.com/raysan5/raylib) | Plain C, PascalCase types, camelCase variables, short readable public API | CMake and Makefiles |
| [stb](https://github.com/nothings/stb) | Module prefixes on every function, single-header vendoring, no dependencies | 3-space indent, snake\_case |
| factory-game-2 (own repo) | Naming, formatting and macro names, no malloc, stack allocator with mark/rewind, stb routed through allocator hooks, Win32Call | C++ platform code, Global-prefixed globals, \_Foo struct tags |
