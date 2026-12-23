using System.IO;
using System.IO.Compression;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace OcarinaQuest;

static partial class PcInstall
{
    const string Support="OcarinaQuest.PcSupport";
    const string Receipt="OcarinaQuest.install.json";
    public static bool CanImport => typeof(PcInstall).Assembly.GetManifestResourceInfo(Support)!=null &&
                                    typeof(PcInstall).Assembly.GetManifestResourceInfo(VrPack)!=null &&
                                    typeof(PcInstall).Assembly.GetManifestResourceInfo(ShaderPack)!=null &&
                                    typeof(PcInstall).Assembly.GetManifestResourceInfo(CompilerPack)!=null;
    public static bool Managed(string path)=>File.Exists(Path.Combine(path,Receipt));
    public static bool Prepared(string path)=>Directory.Exists(Path.Combine(path,"data")) && !Managed(path);

    static void CheckLocation(string root)
    {
        for(string? p=root;p!=null;p=Path.GetDirectoryName(p))
            if(Path.Exists(p)&&File.GetAttributes(p).HasFlag(FileAttributes.ReparsePoint))
                throw new IOException("Choose a local folder without links or junctions.");
    }

    const string VrPack = "OcarinaQuest.PrivatePcInputs";
    const string CompiledName = "triaevum_title_aot.dll";

    // Each record contains VR edits followed by a native texture reference.
    static async Task RebuildTown(Stream edits, FileStream rom, FileStream output, CancellationToken token)
    {
        var header = new byte[12];
        var buffer = new byte[131072];
        async Task Transfer(Stream from, int count)
        {
            if (count < 0 || output.Position + count > (64L << 20))
                throw new InvalidDataException("Invalid scene data size.");
            while (count > 0) {
                int n = Math.Min(buffer.Length, count);
                await from.ReadExactlyAsync(buffer.AsMemory(0, n), token);
                await output.WriteAsync(buffer.AsMemory(0, n), token);
                count -= n;
            }
        }
        for (int i = 0; i <= 4096; ++i) {
            await edits.ReadExactlyAsync(header, token);
            int bytes = BitConverter.ToInt32(header, 0);
            int offset = BitConverter.ToInt32(header, 4);
            int length = BitConverter.ToInt32(header, 8);
            await Transfer(edits, bytes);
            if (length == 0 && offset == 0 && edits.ReadByte() == -1) return;
            if (length <= 0 || offset < 0 || (long)offset + length > rom.Length)
                throw new InvalidDataException("Invalid scene texture reference.");
            rom.Position = offset;
            await Transfer(rom, length);
        }
        throw new InvalidDataException("Missing scene footer.");
    }

    static async Task StageVrData(string stage, CancellationToken token)
    {
        var assembly = typeof(PcInstall).Assembly;
        using var manifest = assembly.GetManifestResourceStream("OcarinaQuest.PcVrData")
            ?? throw new IOException("The VR data manifest is missing.");
        var files = JsonSerializer.Deserialize<Dictionary<string, string>>(manifest)
            ?? throw new IOException("The VR data manifest is invalid.");
        using var pack = new ZipArchive(OpenPayload(VrPack));
        ZipArchiveEntry Entry(string key) => pack.GetEntry(key)
            ?? throw new IOException($"Missing PC VR input for {key}.");
        string game = Path.Combine(stage, "game");
        await using var rom = File.OpenRead(Path.Combine(game, "romfs.bin"));
        using var identity = new StreamReader(Entry("romfs.sha256").Open());
        if (!Convert.ToHexString(await SHA256.HashDataAsync(rom, token)).Equals(
                await identity.ReadToEndAsync(token), StringComparison.OrdinalIgnoreCase))
            throw new IOException("This game revision does not match the included PC VR data.");


        async Task Restore(string name, string dest, string digest)
        {
            token.ThrowIfCancellationRequested();
            bool town = name.EndsWith(".twn", StringComparison.Ordinal);
            Directory.CreateDirectory(Path.GetDirectoryName(dest)!);
            using (var input = name.EndsWith(".o3ps", StringComparison.Ordinal)
                               ? OpenPayload(ShaderPack) : Entry(town ? name + ".recipe" : name).Open())
            await using (var output = new FileStream(dest, FileMode.CreateNew, FileAccess.Write,
                                                    FileShare.None, 131072, true)) {
                if (town) await RebuildTown(input, rom, output, token);
                else await input.CopyToAsync(output, token);
            }
            if (!Convert.ToHexString(await Hash(dest, token)).Equals(digest, StringComparison.OrdinalIgnoreCase))
                throw new IOException($"PC VR verification failed for {name}. Existing files are unchanged.");
        }
        foreach (var (name, digest) in files)
            await Restore(name, Path.Combine(stage, "data", name), digest);

        var profilePath = Path.Combine(stage, "data", BaseName+".launch.json");
        var profile = Read(profilePath);
        var args = profile["arguments"]!.AsArray();
        var scopes = profile["path_scopes"]!.AsObject();
        int plugin = args.Select(n => n?.ToString()).ToList().IndexOf("--title-plugin");
        if (plugin < 0 || plugin + 1 >= args.Count)
            throw new IOException("Missing PC VR execution profile.");
        args[plugin+1] = "${runtime_dir}/game/" + CompiledName;
        void Bind(string flag,string file)
        {
            string path="${runtime_dir}/data/"+files.Keys.Single(k=>Path.GetFileName(k)==file);
            int index=args.Select(n=>n?.ToString()).ToList().IndexOf(flag);
            if(index<0){args.Add(flag);args.Add(path);}
            else args[index+1]=path;
            scopes[flag]="relative";
        }
        Bind("--topscreen-texture-overrides","atlas_overrides.o3tu");
        Bind("--topscreen-link-animations","zelda_link_ext.zar");
        Bind("--pica-aot-shader-pack","portable.o3ps");
        await File.WriteAllTextAsync(profilePath,profile.ToJsonString(),token);
    }

    public static async Task<string> Import(string source,string destination,CancellationToken token,IProgress<string>? progress=null)
    {
        token.ThrowIfCancellationRequested();
        string root=Path.TrimEndingDirectorySeparator(Path.GetFullPath(destination));
        if(root==Path.GetPathRoot(root)||root.StartsWith(@"\\")||File.Exists(root))
            throw new IOException("Select a local game folder on your PC.");
        CheckLocation(root);
        if(Prepared(source)&&!File.Exists(Path.Combine(source,"code.bin"))){
            if(!root.Equals(Path.TrimEndingDirectorySeparator(Path.GetFullPath(source)),StringComparison.OrdinalIgnoreCase))
                throw new IOException("Choose the same folder as the prepared game.");
            return await Install(root,token);
        }
        if(Managed(source))source=Path.Combine(source,"game");
        if(!CanImport)throw new IOException("Download the complete PC VR installer to prepare game files.");
        bool update=Managed(root);
        if(!update&&Directory.Exists(root)&&Directory.EnumerateFileSystemEntries(root).Any())
            throw new IOException("Choose an empty folder or a previous cartridge installation. This folder contains other files.");
        if(new DriveInfo(Path.GetPathRoot(root)!).AvailableFreeSpace<((long)PcFreeGiB<<30))
            throw new IOException("Free at least 5 GiB on the destination drive, then try again.");
        string parent=Path.GetDirectoryName(root)!;
        Directory.CreateDirectory(parent);
        var id=Guid.NewGuid().ToString("N");
        string stage=Path.Combine(parent,".oq-install-"+id),backup=stage+"-backup";
        Directory.CreateDirectory(stage);
        bool keepBackup=false;
        try{
            var inputGame = await Checks.VerifyOrStage(source,Path.Combine(stage,"game"),token);
            if (inputGame.Region != "European") throw new IOException("PC VR requires the European game.");
            using(var zip=new ZipArchive(typeof(PcInstall).Assembly.GetManifestResourceStream(Support)!)){
                foreach(var entry in zip.Entries){
                    token.ThrowIfCancellationRequested();
                    entry.ExtractChecked(stage);
                }
            }
            progress?.Report("Building VR scenes...");
            await StageVrData(stage,token);
            await CompileTitle(stage,root,update,progress,token);
            progress?.Report("Checking installation files...");
            string exe=BaseName+".exe";
            using(var payload=OpenPayload(Payload)){
                await using(var file=new FileStream(Path.Combine(stage,exe),FileMode.CreateNew,FileAccess.Write,FileShare.None,131072,true))
                    await payload.CopyToAsync(file,token);
                payload.Position=0;
                var expected=await SHA256.HashDataAsync(payload,token);
                var actual=await Hash(Path.Combine(stage,exe),token);
                if(!CryptographicOperations.FixedTimeEquals(expected,actual))
                    throw new IOException("The copied runtime failed verification.");
            }
            var hashes=new Dictionary<string,string>();
            foreach(string file in Directory.EnumerateFiles(stage,"*",SearchOption.AllDirectories)){
                string rel=Path.GetRelativePath(stage,file);
                if(rel.StartsWith("data\\config\\",StringComparison.OrdinalIgnoreCase))continue;
                hashes.Add(rel,Convert.ToHexString(await Hash(file,token)));
            }
            if (hashes[Path.Combine("game",CompiledName)] != LocalTitleSha)
                throw new IOException("The compiled game module failed verification. Existing files are unchanged.");
            await File.WriteAllBytesAsync(Path.Combine(stage,Receipt),JsonSerializer.SerializeToUtf8Bytes(hashes),token);
            token.ThrowIfCancellationRequested();
            if(!Directory.Exists(root)){
                Directory.Move(stage,root);
                return Path.Combine(root,exe);
            }
            // Read the receipt for comparison only. All write paths come from the installer's own package.
            const string legacy = @"game\ocarinaquest_cpu.dll";
            string? retire = null;
            if(update){
                var previous=Read(Local(root,Receipt));
                if(previous.ContainsKey("game\\"+CompiledName)&&!hashes.ContainsKey("game\\"+CompiledName))
                    throw new IOException("Restore the compiled game module before updating to keep the faster PC runtime.");
                if (previous[legacy] is not null && !hashes.ContainsKey(legacy)) {
                    string oldCpu = Path.Combine(root,legacy);
                    CheckLocation(oldCpu);
                    if (File.Exists(oldCpu) && previous[legacy]?.ToString() == Convert.ToHexString(await Hash(oldCpu,token)))
                        retire = oldCpu;
                }
                foreach(string rel in hashes.Keys){
                    string file=Path.Combine(root,rel);
                    CheckLocation(file);
                    if(!Path.Exists(file))continue;
                    if(previous[rel]?.ToString()!=Convert.ToHexString(await Hash(file,token)))
                        throw new IOException($"The installed file {rel} has changed. Close the game or choose an empty folder.");
                }
            }
            token.ThrowIfCancellationRequested();
            // Once replacement starts, commit or roll back as a unit. Never touch mutable data.
            var written=new Stack<(string Path,string? Old)>();
            try{
                if (retire != null) {
                    string saved = Path.Combine(backup,legacy);
                    Directory.CreateDirectory(Path.GetDirectoryName(saved)!);
                    File.Move(retire,saved);
                    written.Push((retire,saved));
                }
                foreach(string rel in Directory.EnumerateFiles(stage,"*",SearchOption.AllDirectories)
                        .Select(f=>Path.GetRelativePath(stage,f)).OrderBy(f=>f==Receipt?2:f==exe?1:0).ToList()){
                    var target=Path.Combine(root,rel);
                    CheckLocation(target);
                    Directory.CreateDirectory(Path.GetDirectoryName(target)!);
                    var from=Path.Combine(stage,rel);
                    if(update&&File.Exists(target)){
                        if(!hashes.ContainsKey(rel)&&rel!=Receipt)continue;
                        string old=Path.Combine(backup,rel);
                        Directory.CreateDirectory(Path.GetDirectoryName(old)!);
                        File.Replace(from,target,old);
                        written.Push((target,old));
                    }else{
                        File.Move(from,target);
                        written.Push((target,null));
                    }
                }
            }catch{
                try{
                    foreach(var item in written){
                        if(item.Old==null)File.Delete(item.Path);
                        else File.Move(item.Old,item.Path,true);
                    }
                }catch(Exception e) when(e is IOException or UnauthorizedAccessException){
                    keepBackup=true;
                    throw new IOException("Close the game. Original files were retained in "+backup);
                }
                throw;
            }
            return Path.Combine(root,exe);
        }catch(JsonException){
            throw new IOException("The previous installation record is unreadable. Choose an empty folder.");
        }finally{
            foreach(var temp in new[]{stage,backup}){
                if(temp==backup&&keepBackup)continue;
                try{if(Directory.Exists(temp))Directory.Delete(temp,true);}
                catch(Exception e) when(e is IOException or UnauthorizedAccessException){}
            }
        }
    }

    static void ExtractChecked(this ZipArchiveEntry entry,string stage)
    {
        string path=Path.GetFullPath(entry.FullName,stage);
        if(!path.StartsWith(stage+Path.DirectorySeparatorChar,StringComparison.OrdinalIgnoreCase))
            throw new IOException("Invalid installer contents. Extract the download again.");
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        entry.ExtractToFile(path);
    }
}
