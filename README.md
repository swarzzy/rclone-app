# rclone-app

Windows-first GUI for syncing local folders with an S3 remote, built on rclone. Written in C17, ships as one executable.

Code style: [STYLE.md](STYLE.md).

## Architecture

- **UI**: custom immediate-mode UI (in the spirit of Dear ImGui). A widget is a function call that draws and returns what happened.
- **Rendering**: Direct3D 11 behind a small render API (draw lists in, pixels out), so an OpenGL or Metal backend can replace it later. One backend per build.
- **rclone**: librclone (Go, built as a C shared library) loaded at runtime with `LoadLibrary`/`GetProcAddress`.
- **Main loop**: game-style update/render loop, throttled when idle: render only when something changed, otherwise sleep until the next tick.
- **Memory**: no `malloc`. Pages come from `VirtualAlloc` and are carved by stacks, arenas and pools.
- **Dependencies**: none outside the repo. Third-party code is vendored as source in `ext/`.
- **Build**: no third-party build system; a small C# program drives `cl.exe` (see below).

Planned: a text-based UI test channel. Each frame the app can dump its widget tree (id, type, label, rect, state) to a text file, and read commands (click, type, key, step frames, dump) that become synthetic input on a widget by id.

## Build

Needs the .NET 10 SDK and Visual Studio 2022 (or Build Tools) with the C++ workload.

```
build.bat            debug build
build.bat release    release build
```

Output goes to `build/rclone-app-<mode>/rclone-app.exe`. `build.bat` finds `cl.exe` through `vswhere` when it is not run from a developer prompt.

The build program (`src/build/`) calls `cl.exe` once per target and always rebuilds everything. To add a source file, add it to the task in `src/build/Build.cs`.
