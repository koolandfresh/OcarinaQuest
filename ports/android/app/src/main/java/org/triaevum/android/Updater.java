package org.triaevum.android;

import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageInstaller;
import android.os.Build;
import android.util.Log;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.net.UnknownHostException;
import java.nio.charset.StandardCharsets;

/*
 * The about bar's update line (tools/oot3d/native_game_runtime/oot3d_vr_about.cpp, through
 * android_host.cpp): the latest release of OcarinaQuest on GitHub.
 *
 * start() asks GitHub's releases/latest once as the activity starts, on a thread of its own: no
 * network, a slow answer (5 s), a refusal (404) or a rate limit leave
 * the line "unavailable", and nothing can be installed. When the release is newer than this build's
 * versionName, install() downloads its APK into the app's files folder (updates/) and hands it to
 * the system's installer in a PackageInstaller session; the system asks to confirm. The release is
 * signed with the same key, so it installs over this one and the app's data (the saves, the
 * settings) stays; UpdateRelaunchReceiver starts the app again once it has been replaced. If the
 * install does not go through, the APK stays in updates/; it is removed once the app is up to date.
 *
 * Only the release app asks. A build with another package name is a separate app to the system, which
 * refuses the release's APK as an update for it, so there the line stays "unavailable".
 *
 * Only api.github.com/repos/<REPO>/releases/latest and the APK asset it names are fetched; no token
 * is sent. status() is what the line shows: "<state>|<value>"; notes() is the newer release's notes.
 */
public final class Updater {
    private static final String TAG = "OcarinaQuest";
    private static final String REPO = "koolandfresh/OcarinaQuest";
    private static final String RELEASE_PACKAGE = "org.ocarinaquest.release";
    private static final String ACTION = "org.triaevum.android.UPDATE_STATUS";

    private static volatile String said = "unavailable|";
    private static volatile boolean busy, started;
    private static volatile String version, url, file;   // the newer release found
    private static volatile String notes = "";           // its notes, as written on its page (Markdown)
    private static volatile long size;
    private static Context app;
    private static BroadcastReceiver receiver;

    private Updater() {}

    /* The line's state now. */
    public static String status() {
        return said;
    }

    /* The newer release's notes in UTF-8, empty when there is none. */
    public static byte[] notes() {
        return notes.getBytes(StandardCharsets.UTF_8);
    }

    /* The check, once per process: the activity's start. */
    public static synchronized void start(Context ctx) {
        if (started)
            return;
        started = true;
        app = ctx.getApplicationContext();
        if (!RELEASE_PACKAGE.equals(app.getPackageName()))
            return;
        said = "checking|";
        Thread t = new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    check();
                } catch (Exception e) {
                    // No answer: nothing to offer
                    Log.i(TAG, "update check: no answer, " + e);
                    url = null;
                    said = "unavailable|";
                }
            }
        }, "update-check");
        t.setDaemon(true);
        t.start();
    }

    /* The bar's install, confirmed in the panel: downloads and installs what the check found. */
    public static boolean install() {
        if (busy || url == null || app == null)
            return false;
        busy = true;
        new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    fetchAndInstall();
                } catch (Exception e) {
                    Log.e(TAG, "update: " + e);
                    String m = e instanceof UnknownHostException ? "no internet"
                             : e.getMessage() != null ? e.getMessage() : e.getClass().getSimpleName();
                    said = "failed|" + cut(m);
                } finally {
                    busy = false;
                }
            }
        }, "update").start();
        return true;
    }

    private static String cut(String s) {
        return s.length() > 24 ? s.substring(0, 24) : s;
    }

    private static HttpURLConnection open(String where, int connect, int read) throws IOException {
        HttpURLConnection c = (HttpURLConnection) new URL(where).openConnection();
        c.setConnectTimeout(connect);
        c.setReadTimeout(read);
        c.setRequestProperty("User-Agent", "OcarinaQuest-updater");
        c.setRequestProperty("Accept", "application/vnd.github+json");
        c.setInstanceFollowRedirects(true);
        int code = c.getResponseCode();
        if (code != 200) {
            c.disconnect();
            throw new IOException(code == 404 ? "no release" : "HTTP " + code);
        }
        return c;
    }

    /* 1.10.0 > 1.9.2; parts past the digits ("-dev") count as nothing. */
    private static int compare(String a, String b) {
        String[] x = a.split("\\."), y = b.split("\\.");
        for (int i = 0; i < Math.max(x.length, y.length); i++) {
            int p = i < x.length ? lead(x[i]) : 0, q = i < y.length ? lead(y[i]) : 0;
            if (p != q)
                return p < q ? -1 : 1;
        }
        return 0;
    }

    private static int lead(String s) {
        int n = 0;
        for (int i = 0; i < s.length() && Character.isDigit(s.charAt(i)) && i < 8; i++)
            n = n * 10 + (s.charAt(i) - '0');
        return n;
    }

    private static void check() throws Exception {
        HttpURLConnection c = open("https://api.github.com/repos/" + REPO + "/releases/latest", 5000, 5000);
        ByteArrayOutputStream body = new ByteArrayOutputStream();
        try (InputStream in = c.getInputStream()) {
            byte[] b = new byte[16384];
            int k;
            while ((k = in.read(b)) > 0 && body.size() < (1 << 20))
                body.write(b, 0, k);
        } finally {
            c.disconnect();
        }
        JSONObject r = new JSONObject(body.toString("UTF-8"));
        String tag = r.getString("tag_name");
        String v = tag.startsWith("v") || tag.startsWith("V") ? tag.substring(1) : tag;
        String mine = app.getPackageManager().getPackageInfo(app.getPackageName(), 0).versionName;
        if (mine != null && compare(v, mine) <= 0) {
            Log.i(TAG, "update check: latest release " + tag + ", this build " + mine + ": up to date");
            said = "uptodate|";
            removeDownloads();
            return;
        }
        JSONArray assets = r.getJSONArray("assets");
        for (int i = 0; i < assets.length(); i++) {
            JSONObject a = assets.getJSONObject(i);
            String name = a.getString("name");
            String where = a.getString("browser_download_url");
            // The release's own APK, from the project's own release on GitHub
            if (name.endsWith(".apk") && name.indexOf('/') < 0 &&
                where.startsWith("https://github.com/" + REPO + "/releases/download/")) {
                Log.i(TAG, "update check: latest release " + tag + " (" + name + "), this build " + mine);
                version = v;
                file = name;
                size = a.optLong("size");
                url = where;
                notes = r.isNull("body") ? "" : r.optString("body");
                said = "available|" + v;
                return;
            }
        }
        Log.i(TAG, "update check: latest release " + tag + " has no APK");
        said = "unavailable|";
    }

    /* The APK of an update that has been installed, or a download that was cut short. */
    private static void removeDownloads() {
        File[] left = new File(app.getExternalFilesDir(null), "updates").listFiles();
        if (left == null)
            return;
        for (File f : left)
            if (f.getName().endsWith(".apk") || f.getName().endsWith(".part"))
                f.delete();
    }

    private static void fetchAndInstall() throws Exception {
        Context ctx = app;
        File dir = new File(ctx.getExternalFilesDir(null), "updates");
        if (!dir.isDirectory() && !dir.mkdirs())
            throw new IOException("no folder");
        File apk = new File(dir, file), part = new File(dir, file + ".part");

        said = "downloading|0";
        HttpURLConnection c = open(url, 15000, 30000);
        long total = c.getContentLengthLong() > 0 ? c.getContentLengthLong() : size, got = 0;
        try (InputStream in = c.getInputStream(); OutputStream out = new FileOutputStream(part)) {
            byte[] b = new byte[1 << 16];
            int k;
            while ((k = in.read(b)) > 0) {
                out.write(b, 0, k);
                got += k;
                if (total > 0)
                    said = "downloading|" + Math.min(99, got * 100 / total);
            }
        } finally {
            c.disconnect();
        }
        if (total > 0 && got != total)
            throw new IOException("download cut");
        apk.delete();
        if (!part.renameTo(apk))
            throw new IOException("cannot save");
        Log.i(TAG, "update: " + apk + " downloaded, " + got + " bytes");

        said = "installing|";
        PackageInstaller pi = ctx.getPackageManager().getPackageInstaller();
        PackageInstaller.SessionParams p =
            new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
        p.setAppPackageName(ctx.getPackageName());
        int id = pi.createSession(p);
        try (PackageInstaller.Session s = pi.openSession(id)) {
            try (InputStream in = new FileInputStream(apk);
                 OutputStream out = s.openWrite("base.apk", 0, apk.length())) {
                byte[] b = new byte[1 << 16];
                int k;
                while ((k = in.read(b)) > 0)
                    out.write(b, 0, k);
                s.fsync(out);
            }
            listen(ctx);
            markRelaunch(ctx, true);
            Intent i = new Intent(ACTION).setPackage(ctx.getPackageName());
            int flags = PendingIntent.FLAG_UPDATE_CURRENT |
                        (Build.VERSION.SDK_INT >= 31 ? 0x02000000 /* FLAG_MUTABLE: the installer adds its result */ : 0);
            s.commit(PendingIntent.getBroadcast(ctx, id, i, flags).getIntentSender());
        }
    }

    /* The marker that lets UpdateRelaunchReceiver start the app again: present only while an update
       started by this class is being installed, so installs from anywhere else never start the app. */
    static final String RELAUNCH_MARKER = "update_relaunch";

    static void markRelaunch(Context ctx, boolean on) {
        File f = new File(ctx.getFilesDir(), RELAUNCH_MARKER);
        if (!on) {
            f.delete();
            return;
        }
        try (FileOutputStream out = new FileOutputStream(f)) {
            out.write('1');
        } catch (IOException e) {
            Log.i(TAG, "update: no relaunch marker: " + e);
        }
    }

    /* The installer's answers: its confirmation to show, then the result. */
    private static synchronized void listen(Context ctx) {
        if (receiver != null)
            return;
        receiver = new BroadcastReceiver() {
            @Override
            public void onReceive(Context c, Intent i) {
                int st = i.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
                if (st == PackageInstaller.STATUS_PENDING_USER_ACTION) {
                    Intent confirm = i.getParcelableExtra(Intent.EXTRA_INTENT);
                    if (confirm != null) {
                        confirm.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                        try {
                            c.startActivity(confirm);
                            said = "confirm|";
                        } catch (Exception e) {
                            Log.e(TAG, "update: cannot show the installer: " + e);
                            said = "failed|saved in updates/";
                        }
                    }
                } else if (st == PackageInstaller.STATUS_SUCCESS) {
                    said = "installed|";
                } else {
                    markRelaunch(c, false);
                    Log.e(TAG, "update: install failed, " + st + ": " +
                          i.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE));
                    said = st == PackageInstaller.STATUS_FAILURE_ABORTED ? "cancelled|" : "failed|install " + st;
                }
            }
        };
        IntentFilter f = new IntentFilter(ACTION);
        if (Build.VERSION.SDK_INT >= 33)
            ctx.registerReceiver(receiver, f, 4 /* RECEIVER_NOT_EXPORTED */);
        else
            ctx.registerReceiver(receiver, f);
    }
}
