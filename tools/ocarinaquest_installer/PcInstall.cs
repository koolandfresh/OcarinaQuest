using System.IO;
using System.Security.Cryptography;
using System.Text.Json.Nodes;

namespace OcarinaQuest;

// Install beside a user's prepared game. No game files, plugins or settings are distributed.
static partial class PcInstall
{
    const string Payload="OcarinaQuest.PcRuntime";
    const string BaseName="OcarinaQuest-VR";
    public static bool Available => typeof(PcInstall).Assembly.GetManifestResourceInfo(Payload)!=null;
    static IOException Invalid() => new("Choose a working PC game folder with a prepared European copy of Ocarina of Time 3D.");

    // Match the title and launch format, regardless of the original executable name.
    static JsonObject FindProfile(string root)
    {
        JsonObject? match=null;
        foreach(var path in Directory.EnumerateFiles(Local(root,"data"),"*.launch.json")){
            if(!File.Exists(Path.Combine(root,Path.GetFileName(path)[..^".launch.json".Length]+".exe")))continue;
            JsonObject candidate;
            try{candidate=Read(Local(root,path));}
            catch(System.Text.Json.JsonException){continue;}
            if(candidate["format"]?.ToString()!="oot3d_native_game_launch_profile_v1" ||
               candidate["arguments"] is not JsonArray args)continue;
            var flags=args.Select(a=>a?.ToString()).ToList();
            int id=flags.IndexOf("--title-id");
            if(id<0 || id+1>=flags.Count || flags[id+1]!="0004000000033600" || flags.Contains("--vr"))continue;
            if(match!=null)throw new IOException("More than one base game profile was found. Choose a folder with one prepared game.");
            match=candidate;
        }
        return match??throw Invalid();
    }

    static string Local(string root,string value)
    {
        var path=Path.GetFullPath(value,root);
        if(!path.StartsWith(Path.TrimEndingDirectorySeparator(root)+Path.DirectorySeparatorChar,
            StringComparison.OrdinalIgnoreCase)) throw Invalid();
        for(string? p=path;p!=null && !p.Equals(root,StringComparison.OrdinalIgnoreCase);p=Path.GetDirectoryName(p)){
            if(!Path.Exists(p) || File.GetAttributes(p).HasFlag(FileAttributes.ReparsePoint)) throw Invalid();
        }
        return path;
    }

    static JsonObject Read(string path)
    {
        if(new FileInfo(path).Length>4*1024*1024) throw Invalid();
        return JsonNode.Parse(File.ReadAllBytes(path)) as JsonObject ?? throw Invalid();
    }

    static async Task<byte[]> Hash(string path,CancellationToken cancel)
    {
        using var stream=File.OpenRead(path);
        return await SHA256.HashDataAsync(stream,cancel);
    }

    static async Task<(JsonObject Profile,Game Game)> Prepare(string root,CancellationToken cancel)
    {
        foreach(var dll in new[]{"libc++.dll","libunwind.dll","shaderc_shared.dll"})
            Local(root,dll);
        var profile=FindProfile(root);
        if(profile["format"]?.GetValue<string>()!="oot3d_native_game_launch_profile_v1" ||
           profile["arguments"] is not JsonArray args) throw Invalid();
        var values=args.Select(v=>v?.GetValue<string>()??throw Invalid()).ToList();
        string Input(string key)
        {
            const string prefix="${runtime_dir}/";
            int i=values.IndexOf(key);
            if(i<0 || i!=values.LastIndexOf(key) || i+1>=values.Count ||
               !values[i+1].StartsWith(prefix,StringComparison.Ordinal)) throw Invalid();
            return Local(root,values[i+1][prefix.Length..]);
        }
        foreach(var key in new[]{"--resource-root","--scene-light-catalog","--water-texture-catalog",
            "--pica-aot-shader-pack","--topscreen-texture-overrides","--topscreen-link-animations"})
            if(values.Contains(key)) Input(key);
        var plugin=Input("--title-plugin");
        if(!Path.GetFileName(plugin).Equals("triaevum_title_aot.dll",StringComparison.OrdinalIgnoreCase) ||
           !Convert.ToHexString(await Hash(plugin,cancel)).Equals(Path.GetFileName(Path.GetDirectoryName(plugin)),
             StringComparison.OrdinalIgnoreCase)) throw Invalid();
        var manifest=Input("--a32-process-manifest");
        var source=Read(manifest)["source"] as JsonObject ?? throw Invalid();
        string Part(string key) => Local(root,Path.GetFullPath(source[key]?.GetValue<string>()??throw Invalid(),
            Path.GetDirectoryName(manifest)!));
        var directory=Path.GetDirectoryName(Part("code_bin_path"))!;
        foreach(var (key,name) in new[]{("code_bin_path","code.bin"),("exheader_path","exheader.bin"),("romfs_image_path","romfs.bin")})
            if(!Part(key).Equals(Path.Combine(directory,name),StringComparison.OrdinalIgnoreCase)) throw Invalid();
        var game=await Checks.Verify(directory,cancel);
        if(game.Region!="European") throw Invalid();
        if(!values.Contains("--vr")) args.Add("--vr");
        return (profile,game);
    }

    public static async Task<Game> VerifyPrepared(string root,CancellationToken cancel)
    {
        try{return (await Prepare(Path.TrimEndingDirectorySeparator(Path.GetFullPath(root)),cancel)).Game;}
        catch(Exception e) when(e is System.Text.Json.JsonException or InvalidOperationException or ArgumentException){
            throw Invalid();
        }
    }

    public static async Task<string> Install(string folder,CancellationToken cancel)
    {
        var root=Path.TrimEndingDirectorySeparator(Path.GetFullPath(folder));
        if(root==Path.GetPathRoot(root)) throw Invalid();
        using var payload=typeof(PcInstall).Assembly.GetManifestResourceStream(Payload)
            ?? throw new IOException("This build has no PC VR runtime.");
        JsonObject profile;
        try{profile=(await Prepare(root,cancel)).Profile;}
        catch(Exception e) when(e is System.Text.Json.JsonException or InvalidOperationException or ArgumentException){
            throw Invalid();
        }
        var exe=Path.Combine(root,BaseName+".exe");
        var config=Path.Combine(root,"data",BaseName+".launch.json");
        if(Path.Exists(exe) || Path.Exists(config) || Path.Exists(Path.Combine(root,Path.GetFileName(config))))
            throw new IOException("A PC VR installation already exists here. No files were replaced.");
        string temp=exe+"."+Guid.NewGuid().ToString("N")+".tmp";
        bool created=false,profileCreated=false,complete=false;
        try{
            await using(var stream=new FileStream(temp,FileMode.CreateNew,FileAccess.Write,FileShare.None,131072,true)){
                created=true;
                await payload.CopyToAsync(stream,cancel);
            }
            payload.Position=0;
            var expected=await SHA256.HashDataAsync(payload,cancel);
            var actual=await Hash(temp,cancel);
            if(!CryptographicOperations.FixedTimeEquals(expected,actual))
                throw new IOException("The copy of the PC VR runtime could not be verified.");
            await using(var stream=new FileStream(config,FileMode.CreateNew,FileAccess.Write,FileShare.None)){
                profileCreated=true;
                await System.Text.Json.JsonSerializer.SerializeAsync(stream,profile,cancellationToken:cancel);
            }
            cancel.ThrowIfCancellationRequested();
            File.Move(temp,exe);
            complete=true;
            return exe;
        }finally{
            if(!complete){
                if(profileCreated) File.Delete(config);
                if(created) File.Delete(temp);
            }
        }
    }
}
