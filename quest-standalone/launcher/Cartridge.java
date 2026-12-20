// SPDX-License-Identifier: GPL-2.0-or-later
// Uses the same backwards-LZSS layout as Forge's forge-rom (Citra/Azahar and TriAevum contributors).
package org.triaevum.android;
import java.io.*;
import java.security.*;
import java.util.Arrays;
import java.nio.charset.StandardCharsets;
import java.util.Locale;

final class Cartridge {
    static final int CODE_SIZE=4567040, FS_SIZE=479260672;
    static final String CODE="16a6b0aa4c4784680220a6f780f7f8a73cfb205557aa9f9f0e705179e0613220";
    static final String FS="a3ad05dcf12893de5f1617a60f4e80f54f5e1c80069922a96a4f9c8c8cbac8ca";
    static final String HEADER="a584b067427f81edcca739497ec7b4ce1217eb9612090e6ae5b846e5674d12c1";
    static final String OTHER="9f065aec342b7df2421998deacedde44d475d36264f861cffd3381a1adf8900a";
    interface Progress {void update(String msg,int percent) throws IOException;}
    interface Folder {InputStream open(String name) throws IOException;}
    static MessageDigest digest(){
        try{return MessageDigest.getInstance("SHA-256");}catch(GeneralSecurityException e){throw new AssertionError(e);}
    }
    static String hex(byte[] b){
        StringBuilder s=new StringBuilder();
        for(byte x:b)s.append(String.format(Locale.ROOT,"%02x",x&255));
        return s.toString();
    }
    static String hash(byte[] b){return hex(digest().digest(b));}
    static void require(boolean valid,String text)throws IOException{if(!valid)throw new IOException(text);}
    static byte[] small(InputStream in,int length)throws IOException{
        try(DataInputStream d=new DataInputStream(in)){
            byte[] data=new byte[length];d.readFully(data);
            require(d.read()==-1,"The selected file has an unexpected size.");return data;
        }
    }
    static byte[] checkedCode(File game)throws IOException{
        byte[] code=small(new FileInputStream(new File(game,"code.bin")),CODE_SIZE);
        require(hash(code).equals(CODE),"The game program failed verification. Import a clean European copy.");
        return code;
    }
    static long u(byte[] b,int p){
        return (b[p]&255)|((b[p+1]&255)<<8)|((b[p+2]&255)<<16)|((b[p+3]&255L)<<24);
    }
    static String tag(byte[] b,int p,int n){return new String(b,p,n,StandardCharsets.US_ASCII);}
    static byte[] decode(byte[] b)throws IOException{
        String bad="The compressed program is incomplete or unsupported.";
        int n=b.length;require(n>=8 && n<=CODE_SIZE && n+u(b,n-4)==CODE_SIZE,bad);
        int tail=(int)u(b,n-8),size=tail&0xffffff,skip=tail>>>24;
        require(skip>=8 && size>=skip && size<=n,bad);
        int i=n-skip,stop=n-size,j=CODE_SIZE;
        byte[] out=Arrays.copyOf(b,j);
        while(i>stop){
            int flags=b[--i]&255;
            for(int m=128;m>0 && i>stop && j>0;m>>=1){
                if((flags&m)==0){out[--j]=b[--i];continue;}
                require(i-2>=stop,bad);
                i-=2;
                int v=(b[i]&255)|((b[i+1]&255)<<8),len=(v>>>12)+3,delta=(v&4095)+2;
                require(j>=len && j+delta<out.length,bad);
                while(len-->0){out[j-1]=out[j+delta];j--;}
            }
        }
        return out;
    }
    static void save(File dir,String name,byte[] data)throws IOException{
        try(FileOutputStream f=new FileOutputStream(new File(dir,name))){f.write(data);f.getFD().sync();}
    }
    static String headers(File dir,byte[] h,byte[] code)throws IOException{
        String header=hash(h);
        require((header.equals(HEADER)||header.equals(OTHER)) && hash(code).equals(CODE),
            "Unsupported revision. Select an unmodified, already decrypted European Ocarina of Time 3D copy.");
        save(dir,"exheader.bin",h);save(dir,"code.bin",code);
        return header;
    }
    static void filesystem(InputStream input,File dest,boolean exact,Progress progress)throws IOException{
        MessageDigest d=digest();
        byte[] data=new byte[524288];
        int last=-1;
        try(FileOutputStream out=dest==null?null:new FileOutputStream(dest)){
            for(int i=0;i<FS_SIZE;){
                int n=input.read(data,0,Math.min(data.length,FS_SIZE-i));
                require(n>0,"The ROM filesystem is incomplete.");
                if(out!=null)out.write(data,0,n);
                d.update(data,0,n);i+=n;
                int percent=(int)(100L*i/FS_SIZE);
                if(last!=percent)progress.update(out==null?"Verifying installed game":"Checking and saving game data",last=percent);
            }
            if(exact)require(input.read()==-1,"Unexpected ROM filesystem size.");
            require(hex(d.digest()).equals(FS),"Game data failed verification. Select a clean European copy.");
            if(out!=null)out.getFD().sync();
        }
    }
    static String folder(Folder f,File dir,Progress p)throws IOException{
        String h=headers(dir,small(f.open("exheader.bin"),2048),small(f.open("code.bin"),CODE_SIZE));
        try(InputStream in=f.open("romfs.bin")){filesystem(in,new File(dir,"romfs.bin"),true,p);}
        return h;
    }
    static String verify(File dir,Progress p)throws IOException{
        checkedCode(dir);
        String header=hash(small(new FileInputStream(new File(dir,"exheader.bin")),2048));
        require(header.equals(HEADER)||header.equals(OTHER),"The installed header is invalid.");
        try(InputStream in=new FileInputStream(new File(dir,"romfs.bin"))){filesystem(in,null,true,p);}
        return header;
    }
    static final class Reader{
        final DataInputStream d;
        long pos;
        Reader(InputStream stream){d=new DataInputStream(new BufferedInputStream(stream,131072));}
        byte[] read(long at,int len)throws IOException{
            require(at>=pos && at+len<=4294967296L,"The cartridge layout is invalid.");
            while(pos<at){
                long n=d.skip(at-pos);
                if(n==0){if(d.read()<0)throw new EOFException();n=1;}
                pos+=n;
            }
            byte[] data=new byte[len];d.readFully(data);pos+=len;return data;
        }
    }
    static String image(InputStream stream,File dir,Progress progress)throws IOException{
        Reader r=new Reader(stream);
        byte[] header=r.read(0,512);
        long base=0;
        if(tag(header,256,4).equals("NCSD")){
            base=u(header,0x120)*512;
            header=r.read(base,512);
        }
        require(tag(header,256,4).equals("NCCH") && (header[0x18d]&2)!=0,
            "Choose a decrypted .3ds or .cci file, or a folder with the three extracted files.");
        byte[] h=r.read(base+512,2048);
        long ex=base+512*u(header,0x1a0),rom=base+512*u(header,0x1b0);
        require(512*u(header,0x1b4)==FS_SIZE,"This edition is unsupported. Use the European release.");
        byte[] table=r.read(ex,512);
        for(int k=0;k<160;k+=16)if(tag(table,k,5).equals(".code")){
            long length=u(table,k+12),start=ex+512+u(table,k+8);
            require(length>0 && length<=CODE_SIZE && start+length<=rom,"Invalid game program size.");
            byte[] code=r.read(start,(int)length);
            String hash=headers(dir,h,(h[13]&1)!=0?decode(code):code);
            require(tag(r.read(rom,4),0,4).equals("IVFC"),"A decrypted cartridge is required.");
            filesystem(new SequenceInputStream(new ByteArrayInputStream("IVFC".getBytes(StandardCharsets.US_ASCII)),r.d),
                new File(dir,"romfs.bin"),false,progress);
            return hash;
        }
        throw new IOException("Cannot read the game program. Choose an already decrypted copy.");
    }
}
