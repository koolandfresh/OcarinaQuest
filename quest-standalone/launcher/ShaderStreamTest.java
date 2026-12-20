package org.triaevum.android;

import java.io.*;
import java.nio.file.*;
import java.security.*;
import java.util.*;
import java.util.zip.*;

/** Host test using the same JNI entry points as Android. */
final class ShaderStreamTest {
    static String hash(InputStream input) throws Exception {
        MessageDigest md = MessageDigest.getInstance("SHA-256");
        byte[] buf = new byte[262144];
        for (int n; (n=input.read(buf))!=-1;) md.update(buf,0,n);
        return HexFormat.of().formatHex(md.digest());
    }

    static void reject(byte[] frame) throws Exception {
        try (ShaderStream stream = new ShaderStream(new ByteArrayInputStream(frame))) {
            hash(stream);
        } catch (IOException expected) { return; }
        throw new AssertionError("Invalid frame accepted");
    }

    public static void main(String[] args) throws Exception {
        Path build = Path.of(args[0]);
        for (String name : List.of("portable", "cache")) {
            String[] info = Files.readString(build.resolve(name+".info")).trim().split(" ");
            Path frame = build.resolve("seed19-"+info[0]+".zst");
            try (ShaderStream input = new ShaderStream(Files.newInputStream(frame))) {
                if (!hash(input).equals(info[0])) throw new AssertionError(name);
            }
            if (name.equals("cache")) {
                MessageDigest md = MessageDigest.getInstance("SHA-256");
                try (DigestInputStream raw = new DigestInputStream(new BufferedInputStream(
                         new ShaderStream(Files.newInputStream(frame)),262144),md);
                     ZipInputStream zip = new ZipInputStream(raw)) {
                    int count=0;
                    long total=0;
                    while (zip.getNextEntry()!=null) {
                        total+=zip.transferTo(OutputStream.nullOutputStream());
                        count++;
                    }
                    raw.transferTo(OutputStream.nullOutputStream());
                    if (!HexFormat.of().formatHex(md.digest()).equals(info[0]) ||
                        total!=Long.parseLong(info[1]) || count!=Integer.parseInt(info[2]))
                        throw new AssertionError("Cache contents mismatch");
                    System.out.println("Verified "+count+" files, "+total+" bytes");
                }
            }
        }
        byte[] frame = Files.readAllBytes(build.resolve("stream-test.zst"));
        reject(new byte[0]);
        reject(Arrays.copyOf(frame,frame.length-1));
        reject(Arrays.copyOf(frame,frame.length+1));
        frame[0]^=1;
        reject(frame);
        System.out.println("Verified both streams and rejected empty, truncated, trailing and damaged frames");
    }
}
