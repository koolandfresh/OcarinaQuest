using System.Diagnostics;
using System.IO;
using System.IO.Compression;

namespace OcarinaQuest;

static partial class PcInstall
{
    const string CompilerPack = "OcarinaQuest.PcCompiler";
    internal const int PcFreeGiB = 5;
    // Reproducible EUR output of compile_title.py with the pinned portable tools.
    // Only the digest belongs here. No prebuilt title is a packaging input.
    const string LocalTitleSha = "36309F55A9D7722B30BC42FDA546FC0F207CD139A4968572091705741AFFF923";

    static async Task CompileTitle(string stage, string root, bool update,
                                   IProgress<string>? progress, CancellationToken token)
    {
        string game = Path.Combine(stage, "game");
        string module = Path.Combine(game, CompiledName);
        string work = stage + "-compiler";
        if (Directory.Exists(work) || File.Exists(module))
            throw new IOException("Unexpected files in the PC build workspace.");
        if (update) {
            // Never trust a digest supplied by a previous receipt to select executable code.
            string old = Path.Combine(root, "game", CompiledName);
            CheckLocation(old);
            if (File.Exists(old)) {
                await using var input = File.OpenRead(old);
                if (Convert.ToHexString(await System.Security.Cryptography.SHA256.HashDataAsync(input, token)) == LocalTitleSha) {
                    progress?.Report("Reusing verified game module...");
                    input.Position = 0;
                    await using var copy = new FileStream(module, FileMode.CreateNew, FileAccess.Write,
                                                         FileShare.None, 131072, true);
                    await input.CopyToAsync(copy, token);
                    return;
                }
            }
        }
        Directory.CreateDirectory(work);
        try {
            progress?.Report("Preparing the offline compiler…");
            using (var zip = new ZipArchive(OpenPayload(CompilerPack))) {
                foreach (var entry in zip.Entries) {
                    token.ThrowIfCancellationRequested();
                    entry.ExtractChecked(work);
                }
            }

            var info = new ProcessStartInfo(Path.Combine(work, "py", "python.exe")) {
                WorkingDirectory = work, UseShellExecute = false, CreateNoWindow = true,
                RedirectStandardOutput = true, RedirectStandardError = true
            };
            // Do not pick up a developer's Python, headers, compiler flags or linker.
            info.Environment.Clear();
            info.Environment["SystemRoot"] = Path.GetDirectoryName(Environment.SystemDirectory)!;
            info.Environment["PATH"] = Path.Combine(work, "llvm", "bin") + ";" + Environment.SystemDirectory;
            info.Environment["TEMP"] = info.Environment["TMP"] = work;
            info.ArgumentList.Add("-IBu");
            info.ArgumentList.Add("compile_title.py");
            info.ArgumentList.Add(game);
            token.ThrowIfCancellationRequested();
            using var process = Process.Start(info) ?? throw new IOException("Cannot start the offline compiler.");
            using var registration = token.Register(() => {
                try { if (!process.HasExited) process.Kill(entireProcessTree: true); }
                catch (InvalidOperationException) { }
                catch (System.ComponentModel.Win32Exception) { }
            });
            var errors = process.StandardError.ReadToEndAsync();
            string step = "Starting the offline compiler";
            while (await process.StandardOutput.ReadLineAsync() is string line) {
                if (line.Length > 64 || !(line.StartsWith("Compiling ") || line.StartsWith("Analysing ") ||
                      line.StartsWith("Translating ") || line.StartsWith("Linking "))) continue;
                step = line;
                progress?.Report(step + "…");
            }
            await process.WaitForExitAsync();
            string diagnostics = await errors;
            token.ThrowIfCancellationRequested();
            string output = Path.Combine(work, "title.dll");
            if (process.ExitCode != 0 || !File.Exists(output)) {
                var log = Path.Combine(Path.GetTempPath(), "OcarinaQuest-build-"+Guid.NewGuid().ToString("N")+".log");
                await File.WriteAllTextAsync(log, diagnostics, token);
                throw new IOException($"Game compilation failed during “{step}”. Details in {log}");
            }
            File.Move(output, module);
        } finally {
            if (Directory.Exists(work)) Directory.Delete(work, true);
        }
    }
}
