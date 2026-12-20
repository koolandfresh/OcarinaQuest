package org.ocarinaquest.lab.timing106;
import android.app.*;
import android.content.*;
import android.os.*;
import android.net.Uri;
import android.view.*;
import android.widget.*;
import java.io.*;
import java.lang.reflect.*;

public class Run extends Instrumentation {
    long base;
    Bundle record=new Bundle();
    long now(){return SystemClock.elapsedRealtime();}
    void mark(String key){
        if(record.containsKey(key))return;
        long dt=now()-base;
        record.putLong(key,dt);
        android.util.Log.i("Fresh106",key+"="+dt+"ms");
    }
    static TextView find(View v,String name){
        if(v instanceof TextView && ((TextView)v).getText().toString().equals(name))return (TextView)v;
        if(v instanceof ViewGroup){
            ViewGroup g=(ViewGroup)v;
            for(int i=0;i<g.getChildCount();i++){TextView t=find(g.getChildAt(i),name);if(t!=null)return t;}
        }
        return null;
    }
    public void onCreate(Bundle b){super.onCreate(b);start();}
    public void onStart(){
        try{
            Context ctx=getTargetContext();
            if(!ctx.getPackageName().equals("org.ocarinaquest.fresh106"))throw new IOException("wrong target");
            File dir=ctx.getExternalFilesDir(null),source=new File(dir,"probe.3ds");
            if(source.length()!=487512576L)throw new IOException("input missing");
            File[] initial=dir.listFiles();
            if(initial==null||initial.length!=1)throw new IOException("nonempty before launch");
            Activity a=startActivitySync(new Intent().setClassName(ctx,"org.triaevum.android.SetupActivity").addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            View root=a.getWindow().getDecorView();
            Thread.sleep(800);
            if(new File(dir,"game").exists()||new File(dir,"data").exists()||find(root,"Choose file")==null)
                throw new IOException("not first launch");
            Method m=a.getClass().getDeclaredMethod("onActivityResult",int.class,int.class,Intent.class);
            m.setAccessible(true);
            Intent data=new Intent().setData(Uri.fromFile(source));
            runOnMainSync(()->{try{base=now();m.invoke(a,41,Activity.RESULT_OK,data);}
                catch(Exception e){throw new RuntimeException(e);}});
            File[] milestones={new File(dir,"game.incoming/process-manifest.json"),new File(dir,"data/cache/quest-106"),new File(dir,"data/shaders/portable.o3ps")};
            String[] names={"gameVerified","cacheInstalled","packInstalled"};
            while(now()-base<120000){
                for(int i=0;i<3;i++)if(milestones[i].exists())mark(names[i]);
                runOnMainSync(()->{
                    TextView launch=find(root,"Play in VR");
                    if(launch!=null&&find(root,"All three game files verified.\nSelect Play in VR to begin.")!=null){
                        mark("playPressed");
                        launch.performClick();
                    }
                });
                if(record.containsKey("playPressed"))break;
                Thread.sleep(30);
            }
            if(!record.containsKey("playPressed"))throw new IOException("setup timeout");
            File log=new File(dir,"data/logs/native-stderr.log");
            while(!log.exists()&&now()-base<160000)Thread.sleep(50);
            try(BufferedReader br=new BufferedReader(new FileReader(log))){
                while(now()-base<240000){
                    if(record.containsKey("titleConfirmed")&&now()-base>record.getLong("titleConfirmed")+16000)break;
                    String s=br.readLine();
                    if(s==null){Thread.sleep(50);continue;}
                    if(s.contains("first picture on the headset"))mark("firstPicture");
                    if(s.contains("PREPARATION_PHASE now shaders"))mark("shaderStart");
                    if(s.contains("PREPARATION_PHASE now done"))mark("shaderDone");
                    if(record.containsKey("shaderDone")&&s.contains("play time: game kind 3 mode 1 "))mark("titleState");
                    if(record.containsKey("shaderDone")&&s.contains("scene 107, rooms"))mark("titleConfirmed");
                    if(s.contains("play time: game kind 5 mode 2 "))mark("fileSelect");
                    if(s.contains("play time: game kind 3 mode 0 "))mark("gameplay");
                }
            }
            if(!record.containsKey("titleState")||!record.containsKey("titleConfirmed"))
                throw new IOException("Missing title state or scene confirmation");
            record.putString("result","PASS");finish(-1,record);
        }catch(Throwable e){record.putString("result",e.toString());finish(0,record);}
    }
}
