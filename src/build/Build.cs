using System;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading;
using System.Threading.Tasks;

namespace RcloneApp
{
    class Build
    {
        const string AppName = "rclone-app";
        const string PlaygroundName = "playground";
        const string TestsName = "rclone-app-tests";
        const string FakeServerName = "s3-fake-server";
        const string RootDirectory = "build";
        const string TempBuildDirectory = "build/temp";
        const string ObjectFilesDirectory = "build/temp/obj";
        const string ShadersDirectory = "build/temp/shaders";
        const string SvgToPngName = "svg-to-png";
        const string PngToSdfName = "png-to-sdf";
        const string IconSourcesDirectory = "src/icons";
        const string IconImagesDirectory = "build/temp/icons";
        const string IconsDirectory = "assets/icons";
        const string DebugIconsHeader = "src/DebugIcons.h";
        // NOTE: 48 distance field texels at png-to-sdf's 16 pixels each; its padding makes them the UI atlas's 64.
        const int IconImageHeight = 768;

        // NOTE: The debug overlay's icons go into DebugIcons.h instead of assets/icons.
        static readonly (string Icon, string ArrayName)[] DebugIcons =
        {
            ("maximize", "g_DebugWindowMaximizePng"),
            ("close", "g_DebugWindowClosePng"),
        };

        // NOTE: Shaders are compiled to C byte arrays (fxc /Fh) and linked into the exe; no runtime compiler, no shader files to ship.
        static readonly (string Source, string Entry, string Profile, string Name)[] Shaders =
        {
            ("src/shaders/Basic.hlsl", "vsMain", "vs_4_0", "BasicVS"),
            ("src/shaders/Basic.hlsl", "psMain", "ps_4_0", "BasicPS"),
            ("src/shaders/Basic.hlsl", "psDistanceField", "ps_4_0", "DistanceFieldPS"),
            ("src/shaders/Basic.hlsl", "psDistanceFieldOld", "ps_4_0", "DistanceFieldOldPS"),
        };

        // Usage: build.bat [debug|release] [tests|icons] [msvc|clang]. Debug and msvc by default.
        // Builds the app and the playground (the UI framework's test screen) into the same folder.
        // "tests" builds the test runner instead and runs it; the exit code is the runner's.
        // "icons" builds the icon tools instead and makes assets/icons and DebugIcons.h again from src/icons.
        // "clang" builds with llvm-mingw (x86_64-w64-mingw32-clang must be on PATH); shaders still go through fxc.
        public static async Task<int> Main(string[] args)
        {
            var buildMode = BuildMode.Debug;
            var tests = false;
            var icons = false;
            var toolchain = Toolchain.Msvc;
            foreach (var arg in args)
            {
                if (arg.Equals("release", StringComparison.OrdinalIgnoreCase))
                {
                    buildMode = BuildMode.Release;
                }
                else if (arg.Equals("tests", StringComparison.OrdinalIgnoreCase))
                {
                    tests = true;
                }
                else if (arg.Equals("icons", StringComparison.OrdinalIgnoreCase))
                {
                    icons = true;
                }
                else if (arg.Equals("clang", StringComparison.OrdinalIgnoreCase))
                {
                    toolchain = Toolchain.Clang;
                }
                else if (arg.Equals("msvc", StringComparison.OrdinalIgnoreCase))
                {
                    toolchain = Toolchain.Msvc;
                }
                else if (!arg.Equals("debug", StringComparison.OrdinalIgnoreCase))
                {
                    Console.Error.WriteLine($"Unknown argument \"{arg}\". Usage: build.bat [debug|release] [tests|icons] [msvc|clang]");
                    return 1;
                }
            }
            if (tests && icons)
            {
                Console.Error.WriteLine("Build tests and icons one at a time");
                return 1;
            }

            // NOTE: Clang builds get their own folder, so one toolchain's build never silently replaces the other's.
            var toolchainSuffix = toolchain == Toolchain.Clang ? "-clang" : string.Empty;
            var outputBuildDirectory = $"build/{AppName}-{buildMode.ToString().ToLower()}{toolchainSuffix}";
            var timer = new Timer("Build finished in {time}s");

            var compiler = new Compiler();
            compiler.BuildMode = buildMode;
            compiler.Toolchain = toolchain;
            compiler.ObjectFilesOutputDirectory = ObjectFilesDirectory;
            compiler.OutputDirectory = TempBuildDirectory;
            compiler.Debug = false;

            var version = await GetVersion(CancellationToken.None);

            var resultNames = tests ? new[] { TestsName }
                : icons ? new[] { SvgToPngName, PngToSdfName }
                : new[] { AppName, PlaygroundName, FakeServerName };
            var what = string.Join(", ", resultNames);
            Console.WriteLine($"Building {what} ({buildMode}, {toolchain}, Version: {version})");

            Directory.CreateDirectory(RootDirectory);
            Directory.CreateDirectory(TempBuildDirectory);
            Directory.CreateDirectory(ObjectFilesDirectory);
            Directory.CreateDirectory(outputBuildDirectory);

            try
            {
                if (tests)
                {
                    await BuildTestsAsync(compiler, buildMode, CancellationToken.None);
                }
                else if (icons)
                {
                    // NOTE: 4702, unreachable code: nanosvg.h has some, and the pragma around it doesn't silence code generation warnings.
                    await BuildToolAsync(compiler, buildMode, SvgToPngName, "src/SvgToPng.c", new[] { "4702" }, CancellationToken.None);
                    await BuildToolAsync(compiler, buildMode, PngToSdfName, "src/PngToSdf.c", Array.Empty<string>(), CancellationToken.None);
                    await MakeIconsAsync(CancellationToken.None);
                }
                else
                {
                    await CompileShadersAsync(CancellationToken.None);
                    await BuildAppAsync(compiler, buildMode, version, AppName, "src/App.c", CancellationToken.None);
                    await BuildAppAsync(compiler, buildMode, version, PlaygroundName, "src/Playground.c", CancellationToken.None);
                    await BuildFakeServerAsync(compiler, buildMode, CancellationToken.None);
                }
            }
            catch (Exception e)
            {
                Console.Error.WriteLine(e.Message);
                return 1;
            }

            foreach (var resultName in resultNames)
            {
                CopyResults(outputBuildDirectory, new[]
                {
                    $"{resultName}.exe",
                    $"{resultName}.pdb",
                });
            }

            if (icons)
            {
                timer.Dispose();
                return 0;
            }

            // NOTE: Built by librclone/BuildRclone.cs and committed (Git LFS). The app and the tests load it from next to the exe.
            File.Copy("librclone/librclone.dll", Path.Combine(outputBuildDirectory, "librclone.dll"), true);

            // NOTE: The app's UI scripts list this fixture through s3-fake-server (README.md, Tests).
            using (var fixture = File.CreateText(Path.Combine(outputBuildDirectory, "UiFixture.txt")))
            {
                fixture.WriteLine("5 fake-bucket/a&b.txt");
                fixture.WriteLine("2000 fake-bucket/B.txt");
                fixture.WriteLine("0 fake-bucket/empty.txt");
                // Vary sizes so that sorting by size reorders the numbered files.
                const int minimumFileSize = 3;
                const int fileSizeStep = 7919;
                const int fileSizeRange = 100000;
                foreach (var (directory, fileCount) in new[] { ("huge", 10050), ("many", 300) })
                {
                    for (int i = 0; i < fileCount; i += 1)
                    {
                        int fileSize = minimumFileSize + i * fileSizeStep % fileSizeRange;
                        fixture.WriteLine($"{fileSize} fake-bucket/{directory}/file{i + 1}.txt");
                    }
                }
                fixture.WriteLine("40 fake-bucket/sub/café.bin");
                fixture.WriteLine("7 fake-bucket/sub/deep/x.txt");
                fixture.WriteLine("0 fake-bucket/sub/deep/0 B");
                fixture.WriteLine("0 fake-bucket/sub/.dir");
                fixture.WriteLine("0 fake-bucket/empty-folder/.dir");
                fixture.WriteLine("9 other-bucket/other.txt");
            }

            // NOTE: src/tests/ui/Transfers.txt copies files to and from this one; drop/ has no ".dir".
            using (var fixture = File.CreateText(Path.Combine(outputBuildDirectory, "TransferFixture.txt")))
            {
                fixture.WriteLine("3 count=12 transfer-bucket/batch/file{n}.txt");
                fixture.WriteLine("0 transfer-bucket/batch/.dir");
                fixture.WriteLine("5 transfer-bucket/drop/old.txt");
            }

            if (!tests)
            {
                // NOTE: The playground loads its icons and fonts from assets/ next to the exe.
                CopyDirectory("assets", Path.Combine(outputBuildDirectory, "assets"));
            }

            timer.Dispose();

            if (tests)
            {
                File.Copy("src/tests/S3Fixture.txt", Path.Combine(outputBuildDirectory, "S3Fixture.txt"), true);
                return await RunTestsAsync(Path.Combine(outputBuildDirectory, $"{TestsName}.exe"), CancellationToken.None);
            }

            return 0;
        }

        private static async Task<int> RunTestsAsync(string exe, CancellationToken token)
        {
            // NOTE: No redirection: the runner writes straight to this console, so a hung or crashing test still shows how far it got.
            using var p = new Process();
            p.StartInfo.UseShellExecute = false;
            p.StartInfo.FileName = Path.GetFullPath(exe);
            p.Start();
            await p.WaitForExitAsync(token);

            if (p.ExitCode != 0 && p.ExitCode != 1)
            {
                Console.WriteLine($"Tests crashed (exit code 0x{p.ExitCode:X8})");
            }
            return p.ExitCode;
        }

        private static void AddCommonDefines(BuildTask task, BuildMode buildMode)
        {
            task.Defines.Add(buildMode == BuildMode.Debug ? "BUILD_DEBUG=1" : "BUILD_DEBUG=0");
            task.Defines.Add("_CRT_SECURE_NO_WARNINGS");
            task.Defines.Add("WIN32_LEAN_AND_MEAN");
            // NOTE: Windows 10 API set (per-monitor DPI v2). llvm-mingw's default version leaves those APIs out.
            task.Defines.Add("_WIN32_WINNT=0x0A00");
            task.Defines.Add("WINVER=0x0A00");
            task.Defines.Add("UNICODE");
            task.Defines.Add("_UNICODE");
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

        private static void CopyDirectory(string src, string dst)
        {
            foreach (var file in Directory.GetFiles(src, "*", SearchOption.AllDirectories))
            {
                var target = Path.Combine(dst, Path.GetRelativePath(src, file));
                Directory.CreateDirectory(Path.GetDirectoryName(target));
                File.Copy(file, target, true);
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

        // NOTE: The app and the playground are built the same way, on the same layers; only the screen source differs.
        private static async Task BuildAppAsync(Compiler compiler, BuildMode buildMode, string version, string name, string screenSource, CancellationToken token)
        {
            var task = new BuildTask();
            task.TaskName = $"{name} Executable";
            task.Language = Language.C;
            task.OutputType = OutputType.Executable;
            task.ResultName = name;
            task.Gui = true;

            task.Defines.Add($"APP_VERSION=\"\\\"{version}\\\"\"");
            task.Defines.Add($"APP_NAME=\"\\\"{name}\\\"\"");
            AddCommonDefines(task, buildMode);
            // NOTE: Set to 1 to test on the most powerful GPU instead of the lowest-power one.
            task.Defines.Add("RENDER_PREFER_HIGH_PERFORMANCE_GPU=0");

            task.IncludeDirectories.Add("src");
            task.IncludeDirectories.Add("ext");
            task.IncludeDirectories.Add(TempBuildDirectory);

            task.ExternalLibs.Add("user32.lib");
            task.ExternalLibs.Add("shell32.lib");
            task.ExternalLibs.Add("crypt32.lib");
            task.ExternalLibs.Add("d3d11.lib");
            task.ExternalLibs.Add("dxgi.lib");
            task.ExternalLibs.Add("dxguid.lib");
            task.ExternalLibs.Add("ole32.lib");
            task.ExternalLibs.Add("uuid.lib");

            task.Sources.Add("src/Win32Platform.c");
            task.Sources.Add("src/DebugOverlay.c");
            task.Sources.Add("src/Memory.c");
            task.Sources.Add("src/BlockList.c");
            task.Sources.Add("src/Input.c");
            task.Sources.Add("src/Utf8.c");
            task.Sources.Add("src/Strings.c");
            task.Sources.Add(screenSource);
            task.Sources.Add("src/Image.c");
            task.Sources.Add("src/Atlas.c");
            task.Sources.Add("src/Text.c");
            task.Sources.Add("src/UiAtlas.c");
            task.Sources.Add("src/Ui.c");
            task.Sources.Add("src/UiDebug.c");
            task.Sources.Add("src/UiScript.c");
            task.Sources.Add("src/ScriptRunner.c");
            task.Sources.Add("src/Json.c");
            task.Sources.Add("src/Ini.c");
            task.Sources.Add("src/Rclone.c");
            task.Sources.Add("src/RemoteFileSource.c");
            task.Sources.Add("src/FileIndex.c");
            task.Sources.Add("src/TransferDb.c");
            task.Sources.Add("src/TransferManager.c");
            task.Sources.Add("src/TransferUi.c");
            task.Sources.Add("src/AppUi.c");
            task.Sources.Add("src/D3D11Renderer.c");
            task.Sources.Add("src/TextureStore.c");

            await compiler.CompileAsync(task, token).Unwrap();
        }

        private static async Task CompileShadersAsync(CancellationToken token)
        {
            Directory.CreateDirectory(ShadersDirectory);
            foreach (var shader in Shaders)
            {
                var args = $"/nologo /WX /O3 /T {shader.Profile} /E {shader.Entry} /Vn g_{shader.Name} /Fh {ShadersDirectory}/{shader.Name}.h {shader.Source}";
                await Utils.ExecuteCommandAsync($"Shader {shader.Name}", "fxc", args, token).Unwrap();
            }
        }

        private static async Task BuildFakeServerAsync(Compiler compiler, BuildMode buildMode, CancellationToken token)
        {
            var task = new BuildTask();
            task.TaskName = "Fake S3 Server Executable";
            task.Language = Language.C;
            task.OutputType = OutputType.Executable;
            task.ResultName = FakeServerName;
            task.ExternalLibs.Add("winhttp.lib");
            task.ExternalLibs.Add("ws2_32.lib");

            AddCommonDefines(task, buildMode);
            task.IncludeDirectories.Add("src");

            // NOTE: Unity build: S3FakeServer.c includes S3Seed.c and its fixture reader.
            task.Sources.Add("src/S3FakeServer.c");

            await compiler.CompileAsync(task, token).Unwrap();
        }

        private static async Task BuildToolAsync(Compiler compiler, BuildMode buildMode, string name, string source, string[] disabledMsvcWarnings, CancellationToken token)
        {
            var task = new BuildTask();
            task.TaskName = $"{name} Executable";
            task.Language = Language.C;
            task.OutputType = OutputType.Executable;
            task.ResultName = name;
            task.ExternalLibs.Add("crypt32.lib");

            AddCommonDefines(task, buildMode);
            task.IncludeDirectories.Add("src");
            task.IncludeDirectories.Add("ext");

            task.DisabledMsvcWarnings.AddRange(disabledMsvcWarnings);

            // NOTE: Unity build: the source includes what it needs.
            task.Sources.Add(source);

            await compiler.CompileAsync(task, token).Unwrap();
        }

        private static async Task MakeIconsAsync(CancellationToken token)
        {
            Directory.CreateDirectory(IconImagesDirectory);
            // NOTE: Full paths: Windows doesn't start a program from a relative path with forward slashes.
            var svgToPng = Path.GetFullPath($"{TempBuildDirectory}/{SvgToPngName}.exe");
            var pngToSdf = Path.GetFullPath($"{TempBuildDirectory}/{PngToSdfName}.exe");
            foreach (var svg in Directory.GetFiles(IconSourcesDirectory, "*.svg"))
            {
                var name = Path.GetFileNameWithoutExtension(svg);
                var isDebugIcon = Array.Exists(DebugIcons, debugIcon => debugIcon.Icon == name);
                var image = $"{IconImagesDirectory}/{name}.png";
                var field = isDebugIcon ? $"{IconImagesDirectory}/{name}-sdf.png" : $"{IconsDirectory}/{name}.png";
                await Utils.ExecuteCommandAsync($"Render {name}", svgToPng, $"{svg} {image} {IconImageHeight}", token).Unwrap();
                await Utils.ExecuteCommandAsync($"Distance field {name}", pngToSdf, $"{image} {field}", token).Unwrap();
            }
            WriteDebugIconsHeader();
        }

        private static void WriteDebugIconsHeader()
        {
            const int bytesPerLine = 20;
            var header = new StringBuilder();
            header.Append("#pragma once\n\n#include \"Base.h\"\n\n");
            header.Append("// Written by build.bat icons from src/icons. The debug overlay's window icons, compiled in so the overlay needs no files\n");
            header.Append("// beside the exe: PNG files like the ones in assets/icons.\n");
            foreach (var (icon, arrayName) in DebugIcons)
            {
                var png = File.ReadAllBytes($"{IconImagesDirectory}/{icon}-sdf.png");
                header.Append($"\nstatic const u8 {arrayName}[] =\n{{\n");
                for (int start = 0; start < png.Length; start += bytesPerLine)
                {
                    var line = new ArraySegment<byte>(png, start, Math.Min(bytesPerLine, png.Length - start));
                    header.Append("    " + string.Join(", ", line.Select(value => $"0x{value:x2}")) + ",\n");
                }
                header.Append("};\n");
            }
            File.WriteAllText(DebugIconsHeader, header.ToString());
        }

        private static async Task BuildTestsAsync(Compiler compiler, BuildMode buildMode, CancellationToken token)
        {
            var task = new BuildTask();
            task.TaskName = "Tests Executable";
            task.Language = Language.C;
            task.OutputType = OutputType.Executable;
            task.ResultName = TestsName;
            task.ExternalLibs.Add("winhttp.lib");
            task.ExternalLibs.Add("crypt32.lib");

            AddCommonDefines(task, buildMode);
            task.IncludeDirectories.Add("src");
            task.IncludeDirectories.Add("ext");

            // NOTE: Unity build. Code under test and test files are included by TestMain.c.
            task.Sources.Add("src/tests/TestMain.c");

            await compiler.CompileAsync(task, token).Unwrap();
        }
    }
}
