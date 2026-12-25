package org.triaevum.android;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.IBinder;
import android.os.PowerManager;

/** Keeps the headset working on TitleBuild's build while its screen is off or another app is in front. */
public final class TitleBuildService extends Service {
    private static final String CHANNEL="title";
    private PowerManager.WakeLock awake;
    @Override public IBinder onBind(Intent i){return null;}
    @Override public int onStartCommand(Intent i,int flags,int id){
        if(!TitleBuild.running()){stopSelf();return START_NOT_STICKY;}
        try{
            getSystemService(NotificationManager.class).createNotificationChannel(
                new NotificationChannel(CHANNEL,"Compiling your game",NotificationManager.IMPORTANCE_LOW));
            startForeground(1,new Notification.Builder(this,CHANNEL).setContentTitle("OcarinaQuest")
                .setContentText("Compiling your game").setSmallIcon(android.R.drawable.stat_notify_sync).setOngoing(true)
                .setContentIntent(PendingIntent.getActivity(this,0,new Intent(this,SetupActivity.class),PendingIntent.FLAG_IMMUTABLE))
                .build(),ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC);
        }catch(RuntimeException e){android.util.Log.w("QuestSetup","The build runs without a notice",e);}
        if(awake==null){
            awake=getSystemService(PowerManager.class).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK,"OcarinaQuest:compile");
            awake.setReferenceCounted(false);
            awake.acquire(3*60*60*1000L);
        }
        return START_NOT_STICKY;
    }
    // Android 15 and later limit how long this kind of service may run in a day.
    public void onTimeout(int id,int type){stopSelf();}
    @Override public void onDestroy(){
        if(awake!=null && awake.isHeld())awake.release();
        super.onDestroy();
    }
}
