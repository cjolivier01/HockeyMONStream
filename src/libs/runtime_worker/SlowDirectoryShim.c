// LD_PRELOAD shim for WorkerStorageTest.py: makes the directories of one name
// slow the way a workspace on shared storage is, and records what a storage
// pass asks about its entries. A local filesystem answers in microseconds, so
// a storage pass is never slow there.
//
//   HSTREAM_SLOW_DIRECTORY=slow       the directory name the wait applies to
//   HSTREAM_SLOW_READDIR_MS=N         how long each readdir of it waits: every
//                                     read of a directory can wait on a file
//                                     server
//   HSTREAM_ASKED_LOG=FILE            every question that asks for a file's
//                                     times (fstatat, or statx with them in
//                                     its mask and without
//                                     AT_STATX_DONT_SYNC) appends the name it
//                                     was asked about and a newline to FILE:
//                                     that is the question an NFS client
//                                     answers only after writing the file
//                                     out
//   HSTREAM_ASKED_BENEATH=DIRECTORY   every name a read of DIRECTORY, or of a
//                                     directory beneath it, returns is
//                                     appended to FILE as "read:NAME", so that
//                                     a pass can be told from the next. Only
//                                     there: every process that inherits the
//                                     preload reads directories, the process
//                                     guard its /proc among them, and a note
//                                     for each of those names made a
//                                     retirement late
//   HSTREAM_STALE_DIRECTORY=NAME      a directory of that name answers as one
//   HSTREAM_STALE_CALL=CALL           that was removed on a file server while
//                                     this computer still held it: CALL
//                                     (fstatat, openat, fdopendir or readdir)
//                                     fails for it with ESTALE, and
//                                     "stale:CALL" is appended to FILE each
//                                     time, so that a test can tell that the
//                                     answer was given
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

// The path a descriptor is open on, if it can be told. The caller's errno is
// left as it was.
static int path_of(int directory, char path[4096]) {
  const int saved = errno;
  char link[64];
  ssize_t length = -1;
  if (directory >= 0) {
    snprintf(link, sizeof(link), "/proc/self/fd/%d", directory);
    length = readlink(link, path, 4095);
  }
  if (length > 0)
    path[length] = '\0';
  errno = saved;
  return length > 0;
}

// Whether a descriptor is open on a directory of the given name.
static int directory_is(int directory, const char* name) {
  char path[4096];
  if (name == NULL || !*name || !path_of(directory, path))
    return 0;
  const char* base = strrchr(path, '/');
  return strcmp(base ? base + 1 : path, name) == 0;
}

// Whether a descriptor is open on the directory HSTREAM_ASKED_BENEATH names,
// or on one beneath it.
static int directory_is_noted(int directory) {
  const char* beneath = getenv("HSTREAM_ASKED_BENEATH");
  char path[4096];
  if (beneath == NULL || !*beneath || !path_of(directory, path))
    return 0;
  const size_t length = strlen(beneath);
  return strncmp(path, beneath, length) == 0 && (path[length] == '\0' || path[length] == '/');
}

// The caller's errno is left as it was: readdir reports through it, and a
// wait must not be mistaken for its failure.
static void wait_if_slow(int directory) {
  const int saved = errno;
  const char* value = getenv("HSTREAM_SLOW_READDIR_MS");
  const long milliseconds = value ? strtol(value, NULL, 10) : 0;
  if (milliseconds > 0 && directory_is(directory, getenv("HSTREAM_SLOW_DIRECTORY"))) {
    struct timespec wait = {milliseconds / 1000, (milliseconds % 1000) * 1000000L};
    while (nanosleep(&wait, &wait) != 0 && errno == EINTR) {
    }
  }
  errno = saved;
}

// The name of the directory that answers as stale to the given call, or NULL.
static const char* stale_for(const char* call) {
  const char* wanted = getenv("HSTREAM_STALE_CALL");
  const char* name = getenv("HSTREAM_STALE_DIRECTORY");
  return wanted && name && *name && strcmp(wanted, call) == 0 ? name : NULL;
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

// The answer of a directory removed on a file server, noted as given.
static void answer_stale(const char* call) {
  note("stale:", call);
  errno = ESTALE;
}

struct dirent* readdir(DIR* directory) {
  static struct dirent* (*real)(DIR*);
  if (!real)
    real = (struct dirent * (*)(DIR*)) dlsym(RTLD_NEXT, "readdir");
  if (directory_is(dirfd(directory), stale_for("readdir"))) {
    answer_stale("readdir");
    return NULL;
  }
  wait_if_slow(dirfd(directory));
  struct dirent* entry = real(directory);
  if (entry && directory_is_noted(dirfd(directory)))
    note("read:", entry->d_name);
  return entry;
}

struct dirent64* readdir64(DIR* directory) {
  static struct dirent64* (*real)(DIR*);
  if (!real)
    real = (struct dirent64 * (*)(DIR*)) dlsym(RTLD_NEXT, "readdir64");
  if (directory_is(dirfd(directory), stale_for("readdir"))) {
    answer_stale("readdir");
    return NULL;
  }
  wait_if_slow(dirfd(directory));
  struct dirent64* entry = real(directory);
  if (entry && directory_is_noted(dirfd(directory)))
    note("read:", entry->d_name);
  return entry;
}

DIR* fdopendir(int directory) {
  static DIR* (*real)(int);
  if (!real)
    real = (DIR * (*)(int)) dlsym(RTLD_NEXT, "fdopendir");
  if (directory_is(directory, stale_for("fdopendir"))) {
    answer_stale("fdopendir");
    return NULL;
  }
  return real(directory);
}

// An opening of the stale directory by its name beneath its parent. Only
// openings without O_CREAT are answered here, so no mode has to be read.
static int stale_opening(const char* path, int flags) {
  const char* name = stale_for("openat");
  return name && path && !(flags & O_CREAT) && (flags & O_DIRECTORY) && strcmp(path, name) == 0;
}

int openat(int directory, const char* path, int flags, ...) {
  static int (*real)(int, const char*, int, ...);
  if (!real)
    real = (int (*)(int, const char*, int, ...))dlsym(RTLD_NEXT, "openat");
  if (stale_opening(path, flags)) {
    answer_stale("openat");
    return -1;
  }
  mode_t mode = 0;
  if ((flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE) {
    va_list arguments;
    va_start(arguments, flags);
    mode = (mode_t)va_arg(arguments, int);
    va_end(arguments);
  }
  return real(directory, path, flags, mode);
}

int openat64(int directory, const char* path, int flags, ...) {
  static int (*real)(int, const char*, int, ...);
  if (!real)
    real = (int (*)(int, const char*, int, ...))dlsym(RTLD_NEXT, "openat64");
  if (stale_opening(path, flags)) {
    answer_stale("openat");
    return -1;
  }
  mode_t mode = 0;
  if ((flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE) {
    va_list arguments;
    va_start(arguments, flags);
    mode = (mode_t)va_arg(arguments, int);
    va_end(arguments);
  }
  return real(directory, path, flags, mode);
}

// Only a statx that may make the client write the file out counts as the
// question: one that asks for the times with AT_STATX_DONT_SYNC is answered
// from what the client already holds.
int statx(int directory, const char* restrict path, int flags, unsigned int mask, struct statx* restrict result) {
  static int (*real)(int, const char*, int, unsigned int, struct statx*);
  if (!real)
    real = (int (*)(int, const char*, int, unsigned int, struct statx*))dlsym(RTLD_NEXT, "statx");
  if ((mask & (STATX_MTIME | STATX_CTIME)) && !(flags & AT_STATX_DONT_SYNC))
    note_asked(path);
  return real(directory, path, flags, mask, result);
}

static int stale_question(const char* path) {
  const char* name = stale_for("fstatat");
  return name && path && strcmp(path, name) == 0;
}

// fstatat asks for everything a stat holds.
int fstatat(int directory, const char* restrict path, struct stat* restrict result, int flags) {
  static int (*real)(int, const char*, struct stat*, int);
  if (!real)
    real = (int (*)(int, const char*, struct stat*, int))dlsym(RTLD_NEXT, "fstatat");
  note_asked(path);
  if (stale_question(path)) {
    answer_stale("fstatat");
    return -1;
  }
  return real(directory, path, result, flags);
}

int fstatat64(int directory, const char* restrict path, struct stat64* restrict result, int flags) {
  static int (*real)(int, const char*, struct stat64*, int);
  if (!real)
    real = (int (*)(int, const char*, struct stat64*, int))dlsym(RTLD_NEXT, "fstatat64");
  note_asked(path);
  if (stale_question(path)) {
    answer_stale("fstatat");
    return -1;
  }
  return real(directory, path, result, flags);
}
