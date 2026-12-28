// The sources for AMD, in the one application (ApplicationSources.h, deepstream_sources.h). No source
// bin is made yet, so there is none to ask, to seek or to tear down: each function says so by its name.
// docs/gpu-backend-one-application-plan.md, unit 22.
#include "src/apps/apps-common/ApplicationSources.h"

#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"

using hm::application::amd::SayUnsupported;

namespace hm::sources {
gboolean AllPlaylists(const NvDsSrcParentBin*) {
  SayUnsupported("hm::sources::AllPlaylists", "asking whether every source is a playlist");
  return FALSE;
}

guint Count(const NvDsSrcParentBin*) {
  SayUnsupported("hm::sources::Count", "counting the sources");
  return 0;
}

GstElement* Element(const NvDsSrcParentBin*) {
  SayUnsupported("hm::sources::Element", "the sources' element");
  return nullptr;
}

gboolean ExactPair(const NvDsSrcParentBin*) {
  SayUnsupported("hm::sources::ExactPair", "asking whether the sources are an exact pair");
  return FALSE;
}

void ForgetMux(NvDsSrcParentBin*) {
  SayUnsupported("hm::sources::ForgetMux", "forgetting the sources' mux");
}

gboolean HasPlaylist(const NvDsSrcParentBin*) {
  SayUnsupported("hm::sources::HasPlaylist", "asking whether a source is a playlist");
  return FALSE;
}

gboolean InitialOffsetsConfigured(const NvDsSrcParentBin*) {
  SayUnsupported("hm::sources::InitialOffsetsConfigured", "asking whether the sources' first offsets are set");
  return FALSE;
}

gboolean InitialSeekPending(NvDsSrcParentBin*) {
  SayUnsupported("hm::sources::InitialSeekPending", "asking whether the sources' first seek is pending");
  return FALSE;
}

gboolean Live(const NvDsSrcParentBin*) {
  SayUnsupported("hm::sources::Live", "asking whether a source is live");
  return FALSE;
}

GstElement* Mux(const NvDsSrcParentBin*) {
  SayUnsupported("hm::sources::Mux", "the sources' mux");
  return nullptr;
}

gboolean MuxIsLossless(const NvDsSrcParentBin*) {
  SayUnsupported("hm::sources::MuxIsLossless", "asking which mux the sources have");
  return FALSE;
}

std::optional<FrameRate> PairFrameRate(const NvDsSrcParentBin*) {
  SayUnsupported("hm::sources::PairFrameRate", "the frame rate of the sources' pair");
  return std::nullopt;
}

std::vector<RecordedCamera> RecordedCameras(const NvDsSrcParentBin*) {
  SayUnsupported("hm::sources::RecordedCameras", "listing the recorded cameras");
  return {};
}

gboolean RecoverFromError(NvDsSrcParentBin*, GstMessage*, const GError*, const gchar*, gboolean) {
  SayUnsupported("hm::sources::RecoverFromError", "recovering from a source's error");
  return FALSE;
}

gboolean SeekBegin(NvDsSrcParentBin*, SeekSkipsPad, gpointer, SeekRecord*) {
  SayUnsupported("hm::sources::SeekBegin", "beginning a seek of the sources");
  return FALSE;
}

gboolean SeekConfigure(NvDsSrcParentBin*, NvDsStreammuxConfig*) {
  SayUnsupported("hm::sources::SeekConfigure", "configuring the sources of a seek");
  return FALSE;
}

gboolean SeekCreate(NvDsSrcParentBin*, GstElement*, guint, NvDsSourceConfig*) {
  SayUnsupported("hm::sources::SeekCreate", "creating the sources of a seek");
  return FALSE;
}

void SeekFlush(NvDsSrcParentBin*, const SeekRecord&) {
  SayUnsupported("hm::sources::SeekFlush", "flushing behind the sources of a seek");
}

gboolean SeekLink(NvDsSrcParentBin*, const SeekRecord&) {
  SayUnsupported("hm::sources::SeekLink", "linking the sources of a seek");
  return FALSE;
}

gboolean SeekRemove(NvDsSrcParentBin*, GstElement*) {
  SayUnsupported("hm::sources::SeekRemove", "removing the sources a seek replaces");
  return FALSE;
}

gboolean SeekStart(NvDsSrcParentBin*) {
  SayUnsupported("hm::sources::SeekStart", "starting the sources of a seek");
  return FALSE;
}

gboolean SeekStop(NvDsSrcParentBin*) {
  SayUnsupported("hm::sources::SeekStop", "stopping the sources for a seek");
  return FALSE;
}

void SeekUnlink(NvDsSrcParentBin*, const SeekRecord&) {
  SayUnsupported("hm::sources::SeekUnlink", "unlinking the sources a seek replaces");
}

void TearDown(NvDsSrcParentBin*) {
  SayUnsupported("hm::sources::TearDown", "tearing the sources down");
}
} // namespace hm::sources

gboolean arm_uri_playlist_initial_seeks(NvDsSrcParentBin*, gboolean) {
  SayUnsupported("arm_uri_playlist_initial_seeks", "arming the playlists' first seeks");
  return FALSE;
}

void cancel_uri_playlist_frame_barrier(NvDsSrcParentBin*) {
  SayUnsupported("cancel_uri_playlist_frame_barrier", "cancelling the playlists' frame barrier");
}

gboolean configure_uri_playlist_initial_offsets(
    NvDsSrcParentBin*,
    guint64,
    guint64,
    guint,
    guint64,
    std::string* error) {
  if (error)
    *error =
        hm::application::amd::UnsupportedText("configure_uri_playlist_initial_offsets", "the playlists' first offsets");
  else
    SayUnsupported("configure_uri_playlist_initial_offsets", "the playlists' first offsets");
  return FALSE;
}

gboolean configure_uri_playlist_initial_position(NvDsSrcParentBin*, guint64) {
  SayUnsupported("configure_uri_playlist_initial_position", "the playlists' first position");
  return FALSE;
}

gboolean create_multi_source_bin(guint, NvDsSourceConfig*, NvDsSrcParentBin*) {
  SayUnsupported("create_multi_source_bin", "a bin of its sources");
  return FALSE;
}

gboolean create_nvmultiurisrcbin_bin(guint, NvDsSourceConfig*, NvDsSrcParentBin*) {
  SayUnsupported("create_nvmultiurisrcbin_bin", "a bin of sources that are added while it runs");
  return FALSE;
}

gboolean defer_uri_playlist_main_context_callbacks(NvDsSrcParentBin*) {
  SayUnsupported("defer_uri_playlist_main_context_callbacks", "deferring the playlists' callbacks");
  return FALSE;
}

gboolean exercise_uri_playlist_schedule_suspend_race_for_test(NvDsSrcParentBin*, guint, guint) {
  SayUnsupported("exercise_uri_playlist_schedule_suspend_race_for_test", "a test's race in the playlists' callbacks");
  return FALSE;
}

gboolean queue_uri_playlist_switch_callback_for_test(NvDsSrcParentBin*, guint, guint) {
  SayUnsupported("queue_uri_playlist_switch_callback_for_test", "a test's switch of a playlist");
  return FALSE;
}

void release_uri_playlist_generation_state(NvDsSrcParentBin*) {
  SayUnsupported("release_uri_playlist_generation_state", "releasing the playlists' state");
}

void resume_uri_playlist_main_context_callbacks(NvDsSrcParentBin*) {
  SayUnsupported("resume_uri_playlist_main_context_callbacks", "resuming the playlists' callbacks");
}

gboolean seek_uri_playlist_initial_positions(NvDsSrcParentBin*) {
  SayUnsupported("seek_uri_playlist_initial_positions", "seeking the playlists to their first positions");
  return FALSE;
}

gboolean set_uri_playlist_frame_limit(NvDsSrcParentBin*, guint64) {
  SayUnsupported("set_uri_playlist_frame_limit", "bounding the playlists' frames");
  return FALSE;
}

void set_uri_playlist_process_paused(gboolean) {
  SayUnsupported("set_uri_playlist_process_paused", "telling the playlists that the process is paused");
}

void set_uri_playlist_waits_paused(NvDsSrcParentBin*, gboolean) {
  SayUnsupported("set_uri_playlist_waits_paused", "pausing the playlists' waits");
}

void stop_uri_playlist_sources_gracefully(NvDsSrcParentBin*) {
  SayUnsupported("stop_uri_playlist_sources_gracefully", "stopping the playlists at a frame's end");
}

void suspend_uri_playlist_main_context_callbacks(NvDsSrcParentBin*) {
  SayUnsupported("suspend_uri_playlist_main_context_callbacks", "suspending the playlists' callbacks");
}

void update_uri_playlist_calibration_phase(NvDsSrcParentBin*, gboolean) {
  SayUnsupported("update_uri_playlist_calibration_phase", "telling the playlists of a calibration's phase");
}

void update_uri_playlist_operator_selection_phase(NvDsSrcParentBin*, gboolean) {
  SayUnsupported("update_uri_playlist_operator_selection_phase", "telling the playlists of an operator's selection");
}

gint64 uri_playlist_calibration_idle_time_us(NvDsSrcParentBin*) {
  SayUnsupported("uri_playlist_calibration_idle_time_us", "the playlists' idle time during a calibration");
  return 0;
}

UriPlaylistFrameLimitState uri_playlist_frame_limit_state(NvDsSrcParentBin*, guint64* frames) {
  if (frames)
    *frames = 0;
  SayUnsupported("uri_playlist_frame_limit_state", "the state of the playlists' frame bound");
  return URI_PLAYLIST_FRAMES_UNBOUNDED;
}

guint64 uri_playlist_initial_seek_fallback_ns(NvDsSrcParentBin*) {
  SayUnsupported("uri_playlist_initial_seek_fallback_ns", "the playlists' fallback position");
  return 0;
}
