#include "hstream/src/libs/program/AmdGraphPlugins.h"

#include <gst/gst.h>

#include <filesystem>

#include "absl/cleanup/cleanup.h"
#include "absl/status/statusor.h"

namespace hm::program {
namespace {
namespace fs = std::filesystem;
absl::Status LoadPlugin(const fs::path& file, std::initializer_list<const char*> factories) {
  GError* error{};
  auto* plugin = gst_plugin_load_file(file.c_str(), &error);
  auto cleanup = absl::MakeCleanup([&] {
    if (plugin)
      gst_object_unref(plugin);
    g_clear_error(&error);
  });
  if (!plugin)
    return absl::FailedPreconditionError(
        "Cannot load " + file.string() + ": " + (error ? error->message : "missing plugin"));
  const char* filename = gst_plugin_get_filename(plugin);
  std::error_code ec;
  if (!filename || !fs::equivalent(file, filename, ec))
    return absl::FailedPreconditionError("Unexpected Program plugin file for " + file.string());
  for (auto name : factories) {
    auto* factory = gst_element_factory_find(name);
    auto* owner = factory ? gst_plugin_feature_get_plugin(GST_PLUGIN_FEATURE(factory)) : nullptr;
    const bool matches = owner == plugin;
    if (owner)
      gst_object_unref(owner);
    if (factory)
      gst_object_unref(factory);
    if (!matches)
      return absl::FailedPreconditionError(file.string() + " does not own the active " + name + " factory");
  }
  return absl::OkStatus();
}
// The plugins this executable was built with. Bazel makes an executable a
// runfiles tree of its own only when it is itself asked for; a test that takes
// the executable as data finds the same files in the output tree beside it.
absl::StatusOr<fs::path> PluginDirectory() {
  std::error_code ec;
  const auto executable = fs::canonical("/proc/self/exe", ec);
  if (ec)
    return absl::FailedPreconditionError("Cannot resolve the running executable: " + ec.message());
  const fs::path runfiles(executable.string() + ".runfiles/_main/src/gst-plugins");
  std::error_code missing;
  if (fs::is_directory(runfiles, missing))
    return runfiles;
  // Only where the executable still sits in its output tree, at
  // <output tree>/src/apps/hstream-cli. A copy elsewhere has no plugins beside it.
  const auto package = executable.parent_path();
  const auto sources = package.parent_path().parent_path();
  if (package.filename() != "hstream-cli" || package.parent_path().filename() != "apps" || sources.filename() != "src")
    return absl::FailedPreconditionError("Cannot find the Program plugins built with " + executable.string());
  return sources / "gst-plugins";
}
} // namespace

absl::Status LoadAmdGraphPlugins() {
  const auto directory = PluginDirectory();
  if (!directory.ok())
    return directory.status();
  const auto converter =
      LoadPlugin(*directory / "gst-dsxvideoconvert/hip/libgstdsxvideoconvert.so", {"dsxvideoconvert"});
  if (!converter.ok())
    return converter;
  return LoadPlugin(
      *directory / "gst-videoprep/libgsthstreamvideoprep.so", {"hmstitcher", "vpplaytracker", "playcropper"});
}
} // namespace hm::program
