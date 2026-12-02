#include <dlfcn.h>
#include <gst/gst.h>
#include <gstnvdsmeta.h>

#include <cstdio>

int main(int argc, char** argv) {
  if (argc != 2)
    return 1;
  gst_init(nullptr, nullptr);
  const GType host_type = NVDS_META_API_TYPE;
  GError* error = nullptr;
  GstPlugin* plugin = gst_plugin_load_file(argv[1], &error);
  if (!plugin) {
    std::fprintf(stderr, "plugin load failed: %s\n", error ? error->message : "unknown error");
    g_clear_error(&error);
    return 1;
  }
  void* library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
  auto meta_type = library ? reinterpret_cast<GType (*)()>(dlsym(library, "hstream_fixture_meta_type")) : nullptr;
  const bool same_registry = host_type != 0 && meta_type && meta_type() == host_type;
  if (!same_registry)
    std::fprintf(stderr, "plugin and host do not share the metadata registry\n");
  if (library)
    dlclose(library);
  gst_object_unref(plugin);
  return same_registry ? 0 : 1;
}
