/* Runs the GTK provider's picture step on files, without its dialog. */
#include "../photos-gtk.h"
#include <fcntl.h>
#include <stdio.h>

int main(int argc, char **argv) {
  int root = open(argv[1], O_RDONLY | O_DIRECTORY);
  for (int i = 2; i < argc; i++) {
    GFile *file = g_file_new_for_path(argv[i]);
    char name[16];
    FilesPhoto photo;
    g_snprintf(name, sizeof name, "out-%d", i - 2);
    if (files_photo_prepare(file, root, name, 2560, 512, 85, &photo, NULL)) {
      printf("%s %d %d %zu %s %d %d %zu\n", photo.photo.name, photo.photo.width,
             photo.photo.height, photo.photo.bytes, photo.preview.name,
             photo.preview.width, photo.preview.height, photo.preview.bytes);
    } else {
      printf("error %s\n", photo.error);
    }
    files_photo_clear(&photo, root, 0);
    g_object_unref(file);
  }
  return 0;
}
