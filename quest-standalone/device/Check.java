package org.ocarinaquest.lab.optionb;

import android.app.Instrumentation;
import android.os.Bundle;
public final class Check extends Instrumentation {
    public void onCreate(Bundle arguments) { super.onCreate(arguments); start(); }
    public void onStart() {
        Bundle result = new Bundle();
        try {
            String text=Probe.run(getTargetContext());
            result.putString("summary",text);
            finish(text.contains("result=PASS") ? -1 : 0,result);
        } catch (Exception | LinkageError e) {
            result.putString("failed",e.toString());
            finish(0,result);
        }
    }
}
