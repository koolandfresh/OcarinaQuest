using System.Globalization;
using System.IO.Compression;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace OcarinaQuest;

enum Stone { Blue, Red, Green, Amber, Violet, Silver, BlueTile }

// Same palette, highlights and inset edges as the file selector. Slice the bevels
// separately so narrow tabs and large slabs retain their cut corners.
sealed class Marble : Decorator
{
    static readonly BitmapSource[][] Art = Load();
    public Stone Material { get; set; }
    public bool Selected { get; init; }
    public double Edge { get; init; } = 12;

    static BitmapSource[][] Load()
    {
        using var source = Application.GetResourceStream(new Uri("art/stone.gz", UriKind.Relative)).Stream;
        using var zip = new GZipStream(source, CompressionMode.Decompress);
        return Enum.GetValues<Stone>().Select(s => {
            bool slab = s is Stone.Silver or Stone.Violet or Stone.BlueTile;
            int w = 512, h = slab ? 512 : 160, e = slab ? 40 : 44;
            byte[] bytes = new byte[4*w*h];
            zip.ReadExactly(bytes);
            var bmp = BitmapSource.Create(w,h,96,96,PixelFormats.Bgra32,null,bytes,w*4);
            bmp.Freeze();
            int[] x = [0,e,w-e,w], y = [0,e,h-e,h];
            return Enumerable.Range(0,9).Select(n => {
                int i=n%3, j=n/3;
                var part = new CroppedBitmap(bmp,new Int32Rect(x[i],y[j],x[i+1]-x[i],y[j+1]-y[j]));
                part.Freeze();
                return (BitmapSource)part;
            }).ToArray();
        }).ToArray();
    }

    public Marble(Stone material)
    {
        Material = material;
        SnapsToDevicePixels = true;
        RenderOptions.SetBitmapScalingMode(this,BitmapScalingMode.HighQuality);
        IsMouseDirectlyOverChanged += (_,_) => InvalidateVisual();
        MouseEnter += (_,_) => InvalidateVisual();
        MouseLeave += (_,_) => InvalidateVisual();
    }

    public static StreamGeometry Cut(double w,double h,double cut,double offset=0)
    {
        var outline = new StreamGeometry();
        using var g = outline.Open();
        g.BeginFigure(new Point(cut,offset),true,true);
        g.PolyLineTo([new(w-cut,offset),new(w-offset,cut),new(w-offset,h-cut),
            new(w-cut,h-offset),new(cut,h-offset),new(offset,h-cut),new(offset,cut)],true,false);
        return outline;
    }

    protected override void OnRender(DrawingContext dc)
    {
        double w=ActualWidth, h=ActualHeight, e=Math.Min(Edge,Math.Min(w,h)/2);
        double[] x=[0,e,w-e,w], y=[0,e,h-e,h];
        bool focus=Parent is Button b && b.IsKeyboardFocused;
        bool hot=Parent is Button btn && btn.IsEnabled && IsMouseOver;
        double cut = e*(Material is Stone.Violet or Stone.Silver or Stone.BlueTile ? .7 : .59);
        if (Selected || focus || hot)
            dc.DrawGeometry(null,new Pen(Selected ? Palette.Gold : Brushes.LemonChiffon,Selected?5:3),
                Cut(w,h,cut,-1.5));
        for (int j=0;j<3;j++)
            for(int i=0;i<3;i++)
                dc.DrawImage(Art[(int)Material][j*3+i], new Rect(x[i],y[j],x[i+1]-x[i],y[j+1]-y[j]));
        if(hot || focus) dc.DrawGeometry(new SolidColorBrush(Color.FromArgb(34,255,254,204)),null,Cut(w,h,cut));
    }
}

static class Palette
{
    public static SolidColorBrush Colour(string hex) => new((Color)ColorConverter.ConvertFromString(hex));
    public static readonly Brush Gold=Colour("#FFF1A4"), Ink=Colour("#18213A");
    public static readonly FontFamily Face = new(new Uri("pack://application:,,,/"),"./Fonts/#Fira Sans Condensed");
}

// White lettering with a navy keyline as in the VR menu.
sealed class Caption : FrameworkElement
{
    readonly Geometry glyphs;
    readonly double stroke;
    public Caption(string text,double size)
    {
        var type=new Typeface(Palette.Face,FontStyles.Normal,FontWeights.Bold,FontStretches.Normal);
        System.Windows.Automation.AutomationProperties.SetName(this,text);
        var fmt=new FormattedText(text,CultureInfo.CurrentUICulture,FlowDirection.LeftToRight,
            type,size,Brushes.White,1);
        glyphs=fmt.BuildGeometry(new Point(0,0));
        var r=glyphs.Bounds;
        stroke = Math.Max(3,size*.16);
        glyphs.Transform=new TranslateTransform(4-r.X,4-r.Y);
        glyphs.Freeze();
        Width=Math.Ceiling(r.Width)+8;
        Height=Math.Ceiling(r.Height)+8;
        HorizontalAlignment=HorizontalAlignment.Center;
        VerticalAlignment=VerticalAlignment.Center;
    }
    protected override void OnRender(DrawingContext dc)
    {
        var pen=new Pen(Palette.Ink,stroke){LineJoin=PenLineJoin.Round};
        dc.DrawGeometry(null,pen,glyphs);
        dc.DrawGeometry(Brushes.White,null,glyphs);
    }
}

sealed class Horizon : FrameworkElement
{
    protected override void OnRender(DrawingContext dc)
    {
        double w=ActualWidth,h=ActualHeight;
        var sky=new LinearGradientBrush { StartPoint=new(.5,0),EndPoint=new(.5,1) };
        foreach(var (position,hex) in new[]{(0.0,"#0D1534"),(.31,"#303966"),(.62,"#875470"),(.76,"#E6956D"),(1.0,"#2E2340")})
            sky.GradientStops.Add(new GradientStop((Color)ColorConverter.ConvertFromString(hex),position));
        dc.DrawRectangle(sky,null,new Rect(0,0,w,h));
        var random=new Random(471);
        for(int i=0;i<230;i++){
            double x=random.NextDouble()*w,y=random.NextDouble()*h*.58,r=.35+random.NextDouble()*.9;
            dc.DrawEllipse(new SolidColorBrush(Color.FromArgb((byte)random.Next(65,240),255,249,230)),null,new Point(x,y),r,r);
        }
        for(int j=0;j<3;j++){
            var ridge=new StreamGeometry();
            using(var g=ridge.Open()){
                g.BeginFigure(new Point(0,h),true,true);
                for(int i=0;i<=180;i++){
                    double y=.73+j*.08+.044*Math.Sin(i*.12+j*13)+.018*Math.Cos(i*.34)+random.NextDouble()*.014;
                    g.LineTo(new Point(w*i/180,y*h),true,false);
                }
                g.LineTo(new Point(w,h),true,false);
            }
            dc.DrawGeometry(Palette.Colour(new[]{"#614262","#322B4C","#161A34"}[j]),null,ridge);
        }
    }
}

sealed class DeviceArt(bool quest,bool pc) : FrameworkElement
{
    protected override void OnRender(DrawingContext dc)
    {
        var dark=Palette.Ink;
        var edge=new Pen(dark,3){LineJoin=PenLineJoin.Round,StartLineCap=PenLineCap.Round,EndLineCap=PenLineCap.Round};
        var white=new LinearGradientBrush(Colors.White,Color.FromRgb(162,187,226),90);
        void Shape(string data,Brush fill) => dc.DrawGeometry(fill,edge,Geometry.Parse(data));
        void Monitor(){
            Shape("M43 56 H57 L59 68 L69 71 V75 H31 V71 L41 68 Z",white);
            dc.DrawRoundedRectangle(white,edge,new(3,6,94,54),5,5);
            dc.DrawRectangle(new LinearGradientBrush(Color.FromRgb(64,145,230),Color.FromRgb(31,45,108),50),edge,new(10,13,80,39));
            dc.DrawGeometry(Palette.Colour("#9AD4FC"),null,Geometry.Parse("M12 46 L31 27 46 42 60 31 87 50 12 50Z"));
            dc.DrawGeometry(Palette.Colour("#42579C"),null,Geometry.Parse("M12 50 L33 38 49 47 68 34 88 47 88 50Z"));
            dc.DrawEllipse(Brushes.LemonChiffon,null,new(73,23),4,4);
        }
        void Headset(){
            Shape("M11 41 C8 1 92 1 89 41 H78 C75 12 25 12 22 41Z",white);
            Shape("M43 12 Q50 6 57 12 L59 32 H41Z",white);
            Shape("M7 34 Q50 25 93 34 L96 52 Q91 65 72 65 H28 Q9 65 4 52Z",dark);
            Shape("M3 34 Q4 25 16 24 Q50 20 84 24 Q96 25 97 34 L97 49 Q97 62 84 62 H63 Q59 62 56 57 Q50 49 44 57 Q41 62 37 62 H16 Q3 62 3 49Z",white);
            foreach(int x in new[]{21,50,79}){
                dc.DrawRoundedRectangle(dark,null,new(x-3.5,32,7,18),3.5,3.5);
                dc.DrawEllipse(Palette.Colour("#99D9FF"),null,new(x,36),1.6,1.6);
            }
        }
        if(quest&&pc){
            dc.PushTransform(new TranslateTransform(16,0));dc.PushTransform(new ScaleTransform(.83,.83));Monitor();dc.Pop();dc.Pop();
            dc.PushTransform(new TranslateTransform(0,31));dc.PushTransform(new ScaleTransform(.69,.69));Headset();dc.Pop();dc.Pop();
        } else if(quest) Headset(); else Monitor();
    }
}
