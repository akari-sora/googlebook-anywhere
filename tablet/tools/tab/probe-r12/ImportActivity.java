package dev.iml1s.googlebook.rehostboot;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.net.ConnectivityManager;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.util.Linkify;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/** The first start of an app that carries no system: it shows Google's terms and the user decides, then ImportService
 *  fetches Google's recovery image from Google (or reads the copy the user picked) and this screen says where it is. */
public final class ImportActivity extends Activity {
    private static final int PICK = 1;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private TextView text, terms;
    private Button download, pick, close;
    static volatile int open;      // a page can be made before the older one has ended
    private boolean back;      // ro.rh.lost_back: files that are gone from a guest are loaded again; the person has pressed for it already
    private final Runnable refresh = this::refresh;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        back = getIntent().getBooleanExtra("back", false);
        open++;
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        int pad = (int) (32 * getResources().getDisplayMetrics().density);
        root.setPadding(pad, pad, pad, pad);
        text = new TextView(this);
        text.setTextColor(0xffe8eaed);
        text.setTextSize(16);
        root.addView(text);
        terms = new TextView(this);
        terms.setTextColor(0xffe8eaed);
        terms.setLinkTextColor(0xff8ab4f8);
        terms.setTextSize(16);
        terms.setPadding(0, pad / 2, 0, pad / 2);
        terms.setAutoLinkMask(Linkify.WEB_URLS);
        terms.setText(str("import_terms"));
        root.addView(terms);
        download = new Button(this);
        download.setText(str(back ? "files_load_button" : "import_download"));
        download.setOnClickListener(v -> askMetered());
        root.addView(download);
        pick = new Button(this);
        pick.setText(str("import_pick"));
        pick.setOnClickListener(v -> startActivityForResult(
                new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("application/zip"), PICK));
        root.addView(pick);
        close = new Button(this);
        close.setText(str("files_close"));
        close.setVisibility(View.GONE);
        close.setOnClickListener(v -> finishAffinity());
        root.addView(close);
        TextView lock = new TextView(this);
        lock.setTextColor(0xffe8eaed);
        lock.setTextSize(16);
        lock.setPadding(0, pad / 2, 0, 0);
        lock.setText(SlotMain.noLock(this));
        root.addView(lock);
        Button licences = new Button(this);
        licences.setText(str("licences"));
        licences.setOnClickListener(v -> startActivity(new Intent(this, LicencesActivity.class)));
        root.addView(licences);
        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(0xff202124);
        scroll.addView(root);
        setContentView(scroll);
        if (back && state == null && !ImportService.running && !ImportService.loaded) askMetered();
    }

    @Override protected void onResume() {
        super.onResume();
        refresh();
    }

    @Override protected void onPause() {
        handler.removeCallbacks(refresh);
        super.onPause();
    }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        if (request == PICK && result == RESULT_OK && data != null && data.getData() != null) start(data);
    }

    @Override protected void onDestroy() {
        super.onDestroy();
        open--;
        if (!isChangingConfigurations()) ImportService.endIfLeft();
    }

    @Override public void onBackPressed() {
        if (back && ImportService.running) moveTaskToBack(true);
        else if (back && ImportService.loaded) finishAffinity();      // as "Close"
        else super.onBackPressed();
    }

    private String str(String name, Object... args) { return SlotMain.str(this, name, args); }

    private void askMetered() {
        ImportService.meteredOk = false;
        if (!getSystemService(ConnectivityManager.class).isActiveNetworkMetered()) {
            start(null);
            return;
        }
        new AlertDialog.Builder(this).setMessage(str("import_metered"))
                .setPositiveButton(str("import_metered_yes"), (d, w) -> {
                    ImportService.meteredOk = true;
                    start(null);
                }).setNegativeButton(android.R.string.cancel, null).show();
    }

    private void start(Intent picked) {
        Intent i = new Intent(this, ImportService.class);
        if (picked != null) {
            i.setData(picked.getData()).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        }
        i.putExtra("back", back);
        ImportService.error = null;
        startForegroundService(i);
        handler.postDelayed(refresh, 300);
    }

    private void refresh() {
        handler.removeCallbacks(refresh);
        if (back && ImportService.loaded) {      // the next start is one of a new process: SlotMain ends this one when it is closed
            text.setText(str("files_loaded"));
            for (View v : new View[] {terms, download, pick}) v.setVisibility(View.GONE);
            close.setVisibility(View.VISIBLE);
            return;
        }
        if (back && ImportService.never) {
            text.setText(ImportService.error);
            for (View v : new View[] {terms, download, pick}) v.setVisibility(View.GONE);
            close.setVisibility(View.VISIBLE);
            return;
        }
        if (!back && ImportJob.done(getFilesDir())) {
            startActivity(new Intent(Intent.ACTION_MAIN).setClass(this, SlotMain.class));
            finish();
            return;
        }
        boolean running = ImportService.running;
        download.setEnabled(!running);
        pick.setEnabled(!running);
        terms.setVisibility(running ? View.GONE : View.VISIBLE);
        if (running) {
            text.setText(ImportService.line);
            handler.postDelayed(refresh, 500);
        } else {
            String why = ImportService.error;
            text.setText((why == null ? "" : why + "\n\n")
                    + (back ? str("files_load", ImportService.NEED_BYTES / 1e9)
                    : str("import_intro", ImportService.NEED_BYTES / 1e9, getFilesDir().getUsableSpace() / 1e9)));
        }
    }
}
