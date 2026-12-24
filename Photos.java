package com.ziran.modules;

import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.media.ExifInterface;
import android.net.Uri;
import android.os.Build;
import android.os.ParcelFileDescriptor;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.List;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** Upright JPEG copies of chosen pictures, without their metadata. */
final class Photos {
    private static final long SOURCE_BYTES = 128L * 1024 * 1024;
    private static final long SOURCE_PIXELS = 256L * 1000 * 1000;

    /** Why one picture could not be prepared; the others go on. */
    private static final class Failure extends Exception {
        Failure(String reason) {
            super(reason);
        }
    }

    interface Progress {
        boolean cancelled();
        void ready(int count);
    }

    private final Context context;
    private final File root;
    private final int edge, preview, quality;
    private final Progress progress;
    private final List<File> written = new ArrayList<>();

    Photos(Context context, JSONObject query, Progress progress) throws JSONException {
        this.context = context;
        this.progress = progress;
        root = new File(query.getString("root"));
        edge = query.getInt("edge");
        preview = query.getInt("preview");
        quality = query.getInt("quality");
    }

    /** The system's photo picker needs no permission; older systems show documents. */
    static Intent picker(int count) {
        Intent intent;
        if (Build.VERSION.SDK_INT >= 33) {
            intent = new Intent("android.provider.action.PICK_IMAGES");
            if (count > 1)
                intent.putExtra("android.provider.extra.PICK_IMAGES_MAX", count);
        } else {
            intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            intent.addCategory(Intent.CATEGORY_OPENABLE);
            intent.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, count > 1);
        }
        intent.setType("image/*");
        return intent;
    }

    static List<Uri> chosen(Intent data, int count) {
        List<Uri> uris = new ArrayList<>();
        if (data != null && data.getClipData() != null)
            for (int i = 0; i < data.getClipData().getItemCount(); i++) {
                Uri uri = data.getClipData().getItemAt(i).getUri();
                if (uri != null && uris.size() < count && !uris.contains(uri))
                    uris.add(uri);
            }
        else if (data != null && data.getData() != null)
            uris.add(data.getData());
        return uris;
    }

    /** Returns null when it was cancelled; nothing is left behind then. */
    JSONArray prepare(List<Uri> uris) throws JSONException {
        JSONArray photos = new JSONArray();
        for (int i = 0; i < uris.size() && !progress.cancelled(); i++) {
            JSONObject item = new JSONObject();
            int before = written.size();
            String reason = null;
            try {
                one(uris.get(i), item);
            } catch (Failure e) {
                reason = e.getMessage();
            } catch (OutOfMemoryError e) {
                reason = "size";
            } catch (IOException | RuntimeException e) {
                reason = "io";
            }
            if (reason != null) {
                remove(before);
                item = new JSONObject().put("error", reason);
            }
            photos.put(item);
            progress.ready(i + 1);
        }
        if (progress.cancelled()) {
            remove(0);
            return null;
        }
        return photos;
    }

    void discard() {
        remove(0);
    }

    private void remove(int from) {
        while (written.size() > from)
            written.remove(written.size() - 1).delete();
    }

    private void one(Uri uri, JSONObject item)
        throws Failure, IOException, JSONException {
        // The decoder reads the picture more than once.
        File source = File.createTempFile(".import-", ".tmp", root);
        Bitmap image = null;
        try {
            copy(uri, source);
            image = decode(source.getPath());
            if (progress.cancelled())
                throw new IOException("Cancelled");
            item.put("photo", store(image, image.getWidth(), image.getHeight()));
            image = reduced(image, preview);
            float scale = Math.min(
                1f, preview / (float) Math.max(image.getWidth(), image.getHeight()));
            item.put("preview",
                store(image, Math.max(1, Math.round(image.getWidth() * scale)),
                    Math.max(1, Math.round(image.getHeight() * scale))));
        } finally {
            if (image != null)
                image.recycle();
            source.delete();
        }
    }

    private void copy(Uri uri, File target) throws Failure, IOException {
        ContentResolver resolver = context.getContentResolver();
        ParcelFileDescriptor descriptor = resolver.openFileDescriptor(uri, "r");
        if (descriptor == null)
            throw new IOException("Cannot open picture");
        try (InputStream input =
                 new ParcelFileDescriptor.AutoCloseInputStream(descriptor);
            FileOutputStream output = new FileOutputStream(target)) {
            byte[] chunk = new byte[65536];
            long size = 0;
            for (int count; (count = input.read(chunk)) >= 0;) {
                size += count;
                if (size > SOURCE_BYTES)
                    throw new Failure("size");
                if (progress.cancelled())
                    throw new IOException("Cancelled");
                output.write(chunk, 0, count);
            }
        }
    }

    /** Halves until one more step would make it smaller than EDGE. */
    private static Bitmap reduced(Bitmap image, int edge) {
        while (Math.max(image.getWidth(), image.getHeight()) >= 2 * edge) {
            Bitmap half =
                Bitmap.createScaledBitmap(image, Math.max(1, image.getWidth() / 2),
                    Math.max(1, image.getHeight() / 2), true);
            if (half != image)
                image.recycle();
            image = half;
        }
        return image;
    }

    private static native Bitmap decodeHeif(String path) throws Failure;

    // Called by the native decoder only after validating the decoded plane.
    private static Bitmap bitmap(int width, int height) {
        return Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
    }

    private Bitmap decode(String path) throws Failure, IOException {
        BitmapFactory.Options options = new BitmapFactory.Options();
        options.inJustDecodeBounds = true;
        BitmapFactory.decodeFile(path, options);
        int width = options.outWidth, height = options.outHeight;
        boolean known = width > 0 && height > 0;
        if (known && (long) width * height > SOURCE_PIXELS)
            throw new Failure("size");
        String type = options.outMimeType == null ? "" : options.outMimeType;
        options.inJustDecodeBounds = false;
        options.inSampleSize = 1;
        // A 50 megapixel photo is read at half or a quarter of its size.
        while (Math.max(width, height) / (options.inSampleSize * 2) >= edge)
            options.inSampleSize *= 2;
        Bitmap image = known ? BitmapFactory.decodeFile(path, options) : null;
        if (image == null) {
            if (progress.cancelled())
                throw new IOException("Cancelled");
            image = decodeHeif(path);
            if (Math.max(image.getWidth(), image.getHeight()) <= edge)
                return image;
            type = "image/heif";
        }
        // The decoder has already turned HEIC and AVIF pictures.
        int orientation = type.equals("image/jpeg") || type.equals("image/webp")
            ? orientation(path)
            : ExifInterface.ORIENTATION_NORMAL;
        width = image.getWidth();
        height = image.getHeight();
        float scale = Math.min(1f, edge / (float) Math.max(width, height));
        int w = Math.max(1, Math.round(width * scale));
        int h = Math.max(1, Math.round(height * scale));
        Matrix turn = new Matrix();
        turn.setScale(w / (float) width, h / (float) height);
        boolean sideways = turn(turn, orientation, w, h);
        try {
            // White shows through transparent parts, as on paper.
            Bitmap upright = Bitmap.createBitmap(
                sideways ? h : w, sideways ? w : h, Bitmap.Config.ARGB_8888);
            Canvas canvas = new Canvas(upright);
            canvas.drawColor(Color.WHITE);
            canvas.drawBitmap(
                image, turn, new Paint(Paint.FILTER_BITMAP_FLAG | Paint.DITHER_FLAG));
            return upright;
        } finally {
            image.recycle();
        }
    }

    private static int orientation(String path) {
        try {
            return new ExifInterface(path).getAttributeInt(
                ExifInterface.TAG_ORIENTATION, ExifInterface.ORIENTATION_NORMAL);
        } catch (IOException e) {
            // Broken metadata says nothing about the picture.
            return ExifInterface.ORIENTATION_NORMAL;
        }
    }

    /** Adds the turn of a W by H picture; returns whether width and height swap. */
    private static boolean turn(Matrix matrix, int orientation, int w, int h) {
        switch (orientation) {
            case ExifInterface.ORIENTATION_FLIP_HORIZONTAL:
                matrix.postScale(-1, 1);
                matrix.postTranslate(w, 0);
                return false;
            case ExifInterface.ORIENTATION_ROTATE_180:
                matrix.postRotate(180);
                matrix.postTranslate(w, h);
                return false;
            case ExifInterface.ORIENTATION_FLIP_VERTICAL:
                matrix.postScale(1, -1);
                matrix.postTranslate(0, h);
                return false;
            case ExifInterface.ORIENTATION_TRANSPOSE:
                matrix.postRotate(90);
                matrix.postScale(-1, 1);
                return true;
            case ExifInterface.ORIENTATION_ROTATE_90:
                matrix.postRotate(90);
                matrix.postTranslate(h, 0);
                return true;
            case ExifInterface.ORIENTATION_TRANSVERSE:
                matrix.postRotate(-90);
                matrix.postScale(-1, 1);
                matrix.postTranslate(h, w);
                return true;
            case ExifInterface.ORIENTATION_ROTATE_270:
                matrix.postRotate(-90);
                matrix.postTranslate(0, w);
                return true;
            default:
                return false;
        }
    }

    /** Keeps the same picture once, under the SHA-256 of its bytes. */
    private JSONObject store(Bitmap image, int width, int height)
        throws IOException, JSONException {
        Bitmap picture = image.getWidth() == width && image.getHeight() == height
            ? image
            : Bitmap.createScaledBitmap(image, width, height, true);
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        try {
            if (!picture.compress(Bitmap.CompressFormat.JPEG, quality, bytes))
                throw new IOException("Cannot write picture");
        } finally {
            if (picture != image)
                picture.recycle();
        }
        byte[] jpeg = bytes.toByteArray();
        File target = new File(root, sha256(jpeg) + ".jpg");
        if (!target.exists()) {
            File temporary = File.createTempFile(".import-", ".tmp", root);
            try {
                try (FileOutputStream output = new FileOutputStream(temporary)) {
                    output.write(jpeg);
                    output.getFD().sync();
                }
                if (!temporary.renameTo(target))
                    throw new IOException("Cannot name picture");
                written.add(target);
            } finally {
                temporary.delete();
            }
        }
        return new JSONObject()
            .put("file", target.getName())
            .put("width", width)
            .put("height", height)
            .put("bytes", jpeg.length);
    }

    private static String sha256(byte[] bytes) {
        try {
            StringBuilder hex = new StringBuilder();
            for (byte b : MessageDigest.getInstance("SHA-256").digest(bytes))
                hex.append(Character.forDigit((b >> 4) & 15, 16))
                    .append(Character.forDigit(b & 15, 16));
            return hex.toString();
        } catch (NoSuchAlgorithmException e) {
            throw new IllegalStateException(e);
        }
    }
}
