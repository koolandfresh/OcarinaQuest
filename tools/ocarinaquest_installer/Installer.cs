using Microsoft.Win32;
using System.IO;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace OcarinaQuest;

sealed partial class Installer : Window
{
    static readonly string[] Steps=["Platform","Game files","System check","Review"];
    static readonly string[] Targets=["Meta Quest","PC VR","Both"];
    readonly Grid scene=new(){Width=960,Height=640};
    readonly Canvas page=new(){Width=880,Height=568};
    readonly string work=Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
    string folder=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"OcarinaQuest","PCVR");
    Platform target=PcInstall.Available?Platform.PC:Platform.Quest;
    bool installing;
    string installStep="";
    TextBlock? buildStatus;
    readonly System.Diagnostics.Stopwatch elapsed = new();

    void ShowProgress()
    {
        if (buildStatus == null) return;
        string phase = pending?.IsCancellationRequested == true ? "Cancelling..." : installStep;
        buildStatus.Text = $"{phase}   {elapsed.Elapsed:hh\\:mm\\:ss}";
    }
    string? installed;
    int step;
    Game? game;
    List<Finding>? findings;
    CancellationTokenSource? pending;
    string message="";
    bool busy=>pending!=null;
    const string Release="1.3.12";
    const string Project="github.com/koolandfresh/OcarinaQuest";

    public Installer()
    {
        Title="OcarinaQuest Installer  ·  v"+Release;
        Icon=BitmapFrame.Create(new Uri("pack://application:,,,/art/installer.ico"));
        WindowStartupLocation=WindowStartupLocation.CenterScreen;
        ResizeMode=ResizeMode.CanResize;
        Background=Palette.Colour("#11162C");
        Width=Math.Min(976,SystemParameters.WorkArea.Width);
        Height=Math.Min(679,SystemParameters.WorkArea.Height);
        MinWidth=Math.Min(720,Width);
        MinHeight=Math.Min(505,Height);
        UseLayoutRounding=true;
        scene.Children.Add(new Horizon());
        scene.Children.Add(new Marble(Stone.Silver){Width=880,Height=568,Edge=21,Child=page});
        var view=new Viewbox{Child=scene};
        Content=view;
        AllowDrop=true;
        DragOver+=(_,e)=>{
            e.Effects=!busy && e.Data.GetData(DataFormats.FileDrop) is string[]{Length:1} ? DragDropEffects.Copy : DragDropEffects.None;
            e.Handled=true;
        };
        Drop+=async (_,e)=>{
            if(!busy && e.Data.GetData(DataFormats.FileDrop) is string[] { Length:1 } paths){
                step=1;await SelectGame(paths[0]);
            }
        };
        PreviewKeyDown+=(_,e)=>{
            if(e.Key==Key.Escape){
                e.Handled=true;
                if(busy) pending!.Cancel(); else if(step>0) Navigate(step-1); else Close();
            }
        };
        Closing+=(_,e)=>{pending?.Cancel();if(installing)e.Cancel=true;};
        Draw();
    }

    void Put(FrameworkElement child,double x,double y,double w,double h)
    {
        var box=new Grid{Width=w,Height=h};
        box.Children.Add(child);
        Canvas.SetLeft(box,x);Canvas.SetTop(box,y);
        page.Children.Add(box);
    }

    static TextBlock Text(string value,double size=19,bool bold=false,TextAlignment align=TextAlignment.Center)
        => new() {
            Text=value,FontFamily=Palette.Face,FontSize=size,Foreground=Palette.Ink,
            FontWeight=bold?FontWeights.Bold:FontWeights.Normal,
            TextAlignment=align,TextWrapping=TextWrapping.Wrap,
            VerticalAlignment=VerticalAlignment.Center,TextTrimming=TextTrimming.CharacterEllipsis
        };

    static Button ActionButton(Stone colour,string title,Action action,bool enabled=true,bool chosen=false,
        FrameworkElement? content=null,double font=22)
    {
        var stone=new Marble(colour){Child=content??new Caption(title,font),Selected=chosen,Edge=chosen?15:12};
        var b=new Button {
            Content=stone,IsEnabled=enabled,Opacity=enabled?1:.68,Cursor=enabled?Cursors.Hand:Cursors.Arrow,
            FocusVisualStyle=null,Template=new ControlTemplate(typeof(Button)){
                VisualTree=new FrameworkElementFactory(typeof(ContentPresenter))
            }
        };
        b.GotKeyboardFocus+=(_,_)=>stone.InvalidateVisual();
        b.LostKeyboardFocus+=(_,_)=>stone.InvalidateVisual();
        b.PreviewMouseLeftButtonDown+=(_,_)=>stone.RenderTransform=new TranslateTransform(0,2);
        b.LostMouseCapture+=(_,_)=>stone.RenderTransform=Transform.Identity;
        b.Click+=(_,_)=>action();
        AutomationProperties.SetName(b,title+(chosen?", selected":""));
        return b;
    }
    static StackPanel Row(params FrameworkElement[] children)
    {
        var row=new StackPanel{Orientation=Orientation.Horizontal,HorizontalAlignment=HorizontalAlignment.Center,VerticalAlignment=VerticalAlignment.Center};
        foreach(var item in children)row.Children.Add(item);
        return row;
    }
    static Image IconImage()
    {
        var bmp=new BitmapImage(new Uri("pack://application:,,,/art/ocarina.png"));
        return new Image{Source=new CroppedBitmap(bmp,new Int32Rect(101,111,226,212)),Width=60,Height=56,Margin=new Thickness(0,0,10,0)};
    }

    void Draw()
    {
        page.Children.Clear();
        Put(new Marble(Stone.Blue){Edge=15,Child=Row(IconImage(),new Caption("OcarinaQuest Installer",32))},36,25,808,71);
        for(int i=0;i<Steps.Length;i++){
            int destination=i;
            bool active=i==step, available=i<step && !busy;
            string label=$"{i+1}.  {Steps[i]}";
            if (available)
                Put(ActionButton(Stone.Violet,label,()=>Navigate(destination),font:19),36+204*i,111,196,47);
            else
                Put(new Marble(active?Stone.Amber:Stone.Violet){Edge=12,Child=new Caption(label,19)},36+204*i,111,196,47);
        }
        switch(step){
            case 0: DrawPlatforms();break;
            case 1: DrawGame();break;
            case 2: DrawChecks();break;
            case 3: DrawReport();break;
        }
        Put(new Border{Background=Palette.Colour("#64808AA1"),BorderThickness=new Thickness(0,0,0,1),BorderBrush=Brushes.WhiteSmoke},43,458,794,2);
        if(busy){
            Put(ActionButton(Stone.Red,installing?"Cancel":"Stop check",()=>pending?.Cancel()),42,480,182,57);
            if (installing) {
                buildStatus=Text("",19,true,TextAlignment.Right);
                Put(buildStatus,244,480,588,57);
                ShowProgress();
            } else Put(Text("Checking locally\u2026",19,true),460,480,372,57);
            return;
        }
        var back=ActionButton(step==0?Stone.Red:Stone.Blue,step==0?"Cancel":"Back",()=>{
            if(step==0)Close();else Navigate(step-1);
        });
        Put(back,42,480,165,57);
        // The version and what this installer does, then who made it and where the project lives
        var about=new StackPanel{VerticalAlignment=VerticalAlignment.Center};
        about.Children.Add(Text("v"+Release+"  ·  "+(PcInstall.Available?"PC VR setup  ·  Quest checks":"Checks only"),15,true));
        var credit=Text("By koolandfresh  –  ",12);
        var link=new System.Windows.Documents.Hyperlink(new System.Windows.Documents.Run(Project)){
            NavigateUri=new Uri("https://"+Project),Foreground=Palette.Ink};
        link.RequestNavigate+=(_,e)=>{
            try{System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(e.Uri.AbsoluteUri){UseShellExecute=true});}catch{}
            e.Handled=true;
        };
        credit.Inlines.Add(link);
        about.Children.Add(credit);
        Put(about,212,480,374,57);
        var next=ActionButton(Stone.Green,step switch{0=>"Continue",1=>"Check system",2=>"Review",_=>"Finish"},
            ()=>{if(step==3)Close();else Navigate(step+1);},
            step==0 || step==1&&game!=null || step>=2&&findings!=null);
        next.IsDefault=true;
        Put(next,591,480,247,57);
    }

    void Head(string value) => Put(new Caption(value,27),30,177,820,45);

    void DrawPlatforms()
    {
        Head("Where would you like to play?");
        for(int i=0;i<3;i++){
            var platform=(Platform)(i+1);
            bool chosen=platform==target;
            var panel=new StackPanel{VerticalAlignment=VerticalAlignment.Center,HorizontalAlignment=HorizontalAlignment.Center};
            panel.Children.Add(new DeviceArt(platform.HasFlag(Platform.Quest),platform.HasFlag(Platform.PC)){
                Width=100,Height=80,HorizontalAlignment=HorizontalAlignment.Center,Margin=new Thickness(0,0,0,11)
            });
            panel.Children.Add(new Caption(Targets[i],25));
            var card=new Grid();
            card.Children.Add(panel);
            if(chosen){
                var mark=new System.Windows.Shapes.Path{Data=Geometry.Parse("M1 10 L7 16 L20 2"),StrokeThickness=4,
                    Stroke=Palette.Gold,StrokeLineJoin=PenLineJoin.Round,HorizontalAlignment=HorizontalAlignment.Right,
                    VerticalAlignment=VerticalAlignment.Top,Margin=new Thickness(0,18,18,0),
                    Effect=new System.Windows.Media.Effects.DropShadowEffect{ShadowDepth=1,BlurRadius=2}};
                card.Children.Add(mark);
            }
            var button=ActionButton(chosen?Stone.BlueTile:Stone.Violet,Targets[i],()=>{
                bool keyboard=Keyboard.IsKeyDown(Key.Space)||Keyboard.IsKeyDown(Key.Enter);
                target=platform;findings=null;installed=null;Draw();
                if(keyboard) platformButtons[platform].Focus();
            },chosen:chosen,content:card);
            platformButtons[platform]=button;
            Put(button,52+i*263,237,250,156);
        }
        Put(Text(target switch {
            Platform.Quest=>"Check compatibility here. Install the standalone APK on your Quest.",
            Platform.PC when PcInstall.Available=>"Install from your decrypted European game or update an existing installation.",
            Platform.PC=>"Check this Windows PC and its OpenXR runtime.",
            _=>"Check both platforms. Quest setup uses the separate APK."
        },20,true),36,402,808,48);
    }

    readonly Dictionary<Platform,Button> platformButtons=new();
    void DrawGame()
    {
        Head("Choose your copy of Ocarina of Time 3D");
        Put(Text(PcInstall.Available && target.HasFlag(Platform.PC)
            ?"Choose a decrypted European .3ds or .cci file, or an installed game folder."
            :"Drop a decrypted .3ds or .cci file here, or select an extracted game folder.",19),36,224,808,42);
        Put(ActionButton(Stone.Blue,"Choose game file",async ()=>{
            var picker=new OpenFileDialog{Filter="Nintendo 3DS game (*.3ds, *.cci)|*.3ds;*.cci",CheckFileExists=true};
            if(picker.ShowDialog(this)==true)await SelectGame(picker.FileName);
        },!busy),133,283,300,62);
        Put(ActionButton(Stone.Blue,"Choose folder",async ()=>{
            var picker=new OpenFolderDialog{Title="Choose the PC game folder or extracted game files"};
            if(picker.ShowDialog(this)==true)await SelectGame(picker.FolderName);
        },!busy),447,283,300,62);
        if(game!=null){
            Put(new Caption($"{game.Region} revision verified",22),38,361,804,36);
            Put(Text(Path.GetFileName(game.Source),17),65,402,750,42);
        } else Put(Text(busy?"Verifying the program, header and game data…":
            message!=""?message:"Your game stays on this computer.",19,true),74,363,732,76);
    }

    void DrawChecks()
    {
        Head("System check");
        if(!busy){
            Put(ActionButton(Stone.Blue,"Check again",()=>Navigate(2),font:18),675,178,155,43);
        }
        if(target.HasFlag(Platform.PC)){
            Put(Text(folder,17,true,TextAlignment.Left),61,239,580,50);
            Put(ActionButton(Stone.Violet,"Change folder",()=>{
                var picker=new OpenFolderDialog{Title="Choose an empty folder or a previous PC VR installation"};
                if(picker.ShowDialog(this)==true){folder=picker.FolderName;installed=null;Navigate(2);}
            },!busy,font:18),660,236,170,48);
        }
        if(findings==null){
            Put(Text(busy?"Checking your setup…":message,20,true),42,291,796,111);
            return;
        }
        int y=target.HasFlag(Platform.PC)?298:254;
        foreach(var item in findings){
            Put(new Marble(item.Ok?Stone.Green:Stone.Amber){Edge=10,Child=new Caption(item.Label,17)},53,y,180,43);
            Put(Text(item.Detail,18,true,TextAlignment.Left),253,y-3,573,49);
            y+=51;
        }
    }

    void DrawReport()
    {
        Head("Setup summary");
        string details=target switch {Platform.Quest=>"Meta Quest",Platform.PC=>"PC VR",_=>"Meta Quest and PC VR"};
        Put(Text($"{details}   ·   {game!.Region} game verified",21,true),46,231,788,38);
        var issues=findings!.Where(f=>!f.Ok).ToList();
        Put(Text(issues.Count switch {
            0=>"All preliminary checks passed.",
            1=>issues[0].Detail,
            _=>"Return to System check to review "+issues.Count+" outstanding checks."
        },19,true),46,266,788,48);
        bool pc=target.HasFlag(Platform.PC) && PcInstall.Available && game.Region=="European";
        string info=pc?"Setup compiles the game offline. Allow 10 to 20 minutes for the first build on a recent gaming PC. Your saves and settings will be kept."
            :"Compatibility check only. PC VR requires the European game. For Quest, use the standalone APK.";
        string result="Installed. Start "+installed;
        Put(Text(installed!=null?result:message!=""?message:info,18),60,314,760,70);
        if(!busy && installed==null){
            Put(ActionButton(Stone.Blue,"Save check results",Export,font:19),pc?166:314,393,252,48);
            if(pc) Put(ActionButton(Stone.Green,PcInstall.Managed(folder)?"Update PC VR":"Install PC VR",InstallPc,font:19),462,393,252,48);
        }
    }

    async void InstallPc()
    {
        if(busy || game==null || !target.HasFlag(Platform.PC) || game.Region!="European")return;
        if(MessageBox.Show(this,"Install PC VR in this folder?\n\n"+folder+
            "\n\nClose the game before continuing. Updates replace program files and preserve your saves and settings.",Title,
            MessageBoxButton.OKCancel,MessageBoxImage.Question,MessageBoxResult.Cancel)!=MessageBoxResult.OK)return;
        installing=true;
        elapsed.Restart();
        var timer=new System.Windows.Threading.DispatcherTimer { Interval=TimeSpan.FromSeconds(1) };
        timer.Tick+=(_,_)=>ShowProgress();
        timer.Start();
        installStep="Verifying the game...";
        var progress = new Progress<string>(step => {
            if (!installing || !busy) return;
            installStep = step;
            ShowProgress();
        });
        try{
            await Check(async token=>{
                installed=await Task.Run(()=>PcInstall.Import(game.Source,folder,token,progress),token);
            });
        } finally {
            timer.Stop();
            elapsed.Stop();
            buildStatus=null;
            installing=false;
            Draw();
        }
    }

    void Export()
    {
        var save=new SaveFileDialog{FileName="OcarinaQuest checks.txt",Filter="Text file|*.txt",OverwritePrompt=true};
        if(save.ShowDialog(this)!=true)return;
        if(!string.Equals(Path.GetExtension(save.FileName),".txt",StringComparison.OrdinalIgnoreCase)){
            MessageBox.Show(this,"Choose a .txt file for your results.",Title);
            return;
        }
        try {
            File.WriteAllLines(save.FileName,new[]{"OcarinaQuest Installer v"+Release,"Compatibility checks only. No installation performed.",
                $"Platform — {Targets[(int)target-1]}",$"Game — {game!.Region} revision verified"}.Concat(
                    findings!.Select(f=>$"{f.Label} — {(f.Ok?"OK":"Check")} — {f.Detail}")));
        }catch(Exception e) when(e is IOException or UnauthorizedAccessException){
            MessageBox.Show(this,"Cannot save here. Choose a different location.",Title);
        }
    }

    async Task Check(Func<CancellationToken,Task> job)
    {
        if(busy)return;
        using var source=new CancellationTokenSource();
        pending=source;message="";Draw();
        try{await job(source.Token);}
        catch(OperationCanceledException){message=installing?"Installation cancelled. Your game is unchanged.":"Check cancelled. You can try again.";}
        catch(IOException e) when((e.HResult&0xffff) is 32 or 33){
            message="A file is in use. Close the game and any open game files, then try again.";
        }
        catch(IOException e) when((e.HResult&0xffff) is 39 or 112){
            message="The drive is full. Free at least 5 GiB and try again.";
        }
        catch(IOException e){message=e.Message;}
        catch(Exception e) when(e is UnauthorizedAccessException or System.ComponentModel.Win32Exception or ArgumentException){
            message="Unable to access the selected location or the required tool.";
        }
        finally{pending=null;Draw();}
    }
    async Task SelectGame(string source)
    {
        if(busy)return;
        game=null;findings=null;installed=null;
        folder=Path.Combine(work,"OcarinaQuest","PCVR");
        await Check(async token=>{
            if(PcInstall.Available && target.HasFlag(Platform.PC) &&
                Directory.Exists(Path.Combine(source,"data"))&&!File.Exists(Path.Combine(source,"code.bin"))){
                game=PcInstall.Managed(source)
                    ?(await Checks.Verify(Path.Combine(source,"game"),token)) with {Source=source}
                    :(await PcInstall.VerifyPrepared(source,token)) with {Source=source};
                folder=source;
            }else game=await Checks.Verify(source,token);
        });
    }
    void Navigate(int index) => _=ChangePage(index);
    async Task ChangePage(int index)
    {
        if(busy)return;
        step=index;message="";
        if(index!=2){Draw();return;}
        findings=null;
        await Check(async token=>findings=await Checks.Inspect(target,target.HasFlag(Platform.PC)?folder:work,token));
    }

    // Render real controls off screen for visual regression checks without a headset.
    void Snapshot(string folderName,string name)
    {
        scene.Measure(new Size(960,640));scene.Arrange(new Rect(0,0,960,640));scene.UpdateLayout();
        var bmp=new RenderTargetBitmap(960,640,96,96,PixelFormats.Pbgra32);
        bmp.Render(scene);
        var encoder=new PngBitmapEncoder();
        encoder.Frames.Add(BitmapFrame.Create(bmp));
        using var output=File.Create(Path.Combine(folderName,name+".png"));
        encoder.Save(output);
    }

    [STAThread]
    static int Main(string[] args)
    {
        if(args is ["--check-payloads"]) {
            try { PcInstall.CheckPayloads(); return 0; }
            catch (Exception) { return 1; }
        }
        var app=new Application();
        if(args is ["--check-ui",string folderName,string input])
            return RunChecks(app,folderName,input);
        if(args is ["--preview",string path]){
            try{
                Directory.CreateDirectory(path);
                var win=new Installer();
                win.Snapshot(path,"platform");
                win.Navigate(1);
                win.Snapshot(path,"files");
                return 0;
            }catch(Exception ex){File.WriteAllText(Path.Combine(path,"error.txt"),ex.ToString());return 1;}
        }
        return app.Run(new Installer());
    }
}
