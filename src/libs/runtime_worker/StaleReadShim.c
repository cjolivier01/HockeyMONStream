// LD_PRELOAD shim for WorkerTest.py: makes open, fstat and read of one named
// file fail with ESTALE on a schedule, the way they do over NFS when the file
// is replaced by rename under its reader. A local filesystem never does this.
//
//   HSTREAM_STALE_FILE=client.json   the file name the failures apply to
//   HSTREAM_STALE_OPEN=N             every Nth open of it fails (0 or unset: never)
//   HSTREAM_STALE_FSTAT=N            every Nth fstat of a descriptor opened on it
//   HSTREAM_STALE_READ=N             every Nth read of such a descriptor
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

enum { kDescriptors = 4096 };
static unsigned char tracked[kDescriptors];
static unsigned opens, fstats, reads;

static int named(const char* path) {
  const char* name = getenv("HSTREAM_STALE_FILE");
  if (path == NULL || name == NULL || !*name)
    return 0;
  const char* base = strrchr(path, '/');
  return strcmp(base ? base + 1 : path, name) == 0;
}

static int due(unsigned* count, const char* variable) {
  const char* value = getenv(variable);
  const long every = value ? strtol(value, NULL, 10) : 0;
  return every > 0 && __atomic_add_fetch(count, 1, __ATOMIC_RELAXED) % (unsigned long)every == 0;
}

static int is_tracked(int descriptor) {
  return descriptor >= 0 && descriptor < kDescriptors && tracked[descriptor];
}

int open(const char* path, int flags, ...) {
  static int (*real)(const char*, int, ...);
  if (!real)
    real = (int (*)(const char*, int, ...))dlsym(RTLD_NEXT, "open");
  mode_t mode = 0;
  if (flags & (O_CREAT | O_TMPFILE)) {
    va_list arguments;
    va_start(arguments, flags);
    mode = (mode_t)va_arg(arguments, int);
    va_end(arguments);
  }
  const int wanted = named(path);
  if (wanted && due(&opens, "HSTREAM_STALE_OPEN")) {
    errno = ESTALE;
    return -1;
  }
  const int descriptor = real(path, flags, mode);
  if (descriptor >= 0 && descriptor < kDescriptors)
    tracked[descriptor] = (unsigned char)wanted;
  return descriptor;
}

int close(int descriptor) {
  static int (*real)(int);
  if (!real)
    real = (int (*)(int))dlsym(RTLD_NEXT, "close");
  if (descriptor >= 0 && descriptor < kDescriptors)
    tracked[descriptor] = 0;
  return real(descriptor);
}

int fstat(int descriptor, struct stat* information) {
  static int (*real)(int, struct stat*);
  if (!real)
    real = (int (*)(int, struct stat*))dlsym(RTLD_NEXT, "fstat");
  if (is_tracked(descriptor) && due(&fstats, "HSTREAM_STALE_FSTAT")) {
    errno = ESTALE;
    return -1;
  }
  return real(descriptor, information);
}

ssize_t read(int descriptor, void* buffer, size_t size) {
  static ssize_t (*real)(int, void*, size_t);
  if (!real)
    real = (ssize_t (*)(int, void*, size_t))dlsym(RTLD_NEXT, "read");
  if (is_tracked(descriptor) && due(&reads, "HSTREAM_STALE_READ")) {
    errno = ESTALE;
    return -1;
  }
  return real(descriptor, buffer, size);
}
