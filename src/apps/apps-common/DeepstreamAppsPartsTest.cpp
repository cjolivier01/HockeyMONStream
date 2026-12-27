// The application's model, parsers and shared bins on either backend, with
// nothing of NVIDIA's sides in the program: every header of the model and the
// four headers of NVIDIA's libraries that a ROCm build can name compile, the
// two parsers fill the same struct, and a parsed group reaches a real element
// through the shared helpers.
#include "hstream/src/apps/apps-common/DetectorPreprocessingCheck.h"
#include "hstream/src/apps/apps-common/EncoderDimensions.h"
#include "hstream/src/apps/apps-common/HStreamLosslessMux.h"
#include "hstream/src/apps/apps-common/HmGpuPreview.h"
#include "hstream/src/apps/apps-common/HmStitcherRotation.h"
#include "hstream/src/apps/apps-common/PlayerAnalyticsRouting.h"
#include "hstream/src/apps/apps-common/ProgramTrackColors.h"
#include "hstream/src/apps/apps-common/deepstream_app_version.h"
#include "hstream/src/apps/apps-common/deepstream_audio_classifier.h"
#include "hstream/src/apps/apps-common/deepstream_c2d_msg.h"
#include "hstream/src/apps/apps-common/deepstream_c2d_msg_util.h"
#include "hstream/src/apps/apps-common/deepstream_common.h"
#include "hstream/src/apps/apps-common/deepstream_config.h"
#include "hstream/src/apps/apps-common/deepstream_config_file_parser.h"
#include "hstream/src/apps/apps-common/deepstream_config_yaml.h"
#include "hstream/src/apps/apps-common/deepstream_dewarper.h"
#include "hstream/src/apps/apps-common/deepstream_dsanalytics.h"
#include "hstream/src/apps/apps-common/deepstream_dsexample.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "hstream/src/apps/apps-common/deepstream_gie.h"
#include "hstream/src/apps/apps-common/deepstream_image_save.h"
#include "hstream/src/apps/apps-common/deepstream_osd.h"
#include "hstream/src/apps/apps-common/deepstream_perf.h"
#include "hstream/src/apps/apps-common/deepstream_preprocess.h"
#include "hstream/src/apps/apps-common/deepstream_primary_gie.h"
#include "hstream/src/apps/apps-common/deepstream_secondary_gie.h"
#include "hstream/src/apps/apps-common/deepstream_secondary_preprocess.h"
#include "hstream/src/apps/apps-common/deepstream_segvisual.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "hstream/src/apps/apps-common/deepstream_streammux.h"
#include "hstream/src/apps/apps-common/deepstream_tiled_display.h"
#include "hstream/src/apps/apps-common/deepstream_tracker.h"
#include "hstream/src/apps/apps-common/gst_plugin_properties.h"
#include "hstream/src/libs/program/VideoConverter.h"
#include "src/apps/apps-common/FactoryTable.h"
#include "src/apps/int8-calib-builder/Bf16Engine.h"

#include <gst/gst.h>
#include <yaml-cpp/yaml.h>

#include <cstring>
#include <iostream>
#include <string>

namespace {

int failures = 0;

void Check(bool value, const char* what) {
  if (!value) {
    std::cerr << "FAILED: " << what << '\n';
    ++failures;
  }
}

// How often the shared bins asked this program's side of the factory table, below.
int default_converter_asked = 0;

struct Mux {
  NvDsStreammuxConfig yaml{};
  NvDsStreammuxConfig key_file{};
};

// One stream mux group, as YAML and as a key file. The key file's name for
// the system timestamp is its own.
bool ParseBoth(Mux* mux) {
  const YAML::Node root = YAML::Load(
      "streammux:\n"
      "  batch-size: 2\n"
      "  width: 7680\n"
      "  height: 4320\n"
      "  live-source: 0\n"
      "  batched-push-timeout: 40000\n"
      "  sync-inputs: 1\n"
      "  max-latency: 250000000\n"
      "  attach-sys-ts: 0\n"
      "  frame-num-reset-on-eos: 1\n"
      "  drop-pipeline-eos: 1\n");
  if (!parse_streammux_yaml(&mux->yaml, root, "."))
    return false;
  GKeyFile* file = g_key_file_new();
  const char text[] =
      "[streammux]\n"
      "batch-size=2\n"
      "width=7680\n"
      "height=4320\n"
      "live-source=0\n"
      "batched-push-timeout=40000\n"
      "sync-inputs=1\n"
      "max-latency=250000000\n"
      "attach-sys-ts-as-ntp=0\n"
      "frame-num-reset-on-eos=1\n"
      "drop-pipeline-eos=1\n";
  const bool loaded = g_key_file_load_from_data(file, text, std::strlen(text), G_KEY_FILE_NONE, nullptr);
  const bool parsed = loaded && parse_streammux(&mux->key_file, file, ".");
  g_key_file_unref(file);
  return parsed;
}

void TestParsersAgree(const Mux& mux) {
  const NvDsStreammuxConfig& a = mux.yaml;
  const NvDsStreammuxConfig& b = mux.key_file;
  Check(a.batch_size == 2 && b.batch_size == 2, "batch-size");
  Check(a.pipeline_width == 7680 && b.pipeline_width == 7680, "width");
  Check(a.pipeline_height == 4320 && b.pipeline_height == 4320, "height");
  Check(!a.live_source && !b.live_source, "live-source");
  Check(a.batched_push_timeout == 40000 && b.batched_push_timeout == 40000, "batched-push-timeout");
  Check(a.sync_inputs && b.sync_inputs, "sync-inputs");
  Check(a.max_latency == 250000000u && b.max_latency == 250000000u, "max-latency");
  Check(!a.attach_sys_ts_as_ntp && !b.attach_sys_ts_as_ntp, "attach-sys-ts");
  Check(a.frame_num_reset_on_eos && b.frame_num_reset_on_eos, "frame-num-reset-on-eos");
  Check(a.no_pipeline_eos && b.no_pipeline_eos, "drop-pipeline-eos");
  Check(a.is_parsed && b.is_parsed, "is_parsed");

  NvDsStreammuxConfig refused{};
  Check(
      !parse_streammux_yaml(&refused, YAML::Load("streammux:\n  batch-size: 2\n  no-such-key: 1\n"), "."),
      "the YAML parser took a key the stream mux group does not have");
}

// The shared helper gives the parsed group to the mux both backends build.
void TestParsedGroupReachesTheMux(NvDsStreammuxConfig* config) {
  Check(register_hstream_lossless_nvstreammux(), "the lossless mux did not register");
  GstElement* mux = gst_element_factory_make("hstreamlosslessmux", nullptr);
  Check(mux != nullptr, "no hstreamlosslessmux");
  if (!mux)
    return;
  gst_object_ref_sink(mux);
  config->frame_duration = 0;
  Check(set_streammux_properties(config, mux), "set_streammux_properties");
  guint batch_size = 0;
  gboolean sync_inputs = FALSE;
  guint64 max_latency = 0;
  gboolean attach_sys_ts = TRUE;
  gboolean reset_on_eos = FALSE;
  gboolean drop_eos = FALSE;
  g_object_get(
      mux,
      "batch-size",
      &batch_size,
      "sync-inputs",
      &sync_inputs,
      "max-latency",
      &max_latency,
      "attach-sys-ts",
      &attach_sys_ts,
      "frame-num-reset-on-eos",
      &reset_on_eos,
      "drop-pipeline-eos",
      &drop_eos,
      nullptr);
  Check(batch_size == 2, "the mux's batch-size");
  Check(sync_inputs, "the mux's sync-inputs");
  Check(max_latency == 250000000u, "the mux's max-latency");
  Check(!attach_sys_ts, "the mux's attach-sys-ts");
  Check(reset_on_eos, "the mux's frame-num-reset-on-eos");
  Check(drop_eos, "the mux's drop-pipeline-eos");
  gst_object_unref(mux);
}

void TestTeeHelper() {
  GstElement* tee = gst_element_factory_make("tee", nullptr);
  GstElement* sink = gst_element_factory_make("fakesink", nullptr);
  Check(tee && sink, "no tee or fakesink");
  if (tee && sink) {
    gst_object_ref_sink(tee);
    gst_object_ref_sink(sink);
    Check(link_element_to_tee_src_pad(tee, sink), "link_element_to_tee_src_pad");
    GstPad* pad = gst_element_get_static_pad(sink, "sink");
    Check(pad && gst_pad_is_linked(pad), "the sink is not linked to the tee");
    if (pad)
      gst_object_unref(pad);
    Check(!link_element_to_tee_src_pad(tee, sink), "a linked sink was linked a second time");
  }
  if (tee)
    gst_object_unref(tee);
  if (sink)
    gst_object_unref(sink);
}

// The shared bins name no default converter of their own. Until a choice is
// made they report what the factory table's side says, asked each time; a
// choice is kept and the table is not asked again; a name no backend has is
// refused.
// A name as text. A converter's name that is nothing is a failed check and not
// a null pointer handed to a comparison.
std::string Name(const char* name) {
  return name ? name : "(no name)";
}

void TestConverterName() {
  using namespace hm::deepstream;
  const int asked = default_converter_asked;
  Check(
      Name(default_video_converter_element_name()) == kDsxVideoConvertElement,
      "the default converter is not the factory table's");
  Check(default_converter_asked == asked + 1, "the default converter was not asked of the factory table");
  const std::string before = Name(video_converter_element_name());
  Check(before == kDsxVideoConvertElement, "the converter before a choice is not the factory table's default");
  Check(default_converter_asked == asked + 2, "the converter before a choice was not asked of the factory table");
  Check(!set_video_converter_element_name("no-such-converter"), "an unknown converter was taken");
  Check(before == Name(video_converter_element_name()), "a refused name changed the converter");
  Check(default_converter_asked == asked + 3, "a refused name ended the asking");
  Check(set_video_converter_element_name(kNvVideoConvertElement), "nvvideoconvert was refused");
  Check(Name(video_converter_element_name()) == kNvVideoConvertElement, "the chosen converter");
  Check(default_converter_asked == asked + 3, "a chosen converter was asked of the factory table");
  Check(set_video_converter_element_name(kDsxVideoConvertElement), "dsxvideoconvert was refused");
  Check(Name(video_converter_element_name()) == kDsxVideoConvertElement, "the converter chosen second");
  Check(default_converter_asked == asked + 3, "the second choice was asked of the factory table");
}

void TestTrackColors() {
  using hm::gst::ProgramTrackColorProducer;
  Check(
      hm::gst::ResolveProgramTrackColorProducer(nullptr, true, true) == ProgramTrackColorProducer::kNone,
      "a producer without a cropper");
  Check(
      hm::gst::AddAnalyticsColorDemand(ProgramTrackColorProducer::kNone, 1, false, true) ==
          ProgramTrackColorProducer::kNativeTracker,
      "analytics colour demand");
  Check(hm::gst::HmStitcherRotationSetting(2.5f) == "2.5", "the stitcher's rotation as text");
  Check(hm::gst::HmStitcherRotationGiven(12.345678) == 12.3457, "the stitcher's rotation at six digits");
}

} // namespace

// This test's own entry of the factory table, and nobody's default. The
// application's is NVIDIA's, in DeepStreamFactoryTable.cpp, and the table has
// no other. This program links the shared bins with nothing of NVIDIA's sides,
// so it has to answer what they ask, the converter of a launch without a
// choice: without this definition it does not link. The answer is the one
// NVIDIA's side does not give, so shared bins that named NVIDIA's converter
// themselves would fail above.
const char* hm::factories::DefaultVideoConverter() {
  ++default_converter_asked;
  return hm::deepstream::kDsxVideoConvertElement;
}

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  Mux mux;
  Check(ParseBoth(&mux), "a stream mux group did not parse");
  TestParsersAgree(mux);
  TestParsedGroupReachesTheMux(&mux.yaml);
  TestTeeHelper();
  TestConverterName();
  TestTrackColors();
  if (failures) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  return 0;
}
