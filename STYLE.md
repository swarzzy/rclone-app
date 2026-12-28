# C style guide

Plain C17, structs and functions. C++ only where an API truly needs it; D3D11 works from C through `COBJMACROS`.

## Naming

No snake\_case except constants. Every function starts with its module prefix (`ui`, `rc`, `mm`, `sys`; 2-4 chars), so a module's API sorts and searches together. Layer prefixes keep the name of the OS or API they wrap (`win32`, `d3d11`). Struct tags match the typedef (`typedef struct Foo Foo;`, no `_Foo`). No keyword macros (`internal`, `global`): write `static`.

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
- Units in the name: `Size` is bytes, `Length` is characters, `Count` is items, `Offset` is bytes from a start: `keyLength`, `nextEntryOffset`. (`Str8.size` and `Str32.size` are the old exception: bytes and characters.) Time values say theirs too: `startSeconds`, `delayMs`, `modifiedTime100ns`.
- A link says where it leads: `nextThisDirBlock`, `nextAnotherDirBlock`; not `next`, `nextDir`.
- Booleans read as a question: `isDirRow`, `hasParentRow`, `shouldNavigate`.
- A comment says what a name can't: the unit or the invariant, never a restatement of the name.

## Base types, macros and asserts

`Base.h` defines them; nothing else redefines them: `i8`..`i64`, `u8`..`u64`, `b32` (`int32_t`), `f32`, `f64`, `uptr`; `ArrayCount`, `Kilobytes`, `Megabytes`, `Gigabytes`, `AlignTo(valueToAlign, type)`; `Assert(c)` (`__debugbreak` in debug; in release `c` is not evaluated but stays referenced, so variables used only in asserts don't warn, C4189); `InvalidPath`; `Win32Call(x)`.

- Use these typedefs everywhere. `int`, `size_t`, `DWORD` and friends appear only at CRT and Win32 call sites.
- Sizes, byte counts and offsets are `uptr`. Write sizes as `Kilobytes(n)`, `Megabytes(n)` or `Gigabytes(n)`, not shifts.
- `b32` is true when nonzero; never compare it with `== 1`.
- `Assert` is for programmer errors only. Anything from outside (rclone exit codes and output, files, the network, user input) is checked and shown in the UI, never asserted.
- A function that can fail returns `b32` and fills out-params, or returns a small result struct with an error `Str8`. No error-code enums unless the caller actually branches on them.
- Named constants, no magic numbers.
- Formatting goes through stb_sprintf (`stbsp_snprintf`), not the CRT's `snprintf`.
- Constants in headers are `#define` or `static const`. A plain `const` in a C header has external linkage.
- A header holds only what callers use. Module-private types and functions stay in its `.c`; a struct callers only pass around is opaque (`typedef struct UiContext UiContext;`). Internals a sibling file or the tests need go in a private header that says so (`Input.h`, `UiInternal.h`).
- Pass state as a parameter when that is convenient; don't reach for a global. A global system (`g_App`, a backend's device) is the exception, to be avoided.
- Functions defined in headers are `static inline`. A C `inline` without `static` emits no definition.
- `Win32Call(x)` wraps `HRESULT` calls that fail only on programmer error and breaks into the debugger (Assert) on failure.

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
- No function call inside another call's arguments, nor in an `if` or `while` condition: put its result in a named local first. Exceptions: small utility functions such as `str32Equals`, JSON reader calls such as `jsonNextMember`, and macros such as `Str32Lit` and `ArrayCount`. When the second call may run only if the first succeeded, nest it in an `if`:

```c
b32 isQueued = tdbAppendPending(db, scratch, ...);
folderCountQueued(result, isQueued);

b32 isStarted = xferuiShowFolderDialog(transferUi, &path);
if (isStarted)
{
    isStarted = xferuiBeginPending(transferUi, 1, remoteName);
}
```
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

This section is about the app. Development tools (`svg-to-png`, `png-to-sdf`) are simple programs on the C library: `malloc`, `stdio`, none of our stacks or platform layer.

No `malloc` or `free`. Memory is `VirtualAlloc` pages carved by stacks and block allocators (`Memory.h`).

- The main tool is a stack: a bump allocator over reserved pages, committed as it grows, with mark and rewind. One permanent stack, one frame stack rewound every frame, one for the files picked for a transfer, one per rclone job that dies with it. Scratch work is a mark and rewind on the frame stack.
- Every `.c` file that takes stack marks defines `MM_SCOPE_NAME` at the top and undefines it at the end. Use the same subsystem name across related files. Use `mmStackGetMark` for small allocations (shown as "uncategorized") and `mmStackGetMarkNamed` for allocations above roughly 1 KB.
- Create memory structs (stacks and block allocators) only at the app root (appInit in App.c, or in the test for tests) and pass them down to the modules that use them, so every allocation is easy to trace. A module never reserves its own. Exempt: the platform layer's startup stack, and the texture store, which reserves one range per growable atlas.
- A zeroed struct is a valid empty state, so `= {0}` is all most things need.
- Prefer fixed-capacity arrays where a hard limit makes sense (jobs, remotes). No container library.
- Strings have a length, no NUL terminator.
- Text shown or worked on is UTF-32 (`Str32`, `Str32Lit`), converted where it enters the app (JSON parse, OS call, file read): UI, remote listings and paths on screen, edit fields, clipboard, typed input. UTF-8 (`Str8`) lives only in storage and at OS, file and network boundaries (`utf8ToStr32`, `utf8FromStr32`). No code steps through UTF-8 bytes.
- Internal text that is never shown to the user or translated, and is always ASCII (command-line flags, JSON keys, rc method names, log format strings), stays one-byte `Str8` or `char*`: one byte is one character, no conversion.
- The platform layer converts to UTF-16 at the call site and uses only `W` Win32 functions, so non-ASCII paths work.

## Layers

Layers talk through a few plain functions and structs.

- **Platform** (`Win32Platform.c`) is the only app file that includes `windows.h` (exceptions: tests and test tools): `WinMain`, window, input, clock, file dialogs, processes. App code calls a short platform API (`sysReadFile`, `sysGetClipboardText`). Input is read through `sysGetKeyDown` and friends, never raw `keys[]`. Machine constants known at startup (page size) go in `SysInfo`, given to `appInit`.
- **Renderer** sees only a draw list: vertices, indices, commands with a clip rect and texture id (`Renderer.h`). A backend is a file picked at build time; no vtables.
- **D3D11 backend** (`D3D11Renderer.c`) is C with `COBJMACROS`, its own translation unit. Shaders are precompiled (`fxc /Fh`) into byte arrays in the exe.
- **UI**: see the comment at the top of `Ui.h`.
- **Remote** (`RemoteFileSource.h`) is the app's only way to S3: listing, copying, comparing. Only `RemoteFileSource.c` includes `Rclone.h` (exceptions: the platform layer, which loads the DLL, and tests and test tools), and nothing of rclone shows in the header: no types, job rules or option names. Another backend is another `.c` file; no vtables.

## Compiler warnings

None. Every target compiles with `/W4 /WX` and links with `/WX` (clang: `-Wall -Wextra -Werror`, `--fatal-warnings`); the C# build program also treats warnings as errors.

- Fix the cause. A warning that is truly noise is disabled in the build program, one at a time (`/wdNNNN`, or a define like `_CRT_SECURE_NO_WARNINGS`).
- No `#pragma warning(disable)` in our code. Only a vendored header may be wrapped in `#pragma warning(push, 0)` / `pop`, with a `disable` inside for a warning that level 0 leaves on.

## Dependencies

All third-party code is vendored as source in `ext/` (on the include path: `#include <stb/stb_truetype.h>`). Nothing is downloaded at build time.

- One `.c` owns each single-header lib: it defines the allocator hooks (`STBI_MALLOC`, `STBTT_malloc`; free is a no-op, memory comes from a stack), then `*_IMPLEMENTATION`, then includes the header.
- Vendor only the headers we use. `ext/README` lists each with its version.

## Influences

Handmade Hero, 4coder, Dear ImGui, raylib, stb, factory-game-2 (own repo).
