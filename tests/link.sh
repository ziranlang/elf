#!/bin/sh
# Links programs with ziran_elf_link and runs them. Needs x86-64 Linux with glibc, a C
# compiler and readelf. The compiler makes the objects; it links none of the programs.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/elf-link-test.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
cc=${CC:-cc}
libraries=$(dirname "$($cc -print-file-name=libc.so.6)")
sources="ziran_elf_link.c ziran_elf_read.c"
warnings="-std=c99 -pedantic -Wall -Wextra -Wshadow -Werror"
$cc $warnings ${CFLAGS:-} tests/link_by_hand.c $sources -o "$tmp/by-hand"
$cc $warnings ${CFLAGS:-} tests/link_objects.c $sources -o "$tmp/link"
status=0
"$tmp/by-hand" "$libraries/libc.so.6" "$tmp/hand"
"$tmp/hand" > "$tmp/output" || status=$?
test "$status" = 42
grep -qx 'made by hand' "$tmp/output"

external=-fPIC
for level in -O0 -O2; do
  for threads in local-exec initial-exec; do
    for name in main data; do
      # Each file sees the thread-local variable of the other one.
      $cc $level $external -ftls-model=$threads -c "tests/link_$name.c" -o "$tmp/$name.o"
    done
    for form in "" --fixed --stripped; do
      status=0
      "$tmp/link" $form -o "$tmp/program" "$tmp/main.o" "$tmp/data.o" \
        "$libraries/libm.so.6" "$libraries/libc.so.6"
      "$tmp/program" argument > "$tmp/output" 2>&1 || status=$?
      test "$status" = 3
      cmp tests/link_main.txt "$tmp/output"
      "$tmp/link" $form -o "$tmp/again" "$tmp/main.o" "$tmp/data.o" \
        "$libraries/libm.so.6" "$libraries/libc.so.6"
      cmp "$tmp/program" "$tmp/again"
      readelf -lW "$tmp/program" > "$tmp/report" 2> "$tmp/complaints"
      test ! -s "$tmp/complaints"
      grep -q 'GNU_RELRO' "$tmp/report"
      grep -q 'GNU_STACK .* RW ' "$tmp/report"
      if grep 'LOAD .*W *E\|LOAD .*WE' "$tmp/report"; then exit 1; fi
    done
  done
done
echo "linked programs run: by hand, and from objects of $cc in 12 forms"
