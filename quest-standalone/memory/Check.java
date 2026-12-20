package org.ocarinaquest.lab.memory;
import android.app.Instrumentation;
import android.os.Bundle;
public final class Check extends Instrumentation {
    static native String measure();
    public void onCreate(Bundle arguments) { super.onCreate(arguments); start(); }
    public void onStart() {
        Bundle result = new Bundle();
        try {
            System.loadLibrary("memorylab");
            String text=measure();
            result.putString("summary","pid="+android.os.Process.myPid()+" sdk="+android.os.Build.VERSION.SDK_INT+" "+text);
            finish(text.contains("result=PASS") ? -1 : 0,result);
        } catch (Exception | LinkageError e) {
            result.putString("failed",e.toString());
            finish(0,result);
        }
    }
}
