package org.triaevum.android;

import android.content.Context;
import android.content.res.AssetManager;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.nio.channels.FileLock;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import org.json.JSONObject;

final class Standalone {
    private static RandomAccessFile session;
    private static FileLock held;
    static synchronized boolean reserve(Context c)throws IOException{
        if(held!=null)return false;
        session=new RandomAccessFile(new File(c.getFilesDir(),"runtime.lock"),"rw");
        held=session.getChannel().tryLock();
        if(held!=null)return true;
        session.close();session=null;
        return false;
    }
    static synchronized void release(){
        if(session!=null)try{session.close();}catch(IOException ignored){}
        session=null;held=null;
    }
    private static native boolean prepare(byte[] bytes);
    /** The game's code: compiled on this headset, or the translating library when that could not be made. */
    static String titleLibrary(Context c){
        return TitleBuild.ready(c)?TitleBuild.library(c).getAbsolutePath():
            new File(c.getApplicationInfo().nativeLibraryDir,"libtriaevum_title_aot.so").getAbsolutePath();
    }
    static void initialize(android.app.Activity c){
        boolean compiled=TitleBuild.ready(c);
        if(!compiled)System.loadLibrary("triaevum_title_aot");
        try{
            boolean warm=c.getIntent().getBooleanExtra("warm",true);
            android.system.Os.setenv("TRIAEVUM_PIPELINE_WARM",warm?"1":"0",true);
            if (Boolean.parseBoolean("@CAPTURE_ENABLED@")) android.system.Os.setenv("OQ_SHADER_CAPTURE",new File(root(c),"data/shader-capture").getAbsolutePath(),true);
            android.util.Log.i("QuestSetup","Prepare pipelines before play = "+warm);
            Cartridge.require(reserve(c),"The launcher is still preparing files.");
            android.util.Log.i("QuestSetup","Game code compiled on this headset = "+compiled);
            byte[] code=Cartridge.checkedCode(new File(root(c),"game"));
            if(!compiled && !prepare(code))
                throw new IOException("The translation module could not prepare this game.");
        }catch(IOException|android.system.ErrnoException e){throw new IllegalStateException(e);}
    }
    static File root(Context c)throws IOException{
        File f=c.getExternalFilesDir(null);
        if(f==null)throw new IOException("Quest storage is unavailable.");
        return f;
    }
    static boolean ready(File root){
        File game=new File(root,"game");
        return new File(game,"process-manifest.json").isFile() && new File(game,"code.bin").length()==Cartridge.CODE_SIZE &&
            new File(game,"romfs.bin").length()==Cartridge.FS_SIZE && new File(game,"exheader.bin").length()==2048;
    }
    private static void copyAssets(AssetManager assets,String path,File dest)throws IOException{
        String[] names=assets.list(path);
        if(names==null)throw new IOException("Required launcher resources are unavailable.");
        if(names.length>0){
            if(!dest.isDirectory() && !dest.mkdirs())throw new IOException("Could not create a setup folder.");
            for(String name:names)copyAssets(assets,path+"/"+name,new File(dest,name));
        }else{
            if(dest.isFile() && path.startsWith("setup/data/config/"))return;
            try(InputStream in=assets.open(path)){
                File temp=new File(dest.getPath()+".part");
                Files.copy(in,temp.toPath(),StandardCopyOption.REPLACE_EXISTING);
                Files.move(temp.toPath(),dest.toPath(),StandardCopyOption.ATOMIC_MOVE,StandardCopyOption.REPLACE_EXISTING);
            }
        }
    }
    static final String SEED="@SEED_SHA256@";
    static final long SIZE=Long.parseLong("@SEED_LENGTH@");
    static boolean cached(File root){
        return new File(root,"data/shaders/portable.o3ps").length()==SIZE &&
            new File(root,"data/shaders/"+SEED+".ready").isFile();
    }
    // Only seed a fresh cache. Never replace a cache the player has grown.
    // The renderer validates driver identity, pipeline UUID, ABI and checksums on load.
    static void installCache(Context c,File root,Cartridge.Progress progress)throws IOException{
        File dest=new File(root,"data/cache/@CACHE_DIR@");
        if(dest.isDirectory())return;
        final long expected=Long.parseLong("@CACHE_LENGTH@");
        Cartridge.require(root.getUsableSpace()>2*expected+64000000,"Free 600 MB for the Quest graphics cache.");
        File tmp=new File(root,"data/cache/@CACHE_DIR@.incoming"),packed=new File(root,"data/cache/@CACHE_DIR@.part");
        if(!new File(tmp,"spirv-v2").isDirectory() && !new File(tmp,"spirv-v2").mkdirs())
            throw new IOException("Cannot prepare the graphics cache.");
        long total=0;
        int count=0;
        byte[] buf=new byte[262144];
        progress.update("Installing Quest shaders",0);
        try{
            Packed.unpack(c,"quest.seed",packed,"@CACHE_SHA256@");
            try(ZipInputStream zip=new ZipInputStream(new BufferedInputStream(new FileInputStream(packed),262144))){
                for(ZipEntry e;(e=zip.getNextEntry())!=null;){
                    String name=e.getName();
                    Cartridge.require(name.equals("pipeline_cache.bin") || name.equals("nri_pipeline_cache.bin") ||
                        name.equals("vr-motion-pipelines.bin") || name.matches("spirv-v2/[0-9a-f]{1,16}_[0-9a-f]{1,16}[.]spvc"),
                        "Unknown renderer file.");
                    try(OutputStream out=new BufferedOutputStream(new FileOutputStream(new File(tmp,name)),65536)){
                        for(int n;(n=zip.read(buf))!=-1;){
                            total+=n;
                            Cartridge.require(total<=expected,"Invalid cache size.");
                            out.write(buf,0,n);
                        }
                    }
                    if((++count%32)==0 || count<4)progress.update("Installing Quest shaders",(int)Math.min(99,total*100/expected));
                }
            }
        }finally{Files.deleteIfExists(packed.toPath());}
        Cartridge.require(count==@CACHE_COUNT@ && total==expected,"The graphics cache is incomplete.");
        Files.move(tmp.toPath(),dest.toPath(),StandardCopyOption.ATOMIC_MOVE);
        android.util.Log.i("QuestSetup","Installed "+count+" renderer files, "+total+" bytes");
    }
    // The game's own library travels packed and is restored to the app's internal folder, once for each version.
    private static final String LIBRARY="@LIBRARY_SHA256@";
    static File library(Context c){
        return LIBRARY.length()==64?new File(c.getFilesDir(),"library/"+LIBRARY.substring(0,16)+"/libTriAevum.so"):
            new File(c.getApplicationInfo().nativeLibraryDir,"libTriAevum.so");
    }
    private static void installLibrary(Context c,Cartridge.Progress progress)throws IOException{
        File dest=library(c),dir=dest.getParentFile(),tmp=new File(dir,"library.part");
        if(dest.isFile())return;
        Cartridge.require(c.getFilesDir().getUsableSpace()>300000000,"Free 300 MB and try again.");
        progress.update("Preparing the game engine",10);
        TitleBuild.remove(dir.getParentFile());
        if(!dir.mkdirs())throw new IOException("Could not create a setup folder.");
        Packed.unpack(c,"library.seed",tmp,LIBRARY);
        if(!tmp.setReadOnly())throw new IOException("Could not prepare the game engine.");
        Files.move(tmp.toPath(),dest.toPath(),StandardCopyOption.ATOMIC_MOVE);
    }
    static void resources(Context c,File root,File game,Cartridge.Progress progress,boolean verify)throws IOException{
        installLibrary(c,progress);
        if (Boolean.parseBoolean("@VR_SCENES@"))
            VrScenes.install(c.getAssets()::open, root, game, progress);
        copyAssets(c.getAssets(),"setup",root);
        if (SIZE == 0) return;
        installCache(c,root,progress);
        File dir=new File(root,"data/shaders");
        File dest=new File(dir,"portable.o3ps"),tmp=new File(dir,"seed.part");
        if(cached(root)){
            if(!verify)return;
            try(InputStream in=new FileInputStream(dest)){
                java.security.MessageDigest md=Cartridge.digest();
                byte[] buf=new byte[524288];
                for(int n;(n=in.read(buf))!=-1;)md.update(buf,0,n);
                if(Cartridge.hex(md.digest()).equals(SEED))return;
            }
        }
        Cartridge.require(root.getUsableSpace()>SIZE+64000000,"Free 620 MB to prepare graphics and try again.");
        progress.update("Preparing VR graphics",10);
        try{
            Packed.unpack(c,"renderer.seed",tmp,SEED);
            Files.move(tmp.toPath(),dest.toPath(),StandardCopyOption.ATOMIC_MOVE,StandardCopyOption.REPLACE_EXISTING);
            Cartridge.save(dir,SEED+".ready",new byte[]{1});
        }finally{Files.deleteIfExists(tmp.toPath());}
    }
    static void manifest(Context c,File dir,String header)throws Exception{
        try(InputStream in=c.getAssets().open("process.json"); ByteArrayOutputStream bytes=new ByteArrayOutputStream()){
            byte[] b=new byte[8192];
            int n;
            while((n=in.read(b))!=-1)bytes.write(b,0,n);
            JSONObject obj=new JSONObject(bytes.toString("UTF-8"));
            obj.getJSONObject("source").put("exheader_sha256",header);
            Cartridge.save(dir,"process.tmp",obj.toString().getBytes(StandardCharsets.UTF_8));
            Files.move(new File(dir,"process.tmp").toPath(),new File(dir,"process-manifest.json").toPath(),
                StandardCopyOption.ATOMIC_MOVE,StandardCopyOption.REPLACE_EXISTING);
        }
    }
    static void clean(File dir)throws IOException{
        if(!dir.exists())return;
        for(String n:new String[]{"code.bin","exheader.bin","romfs.bin","process-manifest.json","process.tmp"})
            Files.deleteIfExists(new File(dir,n).toPath());
        Files.deleteIfExists(dir.toPath());
    }
    static void recover(File root)throws IOException{
        File live=new File(root,"game"),prior=new File(root,"game.previous");
        if(!live.exists() && prior.isDirectory())Files.move(prior.toPath(),live.toPath(),StandardCopyOption.ATOMIC_MOVE);
        if(ready(root))clean(prior);
        clean(new File(root,"game.incoming"));
    }
    static void commit(File root)throws IOException{
        File live=new File(root,"game"),prior=new File(root,"game.previous"),fresh=new File(root,"game.incoming");
        if(live.exists())Files.move(live.toPath(),prior.toPath(),StandardCopyOption.ATOMIC_MOVE);
        try{Files.move(fresh.toPath(),live.toPath(),StandardCopyOption.ATOMIC_MOVE);}
        catch(IOException e){recover(root);throw e;}
        clean(prior);
    }
}
