package dev.iml1s.googlebook.rehostboot;

import android.app.Activity;
import android.os.Bundle;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;

/** The licences of this app and of everything it carries (build_r12.py, licences()). From the first page and from the
 *  menu of the app's icon. */
public final class LicencesActivity extends Activity {
    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        String all;
        try (InputStream in = getAssets().open("licences.txt")) {
            all = new String(in.readAllBytes(), StandardCharsets.UTF_8);
        } catch (IOException e) {
            all = String.valueOf(e);
        }
        TextView text = new TextView(this);
        text.setTextColor(0xffe8eaed);
        text.setTextSize(13);
        int pad = (int) (32 * getResources().getDisplayMetrics().density);
        text.setPadding(pad, pad, pad, pad);
        text.setText(all);
        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(0xff202124);
        scroll.addView(text);
        setContentView(scroll);
    }
}
