# C style guide

Plain C17, structs and functions. No malloc; use stacks, arenas and other simple structures that batch allocations. C++ only where an API truly needs it; D3D11 works from C through `COBJMACROS`. The references behind these rules are listed at the end.

## Naming

No snake\_case except constants. Every function starts with its module prefix (`ui`, `rc`, `mm`, `sys`), so a module's API sorts and searches together. A module prefix is at most 4 characters, ideally 2-3. Layer prefixes name the OS or API they wrap (`win32`, `d3d11`) and keep that name.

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

## Base types, macros and asserts

`Base.h` defines the few types and macros every file uses; nothing else redefines them.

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

#if BUILD_DEBUG
#define Assert(c) do { if (!(c)) __debugbreak(); } while (0)
#else
#define Assert(c) ((void)sizeof(!(c))) // NOTE: Keeps variables used only in asserts referenced in release (C4189).
#endif
#define InvalidPath Assert(!"invalid path")
```

- Use these typedefs everywhere. `int`, `size_t`, `DWORD` and friends appear only at CRT and Win32 call sites.
- Sizes, byte counts and offsets are `uptr`.
- `b32` is true when nonzero; never compare it with `== 1`.
- `Assert` is for programmer errors only. Anything from outside (rclone exit codes and output, files, the network, user input) is checked and shown in the UI, never asserted.
- A function that can fail returns `b32` and fills out-params, or returns a small result struct with an error `Str8`. No error-code enums unless the caller actually branches on them.
- Constants in headers are `#define` or `static const`. A plain `const` in a C header has external linkage.
- A header holds only what callers use. Types and functions private to a module stay in its `.c` file, and a struct
  callers only pass around is declared opaque (`typedef struct UiContext UiContext;`). When a sibling file or the unit
  tests need the internals, they go in a private header that says so (`Input.h`, `UiInternal.h`), never the public one.
- Functions defined in headers are `static inline`. A C `inline` without `static` emits no definition.
- `Win32Call(x)` wraps calls that return `HRESULT` and breaks into the debugger when they fail.

## Formatting

4 spaces, no tabs, braces on their own line, and the return type on the same line as the function name.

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

- Return type, name and parameters on one line; the opening brace on the next line.
- Every `if`, `for`, `while`, `switch` case and function body goes on its own lines inside braces, even a single statement. No one-line bodies, however short.
- Keep code readable: no heavy one-liners. Split a long expression into named locals.
- No inline compound literals such as `x = (Rect){f(a, b), c, d};`. Use a local with C17 designated initialisers, one field per line:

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
- Declare variables at first use. In C, zero-initialise with `= {0}` (C++ files use `{}`); prefer designated initialisers for config structs.
- `//` comments only. They say why, not what. Markers: `// TODO:` and `// NOTE:`.
- No hard line limit; break a line when it stops fitting a laptop screen.

## Memory and strings

No `malloc` or `free`. Memory comes from `VirtualAlloc` pages carved up by simple structures: stacks, arenas, pools. Specifics come later.

- Strings and other temporary data are built on a stack or arena and released in one go.
- The main tool is a stack: a bump allocator over reserved `VirtualAlloc` pages, committed as it grows, with mark and rewind. One permanent stack, one frame stack rewound every frame, and one per rclone job that dies with the job. Scratch work is a mark and a rewind on the frame stack, not a stack of its own.
- A zeroed struct is a valid empty state, so `= {0}` is all the setup most things need.
- Prefer fixed-capacity arrays where a hard limit makes sense (jobs, remotes). No container library.
- Vendored libs allocate from stacks through their hooks (`STBI_MALLOC`, `STBTT_malloc`); their free is a no-op.
- Strings have a length and are not NUL-terminated. `Str8` is UTF-8, for files, paths and the OS; `Str32` is UTF-32, for everything else (below).
- Text being worked on is UTF-32 (`Str32`, `Str32Lit`): all UI and text-drawing code, buffers, edit fields, the clipboard, typed input. Only long stored text and files are UTF-8, to keep them small; they are converted at that boundary (`utf8ToStr32`, `utf8FromStr32`). So no code steps through UTF-8 byte sequences.
- The platform layer converts to UTF-16 at the call site and uses only `W` Win32 functions, never `A`. That keeps non-ASCII paths working.

## Layers

Three layers, each talking to the next through a small set of plain functions and structs.

- **Platform** (`Win32Platform.c`) is the only file that includes `windows.h`. It owns `WinMain`, the window, input, the clock, file dialogs and spawning rclone. App code calls a short platform API (`sysReadFile`, `sysSpawnProcess`).
- **Renderer** sees only a draw list: vertices, indices, and commands with a clip rect and texture id. `Renderer.h` declares `rInit`, `rBeginFrame`, `rSubmit`, `rEndFrame`. Another backend is another file picked at build time; no vtables, one backend per build.
- **D3D11 backend** (`D3D11Renderer.c`) is C using the `COBJMACROS` COM wrappers, compiled as its own translation unit. Shaders are precompiled by the build program (`fxc /Fh`) into byte arrays linked into the exe.
- **UI** is immediate mode: a widget is a function call that draws and returns what happened, `if (uiButton("Sync")) ...`. Widget IDs come from the label hash plus an ID stack.

## Compiler warnings

No warnings. Every target compiles with `/W4 /WX` and links with `/WX`, so any compiler or linker warning fails the build. The C# build program treats its own warnings as errors too.

- Fix the cause; don't silence it. A warning that is truly noise is disabled in the build program, one at a time (`/wdNNNN`, or a define such as `_CRT_SECURE_NO_WARNINGS`).
- Our own code never uses `#pragma warning(disable)`. The only exception is a vendored header, which may be wrapped in `#pragma warning(push, 0)` / `#pragma warning(pop)`.

## Dependencies

All third-party code is vendored as source under `ext/`; nothing is downloaded at build time.

- `ext/` is on the include path, so code writes `#include <stb/stb_truetype.h>`.
- Exactly one `.c` file owns each single-header lib: it defines the lib's allocator hooks, then `*_IMPLEMENTATION`, then includes the header.
- Vendor only the headers we use. `ext/README` lists each lib with its version.

## Sources

Four repos were read at their current default branch. The Handmade Hero repo is private (paid access), so its row comes from its well-known public style.

| Repo | Taken | Skipped |
| --- | --- | --- |
| [Handmade Hero](https://github.com/HandmadeHero/cpp) | Platform layer that owns the OS, arenas, sized typedefs and `b32`, `Assert` | snake\_case type names, `internal`/`global` keyword macros, unity build |
| [4coder](https://github.com/4coder-archive/4coder) | Arenas and temp memory, length strings, `Type_Value` enums | snake\_case functions, return type on its own line, C++ overloads |
| [Dear ImGui](https://github.com/ocornut/imgui) | Immediate-mode API, draw list plus backend split, C++ D3D11 backend in its own file, `T* p` pointer style, `g`-prefixed globals | Classes and templates in the core |
| [raylib](https://github.com/raysan5/raylib) | Plain C, PascalCase types, camelCase variables, short readable public API | CMake and Makefiles |
| [stb](https://github.com/nothings/stb) | Module prefixes on every function, single-header vendoring, no dependencies | 3-space indent, snake\_case |
| factory-game-2 (own repo) | Naming, formatting and macro names, no malloc, stack allocator with mark/rewind, stb routed through allocator hooks, Win32Call | C++ platform code, Global-prefixed globals, \_Foo struct tags |
