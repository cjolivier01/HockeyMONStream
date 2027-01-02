// LD_PRELOAD shim for ShiftsAnswersToolTest.py: two states of a game's file system that a command refuses by a
// word of its own and that a test cannot bring about otherwise. A disk with room answers that it has room,
// and no second program saves a document in the microseconds between a command's read of it and its save.
//
//   HSTREAM_FREE_BYTES=N            a file system that is asked how much room it has (fstatvfs) answers that
//                                   this user may write N bytes more, whatever it holds
//   HSTREAM_REPLACED_FILE=PATH      just before this process opens PATH for the K-th time, counted from 1,
//   HSTREAM_REPLACED_WITH=OTHER     PATH gets the bytes of OTHER, under its own name and in one step, as a
//   HSTREAM_REPLACED_AT_OPEN=K      program that takes no shift lock saves the document. PATH is compared
//                                   as it is written: the path the command itself opens
//
// The caller's errno is left as it was by everything the shim does itself.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <unistd.h>

static int (*real_open)(const char*, int, ...);
static int (*real_fstatvfs)(int, struct statvfs*);
static int opened;

// Puts the other file's bytes where the path is: written beside it and renamed over it.
static void replace(const char* path, const char* other) {
  char beside[4096];
  char buffer[65536];
  if (snprintf(beside, sizeof(beside), "%s.replaced-%ld", path, (long)getpid()) >= (int)sizeof(beside))
    return;
  const int from = real_open(other, O_RDONLY | O_CLOEXEC);
  if (from < 0)
    return;
  const int to = real_open(beside, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  if (to < 0) {
    close(from);
    return;
  }
  int whole = 1;
  for (;;) {
    const ssize_t count = read(from, buffer, sizeof(buffer));
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0) {
      whole = count == 0;
      break;
    }
    for (ssize_t at = 0; at < count;) {
      const ssize_t written = write(to, buffer + at, (size_t)(count - at));
      if (written < 0 && errno == EINTR)
        continue;
      if (written <= 0) {
        whole = 0;
        break;
      }
      at += written;
    }
    if (!whole)
      break;
  }
  close(from);
  close(to);
  if (whole)
    rename(beside, path);
  else
    unlink(beside);
}

static int opens(const char* path, int flags, mode_t mode) {
  if (real_open == NULL)
    real_open = (int (*)(const char*, int, ...))dlsym(RTLD_NEXT, "open");
  const char* watched = getenv("HSTREAM_REPLACED_FILE");
  const char* other = getenv("HSTREAM_REPLACED_WITH");
  const char* at = getenv("HSTREAM_REPLACED_AT_OPEN");
  if (path != NULL && watched != NULL && other != NULL && at != NULL && strcmp(path, watched) == 0) {
    const int saved = errno;
    if (++opened == atoi(at))
      replace(path, other);
    errno = saved;
  }
  return real_open(path, flags, mode);
}

int open(const char* path, int flags, ...) {
  mode_t mode = 0;
  if ((flags & O_CREAT) != 0 || (flags & O_TMPFILE) == O_TMPFILE) {
    va_list arguments;
    va_start(arguments, flags);
    mode = (mode_t)va_arg(arguments, int);
    va_end(arguments);
  }
  return opens(path, flags, mode);
}

int open64(const char* path, int flags, ...) {
  mode_t mode = 0;
  if ((flags & O_CREAT) != 0 || (flags & O_TMPFILE) == O_TMPFILE) {
    va_list arguments;
    va_start(arguments, flags);
    mode = (mode_t)va_arg(arguments, int);
    va_end(arguments);
  }
  return opens(path, flags | O_LARGEFILE, mode);
}

int fstatvfs(int fd, struct statvfs* answer) {
  if (real_fstatvfs == NULL)
    real_fstatvfs = (int (*)(int, struct statvfs*))dlsym(RTLD_NEXT, "fstatvfs");
  const int result = real_fstatvfs(fd, answer);
  const char* room = getenv("HSTREAM_FREE_BYTES");
  if (result == 0 && room != NULL && *room) {
    // Room is the blocks this user may still write times the size of one: N blocks of one byte.
    answer->f_frsize = 1;
    answer->f_bavail = (fsblkcnt_t)strtoull(room, NULL, 10);
  }
  return result;
}
