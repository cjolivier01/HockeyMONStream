#pragma once

#include <string>

#include "absl/status/statusor.h"

// What the application says of itself and of the device it runs on, as the backend the application
// is built for has it. The application's own files ask through these six functions and name
// neither CUDA nor the SDK's version for it. Each backend's build links one definition of them:
// NVIDIA's is DeepStreamBackendIdentity.cpp.
//
// A device's memory is not asked here. hm::inference::GpuTotalMemoryBytes of
// common/GpuMemoryProfile.h answers that for either backend from one source.
// docs/gpu-backend-one-application-plan.md, unit 12.
namespace hm::application {

// Prints the version text, which is what `--version` answers: the application's version and the
// SDK's. With `with_dependencies` it goes on to the versions of what the SDK runs on, which is
// what `--version-all` answers.
void PrintVersion(bool with_dependencies);

// What `--help` says the program is, after its name and `[OPTION...]` on the first line: the words
// the application's option table is introduced with.
const char* OptionsSummary();

// Prints what a tool that prepares a model outside the application compares its own runtime with:
// the inference runtime the application loads, and device 0 by its unique id and by its name. It
// is what `--tensorrt-runtime-info` answers. Returns the status the launch ends with.
int PrintInferenceRuntime();

// The name of a device, in the form the name of an engine file built for it carries. Devices are
// numbered as the backend's runtime numbers the ones this process may use.
absl::StatusOr<std::string> DeviceName(unsigned device);

// The path of an engine for the device of that name: `path`, with every `{gpu}` in it replaced.
// A path without one is the same file for every device.
std::string EnginePath(std::string path, const std::string& device_name);

// Whether the device this thread's work runs on is an integrated one. The application asks before
// it pauses a pipeline for the models to initialise, and only where it is not built for aarch64.
// False where the backend has no device to ask.
bool DeviceIsIntegrated();

} // namespace hm::application
