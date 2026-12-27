// Standalone audio put at the launch's start: the three places Configurator::post_config_pipeline()
// asks the audio seam, each on its own way through the function. Which instances are asked, what
// a seek that fails ends with, and which launches seek nothing. The pipeline's record is filled
// here with GStreamer's own elements and NVIDIA's side of the seam is linked; nothing of a game
// is opened.

#include "src/apps/hstream-cli/configurator.h"
#include "src/apps/hstream-cli/deepstream_app.h"

#include <gst/gst.h>
#include <unistd.h>

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

GST_DEBUG_CATEGORY(NVDS_APP);

namespace {

int failures = 0;

void Check(bool value, const std::string& what) {
  if (!value) {
    std::cerr << "FAILED: " << what << '\n';
    ++failures;
  }
}

const guint64 kStart = 2 * GST_SECOND;

// The test's own pipeline for the audio bins it makes: a bin that can seek has a tone and plays
// into a discard sink; one that cannot has a sink with nothing before it.
struct Audio {
  Audio() : pipeline(gst_pipeline_new("audio")) {}
  ~Audio() {
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(pipeline);
  }
  GstElement* Seekable(const std::string& name) {
    GstElement* bin = gst_bin_new(name.c_str());
    GstElement* tone = gst_element_factory_make("audiotestsrc", nullptr);
    GstElement* end = gst_element_factory_make("fakesink", nullptr);
    Check(tone && end, "no tone or no sink for the test's audio");
    gst_bin_add_many(GST_BIN(bin), tone, end, nullptr);
    gst_element_link(tone, end);
    gst_bin_add(GST_BIN(pipeline), bin);
    return bin;
  }
  GstElement* Unseekable(const std::string& name) {
    GstElement* bin = gst_bin_new(name.c_str());
    GstElement* end = gst_element_factory_make("fakesink", nullptr);
    g_object_set(end, "async", FALSE, nullptr);
    gst_bin_add(GST_BIN(bin), end);
    gst_bin_add(GST_BIN(pipeline), bin);
    return bin;
  }
  void Pause() {
    gst_element_set_state(pipeline, GST_STATE_PAUSED);
    Check(
        gst_element_get_state(pipeline, nullptr, nullptr, 10 * GST_SECOND) == GST_STATE_CHANGE_SUCCESS,
        "the test's own audio did not pause");
  }
  // Where a bin stands once its seek has settled.
  gint64 Position(GstElement* bin) {
    gst_element_get_state(pipeline, nullptr, nullptr, 10 * GST_SECOND);
    gint64 position = -1;
    gst_element_query_position(bin, GST_FORMAT_TIME, &position);
    return position;
  }
  GstElement* pipeline;
};

bool Sought(Audio& audio, GstElement* bin) {
  return audio.Position(bin) == static_cast<gint64>(kStart);
}

std::string Text(const absl::Status& status) {
  return status.ToString();
}

const char* const kFailure = "Failed to seek standalone audio to the requested start time";

// A file's audio in the configuration's group `index`.
void FileAudio(NvDsConfig& config, guint index) {
  config.hmaudio_config[index].enable = TRUE;
  config.hmaudio_config[index].src = SRC_FILE;
}

// Exactly paired cameras: the cameras were positioned before preroll, and standalone audio alone
// is sought, in every instance that has an audio bin.
void ExactPairs(hm::Configurator& configurator) {
  {
    Audio audio;
    auto pipeline = std::make_unique<NvDsPipeline>();
    auto config = std::make_unique<NvDsConfig>();
    pipeline->multi_src_bin.uri_playlist_exact_pairing_enabled = TRUE;
    FileAudio(*config, 5);
    GstElement* first = audio.Seekable("first");
    GstElement* last = audio.Seekable("last");
    pipeline->instance_bins[0].hmaudio_bin.bin = first;
    pipeline->instance_bins[MAX_SOURCE_BINS - 1].hmaudio_bin.bin = last;
    audio.Pause();
    const auto status = configurator.post_config_pipeline(*pipeline, *config, kStart);
    Check(status.ok(), "paired cameras with a file's audio: " + Text(status));
    Check(Sought(audio, first) && Sought(audio, last), "paired cameras: an instance's audio was not sought");
  }
  {
    // No start to go to: nothing is sought, a bin that cannot seek included.
    Audio audio;
    auto pipeline = std::make_unique<NvDsPipeline>();
    auto config = std::make_unique<NvDsConfig>();
    pipeline->multi_src_bin.uri_playlist_exact_pairing_enabled = TRUE;
    config->hmsticher_config.left_frame_offset_ns = 5;
    FileAudio(*config, 0);
    pipeline->instance_bins[0].hmaudio_bin.bin = audio.Unseekable("stuck");
    audio.Pause();
    const auto status = configurator.post_config_pipeline(*pipeline, *config, 0);
    Check(status.ok(), "paired cameras from the start sought their audio: " + Text(status));
  }
  {
    // The cameras' own sound is upstream of the pair barrier: nothing is sought.
    Audio audio;
    auto pipeline = std::make_unique<NvDsPipeline>();
    auto config = std::make_unique<NvDsConfig>();
    pipeline->multi_src_bin.uri_playlist_exact_pairing_enabled = TRUE;
    config->hmaudio_config[0].enable = TRUE;
    config->hmaudio_config[0].src = SRC_SOURCE_BIN;
    config->hmaudio_config[1].enable = FALSE;
    config->hmaudio_config[1].src = SRC_FILE;
    pipeline->instance_bins[0].hmaudio_bin.bin = audio.Unseekable("stuck");
    audio.Pause();
    const auto status = configurator.post_config_pipeline(*pipeline, *config, kStart);
    Check(status.ok(), "paired cameras with their own sound sought it: " + Text(status));
  }
  {
    // A seek that fails ends the positioning.
    Audio audio;
    auto pipeline = std::make_unique<NvDsPipeline>();
    auto config = std::make_unique<NvDsConfig>();
    pipeline->multi_src_bin.uri_playlist_exact_pairing_enabled = TRUE;
    FileAudio(*config, 0);
    pipeline->instance_bins[3].hmaudio_bin.bin = audio.Unseekable("stuck");
    audio.Pause();
    const auto status = configurator.post_config_pipeline(*pipeline, *config, kStart);
    Check(absl::IsInternal(status) && status.message() == kFailure, "paired cameras, a failed seek: " + Text(status));
  }
}

// Playlists positioned before preroll without exact pairing: an instance's audio is sought where
// the group of its number is a file's.
void PositionedPlaylists(hm::Configurator& configurator) {
  {
    Audio audio;
    auto pipeline = std::make_unique<NvDsPipeline>();
    auto config = std::make_unique<NvDsConfig>();
    pipeline->multi_src_bin.uri_playlist_initial_offsets_configured = TRUE;
    FileAudio(*config, 0);
    // Group 1 is a file's and not enabled, group 2 is enabled and no file's: neither is sought.
    config->hmaudio_config[1].src = SRC_FILE;
    config->hmaudio_config[2].enable = TRUE;
    config->hmaudio_config[2].src = SRC_SOURCE_BIN;
    GstElement* sought = audio.Seekable("sought");
    pipeline->instance_bins[0].hmaudio_bin.bin = sought;
    pipeline->instance_bins[1].hmaudio_bin.bin = audio.Unseekable("not-enabled");
    pipeline->instance_bins[2].hmaudio_bin.bin = audio.Unseekable("no-file");
    audio.Pause();
    const auto status = configurator.post_config_pipeline(*pipeline, *config, kStart);
    Check(status.ok(), "positioned playlists: " + Text(status));
    Check(Sought(audio, sought), "positioned playlists: the file's audio was not sought");
  }
  {
    Audio audio;
    auto pipeline = std::make_unique<NvDsPipeline>();
    auto config = std::make_unique<NvDsConfig>();
    pipeline->multi_src_bin.uri_playlist_initial_offsets_configured = TRUE;
    FileAudio(*config, 4);
    pipeline->instance_bins[4].hmaudio_bin.bin = audio.Unseekable("stuck");
    audio.Pause();
    const auto status = configurator.post_config_pipeline(*pipeline, *config, kStart);
    Check(
        absl::IsInternal(status) && status.message() == kFailure,
        "positioned playlists, a failed seek: " + Text(status));
  }
  {
    // An enabled file's group whose instance has no audio bin: nothing to seek.
    auto pipeline = std::make_unique<NvDsPipeline>();
    auto config = std::make_unique<NvDsConfig>();
    pipeline->multi_src_bin.uri_playlist_initial_offsets_configured = TRUE;
    FileAudio(*config, 0);
    const auto status = configurator.post_config_pipeline(*pipeline, *config, kStart);
    Check(status.ok(), "positioned playlists without an audio bin: " + Text(status));
  }
}

// Any other sources: the pipeline is paused, its cameras are sought, and then standalone audio.
void PausedAndSought(hm::Configurator& configurator) {
  {
    Audio audio;
    auto pipeline = std::make_unique<NvDsPipeline>();
    auto config = std::make_unique<NvDsConfig>();
    pipeline->pipeline = audio.pipeline;
    FileAudio(*config, 7);
    GstElement* sought = audio.Seekable("sought");
    pipeline->instance_bins[2].hmaudio_bin.bin = sought;
    const auto status = configurator.post_config_pipeline(*pipeline, *config, kStart);
    Check(status.ok(), "a paused pipeline with a file's audio: " + Text(status));
    Check(Sought(audio, sought), "a paused pipeline: the file's audio was not sought");
  }
  {
    Audio audio;
    auto pipeline = std::make_unique<NvDsPipeline>();
    auto config = std::make_unique<NvDsConfig>();
    pipeline->pipeline = audio.pipeline;
    FileAudio(*config, 0);
    pipeline->instance_bins[1].hmaudio_bin.bin = audio.Unseekable("stuck");
    const auto status = configurator.post_config_pipeline(*pipeline, *config, kStart);
    Check(
        absl::IsInternal(status) && status.message() == kFailure, "a paused pipeline, a failed seek: " + Text(status));
  }
  {
    // No file's audio in the configuration: an audio bin that cannot seek is left alone.
    Audio audio;
    auto pipeline = std::make_unique<NvDsPipeline>();
    auto config = std::make_unique<NvDsConfig>();
    pipeline->pipeline = audio.pipeline;
    config->hmaudio_config[0].enable = TRUE;
    config->hmaudio_config[0].src = SRC_SOURCE_BIN;
    pipeline->instance_bins[0].hmaudio_bin.bin = audio.Unseekable("stuck");
    const auto status = configurator.post_config_pipeline(*pipeline, *config, kStart);
    Check(status.ok(), "a paused pipeline with the cameras' own sound sought it: " + Text(status));
  }
}

} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  GST_DEBUG_CATEGORY_INIT(NVDS_APP, "NVDS_APP", 0, nullptr);
  hm::Configurator configurator("audio-start", "configs", -1);
  // The paused way writes a graph file where the process stands: the test's own directory.
  if (const char* scratch = std::getenv("TEST_TMPDIR")) {
    if (chdir(scratch) != 0) {
      std::cerr << "cannot enter " << scratch << '\n';
      return 2;
    }
  }
  ExactPairs(configurator);
  PositionedPlaylists(configurator);
  PausedAndSought(configurator);
  if (failures != 0) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "configurator_audio_start_test: passed\n";
  return 0;
}
