package com.aino.player;

import android.app.NativeActivity;
import android.net.ConnectivityManager;
import android.net.Network;
import android.os.Build;
import android.os.Bundle;
import android.view.DisplayCutout;
import android.view.View;
import android.view.WindowInsets;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.provider.OpenableColumns;
import com.aino.player.core.HttpBridge;
import com.aino.player.playback.PlaybackService;
import java.io.*;
import java.nio.file.Files;
import java.util.*;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.atomic.AtomicReference;

// aino owns the surface, touch input, navigation and all widgets.
public final class MainActivity extends NativeActivity {
    static { System.loadLibrary("main"); }
    public static native void command(String name, long value);
    private volatile boolean closing;
    private static final int DOCUMENT = 42;

    // The NativeActivity surface fills the window. Keep system bars separate from the
    // IME, which aino already handles through its own bridge.
    private static native void networkChanged(long handle);
    private ConnectivityManager connectivity;
    private Network currentNetwork;
    private final ConnectivityManager.NetworkCallback networkCallback = new ConnectivityManager.NetworkCallback() {
        @Override public void onAvailable(Network network) {
            if (closing) return;
            currentNetwork = network;
            networkChanged(network.getNetworkHandle());
        }
        @Override public void onLost(Network network) {
            if (!closing && network.equals(currentNetwork)) {
                currentNetwork = null;
                networkChanged(0);
            }
        }
    };
    private static native void systemInsets(int left, int top, int right, int bottom);

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        View decor = getWindow().getDecorView();
        if (Build.VERSION.SDK_INT >= 30) getWindow().setDecorFitsSystemWindows(false);
        else decor.setSystemUiVisibility(View.SYSTEM_UI_FLAG_LAYOUT_STABLE |
                View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
        decor.setOnApplyWindowInsetsListener((view, insets) -> {
            if (Build.VERSION.SDK_INT >= 30) {
                android.graphics.Insets bars = insets.getInsets(WindowInsets.Type.systemBars() |
                        WindowInsets.Type.displayCutout() | WindowInsets.Type.mandatorySystemGestures());
                systemInsets(bars.left, bars.top, bars.right, bars.bottom);
            } else {
                DisplayCutout cutout = insets.getDisplayCutout();
                android.graphics.Insets bars = android.graphics.Insets.max(insets.getStableInsets(),
                        insets.getMandatorySystemGestureInsets());
                systemInsets(Math.max(bars.left, cutout == null ? 0 : cutout.getSafeInsetLeft()),
                        Math.max(bars.top, cutout == null ? 0 : cutout.getSafeInsetTop()),
                        Math.max(bars.right, cutout == null ? 0 : cutout.getSafeInsetRight()),
                        Math.max(bars.bottom, cutout == null ? 0 : cutout.getSafeInsetBottom()));
            }
            return view.onApplyWindowInsets(insets);
        });
        decor.requestApplyInsets();
        connectivity = getSystemService(ConnectivityManager.class);
        try {
            connectivity.registerDefaultNetworkCallback(networkCallback);
        } catch (RuntimeException unavailable) {
            connectivity = null;
        }
    }

    @Override public void onBackPressed() { command("back", 0); }
    public String legacyPreferences() {
        return new org.json.JSONObject(getSharedPreferences("aino_prefs", MODE_PRIVATE).getAll()).toString();
    }

    public void copyText(String value) {
        getSystemService(android.content.ClipboardManager.class).setPrimaryClip(
            android.content.ClipData.newPlainText("Aino Player", value));
    }
    public void minimize() { runOnUiThread(() -> moveTaskToBack(true)); }

    public void publish(String title, String artist, long position, long duration, int state) {
        runOnUiThread(() -> {
            if (closing) return;
            Intent intent = new Intent(this, PlaybackService.class);
            if (state == 0) { stopService(intent); return; }
            intent.putExtra("title", title).putExtra("artist", artist).putExtra("position", position)
                .putExtra("duration", duration).putExtra("state", state);
            try {
                if (state == 1) startForegroundService(intent);
                else if (PlaybackService.active) startService(intent);
            } catch (IllegalStateException e) {
                if (state == 1) command("pause", 0);
            }
        });
    }

    private static final class Selection {
        final CountDownLatch done = new CountDownLatch(1);
        final int kind;
        final String option;
        String[] paths = {};
        Exception error;
        int entries;
        Selection(int kind, String option) { this.kind = kind; this.option = option; }
    }
    private final AtomicReference<Selection> pending = new AtomicReference<>();

    // Called only on native workers. onDestroy unblocks them before aino joins the player thread.
    public String[] documents(int kind, boolean multiple, String option) throws Exception {
        Selection job = new Selection(kind, option);
        if (closing || !pending.compareAndSet(null, job)) throw new IOException("选择器忙");
        try {
            if (closing) return job.paths;
            runOnUiThread(() -> {
                if (closing) return;
                try {
                    Intent intent;
                    if (kind == -1) intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
                    else if (kind == 4) intent = new Intent(Intent.ACTION_CREATE_DOCUMENT)
                        .addCategory(Intent.CATEGORY_OPENABLE)
                        .setType(option.endsWith(".json") ? "application/json" : "audio/*")
                        .putExtra(Intent.EXTRA_TITLE, new File(option).getName());
                    else intent = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
                        .setType(kind == 1 ? "audio/*" : "*/*").putExtra(Intent.EXTRA_ALLOW_MULTIPLE, multiple);
                    startActivityForResult(intent, DOCUMENT);
                } catch (Exception e) { job.error = e; job.done.countDown(); }
            });
            job.done.await();
            if (job.error != null) throw job.error;
            return job.paths;
        } finally { pending.compareAndSet(job, null); }
    }

    private String safeName(String name) throws IOException {
        if (name == null || name.trim().isEmpty() || name.equals(".") || name.equals("..")
                || name.contains("/") || name.contains("\\")) throw new IOException("文件名无效");
        return name;
    }
    private String displayName(Uri uri) throws IOException {
        try (Cursor rows = getContentResolver().query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null,null,null)) {
            if (rows != null && rows.moveToFirst()) return safeName(rows.getString(0));
            throw new IOException("未返回文件名");
        }
    }
    private void copy(InputStream in, OutputStream out, long limit) throws IOException {
        byte[] buf = new byte[65536];
        int n;
        while ((n = in.read(buf)) >= 0) {
            if (closing || (limit -= n) < 0) throw new IOException("文件过大或已取消");
            out.write(buf, 0, n);
        }
    }
    private String importFile(Uri uri, File dir, String name, int kind) throws IOException {
        String lower = name.toLowerCase(Locale.ROOT);
        if ((kind == 2 && !lower.endsWith(".js")) || (kind == 0 && !lower.matches(".*[.](txt|lrc)"))
                || (kind == 3 && !lower.matches(".*[.](json|m3u8?)"))) throw new IOException("格式不符");
        File target = new File(dir, name);
        if (!target.createNewFile()) throw new IOException("文件重名");
        try (InputStream in = getContentResolver().openInputStream(uri);
             OutputStream out = new FileOutputStream(target)) {
            copy(in, out, kind == 2 ? 8388608L : Long.MAX_VALUE);
        }
        return target.getPath();
    }
    private void importTree(Selection job, Uri tree, String id, File dir, int depth) throws IOException {
        if (depth > 32) throw new IOException("文件夹层数过多");
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, id);
        String[] columns = {Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME, Document.COLUMN_MIME_TYPE};
        try (Cursor rows = getContentResolver().query(children, columns, null,null,null)) {
            if (rows == null) throw new IOException("无法读取文件夹");
            while (rows.moveToNext()) {
                if (closing || ++job.entries > 10000) throw new IOException("文件过多或已取消");
                String child = rows.getString(0), name = safeName(rows.getString(1));
                if (Document.MIME_TYPE_DIR.equals(rows.getString(2))) {
                    if (!job.option.equals("recursive")) continue;
                    File next = new File(dir, name);
                    if (!next.mkdir()) throw new IOException("无法创建文件夹");
                    importTree(job, tree, child, next, depth + 1);
                } else if (name.toLowerCase(Locale.ROOT).matches(".*[.](mp3|flac|wav|wave|m4a|aac|ogg|oga|opus|webm|lrc)")) {
                    importFile(DocumentsContract.buildDocumentUriUsingTree(tree, child), dir, name, 1);
                }
            }
        }
    }
    private static void discard(File dir) {
        File[] entries = dir.listFiles();
        if (entries != null) for (File child : entries) discard(child);
        dir.delete();
    }
    @Override protected void onActivityResult(int code, int result, Intent data) {
        super.onActivityResult(code, result, data);
        Selection job = pending.get();
        if (code != DOCUMENT || job == null) return;
        if (result != RESULT_OK || data == null) { job.done.countDown(); return; }
        new Thread(() -> {
            File temp = null;
            try {
                Uri uri = data.getData();
                if (job.kind == 4) {
                    File file = new File(job.option).getCanonicalFile();
                    if (!file.getPath().startsWith(getFilesDir().getCanonicalPath() + "/") &&
                        !file.getPath().startsWith(getCacheDir().getCanonicalPath() + "/")) throw new IOException("无权导出");
                    try (InputStream in = new FileInputStream(file);
                         OutputStream out = getContentResolver().openOutputStream(uri, "wt")) {
                        copy(in, out, Long.MAX_VALUE);
                    }
                    job.paths = new String[]{job.option};
                } else {
                    File base = job.kind == 2 || job.kind == 3 ? getCacheDir() : getFilesDir();
                    temp = Files.createTempDirectory(base.toPath(), "import-").toFile();
                    if (job.kind == -1) {
                        importTree(job, uri, DocumentsContract.getTreeDocumentId(uri), temp, 0);
                        job.paths = new String[]{temp.getPath()};
                    } else {
                        int count = data.getClipData() == null ? 1 : data.getClipData().getItemCount();
                        String[] paths = new String[count];
                        for (int i = 0; i < count; ++i) {
                            Uri selected = data.getClipData() == null ? uri : data.getClipData().getItemAt(i).getUri();
                            paths[i] = importFile(selected, temp, displayName(selected), job.kind);
                        }
                        job.paths = paths;
                    }
                }
            } catch (Exception e) {
                job.error = e;
                if (temp != null) discard(temp);
            } finally { job.done.countDown(); }
        }, "aino-documents").start();
    }

    @Override protected void onDestroy() {
        closing = true;
        if (connectivity != null) connectivity.unregisterNetworkCallback(networkCallback);
        Selection job = pending.get();
        if (job != null) job.done.countDown();
        HttpBridge.cancelAll();
        stopService(new Intent(this, PlaybackService.class));
        super.onDestroy();
    }
}
