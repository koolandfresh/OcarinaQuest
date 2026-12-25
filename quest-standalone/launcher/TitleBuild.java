package org.triaevum.android;

import android.content.Context;
import android.content.Intent;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import java.io.*;
import java.util.Map;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import org.json.JSONObject;

/**
 * Compiles the game's code on the headset, from the player's own copy. The compiler and the translator come with the
 * app: assets/title.kit and the programs in its library folder. The finished library stays in the app's internal
 * folder, also across updates, until something that changes the library does.
 *
 * One build per process. The launcher's screen can be made again at any time and then shows the build already
 * running. TitleBuildService only keeps the headset working while its screen is off.
 */
final class TitleBuild {
    // Names everything that decides the library's contents: translator, tables, sources, flags and compiler.
    private static final String ID="@TITLE_ID@";
    private static final long MB=1024L*1024;
    // Share of the bar for the translation; compiling takes the rest up to the last hundredth.
    private static final int TRANSLATE=35,COMPILE=99;
    private static final Handler ui=new Handler(Looper.getMainLooper());
    private static Thread worker;
    private static Process child;
    private static boolean stopping,skipped;
    private static Runnable listener;
    private static volatile String status="",outcome;
    private static volatile int percent;
    private static long firstTime;
    private static int firstPercent;

    static File library(Context c){return new File(c.getFilesDir(),"title/"+ID+"/libtriaevum_title.so");}
    static boolean ready(Context c){return ID.length()==16 && library(c).isFile();}
    /** A build is due: this app carries the compiler, no library is there yet and none failed since the app started. */
    static synchronized boolean due(Context c){return ID.length()==16 && !skipped && !ready(c);}
    static synchronized boolean running(){return worker!=null;}
    static int percent(){return percent;}
    static String status(){return status;}
    /** Null after a finished build, otherwise why it stopped. */
    static String outcome(){return outcome;}
    static synchronized void attach(Runnable r){listener=r;}

    static synchronized void start(Context context,File root){
        if(worker!=null)return;
        Context c=context.getApplicationContext();
        stopping=false;outcome=null;percent=0;firstTime=0;status="Preparing the compiler";
        worker=new Thread(()->work(c,root),"TitleBuild");
        worker.start();
        try{c.startService(new Intent(c,TitleBuildService.class));}
        catch(RuntimeException e){android.util.Log.w("QuestSetup","The build runs without its service",e);}
    }
    /** Ends the build. Everything finished so far is kept for the next one. */
    static synchronized void stop(){
        stopping=true;
        if(child!=null)child.destroy();
    }
    private static synchronized boolean stopped(){return stopping;}
    private static synchronized void child(Process p){
        child=p;
        if(p!=null && stopping)p.destroy();
    }

    private static void work(Context c,File root){
        String message=null;
        boolean reserved=false;
        long began=SystemClock.elapsedRealtime();
        try{
            reserved=Standalone.reserve(c);
            Cartridge.require(reserved,"Close the game and try again.");
            File files=c.getFilesDir(),work=new File(files,"title-work"),kit=new File(files,"title-kit");
            Cartridge.require(files.getUsableSpace()>(work.isDirectory()?700:1700)*MB,"Free at least 1.7 GB on the headset and try again.");
            Cartridge.checkedCode(new File(root,"game"));
            unpack(c,kit);
            message=compile(c,root,kit,work);
            if(message==null){
                File[] all=new File(files,"title").listFiles();
                if(all!=null)for(File f:all)if(!f.getName().equals(ID))remove(f);
                remove(work);remove(kit);
            }
        }catch(Exception e){
            android.util.Log.e("QuestSetup","Compiling failed",e);
            message=e.getMessage()==null?e.toString():e.getMessage();
        }finally{if(reserved)Standalone.release();}
        android.util.Log.i("QuestSetup","Compiled="+(message==null)+" elapsedMs="+(SystemClock.elapsedRealtime()-began));
        synchronized(TitleBuild.class){
            if(message!=null && stopping)message="Stopped. The finished part is kept for next time.";
            else if(message!=null)skipped=true;
            outcome=message;worker=null;child=null;
        }
        ui.post(()->{
            try{c.stopService(new Intent(c,TitleBuildService.class));}catch(RuntimeException ignored){}
            changed();
        });
    }

    private static void unpack(Context c,File kit)throws Exception{
        String want=String.valueOf(c.getPackageManager().getPackageInfo(c.getPackageName(),0).lastUpdateTime);
        File mark=new File(kit,".unpacked");
        if(mark.isFile() && want.equals(new String(java.nio.file.Files.readAllBytes(mark.toPath()),"UTF-8")))return;
        remove(kit);
        byte[] buf=new byte[262144];
        String base=kit.getCanonicalPath()+File.separator;
        try(ZipInputStream zip=new ZipInputStream(new BufferedInputStream(c.getAssets().open("title.kit"),262144))){
            for(ZipEntry e;(e=zip.getNextEntry())!=null;){
                if(stopped())throw new InterruptedIOException();
                File f=new File(kit,e.getName());
                Cartridge.require(f.getCanonicalPath().startsWith(base),"The compiler package is damaged.");
                if(e.isDirectory()){f.mkdirs();continue;}
                f.getParentFile().mkdirs();
                try(OutputStream out=new FileOutputStream(f)){for(int n;(n=zip.read(buf))>0;)out.write(buf,0,n);}
            }
        }
        java.nio.file.Files.write(mark.toPath(),want.getBytes("UTF-8"));
    }

    private static String compile(Context c,File root,File kit,File work)throws Exception{
        String libs=c.getApplicationInfo().nativeLibraryDir;
        File out=library(c),game=new File(root,"game");
        out.getParentFile().mkdirs();work.mkdirs();c.getCacheDir().mkdirs();
        ProcessBuilder pb=new ProcessBuilder(libs+"/libpyexec.so","-u",new File(kit,"build/title_build.py").getPath(),
            "--kit",kit.getPath(),"--libdir",libs,"--code",new File(game,"code.bin").getPath(),
            "--exheader",new File(game,"exheader.bin").getPath(),"--work",work.getPath(),"--out",out.getPath(),
            "--jobs",String.valueOf(Math.max(2,Math.min(6,Runtime.getRuntime().availableProcessors()))));
        Map<String,String> env=pb.environment();
        env.put("PYTHONHOME",new File(kit,"python").getPath());
        env.put("PYTHONDONTWRITEBYTECODE","1");
        env.put("LD_LIBRARY_PATH",libs);
        env.put("LIBCAPSTONE_PATH",libs);
        env.put("HOME",work.getPath());
        env.put("TMPDIR",c.getCacheDir().getPath());
        pb.redirectErrorStream(true);
        Process p=pb.start();
        child(p);
        String result=null;
        try(BufferedReader in=new BufferedReader(new InputStreamReader(p.getInputStream(),"UTF-8"))){
            for(String line;(line=in.readLine())!=null;){
                android.util.Log.i("TitleBuild",line);
                if(!line.startsWith("{"))continue;
                JSONObject o=new JSONObject(line);
                if(o.has("result"))result=o.getString("result").equals("ok")?"":o.optString("message","The compiler stopped.");
                else progress(o);
            }
        }
        int code=p.waitFor();
        child(null);
        if(result==null)return "The compiler stopped early ("+code+").";
        if(!result.isEmpty())return result;
        return out.isFile()?null:"The compiled game is missing.";
    }

    private static void progress(JSONObject o){
        String step=o.optString("step");
        int now;
        if(step.equals("translate")){
            now=o.optInt("percent")*TRANSLATE/100;
            status="Reading the game's code";
        }else if(step.equals("compile")){
            int done=o.optInt("done"),total=Math.max(1,o.optInt("total"));
            now=TRANSLATE+done*(COMPILE-TRANSLATE)/total;
            status="Compiling part "+done+" of "+total;
        }else{
            now=COMPILE;
            status="Putting the game together";
        }
        long time=SystemClock.elapsedRealtime();
        if(firstTime==0){firstTime=time;firstPercent=now;}
        percent=Math.max(percent,Math.min(99,now));
        // The pace so far gives the time left once there is enough of it to judge.
        if(percent-firstPercent>=8){
            long left=(time-firstTime)*(100-percent)/(percent-firstPercent)/60000+1;
            status+="   \u2022   about "+left+(left==1?" minute left":" minutes left");
        }
        ui.post(TitleBuild::changed);
    }
    private static void changed(){
        Runnable r;
        synchronized(TitleBuild.class){r=listener;}
        if(r!=null)r.run();
    }
    static void remove(File f){
        File[] all=java.nio.file.Files.isSymbolicLink(f.toPath())?null:f.listFiles();
        if(all!=null)for(File x:all)remove(x);
        f.delete();
    }
}
