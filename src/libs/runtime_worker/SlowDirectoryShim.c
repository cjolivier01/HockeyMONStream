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
//   HSTREAM_REMOVE_ON_ERROR=PATH      remove that empty directory before failing
//                                     only if its full path matches PATH
//   HSTREAM_ASKED_LOG=FILE            every question that asks for a file's
//                                     times (fstatat, or statx with them in
//                                     its mask) appends the name it was asked
//                                     about and a newline to FILE: that is the
//                                     question an NFS client answers only
//                                     after writing the file out
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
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

static void note_asked(const char* name) {
  const int saved = errno;
  const char* log = getenv("HSTREAM_ASKED_LOG");
  if (log && *log && name) {
    const int out = open(log, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
    if (out >= 0) {
      char line[4098];
      const int length = snprintf(line, sizeof(line), "%.4095s\n", name);
      if (length > 0 && write(out, line, (size_t)length) < 0) {
      }
      close(out);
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
  return before_directory_call(dirfd(directory), 0) == 0 ? real(directory) : NULL;
}

struct dirent64* readdir64(DIR* directory) {
  static struct dirent64* (*real)(DIR*);
  if (!real)
    real = (struct dirent64 * (*)(DIR*)) dlsym(RTLD_NEXT, "readdir64");
  return before_directory_call(dirfd(directory), 0) == 0 ? real(directory) : NULL;
}

int statx(int directory, const char* restrict path, int flags, unsigned int mask, struct statx* restrict result) {
  static int (*real)(int, const char*, int, unsigned int, struct statx*);
  if (!real)
    real = (int (*)(int, const char*, int, unsigned int, struct statx*))dlsym(RTLD_NEXT, "statx");
  if (mask & (STATX_MTIME | STATX_CTIME))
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
