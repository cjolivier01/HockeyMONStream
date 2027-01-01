// LD_PRELOAD shim for ShiftsToolTest.py: makes the calls a command makes on its output, and one on
// the output's directory, wait or fail the way they do on a network share, and records how the
// output is handed to the file system. A local file system answers each of them in microseconds and
// without an error, so a test would otherwise never see a command wait in its commit, close a
// temporary slowly, lose a write or fail after its output has its name.
//
//   HSTREAM_SLOW_FILES_IN=DIRECTORY   the directory the settings below are for. A descriptor counts
//                                     when it is of a regular file directly in DIRECTORY, named or
//                                     not: a temporary without a name counts too
//   HSTREAM_SLOW_FILES_BELOW=TREE     a descriptor also counts when it is of a regular file anywhere
//                                     below TREE, however many directories down: a player's video
//                                     is staged in a directory whose name is drawn at random
//   HSTREAM_SLOW_FSYNC_MS=N           fsync of such a file waits N milliseconds first
//   HSTREAM_FSYNC_ERROR=E:K           the K-th fsync of such a file, counted from 1, fails with errno E
//                                     and synchronizes nothing
//   HSTREAM_SLOW_CLOSE_MS=N           close of such a file waits N milliseconds first
//   HSTREAM_SLOW_SYNC_RANGE_MS=N      sync_file_range on such a file waits N milliseconds first
//   HSTREAM_SYNC_RANGE_LOG=FILE       every sync_file_range on such a file appends its offset, its
//                                     length and its flags to FILE, a line a call
//   HSTREAM_SYNC_RANGE_ERROR=E:K      the K-th sync_file_range on such a file, counted from 1, fails
//                                     with errno E and does nothing else
//   HSTREAM_DIRECTORY_FSYNC_ERROR=E   fsync of DIRECTORY itself fails with errno E and does nothing
//                                     else: the step of a commit that comes after the output has
//                                     its name
//   HSTREAM_SLOW_ACCESS_OF=FILE       the look whether this very path is there (access) waits
//   HSTREAM_SLOW_ACCESS_MS=N          N milliseconds first, or until a signal arrives. The tool looks
//                                     for the scan's program between setting its answer to a stop and
//                                     starting the program: a test sends a stop into that wait
//
// No signal ends a wait but that last one: a share's client waits like that inside these calls.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

static int (*real_close)(int);

// Whether a path lies below a directory: directly in it, or with `deep` any number of directories down.
static int below(const char* path, const char* directory, int deep) {
  if (directory == NULL || !*directory)
    return 0;
  const size_t prefix = strlen(directory);
  return strncmp(path, directory, prefix) == 0 && path[prefix] == '/' &&
      (deep || strchr(path + prefix + 1, '/') == NULL);
}

// Whether the descriptor is of a regular file the settings are for: one directly in the directory, or
// one anywhere below the tree. The caller's errno is left as it was.
static int counts(int fd) {
  const int saved = errno;
  const char* directory = getenv("HSTREAM_SLOW_FILES_IN");
  const char* tree = getenv("HSTREAM_SLOW_FILES_BELOW");
  struct stat entry;
  char link[64];
  char path[4096];
  int found = 0;
  if (fd >= 0 && ((directory != NULL && *directory) || (tree != NULL && *tree)) && fstat(fd, &entry) == 0 &&
      S_ISREG(entry.st_mode)) {
    snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
    const ssize_t length = readlink(link, path, sizeof(path) - 1);
    if (length > 0) {
      path[length] = '\0';
      found = below(path, directory, 0) || below(path, tree, 1);
    }
  }
  errno = saved;
  return found;
}

// Waits as long as the variable says, whatever signals arrive, and leaves errno as it was.
static void wait_for(const char* variable) {
  const int saved = errno;
  const char* value = getenv(variable);
  const long milliseconds = value ? strtol(value, NULL, 10) : 0;
  if (milliseconds > 0) {
    struct timespec wait = {milliseconds / 1000, (milliseconds % 1000) * 1000000L};
    while (nanosleep(&wait, &wait) != 0 && errno == EINTR) {
    }
  }
  errno = saved;
}

// Whether the descriptor is of the directory the settings are for, itself. The caller's errno is left
// as it was.
static int is_the_directory(int fd) {
  const int saved = errno;
  const char* directory = getenv("HSTREAM_SLOW_FILES_IN");
  struct stat entry;
  char link[64];
  char path[4096];
  int found = 0;
  if (fd >= 0 && directory != NULL && *directory && fstat(fd, &entry) == 0 && S_ISDIR(entry.st_mode)) {
    snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
    const ssize_t length = readlink(link, path, sizeof(path) - 1);
    if (length > 0) {
      path[length] = '\0';
      found = strcmp(path, directory) == 0;
    }
  }
  errno = saved;
  return found;
}

int fsync(int fd) {
  static int (*real)(int);
  static int calls;
  if (!real)
    real = (int (*)(int))dlsym(RTLD_NEXT, "fsync");
  const char* error = getenv("HSTREAM_DIRECTORY_FSYNC_ERROR");
  if (error && *error && is_the_directory(fd)) {
    errno = atoi(error);
    return -1;
  }
  if (counts(fd)) {
    wait_for("HSTREAM_SLOW_FSYNC_MS");
    ++calls;
    const char* failing = getenv("HSTREAM_FSYNC_ERROR");
    const char* which = failing ? strchr(failing, ':') : NULL;
    if (which && atoi(which + 1) == calls) {
      errno = atoi(failing);
      return -1;
    }
  }
  return real(fd);
}

int close(int fd) {
  if (!real_close)
    real_close = (int (*)(int))dlsym(RTLD_NEXT, "close");
  if (counts(fd))
    wait_for("HSTREAM_SLOW_CLOSE_MS");
  return real_close(fd);
}

int sync_file_range(int fd, off64_t offset, off64_t count, unsigned int flags) {
  static int (*real)(int, off64_t, off64_t, unsigned int);
  static int calls;
  if (!real)
    real = (int (*)(int, off64_t, off64_t, unsigned int))dlsym(RTLD_NEXT, "sync_file_range");
  if (!counts(fd))
    return real(fd, offset, count, flags);
  wait_for("HSTREAM_SLOW_SYNC_RANGE_MS");
  const char* log = getenv("HSTREAM_SYNC_RANGE_LOG");
  if (log && *log) {
    if (!real_close)
      real_close = (int (*)(int))dlsym(RTLD_NEXT, "close");
    const int out = open(log, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
    if (out >= 0) {
      char line[96];
      const int length = snprintf(line, sizeof(line), "%lld %lld %u\n", (long long)offset, (long long)count, flags);
      if (length > 0 && write(out, line, (size_t)length) < 0) {
      }
      real_close(out);
    }
  }
  ++calls;
  const char* error = getenv("HSTREAM_SYNC_RANGE_ERROR");
  const char* which = error ? strchr(error, ':') : NULL;
  if (which && atoi(which + 1) == calls) {
    errno = atoi(error);
    return -1;
  }
  return real(fd, offset, count, flags);
}

int access(const char* path, int mode) {
  static int (*real)(const char*, int);
  if (!real)
    real = (int (*)(const char*, int))dlsym(RTLD_NEXT, "access");
  const char* of = getenv("HSTREAM_SLOW_ACCESS_OF");
  const char* value = getenv("HSTREAM_SLOW_ACCESS_MS");
  const long milliseconds = value ? strtol(value, NULL, 10) : 0;
  if (of && *of && path && strcmp(path, of) == 0 && milliseconds > 0) {
    const int saved = errno;
    // One wait: a signal whose handler returns ends it, and the look goes on.
    const struct timespec wait = {milliseconds / 1000, (milliseconds % 1000) * 1000000L};
    nanosleep(&wait, NULL);
    errno = saved;
  }
  return real(path, mode);
}
