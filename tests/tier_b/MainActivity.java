package lab.dobby.tierb;

import android.app.Activity;
import android.os.Bundle;
import android.util.Log;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;

public class MainActivity extends Activity {
    static {
        System.loadLibrary("tierb");
    }

    private native String nativeRun(String filesDir);

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        String result;
        try {
            result = nativeRun(getFilesDir().getAbsolutePath());
            // Dynamic code loading probe: copy a bundled library into the
            // app files dir and try System.load on it. The outcome is
            // recorded, not asserted: policy varies by targetSdk/API.
            result += "dcl_load=" + probeDynamicLoad() + "\n";
        } catch (Throwable t) {
            result = "RESULT FAIL exception=" + t + "\n";
        }
        try {
            File out = new File(getFilesDir(), "result.txt");
            OutputStream stream = new FileOutputStream(out);
            stream.write(result.getBytes("UTF-8"));
            stream.close();
        } catch (Throwable ignored) {
        }
        Log.i("DobbyTierB", result);
        finish();
    }

    private String probeDynamicLoad() {
        try {
            File source = new File(getApplicationInfo().nativeLibraryDir, "libfixture.so");
            if (!source.exists()) {
                return "no_fixture";
            }
            File dest = new File(getFilesDir(), "libfixture_copy.so");
            InputStream in = new FileInputStream(source);
            OutputStream out = new FileOutputStream(dest);
            byte[] buffer = new byte[8192];
            int read;
            while ((read = in.read(buffer)) > 0) {
                out.write(buffer, 0, read);
            }
            in.close();
            out.close();
            dest.setReadOnly();
            System.load(dest.getAbsolutePath());
            return "loaded";
        } catch (Throwable t) {
            return "denied:" + t.getClass().getSimpleName();
        }
    }
}
