#ifndef ZIRAN_ELF_BYTES_H
#define ZIRAN_ELF_BYTES_H
#include <stdint.h>

/* Little-endian fields, independent of the host's alignment and byte order. */
static inline void put16(unsigned char *p, uint16_t n) {
  p[0] = (unsigned char)n;
  p[1] = (unsigned char)(n >> 8);
}

static inline void put32(unsigned char *p, uint32_t n) {
  put16(p, (uint16_t)n);
  put16(p + 2, (uint16_t)(n >> 16));
}

static inline void put64(unsigned char *p, uint64_t n) {
  put32(p, (uint32_t)n);
  put32(p + 4, (uint32_t)(n >> 32));
}

static inline uint16_t get16(const unsigned char *p) {
  return (uint16_t)(p[0] | p[1] << 8);
}

static inline uint32_t get32(const unsigned char *p) {
  return get16(p) | (uint32_t)get16(p + 2) << 16;
}

static inline uint64_t get64(const unsigned char *p) {
  return get32(p) | (uint64_t)get32(p + 4) << 32;
}
#endif
