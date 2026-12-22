#include <cstring>

int junk() {
  volatile long x[64];
  for (int i = 0; i < 64; ++i) x[i] = 0x7fffffffffff;   // what a later frame finds on the stack
  return x[3] != 0;
}

int table(int n) {
  int a = n;
  int f[a + 1];
  long long pre[a + 2][a + 1];
  memset(f, 0, sizeof(f));
  memset(pre, 0, sizeof(pre));
  f[1] = 7;
  pre[2][3] = 9;
  return f[1] + (int)pre[0][0];
}

int main() {
  junk();
  return table(3) == 7 ? 0 : 1;
}
