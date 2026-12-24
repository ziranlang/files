/* Upright JPEG copies of chosen pictures, without their metadata. */
#include "photos-gtk.h"

#include <errno.h>
#include <fcntl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <string.h>
#include <unistd.h>

/* HEIC pictures, such as iPhone photos, come from the system HEIF library.
 * Without that library, or without it at run time, they keep the format error. */
#if defined(__has_include)
#if __has_include(<libheif/heif.h>)
#define FILES_HEIF 1
#include <dlfcn.h>
#include <libheif/heif.h>
#endif
#endif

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


#if defined(FILES_HEIF)

/* The functions are looked up by name: the library is a run time choice. */
struct FilesHeif {
  __typeof__(heif_context_alloc) *alloc;
  __typeof__(heif_context_read_from_memory_without_copy) *read;
  __typeof__(heif_context_get_primary_image_handle) *primary;
  __typeof__(heif_image_handle_get_width) *width;
  __typeof__(heif_image_handle_get_height) *height;
  __typeof__(heif_decode_image) *decode;
  __typeof__(heif_image_get_width) *image_width;
  __typeof__(heif_image_get_height) *image_height;
  __typeof__(heif_image_get_plane_readonly2) *plane;
  __typeof__(heif_image_release) *release_image;
  __typeof__(heif_image_handle_release) *release_handle;
  __typeof__(heif_context_free) *free_context;
};

#define FILES_SYMBOL(field, name)                                              \
  do {                                                                         \
    heif.field = (__typeof__(heif.field))dlsym(library, name);                 \
    complete = complete && heif.field;                                         \
  } while (0)

/* Loads the one function table once; an absent library keeps the format error. */
static const struct FilesHeif *heif_library(void) {
  static struct FilesHeif heif;
  static int loaded;
  if (!loaded) {
    loaded = 1;
    void *library = dlopen("libheif.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (!library) {
      library = dlopen("libheif.so", RTLD_LAZY | RTLD_LOCAL);
    }
    int complete = library != NULL;
    if (complete) {
      /* The handle stays open: the table would dangle after a dlclose. */
      FILES_SYMBOL(alloc, "heif_context_alloc");
      FILES_SYMBOL(read, "heif_context_read_from_memory_without_copy");
      FILES_SYMBOL(primary, "heif_context_get_primary_image_handle");
      FILES_SYMBOL(width, "heif_image_handle_get_width");
      FILES_SYMBOL(height, "heif_image_handle_get_height");
      FILES_SYMBOL(decode, "heif_decode_image");
      FILES_SYMBOL(image_width, "heif_image_get_width");
      FILES_SYMBOL(image_height, "heif_image_get_height");
      FILES_SYMBOL(plane, "heif_image_get_plane_readonly2");
      FILES_SYMBOL(release_image, "heif_image_release");
      FILES_SYMBOL(release_handle, "heif_image_handle_release");
      FILES_SYMBOL(free_context, "heif_context_free");
    }
    if (!complete) {
      memset(&heif, 0, sizeof heif);
    }
  }
  return &heif;
}

#undef FILES_SYMBOL

/* Decodes the read HEIF bytes; the container's own turns are already applied. */
static GdkPixbuf *heif_picture(const struct FilesHeif *heif, const guchar *bytes,
                               gsize total, const char **error) {
  GdkPixbuf *image = NULL;
  heif_context *context = heif->alloc();
  heif_image_handle *handle = NULL;
  heif_image *picture = NULL;
  int failed = !context;
  if (!failed) {
    failed = heif->read(context, bytes, total, NULL).code != 0;
  }
  if (!failed) {
    failed = heif->primary(context, &handle).code != 0;
  }
  int bound_width = 0, bound_height = 0;
  if (!failed) {
    bound_width = heif->width(handle);
    bound_height = heif->height(handle);
    if (bound_width <= 0 || bound_height <= 0) {
      *error = "format";
    } else if ((gint64)bound_width * bound_height > SOURCE_PIXELS) {
      *error = "size";
    }
  }
  if (!failed && !*error) {
    failed = heif->decode(handle, &picture, heif_colorspace_RGB,
                          heif_chroma_interleaved_RGBA, NULL)
                 .code != 0;
  }
  if (failed && !*error) {
    *error = "format";
  }
  if (picture && !*error) {
    int width = heif->image_width(picture, heif_channel_interleaved);
    int height = heif->image_height(picture, heif_channel_interleaved);
    size_t stride = 0;
    const uint8_t *plane = heif->plane(picture, heif_channel_interleaved, &stride);
    if (width > 0 && height > 0 && plane) {
      image = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, width, height);
    }
    if (image) {
      for (int row = 0; row < height; row++) {
        memcpy(gdk_pixbuf_get_pixels(image) +
                   (gsize)row * gdk_pixbuf_get_rowstride(image),
               plane + (gsize)row * stride, (gsize)width * 4);
      }
    } else if (!*error) {
      *error = plane ? "size" : "format";
    }
  }
  if (picture) {
    heif->release_image(picture);
  }
  if (handle) {
    heif->release_handle(handle);
  }
  if (context) {
    heif->free_context(context);
  }
  return image;
}

#endif

/* The container brands of HEIF pictures; AVIF and AVC pictures keep their path. */
static int heif_sniff(const guchar *bytes, gsize length) {
  static const char brands[][5] = {"heic", "heix", "hevc", "hevx", "heim",
                                   "heis", "hevm", "hevs", "heif", "mif1",
                                   "msf1"};
  if (length < 12 || memcmp(bytes + 4, "ftyp", 4) != 0) {
    return 0;
  }
  gsize stop = length < 64 ? length : 64;
  for (gsize at = 8; at + 4 <= stop; at += 4) {
    for (gsize brand = 0; brand < G_N_ELEMENTS(brands); brand++) {
      if (!memcmp(bytes + at, brands[brand], 4)) {
        return 1;
      }
    }
  }
  return 0;
}

/* The ordinary picture formats go through GdkPixbuf's own loaders. */
static GdkPixbuf *pixbuf(GFileInputStream *stream, guchar *chunk, gsize count,
                         int edge, const char **error, GCancellable *cancel) {
  Bounds bounds = {edge, 0};
  GdkPixbufLoader *loader = gdk_pixbuf_loader_new();
  g_signal_connect(loader, "size-prepared", G_CALLBACK(sized), &bounds);
  gsize total = count;
  for (;;) {
    if (total > SOURCE_BYTES) {
      *error = "size";
      break;
    }
    if (!gdk_pixbuf_loader_write(loader, chunk, count, NULL)) {
      *error = "format";
      break;
    }
    gssize read =
        g_input_stream_read(G_INPUT_STREAM(stream), chunk, 65536, cancel, NULL);
    if (read < 0) {
      *error = "io";
      break;
    }
    if (read == 0) {
      break;
    }
    total += (gsize)read;
  }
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
  guchar buffer[65536];
  gssize count =
      g_input_stream_read(G_INPUT_STREAM(stream), buffer, sizeof buffer, cancel, NULL);
  if (count < 0) {
    *error = "io";
  } else if (count == 0) {
    *error = "format";
  }
  GdkPixbuf *image = NULL;
  if (!*error && heif_sniff(buffer, (gsize)count)) {
#if defined(FILES_HEIF)
    const struct FilesHeif *heif = heif_library();
    if (heif->read) {
      guchar *whole = g_malloc((gsize)count);
      memcpy(whole, buffer, (gsize)count);
      gsize total = (gsize)count;
      while (!*error) {
        count =
            g_input_stream_read(G_INPUT_STREAM(stream), buffer, sizeof buffer, cancel,
                                NULL);
        if (count < 0) {
          *error = "io";
        } else if (count > 0) {
          total += (gsize)count;
          if (total > SOURCE_BYTES) {
            *error = "size";
          } else {
            guchar *grown = realloc(whole, total);
            if (grown) {
              whole = grown;
              memcpy(whole + total - (gsize)count, buffer, (gsize)count);
            } else {
              *error = "size";
            }
          }
        } else {
          break;
        }
      }
      if (!*error) {
        image = heif_picture(heif, whole, total, error);
      }
      g_free(whole);
    } else {
      *error = "format";
    }
#else
    *error = "format";
#endif
  } else if (!*error) {
    image = pixbuf(stream, buffer, (gsize)count, edge, error, cancel);
  }
  g_object_unref(stream);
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
