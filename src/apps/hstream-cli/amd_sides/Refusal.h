#pragma once

#include <string>

#include "absl/status/status.h"

// What an AMD side of the one application says of a thing it does not do yet. The words are the AMD
// launcher's admission's ("AMD Program does not yet support ..."): one line that names the thing and the
// function that was asked for it. Each AMD side of a seam is a source of its own (the sources of this directory); a
// unit that connects a function replaces its refusal with what the function does.
// docs/gpu-backend-one-application-plan.md, units 22 and 31h.
namespace hm::application::amd {
// "The AMD application does not yet support WHAT (FUNCTION)".
std::string UnsupportedText(const char* function, const char* what);
// Those words as a status, for a function that returns one. Nothing is printed here: the caller of such a
// function says its status.
absl::Status Unsupported(const char* function, const char* what);
// Those words on stderr, as one line written in one call, for a function that has no status to return.
void SayUnsupported(const char* function, const char* what);
// A second form of words, for what the application does not take and no unit of the plan opens: a form of a
// launch's line, named as the line spells it, with what a line holds in its place (LaunchForms.h, unit 31h).
// "Does not yet support" would be false of such a form.
// "The AMD application does not take WHAT: WRITE (FUNCTION)".
std::string NotTakenText(const char* function, const char* what, const char* write);
// Those words on stderr, as one line written in one call.
void SayNotTaken(const char* function, const char* what, const char* write);
// The status a launch ends with when the start-up refuses it: the one the application ends a launch it
// cannot make with.
inline constexpr int kRefusedLaunch = 78;
} // namespace hm::application::amd
