// Maps real shared objects and checks what LoadedAmdLibraries reports. The
// selection and re-execution tests supply loaded paths themselves, so without
// this an empty result from the loader query would go unnoticed.
#include "hstream/src/libs/gpu/AmdRuntime.h"

#include <dlfcn.h>
#include <unistd.h>

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
namespace fs = std::filesystem;

void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}

// Each copy is a distinct file, so the loader maps each one separately.
void* Map(const fs::path& fixture, const fs::path& path) {
  fs::create_directories(path.parent_path());
  fs::copy_file(fixture, path, fs::copy_options::overwrite_existing);
  void* handle = ::dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (!handle) {
    // dlerror() is null when nothing failed, so ask only here.
    const char* reason = ::dlerror();
    throw std::runtime_error("dlopen " + path.string() + " failed: " + (reason ? reason : "unknown"));
  }
  return handle;
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: amd_runtime_loaded_test FIXTURE_LIBRARY\n";
    return 2;
  }
  char directory[] = "/tmp/hstream-amd-runtime-loaded-XXXXXX";
  if (!::mkdtemp(directory)) {
    std::cerr << "Cannot create a temporary directory\n";
    return 1;
  }
  const fs::path root(directory);
  int result = 0;
  try {
    const fs::path fixture = fs::absolute(argv[1]);
    auto loaded = hm::gpu::LoadedAmdLibraries();
    Check(
        loaded.gstva.empty() && loaded.migraphx_api.empty() && loaded.migraphx_core.empty(),
        "This test binary must not link the libraries it looks for");

    // Names that only resemble the libraries are not them.
    void* gpu = Map(fixture, root / "sdk/libmigraphx_gpu.so.2012000");
    void* plugin = Map(fixture, root / "sdk/libgstva.so");
    loaded = hm::gpu::LoadedAmdLibraries();
    Check(
        loaded.gstva.empty() && loaded.migraphx_api.empty() && loaded.migraphx_core.empty(),
        "The GPU module or the VA plugin was mistaken for the library");

    const auto va = root / "first/libgstva-1.0.so.0";
    const auto api = root / "sdk/libmigraphx_c.so.3";
    const auto core = root / "sdk/libmigraphx.so.2012000";
    void* first = Map(fixture, va);
    void* api_handle = Map(fixture, api);
    void* core_handle = Map(fixture, core);
    loaded = hm::gpu::LoadedAmdLibraries();
    Check(loaded.gstva == va, "The mapped VA library was not reported: " + loaded.gstva.string());
    Check(loaded.migraphx_api == api, "The mapped MIGraphX API library was not reported");
    Check(loaded.migraphx_core == core, "The mapped MIGraphX core was not reported");

    // Mapped twice: the first mapping in the loader's list is the one reported.
    void* second = Map(fixture, root / "second/libgstva-1.0.so.0");
    void* second_core = Map(fixture, root / "second/libmigraphx.so.2012000");
    loaded = hm::gpu::LoadedAmdLibraries();
    Check(loaded.gstva == va && loaded.migraphx_core == core, "A later mapping replaced the first");

    // Once the first is gone the remaining one is what is in use.
    ::dlclose(first);
    ::dlclose(core_handle);
    loaded = hm::gpu::LoadedAmdLibraries();
    Check(loaded.gstva == root / "second/libgstva-1.0.so.0", "The remaining VA mapping was not reported");
    Check(loaded.migraphx_core == root / "second/libmigraphx.so.2012000", "The remaining core was not reported");
    ::dlclose(second);
    ::dlclose(second_core);

    // A preload can map the core through its unversioned name.
    const auto unversioned = root / "preload/libmigraphx.so";
    void* preload = Map(fixture, unversioned);
    loaded = hm::gpu::LoadedAmdLibraries();
    Check(loaded.migraphx_core == unversioned, "A core mapped through its unversioned name was not reported");
    Check(loaded.gstva.empty(), "An unloaded library is still reported");
    ::dlclose(preload);
    ::dlclose(api_handle);
    ::dlclose(gpu);
    ::dlclose(plugin);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    result = 1;
  }
  std::error_code ignored;
  fs::remove_all(root, ignored);
  return result;
}
