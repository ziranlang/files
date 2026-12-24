#ifndef ZIRAN_FILES_PHOTOS_HEIF_H
#define ZIRAN_FILES_PHOTOS_HEIF_H

#include <libheif/heif.h>
#include <stdint.h>
#include <string.h>

/* Linux resolves the system library at runtime. Android links a pinned decoder. */
struct FilesHeif {
  __typeof__(heif_context_alloc) *alloc;
  __typeof__(heif_context_read_from_memory_without_copy) *read;
  __typeof__(heif_context_get_primary_image_handle) *primary;
  __typeof__(heif_image_handle_get_width) *width;
  __typeof__(heif_image_handle_get_height) *height;
  __typeof__(heif_decode_image) *decode;
  __typeof__(heif_image_get_width) *image_width;
  __typeof__(heif_image_get_height) *image_height;
  __typeof__(heif_image_get_plane_readonly) *plane;
  __typeof__(heif_image_release) *release_image;
  __typeof__(heif_image_handle_release) *release_handle;
  __typeof__(heif_context_free) *free_context;
};

/* The container brands of HEIF pictures; AVIF and AVC pictures keep their path. */
static int heif_sniff(const uint8_t *bytes, size_t length) {
  static const char brands[][5] = {"heic", "heix", "hevc", "hevx", "heim", "heis",
                                   "hevm", "hevs", "heif", "mif1", "msf1"};
  if (length < 12 || memcmp(bytes + 4, "ftyp", 4) != 0) {
    return 0;
  }
  if (!memcmp(bytes + 8, "avif", 4) || !memcmp(bytes + 8, "avis", 4)) {
    return 0;
  }
  uint32_t box_size = ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) |
                      ((uint32_t)bytes[2] << 8) | bytes[3];
  size_t stop = length < box_size ? length : box_size;
  if (stop > 64) {
    stop = 64;
  }
  for (size_t at = 8; at + 4 <= stop; at += 4) {
    if (at == 12) { /* Minor version. */
      continue;
    }
    for (size_t brand = 0; brand < sizeof brands / sizeof brands[0]; brand++) {
      if (!memcmp(bytes + at, brands[brand], 4)) {
        return 1;
      }
    }
  }
  return 0;
}

/* Both hosts use the primary picture, including the container transformations.
 * The returned plane belongs to the picture and is valid only during consume. */
typedef int (*FilesPixels)(void *, const uint8_t *, int, int, int);

static const char *heif_pixels(const struct FilesHeif *api,
                               struct heif_context *context, const uint8_t *bytes,
                               size_t length, uint64_t max_pixels,
                               const struct heif_decoding_options *options,
                               FilesPixels consume, void *data) {
  struct heif_image_handle *handle = NULL;
  struct heif_image *picture = NULL;
  const char *error = "format";
  struct heif_error result = api->read(context, bytes, length, NULL);
  if (result.code) {
    goto done;
  }
  result = api->primary(context, &handle);
  if (result.code || !handle) {
    goto done;
  }
  int w = api->width(handle), h = api->height(handle);
  if (w <= 0 || h <= 0) {
    goto done;
  }
  if ((uint64_t)w * h > max_pixels) {
    error = "size";
    goto done;
  }
  result = api->decode(handle, &picture, heif_colorspace_RGB,
                       heif_chroma_interleaved_RGBA, options);
  if (result.code || !picture) {
    goto done;
  }
  int stride = 0;
  w = api->image_width(picture, heif_channel_interleaved);
  h = api->image_height(picture, heif_channel_interleaved);
  const uint8_t *plane = api->plane(picture, heif_channel_interleaved, &stride);
  if (w > 0 && h > 0 && plane && (int64_t)w * 4 <= stride &&
      (uint64_t)w * h <= max_pixels && (uint64_t)stride * h <= SIZE_MAX) {
    error = consume(data, plane, w, h, stride) ? NULL : "size";
  }
done:
  if (result.code == heif_error_Memory_allocation_error ||
      result.subcode == heif_suberror_Security_limit_exceeded) {
    error = "size";
  }
  if (picture) {
    api->release_image(picture);
  }
  if (handle) {
    api->release_handle(handle);
  }
  return error;
}
#endif
