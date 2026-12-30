# ELF64 objects and programs

Three parts for x86-64, all C99 and without other libraries:

| Header | Does |
|---|---|
| `ziran_elf.h` | Writes an object file (`.o`) from arrays of sections, symbols and relocations |
| `ziran_elf_read.h` | Reads an object file into the same arrays |
| `ziran_elf_link.h` | Links such arrays to a dynamic Linux program |

## Writing objects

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

## Linking programs

`ziran_elf_link` takes the objects and the shared libraries, all in memory, and
returns the program. It does not run or need `ld`. The program

- is dynamic: the system's loader finds libc and the other libraries, and the
  program can load more with `dlopen`. Only libraries that it uses are named;
- asks for the symbol versions that the given libraries define, as `ld` does;
- has read-only, executable and writable parts, none both writable and
  executable. Imported functions are bound at the start, and the tables of their
  addresses are read-only after that;
- starts in a few instructions of the linker, which call `__libc_start_main`. It
  also brings `atexit`, which glibc keeps in a static archive;
- has thread-local data, constructors with priorities and destructors;
- is the same byte for byte for the same input.

`fixed` puts it at a fixed address. It then starts faster, because no address in
its data has to be changed: a compiler with 61,736 such addresses starts 1 ms
sooner. `stripped` leaves out the names of functions and data.

Objects must reach what they do not define through `R_X86_64_PLT32` for calls and
`R_X86_64_REX_GOTPCRELX` for addresses, as GCC and Clang write them with `-fPIC`.
Thread-local variables use `R_X86_64_TPOFF32`, or `R_X86_64_GOTTPOFF` from another
object (`-ftls-model=initial-exec`).

It does not support common symbols, COMDAT groups, static archives, shared libraries as
output, copies of a library's data in the program, unwind tables (`.eh_frame` is left
out) and debugging data. It says which object needs one of these, except for the last
two. Programs need glibc 2.34 or later.

## Tests

Run `tests/run.sh` on x86-64 Linux with a C compiler and `readelf`. It
links two instances of an object, checks COMDAT selection and executes code
that reads local data and calls an external C function. `tests/link.sh` links
programs with this linker, checks them with `readelf` and runs them, and checks what
it refuses. `CFLAGS="-g -fsanitize=address,undefined"` checks the memory of both.

`tests/link_objects.c` is a small command for objects of another compiler:
`link_objects [--fixed] [--stripped] -o PROGRAM FILE.o ... LIBRARY.so ...`

## Implementation choice

The ELF gABI and AMD64 psABI define the records. The installed elfutils 0.192
libelf (LGPL-3.0-or-later or GPL-2.0-or-later) supports object updates through
host file descriptors. This implementation needs only memory and C99 on both
ZX and native hosts. It encodes little-endian fields directly without importing
libelf code, host ELF headers or a system linker into the writer.

The linker exists because Ziran builds its own compiler without GCC, Clang, `as`
or `ld`. It has only what such a program needs.
