#define ZIRAN_ELF_API static
#include "ziran_elf.c"
#include <zx.h>

static Value write_function(Value context, Value args) {
  (void)context;
  Value name = zx_get(args, 0), code = zx_get(args, 1);
  if (!zxv_is_string(name) || !zx_length(name) || !zxv_is_array(code) ||
      !zx_length(code)) {
    zxv_throw(zxv_type_error(zx("expected a function name and machine code bytes")));
  }
  for (int i = 0; i < zx_length(name); ++i) {
    if (!zx_char_code(name, i)) {
      zxv_throw(zxv_type_error(zx("NUL in function name")));
    }
  }
  size_t n = zx_length(code);
  unsigned char *body = malloc(n);
  char *label = zxv_utf8(name);
  if (!body || !label) {
    free(body);
    free(label);
    zxv_throw(zxv_error(zx("out of memory")));
  }
  for (size_t i = 0; i < n; ++i) {
    Value item = zx_get(code, (int)i);
    double byte = zxv_is_number(item) ? zxv_as_number(item) : -1;
    if (!(byte >= 0 && byte <= 255 && (int)byte == byte)) {
      free(body);
      free(label);
      zxv_throw(zxv_type_error(zx("invalid machine code byte")));
    }
    body[i] = (unsigned char)byte;
  }
  ziran_elf_section section = {".text", body, n, 6, 16, 0, 1, 0};
  ziran_elf_symbol symbol = {label, 0, n, 1, 1, 2, 0};
  ziran_elf_object obj = {&section, 1, &symbol, 1, NULL, 0, 0};
  unsigned char *image;
  size_t length;
  char error[96];
  int ok = ziran_elf_write(&obj, &image, &length, error, sizeof error);
  free(body);
  free(label);
  if (!ok) {
    zxv_throw(zxv_error(zxv_string(error)));
  }
  Value result = zxv_array();
  for (size_t i = 0; i < length; ++i) {
    zxv_set(result, zxv_number(i), zxv_number(image[i]));
  }
  free(image);
  return result;
}

static void zx_module_init(void) {
  zxv_type_source("export declare const writeFunction: (name: string, code: number[]) "
                  "=> number[];\n");
  zxv_export("writeFunction", zxv_bind(write_function, zx_null()));
}
