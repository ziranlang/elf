_Thread_local int shared_thread = 40;
int counter = 21, zeros[5000];
int *pointer_to_counter = &counter;
const char *const names[] = {"alpha", "beta"};

int twice(int x) {
  return 2 * x + zeros[x];
}
