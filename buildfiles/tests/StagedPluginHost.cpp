// Run from a private staging directory, linked only against GStreamer.
// The portable plugin must bring its own batch metadata dependency into a
// fresh process and register its type there on first load.
#include <gst/gst.h>
#include <link.h>
#include <sys/stat.h>

#include <cstdio>
#include <cstring>

namespace {
struct Libraries {
  const char* staged_path;
  unsigned count{};
  unsigned sdk_count{};
  bool from_stage{};
};

bool is_library(const char* name, const char* soname) {
  const size_t len = std::strlen(soname);
  return std::strncmp(name, soname, len) == 0 && (name[len] == '\0' || name[len] == '.');
}

int inspect(dl_phdr_info* info, size_t, void* data) {
  auto& loaded = *static_cast<Libraries*>(data);
  const char* path = info->dlpi_name;
  const char* slash = std::strrchr(path, '/');
  const char* name = slash ? slash + 1 : path;
  if (is_library(name, "libnvdsgst_meta.so") || is_library(name, "libnvds_meta.so"))
    ++loaded.sdk_count;
  if (std::strncmp(name, "libhstream_dsbase_", sizeof("libhstream_dsbase_") - 1) != 0)
    return 0;
  ++loaded.count;
  struct stat mapped{}, staged{};
  if (loaded.staged_path && stat(path, &mapped) == 0 && stat(loaded.staged_path, &staged) == 0)
    loaded.from_stage = mapped.st_dev == staged.st_dev && mapped.st_ino == staged.st_ino;
  return 0;
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 2 && argc != 3)
    return 1;
  gst_init(nullptr, nullptr);
  Libraries before{};
  dl_iterate_phdr(inspect, &before);
  if (before.count || before.sdk_count || g_type_from_name("NvDsMetaAPI")) {
    std::fprintf(stderr, "batch library or metadata type present before loading plugin\n");
    return 1;
  }
  GError* error = nullptr;
  GstPlugin* plugin = gst_plugin_load_file(argv[1], &error);
  if (!plugin) {
    std::fprintf(stderr, "loading %s failed: %s\n", argv[1], error ? error->message : "unknown");
    g_clear_error(&error);
    return 1;
  }
  Libraries after{argc == 3 ? argv[2] : nullptr};
  dl_iterate_phdr(inspect, &after);
  const bool ok = g_type_from_name("NvDsMetaAPI") &&
      (after.staged_path ? after.count == 1 && after.from_stage && after.sdk_count == 0 :
                           after.count == 0 && after.sdk_count > 0);
  if (!ok)
    std::fprintf(stderr, "expected metadata registration from the staged backend, saw %u ROCm and %u SDK libraries\n",
                 after.count, after.sdk_count);
  gst_object_unref(plugin);
  return ok ? 0 : 1;
}
