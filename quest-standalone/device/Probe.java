package org.ocarinaquest.lab.optionb;

import android.app.Activity;
import android.os.Bundle;
import android.util.Log;
import android.content.Context;

public final class Probe extends Activity {
    static native String measure(String scratch);
    static String run(Context context) throws Exception {
        System.loadLibrary("optionb");
        long v = context.getPackageManager().getPackageInfo(context.getPackageName(),0).getLongVersionCode();
        String info = "build="+v+" pid="+android.os.Process.myPid()+" sdk="+android.os.Build.VERSION.SDK_INT+" ";
        return info+measure(new java.io.File(context.getCacheDir(),"fixed-probe-v1.bin").getAbsolutePath());
    }
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        try { Log.i("OQOptionBTest",run(this)); }
        catch (Exception | LinkageError e) { Log.e("OQOptionBTest","Probe failed",e); }
        finish();
    }
}
