package org.triaevum.android;
import android.app.*;
import android.os.*;
import android.content.*;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.graphics.*;
import android.graphics.drawable.*;
import android.view.*;
import android.widget.*;
import java.io.*;
import java.nio.*;
import java.nio.file.Files;
import java.util.*;

public final class SetupActivity extends Activity {
    private static final int FILE=41,FOLDER=42;
    private File root;
    private volatile boolean cancelled;
    private boolean busy,installed;
    private TextView detail,heading;
    private ProgressBar progress;
    private LinearLayout buttons;
    private CheckBox warm;
    private Typeface regular,bold;
    private final Bitmap[] stone=new Bitmap[7];
    private int dp(float v){return (int)(getResources().getDisplayMetrics().density*v+.5f);}
    private void material() throws IOException{
        // aapt2 inflates .gz assets and strips the suffix during packaging.
        try(DataInputStream input=new DataInputStream(getAssets().open("stone"))){
            for(int i=0;i<stone.length;i++){
                int h=i<4?160:512;
                ByteBuffer b=ByteBuffer.allocate(512*h*4);
                input.readFully(b.array());
                int[] pixels=new int[512*h];
                b.order(ByteOrder.LITTLE_ENDIAN).asIntBuffer().get(pixels);
                stone[i]=Bitmap.createBitmap(pixels,512,h,Bitmap.Config.ARGB_8888);
            }
        }
    }
    private Drawable marble(int k){
        return new Drawable(){
            final Paint paint=new Paint(Paint.ANTI_ALIAS_FLAG|Paint.FILTER_BITMAP_FLAG);
            public void draw(Canvas c){
                Rect r=getBounds();Bitmap b=stone[k];
                int e=Math.min(dp(k<4?11:17),Math.min(r.height(),r.width())/3),s=k<4?44:40;
                int[] x={0,s,512-s,512},y={0,s,b.getHeight()-s,b.getHeight()};
                int[] xx={r.left,r.left+e,r.right-e,r.right},yy={r.top,r.top+e,r.bottom-e,r.bottom};
                for(int a=0;a<3;a++)for(int j=0;j<3;j++)
                    c.drawBitmap(b,new Rect(x[a],y[j],x[a+1],y[j+1]),new Rect(xx[a],yy[j],xx[a+1],yy[j+1]),paint);
            }
            public void setAlpha(int a){paint.setAlpha(a);}
            public void setColorFilter(ColorFilter f){paint.setColorFilter(f);}
            public int getOpacity(){return PixelFormat.TRANSLUCENT;}
        };
    }
    private TextView label(String s,int size,boolean strong){
        TextView t=new TextView(this);
        t.setText(s);t.setTypeface(strong?bold:regular);t.setTextSize(size);
        t.setTextColor(0xfffff7dc);t.setGravity(Gravity.CENTER);t.setShadowLayer(3,1,2,0xff030820);
        return t;
    }
    private void action(String text,int kind,Runnable run){
        Button b=new Button(this);b.setAllCaps(false);b.setText(text);b.setTextSize(19);b.setTypeface(bold);
        b.setTextColor(Color.WHITE);b.setShadowLayer(3,1,2,0xff080d23);
        b.setBackground(new RippleDrawable(android.content.res.ColorStateList.valueOf(0x55fff1ad),marble(kind),null));
        b.setPadding(dp(14),0,dp(14),0);b.setOnClickListener(v->run.run());
        b.setOnFocusChangeListener((v,f)->{v.setScaleX(f?1.035f:1);v.setScaleY(f?1.035f:1);});
        LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(0,dp(58),1);
        lp.setMargins(dp(5),0,dp(5),0);buttons.addView(b,lp);
    }
    @Override public void onCreate(Bundle saved){
        super.onCreate(saved);
        try{
            root=Standalone.root(this);
            regular=Typeface.createFromAsset(getAssets(),"Regular.ttf");bold=Typeface.createFromAsset(getAssets(),"Bold.ttf");
            material();
            FrameLayout outer=new FrameLayout(this);
            outer.setBackground(new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,new int[]{0xff02071c,0xff142653,0xff040717}));
            ScrollView sc=new ScrollView(this);sc.setFillViewport(true);
            LinearLayout box=new LinearLayout(this);box.setOrientation(LinearLayout.VERTICAL);box.setGravity(Gravity.CENTER);
            box.setPadding(dp(22),dp(18),dp(22),dp(18));
            LinearLayout panel=new LinearLayout(this);panel.setOrientation(LinearLayout.VERTICAL);
            panel.setBackground(marble(6));panel.setPadding(dp(28),dp(22),dp(28),dp(26));
            TextView brand=label("OcarinaQuest",35,true);
            panel.addView(brand);
            TextView sub=label("S T A N D A L O N E    •    Q U E S T",13,true);sub.setTextColor(0xffffd885);
            panel.addView(sub);
            heading=label("",23,true);heading.setPadding(0,dp(21),0,dp(4));panel.addView(heading);
            detail=label("",17,false);detail.setMinLines(2);detail.setPadding(dp(8),0,dp(8),dp(8));panel.addView(detail);
            progress=new ProgressBar(this,null,android.R.attr.progressBarStyleHorizontal);
            progress.setProgressTintList(android.content.res.ColorStateList.valueOf(0xffffd476));panel.addView(progress,-1,dp(16));
            buttons=new LinearLayout(this);buttons.setGravity(Gravity.CENTER);buttons.setPadding(0,dp(9),0,0);
            panel.addView(buttons,-1,-2);
            warm=new CheckBox(this);
            warm.setText("Prepare shaders before play  •  Recommended for smoother play");
            warm.setTypeface(regular);warm.setTextSize(15);warm.setTextColor(0xffffe6b6);
            warm.setButtonTintList(android.content.res.ColorStateList.valueOf(0xffffd476));
            warm.setChecked(getPreferences(MODE_PRIVATE).getBoolean("warm",true));
            warm.setOnCheckedChangeListener((v,on)->getPreferences(MODE_PRIVATE).edit().putBoolean("warm",on).apply());
            warm.setPadding(dp(5),0,0,0);warm.setVisibility(View.GONE);
            LinearLayout.LayoutParams option=new LinearLayout.LayoutParams(-2,-2);
            option.gravity=Gravity.CENTER_HORIZONTAL;option.topMargin=dp(10);panel.addView(warm,option);
            box.addView(panel,-1,-2);sc.addView(box);
            outer.addView(sc,new FrameLayout.LayoutParams(Math.min(dp(740),getResources().getDisplayMetrics().widthPixels),-1,Gravity.CENTER));
            setContentView(outer);
            if(!Standalone.reserve(this)){
                heading.setText("Game already running");detail.setText("Return to the game or close it before changing files.");
                progress.setVisibility(View.GONE);
                action("Close launcher",0,this::finish);
                return;
            }
            try{Standalone.recover(root);}finally{Standalone.release();}
            showHome(null);
        }catch(Exception e){
            android.util.Log.e("QuestSetup","Layout failed",e);
            TextView v=new TextView(this);v.setText("Setup could not start. "+message(e));v.setGravity(Gravity.CENTER);setContentView(v);
        }
    }
    private static String message(Exception e){
        if(e instanceof EOFException)return "The chosen file ended early. Check your copy and try again.";
        if(e instanceof InterruptedIOException)return "Cancelled. Your existing files are unchanged.";
        if(e instanceof SecurityException)return "Access was denied. Choose the file again in the Quest file picker.";
        return e.getMessage()==null?"Check available storage and try again.":e.getMessage();
    }
    private void showHome(String msg){
        installed=Standalone.ready(root);
        busy=false;getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        progress.setVisibility(View.GONE);buttons.removeAllViews();
        warm.setVisibility(installed && Standalone.SIZE>0?View.VISIBLE:View.GONE);
        heading.setText(installed?"Ready to play":"Set up your game");
        detail.setText(msg!=null?msg:installed?"European edition   •   Touch controllers\nGame saves and settings stay in this standalone app.":
            "Choose your own decrypted European .3ds or .cci file, or the folder containing code.bin, exheader.bin and romfs.bin.");
        if(installed && msg==null && Standalone.SIZE==0)
            detail.setText("Shaders are cached on this headset as you play. Some effects may pause briefly the first time.");
        if(installed){
            action("Play in VR",2,this::play);
            action("Verify files",0,()->start(null,0));
            action("Replace",4,()->{buttons.removeAllViews();select();});
        }else select();
    }
    private void select(){
        warm.setVisibility(View.GONE);
        heading.setText(installed?"Replace game files":"Set up your game");
        if(installed)detail.setText("Choose a fresh European copy. Your saves and settings will be kept.");
        action("Choose file",0,()->pick(FILE));action("Choose folder",4,()->pick(FOLDER));
        if(installed)action("Back",1,()->showHome(null));
    }
    private void pick(int mode){
        Intent i=new Intent(mode==FILE?Intent.ACTION_OPEN_DOCUMENT:Intent.ACTION_OPEN_DOCUMENT_TREE);
        if(mode==FILE)i.addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
        try{startActivityForResult(i,mode);}catch(ActivityNotFoundException e){showHome("The Quest file picker is unavailable.");}
    }
    @Override protected void onActivityResult(int request,int result,Intent data){
        super.onActivityResult(request,result,data);
        if(result==RESULT_OK && data!=null && data.getData()!=null && (request==FILE||request==FOLDER))
            start(data.getData(),request);
        else showHome(null);
    }
    private InputStream open(Uri u)throws IOException{
        if(u==null)throw new IOException("Select the folder containing code.bin, exheader.bin and romfs.bin.");
        InputStream in=getContentResolver().openInputStream(u);
        if(in==null)throw new IOException("Cannot open that file.");
        return in;
    }
    private Cartridge.Folder folder(Uri u)throws IOException{
        Map<String,Uri> files=new HashMap<>();
        Uri list=DocumentsContract.buildChildDocumentsUriUsingTree(u,DocumentsContract.getTreeDocumentId(u));
        String[] names={DocumentsContract.Document.COLUMN_DISPLAY_NAME,DocumentsContract.Document.COLUMN_DOCUMENT_ID};
        try(Cursor c=getContentResolver().query(list,names,null,null,null)){
            if(c==null)throw new IOException("Could not read the selected folder.");
            while(c.moveToNext())files.put(c.getString(0),DocumentsContract.buildDocumentUriUsingTree(u,c.getString(1)));
        }
        return n->open(files.get(n));
    }
    private void update(String text,int percent)throws IOException{
        if(cancelled)throw new InterruptedIOException();
        runOnUiThread(()->{detail.setText(text+"   "+percent+"%");progress.setProgress(percent);});
    }
    private void start(Uri u,int mode){
        if(busy)return;
        long began=android.os.SystemClock.elapsedRealtime();
        warm.setVisibility(View.GONE);
        busy=true;cancelled=false;getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        buttons.removeAllViews();action("Cancel",1,()->cancelled=true);
        heading.setText(mode==0?"Checking game files":"Preparing your game");
        detail.setText("Checking the game program…");progress.setProgress(0);progress.setVisibility(View.VISIBLE);
        new Thread(()->{
            File tmp=new File(root,"game.incoming");
            boolean reserved=false;
            try{
                reserved=Standalone.reserve(this);
                Cartridge.require(reserved,"Close the game before changing files.");
                String hash;
                if(mode==0){
                    File current=new File(root,"game");
                    try{hash=Cartridge.verify(current,this::update);}
                    catch(InterruptedIOException e){throw e;}
                    catch(IOException e){
                        Files.deleteIfExists(new File(current,"process-manifest.json").toPath());
                        throw e;
                    }
                    Standalone.manifest(this,current,hash);
                }else{
                    int need=(Standalone.SIZE==0 || Standalone.cached(root))?800:1650;
                    Cartridge.require(root.getUsableSpace()>need*1024L*1024,"Free at least "+need+" MB and try again.");
                    Cartridge.require(tmp.mkdir(),"Could not create a temporary game folder.");
                    if(mode==FOLDER)hash=Cartridge.folder(folder(u),tmp,this::update);
                    else try(InputStream in=open(u)){hash=Cartridge.image(in,tmp,this::update);}
                    Standalone.manifest(this,tmp,hash);
                }
                update("Preparing launcher resources",100);
                Standalone.resources(this,root,mode==0 ? new File(root,"game") : tmp,this::update,mode==0);
                if(cancelled)throw new InterruptedIOException();
                if(mode!=0)Standalone.commit(root);
                android.util.Log.i("QuestSetup","Completed mode="+mode+" elapsedMs="+(android.os.SystemClock.elapsedRealtime()-began));
                runOnUiThread(()->showHome("All three game files verified.\nSelect Play in VR to begin."));
            }catch(Exception e){
                android.util.Log.e("QuestSetup","Setup failed",e);
                if(reserved)try{Standalone.clean(tmp);}catch(IOException ignored){}
                runOnUiThread(()->showHome(message(e)));
            }finally{if(reserved)Standalone.release();}
        },"Setup").start();
    }
    private void play(){
        if(busy)return;
        android.util.Log.i("QuestSetup","Play selected");
        warm.setVisibility(View.GONE);
        busy=true;cancelled=false;buttons.removeAllViews();detail.setText("Starting VR…");
        new Thread(()->{
            try{
                Cartridge.require(Standalone.reserve(this),"The game is already running.");
                try{
                    Cartridge.checkedCode(new File(root,"game"));
                    Standalone.resources(this,root,new File(root,"game"),this::update,false);
                }finally{Standalone.release();}
                runOnUiThread(()->{
                    Intent i=new Intent(this,TriAevumVrActivity.class);
                    i.putExtra("warm",Standalone.SIZE>0 && warm.isChecked());
                    i.setAction(Intent.ACTION_MAIN);i.addCategory("com.oculus.intent.category.VR");
                    startActivity(i);finish();
                });
            }catch(Exception e){runOnUiThread(()->showHome(message(e)));}
        },"Play").start();
    }
    @Override public void onBackPressed(){if(busy){cancelled=true;return;}super.onBackPressed();}
}
