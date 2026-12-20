package org.triaevum.android;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;
import org.json.JSONObject;
import android.system.Os;
import java.util.Iterator;
import java.io.File;
import java.nio.file.Files;
import java.nio.charset.StandardCharsets;
import android.content.Context;
import android.os.Bundle;
import android.util.Log;
import android.view.WindowManager;
import org.triaevum.android.diagnostics.StartupDiagnostics;

/** SDL owns Surface/lifecycle. Game, renderer and title loading retain their native owners. */
public class TriAevumActivity extends SDLActivity {

    @Override protected SDLSurface createSDLSurface(Context context) {
        int maximumShortEdge = 720;
        File config = new File(getExternalFilesDir(null), "TriAevum.android.host.json");
        if (config.isFile()) {
            try {
                maximumShortEdge = new JSONObject(new String(Files.readAllBytes(config.toPath()), StandardCharsets.UTF_8))
                    .getInt("maximum_surface_short_edge");
                if (maximumShortEdge < 0) throw new IllegalArgumentException("Negative surface limit");
            } catch (Exception error) {
                Log.w("OcarinaQuest", "Invalid Android host config; using 720p surface limit", error);
                maximumShortEdge = 720;
            }
        }
        return new TriAevumSurface(context, maximumShortEdge);
    }

    @Override protected void onCreate(Bundle state) {
        // Startup stages for the installer's diagnostics report (no network, no personal data).
        StartupDiagnostics.beginGameSession(this);
        StartupDiagnostics.stage(this, "activity_created");
        applyDeveloperEnvironment();
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        // The about bar's update check: once per process, on its own thread
        Updater.start(this);
    }

    @Override public void loadLibraries() {
        StartupDiagnostics.stage(this, "libraries_loading");
        try {
            super.loadLibraries();
        } catch (RuntimeException | UnsatisfiedLinkError error) {
            StartupDiagnostics.stage(this, "libraries_failed " + error.getClass().getName());
            throw error;
        }
        StartupDiagnostics.stage(this, "libraries_loaded");
    }

    /** SDL's main thread asks for the entry point right before the native game starts. */
    @Override protected String getMainFunction() {
        StartupDiagnostics.stage(this, "native_main_starting");
        return super.getMainFunction();
    }

    @Override protected void onPause() {
        StartupDiagnostics.stage(this, "paused");
        // Leaving the game is a pause: the game's menu holds it until the player is back.
        if (!mBrokenLibraries) {
            try {
                NativeHostBridge.INSTANCE.requestPause();
            } catch (UnsatisfiedLinkError error) {
                // The game's library is not loaded yet: nothing runs to pause.
            }
        }
        super.onPause();
    }

    @Override protected void onResume() {
        super.onResume();
        StartupDiagnostics.stage(this, "resumed");
    }

    @Override public boolean dispatchTouchEvent(android.view.MotionEvent event) {
        // The game surface's touches arrive as they happen,
        // not batched to the next display frame, for the rest of the gesture.
        if (event.getActionMasked() == android.view.MotionEvent.ACTION_DOWN)
            getWindow().getDecorView().requestUnbufferedDispatch(event);
        return super.dispatchTouchEvent(event);
    }

    @Override public void onWindowFocusChanged(boolean hasFocus) {
        // Stick motion reaches the game as it arrives, not batched to the next
        // display frame (the window is attached by now).
        if (hasFocus && android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.R)
            getWindow().getDecorView().requestUnbufferedDispatch(android.view.InputDevice.SOURCE_CLASS_JOYSTICK);
        super.onWindowFocusChanged(hasFocus);
    }

    @Override protected void onDestroy() {
        super.onDestroy();
        // The native game runs once per process (title library, guest memory). When the game
        // ends, end the process too, so the next launch starts clean instead of reusing it.
        if (isFinishing()) {
            StartupDiagnostics.stage(this, "exited");
            openRequestedInstallerPage();
            System.exit(0);
        }
    }

    /**
     * The in-game menu's "Export saves" / "Share diagnostics" quit the game first; the installer
     * (its own process) then opens the page, while this process ends. The installer below this
     * activity is reused when it is still there.
     */
    private void openRequestedInstallerPage() {
        if (mBrokenLibraries) return;
        String page;
        try {
            page = NativeHostBridge.INSTANCE.takeInstallerPage();
        } catch (UnsatisfiedLinkError error) {
            return;
        }
        if (page == null) return;
        // "restart" (the VR pause panel's "Restart to apply"): this same activity again, as it was started - the
        // process ends below, and the system starts a fresh one for it.
        if ("restart".equals(page)) {
            try {
                startActivity(new android.content.Intent(getIntent())
                    .addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK
                        | android.content.Intent.FLAG_ACTIVITY_CLEAR_TASK));
            } catch (RuntimeException error) {
                Log.w("OcarinaQuest", "Cannot start the game again", error);
            }
            return;
        }
        try {
            startActivity(new android.content.Intent(this, org.triaevum.android.forge.InstallerActivity.class)
                .putExtra(org.triaevum.android.forge.InstallerActivity.EXTRA_PAGE, page)
                .addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK
                    | android.content.Intent.FLAG_ACTIVITY_CLEAR_TOP
                    | android.content.Intent.FLAG_ACTIVITY_SINGLE_TOP));
        } catch (RuntimeException error) {
            Log.w("OcarinaQuest", "Cannot open the installer page " + page, error);
        }
    }

    /**
     * Developer comparisons only: the optional "environment" object of the host config sets the same
     * diagnostic variables the desktop harnesses export, before the native libraries load.
     */
    private void applyDeveloperEnvironment() {
        File config = new File(getExternalFilesDir(null), "TriAevum.android.host.json");
        if (!config.isFile()) return;
        try {
            JSONObject environment = new JSONObject(new String(Files.readAllBytes(config.toPath()),
                StandardCharsets.UTF_8)).optJSONObject("environment");
            if (environment == null) return;
            for (Iterator<String> keys = environment.keys(); keys.hasNext();) {
                String key = keys.next();
                String value = environment.getString(key);
                Os.setenv(key, value, true);
                Log.i("OcarinaQuest", "Developer environment " + key + "=" + value);
            }
        } catch (Exception error) {
            Log.w("OcarinaQuest", "Invalid Android host environment; ignored", error);
        }
    }

    @Override protected String[] getLibraries() {
        return new String[] { "SDL2", "triaevum_title_bootstrap", "TriAevum" };
    }


    /** The launch profile in the app's files (TriAevumVrActivity: the VR one). */
    protected String launchProfileName() { return "TriAevum.android.launch.json"; }

    @Override protected String[] getArguments() {
        File root = getExternalFilesDir(null);
        return new String[] {
            "--launch-profile", new File(root, launchProfileName()).getAbsolutePath(),
            "--title-plugin", new File(getApplicationInfo().nativeLibraryDir, titleLibrary(root)).getAbsolutePath()
        };
    }

    /**
     * The title library Forge installed (TriAevum.android.title.json); the APK's default title
     * library when Forge has not run. Forge verified the library against its catalog.
     */
    private static String titleLibrary(File root) {
        String fallback = "libtriaevum_title_aot.so";
        File title = new File(root, "TriAevum.android.title.json");
        if (!title.isFile()) return fallback;
        try {
            String library = new JSONObject(new String(Files.readAllBytes(title.toPath()), StandardCharsets.UTF_8))
                .getString("plugin_library");
            if (library.matches("lib[A-Za-z0-9_.-]+\\.so")) return library;
            Log.w("OcarinaQuest", "Invalid title library name " + library + "; using " + fallback);
        } catch (Exception error) {
            Log.w("OcarinaQuest", "Invalid Android title record; using " + fallback, error);
        }
        return fallback;
    }
}
