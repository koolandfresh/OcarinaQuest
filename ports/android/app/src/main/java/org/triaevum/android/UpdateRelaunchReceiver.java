package org.triaevum.android;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.util.Log;

/*
 * After the about bar's update replaced the app (MY_PACKAGE_REPLACED, sent only to the replaced
 * package): its launcher entry starts again, as the update's last step. The system may hold back an
 * activity start from the background; then the app is started from the library as usual.
 */
public final class UpdateRelaunchReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context context, Intent intent) {
        if (!Intent.ACTION_MY_PACKAGE_REPLACED.equals(intent.getAction()))
            return;
        // Only an update installed by the in-app updater starts the app again; the marker is fresh
        // (under 30 minutes old) and is used once.
        java.io.File marker = new java.io.File(context.getFilesDir(), Updater.RELAUNCH_MARKER);
        boolean ours = marker.exists() &&
                       System.currentTimeMillis() - marker.lastModified() < 30L * 60L * 1000L;
        marker.delete();
        if (!ours)
            return;
        Intent launch =context.getPackageManager().getLaunchIntentForPackage(context.getPackageName());
        if (launch == null)
            return;
        launch.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        try {
            context.startActivity(launch);
        } catch (Exception e) {
            Log.i("OcarinaQuest", "update: the app could not start itself again: " + e);
        }
    }
}
