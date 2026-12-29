#include "../ziran_elf.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void reject(const ziran_elf_object *obj) {
  unsigned char dummy, *bytes = &dummy;
  size_t length = 1;
  char error[7];
  assert(!ziran_elf_write(obj, &bytes, &length, error, sizeof error));
  assert(!bytes && !length && *error && !error[6]);
}

int main(int argc, char **argv) {
  (void)argv;
  /* mov number(%rip),%edi ; jmp twice@PLT */
  unsigned char code[] = {0x8b, 0x3d, 0, 0, 0, 0, 0xe9, 0, 0, 0, 0};
  unsigned char number[] = {21, 0, 0, 0};
  ziran_elf_section sections[] = {
      {".text.answer", code, sizeof code, 6, 16, 0, 1, 1},
      {".rodata.number", number, sizeof number, 2, 4, 0, 1, 1},
      {".bss.scratch", NULL, 4096, 3, 64, 0, 8, 1},
      {".data.ptr", code, 8, 3, 8, 0, 1, 1},
  };
  ziran_elf_symbol symbols[] = {
      {"answer", 0, sizeof code, 1, 1, 2, 0},
      {"twice", 0, 0, 0, 1, 0, 0},
      {"number", 0, 4, 2, 0, 1, 0},
      {"scratch", 0, 4096, 3, 1, 1, 2},
      {"ptr", 0, 8, 4, 1, 1, 0},
      {"constant", 0x1234567887654321ULL, 0, 0xfff1, 0, 0, 0},
      {"common", 16, 16, 0xfff2, 1, 1, 0},
  };
  ziran_elf_reloc relocs[] = {{1, 3, 2, 2, -4}, {4, 4, 1, 0, 13}, {1, 2, 4, 7, -4}};
  ziran_elf_object obj = {sections, 4, symbols, 7, relocs, 3, 0};
  unsigned char *bytes;
  size_t length;
  char err[128];
  if (argc > 1) {
    obj.executable_stack = 1;
    obj.section_count = obj.symbol_count = obj.reloc_count = 0;
    if (argc > 2) {
      ziran_elf_section supplied = {".note.GNU-stack", NULL, 0, 0, 1, 0, 1, 0};
      sections[0] = supplied;
      obj.section_count = 1;
    }
    assert(ziran_elf_write(&obj, &bytes, &length, err, sizeof err));
    assert(fwrite(bytes, 1, length, stdout) == length);
    free(bytes);
    return 0;
  }
  assert(ziran_elf_write(&obj, &bytes, &length, err, sizeof err));
  assert(!*err && length < 4096 && fwrite(bytes, 1, length, stdout) == length);
  free(bytes);
  sections[0].align = 3;
  reject(&obj);
  sections[0].align = 16;
  sections[0].comdat = 8;
  reject(&obj);
  sections[0].comdat = 1;
  sections[0].size = SIZE_MAX;
  reject(&obj);
  sections[0].size = sizeof code;
  relocs[0].symbol = 8;
  reject(&obj);
  relocs[0].symbol = 3;
  relocs[0].offset = 8;
  reject(&obj);
  relocs[0].offset = 11;
  reject(&obj);
  obj.reloc_count = 0;
  symbols[0].section = 5;
  reject(&obj);
  obj.symbol_count = 0;
  obj.section_count = 0;
  assert(ziran_elf_write(&obj, &bytes, &length, NULL, 0));
  free(bytes);
  return 0;
}
