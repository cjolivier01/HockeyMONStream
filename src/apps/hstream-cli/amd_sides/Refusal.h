#pragma once

#include <string>

#include "absl/status/status.h"

// What an AMD side of the one application says of a thing it does not do yet. The words are the AMD
// launcher's admission's ("AMD Program does not yet support ..."): one line that names the thing and the
// function that was asked for it. Each AMD side of a seam is a source of its own (the sources of this directory); a
// unit that connects a function replaces its refusal with what the function does.
// docs/gpu-backend-one-application-plan.md, unit 22.
namespace hm::application::amd {
// "The AMD application does not yet support WHAT (FUNCTION)".
std::string UnsupportedText(const char* function, const char* what);
// Those words as a status, for a function that returns one. Nothing is printed here: the caller of such a
// function says its status.
absl::Status Unsupported(const char* function, const char* what);
// Those words on stderr, as one line written in one call, for a function that has no status to return.
void SayUnsupported(const char* function, const char* what);
// The status a launch ends with when the start-up refuses it: the one the application ends a launch it
// cannot make with.
inline constexpr int kRefusedLaunch = 78;
} // namespace hm::application::amd
