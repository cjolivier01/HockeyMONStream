// Which caps the HIP converter has nothing to do for (PassThroughCaps.h), on caps written as text.
//
// What it holds:
// - equal caps say one picture, in whatever order their fields stand, and are read as themselves;
// - caps that leave out `interlace-mode`, `block-linear` or both, where the output names them
//   `progressive` and `false`, say one picture and are read as the output's. The caps the play tracker
//   hands the cropper's converter once the stitcher has said its caps again are a row, as a launch
//   printed them;
// - everything else is a conversion and is read as itself: another size, format, rate, pixel shape or
//   batch, a colorimetry on one side or two different ones, a field the converter does not write on one
//   side alone, either of the two fields with another value or of another type, the output without a
//   field the input names, another memory type or device, caps that name no memory type or no device,
//   and other memory;
// - caps that are no one picture's are none: a list, a range, two structures, an output of two equal
//   structures, any caps, no caps, and nothing at all;
// - neither function takes a reference, neither leaves a copy of the caps behind, and neither makes a call
//   that GLib or GStreamer refuses.
// It needs no device and loads no plugin: GStreamer is started with a registry of the test's own and no
// directory to look for plugins in.
#include <gst/gst.h>

#include <cstdlib>
#include <iostream>
#include <string>

#include "PassThroughCaps.h"

namespace {
int checked = 0;
int failures = 0;

void Expect(bool condition, const std::string& what) {
  ++checked;
  if (!condition) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

// What GLib and GStreamer complain of: a call that one of them refuses, such as one handed no caps, says
// so in a warning or a critical and answers as if nothing were wrong.
int refused = 0;

void OnComplaint(const gchar* domain, GLogLevelFlags level, const gchar* message, gpointer) {
  if (level & (G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_ERROR)) {
    ++refused;
    std::cout << "refused: " << (domain ? domain : "") << ": " << (message ? message : "") << std::endl;
  }
}

// A picture as the converter's output names it, in three parts: what a stage before it names by itself,
// the two fields it may leave out, and where the picture is.
const std::string kPicture =
    "video/x-raw(memory:NVMM), format=(string)RGBA, width=(int)7680, height=(int)4320, "
    "framerate=(fraction)60000/1001, pixel-aspect-ratio=(fraction)1/1, batch-size=(uint)4";
const std::string kProgressive = ", interlace-mode=(string)progressive";
const std::string kLinear = ", block-linear=(boolean)false";
const std::string kWhere = ", nvbuf-memory-type=(string)nvbuf-mem-cuda-device, gpu-id=(int)0";
const std::string kOutput = kPicture + kProgressive + kLinear + kWhere;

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

// `text` with `from` written as `to`. A row that changes nothing would hold nothing.
std::string With(const std::string& text, const std::string& from, const std::string& to) {
  const size_t at = text.find(from);
  Expect(at != std::string::npos, "the row's text has \"" + from + "\" to change");
  if (at == std::string::npos)
    return text;
  return text.substr(0, at) + to + text.substr(at + from.size());
}

enum class Read {
  kEqual, // one picture, read as the input's own caps
  kOwnFields, // one picture, read as the output's
  kConversion, // not one picture, read as the input's own caps
};

void Holds(const std::string& told, const std::string& input_text, const std::string& output_text, Read read) {
  GstCaps* input = gst_caps_from_string(input_text.c_str());
  GstCaps* output = gst_caps_from_string(output_text.c_str());
  Expect(input && output, told + ": both caps are read from their text");
  if (input && output) {
    const int input_references = GST_CAPS_REFCOUNT_VALUE(input);
    const int output_references = GST_CAPS_REFCOUNT_VALUE(output);
    const bool same = dsx_hip_same_picture(input, output);
    Expect(
        same == (read != Read::kConversion),
        told + ": " + (read != Read::kConversion ? "one picture" : "a conversion") + ", and it is taken for " +
            (same ? "one picture" : "a conversion"));
    const GstCaps* as = dsx_hip_read_as(input, output);
    Expect(
        as == (read == Read::kOwnFields ? output : input),
        told + ": the input is read as " + (read == Read::kOwnFields ? "the output's caps" : "its own caps") +
            ", and it is read as " +
            (as == output      ? "the output's"
                 : as == input ? "its own"
                               : "neither"));
    Expect(
        GST_CAPS_REFCOUNT_VALUE(input) == input_references && GST_CAPS_REFCOUNT_VALUE(output) == output_references,
        told + ": neither caps gains or loses a reference");
  }
  gst_clear_caps(&input);
  gst_clear_caps(&output);
}

// The comparison completes a copy of the input's caps. A value that counts its references tells whether
// that copy is let go: a buffer in a field of both caps is held once more by every copy of either.
void LetsItsCopyGo(const std::string& told, const std::string& input_text, const std::string& output_text, bool one) {
  GstCaps* input = gst_caps_from_string(input_text.c_str());
  GstCaps* output = gst_caps_from_string(output_text.c_str());
  GstBuffer* counted = gst_buffer_new_allocate(nullptr, 4, nullptr);
  Expect(input && output && counted, told + ", with a buffer in both caps: the caps are read from their text");
  if (input && output && counted) {
    gst_buffer_memset(counted, 0, 0, 4);
    gst_caps_set_simple(input, "codec_data", GST_TYPE_BUFFER, counted, nullptr);
    gst_caps_set_simple(output, "codec_data", GST_TYPE_BUFFER, counted, nullptr);
    const int references = GST_MINI_OBJECT_REFCOUNT_VALUE(counted);
    Expect(references == 3, told + ", with a buffer in both caps: each caps holds the buffer once");
    Expect(
        dsx_hip_same_picture(input, output) == one,
        told + ", with a buffer in both caps: " + (one ? "one picture" : "a conversion"));
    Expect(
        GST_MINI_OBJECT_REFCOUNT_VALUE(counted) == references,
        told + ": the comparison leaves no copy of the caps behind");
    const GstCaps* as = dsx_hip_read_as(input, output);
    Expect(as == input || as == output, told + ", with a buffer in both caps: read as one of the two");
    Expect(
        GST_MINI_OBJECT_REFCOUNT_VALUE(counted) == references,
        told + ": the reading leaves no copy of the caps behind");
    // That a copy left behind would be seen here.
    GstCaps* copy = gst_caps_copy(input);
    Expect(
        GST_MINI_OBJECT_REFCOUNT_VALUE(counted) == references + 1,
        told + ": a copy of the caps holds the buffer once more");
    gst_caps_unref(copy);
  }
  gst_clear_caps(&input);
  gst_clear_caps(&output);
  if (counted)
    gst_buffer_unref(counted);
}

// GStreamer with nothing of the host's: a registry file of the test's own, which is not there to be read,
// and no directory to look for plugins in, so that it loads no plugin and starts no scanner of plugins.
// Both spellings of each name are set, since GStreamer reads the one that ends in its version first.
void StartGStreamer() {
  const char* scratch = std::getenv("TEST_TMPDIR");
  const std::string registry =
      std::string(scratch ? scratch : g_get_tmp_dir()) + "/pass-through-caps-test-registry.bin";
  for (const char* name : {"GST_REGISTRY_1_0", "GST_REGISTRY"})
    g_setenv(name, registry.c_str(), TRUE);
  for (const char* name :
       {"GST_PLUGIN_SYSTEM_PATH_1_0", "GST_PLUGIN_SYSTEM_PATH", "GST_PLUGIN_PATH_1_0", "GST_PLUGIN_PATH"})
    g_setenv(name, "", TRUE);
  g_setenv("GST_REGISTRY_FORK", "no", TRUE);
  g_setenv("GST_REGISTRY_UPDATE", "no", TRUE);
  gst_init(nullptr, nullptr);
  g_log_set_default_handler(OnComplaint, nullptr);
  GList* plugins = gst_registry_get_plugin_list(gst_registry_get());
  for (GList* plugin = plugins; plugin; plugin = plugin->next) {
    const gchar* file = gst_plugin_get_filename(GST_PLUGIN(plugin->data));
    Expect(file == nullptr, std::string("GStreamer was started with a plugin of the host's: ") + (file ? file : ""));
  }
  gst_plugin_list_free(plugins);
}
} // namespace

int main() {
  StartGStreamer();

  // Equal caps.
  Holds("equal caps", kOutput, kOutput, Read::kEqual);
  Holds("equal caps, their fields in another order", kPicture + kWhere + kLinear + kProgressive, kOutput, Read::kEqual);
  Holds("equal caps that name neither field", kPicture + kWhere, kPicture + kWhere, Read::kEqual);
  Holds(
      "equal caps with a colorimetry",
      kOutput + ", colorimetry=(string)sRGB",
      kOutput + ", colorimetry=(string)sRGB",
      Read::kEqual);

  // Caps that differ only in the two fields the input may leave out.
  Holds("caps without interlace-mode and block-linear", kPicture + kWhere, kOutput, Read::kOwnFields);
  Holds("caps without interlace-mode", kPicture + kLinear + kWhere, kOutput, Read::kOwnFields);
  Holds("caps without block-linear", kPicture + kProgressive + kWhere, kOutput, Read::kOwnFields);
  Holds("the caps the play tracker handed the cropper's converter in a launch", kHanded, kFound, Read::kOwnFields);
  Holds(
      "caps without the two fields, with a colorimetry on both sides",
      kPicture + kWhere + ", colorimetry=(string)sRGB",
      kOutput + ", colorimetry=(string)sRGB",
      Read::kOwnFields);

  // What the picture is.
  const std::string input = kPicture + kWhere;
  Holds("another width", With(input, "width=(int)7680", "width=(int)3840"), kOutput, Read::kConversion);
  Holds("another height", With(input, "height=(int)4320", "height=(int)2160"), kOutput, Read::kConversion);
  Holds("another format", With(input, "format=(string)RGBA", "format=(string)RGB10A2_LE"), kOutput, Read::kConversion);
  Holds(
      "another rate",
      With(input, "framerate=(fraction)60000/1001", "framerate=(fraction)30000/1001"),
      kOutput,
      Read::kConversion);
  Holds(
      "another pixel shape",
      With(input, "pixel-aspect-ratio=(fraction)1/1", "pixel-aspect-ratio=(fraction)4/3"),
      kOutput,
      Read::kConversion);
  Holds("another batch", With(input, "batch-size=(uint)4", "batch-size=(uint)1"), kOutput, Read::kConversion);
  Holds("a colorimetry the output names alone", input, kOutput + ", colorimetry=(string)sRGB", Read::kConversion);
  Holds("a colorimetry the input names alone", input + ", colorimetry=(string)sRGB", kOutput, Read::kConversion);
  Holds(
      "two colorimetries",
      input + ", colorimetry=(string)bt709",
      kOutput + ", colorimetry=(string)sRGB",
      Read::kConversion);
  Holds(
      "a field the converter does not write, on the output alone",
      input,
      kOutput + ", num-surfaces-per-frame=(int)1",
      Read::kConversion);
  Holds(
      "a field the converter does not write, on the input alone",
      input + ", chroma-site=(string)mpeg2",
      kOutput,
      Read::kConversion);
  Holds("equal caps but for a width", With(kOutput, "width=(int)7680", "width=(int)3840"), kOutput, Read::kConversion);

  // The two fields with something else than what their absence means.
  Holds(
      "interlaced video named by the input",
      input + ", interlace-mode=(string)interleaved",
      kOutput,
      Read::kConversion);
  Holds(
      "interlaced video named by the output alone",
      input,
      With(kOutput, "interlace-mode=(string)progressive", "interlace-mode=(string)interleaved"),
      Read::kConversion);
  Holds(
      "a block-linear output asked of an input that names none",
      input,
      With(kOutput, "block-linear=(boolean)false", "block-linear=(boolean)true"),
      Read::kConversion);
  Holds("a block-linear input", input + ", block-linear=(boolean)true", kOutput, Read::kConversion);
  Holds(
      "block-linear of another type",
      input,
      With(kOutput, "block-linear=(boolean)false", "block-linear=(string)false"),
      Read::kConversion);
  Holds(
      "interlace-mode of another type",
      input,
      With(kOutput, "interlace-mode=(string)progressive", "interlace-mode=(int)0"),
      Read::kConversion);
  Holds("an output that names neither field of an input that names both", kOutput, input, Read::kConversion);
  Holds(
      "an output without interlace-mode of an input that names it",
      kOutput,
      kPicture + kLinear + kWhere,
      Read::kConversion);
  Holds(
      "an output without block-linear of an input that names it",
      kOutput,
      kPicture + kProgressive + kWhere,
      Read::kConversion);

  // Where the picture is: the converter writes these two as well, and their absence means nothing.
  Holds("caps that name no memory type", kPicture + ", gpu-id=(int)0", kOutput, Read::kConversion);
  Holds(
      "caps that name no device",
      kPicture + ", nvbuf-memory-type=(string)nvbuf-mem-cuda-device",
      kOutput,
      Read::kConversion);
  Holds("caps that name neither", kPicture, kOutput, Read::kConversion);
  Holds("another device", With(input, "gpu-id=(int)0", "gpu-id=(int)1"), kOutput, Read::kConversion);
  Holds(
      "another memory type",
      With(input, "nvbuf-mem-cuda-device", "nvbuf-mem-cuda-unified"),
      kOutput,
      Read::kConversion);
  Holds("system memory handed in", With(input, "video/x-raw(memory:NVMM)", "video/x-raw"), kOutput, Read::kConversion);
  Holds("system memory asked for", input, With(kOutput, "video/x-raw(memory:NVMM)", "video/x-raw"), Read::kConversion);
  Holds("another kind of data", With(input, "video/x-raw", "video/x-bayer"), kOutput, Read::kConversion);

  // Caps that are no one picture's.
  Holds(
      "a list of formats",
      With(input, "format=(string)RGBA", "format=(string){ RGBA, RGB10A2_LE }"),
      kOutput,
      Read::kConversion);
  Holds("a range of widths", With(input, "width=(int)7680", "width=(int)[ 1, 7680 ]"), kOutput, Read::kConversion);
  Holds(
      "an output that is a range",
      input,
      With(kOutput, "width=(int)7680", "width=(int)[ 1, 7680 ]"),
      Read::kConversion);
  Holds("two structures", input + "; " + kOutput, kOutput, Read::kConversion);
  // Two structures that are each the output's are as much as the one, and are still no one picture's caps.
  Holds("an output of two equal structures", input, kOutput + "; " + kOutput, Read::kConversion);
  {
    GstCaps* twice = gst_caps_from_string((kOutput + "; " + kOutput).c_str());
    Expect(twice && gst_caps_get_size(twice) == 2, "caps written as two equal structures are read as two");
    gst_clear_caps(&twice);
  }
  Holds("any caps handed in", "ANY", kOutput, Read::kConversion);
  Holds("any caps asked for", input, "ANY", Read::kConversion);
  Holds("no caps handed in", "EMPTY", kOutput, Read::kConversion);
  Holds("no caps asked for", input, "EMPTY", Read::kConversion);
  // Two lists that are equal are equal caps, as the element has always read them.
  Holds(
      "equal lists",
      With(kOutput, "format=(string)RGBA", "format=(string){ RGBA, RGB10A2_LE }"),
      With(kOutput, "format=(string)RGBA", "format=(string){ RGBA, RGB10A2_LE }"),
      Read::kEqual);

  // No copy of the caps is left behind: where the two say one picture, where they do not, and where they are
  // equal and none is made.
  LetsItsCopyGo("caps without interlace-mode and block-linear", kPicture + kWhere, kOutput, true);
  LetsItsCopyGo("another width", With(input, "width=(int)7680", "width=(int)3840"), kOutput, false);
  LetsItsCopyGo("equal caps", kOutput, kOutput, true);

  // Nothing at all.
  {
    GstCaps* output = gst_caps_from_string(kOutput.c_str());
    GstCaps* handed = gst_caps_from_string(kHanded);
    Expect(!dsx_hip_same_picture(nullptr, output), "no input is no picture");
    Expect(!dsx_hip_same_picture(handed, nullptr), "no output is no picture");
    Expect(!dsx_hip_same_picture(nullptr, nullptr), "nothing is no picture");
    Expect(dsx_hip_read_as(nullptr, output) == nullptr, "no input is read as none");
    Expect(dsx_hip_read_as(handed, nullptr) == handed, "an input with no output is read as itself");
    gst_caps_unref(output);
    gst_caps_unref(handed);
  }

  Expect(refused == 0, "no call is refused by GLib or GStreamer: " + std::to_string(refused) + " were");
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
