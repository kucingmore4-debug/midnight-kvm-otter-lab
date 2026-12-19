package lab.dobby.firebase;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertTrue;

import android.content.Context;
import android.os.Build;
import android.util.Log;
import androidx.test.platform.app.InstrumentationRegistry;
import org.junit.Test;

public class TierATest {
    private static final String TAG = "DobbyFirebase";

    static {
        System.loadLibrary("firebase_runner");
    }

    private native String nativeRunTierA(String nativeLibDir);

    @Test
    public void tierA46Cases() {
        Context context = InstrumentationRegistry.getInstrumentation().getContext();
        String nativeDir = context.getApplicationInfo().nativeLibraryDir;
        Log.i(TAG, "device=" + Build.DEVICE + " model=" + Build.MODEL
                + " sdk=" + Build.VERSION.SDK_INT
                + " abis=" + String.join(",", Build.SUPPORTED_ABIS));
        Log.i(TAG, "nativeLibraryDir=" + nativeDir);
        String output = nativeRunTierA(nativeDir);
        int rc = 2;
        for (String line : output.split("\n")) {
            if (!line.isEmpty()) {
                Log.i(TAG, line);
            }
            if (line.startsWith("rc=")) {
                rc = Integer.parseInt(line.substring(3).trim());
            }
        }
        assertTrue(output, output.contains("\"selected\":46"));
        assertTrue(output, output.contains("\"pass\":46"));
        assertTrue(output, output.contains("\"fail\":0"));
        assertTrue(output, output.contains("\"crash\":0"));
        assertEquals(output, 0, rc);
    }
}
