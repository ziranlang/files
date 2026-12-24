/* Android bitmap bridge. The worker owns the temporary file until this call returns. */
#include "photos-heif.h"
#include <android/bitmap.h>
#include <fcntl.h>
#include <jni.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

static const struct FilesHeif api = {heif_context_alloc,
                                     heif_context_read_from_memory_without_copy,
                                     heif_context_get_primary_image_handle,
                                     heif_image_handle_get_width,
                                     heif_image_handle_get_height,
                                     heif_decode_image,
                                     heif_image_get_width,
                                     heif_image_get_height,
                                     heif_image_get_plane_readonly,
                                     heif_image_release,
                                     heif_image_handle_release,
                                     heif_context_free};

typedef struct {
  JNIEnv *env;
  jclass photos;
  jobject bitmap;
} Target;

static int bitmap_pixels(void *data, const uint8_t *plane, int w, int h, int stride) {
  Target *target = data;
  JNIEnv *env = target->env;
  jmethodID create = (*env)->GetStaticMethodID(env, target->photos, "bitmap",
                                               "(II)Landroid/graphics/Bitmap;");
  if (!create) {
    return 0;
  }
  jobject bitmap = (*env)->CallStaticObjectMethod(env, target->photos, create, w, h);
  if ((*env)->ExceptionCheck(env) || !bitmap) {
    return 0;
  }
  AndroidBitmapInfo info;
  void *pixels = NULL;
  if (AndroidBitmap_getInfo(env, bitmap, &info) ||
      info.format != ANDROID_BITMAP_FORMAT_RGBA_8888 || info.width != (uint32_t)w ||
      info.height != (uint32_t)h || info.stride < 4u * w ||
      AndroidBitmap_lockPixels(env, bitmap, &pixels)) {
    return 0;
  }
  for (int y = 0; y < h; ++y) {
    const uint8_t *src = plane + (size_t)y * stride;
    uint8_t *dst = (uint8_t *)pixels + (size_t)y * info.stride;
    /* Android expects premultiplied channels. Flatten to white for JPEG here. */
    for (int x = 0; x < w; ++x, src += 4, dst += 4) {
      for (int k = 0; k < 3; ++k) {
        dst[k] = 255 - ((255 - src[k]) * src[3] + 127) / 255;
      }
      dst[3] = 255;
    }
  }
  if (AndroidBitmap_unlockPixels(env, bitmap)) {
    return 0;
  }
  target->bitmap = bitmap;
  return 1;
}

static const char *decode(Target *target, const uint8_t *bytes, size_t length) {
  if (!heif_sniff(bytes, length)) {
    return "format";
  }
  struct heif_context *context = api.alloc();
  if (!context) {
    return "size";
  }
  const char *error = "size";
  /* Limit the software path independently of Android's sampled native decoder.
   * Decode tiles serially, including on older 32-bit devices. */
  heif_context_set_max_decoding_threads(context, 0);
  heif_security_limits *limits = heif_context_get_security_limits(context);
  limits->max_image_size_pixels = 16000000;
  limits->max_number_of_tiles = 512;
  limits->max_memory_block_size = 80u << 20;
  limits->max_total_memory = 160u << 20;
  heif_decoding_options *options = heif_decoding_options_alloc();
  if (options) {
    options->strict_decoding = 1;
    options->convert_hdr_to_8bit = 1;
    error = heif_pixels(&api, context, bytes, length, limits->max_image_size_pixels,
                        options, bitmap_pixels, target);
    heif_decoding_options_free(options);
  }
  api.free_context(context);
  return error;
}

JNIEXPORT jobject JNICALL Java_com_ziran_modules_Photos_decodeHeif(JNIEnv *env,
                                                                   jclass photos,
                                                                   jstring path) {
  const char *name = (*env)->GetStringUTFChars(env, path, NULL);
  if (!name) {
    return NULL;
  }
  int fd = open(name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  (*env)->ReleaseStringUTFChars(env, path, name);
  Target target = {env, photos, NULL};
  const char *error = "io";
  struct stat st;
  if (fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode)) {
    if (st.st_size < 12) {
      error = "format";
    } else if (st.st_size > (128 << 20)) {
      error = "size";
    } else {
      size_t length = (size_t)st.st_size;
      void *bytes = mmap(NULL, length, PROT_READ, MAP_PRIVATE, fd, 0);
      if (bytes != MAP_FAILED) {
        error = decode(&target, bytes, length);
        munmap(bytes, length);
      } else {
        error = "size";
      }
    }
  }
  if (fd >= 0) {
    close(fd);
  }
  if (error && !(*env)->ExceptionCheck(env)) {
    jclass failure = (*env)->FindClass(env, "com/ziran/modules/Photos$Failure");
    if (failure) {
      (*env)->ThrowNew(env, failure, error);
    }
  }
  return target.bitmap;
}
