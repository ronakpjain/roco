// Dynamic trip counts, read-only aliasing, ordered subtraction and tails.
static int a[18];
static int b[18];
static int out[18];
static int lengths[9] = {-1, 0, 1, 3, 4, 5, 8, 16, 17};

__attribute__((noinline)) static int dot(const int *p, const int *q, int n) {
  int sum = 11;
  for (int i = 0; i < n; ++i) sum += p[i] * q[i];
  return sum;
}

__attribute__((noinline)) static void combine(int *restrict d,
                                             const int *restrict p,
                                             const int *restrict q, int n,
                                             int op) {
  if (op == 0) {
    for (int i = 0; i < n; ++i) d[i] = p[i] - q[i];
  } else if (op == 1) {
    for (int i = 0; i < n; ++i) d[i] = p[i] & q[i];
  } else if (op == 2) {
    for (int i = 0; i < n; ++i) d[i] = p[i] | q[i];
  } else {
    for (int i = 0; i < n; ++i) d[i] = p[i] ^ q[i];
  }
}

int main(void) {
  for (int i = 0; i < 18; ++i) {
    a[i] = i - 8;
    b[i] = i * 3 + 2;
  }
  for (int k = 0; k < 9; ++k) {
    int n = lengths[k];
    int product = 11;
    int square = 11;
    for (int i = 0; i < n; ++i) {
      product += (i - 8) * (i * 3 + 2);
      square += (i - 8) * (i - 8);
    }
    if (dot(a, b, n) != product) return 2;
    if (dot(a, a, n) != square) return 3;
    for (int op = 0; op < 4; ++op) {
      for (int i = 0; i < 18; ++i) out[i] = 12345;
      combine(out, a, b, n, op);
      for (int i = 0; i < 18; ++i) {
        int expected = 12345;
        if (i < n) {
          if (op == 0) expected = a[i] - b[i];
          if (op == 1) expected = a[i] & b[i];
          if (op == 2) expected = a[i] | b[i];
          if (op == 3) expected = a[i] ^ b[i];
        }
        if (out[i] != expected) return 10 + op;
      }
    }
  }
  return 0;
}
