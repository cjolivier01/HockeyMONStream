#pragma once

#include <filesystem>
#include <optional>
#include <string>

#include "absl/status/status.h"

// MIOpen's kernel cache, which a model of an AMD launch cannot do without. MIGraphX runs some of a
// detector's layers through MIOpen, and MIOpen keeps the kernels it compiles for them in a database in a
// directory of the account's. Where it cannot open that database it says so on stderr at every frame
// ("MIOpen Error: ... unable to open database file"), runs on, and the layers' results are wrong: on a
// Radeon RX 9060 XT the reference minute then gave 92,911 detections and 13,311 track observations where
// it gives 205,821 and 87,585, with status 0 and a complete record. So model preparation looks at the
// directory before it compiles anything, and a launch whose MIOpen could not write there is refused by
// the directory's name.
//
// The directory is the one MIOpen itself uses: `MIOPEN_CUSTOM_CACHE_DIR` where the environment names
// one, else `.cache/miopen` below the account's home (a private `XDG_CACHE_HOME` does not move it). The
// database stands in that directory or in a directory of it named for the library's version: MIOpen 3.4
// (ROCm 6.4) keeps a named directory flat and its default by version, MIOpen 3.6 keeps both by version,
// read from what each left on a Radeon RX 9060 XT and a Radeon 780M. So both places are looked at.
//
// A named directory is looked at as it is written, and MIOpen does not take every name so: it reads a `~`
// as the account's home, wherever in the name it stands (MIOpen 3.6 on a Radeon 780M: named `~/kernels` it
// kept its database below the home, and named `/a/b~c` in `/a/b<the home>c`). A name that holds a `~` is
// therefore refused by the variable and the name, and not followed: what stands between a launch and
// wrong results is this look, and it looks only where it knows MIOpen writes.
// docs/gpu-backend-one-application-plan.md, unit 25.
namespace hm::application::amd {

// The directory MIOpen keeps its kernel cache in, for this process's environment.
std::filesystem::path MiopenKernelCache();

// Why MIOpen could not keep its kernels in `directory`, in a few words; nothing where it can. Nothing is
// created and nothing is written: a directory that is not there is one MIOpen makes, so the nearest
// directory above it that is there has to take a new entry. A directory that is there has to take one
// too, and every kernel database in it (`*.ukdb`) has to be one the process may write; the same holds
// for each directory in it that is named as a version is (digits, a dot, digits, a dot, digits).
std::optional<std::string> MiopenCannotKeepKernels(const std::filesystem::path& directory);

// The refusal of a launch that runs a model where MiopenCannotKeepKernels says why for MiopenKernelCache:
// it names the directory, the reason and the variable that names another; and the refusal of one whose
// environment names a directory with a `~` in its name, by the variable and the name. OK where MIOpen can.
absl::Status RequireMiopenKernelCache();

} // namespace hm::application::amd
