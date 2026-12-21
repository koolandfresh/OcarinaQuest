package org.triaevum.android;

import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.security.DigestOutputStream;
import java.security.MessageDigest;

/** Reconstruct the same VR scenes as the PC importer from the verified European RomFS. */
final class VrScenes {
    interface Assets { InputStream open(String name) throws IOException; }
    private static final int LIMIT = 64 << 20;

    private static void copy(InputStream src, OutputStream dst, byte[] buffer, int bytes) throws IOException {
        while (bytes > 0) {
            int n = src.read(buffer, 0, Math.min(bytes, buffer.length));
            if (n <= 0) throw new EOFException("Incomplete scene data.");
            dst.write(buffer, 0, n);
            bytes -= n;
        }
    }

    // Each little-endian record is an edit followed by a texture read from the player's cartridge.
    private static void rebuild(InputStream src, RandomAccessFile rom, OutputStream dst, byte[] buffer)
            throws IOException {
        DataInputStream in = new DataInputStream(src);
        long written = 0;
        for (int i = 0; i <= 4096; ++i) {
            int edits = Integer.reverseBytes(in.readInt());
            int offset = Integer.reverseBytes(in.readInt());
            int length = Integer.reverseBytes(in.readInt());
            written += (long)edits + length;
            Cartridge.require(edits >= 0 && offset >= 0 && length >= 0 && written <= LIMIT &&
                (long)offset + length <= rom.length(), "Invalid VR scene range.");
            copy(in, dst, buffer, edits);
            if (length == 0) {
                Cartridge.require(offset == 0 && in.read() == -1, "Invalid VR scene footer.");
                return;
            }
            rom.seek(offset);
            while (length > 0) {
                int n = Math.min(length, buffer.length);
                rom.readFully(buffer, 0, n);
                dst.write(buffer, 0, n);
                length -= n;
            }
        }
        throw new IOException("Missing VR scene footer.");
    }

    private static boolean matches(File file, String hash, byte[] buffer) throws IOException {
        if (!file.isFile() || file.length() > LIMIT) return false;
        MessageDigest md = Cartridge.digest();
        try (InputStream in = new FileInputStream(file)) {
            for (int n; (n = in.read(buffer)) != -1;) md.update(buffer, 0, n);
        }
        return Cartridge.hex(md.digest()).equals(hash);
    }

    static void install(Assets assets, File root, File game, Cartridge.Progress progress) throws IOException {
        File data = new File(root, "data");
        byte[] buffer = new byte[131072];
        try (BufferedReader index = new BufferedReader(new InputStreamReader(
                assets.open("vr-scenes.txt"), StandardCharsets.UTF_8));
             RandomAccessFile rom = new RandomAccessFile(new File(game, "romfs.bin"), "r")) {
            Cartridge.require(rom.length() == Cartridge.FS_SIZE, "Incorrect game filesystem size.");
            int count = Integer.parseInt(index.readLine());
            Cartridge.require(count > 0 && count < 512, "Invalid VR file count.");
            for (int i = 0; i < count; i++) {
                String row = index.readLine();
                Cartridge.require(row != null && row.matches("[0-9a-f]{64} (vr_town|vr_backdrops|mods/topscreen)/[a-zA-Z0-9_/.-]+")
                    && !row.contains(".."), "Invalid VR file list.");
                String hash = row.substring(0, 64), path = row.substring(65);
                File target = new File(data, path);
                Cartridge.require(target.getCanonicalPath().startsWith(data.getCanonicalPath() + File.separator),
                    "Invalid scene path.");
                progress.update("Checking VR scenes", 100 * i / count);
                if (matches(target, hash, buffer)) continue;
                Files.createDirectories(target.getParentFile().toPath());
                File part = File.createTempFile("scene-", ".part", target.getParentFile());
                try {
                    boolean recipe = path.endsWith(".twn");
                    MessageDigest md = Cartridge.digest();
                    try (InputStream in = new BufferedInputStream(assets.open("vr/" + path + (recipe ? ".recipe" : "")));
                         DigestOutputStream out = new DigestOutputStream(new BufferedOutputStream(new FileOutputStream(part)), md)) {
                        if (recipe) rebuild(in, rom, out, buffer);
                        else {
                            long total = 0;
                            for (int n; (n = in.read(buffer)) != -1;) {
                                total += n;
                                Cartridge.require(total <= LIMIT, "Oversized VR file.");
                                out.write(buffer, 0, n);
                            }
                        }
                    }
                    Cartridge.require(Cartridge.hex(md.digest()).equals(hash), "VR scene verification failed for " + path);
                    Files.move(part.toPath(), target.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
                } finally {
                    Files.deleteIfExists(part.toPath());
                }
            }
            Cartridge.require(index.readLine() == null, "Unexpected VR scene entries.");
        }
        progress.update("VR scenes ready", 100);
    }
}
