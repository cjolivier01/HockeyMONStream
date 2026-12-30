// What the HIP converter's `set_caps` makes of two caps, asked of the built plugin without a device.
//
// A converter that is started needs its device, so `pass_through_test` needs a Radeon. This test never
// starts one. It asks the element's class for `set_caps` directly, on a converter with
// `contiguous-buffers` set: the HIP backend refuses that setting when it is configured, before it starts
// its device, so every answer here is no, and no call reaches the device. What the test reads is what the
// element had decided by then: whether it passes the picture through, and which refusal it logged. The
// validation's words say that the caps were taken for a conversion and validated; the backend's words
// say that nothing stood before the backend, validated or not asked.
//
// What it holds:
// - equal caps, and caps that leave out `interlace-mode`, `block-linear` or both, are taken to pass
//   through with nothing validated, with a colorimetry and a pool bound or without: the two caps of the
//   cropper's converter in a launch whose stitcher sized its canvas while it played are a row;
// - another size, caps that name no memory type or no device, and caps without the two fields with
//   pass-through disabled, a crop, a flip or a block-linear output asked for are taken for a conversion
//   and validated: refused for the colorimetry, or for the bound;
// - a conversion that has its colorimetry and its bound passes the validation and reaches the backend;
// - a VA picture's caps go to the decode mode, which answers for them in its own words, and not to the
//   packed picture's `set_caps`;
// - the test ends with no device file open.
// It loads no plugin but the converter's: GStreamer is started with a registry of the test's own and no
// directory to look for plugins in.
#include <gst/base/gstbasetransform.h>
#include <gst/gst.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <string>
#include <vector>

namespace {
constexpr char kColour[] = "HIP resampling requires explicit full-range RGB colorimetry";
constexpr char kBound[] = "HIP resampling requires configured output-buffers and pitch-linear device memory";
// What the backend says of `contiguous-buffers`, before it starts its device.
constexpr char kBackend[] = "unsupported HIP resampling, flip, memory or compute options";
// What the decode mode says of a VA picture whose caps name no colorimetry, before it asks for a device.
constexpr char kDecode[] = "VA conversion needs explicit YUV colorimetry";

int checked = 0;
int failures = 0;

void Expect(bool condition, const std::string& what) {
  ++checked;
  if (!condition) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

// What GStreamer logs as an error: the converter says why it refuses caps there and nowhere else.
std::mutex logged_mutex;
std::vector<std::string> logged;

void OnLog(
    GstDebugCategory*,
    GstDebugLevel level,
    const gchar*,
    const gchar*,
    gint,
    GObject*,
    GstDebugMessage* message,
    gpointer) {
  if (level != GST_LEVEL_ERROR)
    return;
  std::lock_guard lock(logged_mutex);
  logged.emplace_back(gst_debug_message_get(message));
}

std::string TakeLogged() {
  std::lock_guard lock(logged_mutex);
  std::string all;
  for (const auto& line : logged)
    all += line + "\n";
  logged.clear();
  return all;
}

bool Has(const std::string& text, const char* words) {
  return text.find(words) != std::string::npos;
}

// A picture as the converter's output names it, in three parts: what a stage before it names by itself,
// the two fields it may leave out, and where the picture is.
const std::string kPicture =
    "video/x-raw(memory:NVMM), format=(string)RGBA, width=(int)64, height=(int)48, "
    "framerate=(fraction)30/1, pixel-aspect-ratio=(fraction)1/1, batch-size=(uint)1";
const std::string kProgressive = ", interlace-mode=(string)progressive";
const std::string kLinear = ", block-linear=(boolean)false";
const std::string kMemory = ", nvbuf-memory-type=(string)nvbuf-mem-cuda-device";
const std::string kDevice = ", gpu-id=(int)0";
const std::string kOutput = kPicture + kProgressive + kLinear + kMemory + kDevice;
const std::string kSmaller =
    "video/x-raw(memory:NVMM), format=(string)RGBA, width=(int)32, height=(int)24, "
    "framerate=(fraction)30/1, pixel-aspect-ratio=(fraction)1/1, batch-size=(uint)1" +
    kProgressive + kLinear + kMemory + kDevice;

// The two caps of the cropper's converter in a launch whose stitcher sized its canvas while it played,
// as GStreamer printed them when the converter refused them.
const char kHanded[] =
    "video/x-raw(memory:NVMM), format=(string)RGBA, batch-size=(uint)4, pixel-aspect-ratio=(fraction)1/1, "
    "framerate=(fraction)60000/1001, width=(int)7680, height=(int)4320, "
    "nvbuf-memory-type=(string)nvbuf-mem-cuda-device, gpu-id=(int)0";
const char kFound[] =
    "video/x-raw(memory:NVMM), format=(string)RGBA, width=(int)7680, height=(int)4320, "
    "framerate=(fraction)60000/1001, interlace-mode=(string)progressive, pixel-aspect-ratio=(fraction)1/1, "
    "batch-size=(uint)4, block-linear=(boolean)false, nvbuf-memory-type=(string)nvbuf-mem-cuda-device, "
    "gpu-id=(int)0";

struct Asked {
  const char* told;
  std::string input;
  std::string output;
  // A setting besides `contiguous-buffers`, or null.
  const char* property;
  const char* value;
  guint bound;
  // Whether the element is to take the caps to pass through, and the words it is to log.
  bool passes;
  const char* words;
};

void Ask(const Asked& how) {
  const std::string say = std::string(how.told) + ": ";
  GstElement* converter = gst_element_factory_make("dsxvideoconvert", nullptr);
  Expect(converter != nullptr, say + "the converter is made");
  if (!converter)
    return;
  gst_object_ref_sink(converter);
  g_object_set(converter, "contiguous-buffers", TRUE, nullptr);
  if (how.bound)
    g_object_set(converter, "output-buffers", how.bound, nullptr);
  if (how.property)
    gst_util_set_object_arg(G_OBJECT(converter), how.property, how.value);
  GstCaps* input = gst_caps_from_string(how.input.c_str());
  GstCaps* output = gst_caps_from_string(how.output.c_str());
  Expect(input && output, say + "both caps are read from their text");
  GstBaseTransformClass* its = GST_BASE_TRANSFORM_GET_CLASS(converter);
  if (input && output && its->set_caps) {
    TakeLogged();
    const gboolean taken = its->set_caps(GST_BASE_TRANSFORM(converter), input, output);
    const std::string errors = TakeLogged();
    Expect(!taken, say + "the answer is no: the backend refuses its setting, or the caps are refused before it");
    Expect(
        gst_base_transform_is_passthrough(GST_BASE_TRANSFORM(converter)) == how.passes,
        say + (how.passes ? "the caps are taken to pass through" : "the caps are taken for a conversion"));
    Expect(Has(errors, how.words), say + "the refusal is \"" + how.words + "\": " + errors);
    for (const char* other : {kColour, kBound, kBackend, kDecode}) {
      if (std::string(other) != how.words)
        Expect(!Has(errors, other), say + "and not \"" + other + "\": " + errors);
    }
  }
  gst_clear_caps(&input);
  gst_clear_caps(&output);
  gst_object_unref(converter);
}

// GStreamer with nothing of the host's: a registry file of the test's own, which is not there to be read,
// and no directory to look for plugins in, so that it loads no plugin and starts no scanner of plugins.
// Both spellings of each name are set, since GStreamer reads the one that ends in its version first.
void StartGStreamer(int* argc, char*** argv) {
  const char* scratch = std::getenv("TEST_TMPDIR");
  const std::string registry =
      std::string(scratch ? scratch : g_get_tmp_dir()) + "/pass-through-set-caps-test-registry.bin";
  for (const char* name : {"GST_REGISTRY_1_0", "GST_REGISTRY"})
    g_setenv(name, registry.c_str(), TRUE);
  for (const char* name :
       {"GST_PLUGIN_SYSTEM_PATH_1_0", "GST_PLUGIN_SYSTEM_PATH", "GST_PLUGIN_PATH_1_0", "GST_PLUGIN_PATH"})
    g_setenv(name, "", TRUE);
  g_setenv("GST_REGISTRY_FORK", "no", TRUE);
  g_setenv("GST_REGISTRY_UPDATE", "no", TRUE);
  gst_init(argc, argv);
}

// The device files this process holds open: a GPU's, by the names the kernel gives them.
std::string OpenDevices() {
  std::string found;
  std::error_code error;
  for (const auto& entry : std::filesystem::directory_iterator("/proc/self/fd", error)) {
    const std::string target = std::filesystem::read_symlink(entry.path(), error).string();
    if (target.rfind("/dev/dri/", 0) == 0 || target == "/dev/kfd" || target.rfind("/dev/nvidia", 0) == 0)
      found += target + " ";
  }
  return found;
}
} // namespace

int main(int argc, char** argv) {
  StartGStreamer(&argc, &argv);
  if (argc != 2) {
    std::cout << "usage: " << argv[0] << " libgstdsxvideoconvert.so" << std::endl;
    return 2;
  }
  GError* error = nullptr;
  GstPlugin* plugin = gst_plugin_load_file(argv[1], &error);
  if (!plugin) {
    std::cout << "FAILED: " << (error ? error->message : "the plugin does not load") << std::endl;
    return 1;
  }
  gst_debug_set_default_threshold(GST_LEVEL_ERROR);
  gst_debug_add_log_function(OnLog, nullptr, nullptr);

  const std::string where = kMemory + kDevice;
  const std::string srgb = ", colorimetry=(string)sRGB";
  const Asked asked[] = {
      // One picture: nothing is validated, and the backend is what answers.
      {"equal caps", kOutput, kOutput, nullptr, nullptr, 0, true, kBackend},
      {"equal caps with a colorimetry and a bound",
       kOutput + srgb,
       kOutput + srgb,
       nullptr,
       nullptr,
       2,
       true,
       kBackend},
      {"caps without interlace-mode and block-linear", kPicture + where, kOutput, nullptr, nullptr, 0, true, kBackend},
      {"caps without interlace-mode", kPicture + kLinear + where, kOutput, nullptr, nullptr, 0, true, kBackend},
      {"caps without block-linear", kPicture + kProgressive + where, kOutput, nullptr, nullptr, 0, true, kBackend},
      {"the caps the play tracker handed the cropper's converter in a launch",
       kHanded,
       kFound,
       nullptr,
       nullptr,
       0,
       true,
       kBackend},
      {"caps without the two fields, with a colorimetry and a bound",
       kPicture + where + srgb,
       kOutput + srgb,
       nullptr,
       nullptr,
       2,
       true,
       kBackend},
      // A conversion: validated, and refused for what it lacks.
      {"another size, no colorimetry", kOutput, kSmaller, nullptr, nullptr, 2, false, kColour},
      {"another size without the two fields, no colorimetry",
       kPicture + where,
       kSmaller,
       nullptr,
       nullptr,
       2,
       false,
       kColour},
      {"another size, a colorimetry, no bound", kOutput + srgb, kSmaller + srgb, nullptr, nullptr, 0, false, kBound},
      {"caps that name no memory type",
       kPicture + kProgressive + kLinear + kDevice,
       kOutput,
       nullptr,
       nullptr,
       2,
       false,
       kColour},
      {"caps that name no device",
       kPicture + kProgressive + kLinear + kMemory,
       kOutput,
       nullptr,
       nullptr,
       2,
       false,
       kColour},
      {"caps that name neither, nor the two fields", kPicture, kOutput, nullptr, nullptr, 2, false, kColour},
      {"equal caps, pass-through disabled", kOutput, kOutput, "disable-passthrough", "true", 2, false, kColour},
      {"caps without the two fields, pass-through disabled",
       kPicture + where,
       kOutput,
       "disable-passthrough",
       "true",
       2,
       false,
       kColour},
      {"caps without the two fields with a crop of the source",
       kPicture + where,
       kOutput,
       "src-crop",
       "0:0:32:24",
       2,
       false,
       kColour},
      {"caps without the two fields with a crop of the destination",
       kPicture + where,
       kOutput,
       "dest-crop",
       "0:0:32:24",
       2,
       false,
       kColour},
      {"caps without the two fields with a flip", kPicture + where, kOutput, "flip-method", "2", 2, false, kColour},
      {"caps without the two fields, a crop, a colorimetry, no bound",
       kPicture + where + srgb,
       kOutput + srgb,
       "src-crop",
       "0:0:32:24",
       0,
       false,
       kBound},
      {"caps without the two fields where a block-linear output is asked, no colorimetry",
       kPicture + where,
       kPicture + kProgressive + ", block-linear=(boolean)true" + where,
       "bl-output",
       "true",
       2,
       false,
       kColour},
      {"caps without the two fields where a block-linear output is asked, a colorimetry and a bound",
       kPicture + where + srgb,
       kPicture + kProgressive + ", block-linear=(boolean)true" + where + srgb,
       "bl-output",
       "true",
       2,
       false,
       kBound},
      // A conversion that lacks nothing passes the validation: the backend is what answers.
      {"another size, a colorimetry and a bound",
       kOutput + srgb,
       kSmaller + srgb,
       nullptr,
       nullptr,
       2,
       false,
       kBackend},
      {"caps without the two fields, a crop, a colorimetry and a bound",
       kPicture + where + srgb,
       kOutput + srgb,
       "src-crop",
       "0:0:32:24",
       2,
       false,
       kBackend},
      // A VA picture is the decode mode's, whose reader of the caps refuses these before any device is asked.
      {"a VA picture's caps with no colorimetry",
       "video/x-raw(memory:DMABuf), format=(string)DMA_DRM, drm-format=(string)NV12, width=(int)64, height=(int)48, "
       "framerate=(fraction)30/1, interlace-mode=(string)progressive",
       kOutput,
       nullptr,
       nullptr,
       2,
       false,
       kDecode},
  };
  for (const Asked& how : asked)
    Ask(how);

  const std::string devices = OpenDevices();
  Expect(devices.empty(), "no device file is open when the test ends: " + devices);
  gst_object_unref(plugin);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
