package org.triaevum.android;

/**
 * Quest standalone VR (developer flavor), modelled on Majora's Mask VR's Quest GameActivity: an
 * immersive OpenXR app (org.khronos.openxr.intent.category.IMMERSIVE_HMD) that loads the package's Khronos
 * OpenXR loader before the game, starts with the VR launch profile (--vr) and leaves the phone's touch
 * controls out: the headset's controllers play.
 */
public final class TriAevumVrActivity extends TriAevumActivity {
    @Override protected String launchProfileName() { return "TriAevum.android.vr.launch.json"; }

    @Override protected String[] getLibraries() {
        return new String[] { "SDL2", "openxr_loader", "triaevum_title_bootstrap", "TriAevum" };
    }

    // As Majora's Mask VR: Android's 2D window focus is not OpenXR session focus (an immersive app's
    // window may never get it). SDL starts and runs while the activity is resumed; the OpenXR session's
    // FOCUSED state gates the game's input.
    @Override public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(true);
    }
}
