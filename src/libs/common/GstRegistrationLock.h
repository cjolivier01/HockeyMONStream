#pragma once

#include <gst/gst.h>

namespace hm {
// An executable and a loaded plugin have separate local statics but share
// GStreamer's registry. Hold this lock across a registration's lookup and install.
class GstRegistrationLock {
 public:
  explicit GstRegistrationLock(const char* name) : mutex_(GetMutex(name)) {
    g_rec_mutex_lock(mutex_);
  }
  ~GstRegistrationLock() {
    g_rec_mutex_unlock(mutex_);
  }
  GstRegistrationLock(const GstRegistrationLock&) = delete;
  GstRegistrationLock& operator=(const GstRegistrationLock&) = delete;

 private:
  static GRecMutex* GetMutex(const char* name) {
    auto* registry = G_OBJECT(gst_registry_get());
    const auto key = g_quark_from_string(name);
    if (auto* mutex = static_cast<GRecMutex*>(g_object_get_qdata(registry, key)))
      return mutex;
    auto* candidate = g_new0(GRecMutex, 1);
    g_rec_mutex_init(candidate);
    // Keep this process-lifetime mutex with the registry. A plugin may unload,
    // so the registry must not hold a destroy callback into its code.
    if (g_object_replace_qdata(registry, key, nullptr, candidate, nullptr, nullptr))
      return candidate;
    g_rec_mutex_clear(candidate);
    g_free(candidate);
    return static_cast<GRecMutex*>(g_object_get_qdata(registry, key));
  }

  GRecMutex* mutex_;
};
} // namespace hm
