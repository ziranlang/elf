#ifndef ZIRAN_ELF_LINK_H
#define ZIRAN_ELF_LINK_H
#include "ziran_elf.h"

/* Links objects in memory to a dynamic Linux program for x86-64.
 *
 * The program has read-only, executable and writable parts, and none is both writable
 * and executable. The loader binds every imported function at the start and then makes
 * the tables of addresses read-only.
 *
 * Objects reach what they do not define through R_X86_64_PLT32 for calls and
 * R_X86_64_REX_GOTPCRELX for addresses. Data that holds addresses belongs in writable
 * sections or in .data.rel.ro. Sections without SHF_ALLOC and .eh_frame are left out.
 */
typedef struct {
  const ziran_elf_object *object;
  const char *name; /* for messages */
} ziran_elf_input;

/* A shared library, the whole file: its names, their versions and its soname are read.
 */
typedef struct {
  const void *data;
  size_t size;
  const char *name; /* for messages */
} ziran_elf_library;

typedef struct {
  const ziran_elf_input *inputs;
  size_t input_count;
  /* Searched in this order. The program names only those that it uses. */
  const ziran_elf_library *libraries;
  size_t library_count;
  const char *interpreter; /* NULL for /lib64/ld-linux-x86-64.so.2 */
  int fixed;               /* at a fixed address, so R_X86_64_32 works too */
  int stripped;            /* without the names of functions and data */
} ziran_elf_program;

/* The program starts at main. It returns 1, and the caller frees *data with free(). On
 * failure it returns 0, clears the outputs and writes a message if there is space. */
ZIRAN_ELF_API int ziran_elf_link(const ziran_elf_program *program, unsigned char **data,
                                 size_t *size, char *error, size_t error_size);
#endif
