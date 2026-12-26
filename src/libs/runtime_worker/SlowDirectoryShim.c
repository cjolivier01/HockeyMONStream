// LD_PRELOAD shim for WorkerStorageTest.py: makes the directories of one name
// slow the way a workspace on shared storage is. A local filesystem answers in
// microseconds, so a storage pass is never slow there.
//
//   HSTREAM_SLOW_DIRECTORY=slow       the directory name the waits apply to
//   HSTREAM_SLOW_READDIR_MS=N         how long each readdir of it waits: every
//                                     read of a directory can wait on a file
//                                     server
//   HSTREAM_SLOW_STAT_MS=N            how long a question about one of its
//                                     entries waits when it asks for more than
//                                     the type and the size: an NFS client
//                                     first writes out a file that is being
//                                     written before it answers for its times
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void wait_if_slow(int directory, const char* variable) {
  const char* name = getenv("HSTREAM_SLOW_DIRECTORY");
  const char* value = getenv(variable);
  const long milliseconds = value ? strtol(value, NULL, 10) : 0;
  if (directory < 0 || name == NULL || !*name || milliseconds <= 0)
    return;
  char link[64];
  char path[4096];
  snprintf(link, sizeof(link), "/proc/self/fd/%d", directory);
  const ssize_t length = readlink(link, path, sizeof(path) - 1);
  if (length <= 0)
    return;
  path[length] = '\0';
  const char* base = strrchr(path, '/');
  if (strcmp(base ? base + 1 : path, name) != 0)
    return;
  const struct timespec wait = {milliseconds / 1000, (milliseconds % 1000) * 1000000L};
  nanosleep(&wait, NULL);
}

struct dirent* readdir(DIR* directory) {
  static struct dirent* (*real)(DIR*);
  if (!real)
    real = (struct dirent * (*)(DIR*)) dlsym(RTLD_NEXT, "readdir");
  wait_if_slow(dirfd(directory), "HSTREAM_SLOW_READDIR_MS");
  return real(directory);
}

struct dirent64* readdir64(DIR* directory) {
  static struct dirent64* (*real)(DIR*);
  if (!real)
    real = (struct dirent64 * (*)(DIR*)) dlsym(RTLD_NEXT, "readdir64");
  wait_if_slow(dirfd(directory), "HSTREAM_SLOW_READDIR_MS");
  return real(directory);
}

int statx(int directory, const char* restrict path, int flags, unsigned int mask, struct statx* restrict result) {
  static int (*real)(int, const char*, int, unsigned int, struct statx*);
  if (!real)
    real = (int (*)(int, const char*, int, unsigned int, struct statx*))dlsym(RTLD_NEXT, "statx");
  if (mask & ~(unsigned int)(STATX_TYPE | STATX_SIZE))
    wait_if_slow(directory, "HSTREAM_SLOW_STAT_MS");
  return real(directory, path, flags, mask, result);
}

// fstatat asks for everything a stat holds.
int fstatat(int directory, const char* restrict path, struct stat* restrict result, int flags) {
  static int (*real)(int, const char*, struct stat*, int);
  if (!real)
    real = (int (*)(int, const char*, struct stat*, int))dlsym(RTLD_NEXT, "fstatat");
  wait_if_slow(directory, "HSTREAM_SLOW_STAT_MS");
  return real(directory, path, result, flags);
}

int fstatat64(int directory, const char* restrict path, struct stat64* restrict result, int flags) {
  static int (*real)(int, const char*, struct stat64*, int);
  if (!real)
    real = (int (*)(int, const char*, struct stat64*, int))dlsym(RTLD_NEXT, "fstatat64");
  wait_if_slow(directory, "HSTREAM_SLOW_STAT_MS");
  return real(directory, path, result, flags);
}
