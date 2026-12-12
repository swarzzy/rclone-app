// Builds librclone.dll (Windows x64) from librclone.go, on a Windows or Linux host.
//
//   dotnet run --file librclone/BuildRclone.cs   (from the repo root; --file because of build.csproj)
//
// Needs x86_64-w64-mingw32-clang on PATH, cgo's C compiler and linker for the DLL: any clang mingw-w64 toolchain
// targeting the UCRT, e.g. MSYS2 CLANG64 (pacman -S mingw-w64-clang-x86_64-clang) or llvm-mingw. Downloads pinned portable Go into build/temp/librclone (once) and
// checks its SHA-256.
//
// The rclone version is the one go.mod requires. Every other module version follows from rclone's own
// go.mod, and Go checks each download against the public checksum database (sum.golang.org), so the
// repo keeps no go.sum. The build runs on a copy in build/temp/librclone/src, where Go writes its go.sum.
//
// Writes librclone.dll next to this file. To update rclone: change the version in go.mod, run this
// script, fix the version in src/tests/RcloneTests.c, and commit go.mod and librclone.dll.
#:property TreatWarningsAsErrors=true
// NOTE: No Native AOT (the file-based default): it pulls in the ILCompiler package, which this script doesn't need.
#:property PublishAot=false

using System.Diagnostics;
using System.IO.Compression;
using System.Runtime.CompilerServices;
using System.Security.Cryptography;
using System.Text.RegularExpressions;

const string GoVersion = "1.27.5";

bool windows = OperatingSystem.IsWindows();
if (!windows && !OperatingSystem.IsLinux())
{
    Console.Error.WriteLine("Only Windows and Linux hosts are supported.");
    return 1;
}

string exe = windows ? ".exe" : "";
const string cc = "x86_64-w64-mingw32-clang";
bool ccFound = false;
foreach (string dir in Environment.GetEnvironmentVariable("PATH")!.Split(Path.PathSeparator))
{
    ccFound = ccFound || File.Exists(Path.Combine(dir, cc + exe));
}
if (!ccFound)
{
    Console.Error.WriteLine($"{cc} isn't on PATH. Install a clang mingw-w64 toolchain and add its bin folder: MSYS2 CLANG64 or llvm-mingw.");
    return 1;
}

string goFile;
string goHash;
if (windows)
{
    goFile = $"go{GoVersion}.windows-amd64.zip";
    goHash = "d32fac0b088b92c35df5c230fd5e8a71f3b68c5196c5c53dd349cbcb989e1847";
}
else
{
    goFile = $"go{GoVersion}.linux-amd64.tar.gz";
    goHash = "174b28eaedab04ef98bf14ee72d24122d14f66fcde618c76028b61d9f88fff91";
}

string sourceDir = SourceDir();
string workDir = Path.GetFullPath(Path.Combine(sourceDir, "..", "build", "temp", "librclone"));
Directory.CreateDirectory(workDir);

string goRoot = Fetch($"https://go.dev/dl/{goFile}", goFile, goHash, "go");
string go = Path.Combine(goRoot, "bin", "go" + exe);

string buildDir = Path.Combine(workDir, "src");
Directory.CreateDirectory(buildDir);
File.Copy(Path.Combine(sourceDir, "go.mod"), Path.Combine(buildDir, "go.mod"), true);
File.Copy(Path.Combine(sourceDir, "librclone.go"), Path.Combine(buildDir, "librclone.go"), true);
File.Delete(Path.Combine(buildDir, "go.sum"));

// Without -X the DLL reports itself as "<version>-DEV".
string goMod = File.ReadAllText(Path.Combine(sourceDir, "go.mod"));
string rcloneVersion = Regex.Match(goMod, @"github\.com/rclone/rclone (v\S+)").Groups[1].Value;
if (rcloneVersion == "")
{
    Console.Error.WriteLine("go.mod has no github.com/rclone/rclone requirement.");
    return 1;
}

string dll = Path.Combine(workDir, "librclone.dll");
string ldflags = $"-s -w -X github.com/rclone/rclone/fs.Version={rcloneVersion}";
// NOTE: -mod=mod fills in the copy's go.mod and go.sum. -buildvcs=false: the build dir sits in this repo, and the
// commit Go would stamp in changes the DLL's bytes on every commit.
Run(go, ["build", "-mod=mod", "-buildvcs=false", "-buildmode=c-shared", "-trimpath", "-ldflags", ldflags, "-o", dll, "."]);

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

// Runs a Go command in buildDir, cross-compiling for Windows x64.
void Run(string program, string[] args)
{
    ProcessStartInfo info = new(program, args)
    {
        WorkingDirectory = buildDir,
    };
    // Keep Go's caches inside workDir and ignore any Go setup of the user's.
    info.Environment["GOROOT"] = goRoot;
    info.Environment["GOPATH"] = Path.Combine(workDir, "gopath");
    info.Environment["GOCACHE"] = Path.Combine(workDir, "gocache");
    info.Environment["GOTOOLCHAIN"] = "local";
    info.Environment["GOFLAGS"] = "";
    info.Environment["GOSUMDB"] = "sum.golang.org";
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
