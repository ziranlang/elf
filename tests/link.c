extern int answer(void);
extern unsigned char scratch[4096], *ptr;

int twice(int x) {
  return 2 * x;
}

int main(void) {
  return answer() != 42 || ptr != scratch + 13 || *ptr || scratch[4095];
}
