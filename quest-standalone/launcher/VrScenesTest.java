package org.triaevum.android;

import java.io.*;
import java.nio.file.*;
import java.util.zip.*;

/** Offline clean install, repeat install, repair and invalid recipe tests against the actual APK. */
public class VrScenesTest {
    public static void main(String[] args) throws Exception {
        File root = Files.createTempDirectory(Paths.get(args[2]), "quest-test-").toFile();
        File game = new File(root, "game");
        if (!game.mkdir()) throw new IOException("Can't create clean test directory");
        Cartridge.Progress sink = (message, percent) -> {};
        try (ZipFile apk = new ZipFile(args[0]); InputStream rom = new FileInputStream(args[1])) {
            String header = Cartridge.image(rom, game, sink);
            if (!header.equals(Cartridge.verify(game, sink))) throw new AssertionError("Input changed");
            System.out.println("PASS clean cartridge import, verified headers and RomFS");
            VrScenes.Assets assets = name -> apk.getInputStream(apk.getEntry("assets/" + name));
            VrScenes.install(assets, root, game, sink);
            File data = new File(root, "data");
            File sample = new File(data, "vr_town/override/scene_34.twn");
            byte[] before = Files.readAllBytes(sample.toPath());
            System.out.println("PASS clean scenes " + root);
            File save = new File(data, "savedata/check");
            Files.createDirectories(save.getParentFile().toPath());
            Files.write(save.toPath(), new byte[]{42});
            VrScenes.install(name -> {
                if (!name.equals("vr-scenes.txt")) throw new AssertionError("Reinstalled " + name);
                return assets.open(name);
            }, root, game, sink);
            Files.write(sample.toPath(), new byte[]{1});
            for (byte[] broken : new byte[][] {new byte[]{1}, new byte[12],
                    new byte[]{0,0,0,0, 0,0,0,64, 1,0,0,0}}) {
                try {
                    VrScenes.install(name -> name.endsWith("scene_34.twn.recipe") ?
                        new ByteArrayInputStream(broken) : assets.open(name), root, game, sink);
                    throw new AssertionError("Broken scene accepted");
                } catch (IOException expected) {
                    if (sample.length() != 1) throw new AssertionError("Partial scene installed");
                }
            }
            VrScenes.install(assets, root, game, sink);
            if (!java.util.Arrays.equals(before,Files.readAllBytes(sample.toPath())) ||
                    Files.readAllBytes(save.toPath())[0] != 42) throw new AssertionError("Repair");
            System.out.println("PASS reuse, truncated/out-of-range/corrupt recipes, repair and save preservation");
        }
    }
}
