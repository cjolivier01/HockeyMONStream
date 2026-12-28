// What the one application says of itself and of its device for AMD (BackendIdentity.h). Its version and
// the words of its option table are answered; the device is not asked yet.
// docs/gpu-backend-one-application-plan.md, unit 22.
#include "src/apps/hstream-cli/BackendIdentity.h"

#include <gst/gst.h>

#include "deepstream_app_version.h"
#include "nvds_version.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"

void hm::application::PrintVersion(bool with_dependencies) {
  // The application's version is the one NVIDIA's build prints; the batch layer under it is the published
  // sources of that release, compiled here, and no SDK.
  g_print("deepstream-app version %d.%d.%d\n", NVDS_APP_VERSION_MAJOR, NVDS_APP_VERSION_MINOR, NVDS_APP_VERSION_MICRO);
  g_print(
      "AMD backend: the batch layer of DeepStream %d.%d.%d, built from its published sources\n",
      NVDS_VERSION_MAJOR,
      NVDS_VERSION_MINOR,
      NVDS_VERSION_MICRO);
  if (with_dependencies) {
    guint major = 0, minor = 0, micro = 0, nano = 0;
    gst_version(&major, &minor, &micro, &nano);
    g_print("GStreamer %u.%u.%u\n", major, minor, micro);
  }
}

const char* hm::application::OptionsSummary() {
  return "— the one application, built for AMD";
}

int hm::application::PrintInferenceRuntime() {
  amd::SayUnsupported("hm::application::PrintInferenceRuntime", "reporting its inference runtime and device");
  return amd::kRefusedLaunch;
}

absl::StatusOr<std::string> hm::application::DeviceName(unsigned) {
  return amd::Unsupported("hm::application::DeviceName", "naming a device");
}

std::string hm::application::EnginePath(std::string path, const std::string& device_name) {
  for (std::string::size_type at = path.find("{gpu}"); at != std::string::npos;
       at = path.find("{gpu}", at + device_name.size()))
    path.replace(at, 5, device_name);
  return path;
}

bool hm::application::DeviceIsIntegrated() {
  amd::SayUnsupported("hm::application::DeviceIsIntegrated", "asking whether its device is an integrated one");
  return false;
}
