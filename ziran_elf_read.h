#ifndef ZIRAN_ELF_READ_H
#define ZIRAN_ELF_READ_H
#include "ziran_elf.h"

/* Reads a relocatable x86-64 object. Names and contents stay in DATA, which must last
 * as long as the object. Sections and symbols keep their numbers. Relocations with an
 * explicit addend are read; objects for x86-64 have no others. Groups of sections are
 * not supported. Returns 1 on success, and ziran_elf_forget frees the arrays. On
 * failure it returns 0, clears the object and writes a message if there is space. */
ZIRAN_ELF_API int ziran_elf_read(const void *data, size_t size,
                                 ziran_elf_object *object, char *error,
                                 size_t error_size);
ZIRAN_ELF_API void ziran_elf_forget(ziran_elf_object *object);
#endif
