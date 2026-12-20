package org.ocarinaquest.lab.setup;
import android.app.*;
import android.content.*;
import android.os.Bundle;
import android.net.Uri;
import android.view.*;
import android.widget.*;
import java.io.*;
import java.lang.reflect.*;
public class Run extends Instrumentation {
    String mode;
    void capture(View v,String file){
        runOnMainSync(()->{
            try(FileOutputStream f=new FileOutputStream(new File(getTargetContext().getExternalFilesDir(null),file))){
                android.graphics.Bitmap b=android.graphics.Bitmap.createBitmap(v.getWidth(),v.getHeight(),android.graphics.Bitmap.Config.ARGB_8888);
                v.draw(new android.graphics.Canvas(b)); b.compress(android.graphics.Bitmap.CompressFormat.PNG,100,f);
            }catch(Exception e){android.util.Log.e("QuestSetup","Test capture failed",e);}
        });
    }
    public void onCreate(Bundle b){super.onCreate(b);mode=b.getString("mode","play"); start();}
    static TextView find(View v,String name){
        if(v instanceof TextView && ((TextView)v).getText().toString().equals(name))return (TextView)v;
        if(v instanceof ViewGroup){
            ViewGroup g=(ViewGroup)v;
            for(int i=0;i<g.getChildCount();i++){TextView t=find(g.getChildAt(i),name);if(t!=null)return t;}
        }
        return null;
    }
    public void onStart(){
        Bundle b=new Bundle();
        try{
            Context ctx=getTargetContext();
            // On upgrade the installed portable pack may be current. Exercise
            // the APK's first-install decoder anyway without touching saves or caches.
            if(mode.equals("shaders")){
                ClassLoader loader=ctx.getClassLoader();
                Constructor<?> open=loader.loadClass("org.triaevum.android.ShaderStream")
                    .getDeclaredConstructor(InputStream.class);
                open.setAccessible(true);
                Class<?> launcher=loader.loadClass("org.triaevum.android.Standalone");
                Field seed=launcher.getDeclaredField("SEED"), size=launcher.getDeclaredField("SIZE");
                seed.setAccessible(true); size.setAccessible(true);
                java.security.MessageDigest md=java.security.MessageDigest.getInstance("SHA-256");
                long total=0, start=android.os.SystemClock.elapsedRealtime();
                try(InputStream in=(InputStream)open.newInstance(ctx.getAssets().open("renderer.seed"))){
                    byte[] data=new byte[524288];
                    for(int n;(n=in.read(data))!=-1;){total+=n;md.update(data,0,n);}
                }
                String hex=String.format("%064x",new java.math.BigInteger(1,md.digest()));
                if(total!=size.getLong(null)||!hex.equals(seed.get(null)))throw new IOException("Shader mismatch");
                b.putLong("decodeAndHashMs",android.os.SystemClock.elapsedRealtime()-start);
                b.putString("portable",hex);
                b.putString("result","PASS shaders");
                finish(-1,b);
                return;
            }
            Activity a=startActivitySync(new Intent().setClassName(ctx,"org.triaevum.android.SetupActivity").addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            View root=a.getWindow().getDecorView();
            Thread.sleep(800);
            if(mode.equals("import")){
                capture(root,"setup.png");
                File source=new File(ctx.getExternalFilesDir(null),"probe.3ds");
                if(!source.isFile())throw new IOException("No private probe input");
                Method m=a.getClass().getDeclaredMethod("onActivityResult",int.class,int.class,Intent.class);
                m.setAccessible(true);
                runOnMainSync(()->{try{m.invoke(a,41,Activity.RESULT_OK,new Intent().setData(Uri.fromFile(source)));}
                    catch(Exception e){throw new RuntimeException(e);}});
            }
            if(mode.equals("verify"))runOnMainSync(()->find(root,"Verify files").performClick());
            for(int i=0;i<120;i++){
                boolean[] done={false};
                runOnMainSync(()->done[0]=find(root,"Play in VR")!=null);
                if(done[0])break;
                Thread.sleep(500);
            }
            if(find(root,"Play in VR")==null)throw new IOException("No launch option");
            boolean playing=mode.equals("play")||mode.equals("warm");
            if(!playing && find(root,"All three game files verified.\nSelect Play in VR to begin.")==null)throw new IOException("Import or verification failed");
            capture(root,"ready.png");
            if(playing){
                File log=new File(ctx.getExternalFilesDir(null),"data/logs/native-stderr.log");
                long start=System.currentTimeMillis();
                runOnMainSync(()->find(root,"Play in VR").performClick());
                if(mode.equals("warm")){
                    boolean ready=false;
                    for(int i=0;i<950&&!ready;i++){
                        Thread.sleep(2000);
                        if(log.lastModified()<start)continue;
                        boolean done=false;
                        try(BufferedReader lines=new BufferedReader(new FileReader(log))){
                            for(String s;(s=lines.readLine())!=null;){
                                if(s.contains("TRIAEVUM_PREPARATION_PHASE now done"))done=true;
                                if(done&&s.contains("scene 107, rooms")){ready=true;break;}
                            }
                        }
                    }
                    if(!ready)throw new IOException("No rendered title after preparation");
                    b.putLong("titleMs",System.currentTimeMillis()-start);
                    Thread.sleep(30000);
                }else Thread.sleep(120000);
            }else runOnMainSync(a::finish);
            b.putString("result","PASS "+mode);
            finish(-1,b);
        }catch(Exception e){b.putString("result",e.toString());finish(0,b);}
    }
}
