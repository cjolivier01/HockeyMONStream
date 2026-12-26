// LD_PRELOAD shim for WorkerStorageTest.py: makes each readdir of the
// directories of one name wait first, the way every read of a directory can
// wait on a file server when the workspace is on shared storage. A local
// filesystem answers in microseconds, so a storage pass is never slow there.
//
//   HSTREAM_SLOW_DIRECTORY=slow       the directory name the wait applies to
//   HSTREAM_SLOW_READDIR_MS=N         how long each readdir of it waits
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static void wait_if_slow(DIR* directory) {
  const char* name = getenv("HSTREAM_SLOW_DIRECTORY");
  const char* value = getenv("HSTREAM_SLOW_READDIR_MS");
  const long milliseconds = value ? strtol(value, NULL, 10) : 0;
  if (directory == NULL || name == NULL || !*name || milliseconds <= 0)
    return;
  char link[64];
  char path[4096];
  snprintf(link, sizeof(link), "/proc/self/fd/%d", dirfd(directory));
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
  wait_if_slow(directory);
  return real(directory);
}

struct dirent64* readdir64(DIR* directory) {
  static struct dirent64* (*real)(DIR*);
  if (!real)
    real = (struct dirent64 * (*)(DIR*)) dlsym(RTLD_NEXT, "readdir64");
  wait_if_slow(directory);
  return real(directory);
}
