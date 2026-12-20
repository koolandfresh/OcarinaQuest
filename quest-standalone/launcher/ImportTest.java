package org.triaevum.android;
import java.io.*;
import java.nio.file.*;
public class ImportTest {
    public static void main(String[] args)throws Exception{
        File temp=Files.createTempDirectory("standalone-").toFile();
        Cartridge.Progress sink=(m,p)->{};
        try {
            try(InputStream in=new FileInputStream(args[0])){System.out.println(Cartridge.image(in,temp,sink));}
            System.out.println(Cartridge.verify(temp,sink));
            try{Cartridge.image(new ByteArrayInputStream(new byte[512]),temp,sink);throw new AssertionError();}
            catch(IOException expected){System.out.println("Invalid image rejected");}
            try{Cartridge.image(new ByteArrayInputStream(new byte[20]),temp,sink);throw new AssertionError();}
            catch(EOFException expected){System.out.println("Truncated image rejected");}
            try{Cartridge.folder(name->new FileInputStream(new File(args[1],name)),temp,(m,p)->{if(p>1)throw new InterruptedIOException();});throw new AssertionError();}
            catch(InterruptedIOException expected){System.out.println("Cancelled");}
            try{Cartridge.verify(temp,sink);throw new AssertionError();}catch(IOException expected){System.out.println("Incomplete data rejected");}
            System.out.println(Cartridge.folder(name->new FileInputStream(new File(args[1],name)),temp,sink));
        }finally{
            for(String n:new String[]{"code.bin","exheader.bin","romfs.bin"})Files.deleteIfExists(new File(temp,n).toPath());
            Files.delete(temp.toPath());
        }
    }
}
