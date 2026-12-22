package com.ziran.modules;

import android.content.Context;
import android.net.Uri;
import android.os.Debug;
import java.io.File;
import java.util.ArrayList;
import java.util.List;
import org.json.JSONArray;
import org.json.JSONObject;

/** Runs the Android provider's picture step on files, without its picker. */
public final class PhotosCheck {
    public static void main(String[] args) throws Exception {
        android.os.Looper.prepareMainLooper();
        Class<?> thread = Class.forName("android.app.ActivityThread");
        Object system = thread.getMethod("systemMain").invoke(null);
        Context context =
            (Context) thread.getMethod("getSystemContext").invoke(system);
        JSONObject query = new JSONObject()
                               .put("root", args[0])
                               .put("name", "out")
                               .put("edge", 2560)
                               .put("preview", 512)
                               .put("quality", 85);
        List<Uri> uris = new ArrayList<>();
        for (int i = 1; i < args.length; i++) uris.add(Uri.fromFile(new File(args[i])));
        long[] peak = {0}, start = {System.nanoTime()};
        Photos photos = new Photos(context, query, new Photos.Progress() {
            public boolean cancelled() {
                return false;
            }
            public void ready(int count) {
                long now = System.nanoTime();
                System.out.println("time " + (now - start[0]) / 1000000);
                start[0] = now;
            }
        });
        Thread watch = new Thread(() -> {
            while (true) {
                peak[0] = Math.max(peak[0], Debug.getNativeHeapAllocatedSize());
                try {
                    Thread.sleep(5);
                } catch (InterruptedException e) {
                    return;
                }
            }
        });
        watch.start();
        JSONArray done = photos.prepare(uris);
        watch.interrupt();
        for (int i = 0; i < done.length(); i++) {
            JSONObject item = done.getJSONObject(i);
            System.out.println(item.has("error")
                    ? "error " + item.getString("error")
                    : file(item, "photo") + " " + file(item, "preview"));
        }
        System.out.println("memory " + peak[0] / 1048576);
        System.exit(0);
    }
    private static String file(JSONObject item, String key) throws Exception {
        JSONObject file = item.getJSONObject(key);
        return file.getString("file") + " " + file.getInt("width") + " "
            + file.getInt("height") + " " + file.getLong("bytes");
    }
}
