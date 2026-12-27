#pragma once

#include <glib.h>

#include <cstdint>
#include <optional>

// The start of a launch, as the backend the application is built for has it. The application's
// own files ask through these five functions and name nothing of a backend. Each backend's build
// links one definition of them: NVIDIA's is DeepStreamApplicationStartup.cpp.
//
// Three of the answers differ between the backends on purpose, and each keeps what its backend
// does: whether a launch can end in the start-up, the form of a time limit, and where a command
// ends. docs/gpu-backend-one-application-plan.md, unit 11.
namespace hm::application {

// The word `--benchmark-backend` answers with. Nothing has been prepared when it is asked.
const char* BackendName();

// Prepares the process for the backend, before GStreamer starts and before the application reads
// an option. It is given the command line as main received it, and may execute the process again
// with it, in which case it does not return.
//
// A value is the status the launch ends with: main returns it and does nothing more. The call has
// then said why, where the launch failed, or has done all the launch asked for. No value: the
// launch goes on.
std::optional<int> StartUp(int argc, char* argv[]);

// `--time-limit` in the form the backend's command line gives it: the entry for the application's
// option table, which names where the option is read to. One table is read at a time.
GOptionEntry TimeLimitOption();

// The limit that table was given, once it has been parsed, as a length in nanoseconds. Zero when
// the command line gave none. The application carries the limit as this length.
uint64_t TimeLimitNanoseconds();

// Takes one byte of the application's input without waiting, and only once the command it belongs
// to may be acted on: the backend says where a command ends. False when there is none to take.
bool TakeCommandByte(char* out);

} // namespace hm::application
