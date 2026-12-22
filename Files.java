package com.ziran.modules;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.CancellationSignal;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.provider.OpenableColumns;
import android.system.Os;
import android.system.OsConstants;
import com.ziran.app.MainThread;
import com.ziran.app.ResultHost;
import java.io.ByteArrayOutputStream;
import java.io.Closeable;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.lang.ref.WeakReference;
import java.nio.ByteBuffer;
import java.nio.charset.CodingErrorAction;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;
import org.json.JSONArray;
import org.json.JSONObject;

/** Storage Access Framework picker. The C protocol validates requests. */
public final class Files {
    private static final class Job {
        int id, request;
        WeakReference<Activity> picker;
        JSONObject query, result;
        final CancellationSignal signal = new CancellationSignal();
        volatile boolean cancelled;
        volatile Closeable stream;
        Thread worker;
        java.util.ArrayList<Uri> entries;
        Photos photos;
        volatile int ready, count;
    }
    private final Context context;
    private final AtomicReference<Activity> window;
    private Job current, folder;
    private int next;
    private boolean closed;
    public Files(Context context, AtomicReference<Activity> window) {
        this.context = context;
        this.window = window;
    }
    private static JSONObject state(String name) {
        JSONObject value = new JSONObject();
        try {
            value.put("state", name);
        } catch (Exception e) {
            throw new IllegalStateException(e);
        }
        return value;
    }
    private static JSONObject error(String name) {
        JSONObject value = state("error");
        try {
            value.put("error", name);
        } catch (Exception e) {
            throw new IllegalStateException(e);
        }
        return value;
    }
    private synchronized void complete(Job job, JSONObject result) {
        if (current != job)
            return;
        if (job.cancelled || closed)
            current = null;
        else
            job.result = result;
    }
    private void selected(Job job, int code, Intent data) {
        synchronized (this) {
            if (current != job || job.cancelled || closed)
                return;
            job.picker.clear();
            if (code != Activity.RESULT_OK) {
                complete(job, state("cancelled"));
                return;
            }
            if (job.photos != null) {
                java.util.List<Uri> uris = Photos.chosen(data, job.count);
                if (uris.isEmpty()) {
                    complete(job, error("io"));
                    return;
                }
                job.count = uris.size();
                job.worker = new Thread(() -> preparePhotos(job, uris), "ziran-files");
                job.worker.start();
                return;
            }
            Uri uri = data == null ? null : data.getData();
            if (uri == null) {
                complete(job, error("io"));
                return;
            }
            job.worker = new Thread(() -> transfer(job, uri), "ziran-files");
            job.worker.start();
        }
    }
    private Photos photos(Job job) throws Exception {
        return new Photos(context, job.query, new Photos.Progress() {
            public boolean cancelled() {
                return job.cancelled;
            }
            public void ready(int count) {
                job.ready = count;
            }
        });
    }
    private void preparePhotos(Job job, java.util.List<Uri> uris) {
        JSONObject result;
        try {
            JSONArray photos = job.photos.prepare(uris);
            result = photos == null ? state("cancelled")
                                    : state("done").put("photos", photos);
        } catch (Exception e) {
            job.photos.discard();
            result = error("io");
        }
        synchronized (this) {
            // Nobody will hear of pictures that arrive after a cancellation.
            if (job.cancelled || closed)
                job.photos.discard();
            complete(job, result);
        }
    }
    private JSONObject listFolder(Job job, Uri tree) throws Exception {
        String root = DocumentsContract.getTreeDocumentId(tree);
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, root);
        String[] columns = {DocumentsContract.Document.COLUMN_DOCUMENT_ID,
            OpenableColumns.DISPLAY_NAME, DocumentsContract.Document.COLUMN_MIME_TYPE};
        JSONArray names = new JSONArray();
        job.entries = new java.util.ArrayList<>();
        try (Cursor cursor = context.getContentResolver().query(
                 children, columns, null, null, null, job.signal)) {
            if (cursor == null)
                return error("io");
            while (cursor.moveToNext()) {
                job.signal.throwIfCanceled();
                String name = cursor.getString(1);
                if (name == null || name.startsWith(".")
                    || name.getBytes(StandardCharsets.UTF_8).length > 1024
                    || DocumentsContract.Document.MIME_TYPE_DIR.equals(
                        cursor.getString(2)))
                    continue;
                if (names.length() == 1024)
                    return error("capacity");
                names.put(name);
                job.entries.add(DocumentsContract.buildDocumentUriUsingTree(
                    tree, cursor.getString(0)));
            }
        }
        Uri document = DocumentsContract.buildDocumentUriUsingTree(tree, root);
        try (Cursor cursor = context.getContentResolver().query(document,
                 new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null,
                 job.signal)) {
            if (cursor == null || !cursor.moveToFirst())
                return error("io");
            return state("done")
                .put("name", cursor.getString(0))
                .put("text", "")
                .put("names", names);
        }
    }
    private void transfer(Job job, Uri uri) {
        JSONObject result;
        try {
            if (job.query.getString("op").equals("folder")) {
                complete(job, listFolder(job, uri));
                return;
            }
            String name;
            try (Cursor cursor = context.getContentResolver().query(uri,
                     new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null,
                     job.signal)) {
                if (cursor == null || !cursor.moveToFirst())
                    throw new java.io.IOException("Missing document name");
                name = cursor.getString(0);
            }
            if (name == null || name.getBytes(StandardCharsets.UTF_8).length > 1024)
                throw new java.io.IOException("Invalid document name");
            String contents = "";
            String op = job.query.getString("op");
            if (op.equals("import") || op.equals("importStream")) {
                String failure = importDocument(job, uri);
                if (failure != null) {
                    complete(job, error(failure));
                    return;
                }
            } else if (op.equals("export")) {
                String failure = exportDocument(job, uri);
                if (failure != null) {
                    complete(job, error(failure));
                    return;
                }
            } else if (op.equals("save")) {
                byte[] bytes =
                    job.query.getString("text").getBytes(StandardCharsets.UTF_8);
                try {
                    ParcelFileDescriptor descriptor =
                        context.getContentResolver().openFileDescriptor(
                            uri, "wt", job.signal);
                    if (descriptor == null)
                        throw new java.io.IOException("Cannot open document");
                    try (OutputStream stream =
                             new ParcelFileDescriptor.AutoCloseOutputStream(
                                 descriptor)) {
                        job.stream = stream;
                        if (job.cancelled)
                            throw new java.io.IOException("Cancelled");
                        stream.write(bytes);
                        stream.flush();
                    }
                } finally {
                    java.util.Arrays.fill(bytes, (byte) 0);
                }
            } else {
                int limit = job.query.getInt("maxBytes");
                ParcelFileDescriptor descriptor =
                    context.getContentResolver().openFileDescriptor(
                        uri, "r", job.signal);
                if (descriptor == null)
                    throw new java.io.IOException("Cannot open document");
                byte[] bytes;
                try (InputStream stream =
                         new ParcelFileDescriptor.AutoCloseInputStream(descriptor)) {
                    job.stream = stream;
                    ByteArrayOutputStream output = new ByteArrayOutputStream();
                    byte[] chunk = new byte[8192];
                    int size = 0;
                    while (true) {
                        if (job.cancelled)
                            throw new java.io.IOException("Cancelled");
                        int count = stream.read(
                            chunk, 0, Math.min(chunk.length, limit + 1 - size));
                        if (count < 0)
                            break;
                        size += count;
                        if (size > limit) {
                            complete(job, error("size"));
                            return;
                        }
                        output.write(chunk, 0, count);
                    }
                    bytes = output.toByteArray();
                }
                try {
                    contents = StandardCharsets.UTF_8.newDecoder()
                                   .onMalformedInput(CodingErrorAction.REPORT)
                                   .onUnmappableCharacter(CodingErrorAction.REPORT)
                                   .decode(ByteBuffer.wrap(bytes))
                                   .toString();
                } catch (java.nio.charset.CharacterCodingException e) {
                    complete(job, error("utf8"));
                    return;
                } finally {
                    java.util.Arrays.fill(bytes, (byte) 0);
                }
            }
            result = state("done");
            result.put("name", name);
            result.put("text", contents);
        } catch (SecurityException e) {
            result = error("permission");
        } catch (Exception e) {
            result = error("io");
        } finally {
            job.stream = null;
            try {
                job.query.put("text", "");
            } catch (Exception ignored) {
            }
        }
        complete(job, result);
    }
    private String importDocument(Job job, Uri uri) throws Exception {
        File root = new File(job.query.getString("root"));
        int limit = job.query.getInt("maxBytes");
        if (!OsConstants.S_ISDIR(Os.lstat(root.getPath()).st_mode))
            return "io";
        File temporary = File.createTempFile(".import-", ".tmp", root);
        boolean moved = false;
        try {
            ParcelFileDescriptor descriptor =
                context.getContentResolver().openFileDescriptor(uri, "r", job.signal);
            if (descriptor == null)
                return "io";
            try (InputStream input =
                     new ParcelFileDescriptor.AutoCloseInputStream(descriptor);
                FileOutputStream output = new FileOutputStream(temporary)) {
                job.stream = input;
                byte[] chunk = new byte[65536];
                long size = 0;
                while (true) {
                    if (job.cancelled)
                        return "io";
                    int count = input.read(chunk);
                    if (count < 0)
                        break;
                    size += count;
                    if (size > limit)
                        return "size";
                    output.write(chunk, 0, count);
                }
                output.getFD().sync();
            }
            if (job.cancelled)
                return "io";
            moved = temporary.renameTo(new File(root, job.query.getString("name")));
            return moved ? null : "io";
        } finally {
            if (!moved)
                temporary.delete();
        }
    }
    private String exportDocument(Job job, Uri uri) throws Exception {
        File source =
            new File(job.query.getString("root"), job.query.getString("name"));
        int limit = job.query.getInt("maxBytes");
        boolean written = false;
        try {
            android.system.StructStat info = Os.lstat(source.getPath());
            if (!OsConstants.S_ISREG(info.st_mode))
                return "io";
            if (info.st_size > limit)
                return "size";
            ParcelFileDescriptor descriptor =
                context.getContentResolver().openFileDescriptor(uri, "wt", job.signal);
            if (descriptor == null)
                return "io";
            try (FileInputStream input = new FileInputStream(source);
                OutputStream output =
                    new ParcelFileDescriptor.AutoCloseOutputStream(descriptor)) {
                job.stream = output;
                byte[] chunk = new byte[65536];
                long size = 0;
                while (true) {
                    if (job.cancelled)
                        return "io";
                    int count = input.read(chunk);
                    if (count < 0)
                        break;
                    size += count;
                    if (size > limit)
                        return "size";
                    output.write(chunk, 0, count);
                }
                output.flush();
            }
            written = !job.cancelled;
            return written ? null : "io";
        } finally {
            if (!written) {
                try {
                    DocumentsContract.deleteDocument(context.getContentResolver(), uri);
                } catch (Exception ignored) {
                }
            }
        }
    }
    private static void interrupt(Job job) {
        job.signal.cancel();
        Closeable stream = job.stream;
        if (stream != null)
            try {
                stream.close();
            } catch (Exception ignored) {
            }
        if (job.worker != null)
            job.worker.interrupt();
    }
    private static void closePicker(Job job) {
        Activity activity = job.picker.get();
        if (activity != null) {
            ((ResultHost) activity).removeResult(job.request);
            activity.finishActivity(job.request);
            job.picker.clear();
        }
    }
    /**
     * ZX and games run their program on their own thread; the picker and its
     * activity belong to the main thread, which answers within two seconds.
     */
    public String call(String request) {
        if (Looper.myLooper() == Looper.getMainLooper() || polling(request))
            return handle(request);
        final String[] reply = {null};
        try {
            if (!MainThread.run(() -> reply[0] = handle(request), 2, TimeUnit.SECONDS))
                return error("unavailable").toString();
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return error("unavailable").toString();
        }
        return reply[0];
    }
    /**
     * Polls only read the job's state, so they answer on the caller's thread:
     * while a game's activity pauses for the picker, the main thread waits
     * for that game's thread.
     */
    private static boolean polling(String request) {
        try {
            return new JSONObject(request).optString("op").equals("poll");
        } catch (Exception e) {
            return false;
        }
    }
    private synchronized String handle(String request) {
        if (closed)
            return error("closed").toString();
        try {
            if (request.length() > 6300000)
                return error("request").toString();
            JSONObject query = new JSONObject(request);
            String op = query.getString("op");
            if (op.equals("cancel") && folder != null
                && folder.id == query.getInt("id")) {
                folder = null;
                return state("cancelled").toString();
            }
            if (op.equals("entry")) {
                int index = query.getInt("index");
                if (current != null || next == Integer.MAX_VALUE || folder == null
                    || folder.id != query.getInt("id") || index < 0
                    || index >= folder.entries.size())
                    return error("unavailable").toString();
                Uri uri = folder.entries.get(index);
                Job job = new Job();
                job.query = query;
                job.id = ++next;
                job.worker = new Thread(() -> transfer(job, uri), "ziran-files");
                current = job;
                job.worker.start();
                return state("started").put("id", job.id).toString();
            }
            if (op.equals("folder") || op.equals("open") || op.equals("save")
                || op.equals("photos") || op.equals("import")
                || op.equals("importStream") || op.equals("export")) {
                Activity attached = window.get();
                if (!(attached instanceof ResultHost) || attached.isFinishing())
                    return error("unavailable").toString();
                Activity activity = attached;
                ResultHost results = (ResultHost) attached;
                if (current != null)
                    return error("busy").toString();
                if (next == Integer.MAX_VALUE)
                    return error("capacity").toString();
                Job job = new Job();
                job.id = ++next;
                job.query = query;
                job.picker = new WeakReference<>(activity);
                boolean creating = op.equals("save") || op.equals("export");
                Intent intent;
                if (op.equals("photos")) {
                    job.photos = photos(job);
                    job.count = query.getInt("count");
                    intent = Photos.picker(job.count);
                } else if (op.equals("folder")) {
                    intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
                    intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                } else {
                    intent = new Intent(creating ? Intent.ACTION_CREATE_DOCUMENT
                                                 : Intent.ACTION_OPEN_DOCUMENT);
                    intent.addCategory(Intent.CATEGORY_OPENABLE);
                    JSONArray types = query.getJSONArray("types");
                    String[] mime = new String[types.length()];
                    for (int i = 0; i < mime.length; i++)
                        mime[i] = types.getString(i);
                    intent.setType(creating ? mime[0] : "*/*");
                    intent.putExtra(Intent.EXTRA_MIME_TYPES, mime);
                    if (creating)
                        intent.putExtra(Intent.EXTRA_TITLE,
                            query.getString(
                                op.equals("export") ? "suggested" : "name"));
                }
                try {
                    job.request = results.registerResult(
                        (code, data) -> selected(job, code, data));
                    current = job;
                    activity.startActivityForResult(intent, job.request);
                } catch (Exception e) {
                    results.removeResult(job.request);
                    current = null;
                    return error(
                        e instanceof SecurityException ? "permission" : "unavailable")
                        .toString();
                }
                JSONObject result = state("started");
                result.put("id", job.id);
                return result.toString();
            }
            if (!op.equals("poll") && !op.equals("cancel"))
                return error("request").toString();
            long id = query.getLong("id");
            if (id < 1 || id > Integer.MAX_VALUE)
                return error("request").toString();
            Job job = current;
            if (job == null || job.id != id || job.cancelled)
                return error("unknown").toString();
            if (op.equals("cancel")) {
                job.cancelled = true;
                if (job.worker == null) {
                    closePicker(job);
                    current = null;
                } else {
                    interrupt(job);
                    if (job.result != null) {
                        current = null;
                        if (job.photos != null)
                            job.photos.discard();
                    }
                }
                return state("cancelled").toString();
            }
            if (job.result == null)
                return job.photos == null || job.worker == null
                    ? state("pending").toString()
                    : state("pending")
                          .put("ready", job.ready)
                          .put("count", job.count)
                          .toString();
            current = null;
            if (job.result.has("names"))
                folder = job;
            return job.result.toString();
        } catch (Exception e) {
            return error("request").toString();
        }
    }
    public void close() {
        Job job;
        synchronized (this) {
            closed = true;
            folder = null;
            job = current;
            current = null;
            if (job != null) {
                job.cancelled = true;
                if (job.worker == null)
                    closePicker(job);
                interrupt(job);
            }
        }
        if (job != null && job.worker != null) {
            boolean interrupted = false;
            while (job.worker.isAlive())
                try {
                    job.worker.join();
                } catch (InterruptedException e) {
                    interrupted = true;
                }
            if (interrupted)
                Thread.currentThread().interrupt();
        }
    }
}
