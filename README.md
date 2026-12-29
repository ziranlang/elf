# ELF64 object writer

An assembler or code generator can call `ziran_elf_write` with arrays of sections,
symbols and relocations. Compile `ziran_elf.c` as C99 and include `ziran_elf.h`.
The writer borrows its inputs. Free the returned byte buffer with `free()`.
On failure it clears the outputs and can return a bounded error string.

Use one-based input indices and x86-64 ELF ABI constants. Supply byte sections
or `SHT_NOBITS` storage, with zero or power-of-two alignment. The writer moves
local symbols before nonlocals and builds the string tables, symbol table and
per-section `SHT_RELA` tables. Relocations take explicit signed addends. The
caller selects relocation codes appropriate to the instructions. Set `comdat`
to a signature symbol index on every member. Its relocation sections join the
same group. An explicit `.note.GNU-stack` takes precedence over `executable_stack`.
Extended section indices are unsupported.

`writeFunction(name, code)` is the ZX entry for a single global function with
no relocations. It takes a nonempty name without NUL and an array of machine
code bytes, throws on invalid input and returns the object as an array of bytes.

Run `tests/run.sh` on x86-64 Linux with a C compiler and `readelf`. The test
links two instances of the object, checks COMDAT selection and executes code
that reads local data and calls an external C function.

## Implementation choice

The SDK catalog and compiler contain no reusable relocatable object writer.
The ELF gABI and AMD64 psABI define the records. The installed elfutils 0.192
libelf (LGPL-3.0-or-later or GPL-2.0-or-later) supports object updates through
host file descriptors. This implementation needs only memory and C99 on both
ZX and native hosts. It encodes little-endian fields directly without importing
libelf code, host ELF headers or a system linker into the writer.
