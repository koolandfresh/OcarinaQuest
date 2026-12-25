package org.triaevum.android;

import android.content.Context;
import android.content.res.AssetFileDescriptor;
import java.io.*;

/** Files packed by tools/ocarinaquest_installer/compress_pc.py and stored in the app's assets. */
final class Packed {
    static{System.loadLibrary("oqseed");}
    private static native void unpack(int file,long offset,long length,String dest)throws IOException;

    /** Restores a packed file and reads it back to compare its SHA-256. */
    static void unpack(Context c,String asset,File dest,String sha256)throws IOException{
        try(AssetFileDescriptor a=c.getAssets().openFd(asset)){
            unpack(a.getParcelFileDescriptor().getFd(),a.getStartOffset(),a.getLength(),dest.getPath());
        }
        java.security.MessageDigest md=Cartridge.digest();
        byte[] buf=new byte[1<<20];
        try(InputStream in=new FileInputStream(dest)){for(int n;(n=in.read(buf))!=-1;)md.update(buf,0,n);}
        if(!Cartridge.hex(md.digest()).equals(sha256)){
            java.nio.file.Files.deleteIfExists(dest.toPath());
            throw new IOException("A file inside this app is damaged. Download the app again.");
        }
    }
}
