// The mute command's walk, from the application's side of the audio seam: which contexts and
// instances set_render_audio_muted_runtime() asks, what it prints of the branches that took the
// command, and what it answers where no local monitor plays. NVIDIA's side of the seam is linked,
// so the bins are as NVIDIA's builder names them; nothing is started.
//
// As in PipelineApp.cpp, Status.h comes first: it consumes GLX and takes back the name X11 gives to Status.
#include "hstream/src/libs/common/Status.h"
#include "src/apps/hstream-cli/PipelineApp.h"

#include <gst/gst.h>

#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace {

void Check(bool value, const std::string& message) {
  if (!value)
    throw std::runtime_error(message);
}

std::string printed, complained;
void CapturePrint(const gchar* text) {
  printed += text;
}
void CaptureError(const gchar* text) {
  complained += text;
}

bool Muted(GstElement* volume) {
  gboolean muted = FALSE;
  g_object_get(volume, "mute", &muted, nullptr);
  return muted;
}

// An audio bin as NVIDIA's builder leaves one for `monitors` local monitors, the first of sink
// `first_sink`: a volume for each, by the builder's name.
GstElement* AudioBin(guint first_sink, guint monitors, std::vector<GstElement*>* volumes) {
  GstElement* bin = GST_ELEMENT(gst_object_ref_sink(gst_bin_new("hmaudio_bin")));
  for (guint i = 0; i < monitors; ++i) {
    const std::string name = "hmaudio_render_sink" + std::to_string(first_sink + i) + "_volume";
    GstElement* volume = gst_element_factory_make("volume", name.c_str());
    Check(volume && gst_bin_add(GST_BIN(bin), volume), "no volume element");
    volumes->push_back(volume);
  }
  return bin;
}

} // namespace

// The application's test access is granted by name: this program is the one that has the name.
struct PipelineSeekAdmissionTestAccess {
  static void Run() {
    PipelineApplication application;
    auto silent = std::make_shared<HmApp>("mute-silent", "", 0);
    auto unbuilt = std::make_shared<HmApp>("mute-unbuilt", "", 0);
    auto playing = std::make_shared<HmApp>("mute-playing", "", 0);
    auto other_stage = std::make_shared<HmApp>("mute-other-stage", "", 0);
    application.stage_app_contexts_[0] = {nullptr, silent, unbuilt, playing};
    application.stage_app_contexts_[1] = {other_stage};
    application.current_stage_ = 0;

    // Nothing plays anywhere: the command fails, in its own words, and prints no record.
    silent->pipeline.pipeline = gst_pipeline_new("silent");
    Check(!application.set_render_audio_muted_runtime(true), "A run without a local monitor took the mute");
    Check(
        complained == "runtime command failed: no local render-audio branch is active\n",
        "A run without a local monitor said: " + complained);
    Check(printed.empty(), "A refused mute printed a record: " + printed);
    complained.clear();

    // A context whose pipeline is not made is passed over, with whatever its record holds; so is a
    // context of another stage.
    std::vector<GstElement*> unbuilt_volumes, other_volumes;
    unbuilt->pipeline.instance_bins[0].hmaudio_bin.bin = AudioBin(0, 1, &unbuilt_volumes);
    other_stage->pipeline.pipeline = gst_pipeline_new("other-stage");
    other_stage->pipeline.instance_bins[0].hmaudio_bin.bin = AudioBin(0, 1, &other_volumes);
    Check(!application.set_render_audio_muted_runtime(true), "A context without a pipeline took the mute");
    Check(!Muted(unbuilt_volumes[0]) && !Muted(other_volumes[0]), "A context that is not playing was muted");
    complained.clear();

    // The first and the last instance of a context that plays, one monitor and two.
    std::vector<GstElement*> first, last;
    playing->pipeline.pipeline = gst_pipeline_new("playing");
    playing->pipeline.instance_bins[0].hmaudio_bin.bin = AudioBin(1, 1, &first);
    playing->pipeline.instance_bins[MAX_SOURCE_BINS - 1].hmaudio_bin.bin = AudioBin(4, 2, &last);
    Check(application.set_render_audio_muted_runtime(true), "A run with local monitors refused the mute");
    Check(printed == "HSTREAM_RENDER_AUDIO muted=1 branches=3\n", "The mute's record: " + printed);
    Check(complained.empty(), "A mute that was taken complained: " + complained);
    Check(Muted(first[0]) && Muted(last[0]) && Muted(last[1]), "A monitor of a playing context was not muted");
    Check(!Muted(unbuilt_volumes[0]) && !Muted(other_volumes[0]), "A context that is not playing was muted");
    printed.clear();
    Check(application.set_render_audio_muted_runtime(false), "A run with local monitors refused the sound back");
    Check(printed == "HSTREAM_RENDER_AUDIO muted=0 branches=3\n", "The record of the sound back on: " + printed);
    Check(!Muted(first[0]) && !Muted(last[0]) && !Muted(last[1]), "A monitor stayed muted");
    printed.clear();

    // The stage that plays is the one asked.
    application.current_stage_ = 1;
    Check(application.set_render_audio_muted_runtime(true), "The other stage's monitor refused the mute");
    Check(printed == "HSTREAM_RENDER_AUDIO muted=1 branches=1\n", "The other stage's record: " + printed);
    Check(Muted(other_volumes[0]) && !Muted(first[0]), "The mute went to a stage that does not play");
    printed.clear();

    for (const auto& context : {silent, unbuilt, playing, other_stage}) {
      for (auto& instance : context->pipeline.instance_bins) {
        if (instance.hmaudio_bin.bin) {
          gst_object_unref(instance.hmaudio_bin.bin);
          instance.hmaudio_bin.bin = nullptr;
        }
      }
      if (context->pipeline.pipeline) {
        gst_object_unref(context->pipeline.pipeline);
        context->pipeline.pipeline = nullptr;
      }
    }
    application.stage_app_contexts_.clear();
  }
};

int main() {
  gst_init(nullptr, nullptr);
  const GPrintFunc print = g_set_print_handler(CapturePrint);
  const GPrintFunc error = g_set_printerr_handler(CaptureError);
  try {
    PipelineSeekAdmissionTestAccess::Run();
  } catch (const std::exception& failure) {
    g_set_print_handler(print);
    g_set_printerr_handler(error);
    std::cerr << "FAILED: " << failure.what() << '\n';
    return 1;
  }
  g_set_print_handler(print);
  g_set_printerr_handler(error);
  std::cout << "pipeline_render_audio_mute_test: passed\n";
  return 0;
}
