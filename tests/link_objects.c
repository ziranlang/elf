/* Links object files of another compiler with ziran_elf_link.
 *
 *   link_objects [--fixed] [--stripped] -o PROGRAM FILE.o ... LIBRARY.so ... */
#include "../ziran_elf_link.h"
#include "../ziran_elf_read.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void *need(void *memory) {
  if (!memory) {
    fputs("out of memory\n", stderr);
    exit(1);
  }
  return memory;
}

static unsigned char *read_file(const char *path, size_t *size) {
  FILE *file = fopen(path, "rb");
  unsigned char *data;
  if (!file || fseek(file, 0, SEEK_END)) {
    perror(path);
    exit(1);
  }
  *size = (size_t)ftell(file);
  rewind(file);
  data = need(malloc(*size + 1));
  if (fread(data, 1, *size, file) != *size) {
    perror(path);
    exit(1);
  }
  fclose(file);
  return data;
}

/* Reachable until the end, so that a leak check finds only those of the linker. */
static ziran_elf_object *objects;
static ziran_elf_input *inputs;
static ziran_elf_library *libraries;

int main(int argc, char **argv) {
  ziran_elf_program program = {0};
  const char *output = "a.out";
  unsigned char *data;
  size_t size;
  char error[512];
  FILE *file;
  objects = need(calloc((size_t)argc, sizeof *objects));
  inputs = need(calloc((size_t)argc, sizeof *inputs));
  libraries = need(calloc((size_t)argc, sizeof *libraries));
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--fixed")) {
      program.fixed = 1;
    } else if (!strcmp(argv[i], "--stripped")) {
      program.stripped = 1;
    } else if (!strcmp(argv[i], "-o") && i + 1 < argc) {
      output = argv[++i];
    } else {
      unsigned char *contents = read_file(argv[i], &size);
      size_t length = strlen(argv[i]);
      if (length > 2 && !strcmp(argv[i] + length - 2, ".o")) {
        ziran_elf_object *object = &objects[program.input_count];
        if (!ziran_elf_read(contents, size, object, error, sizeof error)) {
          fprintf(stderr, "%s: %s\n", argv[i], error);
          return 1;
        }
        inputs[program.input_count++] = (ziran_elf_input){object, argv[i]};
      } else {
        libraries[program.library_count++] =
            (ziran_elf_library){contents, size, argv[i]};
      }
    }
  }
  program.inputs = inputs;
  program.libraries = libraries;
  if (!ziran_elf_link(&program, &data, &size, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    return 1;
  }
  remove(output); /* Writing over a file can wait for the disk. */
  file = fopen(output, "wb");
  if (!file || fwrite(data, 1, size, file) != size || fclose(file) ||
      chmod(output, 0755)) {
    perror(output);
    return 1;
  }
  free(data);
  return 0;
}
