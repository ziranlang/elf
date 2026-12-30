/* A linker for dynamic x86-64 Linux programs. See ziran_elf_link.h. */
#include "ziran_elf_link.h"
#include "bytes.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The sections of the program in the order of their addresses. */
enum {
  NOWHERE,
  /* Read-only. */
  INTERPRETER,
  HASH,
  DYNAMIC_SYMBOLS,
  DYNAMIC_STRINGS,
  VERSIONS,
  VERSIONS_NEEDED,
  RELOCATIONS,
  READ_ONLY,
  /* Executable. */
  TEXT,
  STUBS,
  /* Writable until the loader is done. */
  THREAD_DATA,
  THREAD_ZEROS,
  PREINIT_ARRAY,
  INIT_ARRAY,
  FINI_ARRAY,
  RELOCATED,
  DYNAMIC,
  ADDRESSES,
  /* Writable. */
  DATA,
  ZEROS,
  LOADED, /* The number of sections so far; the rest is for tools. */
  SYMBOLS = LOADED,
  STRINGS,
  SECTION_NAMES,
  PARTS
};

enum {
  T_PROGBITS = 1,
  T_SYMTAB = 2,
  T_STRTAB = 3,
  T_RELA = 4,
  T_HASH = 5,
  T_DYNAMIC = 6,
  T_NOTE = 7,
  T_NOBITS = 8,
  T_DYNSYM = 11,
  T_INIT_ARRAY = 14,
  T_FINI_ARRAY = 15,
  T_PREINIT_ARRAY = 16,
  T_VERDEF = 0x6ffffffd,
  T_VERNEED = 0x6ffffffe,
  T_VERSYM = 0x6fffffff,
  T_UNWIND = 0x70000001,
  F_WRITE = 1,
  F_ALLOC = 2,
  F_EXECUTE = 4,
  F_INFO_LINK = 64,
  F_THREAD = 1024,
  ABSOLUTE = 0xfff1,
  COMMON = 0xfff2,
  LOCAL = 0,
  GLOBAL = 1,
  WEAK = 2,
  OBJECT = 1,
  FUNCTION = 2,
  SECTION = 3,
  THREAD_LOCAL = 6,
  INDIRECT_FUNCTION = 10
};

/* Relocations of the x86-64 ABI. */
enum {
  R_NONE = 0,
  R_64 = 1,
  R_PC32 = 2,
  R_PLT32 = 4,
  R_GLOB_DAT = 6,
  R_RELATIVE = 8,
  R_GOTPCREL = 9,
  R_32 = 10,
  R_32S = 11,
  R_TPOFF64 = 18,
  R_TLSGD = 19, /* These two are for shared libraries. */
  R_TLSLD = 20,
  R_GOTTPOFF = 22,
  R_TPOFF32 = 23,
  R_PC64 = 24,
  R_GOTPCRELX = 41,
  R_REX_GOTPCRELX = 42
};

enum {
  HEADER = 64,
  PROGRAM_HEADER = 56,
  PROGRAM_HEADERS = 9,
  SECTION_HEADER = 64,
  SYMBOL = 24,
  RELOCATION = 24,
  STUB = 8,
  PAGE = 4096,
  FIXED_ADDRESS = 0x400000,
  FIRST_VERSION = 2 /* 0 and 1 mean local and without a version */
};

typedef struct {
  const char *name;
  uint32_t type;
  uint64_t flags, align, entry, address;
  size_t size;
  uint32_t link, info;
} Part;

/* Where a section of an object goes. */
typedef struct {
  uint32_t part;
  size_t offset;
} Place;

/* A name that objects share, or a local symbol whose address is in ADDRESSES. */
typedef struct {
  const char *name;
  uint32_t hash;
  uint32_t input, symbol;                /* Its definition, INPUT plus one, or 0. */
  uint32_t library;                      /* Or the library plus one. */
  uint32_t version;                      /* The library's number of it, then ours. */
  uint32_t dynamic, text;                /* In DYNAMIC_SYMBOLS and DYNAMIC_STRINGS. */
  uint32_t address, thread_offset, stub; /* In ADDRESSES and STUBS, plus one. */
  uint8_t weak, needed, type;
} Name;

typedef struct {
  const unsigned char *data;
  size_t size;
  const char *title, *soname;
  const unsigned char *symbols, *versions;
  const char *strings;
  size_t symbol_count, string_size, version_count;
  const char **version_names;
  uint32_t used;
} Library;

typedef struct {
  uint32_t library, version;
} Version;

typedef struct {
  unsigned char *data;
  size_t size, capacity;
} Buffer;

typedef struct Block {
  struct Block *next;
} Block;

typedef struct {
  const ziran_elf_program *program;
  ziran_elf_input *inputs;
  size_t input_count;
  size_t *first_section, *first_symbol; /* Of each object, in PLACES and NAMES_OF. */
  Place *places;
  uint32_t *names_of; /* For each symbol of an object its name, or 0 if it is local. */
  Name *names;        /* From 1. */
  size_t name_count, name_capacity;
  uint32_t *table;
  size_t table_mask;
  Library *libraries;
  Version *versions;
  size_t version_count;
  Part parts[PARTS];
  uint32_t numbers[PARTS]; /* In the table of sections. */
  uint32_t *imports, *address_names;
  size_t import_count, address_count, stub_count, relative_count, bound_count;
  Buffer dynamic_strings, needed;
  uint64_t thread_end; /* What %fs points to. */
  unsigned char *image;
  unsigned char *relative, *bound; /* Where the next loader relocations go. */
  Block *blocks;
  char *error;
  size_t error_size;
  int failed;
} Link;

static void fail(Link *l, const char *format, ...) {
  if (l->failed) {
    return;
  }
  l->failed = 1;
  if (l->error_size) {
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(l->error, l->error_size, format, arguments);
    va_end(arguments);
  }
}

/* Zeroed memory that lasts until the end. After a failure it can be NULL. */
static void *take(Link *l, size_t count, size_t size) {
  Block *block = NULL;
  if (!size || count <= (SIZE_MAX - sizeof(Block) - 16) / size) {
    block = calloc(1, count * size + 16 + sizeof(Block));
  }
  if (!block) {
    fail(l, "out of memory");
    return NULL;
  }
  block->next = l->blocks;
  l->blocks = block;
  return (char *)block + 16;
}

static size_t add(Link *l, Buffer *to, const void *data, size_t size) {
  size_t offset = to->size;
  if (size > to->capacity - to->size) {
    size_t capacity = 2 * (to->size + size) + 256;
    unsigned char *grown = realloc(to->data, capacity);
    if (!grown) {
      fail(l, "out of memory");
      return 0;
    }
    to->data = grown;
    to->capacity = capacity;
  }
  memcpy(to->data + offset, data, size);
  to->size += size;
  return offset;
}

static uint32_t add_text(Link *l, Buffer *to, const char *text) {
  return (uint32_t)add(l, to, text, strlen(text) + 1);
}

static uint64_t align(uint64_t value, uint64_t boundary) {
  return boundary > 1 ? (value + boundary - 1) & ~(boundary - 1) : value;
}

static int starts(const char *text, const char *beginning) {
  return !strncmp(text, beginning, strlen(beginning));
}

/* _start, and atexit, which glibc keeps out of its shared library. */
static const unsigned char startup_code[] = {
    0x31, 0xed,             /* xor ebp, ebp: the end of the stack */
    0x49, 0x89, 0xd1,       /* mov r9, rdx: what the loader wants to run at exit */
    0x5e,                   /* pop rsi: argc */
    0x48, 0x89, 0xe2,       /* mov rdx, rsp: argv */
    0x48, 0x83, 0xe4, 0xf0, /* and rsp, -16 */
    0x50,                   /* push rax */
    0x54,                   /* push rsp */
    0x45, 0x31, 0xc0,       /* xor r8d, r8d */
    0x31, 0xc9,             /* xor ecx, ecx */
    0x48, 0x8d, 0x3d, 0,    0,    0,    0,          /* lea rdi, [main] */
    0xff, 0x15, 0,    0,    0,    0,                /* call [__libc_start_main] */
    0xf4,                                           /* hlt */
    0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0x31, 0xd2, /* 40, atexit: xor edx, edx */
    0x31, 0xf6,                                     /* xor esi, esi */
    0xe9, 0,    0,    0,    0};                     /* jmp __cxa_atexit */

static const ziran_elf_section startup_section = {
    ".text", startup_code, sizeof startup_code, F_ALLOC | F_EXECUTE, 16, 0, T_PROGBITS,
    0};

static const ziran_elf_symbol startup_symbols[] = {
    {"_start", 0, 34, 1, GLOBAL, FUNCTION, 0},
    {"atexit", 40, 9, 1, WEAK, FUNCTION, 0},
    {"main", 0, 0, 0, GLOBAL, 0, 0},
    {"__libc_start_main", 0, 0, 0, GLOBAL, 0, 0},
    {"__cxa_atexit", 0, 0, 0, GLOBAL, 0, 0}};

static const ziran_elf_reloc startup_relocations[] = {
    {1, 3, R_PC32, 23, -4}, {1, 4, R_GOTPCRELX, 29, -4}, {1, 5, R_PLT32, 45, -4}};

static const ziran_elf_object startup = {
    &startup_section, 1, startup_symbols, 5, startup_relocations, 3, 0};

/* The names. */

static uint32_t hash_of(const char *text) {
  uint32_t hash = 5381;
  for (; *text; text++) {
    hash = hash * 33 + (unsigned char)*text;
  }
  return hash;
}

/* The place of a name in the table, which is empty if nobody used the name yet. */
static uint32_t *find(const Link *l, const char *name, uint32_t hash) {
  size_t i = (hash * 2654435769u >> 7) & l->table_mask;
  for (;; i = (i + 1) & l->table_mask) {
    uint32_t *entry = &l->table[i];
    if (!*entry ||
        (l->names[*entry].hash == hash && !strcmp(l->names[*entry].name, name))) {
      return entry;
    }
  }
}

static uint32_t new_name(Link *l) {
  if (l->name_count + 1 >= l->name_capacity) {
    size_t capacity = 2 * l->name_capacity;
    Name *grown = take(l, capacity, sizeof *grown);
    if (!grown) {
      return 0;
    }
    memcpy(grown, l->names, l->name_capacity * sizeof *grown);
    l->names = grown;
    l->name_capacity = capacity;
  }
  return (uint32_t)++l->name_count;
}

static void check_object(Link *l, const ziran_elf_input *input) {
  const ziran_elf_object *o = input->object;
  for (size_t i = 0; i < o->section_count; i++) {
    const ziran_elf_section *s = &o->sections[i];
    if (!s->name || (s->size && !s->data && s->type != T_NOBITS)) {
      fail(l, "%s: section %zu has no name or no data", input->name, i + 1);
    } else if ((s->align & (s->align - 1)) || s->align > PAGE) {
      fail(l, "%s: %s has the alignment %llu", input->name, s->name,
           (unsigned long long)s->align);
    } else if (s->comdat) {
      fail(l, "%s: groups of sections are not supported", input->name);
    }
  }
  for (size_t i = 0; i < o->symbol_count; i++) {
    const ziran_elf_symbol *s = &o->symbols[i];
    if (s->section == COMMON) {
      fail(l, "%s: %s is a common symbol; define it in .bss", input->name, s->name);
    } else if (s->section > o->section_count && s->section != ABSOLUTE) {
      fail(l, "%s: symbol %zu is in no section", input->name, i + 1);
    } else if (s->bind != LOCAL && (!s->name || !*s->name)) {
      fail(l, "%s: symbol %zu has no name", input->name, i + 1);
    }
  }
}

static void collect_names(Link *l) {
  size_t sections = 0, symbols = 0, shared = 0, table = 64;
  l->first_section = take(l, l->input_count + 1, sizeof *l->first_section);
  l->first_symbol = take(l, l->input_count + 1, sizeof *l->first_symbol);
  if (l->failed) {
    return;
  }
  for (size_t i = 0; i < l->input_count; i++) {
    const ziran_elf_object *o = l->inputs[i].object;
    check_object(l, &l->inputs[i]);
    l->first_section[i] = sections;
    l->first_symbol[i] = symbols;
    sections += o->section_count;
    symbols += o->symbol_count;
    for (size_t k = 0; k < o->symbol_count; k++) {
      shared += o->symbols[k].bind != LOCAL;
    }
  }
  if (symbols > UINT32_MAX / 4) {
    fail(l, "too many symbols");
  }
  while (table < 2 * shared) {
    table *= 2;
  }
  l->table_mask = table - 1;
  l->table = take(l, table, sizeof *l->table);
  l->places = take(l, sections, sizeof *l->places);
  l->names_of = take(l, symbols, sizeof *l->names_of);
  l->name_capacity = shared + 64;
  l->names = take(l, l->name_capacity, sizeof *l->names);
  for (size_t i = 0; i < l->input_count && !l->failed; i++) {
    const ziran_elf_object *o = l->inputs[i].object;
    for (size_t k = 0; k < o->symbol_count; k++) {
      const ziran_elf_symbol *s = &o->symbols[k];
      if (s->bind == LOCAL) {
        continue;
      }
      uint32_t hash = hash_of(s->name), *entry = find(l, s->name, hash);
      if (!*entry) {
        uint32_t made = new_name(l);
        l->names[made].name = s->name;
        l->names[made].hash = hash;
        *entry = made;
      }
      Name *name = &l->names[*entry];
      l->names_of[l->first_symbol[i] + k] = *entry;
      if (!s->section) {
        name->needed |= s->bind != WEAK;
        continue;
      }
      if (name->input && !name->weak && s->bind != WEAK) {
        fail(l, "%s is defined in %s and in %s", s->name,
             l->inputs[name->input - 1].name, l->inputs[i].name);
        return;
      }
      if (!name->input || (name->weak && s->bind != WEAK)) {
        name->input = (uint32_t)i + 1;
        name->symbol = (uint32_t)k;
        name->weak = s->bind == WEAK;
        name->type = s->type;
      }
    }
  }
}

/* The libraries. */

/* SIZE bytes of the file, or NULL if it does not have them. */
static const unsigned char *bytes_at(const Library *library, uint64_t offset,
                                     uint64_t size) {
  return offset <= library->size && size <= library->size - offset
             ? library->data + offset
             : NULL;
}

/* The text at OFFSET of a table of strings, or NULL. */
static const char *text_at(const char *strings, size_t size, uint64_t offset) {
  return offset < size && memchr(strings + offset, 0, size - offset) ? strings + offset
                                                                     : NULL;
}

/* The bytes of section INDEX, with its size and the section that it links to. */
static const unsigned char *section_at(const Library *library, uint32_t index,
                                       uint32_t *type, size_t *size, uint32_t *link) {
  const unsigned char *file = library->data;
  const unsigned char *header =
      index < get16(file + 60)
          ? bytes_at(library, get64(file + 40) + (uint64_t)index * SECTION_HEADER,
                     SECTION_HEADER)
          : NULL;
  if (!header) {
    return NULL;
  }
  *type = get32(header + 4);
  *size = (size_t)get64(header + 32);
  *link = get32(header + 40);
  return bytes_at(library, get64(header + 24), *type == T_NOBITS ? 0 : *size);
}

/* The names of a library's versions by their numbers. */
static void read_versions(Library *library, const unsigned char *data, size_t size) {
  for (size_t at = 0, next = 1; next && at + 20 <= size; at += next) {
    uint32_t number = get16(data + at + 4) & 0x7fff;
    size_t first = at + get32(data + at + 12);
    next = get32(data + at + 16);
    if (first + 8 <= size && number < library->version_count) {
      library->version_names[number] =
          text_at(library->strings, library->string_size, get32(data + first));
    }
  }
}

static void read_library(Link *l, Library *library) {
  static const unsigned char kind[] = {0x7f, 'E', 'L', 'F', 2, 1, 1};
  const unsigned char *dynamic = NULL, *definitions = NULL;
  size_t dynamic_size = 0, definitions_size = 0;
  if (library->size < HEADER || memcmp(library->data, kind, sizeof kind) ||
      get16(library->data + 16) != 3 || get16(library->data + 18) != 62 ||
      get16(library->data + 58) != SECTION_HEADER) {
    fail(l, "%s is no shared library for x86-64", library->title);
    return;
  }
  for (uint32_t i = 0; i < get16(library->data + 60); i++) {
    uint32_t type, link;
    size_t size;
    const unsigned char *data = section_at(library, i, &type, &size, &link);
    if (!data) {
      continue;
    }
    if (type == T_DYNSYM) {
      uint32_t strings_type, unused;
      library->symbols = data;
      library->symbol_count = size / SYMBOL;
      library->strings = (const char *)section_at(library, link, &strings_type,
                                                  &library->string_size, &unused);
    } else if (type == T_VERSYM) {
      library->versions = data;
      library->version_count = size / 2;
    } else if (type == T_VERDEF) {
      definitions = data;
      definitions_size = size;
    } else if (type == T_DYNAMIC) {
      dynamic = data;
      dynamic_size = size;
    }
  }
  if (!library->symbols || !library->strings || !dynamic ||
      (library->versions && library->version_count < library->symbol_count)) {
    fail(l, "%s has no complete table of symbols", library->title);
    return;
  }
  /* 0 and 1 are no versions, and the definition of each other one has 20 bytes. */
  library->version_count = definitions_size / 20 + FIRST_VERSION;
  library->version_names =
      take(l, library->version_count, sizeof *library->version_names);
  if (l->failed) {
    return;
  }
  if (definitions) {
    read_versions(library, definitions, definitions_size);
  }
  library->soname = strrchr(library->title, '/');
  library->soname = library->soname ? library->soname + 1 : library->title;
  for (size_t at = 0; at + 16 <= dynamic_size && get64(dynamic + at); at += 16) {
    if (get64(dynamic + at) == 14) {
      const char *name =
          text_at(library->strings, library->string_size, get64(dynamic + at + 8));
      library->soname = name ? name : library->soname;
    }
  }
}

/* Before 2.34, glibc left the constructors of a program to code from its static part.
 */
static void check_libc(Link *l) {
  static const char start[] = "__libc_start_main";
  const Name *name = &l->names[*find(l, start, hash_of(start))];
  const Library *library = name->library ? &l->libraries[name->library - 1] : NULL;
  const char *version =
      library && library->version_names ? library->version_names[name->version] : NULL;
  if (version && starts(version, "GLIBC_2.2")) {
    fail(l, "%s is older than glibc 2.34", library->title);
  }
}

/* Finds what the objects do not define. */
static void search_libraries(Link *l) {
  l->libraries = take(l, l->program->library_count, sizeof *l->libraries);
  for (size_t i = 0; i < l->program->library_count && !l->failed; i++) {
    Library *library = &l->libraries[i];
    library->data = l->program->libraries[i].data;
    library->size = l->program->libraries[i].size;
    library->title = l->program->libraries[i].name;
    read_library(l, library);
    for (size_t k = 1; k < library->symbol_count && !l->failed; k++) {
      const unsigned char *symbol = library->symbols + k * SYMBOL;
      uint32_t version = library->versions ? get16(library->versions + 2 * k) : 1;
      /* Bit 15 marks an old version, which only old programs use. */
      if (!get16(symbol + 6) || symbol[4] >> 4 == LOCAL || !version ||
          version & 0x8000) {
        continue;
      }
      const char *text = text_at(library->strings, library->string_size, get32(symbol));
      uint32_t entry = text ? *find(l, text, hash_of(text)) : 0;
      Name *name = &l->names[entry];
      if (entry && !name->input && !name->library) {
        name->library = (uint32_t)i + 1;
        name->version = version < library->version_count ? version : 1;
        name->type = symbol[4] & 15;
      }
    }
  }
  if (!l->failed) {
    check_libc(l);
  }
}

/* The sections. */

static uint32_t part_of(const ziran_elf_section *s) {
  uint32_t type = s->type ? s->type : T_PROGBITS;
  if (!(s->flags & F_ALLOC) || type == T_NOTE || type == T_UNWIND ||
      !strcmp(s->name, ".eh_frame")) {
    return NOWHERE;
  }
  if (s->flags & F_EXECUTE) {
    return TEXT;
  }
  if (s->flags & F_THREAD) {
    return type == T_NOBITS ? THREAD_ZEROS : THREAD_DATA;
  }
  if (type == T_INIT_ARRAY || type == T_FINI_ARRAY || type == T_PREINIT_ARRAY) {
    return type == T_INIT_ARRAY   ? INIT_ARRAY
           : type == T_FINI_ARRAY ? FINI_ARRAY
                                  : PREINIT_ARRAY;
  }
  if (!(s->flags & F_WRITE)) {
    return READ_ONLY;
  }
  return type == T_NOBITS ? ZEROS : starts(s->name, ".data.rel.ro") ? RELOCATED : DATA;
}

/* Functions with a priority run in its order, .init_array.00101 before .init_array. */
static unsigned long priority_of(const char *name) {
  const char *number = strrchr(name, '.');
  unsigned long priority = number && number != name ? strtoul(number + 1, NULL, 10) : 0;
  return priority ? priority : 65536;
}

static void place(Link *l, const ziran_elf_section *s, Place *to, uint32_t part) {
  Part *p = &l->parts[part];
  uint64_t boundary = s->align ? s->align : 1;
  p->align = p->align < boundary ? boundary : p->align;
  to->part = part;
  to->offset = (size_t)align(p->size, boundary);
  p->size = to->offset + s->size;
}

static void place_sections(Link *l) {
  unsigned long priority = 0, next;
  for (size_t i = 0; i < l->input_count; i++) {
    const ziran_elf_object *o = l->inputs[i].object;
    for (size_t k = 0; k < o->section_count; k++) {
      uint32_t part = part_of(&o->sections[k]);
      if (part && (part < PREINIT_ARRAY || part > FINI_ARRAY)) {
        place(l, &o->sections[k], &l->places[l->first_section[i] + k], part);
      }
    }
  }
  /* Each round places the sections of the next priority. */
  for (; priority <= 65536; priority = next) {
    next = 65537;
    for (size_t i = 0; i < l->input_count; i++) {
      const ziran_elf_object *o = l->inputs[i].object;
      for (size_t k = 0; k < o->section_count; k++) {
        uint32_t part = part_of(&o->sections[k]);
        if (part < PREINIT_ARRAY || part > FINI_ARRAY) {
          continue;
        }
        unsigned long own = priority_of(o->sections[k].name);
        if (own == priority) {
          place(l, &o->sections[k], &l->places[l->first_section[i] + k], part);
        } else if (own > priority && own < next) {
          next = own;
        }
      }
    }
  }
}

/* What a relocation refers to. */
typedef struct {
  const ziran_elf_symbol *symbol; /* The definition, or NULL. */
  uint32_t input;
  uint32_t name; /* Or 0 for a local symbol. */
} Target;

static Target target_of(const Link *l, size_t input, const ziran_elf_reloc *r) {
  const ziran_elf_object *o = l->inputs[input].object;
  Target t = {NULL, (uint32_t)input, 0};
  if (!r->symbol) {
    return t;
  }
  t.name = l->names_of[l->first_symbol[input] + r->symbol - 1];
  if (!t.name) {
    t.symbol = &o->symbols[r->symbol - 1];
  } else if (l->names[t.name].input) {
    t.input = l->names[t.name].input - 1;
    t.symbol = &l->inputs[t.input].object->symbols[l->names[t.name].symbol];
  }
  return t;
}

/* Whether T is a thread-local variable or the section of such variables. */
static int is_thread_local(const Link *l, const Target *t) {
  const ziran_elf_symbol *s = t->symbol;
  return s->type == THREAD_LOCAL ||
         (s->type == SECTION && s->section &&
          l->inputs[t->input].object->sections[s->section - 1].flags & F_THREAD);
}

/* The instruction can take the address itself in place of the one in ADDRESSES. */
static int is_direct(const ziran_elf_section *s, const ziran_elf_reloc *r,
                     const Target *t) {
  const unsigned char *code = s->data;
  if (r->type == R_GOTPCREL || !t->symbol || t->symbol->section == ABSOLUTE ||
      r->offset < 2) {
    return 0;
  }
  unsigned operation = code[r->offset - 2], operand = code[r->offset - 1];
  return operation == 0x8b || (r->type == R_GOTPCRELX && operation == 0xff &&
                               (operand == 0x15 || operand == 0x25));
}

static size_t field_size(uint32_t type) {
  return type == R_NONE ? 0 : type == R_64 || type == R_PC64 ? 8 : 4;
}

/* The loader has to find the name. */
static void import(Link *l, Name *name) {
  if (!name->dynamic) {
    l->imports[l->import_count] = (uint32_t)(name - l->names);
    name->dynamic = (uint32_t)++l->import_count;
    l->libraries[name->library - 1].used = 1;
  }
}

/* The name of a target, made for a local symbol the first time. */
static Name *named(Link *l, size_t input, const ziran_elf_reloc *r, const Target *t) {
  uint32_t index = t->name;
  if (!index) {
    index = new_name(l);
    if (!index) {
      return NULL;
    }
    l->names_of[l->first_symbol[input] + r->symbol - 1] = index;
    l->names[index].name = "";
    l->names[index].input = (uint32_t)input + 1;
    l->names[index].symbol = r->symbol - 1;
    l->names[index].type = t->symbol->type;
  }
  return &l->names[index];
}

static uint32_t new_address(Link *l, const Name *name) {
  l->address_names[l->address_count] = (uint32_t)(name - l->names);
  return (uint32_t)++l->address_count;
}

static void want_address(Link *l, Name *name, const Target *t) {
  if (!name || name->address) {
    return;
  }
  name->address = new_address(l, name);
  if (name->library) {
    import(l, name);
    l->bound_count++;
  } else if (t->symbol && t->symbol->section != ABSOLUTE && !l->program->fixed) {
    l->relative_count++;
  }
}

/* Counts what the relocations need, before anything has an address. */
static void scan(Link *l, size_t input, const ziran_elf_reloc *r) {
  const ziran_elf_object *o = l->inputs[input].object;
  const char *file = l->inputs[input].name;
  if (!r->section || r->section > o->section_count || r->symbol > o->symbol_count) {
    fail(l, "%s: a relocation names a section or symbol that is not there", file);
    return;
  }
  const ziran_elf_section *s = &o->sections[r->section - 1];
  uint32_t part = l->places[l->first_section[input] + r->section - 1].part;
  size_t size = field_size(r->type);
  if (!part || !size) {
    return;
  }
  if (s->type == T_NOBITS || r->offset > s->size || size > s->size - r->offset ||
      !r->symbol) {
    fail(l, "%s: a relocation is outside %s or has no symbol", file, s->name);
    return;
  }
  Target t = target_of(l, input, r);
  Name *name = t.name ? &l->names[t.name] : NULL;
  uint32_t library = name && !t.symbol ? name->library : 0;
  const char *text = name ? name->name : t.symbol->name ? t.symbol->name : s->name;
  int thread =
      t.symbol ? is_thread_local(l, &t) : library && name->type == THREAD_LOCAL;
  if (!t.symbol && !library && name->needed) {
    fail(l, "%s: %s is not defined, and no library has it", file, text);
    return;
  }
  if (t.symbol && t.symbol->section && t.symbol->section != ABSOLUTE &&
      !l->places[l->first_section[t.input] + t.symbol->section - 1].part) {
    fail(l, "%s: %s refers to %s, which is not part of the program", file, s->name,
         text);
    return;
  }
  if (thread != (r->type == R_TPOFF32 || r->type == R_GOTTPOFF) && r->type != R_TLSGD &&
      r->type != R_TLSLD) {
    fail(l, "%s: %s is %s", file, text,
         thread ? "a thread-local variable, but used as an ordinary one"
                : "no thread-local variable, but used as one");
    return;
  }
  switch (r->type) {
  case R_64:
    if (library) {
      import(l, &l->names[t.name]);
      l->bound_count++;
    } else if (t.symbol && t.symbol->section != ABSOLUTE && !l->program->fixed) {
      l->relative_count++;
    } else {
      return;
    }
    if (part < THREAD_DATA) {
      fail(l, "%s: %s holds the address of %s and must be writable, or .data.rel.ro",
           file, s->name, text);
    }
    return;
  case R_32:
  case R_32S:
    if (!l->program->fixed) {
      fail(l, "%s: %s holds a 32-bit address of %s, which needs a fixed program", file,
           s->name, text);
      return;
    }
    /* Fall through. */
  case R_PC32:
  case R_PC64:
  case R_PLT32:
    if (t.symbol) {
      return;
    }
    if (library && name->type != FUNCTION && name->type != INDIRECT_FUNCTION) {
      fail(l, "%s: %s is data of a library; use R_X86_64_REX_GOTPCRELX", file, text);
      return;
    }
    if (!name->stub) {
      name->stub = (uint32_t)++l->stub_count;
      want_address(l, name, &t);
    }
    return;
  case R_GOTPCREL:
  case R_GOTPCRELX:
  case R_REX_GOTPCRELX:
    if (!is_direct(s, r, &t)) {
      want_address(l, named(l, input, r, &t), &t);
    }
    return;
  case R_GOTTPOFF:
    name = named(l, input, r, &t);
    if (name && !name->thread_offset) {
      name->thread_offset = new_address(l, name);
      if (library) {
        import(l, name);
        l->bound_count++;
      }
    }
    return;
  case R_TPOFF32:
    if (!t.symbol) {
      fail(l, "%s: %s is a thread-local variable of a library", file, text);
    }
    return;
  default:
    fail(l, "%s: %s uses relocation %u, which is not supported", file, s->name,
         (unsigned)r->type);
  }
}

static void scan_relocations(Link *l) {
  size_t relocations = 0;
  for (size_t i = 0; i < l->input_count; i++) {
    relocations += l->inputs[i].object->reloc_count;
  }
  /* A name has at most two addresses, and a local one comes from a relocation. */
  l->imports = take(l, l->name_count + 1, sizeof *l->imports);
  l->address_names =
      take(l, 2 * (l->name_count + relocations), sizeof *l->address_names);
  for (size_t i = 0; i < l->input_count; i++) {
    const ziran_elf_object *o = l->inputs[i].object;
    for (size_t k = 0; k < o->reloc_count && !l->failed; k++) {
      scan(l, i, &o->relocs[k]);
    }
  }
}

/* The tables for the loader. */

/* Gives every version that is used a number for this program. */
static void number_versions(Link *l) {
  l->versions = take(l, l->import_count, sizeof *l->versions);
  for (size_t i = 0; i < l->import_count && !l->failed; i++) {
    Name *name = &l->names[l->imports[i]];
    Library *library = &l->libraries[name->library - 1];
    size_t k = 0;
    if (name->version < FIRST_VERSION || !library->version_names[name->version]) {
      name->version = 1;
      continue;
    }
    while (k < l->version_count && (l->versions[k].library != name->library ||
                                    l->versions[k].version != name->version)) {
      k++;
    }
    if (k == l->version_count) {
      l->versions[l->version_count++] = (Version){name->library, name->version};
    }
    name->version = (uint32_t)k + FIRST_VERSION;
  }
}

static uint32_t version_hash(const char *name) {
  uint32_t hash = 0;
  for (; *name; name++) {
    hash = (hash << 4) + (unsigned char)*name;
    hash = (hash ^ (hash >> 28 << 4)) & 0x0fffffff;
  }
  return hash;
}

/* Which versions the program needs, by library. Returns the number of libraries. */
static uint32_t need_versions(Link *l) {
  uint32_t libraries = 0;
  size_t last = 0;
  for (size_t i = 0; i < l->program->library_count && !l->failed; i++) {
    unsigned char entry[16] = {0};
    uint16_t count = 0;
    for (size_t k = 0; k < l->version_count; k++) {
      count = (uint16_t)(count + (l->versions[k].library == i + 1));
    }
    if (!count) {
      continue;
    }
    if (libraries++) {
      put32(l->needed.data + last + 12, (uint32_t)(l->needed.size - last));
    }
    put16(entry, 1);
    put16(entry + 2, count);
    put32(entry + 4, add_text(l, &l->dynamic_strings, l->libraries[i].soname));
    put32(entry + 8, sizeof entry);
    last = add(l, &l->needed, entry, sizeof entry);
    for (size_t k = 0; k < l->version_count; k++) {
      if (l->versions[k].library == i + 1) {
        const char *name = l->libraries[i].version_names[l->versions[k].version];
        unsigned char version[16] = {0};
        put32(version, version_hash(name));
        put16(version + 6, (uint16_t)(k + FIRST_VERSION));
        put32(version + 8, add_text(l, &l->dynamic_strings, name));
        put32(version + 12, --count ? sizeof version : 0);
        add(l, &l->needed, version, sizeof version);
      }
    }
  }
  return libraries;
}

/* Sizes and addresses. */

static void set_part(Link *l, uint32_t part, const char *name, uint32_t type,
                     uint64_t flags, uint64_t entry, uint32_t to) {
  Part *p = &l->parts[part];
  p->name = name;
  p->type = type;
  p->flags = flags;
  p->entry = entry;
  p->link = to;
  p->align = p->align ? p->align : 1;
}

static void describe_parts(Link *l) {
  uint64_t data = F_ALLOC | F_WRITE;
  set_part(l, INTERPRETER, ".interp", T_PROGBITS, F_ALLOC, 0, 0);
  set_part(l, HASH, ".hash", T_HASH, F_ALLOC, 4, DYNAMIC_SYMBOLS);
  set_part(l, DYNAMIC_SYMBOLS, ".dynsym", T_DYNSYM, F_ALLOC, SYMBOL, DYNAMIC_STRINGS);
  set_part(l, DYNAMIC_STRINGS, ".dynstr", T_STRTAB, F_ALLOC, 0, 0);
  set_part(l, VERSIONS, ".gnu.version", T_VERSYM, F_ALLOC, 2, DYNAMIC_SYMBOLS);
  set_part(l, VERSIONS_NEEDED, ".gnu.version_r", T_VERNEED, F_ALLOC, 0,
           DYNAMIC_STRINGS);
  set_part(l, RELOCATIONS, ".rela.dyn", T_RELA, F_ALLOC, RELOCATION, DYNAMIC_SYMBOLS);
  set_part(l, READ_ONLY, ".rodata", T_PROGBITS, F_ALLOC, 0, 0);
  set_part(l, TEXT, ".text", T_PROGBITS, F_ALLOC | F_EXECUTE, 0, 0);
  set_part(l, STUBS, ".plt", T_PROGBITS, F_ALLOC | F_EXECUTE, STUB, 0);
  set_part(l, THREAD_DATA, ".tdata", T_PROGBITS, data | F_THREAD, 0, 0);
  set_part(l, THREAD_ZEROS, ".tbss", T_NOBITS, data | F_THREAD, 0, 0);
  set_part(l, PREINIT_ARRAY, ".preinit_array", T_PREINIT_ARRAY, data, 8, 0);
  set_part(l, INIT_ARRAY, ".init_array", T_INIT_ARRAY, data, 8, 0);
  set_part(l, FINI_ARRAY, ".fini_array", T_FINI_ARRAY, data, 8, 0);
  set_part(l, RELOCATED, ".data.rel.ro", T_PROGBITS, data, 0, 0);
  set_part(l, DYNAMIC, ".dynamic", T_DYNAMIC, data, 16, DYNAMIC_STRINGS);
  set_part(l, ADDRESSES, ".got", T_PROGBITS, data, 8, 0);
  set_part(l, DATA, ".data", T_PROGBITS, data, 0, 0);
  set_part(l, ZEROS, ".bss", T_NOBITS, data, 0, 0);
  set_part(l, SYMBOLS, ".symtab", T_SYMTAB, 0, SYMBOL, STRINGS);
  set_part(l, STRINGS, ".strtab", T_STRTAB, 0, 0, 0);
  set_part(l, SECTION_NAMES, ".shstrtab", T_STRTAB, 0, 0, 0);
}

static void size_part(Link *l, uint32_t part, size_t size, uint64_t boundary) {
  l->parts[part].size = size;
  l->parts[part].align = boundary;
}

static uint64_t part_end(const Link *l, uint32_t part) {
  return l->parts[part].address + l->parts[part].size;
}

static void give_addresses(Link *l) {
  uint64_t address = l->program->fixed ? FIXED_ADDRESS : 0;
  Part *thread = &l->parts[THREAD_DATA], *zeros = &l->parts[THREAD_ZEROS];
  uint64_t boundary = thread->align > zeros->align ? thread->align : zeros->align;
  thread->align = boundary;
  address += HEADER + PROGRAM_HEADERS * PROGRAM_HEADER;
  for (uint32_t i = 1; i < LOADED; i++) {
    Part *p = &l->parts[i];
    if (i == TEXT || i == THREAD_DATA || i == DATA) {
      address = align(address, PAGE);
    }
    p->address = align(address, p->align);
    /* Every thread has its own zeros, so they take no place here. */
    address = i == THREAD_ZEROS ? address : p->address + p->size;
  }
  l->thread_end =
      thread->address + align(part_end(l, THREAD_ZEROS) - thread->address, boundary);
  if (address > (l->program->fixed ? 0x7fffffff : 0xffffffffu)) {
    fail(l, "the program has %llu MB, too many for one program",
         (unsigned long long)(address >> 20));
  }
}

/* The address of a definition. */
static uint64_t address_of(const Link *l, uint32_t input, const ziran_elf_symbol *s) {
  if (s->section == ABSOLUTE) {
    return s->value;
  }
  const Place *to = &l->places[l->first_section[input] + s->section - 1];
  return l->parts[to->part].address + to->offset + s->value;
}

static unsigned char *bytes_of(const Link *l, uint32_t part) {
  return l->image + (l->parts[part].address - l->parts[0].address);
}

/* The contents. */

static void put_relocation(unsigned char **to, uint64_t address, uint32_t type,
                           uint32_t symbol, int64_t addend) {
  put64(*to, address);
  put64(*to + 8, (uint64_t)symbol << 32 | type);
  put64(*to + 16, (uint64_t)addend);
  *to += RELOCATION;
}

static void write_tables(Link *l) {
  const char *interpreter = l->program->interpreter;
  unsigned char *hash = bytes_of(l, HASH), *symbols = bytes_of(l, DYNAMIC_SYMBOLS);
  unsigned char *versions = bytes_of(l, VERSIONS);
  memcpy(bytes_of(l, INTERPRETER), interpreter, strlen(interpreter) + 1);
  /* The program exports nothing, so one empty bucket is enough. */
  put32(hash, 1);
  put32(hash + 4, (uint32_t)l->import_count + 1);
  for (size_t i = 0; i < l->import_count; i++) {
    const Name *name = &l->names[l->imports[i]];
    unsigned char *symbol = symbols + (i + 1) * SYMBOL;
    put32(symbol, name->text);
    symbol[4] =
        (unsigned char)((name->needed ? GLOBAL : WEAK) << 4 |
                        (name->type == INDIRECT_FUNCTION ? FUNCTION : name->type));
    put16(versions + 2 * (i + 1), (uint16_t)name->version);
  }
  memcpy(bytes_of(l, DYNAMIC_STRINGS), l->dynamic_strings.data,
         l->dynamic_strings.size);
  if (l->needed.size) {
    memcpy(bytes_of(l, VERSIONS_NEEDED), l->needed.data, l->needed.size);
  }
}

static void write_addresses(Link *l) {
  unsigned char *stubs = bytes_of(l, STUBS), *addresses = bytes_of(l, ADDRESSES);
  uint64_t base = l->parts[ADDRESSES].address;
  for (size_t i = 0; i < l->address_count; i++) {
    const Name *name = &l->names[l->address_names[i]];
    uint64_t at = base + 8 * i, value;
    int offset = name->thread_offset == i + 1;
    if (name->library) {
      put_relocation(&l->bound, at, offset ? R_TPOFF64 : R_GLOB_DAT, name->dynamic, 0);
      continue;
    }
    if (!name->input) {
      continue; /* A weak name that nobody defines has the address 0. */
    }
    const ziran_elf_symbol *s =
        &l->inputs[name->input - 1].object->symbols[name->symbol];
    value = address_of(l, name->input - 1, s) - (offset ? l->thread_end : 0);
    put64(addresses + 8 * i, value);
    if (!offset && s->section != ABSOLUTE && !l->program->fixed) {
      put_relocation(&l->relative, at, R_RELATIVE, 0, (int64_t)value);
    }
  }
  for (size_t i = 0; i < l->address_count; i++) {
    const Name *name = &l->names[l->address_names[i]];
    if (name->stub && name->address == i + 1) {
      size_t at = (name->stub - 1) * (size_t)STUB;
      uint64_t next = l->parts[STUBS].address + at + 6;
      stubs[at] = 0xff; /* jmp [address] */
      stubs[at + 1] = 0x25;
      put32(stubs + at + 2, (uint32_t)(base + 8 * i - next));
      stubs[at + 6] = stubs[at + 7] = 0xcc;
    }
  }
}

static void apply(Link *l, size_t input, const ziran_elf_reloc *r) {
  const ziran_elf_object *o = l->inputs[input].object;
  const Place *to = &l->places[l->first_section[input] + r->section - 1];
  if (!to->part || r->type == R_NONE) {
    return;
  }
  const ziran_elf_section *s = &o->sections[r->section - 1];
  Target t = target_of(l, input, r);
  const Name *name = t.name ? &l->names[t.name] : NULL;
  uint64_t at = l->parts[to->part].address + to->offset + r->offset, value = 0;
  unsigned char *field = bytes_of(l, to->part) + to->offset + r->offset;
  int is_signed = 1;
  if (t.symbol) {
    value = address_of(l, t.input, t.symbol);
  } else if (name->stub) {
    value = l->parts[STUBS].address + (name->stub - 1) * (uint64_t)STUB;
  }
  value += (uint64_t)r->addend;
  switch (r->type) {
  case R_64:
    if (!t.symbol && name->library) {
      put_relocation(&l->bound, at, R_64, name->dynamic, r->addend);
      return;
    }
    if (!t.symbol) {
      value = 0;
    } else if (t.symbol->section != ABSOLUTE && !l->program->fixed) {
      put_relocation(&l->relative, at, R_RELATIVE, 0, (int64_t)value);
    }
    put64(field, value);
    return;
  case R_PC64:
    put64(field, value - at);
    return;
  case R_32:
    is_signed = 0;
    break;
  case R_32S:
    break;
  case R_TPOFF32:
    value -= l->thread_end;
    break;
  case R_GOTTPOFF:
    value = l->parts[ADDRESSES].address + 8 * ((uint64_t)name->thread_offset - 1) +
            (uint64_t)r->addend - at;
    break;
  case R_GOTPCREL:
  case R_GOTPCRELX:
  case R_REX_GOTPCRELX:
    if (!is_direct(s, r, &t)) {
      value = l->parts[ADDRESSES].address + 8 * ((uint64_t)name->address - 1) +
              (uint64_t)r->addend - at;
    } else if (field[-2] == 0x8b) {
      field[-2] = 0x8d; /* mov becomes lea */
      value -= at;
    } else if (field[-1] == 0x15) {
      field[-2] = 0x67; /* call [address] becomes a call with an unused prefix */
      field[-1] = 0xe8;
      value -= at;
    } else {
      field[-2] = 0xe9; /* jmp [address] becomes a jmp that is one byte shorter */
      field[3] = 0x90;
      field--;
      value -= at - 1;
    }
    break;
  default:
    value -= at;
  }
  if (is_signed ? value + 0x80000000u > 0xffffffffu : value > 0xffffffffu) {
    fail(l, "%s: %s is too far from %s", l->inputs[input].name,
         name ? name->name : "a local symbol", s->name);
    return;
  }
  put32(field, (uint32_t)value);
}

static void write_sections(Link *l) {
  for (size_t i = 0; i < l->input_count; i++) {
    const ziran_elf_object *o = l->inputs[i].object;
    for (size_t k = 0; k < o->section_count; k++) {
      const Place *to = &l->places[l->first_section[i] + k];
      if (to->part && o->sections[k].type != T_NOBITS && o->sections[k].size) {
        memcpy(bytes_of(l, to->part) + to->offset, o->sections[k].data,
               o->sections[k].size);
      }
    }
    for (size_t k = 0; k < o->reloc_count && !l->failed; k++) {
      apply(l, i, &o->relocs[k]);
    }
  }
}

typedef struct {
  unsigned char *data;
  size_t count;
} Entries;

static void entry(Entries *to, uint64_t tag, uint64_t value) {
  if (to->data) {
    put64(to->data + 16 * to->count, tag);
    put64(to->data + 16 * to->count + 8, value);
  }
  to->count++;
}

/* Writes DYNAMIC, or only counts its entries while DATA is NULL. SONAMES are the places
 * of the libraries' names. */
static size_t dynamic_entries(const Link *l, unsigned char *data,
                              const uint32_t *sonames, uint32_t needed) {
  static const struct {
    uint32_t part;
    uint64_t tag, size;
  } arrays[] = {{PREINIT_ARRAY, 32, 33}, {INIT_ARRAY, 25, 27}, {FINI_ARRAY, 26, 28}};

  const Part *parts = l->parts;
  Entries to = {data, 0};
  for (size_t i = 0; i < l->program->library_count; i++) {
    if (l->libraries[i].used) {
      entry(&to, 1, sonames[i]);
    }
  }
  for (size_t i = 0; i < sizeof arrays / sizeof *arrays; i++) {
    if (parts[arrays[i].part].size) {
      entry(&to, arrays[i].tag, parts[arrays[i].part].address);
      entry(&to, arrays[i].size, parts[arrays[i].part].size);
    }
  }
  entry(&to, 4, parts[HASH].address);
  entry(&to, 5, parts[DYNAMIC_STRINGS].address);
  entry(&to, 6, parts[DYNAMIC_SYMBOLS].address);
  entry(&to, 10, parts[DYNAMIC_STRINGS].size);
  entry(&to, 11, SYMBOL);
  if (parts[RELOCATIONS].size) {
    entry(&to, 7, parts[RELOCATIONS].address);
    entry(&to, 8, parts[RELOCATIONS].size);
    entry(&to, 9, RELOCATION);
    entry(&to, 0x6ffffff9, l->relative_count);
  }
  if (needed) {
    entry(&to, 0x6ffffffe, parts[VERSIONS_NEEDED].address);
    entry(&to, 0x6fffffff, needed);
  }
  entry(&to, 0x6ffffff0, parts[VERSIONS].address);
  entry(&to, 21, 0); /* The loader tells a debugger here where its tables are. */
  entry(&to, 30, 8); /* Bind every function at the start, */
  /* which this flag says again, and that the program has no fixed address. */
  entry(&to, 0x6ffffffb, l->program->fixed ? 1 : 0x08000001);
  entry(&to, 0, 0);
  return to.count;
}

static void program_header(unsigned char **to, const Link *l, uint32_t type,
                           uint32_t flags, uint64_t start, uint64_t file_end,
                           uint64_t end, uint64_t boundary) {
  uint64_t base = l->parts[0].address;
  put32(*to, type);
  put32(*to + 4, flags);
  put64(*to + 8, start - base);
  put64(*to + 16, start);
  put64(*to + 24, start);
  put64(*to + 32, file_end - start);
  put64(*to + 40, end - start);
  put64(*to + 48, boundary);
  *to += PROGRAM_HEADER;
}

static void write_headers(Link *l, size_t sections, uint16_t section_count) {
  static const unsigned char kind[] = {0x7f, 'E', 'L', 'F', 2, 1, 1};
  const Part *p = l->parts;
  unsigned char *to = l->image + HEADER;
  uint64_t base = p[0].address, headers = base + HEADER;
  uint64_t start = address_of(l, 0, &startup_symbols[0]);

  enum { EXECUTE = 1, WRITE = 2, READ = 4 };

  memcpy(l->image, kind, sizeof kind);
  put16(l->image + 16, l->program->fixed ? 2 : 3);
  put16(l->image + 18, 62);
  put32(l->image + 20, 1);
  put64(l->image + 24, start);
  put64(l->image + 32, HEADER);
  put64(l->image + 40, sections);
  put16(l->image + 52, HEADER);
  put16(l->image + 54, PROGRAM_HEADER);
  put16(l->image + 58, SECTION_HEADER);
  put16(l->image + 60, section_count);
  put16(l->image + 62, (uint16_t)(section_count - 1));
  uint64_t end = headers + PROGRAM_HEADERS * PROGRAM_HEADER;
  program_header(&to, l, 6, READ, headers, end, end, 8);
  end = part_end(l, INTERPRETER);
  program_header(&to, l, 3, READ, p[INTERPRETER].address, end, end, 1);
  end = part_end(l, READ_ONLY);
  program_header(&to, l, 1, READ, base, end, end, PAGE);
  end = part_end(l, STUBS);
  program_header(&to, l, 1, READ | EXECUTE, p[TEXT].address, end, end, PAGE);
  program_header(&to, l, 1, READ | WRITE, p[THREAD_DATA].address, part_end(l, DATA),
                 part_end(l, ZEROS), PAGE);
  end = part_end(l, DYNAMIC);
  program_header(&to, l, 2, READ | WRITE, p[DYNAMIC].address, end, end, 8);
  /* The loader makes whole pages read-only, up to the start of DATA. */
  end = align(part_end(l, ADDRESSES), PAGE);
  program_header(&to, l, 0x6474e552, READ, p[THREAD_DATA].address, end, end, 1);
  program_header(&to, l, 0x6474e551, READ | WRITE, base, base, base, 16);
  if (p[THREAD_DATA].size || p[THREAD_ZEROS].size) {
    program_header(&to, l, 7, READ, p[THREAD_DATA].address, part_end(l, THREAD_DATA),
                   part_end(l, THREAD_ZEROS), p[THREAD_DATA].align);
  }
  put16(l->image + 56, (uint16_t)((to - l->image - HEADER) / PROGRAM_HEADER));
}

/* The names of functions and data, for debuggers and profilers. */
static void add_symbol(Link *l, Buffer *symbols, Buffer *strings, uint32_t input,
                       const ziran_elf_symbol *s) {
  unsigned char made[SYMBOL] = {0};
  uint64_t address = address_of(l, input, s);
  uint32_t part = s->section == ABSOLUTE
                      ? 0
                      : l->places[l->first_section[input] + s->section - 1].part;
  if (!part && s->section != ABSOLUTE) {
    return;
  }
  put32(made, add_text(l, strings, s->name));
  made[4] = (unsigned char)(s->bind << 4 | s->type);
  put16(made + 6, part ? (uint16_t)l->numbers[part] : ABSOLUTE);
  put64(made + 8,
        s->type == THREAD_LOCAL ? address - l->parts[THREAD_DATA].address : address);
  put64(made + 16, s->size);
  add(l, symbols, made, sizeof made);
}

static uint32_t collect_symbols(Link *l, Buffer *symbols, Buffer *strings) {
  static const unsigned char none[SYMBOL];
  uint32_t locals;
  add(l, symbols, none, sizeof none);
  add(l, strings, "", 1);
  for (size_t i = 0; i < l->input_count; i++) {
    const ziran_elf_object *o = l->inputs[i].object;
    for (size_t k = 0; k < o->symbol_count; k++) {
      const ziran_elf_symbol *s = &o->symbols[k];
      if (s->bind == LOCAL && s->section && s->name && *s->name &&
          (s->type == OBJECT || s->type == FUNCTION || s->type == THREAD_LOCAL)) {
        add_symbol(l, symbols, strings, (uint32_t)i, s);
      }
    }
  }
  locals = (uint32_t)(symbols->size / SYMBOL);
  for (size_t i = 1; i <= l->name_count; i++) {
    const Name *name = &l->names[i];
    if (name->input && *name->name) {
      add_symbol(l, symbols, strings, name->input - 1,
                 &l->inputs[name->input - 1].object->symbols[name->symbol]);
    }
  }
  return locals;
}

/* Appends what only tools read, and the table of sections. */
static size_t write_tool_parts(Link *l, Buffer *symbols, Buffer *strings,
                               Buffer *titles, const uint32_t *title_of, size_t at,
                               uint16_t *section_count) {
  const Buffer *contents[] = {symbols, strings, titles};
  size_t headers;
  *section_count = 1;
  for (uint32_t i = SYMBOLS; i < PARTS; i++) {
    const Buffer *content = contents[i - SYMBOLS];
    at = (size_t)align(at, l->parts[i].align);
    l->parts[i].address = at;
    if (content->size) {
      memcpy(l->image + at, content->data, content->size);
    }
    at += content->size;
  }
  headers = (size_t)align(at, 8);
  for (uint32_t i = 1; i < PARTS; i++) {
    const Part *p = &l->parts[i];
    if (!p->size) {
      continue;
    }
    unsigned char *to =
        l->image + headers + (size_t)SECTION_HEADER * (*section_count)++;
    put32(to, title_of[i]);
    put32(to + 4, p->type);
    put64(to + 8, p->flags);
    put64(to + 16, i < LOADED ? p->address : 0);
    put64(to + 24, i < LOADED ? p->address - l->parts[0].address : p->address);
    put64(to + 32, p->size);
    put32(to + 40, p->link ? l->numbers[p->link] : 0);
    put32(to + 44, p->info);
    put64(to + 48, p->align);
    put64(to + 56, p->entry);
  }
  return headers;
}

static size_t build(Link *l) {
  Buffer symbols = {0}, strings = {0}, titles = {0};
  uint32_t title_of[PARTS] = {0}, *sonames, needed, number = 1;
  size_t loaded, sections, total = 0;
  uint16_t section_count;
  collect_names(l);
  if (!l->failed) {
    search_libraries(l);
  }
  if (!l->failed) {
    place_sections(l);
    scan_relocations(l);
  }
  sonames = take(l, l->program->library_count, sizeof *sonames);
  if (l->failed) {
    return 0;
  }
  number_versions(l);
  add(l, &l->dynamic_strings, "", 1);
  for (size_t i = 0; i < l->program->library_count; i++) {
    if (l->libraries[i].used) {
      sonames[i] = add_text(l, &l->dynamic_strings, l->libraries[i].soname);
    }
  }
  for (size_t i = 0; i < l->import_count; i++) {
    Name *name = &l->names[l->imports[i]];
    name->text = add_text(l, &l->dynamic_strings, name->name);
  }
  needed = need_versions(l);
  size_part(l, INTERPRETER, strlen(l->program->interpreter) + 1, 1);
  size_part(l, HASH, 4 * (l->import_count + 4), 8);
  size_part(l, DYNAMIC_SYMBOLS, SYMBOL * (l->import_count + 1), 8);
  size_part(l, DYNAMIC_STRINGS, l->dynamic_strings.size, 1);
  size_part(l, VERSIONS, 2 * (l->import_count + 1), 2);
  size_part(l, VERSIONS_NEEDED, l->needed.size, 8);
  size_part(l, RELOCATIONS, RELOCATION * (l->relative_count + l->bound_count), 8);
  size_part(l, STUBS, STUB * l->stub_count, 16);
  size_part(l, ADDRESSES, 8 * l->address_count, 8);
  describe_parts(l);
  size_part(l, DYNAMIC, 16 * dynamic_entries(l, NULL, sonames, needed), 8);
  l->parts[0].address = l->program->fixed ? FIXED_ADDRESS : 0;
  l->parts[DYNAMIC_SYMBOLS].info = 1;
  l->parts[VERSIONS_NEEDED].info = needed;
  give_addresses(l);
  if (l->failed) {
    return 0;
  }
  add(l, &titles, "", 1);
  for (uint32_t i = 1; i < PARTS; i++) {
    int present = i == SECTION_NAMES ||
                  (i < LOADED ? l->parts[i].size != 0 : !l->program->stripped);
    if (present) {
      title_of[i] = add_text(l, &titles, l->parts[i].name);
      l->numbers[i] = number++;
    }
  }
  if (!l->program->stripped) {
    l->parts[SYMBOLS].info = collect_symbols(l, &symbols, &strings);
  }
  size_part(l, SYMBOLS, symbols.size, 8);
  size_part(l, STRINGS, strings.size, 1);
  size_part(l, SECTION_NAMES, titles.size, 1);
  loaded = (size_t)(part_end(l, DATA) - l->parts[0].address);
  total =
      (size_t)align(align(loaded, 8) + symbols.size + strings.size + titles.size, 8) +
      (size_t)number * SECTION_HEADER;
  l->image = l->failed ? NULL : calloc(1, total);
  if (l->image) {
    l->relative = bytes_of(l, RELOCATIONS);
    l->bound = l->relative + RELOCATION * l->relative_count;
    write_tables(l);
    write_addresses(l);
    write_sections(l);
    dynamic_entries(l, bytes_of(l, DYNAMIC), sonames, needed);
    sections = write_tool_parts(l, &symbols, &strings, &titles, title_of, loaded,
                                &section_count);
    write_headers(l, sections, section_count);
  } else {
    fail(l, "out of memory");
  }
  free(symbols.data);
  free(strings.data);
  free(titles.data);
  return total;
}

int ziran_elf_link(const ziran_elf_program *program, unsigned char **data, size_t *size,
                   char *error, size_t error_size) {
  ziran_elf_program settings = *program;
  Link l = {.program = &settings, .error = error, .error_size = error_size};
  settings.interpreter =
      settings.interpreter ? settings.interpreter : "/lib64/ld-linux-x86-64.so.2";
  *data = NULL;
  *size = 0;
  if (error_size) {
    *error = 0;
  }
  l.input_count = program->input_count + 1;
  l.inputs = take(&l, l.input_count, sizeof *l.inputs);
  if (l.inputs) {
    l.inputs[0] = (ziran_elf_input){&startup, "the start of the program"};
    if (program->input_count) {
      memcpy(l.inputs + 1, program->inputs, program->input_count * sizeof *l.inputs);
    }
    *size = build(&l);
  }
  if (l.failed) {
    free(l.image);
    l.image = NULL;
    *size = 0;
  }
  *data = l.image;
  free(l.dynamic_strings.data);
  free(l.needed.data);
  while (l.blocks) {
    Block *next = l.blocks->next;
    free(l.blocks);
    l.blocks = next;
  }
  return !l.failed;
}
