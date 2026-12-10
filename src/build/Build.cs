using System;
using System.IO;
using System.Threading;
using System.Threading.Tasks;

namespace RcloneApp
{
    class Build
    {
        const string AppName = "rclone-app";
        const string RootDirectory = "build";
        const string TempBuildDirectory = "build/temp";
        const string ObjectFilesDirectory = "build/temp/obj";

        // Usage: build.bat [debug|release]. Debug by default.
        public static async Task<int> Main(string[] args)
        {
            var buildMode = BuildMode.Debug;
            if (args.Length > 0 && args[0].Equals("release", StringComparison.OrdinalIgnoreCase))
            {
                buildMode = BuildMode.Release;
            }

            var outputBuildDirectory = $"build/{AppName}-{buildMode.ToString().ToLower()}";
            using var timer = new Timer("Build finished in {time}s");

            var compiler = new Compiler();
            compiler.BuildMode = buildMode;
            compiler.ObjectFilesOutputDirectory = ObjectFilesDirectory;
            compiler.OutputDirectory = TempBuildDirectory;
            compiler.Debug = false;

            var version = await GetVersion(CancellationToken.None);

            Console.WriteLine($"Building {AppName} ({buildMode}, Version: {version})");

            Directory.CreateDirectory(RootDirectory);
            Directory.CreateDirectory(TempBuildDirectory);
            Directory.CreateDirectory(ObjectFilesDirectory);
            Directory.CreateDirectory(outputBuildDirectory);

            try
            {
                await BuildAppAsync(compiler, buildMode, version, CancellationToken.None);
            }
            catch (Exception e)
            {
                Console.Error.WriteLine(e.Message);
                return 1;
            }

            CopyResults(outputBuildDirectory, new[]
            {
                $"{AppName}.exe",
                $"{AppName}.pdb",
            });

            return 0;
        }

        private static void CopyResults(string outputBuildDirectory, string[] files)
        {
            foreach (var file in files)
            {
                var src = Path.Combine(TempBuildDirectory, file);
                var dst = Path.Combine(outputBuildDirectory, file);
                if (File.Exists(src))
                {
                    File.Copy(src, dst, true);
                }
            }
        }

        private static async Task<string> GetVersion(CancellationToken token)
        {
            try
            {
                var result = await Utils.ExecuteCommandAsync("Git Version", "git", "describe --tags --long --always --dirty", token);
                if (result.ExitCode == 0)
                {
                    return result.StandardOutput.Trim();
                }
            }
            catch (Exception)
            {
                // NOTE: No git on PATH. The version is cosmetic, so don't fail the build.
            }

            return "unknown";
        }

        private static async Task BuildAppAsync(Compiler compiler, BuildMode buildMode, string version, CancellationToken token)
        {
            var task = new BuildTask();
            task.TaskName = "App Executable";
            task.Language = Language.C;
            task.OutputType = OutputType.Executable;
            task.ResultName = AppName;

            task.Defines.Add($"APP_VERSION=\"\\\"{version}\\\"\"");
            task.Defines.Add(buildMode == BuildMode.Debug ? "BUILD_DEBUG=1" : "BUILD_DEBUG=0");
            task.Defines.Add("_CRT_SECURE_NO_WARNINGS");
            task.Defines.Add("WIN32_LEAN_AND_MEAN");
            task.Defines.Add("UNICODE");
            task.Defines.Add("_UNICODE");

            task.ExternalLibs.Add("user32.lib");

            task.Sources.Add("src/Win32Platform.c");

            await compiler.CompileAsync(task, token).Unwrap();
        }
    }
}
