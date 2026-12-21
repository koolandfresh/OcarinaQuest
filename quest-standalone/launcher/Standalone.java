package org.triaevum.android;

import android.content.Context;
import android.content.res.AssetManager;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.nio.channels.FileLock;
import java.security.DigestInputStream;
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
    static void initialize(android.app.Activity c){
        System.loadLibrary("triaevum_title_aot");
        try{
            boolean warm=c.getIntent().getBooleanExtra("warm",true);
            android.system.Os.setenv("TRIAEVUM_PIPELINE_WARM",warm?"1":"0",true);
            if (Boolean.parseBoolean("@CAPTURE_ENABLED@")) android.system.Os.setenv("OQ_SHADER_CAPTURE",new File(root(c),"data/shader-capture").getAbsolutePath(),true);
            android.util.Log.i("QuestSetup","Prepare pipelines before play = "+warm);
            Cartridge.require(reserve(c),"The launcher is still preparing files.");
            if(!prepare(Cartridge.checkedCode(new File(root(c),"game"))))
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
        Cartridge.require(root.getUsableSpace()>expected+64000000,"Free more space for the Quest graphics cache.");
        File tmp=new File(root,"data/cache/@CACHE_DIR@.incoming");
        if(!new File(tmp,"spirv-v2").isDirectory() && !new File(tmp,"spirv-v2").mkdirs())
            throw new IOException("Cannot prepare the graphics cache.");
        long total=0;
        int count=0;
        byte[] buf=new byte[262144];
        java.security.MessageDigest md=Cartridge.digest();
        try(DigestInputStream raw=new DigestInputStream(new BufferedInputStream(
                    new ShaderStream(c.getAssets().open("quest.seed")),262144),md);
            ZipInputStream zip=new ZipInputStream(raw)){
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
            // ZipInputStream stops at the central directory. Hash the rest and
            // force the decoder to verify that the frame ended cleanly.
            while(raw.read(buf)!=-1){}
        }
        Cartridge.require(count==@CACHE_COUNT@ && total==expected &&
                Cartridge.hex(md.digest()).equals("@CACHE_SHA256@"),"The graphics cache is incomplete.");
        Files.move(tmp.toPath(),dest.toPath(),StandardCopyOption.ATOMIC_MOVE);
        android.util.Log.i("QuestSetup","Installed "+count+" renderer files, "+total+" bytes");
    }
    static void resources(Context c,File root,File game,Cartridge.Progress progress,boolean verify)throws IOException{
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
        java.security.MessageDigest md=Cartridge.digest();
        try{
            try(InputStream in=new ShaderStream(c.getAssets().open("renderer.seed"));
                FileOutputStream out=new FileOutputStream(tmp)){
                byte[] data=new byte[524288];
                long sum=0;
                int last=-1;
                for(int n;(n=in.read(data))!=-1;){
                    sum+=n;
                    Cartridge.require(sum<=SIZE,"Invalid graphics package.");
                    md.update(data,0,n);out.write(data,0,n);
                    int percent=(int)(sum*100/SIZE);
                    if(percent!=last)progress.update("Preparing VR graphics",last=percent);
                }
                out.getFD().sync();
                Cartridge.require(sum==SIZE && Cartridge.hex(md.digest()).equals(SEED),"The graphics package failed verification.");
            }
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
