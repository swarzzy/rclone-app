// Builds librclone.dll (Windows x64) from librclone.go, on a Windows or Linux host.
//
//   dotnet run --file librclone/BuildRclone.cs   (from the repo root; --file because of build.csproj)
//
// Downloads pinned portable Go and llvm-mingw into build/librclone (once), checks their
// SHA-256, and builds there. Nothing is installed. The rclone version is the one go.mod
// requires; go.sum pins the hashes of every module.
//
// Writes librclone.dll and its import library librclone.lib next to this file.
//
// To update rclone: cut go.mod back to the rclone requirement (drop the indirect ones), delete go.sum,
// change the version, run this script, fix the version in src/tests/RcloneTests.c, and commit go.mod,
// go.sum, librclone.dll and librclone.lib.
#:property TreatWarningsAsErrors=true
// NOTE: No Native AOT (the file-based default): it pulls in the ILCompiler package, which this script doesn't need.
#:property PublishAot=false

using System.Diagnostics;
using System.IO.Compression;
using System.Runtime.CompilerServices;
using System.Security.Cryptography;
using System.Text.RegularExpressions;

const string GoVersion = "1.27.5";
const string LlvmMingwVersion = "20261202";

bool windows = OperatingSystem.IsWindows();
if (!windows && !OperatingSystem.IsLinux())
{
    Console.Error.WriteLine("Only Windows and Linux hosts are supported.");
    return 1;
}

string goFile;
string goHash;
string llvmFile;
string llvmHash;
if (windows)
{
    goFile = $"go{GoVersion}.windows-amd64.zip";
    goHash = "d32fac0b088b92c35df5c230fd5e8a71f3b68c5196c5c53dd349cbcb989e1847";
    llvmFile = $"llvm-mingw-{LlvmMingwVersion}-ucrt-x86_64.zip";
    llvmHash = "89853ceeae5863c9e69b13576d0da910b586aff5b250a3a4c2951cd71b497158";
}
else
{
    goFile = $"go{GoVersion}.linux-amd64.tar.gz";
    goHash = "174b28eaedab04ef98bf14ee72d24122d14f66fcde618c76028b61d9f88fff91";
    llvmFile = $"llvm-mingw-{LlvmMingwVersion}-ucrt-ubuntu-22.04-x86_64.tar.xz";
    llvmHash = "a6e2251b0e80035795726afe6b8f5be7c095826ff28434188ce18c4b82f0802b";
}

string sourceDir = SourceDir();
string workDir = Path.GetFullPath(Path.Combine(sourceDir, "..", "build", "librclone"));
Directory.CreateDirectory(workDir);

string goRoot = Fetch($"https://go.dev/dl/{goFile}", goFile, goHash, "go");
string llvmName = llvmFile.Replace(".tar.xz", "").Replace(".zip", "");
string llvmRoot = Fetch($"https://github.com/mstorsjo/llvm-mingw/releases/download/{LlvmMingwVersion}/{llvmFile}", llvmFile, llvmHash, llvmName);

string exe = windows ? ".exe" : "";
string go = Path.Combine(goRoot, "bin", "go" + exe);
string cc = Path.Combine(llvmRoot, "bin", "x86_64-w64-mingw32-clang" + exe);

// Without -X the DLL reports itself as "<version>-DEV".
string goMod = File.ReadAllText(Path.Combine(sourceDir, "go.mod"));
string rcloneVersion = Regex.Match(goMod, @"github\.com/rclone/rclone (v\S+)").Groups[1].Value;
if (rcloneVersion == "")
{
    Console.Error.WriteLine("go.mod has no github.com/rclone/rclone requirement.");
    return 1;
}

string dll = Path.Combine(workDir, "librclone.dll");
string def = Path.Combine(workDir, "librclone.def");
string ldflags = $"-s -w -X github.com/rclone/rclone/fs.Version={rcloneVersion} -extldflags \"-Wl,--output-def={def}\"";
// NOTE: -mod=mod adds missing go.mod/go.sum entries, only for the packages this build uses; hashes already in
// go.sum are still checked.
Run(go, ["build", "-mod=mod", "-buildmode=c-shared", "-trimpath", "-ldflags", ldflags, "-o", dll, "."]);
// The import library the app links, so it calls the exports directly. It works for both link.exe and lld.
string dlltool = Path.Combine(llvmRoot, "bin", "llvm-dlltool" + exe);
Run(dlltool, ["-m", "i386:x86-64", "-D", "librclone.dll", "-d", def, "-l", Path.Combine(sourceDir, "librclone.lib")]);

File.Copy(dll, Path.Combine(sourceDir, "librclone.dll"), true);
long size = new FileInfo(dll).Length;
Console.WriteLine($"librclone.dll: rclone {rcloneVersion}, Go {GoVersion}, {size / (1024.0 * 1024.0):F1} MB");
return 0;

// Downloads url into workDir (if not there yet), checks its SHA-256, and unpacks it.
// Returns workDir/dirName, the archive's top folder.
string Fetch(string url, string file, string sha256, string dirName)
{
    string dir = Path.Combine(workDir, dirName);
    if (Directory.Exists(dir))
    {
        return dir;
    }

    string archive = Path.Combine(workDir, file);
    if (!File.Exists(archive))
    {
        Console.WriteLine($"Downloading {url}");
        using HttpClient http = new();
        using Stream src = http.GetStreamAsync(url).Result;
        using FileStream dst = File.Create(archive + ".part");
        src.CopyTo(dst);
        dst.Close();
        File.Move(archive + ".part", archive);
    }

    string hash;
    using (FileStream stream = File.OpenRead(archive))
    {
        hash = Convert.ToHexStringLower(SHA256.HashData(stream));
    }
    if (hash != sha256)
    {
        File.Delete(archive);
        throw new Exception($"{file}: SHA-256 is {hash}, expected {sha256}");
    }

    // Unpack to a temporary folder first, so an interrupted run doesn't leave a half folder.
    string tmp = Path.Combine(workDir, "unpack");
    if (Directory.Exists(tmp))
    {
        Directory.Delete(tmp, true);
    }
    Console.WriteLine($"Unpacking {file}");
    if (file.EndsWith(".zip"))
    {
        ZipFile.ExtractToDirectory(archive, tmp);
    }
    else
    {
        Directory.CreateDirectory(tmp);
        ProcessStartInfo tar = new("tar", ["-xf", archive])
        {
            WorkingDirectory = tmp,
        };
        Exec(tar);
    }
    Directory.Move(Path.Combine(tmp, dirName), dir);
    Directory.Delete(tmp, true);
    return dir;
}

// Runs a Go command in sourceDir, cross-compiling for Windows x64.
void Run(string program, string[] args)
{
    ProcessStartInfo info = new(program, args)
    {
        WorkingDirectory = sourceDir,
    };
    // Keep Go's caches inside workDir and ignore any Go setup of the user's.
    info.Environment["GOROOT"] = goRoot;
    info.Environment["GOPATH"] = Path.Combine(workDir, "gopath");
    info.Environment["GOCACHE"] = Path.Combine(workDir, "gocache");
    info.Environment["GOTOOLCHAIN"] = "local";
    info.Environment["GOFLAGS"] = "";
    info.Environment["GOOS"] = "windows";
    info.Environment["GOARCH"] = "amd64";
    info.Environment["CGO_ENABLED"] = "1";
    info.Environment["CC"] = cc;
    Exec(info);
}

static void Exec(ProcessStartInfo info)
{
    using Process process = Process.Start(info)!;
    process.WaitForExit();
    if (process.ExitCode != 0)
    {
        string args = string.Join(' ', info.ArgumentList);
        throw new Exception($"{info.FileName} {args} failed with exit code {process.ExitCode}");
    }
}

static string SourceDir([CallerFilePath] string path = "")
{
    return Path.GetDirectoryName(path)!;
}
