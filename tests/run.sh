#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/elf-test.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
${CC:-cc} -std=c99 -pedantic -Wall -Wextra -Werror ${CFLAGS:-} tests/write.c ziran_elf.c -o "$tmp/write"
"$tmp/write" > "$tmp/answer.o"
readelf -W -g -S -s -r "$tmp/answer.o" > "$tmp/report"
grep -F 'COMDAT group section' "$tmp/report"
grep -F '.rela.text.answer' "$tmp/report"
grep -F '1234567887654321' "$tmp/report"
grep -F '.note.GNU-stack' "$tmp/report"
# Both objects define strong symbols. The linker must discard one whole group.
${CC:-cc} tests/link.c "$tmp/answer.o" "$tmp/answer.o" -o "$tmp/check"
"$tmp/check"
readelf -W -l "$tmp/check" | grep 'GNU_STACK .* RW '
