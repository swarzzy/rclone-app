# rclone-app

Windows GUI for syncing local folders with an S3 remote through rclone. C17, Direct3D 11, immediate-mode UI, one executable.

Code style: [STYLE.md](STYLE.md).

## Build

Needs the .NET 10 SDK and Visual Studio 2022 (or Build Tools) with the C++ workload.

```
build.bat            debug build
build.bat release    release build
```

Output goes to `build/rclone-app-<mode>/rclone-app.exe`. `build.bat` finds `cl.exe` through `vswhere` when it is not run from a developer prompt.

The build is a small C# program (`src/build/`) that calls `cl.exe` once per target and always rebuilds everything. To add a source file, add it to the task in `src/build/Build.cs`.
