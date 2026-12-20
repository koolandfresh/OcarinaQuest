using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Threading;

namespace OcarinaQuest;

sealed partial class Installer
{
    // Explicit developer smoke test. Only writes the screenshots and test log
    // requested in the output folder. Never writes to the game or the headset.
    static int RunChecks(Application app,string output,string input)
    {
        Directory.CreateDirectory(output);
        app.ShutdownMode=ShutdownMode.OnExplicitShutdown;
        app.Startup+=async (_,_)=>{
            try {
                var win=new Installer();
                foreach(Platform platform in Enum.GetValues<Platform>()){
                    win.platformButtons[platform].RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                    if(win.target!=platform) throw new InvalidOperationException("Target selection failed");
                }
                win.Snapshot(output,"both");
                await win.ChangePage(1);
                await win.SelectGame(Path.Combine(AppContext.BaseDirectory,"oq-verify.exe"));
                if(win.game!=null || win.busy || win.message.Length==0) throw new InvalidOperationException("Invalid input accepted");
                win.Snapshot(output,"unsupported");
                await win.SelectGame(input);
                if(win.game==null) throw new InvalidOperationException(win.message);
                win.Snapshot(output,"verified");
                await win.ChangePage(2);
                if(win.findings?.Count!=3)throw new InvalidOperationException("System checks did not complete. "+win.message);
                win.Snapshot(output,"system");
                await win.ChangePage(3);
                win.Snapshot(output,"review");
                await win.ChangePage(0);
                win.platformButtons[Platform.PC].RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                if(win.game==null || win.findings!=null)throw new InvalidOperationException("Platform change failed");
                await win.ChangePage(2);
                if(win.findings?.Count!=2)throw new InvalidOperationException("PC checks failed");
                win.Snapshot(output,"pc");
                await win.ChangePage(3);
                if(!PcInstall.Available)throw new InvalidOperationException("PC VR runtime missing");
                win.Snapshot(output,"pc-review");
                app.Shutdown(0);
            }catch(Exception ex){
                File.WriteAllText(Path.Combine(output,"failure.txt"),ex.ToString());
                app.Shutdown(1);
            }
        };
        return app.Run();
    }
}
