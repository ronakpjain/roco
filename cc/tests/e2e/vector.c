// Auto-vectorization workload for roco_cc -O2.
//
// The two kernels are ordinary counted loops. At -O2 the compiler lowers
// them to the roco Zve32x subset (vsetvli/vle32.v/vadd.vv/vse32.v and
// vredsum.vs); at -O0 and -O1 they run as scalar loops. The remainder paths
// and zero-length cases are checked against the scalar result.

static int a[16];
static int b[16];
static int output[16];
static unsigned sizes[9] = {0u, 1u, 2u, 3u, 4u, 5u, 7u, 15u, 16u};

__attribute__((noinline)) static void add_arrays(int *restrict destination,
                                                 const int *restrict left,
                                                 const int *restrict right,
                                                 unsigned count) {
  for (unsigned i = 0; i < count; i++) {
    destination[i] = left[i] + right[i];
  }
}

__attribute__((noinline)) static int sum_array(const int *restrict values,
                                               unsigned count) {
  int total = 0;
  for (unsigned i = 0; i < count; i++) {
    total += values[i];
  }
  return total;
}

__attribute__((noinline)) static void add_arrays_signed(
    int *restrict destination, const int *restrict left,
    const int *restrict right, int count) {
  for (int i = 0; i < count; i++) {
    destination[i] = left[i] + right[i];
  }
}

__attribute__((noinline)) static int sum_array_signed(
    const int *restrict values, int count) {
  int total = 0;
  for (int i = 0; i < count; i++) {
    total += values[i];
  }
  return total;
}

static int check(unsigned count) {
  int expected = 0;
  for (int i = 0; i < 16; i++) {
    output[i] = 0x55555555;
  }
  add_arrays(output, a, b, count);
  for (unsigned i = 0; i < 16u; i++) {
    if (i < count) {
      if (output[i] != a[i] + b[i]) {
        return 1;
      }
    } else if (output[i] != 0x55555555) {
      return 2;
    }
  }
  expected = sum_array(a, count);
  return expected == sum_array_signed(a, (int)count) ? 0 : 3;
}

int main(void) {
  for (int i = 0; i < 16; i++) {
    a[i] = i - 7;
    b[i] = 2 * i + 3;
  }

  for (int index = 0; index < 9; index++) {
    const int result = check(sizes[index]);
    if (result != 0) {
      return 10 + index * 4 + result;
    }
  }

  if (sum_array_signed(a, -1) != 0) {
    return 50;
  }
  if (sum_array(a, 0u) != 0) {
    return 51;
  }
  if (sum_array_signed(a, 0) != 0) {
    return 52;
  }
  return 0;
}
