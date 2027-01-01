// LD_PRELOAD shim for WorkerStorageTest.py: makes the directories of one name
// slow the way a workspace on shared storage is, and records what a storage
// pass asks about its entries. A local filesystem answers in microseconds, so
// a storage pass is never slow there.
//
//   HSTREAM_SLOW_DIRECTORY=slow       the directory name the wait applies to
//   HSTREAM_SLOW_READDIR_MS=N         how long each readdir of it waits: every
//                                     read of a directory can wait on a file
//                                     server
//   HSTREAM_READDIR_ERROR=N           fail reads of that directory with errno N
//   HSTREAM_FDOPENDIR_ERROR=N         fail fdopendir for it with errno N
//   HSTREAM_DENY_SCRATCH_OPEN=1       record and refuse the worker's first
//                                     open of its new scratch directory
//   HSTREAM_REMOVE_ON_ERROR=PATH      remove that empty directory before failing
//                                     only if its full path matches PATH
//   HSTREAM_ASKED_LOG=FILE            every question that asks for a file's
//                                     times (fstatat, or statx with them in
//                                     its mask and without
//                                     AT_STATX_DONT_SYNC) appends the name it
//                                     was asked about and a newline to FILE:
//                                     that is the question an NFS client
//                                     answers only after writing the file out
//   HSTREAM_ASKED_BENEATH=DIRECTORY   every name a read of DIRECTORY, or of a
//                                     directory beneath it, returns is
//                                     appended to FILE as "read:NAME", so that
//                                     a pass can be told from the next. Only
//                                     there: every process that inherits the
//                                     preload reads directories, the process
//                                     guard its /proc among them, and a note
//                                     for each of those names made a
//                                     retirement late
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

// Leave errno alone unless simulating a failed read. A wait must not be
// mistaken for a failure.
static int before_directory_call(int directory, int opening) {
  const int saved = errno;
  const char* name = getenv("HSTREAM_SLOW_DIRECTORY");
  const char* value = opening ? NULL : getenv("HSTREAM_SLOW_READDIR_MS");
  const long milliseconds = value ? strtol(value, NULL, 10) : 0;
  const char* error = getenv(opening ? "HSTREAM_FDOPENDIR_ERROR" : "HSTREAM_READDIR_ERROR");
  char link[64];
  char path[4096];
  if (directory >= 0 && name != NULL && *name && (milliseconds > 0 || error)) {
    snprintf(link, sizeof(link), "/proc/self/fd/%d", directory);
    const ssize_t length = readlink(link, path, sizeof(path) - 1);
    if (length > 0) {
      path[length] = '\0';
      const char* base = strrchr(path, '/');
      if (strcmp(base ? base + 1 : path, name) == 0) {
        struct timespec wait = {milliseconds / 1000, (milliseconds % 1000) * 1000000L};
        while (nanosleep(&wait, &wait) != 0 && errno == EINTR) {
        }
        if (error) {
          const char* target = getenv("HSTREAM_REMOVE_ON_ERROR");
          if (target && strcmp(path, target) == 0 && rmdir(path) != 0)
            return -1;
          errno = atoi(error);
          return -1;
        }
      }
    }
  }
  errno = saved;
  return 0;
}

static void note(const char* prefix, const char* name) {
  const int saved = errno;
  const char* log = getenv("HSTREAM_ASKED_LOG");
  if (log && *log && name) {
    const int out = open(log, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
    if (out >= 0) {
      char line[4112];
      const int length = snprintf(line, sizeof(line), "%s%.4095s\n", prefix, name);
      if (length > 0 && write(out, line, (size_t)length) < 0) {
      }
      close(out);
    }
  }
  errno = saved;
}

static void note_asked(const char* name) {
  note("", name);
}

int open(const char* path, int flags, ...) {
  static int (*real)(const char*, int, ...);
  if (!real)
    real = (int (*)(const char*, int, ...))dlsym(RTLD_NEXT, "open");
  const char first[] = "/var/tmp/hstream-worker-";
  const char second[] = "/tmp/hstream-worker-";
  if ((flags & O_DIRECTORY) && getenv("HSTREAM_DENY_SCRATCH_OPEN") &&
      (strncmp(path, first, sizeof(first) - 1) == 0 || strncmp(path, second, sizeof(second) - 1) == 0)) {
    note("denied:", path);
    errno = EACCES;
    return -1;
  }
  if ((flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE) {
    va_list arguments;
    va_start(arguments, flags);
    const mode_t mode = va_arg(arguments, mode_t);
    va_end(arguments);
    return real(path, flags, mode);
  }
  return real(path, flags);
}

// Notes a name that a read of a directory returned, when the directory is the
// one HSTREAM_ASKED_BENEATH names or one beneath it. The caller's errno is
// left as it was.
static void note_read(DIR* directory, const char* name) {
  const int saved = errno;
  const char* beneath = getenv("HSTREAM_ASKED_BENEATH");
  char link[64];
  char path[4096];
  if (beneath && *beneath) {
    snprintf(link, sizeof(link), "/proc/self/fd/%d", dirfd(directory));
    const ssize_t length = readlink(link, path, sizeof(path) - 1);
    const size_t prefix = strlen(beneath);
    if (length > 0) {
      path[length] = '\0';
      if (strncmp(path, beneath, prefix) == 0 && (path[prefix] == '\0' || path[prefix] == '/'))
        note("read:", name);
    }
  }
  errno = saved;
}

DIR* fdopendir(int directory) {
  static DIR* (*real)(int);
  if (!real)
    real = (DIR * (*)(int)) dlsym(RTLD_NEXT, "fdopendir");
  return before_directory_call(directory, 1) == 0 ? real(directory) : NULL;
}

struct dirent* readdir(DIR* directory) {
  static struct dirent* (*real)(DIR*);
  if (!real)
    real = (struct dirent * (*)(DIR*)) dlsym(RTLD_NEXT, "readdir");
  if (before_directory_call(dirfd(directory), 0) != 0)
    return NULL;
  struct dirent* entry = real(directory);
  if (entry)
    note_read(directory, entry->d_name);
  return entry;
}

struct dirent64* readdir64(DIR* directory) {
  static struct dirent64* (*real)(DIR*);
  if (!real)
    real = (struct dirent64 * (*)(DIR*)) dlsym(RTLD_NEXT, "readdir64");
  if (before_directory_call(dirfd(directory), 0) != 0)
    return NULL;
  struct dirent64* entry = real(directory);
  if (entry)
    note_read(directory, entry->d_name);
  return entry;
}

int statx(int directory, const char* restrict path, int flags, unsigned int mask, struct statx* restrict result) {
  static int (*real)(int, const char*, int, unsigned int, struct statx*);
  if (!real)
    real = (int (*)(int, const char*, int, unsigned int, struct statx*))dlsym(RTLD_NEXT, "statx");
  // A statx that tells the client not to synchronize is answered from what
  // the client holds and writes nothing out: not the question noted here.
  if ((mask & (STATX_MTIME | STATX_CTIME)) && !(flags & AT_STATX_DONT_SYNC))
    note_asked(path);
  return real(directory, path, flags, mask, result);
}

// fstatat asks for everything a stat holds.
int fstatat(int directory, const char* restrict path, struct stat* restrict result, int flags) {
  static int (*real)(int, const char*, struct stat*, int);
  if (!real)
    real = (int (*)(int, const char*, struct stat*, int))dlsym(RTLD_NEXT, "fstatat");
  note_asked(path);
  return real(directory, path, result, flags);
}

int fstatat64(int directory, const char* restrict path, struct stat64* restrict result, int flags) {
  static int (*real)(int, const char*, struct stat64*, int);
  if (!real)
    real = (int (*)(int, const char*, struct stat64*, int))dlsym(RTLD_NEXT, "fstatat64");
  note_asked(path);
  return real(directory, path, result, flags);
}
