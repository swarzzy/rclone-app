@echo off
rem Puts cl.exe on PATH when not run from a VS developer prompt.
where cl >nul 2>nul
if errorlevel 1 (
    for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do call "%%i\VC\Auxiliary\Build\vcvars64.bat" >nul
)
dotnet run -p:MSBuildProjectExtensionsPath=build\temp\dotnet\ -- %*
