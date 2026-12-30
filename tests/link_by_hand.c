/* Links a program from an object made by hand, and checks what the linker refuses.
 *
 *   link_by_hand /lib/x86_64-linux-gnu/libc.so.6 PROGRAM */
#include "../ziran_elf_link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* int main(void) { puts(text); return 42; } */
static const unsigned char code[] = {0x48, 0x83, 0xec, 0x08, /* sub rsp, 8 */
                                     0x48, 0x8d, 0x3d, 0,    0,
                                     0,    0,                   /* lea rdi, [text] */
                                     0xe8, 0,    0,    0,    0, /* call puts */
                                     0xb8, 0x2a, 0,    0,    0, /* mov eax, 42 */
                                     0x48, 0x83, 0xc4, 0x08,    /* add rsp, 8 */
                                     0xc3};                     /* ret */
static const char text[] = "made by hand";
static const unsigned char pointer[8];

enum { ALLOC = 2, WRITE = 1, EXECUTE = 4, THREAD = 1024 };

static const ziran_elf_section sections[] = {
    {".text", code, sizeof code, ALLOC | EXECUTE, 16, 0, 1, 0},
    {".rodata", text, sizeof text, ALLOC, 1, 0, 1, 0},
    {".tbss", NULL, 4, ALLOC | WRITE | THREAD, 4, 0, 8, 0},
    {".rodata.pointer", pointer, 8, ALLOC, 8, 0, 1, 0}};
static const ziran_elf_symbol symbols[] = {
    {"main", 0, sizeof code, 1, 1, 2, 0},
    {"text", 0, sizeof text, 2, 0, 1, 0},
    {"puts", 0, 0, 0, 1, 0, 0},
    {"stdout", 0, 0, 0, 1, 0, 0},
    {"nowhere", 0, 0, 0, 1, 0, 0},
    {"own", 0, 4, 3, 1, 6, 0},
    {NULL, 0, 0, 3, 0, 3, 0}, /* the section .tbss */
    {"shared", 0, 4, 0xfff2, 1, 1, 0}};

typedef struct {
  const char *reason; /* a part of it, or NULL if the program links */
  size_t symbol_count;
  ziran_elf_reloc last; /* after those of main */
  int twice;
} Case;

static const Case cases[] = {
    {NULL, 7, {1, 7, 23, 7, 0}, 0},
    {NULL, 6, {0}, 0}, /* the last one that links gets run */
    {"nowhere is not defined", 6, {1, 5, 4, 12, -4}, 0},
    {"main is defined in hand.o and in again.o", 6, {0}, 1},
    {"shared is a common symbol", 8, {0}, 0},
    {"stdout is data of a library", 6, {1, 4, 2, 7, -4}, 0},
    {"must be writable", 6, {4, 2, 1, 0, 0}, 0},
    {"needs a fixed program", 6, {1, 2, 10, 7, 0}, 0},
    {"own is a thread-local variable, but", 6, {1, 6, 2, 7, -4}, 0},
    {"text is no thread-local variable, but", 6, {1, 2, 23, 7, 0}, 0},
    {"uses relocation 19", 6, {1, 2, 19, 7, 0}, 0},
    {"outside .text", 6, {1, 2, 2, sizeof code - 3, 0}, 0},
    {"not there", 6, {9, 2, 2, 0, 0}, 0}};

int main(int argc, char **argv) {
  static unsigned char library[1 << 23];
  FILE *file = argc == 3 ? fopen(argv[1], "rb") : NULL;
  size_t size = file ? fread(library, 1, sizeof library, file) : 0;
  int failures = 0;
  if (!size || size == sizeof library) {
    fputs("usage: link_by_hand LIBC PROGRAM\n", stderr);
    return 2;
  }
  fclose(file);
  for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
    const Case *c = &cases[i];
    ziran_elf_reloc relocs[] = {{1, 2, 2, 7, -4}, {1, 3, 4, 12, -4}, c->last};
    ziran_elf_object object = {
        sections, 4, symbols, c->symbol_count, relocs, 2 + (c->last.section != 0), 0};
    ziran_elf_input inputs[] = {{&object, "hand.o"}, {&object, "again.o"}};
    ziran_elf_library libraries[] = {{library, size, argv[1]}};
    ziran_elf_program program = {inputs, 1 + (size_t)c->twice, libraries, 1, NULL, 0,
                                 0};
    unsigned char *data;
    char error[256];
    size_t length;
    int linked = ziran_elf_link(&program, &data, &length, error, sizeof error);
    if (linked != !c->reason || (c->reason && !strstr(error, c->reason)) ||
        (!linked && (data || length))) {
      fprintf(stderr, "case %zu: expected \"%s\", got \"%s\"\n", i,
              c->reason ? c->reason : "", error);
      failures = 1;
    } else if (linked) {
      file = fopen(argv[2], "wb");
      if (!file || fwrite(data, 1, length, file) != length || fclose(file) ||
          chmod(argv[2], 0755)) {
        perror(argv[2]);
        return 1;
      }
    }
    free(data);
  }
  /* Wrong headers of a library must not lead outside of it, which a memory check sees.
   */
  for (size_t at = 0; at < 64; at++) {
    ziran_elf_object object = {sections, 4, symbols, 6, NULL, 0, 0};
    ziran_elf_input inputs[] = {{&object, "hand.o"}};
    ziran_elf_library libraries[] = {{library, size, argv[1]}};
    ziran_elf_program program = {inputs, 1, libraries, 1, NULL, 0, 0};
    unsigned char *data, kept = library[at];
    size_t length;
    library[at] ^= 0xff;
    ziran_elf_link(&program, &data, &length, NULL, 0);
    free(data);
    library[at] = kept;
  }
  /* Give the version of __libc_start_main the name that it has in an older glibc. */
  for (size_t at = 0; at + 11 < size; at++) {
    if (!memcmp(library + at, "GLIBC_2.34", 11)) {
      ziran_elf_object object = {sections, 4, symbols, 6, NULL, 0, 0};
      ziran_elf_input inputs[] = {{&object, "hand.o"}};
      ziran_elf_library libraries[] = {{library, size, argv[1]}};
      ziran_elf_program program = {inputs, 1, libraries, 1, NULL, 0, 0};
      unsigned char *data;
      char error[256];
      size_t length;
      memcpy(library + at, "GLIBC_2.2\0", 11);
      if (ziran_elf_link(&program, &data, &length, error, sizeof error) ||
          !strstr(error, "is older than glibc 2.34")) {
        fputs("an older glibc was accepted\n", stderr);
        failures = 1;
      }
      free(data);
      break;
    }
  }
  return failures;
}
