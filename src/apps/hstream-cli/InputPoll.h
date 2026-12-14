#pragma once

#include <sys/select.h>
#include <unistd.h>

namespace hm {

// select(), as InputReady asks it. A test passes its own.
using InputSelect = int (*)(int count, fd_set* read, fd_set* write, fd_set* error, struct timeval* timeout);

// Whether a read of the descriptor would return at once, with input or with the
// end of it. Asks without waiting.
//
// Only a positive count from select() says anything about the descriptor. A
// call that a signal handler interrupts returns -1 with EINTR and leaves the
// set as it was passed, the descriptor still in it, and so does any other
// failure. Neither is input: a read that followed one would wait for a byte
// that may never come.
inline bool InputReady(int descriptor, InputSelect select_input = ::select) {
  if (descriptor < 0 || descriptor >= FD_SETSIZE)
    return false;
  fd_set readable;
  FD_ZERO(&readable);
  FD_SET(descriptor, &readable);
  struct timeval no_wait{};
  return select_input(descriptor + 1, &readable, nullptr, nullptr, &no_wait) > 0 && FD_ISSET(descriptor, &readable);
}

// Takes one byte of input without waiting for it. False when there is none, at
// the end of the input and when the read fails. Without a place to put the byte
// it takes none.
//
// read() is only called once InputReady() has said that it will return at once.
// The descriptor keeps its flags: it is shared with the processes this one
// starts and, at a terminal, with the shell, so it is never made non-blocking.
// The byte select() reported stays until this process reads it, as long as no
// other process reads the same input.
inline bool TakeReadyByte(int descriptor, char* out, InputSelect select_input = ::select) {
  if (!out || !InputReady(descriptor, select_input))
    return false;
  char byte = 0;
  if (::read(descriptor, &byte, 1) != 1)
    return false;
  *out = byte;
  return true;
}

} // namespace hm
