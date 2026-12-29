#include "ziran_elf.h"
#include <stdlib.h>
#include <string.h>

/* Write the wire format directly, independent of host alignment and byte order. */
static void put16(unsigned char *p, uint16_t n) {
  p[0] = (unsigned char)n;
  p[1] = (unsigned char)(n >> 8);
}

static void put32(unsigned char *p, uint32_t n) {
  put16(p, (uint16_t)n);
  put16(p + 2, (uint16_t)(n >> 16));
}

static void put64(unsigned char *p, uint64_t n) {
  put32(p, (uint32_t)n);
  put32(p + 4, (uint32_t)(n >> 32));
}

enum {
  S_PROGBITS = 1,
  S_SYMTAB = 2,
  S_STRTAB = 3,
  S_RELA = 4,
  S_NOBITS = 8,
  S_GROUP = 17,
  F_GROUP = 512,
  F_INFO_LINK = 64,
  FIRST_RESERVED = 0xff00
};

typedef struct {
  const char *name;
  uint32_t type, link, info;
  uint64_t flags, align, entsize;
  size_t offset, size, cursor;
} Section;

typedef struct {
  uint32_t index, group;
} SymbolMap;

typedef struct {
  Section *sections;
  SymbolMap *symbols;
  uint32_t *rela;
  uint32_t groups, count, symtab, strtab, shstrtab;
  size_t headers, length;
} Layout;

static int reserve(size_t *length, size_t amount) {
  if (amount > SIZE_MAX - *length) {
    return 0;
  }
  *length += amount;
  return 1;
}

/* Check the complete field for common x86-64 data and branch relocations.
 * Other ABI relocation codes are passed through for the linker. */
static unsigned field_size(uint32_t type) {
  switch (type) {
  case 0:
    return 0; /* NONE */
  case 1:
  case 24:
  case 25:
  case 27:
  case 28:
  case 29:
  case 30:
  case 31:
  case 33:
    return 8;
  case 2:
  case 3:
  case 4:
  case 9:
  case 10:
  case 11:
  case 26:
  case 32:
  case 41:
  case 42:
    return 4;
  case 12:
  case 13:
    return 2;
  default:
    return 1;
  }
}

/* Validation and counting happen before any payload bytes are read. */
static const char *plan(Layout *l, const ziran_elf_object *o) {
  size_t i;
  int stack = 1;
  uint32_t locals = 0, nonlocals, next;
  size_t strings = 1, names = 1;
  for (i = 1; i <= o->symbol_count; ++i) {
    const ziran_elf_symbol *s = &o->symbols[i - 1];
    if (s->section > o->section_count && s->section != 0xfff1 && s->section != 0xfff2) {
      return "invalid symbol section";
    }
    if (s->type > 15 || s->bind > 15 || s->visibility > 3) {
      return "invalid symbol attributes";
    }
    if (s->name && *s->name && !reserve(&strings, strlen(s->name) + 1)) {
      return "symbol names too large";
    }
    if (!s->bind) {
      ++locals;
    }
  }
  if (strings > UINT32_MAX) {
    return "symbol names too large";
  }
  /* ELF requires all locals before globals. Preserve input order within each set. */
  nonlocals = locals;
  next = 0;
  for (i = 1; i <= o->symbol_count; ++i) {
    l->symbols[i].index = o->symbols[i - 1].bind ? ++nonlocals : ++next;
  }
  for (i = 0; i < o->section_count; ++i) {
    const ziran_elf_section *s = &o->sections[i];
    if (s->type == S_SYMTAB || s->type == S_RELA || s->type == S_GROUP ||
        s->type == 9) {
      return "provide symbols, relocations and groups through the object model";
    }
    if (!s->name || (s->size && !s->data && s->type != S_NOBITS)) {
      return "missing section name or data";
    }
    if ((s->align & (s->align - 1)) || s->align > SIZE_MAX) {
      return "invalid section alignment";
    }
    if (!strcmp(s->name, ".note.GNU-stack")) {
      stack = 0;
    }
    if (s->comdat > o->symbol_count || (!s->comdat && (s->flags & F_GROUP))) {
      return "invalid COMDAT signature";
    }
    if (s->comdat && !l->symbols[s->comdat].group) {
      const char *signature = o->symbols[s->comdat - 1].name;
      if (!signature || !*signature) {
        return "unnamed COMDAT signature";
      }
      l->symbols[s->comdat].group = ++l->groups;
    }
  }
  /* Group headers must precede their members. Input section i moves to groups+i. */
  next = l->groups + (uint32_t)o->section_count + 1;
  for (i = 0; i < o->reloc_count; ++i) {
    const ziran_elf_reloc *r = &o->relocs[i];
    if (!r->section || r->section > o->section_count || r->symbol > o->symbol_count) {
      return "invalid relocation reference";
    }
    size_t limit = o->sections[r->section - 1].size;
    if (r->offset > limit || field_size(r->type) > limit - r->offset) {
      return "invalid relocation offset";
    }
    if (!l->rela[r->section]) {
      l->rela[r->section] = next++;
    }
  }
  l->symtab = next + stack;
  l->strtab = l->symtab + 1;
  l->shstrtab = l->strtab + 1;
  l->count = l->shstrtab + 1;
  if (l->count >= FIRST_RESERVED) {
    return "too many ELF sections";
  }
  l->sections = calloc(l->count, sizeof(Section));
  if (!l->sections) {
    return "out of memory";
  }
  Section *h = l->sections;
  for (i = 1; i <= o->section_count; ++i) {
    const ziran_elf_section *s = &o->sections[i - 1];
    uint32_t group = l->symbols[s->comdat].group;
    Section *m = &h[l->groups + i];
    m->name = s->name;
    m->type = s->type ? s->type : S_PROGBITS;
    m->align = s->align ? s->align : 1;
    m->flags = s->flags | (group ? F_GROUP : 0);
    m->entsize = s->entsize;
    m->size = s->size;
    if (l->rela[i]) {
      Section *r = &h[l->rela[i]];
      r->name = s->name;
      r->type = S_RELA;
      r->flags = F_INFO_LINK | (group ? F_GROUP : 0);
      r->align = 8;
      r->entsize = 24;
      r->link = l->symtab;
      r->info = l->groups + (uint32_t)i;
    }
    if (group) {
      Section *g = &h[group];
      if (!g->size) {
        g->name = ".group";
        g->type = S_GROUP;
        g->align = 4;
        g->entsize = 4;
        g->link = l->symtab;
        g->info = l->symbols[s->comdat].index;
        g->size = 4;
      }
      g->size += l->rela[i] ? 8 : 4;
    }
  }
  for (i = 0; i < o->reloc_count; ++i) {
    h[l->rela[o->relocs[i].section]].size += 24;
  }
  if (stack) {
    h[next].name = ".note.GNU-stack";
    h[next].type = S_PROGBITS;
    h[next].flags = o->executable_stack ? 4 : 0;
    h[next].align = 1;
  }
  Section *sym = &h[l->symtab];
  sym->name = ".symtab";
  sym->type = S_SYMTAB;
  sym->align = 8;
  sym->entsize = 24;
  sym->link = l->strtab;
  sym->info = locals + 1;
  sym->size = (o->symbol_count + 1) * 24;
  h[l->strtab].name = ".strtab";
  h[l->strtab].size = strings;
  h[l->shstrtab].name = ".shstrtab";
  h[l->strtab].align = h[l->shstrtab].align = 1;
  h[l->strtab].type = h[l->shstrtab].type = S_STRTAB;
  l->length = 64;
  for (i = 1; i < l->count; ++i) {
    Section *s = &h[i];
    if (!reserve(&names, strlen(s->name) + 1) ||
        (s->type == S_RELA && !reserve(&names, 5)) || names > UINT32_MAX) {
      return "section names too large";
    }
    if (i == l->shstrtab) {
      s->size = names;
    }
    size_t padding = (0 - l->length) & ((size_t)s->align - 1);
    if (!reserve(&l->length, padding)) {
      return "section alignment overflow";
    }
    s->offset = l->length;
    if (s->type != S_NOBITS && !reserve(&l->length, s->size)) {
      return "section data too large";
    }
  }
  if (!reserve(&l->length, (0 - l->length) & 7)) {
    return "object too large";
  }
  l->headers = l->length;
  if (!reserve(&l->length, l->count * 64)) {
    return "object too large";
  }
  return NULL;
}

static void emit(Layout *l, const ziran_elf_object *o, unsigned char *out) {
  size_t i, names = 1, strings = 1;
  Section *h = l->sections;
  unsigned char *shstr = out + h[l->shstrtab].offset;
  unsigned char *str = out + h[l->strtab].offset;
  memcpy(out, "\177ELF\002\001\001", 7);
  put16(out + 16, 1);  /* ET_REL */
  put16(out + 18, 62); /* EM_X86_64 */
  put32(out + 20, 1);
  put64(out + 40, l->headers);
  put16(out + 52, 64);
  put16(out + 58, 64);
  put16(out + 60, (uint16_t)l->count);
  put16(out + 62, (uint16_t)l->shstrtab);
  for (i = 1; i < l->count; ++i) {
    Section *s = &h[i];
    unsigned char *p = out + l->headers + i * 64;
    put32(p, (uint32_t)names);
    if (s->type == S_RELA) {
      memcpy(shstr + names, ".rela", 5);
      names += 5;
    }
    size_t n = strlen(s->name) + 1;
    memcpy(shstr + names, s->name, n);
    names += n;
    put32(p + 4, s->type);
    put64(p + 8, s->flags);
    put64(p + 24, s->offset);
    put64(p + 32, s->size);
    put32(p + 40, s->link);
    put32(p + 44, s->info);
    put64(p + 48, s->align);
    put64(p + 56, s->entsize);
  }
  for (i = 1; i <= o->section_count; ++i) {
    const ziran_elf_section *s = &o->sections[i - 1];
    if (s->size && s->type != S_NOBITS) {
      memcpy(out + h[l->groups + i].offset, s->data, s->size);
    }
    if (s->comdat) {
      Section *g = &h[l->symbols[s->comdat].group];
      unsigned char *p = out + g->offset;
      if (!g->cursor) {
        put32(p, 1); /* GRP_COMDAT */
        g->cursor = 4;
      }
      put32(p + g->cursor, l->groups + (uint32_t)i);
      g->cursor += 4;
      if (l->rela[i]) {
        put32(p + g->cursor, l->rela[i]);
        g->cursor += 4;
      }
    }
  }
  for (i = 1; i <= o->symbol_count; ++i) {
    const ziran_elf_symbol *s = &o->symbols[i - 1];
    unsigned char *p = out + h[l->symtab].offset + (size_t)l->symbols[i].index * 24;
    if (s->name && *s->name) {
      size_t n = strlen(s->name) + 1;
      put32(p, (uint32_t)strings);
      memcpy(str + strings, s->name, n);
      strings += n;
    }
    p[4] = (unsigned char)((s->bind << 4) | s->type);
    p[5] = s->visibility;
    uint32_t index = s->section;
    if (index && index < FIRST_RESERVED) {
      index += l->groups;
    }
    put16(p + 6, (uint16_t)index);
    put64(p + 8, s->value);
    put64(p + 16, s->size);
  }
  for (i = 0; i < o->reloc_count; ++i) {
    const ziran_elf_reloc *r = &o->relocs[i];
    Section *rela = &h[l->rela[r->section]];
    unsigned char *p = out + rela->offset + rela->cursor;
    put64(p, r->offset);
    put32(p + 8, r->type);
    put32(p + 12, l->symbols[r->symbol].index);
    put64(p + 16, (uint64_t)r->addend);
    rela->cursor += 24;
  }
}

ZIRAN_ELF_API int ziran_elf_write(const ziran_elf_object *o, unsigned char **data,
                                  size_t *size, char *error, size_t error_size) {
  Layout layout = {0};
  const char *message = NULL;
  if (data) {
    *data = NULL;
  }
  if (size) {
    *size = 0;
  }
  if (!o || !data || !size || (o->section_count && !o->sections) ||
      (o->symbol_count && !o->symbols) || (o->reloc_count && !o->relocs)) {
    message = "missing ELF input or output";
  } else if (o->section_count >= FIRST_RESERVED || o->symbol_count > UINT32_MAX - 1 ||
             o->symbol_count >= SIZE_MAX / 24 ||
             o->reloc_count > SIZE_MAX / sizeof(ziran_elf_reloc)) {
    message = "ELF table too large";
  } else {
    layout.symbols = calloc(o->symbol_count + 1, sizeof(SymbolMap));
    layout.rela = calloc(o->section_count + 1, sizeof(uint32_t));
    if (!layout.symbols || !layout.rela) {
      message = "out of memory";
    } else {
      message = plan(&layout, o);
    }
    if (!message) {
      *data = calloc(layout.length, 1);
      if (!*data) {
        message = "out of memory";
      } else {
        emit(&layout, o, *data);
        *size = layout.length;
      }
    }
    free(layout.sections);
    free(layout.symbols);
    free(layout.rela);
  }
  if (error && error_size) {
    size_t n = message ? strlen(message) : 0;
    if (n >= error_size) {
      n = error_size - 1;
    }
    if (n) {
      memcpy(error, message, n);
    }
    error[n] = 0;
  }
  return !message;
}
