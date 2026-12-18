#include <errno.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern unsigned char __heap_base;

int errno = 0;

struct roco_file {
  int fd;
};

static struct roco_file roco_stdin = {0};
static struct roco_file roco_stdout = {1};
static struct roco_file roco_stderr = {2};

FILE *const stdin = &roco_stdin;
FILE *const stdout = &roco_stdout;
FILE *const stderr = &roco_stderr;

/* -------------------------------------------------------------------------- */
/* Coalescing 16-byte-aligned allocator over Wasm linear memory               */
/* -------------------------------------------------------------------------- */

#define BLOCK_ALIGN 16u
#define BLOCK_FREE 1u
#define BLOCK_SIZE_MASK (~(size_t)15u)
#define WASM_PAGE_SIZE 65536u

typedef struct block {
  size_t size_flags;
  struct block *prev;
  struct block *next;
  size_t reserved;
} block_t;

_Static_assert(sizeof(block_t) == BLOCK_ALIGN, "block header must be 16 bytes");

static block_t *heap_head = NULL;
static block_t *heap_tail = NULL;
static uintptr_t heap_brk = 0;
static uintptr_t heap_limit = 0;

static size_t align_up(size_t n, size_t align) {
  return (n + (align - 1u)) & ~(align - 1u);
}

static size_t block_size(const block_t *b) {
  return b->size_flags & BLOCK_SIZE_MASK;
}

static int block_is_free(const block_t *b) {
  return (b->size_flags & BLOCK_FREE) != 0u;
}

static void heap_init(void) {
  if (heap_brk != 0u) return;
  heap_brk = align_up((uintptr_t)&__heap_base, BLOCK_ALIGN);
  heap_limit = (uintptr_t)__builtin_wasm_memory_size(0) * WASM_PAGE_SIZE;
}

static block_t *heap_extend(size_t payload_size) {
  heap_init();
  const size_t total = sizeof(block_t) + payload_size;
  if (heap_brk + total > heap_limit) {
    const size_t needed = (heap_brk + total) - heap_limit;
    const size_t pages = (needed + WASM_PAGE_SIZE - 1u) / WASM_PAGE_SIZE;
    if (__builtin_wasm_memory_grow(0, pages) == (size_t)-1) {
      errno = ENOMEM;
      return NULL;
    }
    heap_limit = (uintptr_t)__builtin_wasm_memory_size(0) * WASM_PAGE_SIZE;
  }
  block_t *b = (block_t *)heap_brk;
  heap_brk += total;
  b->size_flags = payload_size | BLOCK_FREE;
  b->prev = heap_tail;
  b->next = NULL;
  b->reserved = 0;
  if (heap_tail != NULL) {
    heap_tail->next = b;
  } else {
    heap_head = b;
  }
  heap_tail = b;
  return b;
}

static void block_split(block_t *b, size_t want) {
  const size_t cur = block_size(b);
  if (cur < want + sizeof(block_t) + BLOCK_ALIGN) return;
  block_t *rest = (block_t *)((unsigned char *)(b + 1) + want);
  rest->size_flags = (cur - want - sizeof(block_t)) | BLOCK_FREE;
  rest->prev = b;
  rest->next = b->next;
  rest->reserved = 0;
  if (b->next != NULL) {
    b->next->prev = rest;
  } else {
    heap_tail = rest;
  }
  b->next = rest;
  b->size_flags = want | (b->size_flags & BLOCK_FREE);
}

static block_t *block_coalesce(block_t *b) {
  if (b->next != NULL && block_is_free(b->next)) {
    block_t *n = b->next;
    b->size_flags = (block_size(b) + sizeof(block_t) + block_size(n)) | BLOCK_FREE;
    b->next = n->next;
    if (n->next != NULL) {
      n->next->prev = b;
    } else {
      heap_tail = b;
    }
  }
  if (b->prev != NULL && block_is_free(b->prev)) {
    block_t *p = b->prev;
    p->size_flags = (block_size(p) + sizeof(block_t) + block_size(b)) | BLOCK_FREE;
    p->next = b->next;
    if (b->next != NULL) {
      b->next->prev = p;
    } else {
      heap_tail = p;
    }
    b = p;
  }
  return b;
}

void *aligned_alloc(size_t alignment, size_t size) {
  if (alignment < BLOCK_ALIGN) alignment = BLOCK_ALIGN;
  if ((alignment & (alignment - 1u)) != 0u) return NULL;
  const size_t need = align_up(size == 0u ? BLOCK_ALIGN : size, BLOCK_ALIGN);
  heap_init();

  for (block_t *b = heap_head; b != NULL; b = b->next) {
    if (!block_is_free(b)) continue;
    const uintptr_t payload = (uintptr_t)(b + 1);
    const uintptr_t aligned = align_up(payload, alignment);
    const size_t pad = (size_t)(aligned - payload);
    if (block_size(b) < pad + need) continue;

    if (pad != 0u) {
      const size_t orig = block_size(b);
      block_t *aligned_block = (block_t *)(aligned - sizeof(block_t));
      aligned_block->size_flags = (orig - pad) | BLOCK_FREE;
      aligned_block->prev = b;
      aligned_block->next = b->next;
      aligned_block->reserved = 0;
      if (b->next != NULL) {
        b->next->prev = aligned_block;
      } else {
        heap_tail = aligned_block;
      }
      b->size_flags = (pad - sizeof(block_t)) | BLOCK_FREE;
      b->next = aligned_block;
      b = aligned_block;
    }
    block_split(b, need);
    b->size_flags &= ~BLOCK_FREE;
    return (void *)(b + 1);
  }

  /* Extend with enough headroom to guarantee alignment. */
  const size_t extra = alignment > BLOCK_ALIGN ? alignment : 0u;
  block_t *b = heap_extend(need + extra);
  if (b == NULL) return NULL;
  b = block_coalesce(b);
  const uintptr_t payload = (uintptr_t)(b + 1);
  const uintptr_t aligned = align_up(payload, alignment);
  const size_t pad = (size_t)(aligned - payload);
  if (pad != 0u) {
    const size_t orig = block_size(b);
    block_t *aligned_block = (block_t *)(aligned - sizeof(block_t));
    aligned_block->size_flags = (orig - pad) | BLOCK_FREE;
    aligned_block->prev = b;
    aligned_block->next = b->next;
    aligned_block->reserved = 0;
    if (b->next != NULL) {
      b->next->prev = aligned_block;
    } else {
      heap_tail = aligned_block;
    }
    b->size_flags = (pad - sizeof(block_t)) | BLOCK_FREE;
    b->next = aligned_block;
    b = aligned_block;
  }
  block_split(b, need);
  b->size_flags &= ~BLOCK_FREE;
  return (void *)(b + 1);
}

void *malloc(size_t size) {
  return aligned_alloc(BLOCK_ALIGN, size);
}

void *calloc(size_t nmemb, size_t size) {
  if (nmemb != 0u && size > (size_t)-1 / nmemb) {
    errno = ENOMEM;
    return NULL;
  }
  const size_t total = nmemb * size;
  void *ptr = malloc(total);
  if (ptr != NULL) {
    memset(ptr, 0, total);
  }
  return ptr;
}

void *realloc(void *ptr, size_t size) {
  if (ptr == NULL) return malloc(size);
  if (size == 0u) {
    free(ptr);
    return NULL;
  }
  block_t *b = ((block_t *)ptr) - 1;
  const size_t cur = block_size(b);
  const size_t need = align_up(size, BLOCK_ALIGN);
  if (cur >= need) {
    block_split(b, need);
    return ptr;
  }
  if (b->next != NULL && block_is_free(b->next) &&
      cur + sizeof(block_t) + block_size(b->next) >= need) {
    block_t *n = b->next;
    b->size_flags = (cur + sizeof(block_t) + block_size(n));
    b->next = n->next;
    if (n->next != NULL) {
      n->next->prev = b;
    } else {
      heap_tail = b;
    }
    block_split(b, need);
    return ptr;
  }
  void *fresh = malloc(need);
  if (fresh == NULL) return NULL;
  memcpy(fresh, ptr, cur);
  free(ptr);
  return fresh;
}

void free(void *ptr) {
  if (ptr == NULL) return;
  block_t *b = ((block_t *)ptr) - 1;
  b->size_flags |= BLOCK_FREE;
  (void)block_coalesce(b);
}

void abort(void) {
  __builtin_trap();
}

void exit(int status) {
  (void)status;
  __builtin_trap();
}

/* -------------------------------------------------------------------------- */
/* Memory and string operations (compiled with -mbulk-memory -msimd128)       */
/* -------------------------------------------------------------------------- */

void *memcpy(void *dst, const void *src, size_t n) {
  return __builtin_memcpy(dst, src, n);
}

void *memmove(void *dst, const void *src, size_t n) {
  return __builtin_memmove(dst, src, n);
}

void *memset(void *dst, int c, size_t n) {
  return __builtin_memset(dst, c, n);
}

int memcmp(const void *a, const void *b, size_t n) {
  const unsigned char *p = (const unsigned char *)a;
  const unsigned char *q = (const unsigned char *)b;
  for (size_t i = 0; i < n; i++) {
    if (p[i] != q[i]) return (int)p[i] - (int)q[i];
  }
  return 0;
}

size_t strlen(const char *s) {
  size_t n = 0;
  while (s[n] != '\0') n++;
  return n;
}

int strcmp(const char *a, const char *b) {
  while (*a != '\0' && *a == *b) {
    a++;
    b++;
  }
  return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n) {
  for (size_t i = 0; i < n; i++) {
    if (a[i] != b[i] || a[i] == '\0') {
      return (int)(unsigned char)a[i] - (int)(unsigned char)b[i];
    }
  }
  return 0;
}

char *strcpy(char *dst, const char *src) {
  char *out = dst;
  while ((*out++ = *src++) != '\0') {}
  return dst;
}

char *strncpy(char *dst, const char *src, size_t n) {
  size_t i = 0;
  for (; i < n && src[i] != '\0'; i++) dst[i] = src[i];
  for (; i < n; i++) dst[i] = '\0';
  return dst;
}

char *strchr(const char *s, int c) {
  const char ch = (char)c;
  for (;; s++) {
    if (*s == ch) return (char *)s;
    if (*s == '\0') return NULL;
  }
}

char *strdup(const char *s) {
  const size_t n = strlen(s) + 1u;
  char *copy = (char *)malloc(n);
  if (copy != NULL) memcpy(copy, s, n);
  return copy;
}

/* -------------------------------------------------------------------------- */
/* Host-only stdio / POSIX stubs (unused in browser execution)                */
/* -------------------------------------------------------------------------- */

FILE *fopen(const char *path, const char *mode) {
  (void)path;
  (void)mode;
  errno = ENOENT;
  return NULL;
}

int fclose(FILE *stream) {
  (void)stream;
  return 0;
}

size_t fread(void *ptr, size_t size, size_t nmemb, FILE *stream) {
  (void)ptr;
  (void)size;
  (void)nmemb;
  (void)stream;
  return 0;
}

size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *stream) {
  (void)ptr;
  (void)size;
  (void)nmemb;
  (void)stream;
  return 0;
}

int fseek(FILE *stream, long offset, int whence) {
  (void)stream;
  (void)offset;
  (void)whence;
  return -1;
}

long ftell(FILE *stream) {
  (void)stream;
  return -1;
}

int fputc(int c, FILE *stream) {
  (void)stream;
  return c;
}

int fflush(FILE *stream) {
  (void)stream;
  return 0;
}

int fileno(FILE *stream) {
  return stream != NULL ? stream->fd : -1;
}

int fprintf(FILE *stream, const char *fmt, ...) {
  (void)stream;
  (void)fmt;
  return 0;
}

int printf(const char *fmt, ...) {
  (void)fmt;
  return 0;
}

int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap) {
  (void)fmt;
  (void)ap;
  if (size > 0u) buf[0] = '\0';
  return 0;
}

int snprintf(char *buf, size_t size, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  const int n = vsnprintf(buf, size, fmt, ap);
  va_end(ap);
  return n;
}

int rename(const char *oldpath, const char *newpath) {
  (void)oldpath;
  (void)newpath;
  errno = ENOSYS;
  return -1;
}

int remove(const char *path) {
  (void)path;
  errno = ENOSYS;
  return -1;
}

int poll(struct pollfd *fds, nfds_t nfds, int timeout) {
  (void)fds;
  (void)nfds;
  (void)timeout;
  return 0;
}

ssize_t read(int fd, void *buf, size_t count) {
  (void)fd;
  (void)buf;
  (void)count;
  return 0;
}

ssize_t write(int fd, const void *buf, size_t count) {
  (void)fd;
  (void)buf;
  return (ssize_t)count;
}

int fsync(int fd) {
  (void)fd;
  return 0;
}

pid_t getpid(void) {
  return 1;
}
