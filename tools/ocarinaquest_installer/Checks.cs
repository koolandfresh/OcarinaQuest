using Microsoft.Win32;
using System.Diagnostics;
using System.IO;
using System.Text.Json;

namespace OcarinaQuest;

[Flags]
enum Platform { Quest=1, PC=2, Both=3 }
record Game(string Source, string Region);
record Finding(string Label, string Detail, bool Ok);

static class Checks
{
    // Start only known local tools. Never issue shell commands on behalf of a selected file.
    static async Task<(int code,string output)> Run(string program,CancellationToken cancel,params string[] args)
    {
        var info=new ProcessStartInfo(program) {
            UseShellExecute=false, CreateNoWindow=true, RedirectStandardOutput=true, RedirectStandardError=true
        };
        foreach (var arg in args) info.ArgumentList.Add(arg);
        using var process=Process.Start(info) ?? throw new IOException();
        using var reg=cancel.Register(()=> {
            try { if(!process.HasExited) process.Kill(); }
            catch(InvalidOperationException) {}
            catch(System.ComponentModel.Win32Exception) {}
        });
        var result=process.StandardOutput.ReadToEndAsync(cancel);
        var errors=process.StandardError.ReadToEndAsync(cancel);
        await process.WaitForExitAsync(cancel);
        await errors;
        return (process.ExitCode,(await result).Trim());
    }

    public static async Task<Game> Verify(string path,CancellationToken token)
    {
        return await VerifyOrStage(path,null,token);
    }

    public static async Task<Game> VerifyOrStage(string path,string? stage,CancellationToken token)
    {
        string helper=Path.Combine(AppContext.BaseDirectory,"oq-verify.exe");
        if(!File.Exists(helper)) throw new IOException("Keep oq-verify.exe beside the installer. Extract the entire download first.");
        var (code,region)=await Run(helper,token,stage==null?[path]:[path,"--stage",stage]);
        token.ThrowIfCancellationRequested();
        if(code==0 && region is "EUR" or "USA") return new Game(path,region=="EUR" ? "European" : "US");
        throw new IOException(code switch {
            2 => "Choose a complete .3ds or .cci file for Ocarina of Time 3D.",
            3 => "This copy is encrypted. Select an already decrypted copy of your game.",
            4 => "The game data does not match a supported European or US revision. Check your original copy.",
            5 => "The file could not be read. Check access to the file and try again.",
            7 => "Unable to write the game files. Check free space and folder permissions.",
            6 => "Choose a folder containing code.bin, exheader.bin and romfs.bin.",
            _ => "The game check could not finish. Try again with a fresh copy of the installer."
        });
    }

    static string? FindAdb()
    {
        var local=Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        var program=Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles);
        var sdk=Environment.GetEnvironmentVariable("ANDROID_HOME");
        string[] locations=[
            Path.Combine(program,"SideQuest","resources","platform-tools","adb.exe"),
            Path.Combine(local,"Programs","SideQuest","resources","platform-tools","adb.exe"),
            Path.Combine(local,"Android","Sdk","platform-tools","adb.exe"),
            sdk!=null && Path.IsPathFullyQualified(sdk) ? Path.Combine(sdk,"platform-tools","adb.exe") : ""
        ];
        return locations.FirstOrDefault(File.Exists);
    }

    static async Task<Finding> Quest(CancellationToken token)
    {
        const string title="Meta Quest";
        var adb=FindAdb();
        if(adb==null) return new(title,"Install SideQuest or Android platform tools to check the connection.",false);
        try {
            using var timeout=CancellationTokenSource.CreateLinkedTokenSource(token);
            timeout.CancelAfter(TimeSpan.FromSeconds(12));
            var (exit,output)=await Run(adb,timeout.Token,"devices","-l");
            if(exit!=0) return new(title,"Unable to check USB devices. Reconnect and try again.",false);
            var lines=output.Split('\n').Where(l=>l.Contains("model:Quest",StringComparison.Ordinal)).ToArray();
            if(lines.Length==0) return new(title,output.Contains("unauthorized") ?
                "Allow USB debugging in the headset, then check again." :
                "Connect the headset by USB and allow debugging.",false);
            var devices=lines.Select(l=>l.Split((char[]?)null,StringSplitOptions.RemoveEmptyEntries))
                .Where(d=>d.Length>2 && d[1]=="device").ToList();
            if(devices.Count!=1) return new(title,"Connect one authorised Quest and check again.",false);
            var model=devices[0].First(k=>k.StartsWith("model:",StringComparison.Ordinal))[6..].Replace('_',' ');
            if(model is "Quest 2" or "Quest Pro")
                return new(title,$"Only Quest 3 is supported: the game needs Vulkan 1.2 graphics, and the {model} only offers 1.1.",false);
            bool usb=devices[0].Any(k=>k.StartsWith("usb:")) || !devices[0][0].Contains(':') && !devices[0][0].Contains("._adb");
            var (result,df)=await Run(adb,timeout.Token,"-s",devices[0][0],"shell","df","-k","/data");
            var columns=df.Split('\n').Last().Split((char[]?)null,StringSplitOptions.RemoveEmptyEntries);
            if(result!=0 || columns.Length<5 || !long.TryParse(columns[3],out var available) || available<0)
                return new(title,$"{model} detected. Could not read available space.",false);
            double free=available / (1024.0*1024.0);
            string detail=$"{model}  ·  {free:0.0} GiB free";
            if(!usb) return new(title,detail+"  ·  Use USB for installation.",false);
            return new(title,detail+(free<2?"  ·  Allow at least 2 GiB.":"  ·  USB connected"),free>=2);
        } catch(Exception e) when (e is IOException or OperationCanceledException or System.ComponentModel.Win32Exception){
            token.ThrowIfCancellationRequested();
            return new(title,"Could not reach Android platform tools. Check the connection.",false);
        }
    }

    static Finding OpenXR()
    {
        try {
            var path=Registry.GetValue(@"HKEY_LOCAL_MACHINE\SOFTWARE\Khronos\OpenXR\1","ActiveRuntime",null) as string;
            if(File.Exists(path)){
                using var doc=JsonDocument.Parse(File.ReadAllBytes(path));
                if(doc.RootElement.TryGetProperty("runtime",out var runtime) &&
                    runtime.TryGetProperty("library_path",out var library) &&
                    library.GetString() is string dll && File.Exists(Path.GetFullPath(dll,Path.GetDirectoryName(path)!)))
                    return new("PC VR","Active OpenXR runtime found",true);
            }
        } catch(Exception e) when(e is JsonException or IOException or InvalidOperationException or UnauthorizedAccessException or ArgumentException){}
        return new("PC VR","Set your preferred headset software as the active OpenXR runtime.",false);
    }

    public static async Task<List<Finding>> Inspect(Platform target,string folder,CancellationToken token)
    {
        List<Finding> rows=[];
        if(target.HasFlag(Platform.Quest)) rows.Add(await Quest(token));
        if(target.HasFlag(Platform.PC)) rows.Add(OpenXR());
        var drive=new DriveInfo(Path.GetPathRoot(folder)!);
        double gib=drive.AvailableFreeSpace/(double)(1L<<30);
        int needed = target.HasFlag(Platform.PC) ? PcInstall.PcFreeGiB : 2;
        rows.Add(new(target.HasFlag(Platform.PC) ? "PC destination" : "PC workspace",
            $"{gib:0.0} GiB free on {drive.Name}" + (gib<needed ? $"  ·  Allow at least {needed} GiB for preparation." : ""),gib>=needed));
        return rows;
    }
}
