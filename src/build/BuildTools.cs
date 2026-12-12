using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Text;
using System.Threading;
using System.Threading.Tasks;

namespace RcloneApp
{
    public enum BuildMode
    {
        Debug,
        Release
    }

    public enum Toolchain
    {
        Msvc,
        Clang
    }

    public enum Language
    {
        C,
        Cpp
    }

    public enum OutputType
    {
        Executable,
        DLL
    }

    public static class ConsoleTags
    {
        public static string Running = "[Running]";
        public static string Failed = "[Failed!]";
        public static string Done = "[Done...]";
    }

    public class BuildTask
    {
        public string TaskName;
        public Language Language;
        public OutputType OutputType;
        public List<string> Sources = new();
        public List<string> Defines = new();
        public List<string> IncludeDirectories = new();
        public List<string> ExternalLibs = new();
        public string ResultName;
        public string DllExportedProc;
        // NOTE: wWinMain entry and the windows subsystem. cl infers both from the entry point; mingw needs -municode -mwindows.
        public bool Gui;
    }

    public class ExecutionResult
    {
        public string TaskName;
        public int ExitCode;
        public string StandardOutput;
        public string StandardError;
    }

    public static class Extensions
    {
        public static async Task<(string Stdout, string Stderr)> Unwrap(this Task<ExecutionResult> task)
        {
            var result = await task;

            Console.Write(result.StandardOutput);
            Console.Error.Write(result.StandardError);

            if (result.ExitCode != 0)
            {
                throw new Exception($"Task \"{result.TaskName}\" failed with exit code {result.ExitCode}!");
            }

            return (result.StandardOutput, result.StandardError);
        }
    }

    public class Compiler
    {
        public BuildMode BuildMode;
        public string ObjectFilesOutputDirectory = string.Empty;
        public string OutputDirectory = string.Empty;
        public bool Debug;

        public Toolchain Toolchain;

        public async Task<ExecutionResult> CompileAsync(BuildTask task, CancellationToken token)
        {
            Console.Write($"{ConsoleTags.Running} Building {task.OutputType} \"{task.TaskName}\"");
            var (command, args) = Toolchain == Toolchain.Clang ? GetClangCommand(task) : GetMsvcCommand(task);

            if (Debug)
            {
                Console.WriteLine();
                Console.WriteLine($"{command} {args}");
            }

            var result = await Utils.ExecuteCommandAsync(task.TaskName, command, args, token);

            var tag = result.ExitCode != 0 ? ConsoleTags.Failed : ConsoleTags.Done;
            Console.WriteLine($"\r{tag} Building {task.OutputType} \"{task.TaskName}\"");

            return result;
        }

        private (string, string) GetMsvcCommand(BuildTask task)
        {
            var optimizationFlags = GetOptimizationFlags();
            var language = task.Language == Language.C ? "c17" : "c++20";
            var compilerFlags = $"/MP /W4 /Gm- /GR- /fp:fast /EHsc /nologo /diagnostics:classic /WX {optimizationFlags} /std:{language} /Zc:preprocessor /arch:AVX /utf-8 /Fo{ObjectFilesOutputDirectory}/ /Fd{ObjectFilesOutputDirectory}/";
            var exportFlag = string.IsNullOrEmpty(task.DllExportedProc) ? string.Empty : $"/EXPORT:{task.DllExportedProc}";
            var ltcgFlag = BuildMode == BuildMode.Release ? "/LTCG" : string.Empty;
            var linkerFlags = $"/WX {ltcgFlag} /INCREMENTAL:NO /OPT:REF /MACHINE:X64 {Join(task.ExternalLibs, "")} {GetOutTypeFlag(task.OutputType)} {exportFlag} /OUT:{OutputDirectory}/{task.ResultName}.{GetResultExtension(task.OutputType)} /PDB:{OutputDirectory}/{task.ResultName}.pdb";
            return ("cl", $"{compilerFlags} {Join(task.Defines, "/D")} {Join(task.IncludeDirectories, "/I")} {Join(task.Sources, "")} /link {linkerFlags}");
        }

        // NOTE: llvm-mingw (clang + lld targeting x86_64-w64-mingw32). The target-prefixed driver can't pick up another clang on PATH.
        // CodeView debug info and a PDB, so cdb, Visual Studio and lldb all work, same as the cl build.
        // -static links compiler-rt and libunwind in; the CRT is the system UCRT, so the exe needs only system DLLs.
        private (string, string) GetClangCommand(BuildTask task)
        {
            var optimizationFlags = BuildMode == BuildMode.Debug ? "-O0" : "-O2 -flto";
            var language = task.Language == Language.C ? "-std=c17" : "-std=c++20 -fno-rtti";
            // NOTE: -fno-strict-aliasing matches cl, which never optimizes on aliasing rules.
            var compilerFlags = $"{language} -Wall -Wextra -Werror {optimizationFlags} -g -gcodeview -ffast-math -fno-strict-aliasing -mavx";
            var output = $"{OutputDirectory}/{task.ResultName}.{GetResultExtension(task.OutputType)}";
            var outTypeFlag = task.OutputType == OutputType.DLL ? "-shared" : string.Empty;
            var guiFlags = task.Gui ? "-municode -mwindows" : string.Empty;
            var exportFlag = string.IsNullOrEmpty(task.DllExportedProc) ? string.Empty : $"-Wl,-Xlink=/EXPORT:{task.DllExportedProc}";
            var libs = new StringBuilder();
            foreach (var lib in task.ExternalLibs)
            {
                // NOTE: A lib with a folder is ours, in the repo: pass the file. A bare name is a system lib.
                if (lib.Contains('/'))
                {
                    libs.Append($"{lib} ");
                }
                else
                {
                    libs.Append($"-l{Path.GetFileNameWithoutExtension(lib)} ");
                }
            }
            var linkerFlags = $"-static -fuse-ld=lld -Wl,--fatal-warnings -Wl,--pdb={OutputDirectory}/{task.ResultName}.pdb {outTypeFlag} {guiFlags} {exportFlag} {libs}";
            return ("x86_64-w64-mingw32-clang", $"{compilerFlags} {Join(task.Defines, "-D")} {Join(task.IncludeDirectories, "-I")} {Join(task.Sources, "")} {linkerFlags} -o {output}");
        }

        private string GetOptimizationFlags()
        {
            return BuildMode switch
            {
                BuildMode.Debug => "/Zi /Od /MTd",
                BuildMode.Release => "/Zi /O2 /GL /MT",
                _ => throw new InvalidEnumArgumentException(),
            };
        }

        private static string GetResultExtension(OutputType type)
        {
            return type switch
            {
                OutputType.Executable => "exe",
                OutputType.DLL => "dll",
                _ => throw new InvalidEnumArgumentException(),
            };
        }

        private static string GetOutTypeFlag(OutputType type)
        {
            return type switch
            {
                OutputType.Executable => "",
                OutputType.DLL => "/DLL",
                _ => throw new InvalidEnumArgumentException(),
            };
        }

        private static string Join(List<string> items, string prefix)
        {
            var builder = new StringBuilder();

            foreach (var item in items)
            {
                builder.Append($"{prefix}{item} ");
            }

            return builder.ToString().TrimEnd();
        }
    }

    public static class Utils
    {
        public static async Task<ExecutionResult> ExecuteCommandAsync(string taskName, string command, string args, CancellationToken token)
        {
            using var p = new Process();
            p.StartInfo.UseShellExecute = false;
            p.StartInfo.RedirectStandardOutput = true;
            p.StartInfo.RedirectStandardError = true;
            p.StartInfo.FileName = command;
            p.StartInfo.Arguments = args;
            p.StartInfo.CreateNoWindow = true;

            var stdout = new StringBuilder();
            var stderr = new StringBuilder();

            p.OutputDataReceived += (_, e) =>
            {
                if (e.Data != null)
                {
                    stdout.AppendLine(e.Data);
                }
            };

            p.ErrorDataReceived += (_, e) =>
            {
                if (e.Data != null)
                {
                    stderr.AppendLine(e.Data);
                }
            };

            p.Start();

            p.BeginOutputReadLine();
            p.BeginErrorReadLine();

            // NOTE: WaitForExitAsync returns only after both redirected streams hit EOF.
            await p.WaitForExitAsync(token);

            return new()
            {
                TaskName = taskName,
                ExitCode = p.ExitCode,
                StandardOutput = stdout.ToString(),
                StandardError = stderr.ToString()
            };
        }
    }

    public class Timer : IDisposable
    {
        private Stopwatch stopwatch;
        private string template;

        public Timer(string template)
        {
            this.template = template;
            stopwatch = Stopwatch.StartNew();
        }

        public void Dispose()
        {
            stopwatch.Stop();
            Console.WriteLine(template.Replace("{time}", stopwatch.Elapsed.TotalSeconds.ToString("F2")));
        }
    }
}
