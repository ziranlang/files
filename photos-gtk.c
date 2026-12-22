/* Upright JPEG copies of chosen pictures, without their metadata. */
#include "photos-gtk.h"

#include <errno.h>
#include <fcntl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <string.h>
#include <unistd.h>

enum { SOURCE_BYTES = 128 * 1024 * 1024, SOURCE_PIXELS = 256 * 1000 * 1000 };

typedef struct {
  int edge, bounded;
} Bounds;

int files_write(int fd, const char *bytes, size_t length) {
  while (length) {
    ssize_t written = write(fd, bytes, length);
    if (written < 0 && errno == EINTR) {
      continue;
    }
    if (written <= 0) {
      return 0;
    }
    bytes += written;
    length -= (size_t)written;
  }
  return 1;
}

int files_temporary(int root, char *name) {
  for (int attempt = 0; attempt < 16; attempt++) {
    g_snprintf(name, 64, ".import-%08x.tmp", g_random_int());
    int fd =
        openat(root, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd >= 0 || errno != EEXIST) {
      return fd;
    }
  }
  return -1;
}

static void fit(int *width, int *height, int edge) {
  int longest = MAX(*width, *height);
  if (longest > edge) {
    *width = MAX(1, (int)(((gint64)*width * edge + longest / 2) / longest));
    *height = MAX(1, (int)(((gint64)*height * edge + longest / 2) / longest));
  }
}

/* Asks the decoder for the final size: large photos then need little memory. */
static void sized(GdkPixbufLoader *loader, int width, int height, void *data) {
  Bounds *bounds = data;
  bounds->bounded = width > 0 && height > 0 && width <= SOURCE_PIXELS / height;
  if (bounds->bounded) {
    fit(&width, &height, bounds->edge);
  } else {
    width = height = 1;
  }
  gdk_pixbuf_loader_set_size(loader, width, height);
}

static GdkPixbuf *decode(GFile *source, int edge, const char **error,
                         GCancellable *cancel) {
  if (g_file_query_file_type(source, G_FILE_QUERY_INFO_NONE, cancel) !=
      G_FILE_TYPE_REGULAR) {
    *error = "io";
    return NULL;
  }
  GFileInputStream *stream = g_file_read(source, cancel, NULL);
  if (!stream) {
    *error = "io";
    return NULL;
  }
  Bounds bounds = {edge, 0};
  GdkPixbufLoader *loader = gdk_pixbuf_loader_new();
  g_signal_connect(loader, "size-prepared", G_CALLBACK(sized), &bounds);
  guchar buffer[65536];
  size_t total = 0;
  for (;;) {
    gssize count = g_input_stream_read(G_INPUT_STREAM(stream), buffer, sizeof buffer,
                                       cancel, NULL);
    if (count <= 0) {
      *error = count ? "io" : *error;
      break;
    }
    total += (size_t)count;
    if (total > SOURCE_BYTES) {
      *error = "size";
      break;
    }
    if (!gdk_pixbuf_loader_write(loader, buffer, (gsize)count, NULL)) {
      *error = "format";
      break;
    }
  }
  g_object_unref(stream);
  /* A cut off picture fails here. */
  if (!gdk_pixbuf_loader_close(loader, NULL) && !*error) {
    *error = "format";
  }
  GdkPixbuf *image = *error ? NULL : gdk_pixbuf_loader_get_pixbuf(loader);
  if (image && !bounds.bounded) {
    *error = "size";
    image = NULL;
  }
  image = image ? gdk_pixbuf_apply_embedded_orientation(image) : NULL;
  g_object_unref(loader);
  if (!image && !*error) {
    *error = "format";
  }
  return image;
}

/* JPEG has no transparency: what shows through is white, as on paper. */
static GdkPixbuf *flat(GdkPixbuf *image, int edge) {
  int width = gdk_pixbuf_get_width(image), height = gdk_pixbuf_get_height(image);
  int w = width, h = height;
  fit(&w, &h, edge);
  GdkPixbuf *out = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, w, h);
  if (out) {
    gdk_pixbuf_fill(out, 0xffffffff);
    gdk_pixbuf_composite(image, out, 0, 0, w, h, 0, 0, (double)w / width,
                         (double)h / height, GDK_INTERP_BILINEAR, 255);
  }
  return out;
}

static int store(GdkPixbuf *image, int root, int edge, int quality,
                 FilesPhotoFile *file, const char **error) {
  GdkPixbuf *picture = flat(image, edge);
  gchar *bytes = NULL, level[8], temporary[64];
  gsize length = 0;
  g_snprintf(level, sizeof level, "%d", quality);
  int saved = picture && gdk_pixbuf_save_to_buffer(picture, &bytes, &length, "jpeg",
                                                   NULL, "quality", level, NULL);
  char *hash =
      saved ? g_compute_checksum_for_data(G_CHECKSUM_SHA256, (guchar *)bytes, length)
            : NULL;
  char *name = g_strconcat(hash ? hash : "", ".jpg", NULL);
  int there = hash && !faccessat(root, name, F_OK, AT_SYMLINK_NOFOLLOW);
  int fd = hash && !there ? files_temporary(root, temporary) : -1;
  g_free(hash);
  if (fd >= 0) {
    saved = files_write(fd, bytes, length) && !fsync(fd);
    saved = !close(fd) && saved && !renameat(root, temporary, root, name);
    if (!saved) {
      unlinkat(root, temporary, 0);
    }
  } else {
    saved = there;
  }
  if (saved) {
    *file = (FilesPhotoFile){g_strdup(name), gdk_pixbuf_get_width(picture),
                             gdk_pixbuf_get_height(picture), length, !there};
  } else {
    *error = "io";
  }
  g_free(name);
  g_free(bytes);
  g_clear_object(&picture);
  return saved;
}

int files_photo_prepare(GFile *source, int root, int edge, int preview, int quality,
                        FilesPhoto *out, GCancellable *cancel) {
  *out = (FilesPhoto){0};
  GdkPixbuf *image = decode(source, edge, &out->error, cancel);
  if (!image) {
    return 0;
  }
  int ok = store(image, root, edge, quality, &out->photo, &out->error) &&
           store(image, root, preview, quality, &out->preview, &out->error);
  g_object_unref(image);
  if (!ok) {
    files_photo_clear(out, root, 1);
  }
  return ok;
}

void files_photo_clear(FilesPhoto *photo, int root, int remove) {
  FilesPhotoFile *files[] = {&photo->photo, &photo->preview};
  for (int i = 0; i < 2; i++) {
    if (remove && files[i]->name && files[i]->added) {
      unlinkat(root, files[i]->name, 0);
    }
    g_clear_pointer(&files[i]->name, g_free);
  }
}
