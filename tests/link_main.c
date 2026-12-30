#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
extern _Thread_local int shared_thread;
extern int counter, *pointer_to_counter;
extern const char *const names[];
int twice(int);
int (*function)(int) = twice;
static _Thread_local char big[100] __attribute__((aligned(64)));
static _Thread_local int own = 7;
__attribute__((weak)) void nobody(void);
static int order;

__attribute__((constructor(200))) static void second(void) {
  order = order * 10 + 2;
}

__attribute__((constructor(150))) static void first(void) {
  order = order * 10 + 1;
}

__attribute__((constructor)) static void last(void) {
  order = order * 10 + 3;
}

__attribute__((destructor)) static void end(void) {
  puts("destructor");
  fflush(stdout);
}

static void at_exit(void) {
  puts("atexit");
}

static void *thread(void *p) {
  own += *(int *)p;
  shared_thread += 5;
  big[3] = 1;
  return (void *)(long)(own * 1000 + shared_thread);
}

static int compare(const void *a, const void *b) {
  return *(const int *)a - *(const int *)b;
}

int main(int argc, char **argv) {
  pthread_t id;
  void *result;
  int by = 4, v[] = {3, 1, 2};
  jmp_buf jump;
  int (*libc)(const char *, const char *) = strcmp;
  atexit(at_exit);
  pthread_create(&id, NULL, thread, &by);
  pthread_join(id, &result);
  qsort(v, 3, sizeof *v, compare);
  errno = 0;
  FILE *f = fopen("/nonexistent", "r");
  printf("%d %s order %d threads %ld %d %d aligned %d\n", argc, argv[argc - 1], order,
         (long)result, own, shared_thread, (int)((unsigned long)big % 64));
  printf("%s %s %d %d %d %d%d%d %d %s %.3f\n", names[0], names[1], twice(counter),
         function(5), *pointer_to_counter, v[0], v[1], v[2], libc("a", "a"),
         f ? "open" : strerror(errno), sin(argc) + floor(2.7));
  if (!setjmp(jump)) {
    longjmp(jump, 1);
  } else {
    fprintf(stderr, "jumped\n");
  }
  return nobody ? 1 : 3;
}
