// NVIDIA's side of the application's sources (ApplicationSources.h): the members of the source bin
// that deepstream_source_bin.cpp fills, each read as the application's own files read it before
// they asked here. Twelve functions read; ForgetMux() is the one store those files made.
#include "src/apps/apps-common/ApplicationSources.h"

#include "hstream/src/apps/apps-common/deepstream_sources.h"

#include <algorithm>

namespace hm::sources {

gboolean ExactPair(const NvDsSrcParentBin* sources) {
  return sources->uri_playlist_exact_pairing_enabled;
}

gboolean HasPlaylist(const NvDsSrcParentBin* sources) {
  return sources->has_uri_playlist;
}

gboolean AllPlaylists(const NvDsSrcParentBin* sources) {
  return sources->num_bins > 0 &&
      std::all_of(sources->sub_bins, sources->sub_bins + sources->num_bins, [](const NvDsSrcBin& source) {
           return source.uri_list && source.num_uri_list > 0;
         });
}

gboolean Live(const NvDsSrcParentBin* sources) {
  return sources->live_source;
}

guint Count(const NvDsSrcParentBin* sources) {
  return sources->num_bins;
}

GstElement* Element(const NvDsSrcParentBin* sources) {
  return sources->bin;
}

GstElement* Mux(const NvDsSrcParentBin* sources) {
  return sources->streammux;
}

gboolean MuxIsLossless(const NvDsSrcParentBin* sources) {
  return sources->lossless_nvstreammux;
}

void ForgetMux(NvDsSrcParentBin* sources) {
  sources->lossless_nvstreammux = FALSE;
}

std::optional<FrameRate> PairFrameRate(const NvDsSrcParentBin* sources) {
  const NvDsSourceConfig* clock = sources->sub_bins[0].config;
  if (!clock)
    return std::nullopt;
  return FrameRate{clock->camera_fps_n, clock->camera_fps_d};
}

std::vector<RecordedCamera> RecordedCameras(const NvDsSrcParentBin* sources) {
  std::vector<RecordedCamera> files;
  for (auto& bin : sources->sub_bins) {
    if (bin.bin && bin.config &&
        (bin.config->type == NV_DS_SOURCE_URI || bin.config->type == NV_DS_SOURCE_URI_MULTIPLE))
      files.push_back({bin.bin, bin.uri_list && bin.num_uri_list});
  }
  return files;
}

gboolean InitialOffsetsConfigured(const NvDsSrcParentBin* sources) {
  return sources->uri_playlist_initial_offsets_configured;
}

gboolean InitialSeekPending(NvDsSrcParentBin* sources) {
  if (!sources->uri_playlist_barrier_initialized)
    return FALSE;
  g_mutex_lock(&sources->uri_playlist_barrier_mutex);
  const bool pending = sources->uri_playlist_initial_seek_pending;
  g_mutex_unlock(&sources->uri_playlist_barrier_mutex);
  return pending;
}

} // namespace hm::sources
