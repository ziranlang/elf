#include "ziran_elf_read.h"
#include "bytes.h"
#include <stdlib.h>
#include <string.h>

enum {
  HEADER = 64,
  SECTION = 64,
  SYMBOL = 24,
  RELOCATION = 24,
  T_SYMTAB = 2,
  T_STRTAB = 3,
  T_RELA = 4,
  T_NOBITS = 8,
  T_REL = 9,
  T_GROUP = 17,
  T_LONG_INDICES = 18
};

typedef struct {
  const unsigned char *data;
  size_t size;
  const unsigned char *sections;
  size_t section_count;
} File;

static const unsigned char *bytes_at(const File *f, uint64_t offset, uint64_t size) {
  return offset <= f->size && size <= f->size - offset ? f->data + offset : NULL;
}

static const unsigned char *contents(const File *f, size_t index, size_t *size) {
  const unsigned char *header = f->sections + SECTION * index;
  *size = (size_t)get64(header + 32);
  return bytes_at(f, get64(header + 24), *size);
}

/* The text at OFFSET of section INDEX, or NULL if there is none. */
static const char *text(const File *f, size_t index, uint32_t offset) {
  size_t size;
  const unsigned char *strings;
  if (index >= f->section_count ||
      get32(f->sections + SECTION * index + 4) != T_STRTAB) {
    return NULL;
  }
  strings = contents(f, index, &size);
  return strings && offset < size && memchr(strings + offset, 0, size - offset)
             ? (const char *)strings + offset
             : NULL;
}

static const char *read_sections(const File *f, ziran_elf_object *o,
                                 ziran_elf_section *sections) {
  for (size_t i = 1; i < f->section_count; i++) {
    const unsigned char *h = f->sections + SECTION * i;
    ziran_elf_section *s = &sections[i - 1];
    s->name = text(f, get16(f->data + 62), get32(h));
    s->type = get32(h + 4);
    s->flags = get64(h + 8);
    s->align = get64(h + 48);
    s->entsize = get64(h + 56);
    s->data = contents(f, i, &s->size);
    if (s->type == T_NOBITS) {
      s->data = NULL;
    } else if (!s->data) {
      return "a section is outside the file";
    }
    if (!s->name) {
      return "a section has no name";
    }
    if (s->type == T_GROUP || s->type == T_LONG_INDICES || s->type == T_REL) {
      return "it has groups, more than 65,279 sections or relocations without addend";
    }
    if (s->type == T_RELA) {
      o->reloc_count += s->size / RELOCATION;
    } else if (s->type == T_SYMTAB && s->size >= SYMBOL) {
      o->symbol_count = s->size / SYMBOL - 1;
    }
  }
  return NULL;
}

static const char *read_symbols(const File *f, const ziran_elf_object *o,
                                ziran_elf_symbol *symbols) {
  for (size_t i = 0; i < o->section_count; i++) {
    const ziran_elf_section *s = &o->sections[i];
    size_t strings = get32(f->sections + SECTION * (i + 1) + 40);
    for (size_t k = 1; s->type == T_SYMTAB && k < s->size / SYMBOL; k++) {
      const unsigned char *from = (const unsigned char *)s->data + SYMBOL * k;
      ziran_elf_symbol *to = &symbols[k - 1];
      to->name = text(f, strings, get32(from));
      to->bind = from[4] >> 4;
      to->type = from[4] & 15;
      to->visibility = from[5] & 3;
      to->section = get16(from + 6);
      to->value = get64(from + 8);
      to->size = get64(from + 16);
      if (!to->name) {
        return "a symbol has no name";
      }
    }
  }
  return NULL;
}

static const char *read_relocations(const File *f, const ziran_elf_object *o,
                                    ziran_elf_reloc *to) {
  for (size_t i = 0; i < o->section_count; i++) {
    const ziran_elf_section *s = &o->sections[i];
    uint32_t section = get32(f->sections + SECTION * (i + 1) + 44);
    for (size_t k = 0; s->type == T_RELA && k < s->size / RELOCATION; k++, to++) {
      const unsigned char *from = (const unsigned char *)s->data + RELOCATION * k;
      to->section = section;
      to->offset = get64(from);
      to->type = get32(from + 8);
      to->symbol = get32(from + 12);
      to->addend = (int64_t)get64(from + 16);
      if (!section || section > o->section_count || to->symbol > o->symbol_count) {
        return "a relocation is for no section or symbol";
      }
    }
  }
  return NULL;
}

static const char *read(const File *file, ziran_elf_object *o) {
  static const unsigned char kind[] = {0x7f, 'E', 'L', 'F', 2, 1, 1};
  File f = *file;
  const char *reason;
  ziran_elf_section *sections;
  ziran_elf_symbol *symbols;
  ziran_elf_reloc *relocations;
  if (f.size < HEADER || memcmp(f.data, kind, sizeof kind) || get16(f.data + 16) != 1 ||
      get16(f.data + 18) != 62 || get16(f.data + 58) != SECTION) {
    return "it is no object file for x86-64";
  }
  f.section_count = get16(f.data + 60);
  f.sections = bytes_at(&f, get64(f.data + 40), (uint64_t)SECTION * f.section_count);
  if (!f.sections || !f.section_count) {
    return "it has no table of sections";
  }
  o->section_count = f.section_count - 1;
  o->sections = sections = calloc(f.section_count, sizeof *sections);
  reason = sections ? read_sections(&f, o, sections) : "out of memory";
  if (reason) {
    return reason;
  }
  o->symbols = symbols = calloc(o->symbol_count + 1, sizeof *symbols);
  o->relocs = relocations = calloc(o->reloc_count + 1, sizeof *relocations);
  if (!symbols || !relocations) {
    return "out of memory";
  }
  reason = read_symbols(&f, o, symbols);
  return reason ? reason : read_relocations(&f, o, relocations);
}

int ziran_elf_read(const void *data, size_t size, ziran_elf_object *object, char *error,
                   size_t error_size) {
  File file = {data, size, NULL, 0};
  const char *reason;
  memset(object, 0, sizeof *object);
  reason = read(&file, object);
  if (error_size) {
    size_t length = reason ? strlen(reason) : 0;
    length = length < error_size ? length : error_size - 1;
    memcpy(error, reason ? reason : "", length);
    error[length] = 0;
  }
  if (reason) {
    ziran_elf_forget(object);
  }
  return !reason;
}

void ziran_elf_forget(ziran_elf_object *object) {
  free((void *)object->sections);
  free((void *)object->symbols);
  free((void *)object->relocs);
  memset(object, 0, sizeof *object);
}
