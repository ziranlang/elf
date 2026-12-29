#ifndef ZIRAN_ELF_H
#define ZIRAN_ELF_H
#include <stddef.h>
#include <stdint.h>

/* Numeric fields use ELF ABI values. References are ONE-based input array
 * indices. Zero denotes undefined section, null symbol or no COMDAT group. */
typedef struct {
  const char *name;
  const void *data; /* NULL for SHT_NOBITS (8) */
  size_t size;
  uint64_t flags, align, entsize;
  uint32_t type;   /* 0 defaults to PROGBITS */
  uint32_t comdat; /* signature symbol index, shared across members */
} ziran_elf_section;

typedef struct {
  const char *name;
  uint64_t value, size;
  uint32_t section; /* also accepts SHN_ABS (0xfff1), SHN_COMMON (0xfff2) */
  uint8_t bind, type, visibility;
} ziran_elf_symbol;

typedef struct {
  uint32_t section, symbol, type;
  uint64_t offset;
  int64_t addend;
} ziran_elf_reloc;

typedef struct {
  const ziran_elf_section *sections;
  size_t section_count;
  const ziran_elf_symbol *symbols;
  size_t symbol_count;
  const ziran_elf_reloc *relocs;
  size_t reloc_count;
  int executable_stack; /* emits .note.GNU-stack unless supplied */
} ziran_elf_object;

#ifndef ZIRAN_ELF_API
#define ZIRAN_ELF_API
#endif

/* Returns 1 on success. Caller frees *data with free(). On failure returns
 * 0, clears outputs and writes a diagnostic if error space is supplied. */
ZIRAN_ELF_API int ziran_elf_write(const ziran_elf_object *object, unsigned char **data,
                                  size_t *size, char *error, size_t error_size);
#endif
