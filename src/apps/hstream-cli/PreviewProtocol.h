#pragma once

#include <glib.h>

#include <cstdio>

// A record of the preview protocol with values in it: printed and flushed at once, because the desktop that
// reads it acts on a record as it arrives. PipelineApp.cpp had this beside its record without values, which
// it keeps. The preview's side of a backend prints records of the same protocol, so it stands here once.
//
// In an unnamed namespace, as it was: every source that includes this header has it under the name and with
// the linkage it had.
namespace {

template <typename... Args>
void emit_preview_protocol(const char* format, Args... args) {
  g_print(format, args...);
  std::fflush(stdout);
}

} // namespace
