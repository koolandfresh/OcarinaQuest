using System.IO;
using System.IO.Compression;
using System.Security.Cryptography;
using System.Text.Json;

namespace OcarinaQuest;

static partial class PcInstall
{
    const string Support="OcarinaQuest.PcSupport";
    const string Receipt="OcarinaQuest.install.json";
    public static bool CanImport => typeof(PcInstall).Assembly.GetManifestResourceInfo(Support)!=null;
    public static bool Managed(string path)=>File.Exists(Path.Combine(path,Receipt));
    public static bool Prepared(string path)=>Directory.Exists(Path.Combine(path,"data")) && !Managed(path);

    static void CheckLocation(string root)
    {
        for(string? p=root;p!=null;p=Path.GetDirectoryName(p))
            if(Path.Exists(p)&&File.GetAttributes(p).HasFlag(FileAttributes.ReparsePoint))
                throw new IOException("Choose a local folder without links or junctions.");
    }

    // A locally prepared European title is much faster than instruction-by-instruction
    // execution. Never include it in the distribution or trust an arbitrary adjacent DLL.
    const string CompiledName="triaevum_title_aot.dll";
    const string CompiledSha="3341F0F22405A0D5F412DF8DA5C9D036FC652FDB73EE48B4AB6FF6A06BE8B36F";
    public static bool HasCompiledTitle(string root)=>File.Exists(Path.Combine(root,"game",CompiledName));

    static async Task SelectExecutionModule(string root,string stage,bool update,CancellationToken token)
    {
        string installed=Path.Combine(root,"game",CompiledName);
        bool reuse=update&&File.Exists(installed);
        string source=reuse?installed:Path.Combine(AppContext.BaseDirectory,CompiledName);
        if(!File.Exists(source))return;
        CheckLocation(source);
        if(new FileInfo(source).Length!=177372160)
            throw new IOException("This compiled game module is incompatible. Use the matching European version.");
        string dest=Path.Combine(stage,"game",CompiledName);
        await using(var input=File.OpenRead(source))
        await using(var output=new FileStream(dest,FileMode.CreateNew,FileAccess.Write,FileShare.None,131072,true))
            await input.CopyToAsync(output,token);
        if(Convert.ToHexString(await Hash(dest,token))!=CompiledSha)
            throw new IOException("The compiled game module failed verification. Your existing files are unchanged.");
        string profile=Path.Combine(stage,"data",BaseName+".launch.json");
        string original=await File.ReadAllTextAsync(profile,token);
        const string fallback="game/ocarinaquest_cpu.dll";
        if(!original.Contains(fallback,StringComparison.Ordinal))
            throw new IOException("This installer needs a matching PC launch profile.");
        await File.WriteAllTextAsync(profile,original.Replace(fallback,"game/"+CompiledName),token);
    }

    public static async Task<string> Import(string source,string destination,CancellationToken token)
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
        if(new DriveInfo(Path.GetPathRoot(root)!).AvailableFreeSpace<2L<<30)
            throw new IOException("Free at least 2 GiB on the destination drive, then try again.");
        string parent=Path.GetDirectoryName(root)!;
        Directory.CreateDirectory(parent);
        var id=Guid.NewGuid().ToString("N");
        string stage=Path.Combine(parent,".oq-install-"+id),backup=stage+"-backup";
        Directory.CreateDirectory(stage);
        bool keepBackup=false;
        try{
            await Checks.VerifyOrStage(source,Path.Combine(stage,"game"),token);
            using(var zip=new ZipArchive(typeof(PcInstall).Assembly.GetManifestResourceStream(Support)!)){
                foreach(var entry in zip.Entries){
                    token.ThrowIfCancellationRequested();
                    entry.ExtractChecked(stage);
                }
            }
            await SelectExecutionModule(root,stage,update,token);
            string exe=BaseName+".exe";
            using(var payload=typeof(PcInstall).Assembly.GetManifestResourceStream(Payload)
                    ??throw new IOException("The PC VR runtime is missing.")){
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
            await File.WriteAllBytesAsync(Path.Combine(stage,Receipt),JsonSerializer.SerializeToUtf8Bytes(hashes),token);
            token.ThrowIfCancellationRequested();
            if(!Directory.Exists(root)){
                Directory.Move(stage,root);
                return Path.Combine(root,exe);
            }
            // Read the receipt for comparison only. All write paths come from our own package.
            if(update){
                var previous=Read(Local(root,Receipt));
                if(previous.ContainsKey("game\\"+CompiledName)&&!hashes.ContainsKey("game\\"+CompiledName))
                    throw new IOException("Restore the compiled game module before updating to keep the faster PC runtime.");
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
