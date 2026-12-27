// NVIDIA's side of the application's sources (ApplicationSources.h), linked with the model alone.
//
// Each of its thirteen functions is asked over source bins the test fills by hand: a bin that
// was never made, which is all zeros, and bins with one member set at a time, so that a function
// which read its neighbour's member would answer for the wrong one. The two that walk the
// sources are asked over every way a source can be left out, and the one that takes the
// pairing's lock is held to it by a second thread. No element is made and nothing is started:
// the elements here are addresses that nothing follows.
#include "src/apps/apps-common/ApplicationSources.h"

#include "hstream/src/apps/apps-common/deepstream_sources.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <future>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

using Bin = std::unique_ptr<NvDsSrcParentBin>;

int failures = 0;

void Check(bool held, const std::string& what) {
  if (!held) {
    ++failures;
    std::cerr << "FAILED: " << what << '\n';
  }
}

// A source bin as the application holds one before its sources are made: every member zero.
Bin Unmade() {
  return std::make_unique<NvDsSrcParentBin>();
}

// Addresses that stand for elements, lists and configurations. Nothing asked here follows one.
GstElement* Stand(int index) {
  static char storage[64];
  return reinterpret_cast<GstElement*>(&storage[index]);
}

gchar** List() {
  static gchar* entries[2] = {nullptr, nullptr};
  return entries;
}

struct Flag {
  const char* name;
  gboolean NvDsSrcParentBin::* member;
  gboolean (*asked)(const NvDsSrcParentBin*);
};

const Flag kFlags[] = {
    {"ExactPair", &NvDsSrcParentBin::uri_playlist_exact_pairing_enabled, hm::sources::ExactPair},
    {"HasPlaylist", &NvDsSrcParentBin::has_uri_playlist, hm::sources::HasPlaylist},
    {"Live", &NvDsSrcParentBin::live_source, hm::sources::Live},
    {"MuxIsLossless", &NvDsSrcParentBin::lossless_nvstreammux, hm::sources::MuxIsLossless},
    {"InitialOffsetsConfigured",
     &NvDsSrcParentBin::uri_playlist_initial_offsets_configured,
     hm::sources::InitialOffsetsConfigured},
};

// What every function answers for a bin that was never made, or was torn down.
void CheckUnmade() {
  const Bin bin = Unmade();
  for (const Flag& flag : kFlags)
    Check(!flag.asked(bin.get()), std::string(flag.name) + " answers yes for sources that were never made");
  Check(!hm::sources::AllPlaylists(bin.get()), "AllPlaylists answers yes for no sources");
  Check(hm::sources::Count(bin.get()) == 0, "Count is not zero for sources that were never made");
  Check(hm::sources::Element(bin.get()) == nullptr, "Element gives one for sources that were never made");
  Check(hm::sources::Mux(bin.get()) == nullptr, "Mux gives one for sources that were never made");
  Check(!hm::sources::PairFrameRate(bin.get()), "PairFrameRate gives a rate for sources that were never made");
  Check(hm::sources::RecordedCameras(bin.get()).empty(), "RecordedCameras lists one for sources that were never made");
  Check(!hm::sources::InitialSeekPending(bin.get()), "InitialSeekPending answers yes for sources that were never made");
  hm::sources::ForgetMux(bin.get());
  const Bin zero = Unmade();
  Check(
      std::memcmp(bin.get(), zero.get(), sizeof(NvDsSrcParentBin)) == 0,
      "ForgetMux changed sources that were never made");
}

// Each of the five flags is its own member: with one set, its function says yes and the four
// others say no.
void CheckFlags() {
  for (const Flag& set : kFlags) {
    const Bin bin = Unmade();
    (*bin).*set.member = TRUE;
    for (const Flag& flag : kFlags) {
      const bool expected = &flag == &set;
      Check(
          bool(flag.asked(bin.get())) == expected,
          std::string(flag.name) + (expected ? " does not answer for its own member" : " answers for the member of ") +
              (expected ? "" : set.name));
    }
    Check(!hm::sources::AllPlaylists(bin.get()), std::string("AllPlaylists answers for the member of ") + set.name);
    Check(
        !hm::sources::InitialSeekPending(bin.get()),
        std::string("InitialSeekPending answers for the member of ") + set.name);
    Check(hm::sources::Count(bin.get()) == 0, std::string("Count answers for the member of ") + set.name);
  }
}

// The count, the two elements and the mux's flag.
void CheckCountAndElements() {
  const Bin bin = Unmade();
  bin->num_bins = 3;
  bin->num_fr_on = 7;
  Check(hm::sources::Count(bin.get()) == 3, "Count is not the number of sources made");
  bin->bin = Stand(1);
  bin->pre_mux_tee = Stand(2);
  bin->streammux = Stand(3);
  bin->nvmultiurisrcbin = Stand(4);
  bin->sub_bins[0].bin = Stand(5);
  Check(hm::sources::Element(bin.get()) == Stand(1), "Element is not the bin the pipeline adds");
  Check(hm::sources::Mux(bin.get()) == Stand(3), "Mux is not the sources' mux");

  // ForgetMux clears the mux's flag and nothing else: every other byte of a bin that is not
  // zero anywhere stays as it was.
  const Bin filled = Unmade();
  std::memset(static_cast<void*>(filled.get()), 0x5a, sizeof(NvDsSrcParentBin));
  const Bin expected = Unmade();
  std::memcpy(static_cast<void*>(expected.get()), filled.get(), sizeof(NvDsSrcParentBin));
  expected->lossless_nvstreammux = FALSE;
  Check(hm::sources::MuxIsLossless(filled.get()), "MuxIsLossless says no of a flag that is set");
  hm::sources::ForgetMux(filled.get());
  Check(!hm::sources::MuxIsLossless(filled.get()), "ForgetMux left the mux's flag set");
  Check(
      std::memcmp(filled.get(), expected.get(), sizeof(NvDsSrcParentBin)) == 0,
      "ForgetMux changed more than the mux's flag");
}

// The rate is the first source's, from the configuration it was made with, and there is none
// where the first source was not made, whatever the second holds.
void CheckPairFrameRate() {
  const Bin bin = Unmade();
  NvDsSourceConfig first{};
  first.camera_fps_n = 60000;
  first.camera_fps_d = 1001;
  NvDsSourceConfig second{};
  second.camera_fps_n = 30;
  second.camera_fps_d = 1;
  bin->sub_bins[1].config = &second;
  Check(!hm::sources::PairFrameRate(bin.get()), "PairFrameRate took the second source's rate for the first's");
  bin->sub_bins[0].config = &first;
  const auto rate = hm::sources::PairFrameRate(bin.get());
  Check(
      rate && rate->numerator == 60000 && rate->denominator == 1001,
      "PairFrameRate is not the first source's rate, frames to seconds");
}

// Whether every source is a playlist: there has to be a source, each of the sources made has
// to have a list with an entry, and what stands past the sources made is not asked.
void CheckAllPlaylists() {
  const auto playlist = [](NvDsSrcBin& source, bool list, guint entries) {
    source.uri_list = list ? List() : nullptr;
    source.num_uri_list = entries;
  };
  const Bin bin = Unmade();
  playlist(bin->sub_bins[0], true, 1);
  Check(!hm::sources::AllPlaylists(bin.get()), "AllPlaylists says yes with no source made");
  bin->num_bins = 1;
  Check(hm::sources::AllPlaylists(bin.get()), "AllPlaylists says no of one source that is a playlist");
  playlist(bin->sub_bins[0], false, 1);
  Check(!hm::sources::AllPlaylists(bin.get()), "AllPlaylists took a count without a list for a playlist");
  playlist(bin->sub_bins[0], true, 0);
  Check(!hm::sources::AllPlaylists(bin.get()), "AllPlaylists took a list without an entry for a playlist");
  playlist(bin->sub_bins[0], true, 2);
  bin->num_bins = 2;
  Check(!hm::sources::AllPlaylists(bin.get()), "AllPlaylists says yes though the second source is no playlist");
  playlist(bin->sub_bins[1], true, 1);
  Check(hm::sources::AllPlaylists(bin.get()), "AllPlaylists says no of two sources that are playlists");
  playlist(bin->sub_bins[0], false, 0);
  Check(!hm::sources::AllPlaylists(bin.get()), "AllPlaylists says yes though the first source is no playlist");
  playlist(bin->sub_bins[0], true, 1);
  // The third entry is no playlist: it counts only once three sources were made.
  Check(hm::sources::AllPlaylists(bin.get()), "AllPlaylists asked a source past the ones made");
  bin->num_bins = 3;
  Check(!hm::sources::AllPlaylists(bin.get()), "AllPlaylists did not ask the third of three sources");
}

// Which sources are cameras that play a recording, and what is told of each.
void CheckRecordedCameras() {
  const NvDsSourceType kTypes[] = {
      NV_DS_SOURCE_CAMERA_V4L2,
      NV_DS_SOURCE_URI,
      NV_DS_SOURCE_URI_MULTIPLE,
      NV_DS_SOURCE_RTSP,
      NV_DS_SOURCE_CAMERA_CSI,
      NV_DS_SOURCE_AUDIO_WAV,
      NV_DS_SOURCE_AUDIO_URI,
      NV_DS_SOURCE_ALSA_SRC,
      NV_DS_SOURCE_IPC,
  };
  // One source of each type: the two kinds of file are cameras that play a recording.
  for (const NvDsSourceType type : kTypes) {
    const Bin bin = Unmade();
    NvDsSourceConfig config{};
    config.type = type;
    bin->sub_bins[0].bin = Stand(1);
    bin->sub_bins[0].config = &config;
    const bool recorded = type == NV_DS_SOURCE_URI || type == NV_DS_SOURCE_URI_MULTIPLE;
    Check(
        hm::sources::RecordedCameras(bin.get()).size() == (recorded ? 1u : 0u),
        "RecordedCameras is wrong about a source of type " + std::to_string(type));
  }

  NvDsSourceConfig file{};
  file.type = NV_DS_SOURCE_URI;
  NvDsSourceConfig chapters{};
  chapters.type = NV_DS_SOURCE_URI_MULTIPLE;
  {
    // A source without its element, and one without its configuration, were not made.
    const Bin bin = Unmade();
    bin->sub_bins[0].config = &file;
    bin->sub_bins[1].bin = Stand(1);
    Check(hm::sources::RecordedCameras(bin.get()).empty(), "RecordedCameras lists a source that was not made");
  }
  const Bin bin = Unmade();
  // Sources at the first place, at two places with gaps before them and at the last place the
  // bin has, with no count of sources set: the list is of the bin's places, in their order.
  const int kPlaces[] = {0, 3, 7, MAX_SOURCE_BINS - 1};
  int element = 1;
  for (const int place : kPlaces) {
    NvDsSrcBin& source = bin->sub_bins[place];
    source.bin = Stand(element);
    // Other elements of the source, which are not the one that takes its position.
    source.src_elem = Stand(element + 10);
    source.tee = Stand(element + 20);
    source.config = place == 3 ? &chapters : &file;
    ++element;
  }
  // The four ways a list and its count can stand: only a list with an entry is a playlist.
  bin->sub_bins[0].uri_list = List();
  bin->sub_bins[0].num_uri_list = 2;
  bin->sub_bins[3].uri_list = List();
  bin->sub_bins[3].num_uri_list = 0;
  bin->sub_bins[7].uri_list = nullptr;
  bin->sub_bins[7].num_uri_list = 3;
  const std::vector<hm::sources::RecordedCamera> cameras = hm::sources::RecordedCameras(bin.get());
  Check(
      cameras.size() == 4,
      "RecordedCameras does not list the four recorded cameras: " + std::to_string(cameras.size()));
  if (cameras.size() == 4) {
    for (int index = 0; index < 4; ++index)
      Check(
          cameras[index].element == Stand(index + 1),
          "RecordedCameras is out of the sources' order, or gives another element, at " + std::to_string(index));
    Check(cameras[0].playlist, "RecordedCameras does not tell a list with entries for a playlist");
    Check(!cameras[1].playlist, "RecordedCameras tells a list without an entry for a playlist");
    Check(!cameras[2].playlist, "RecordedCameras tells a count without a list for a playlist");
    Check(!cameras[3].playlist, "RecordedCameras tells a source without a list for a playlist");
  }
}

// Asks on another thread, so that a wait for the lock can be seen from this one. A call that
// does not come back in ten seconds ends the test: its thread cannot be joined.
struct Asked {
  std::future<gboolean> answer;
  explicit Asked(NvDsSrcParentBin* bin)
      : answer(std::async(std::launch::async, [bin] { return hm::sources::InitialSeekPending(bin); })) {}
  bool Ready(std::chrono::milliseconds within) {
    return answer.wait_for(within) == std::future_status::ready;
  }
  bool Get() {
    if (!Ready(std::chrono::seconds(10))) {
      std::cerr << "FAILED: InitialSeekPending did not come back\n";
      std::_Exit(1);
    }
    return answer.get();
  }
};

// The pairing's lock is free after a question. A question that kept it ends the test here: the next one on
// this thread would wait for a lock its own thread holds.
void CheckLockGivenBack(NvDsSrcParentBin* bin) {
  if (g_mutex_trylock(&bin->uri_playlist_barrier_mutex)) {
    g_mutex_unlock(&bin->uri_playlist_barrier_mutex);
    return;
  }
  std::cerr << "FAILED: InitialSeekPending kept the pairing's lock\n";
  std::_Exit(1);
}

// Whether the start's seeks are still to be made, and the lock it is read under.
void CheckInitialSeekPending() {
  const Bin bin = Unmade();
  // Sources that were never made have no lock to take: with the mutex held here, the answer
  // comes back at once, and it is no whatever the member holds.
  bin->uri_playlist_initial_seek_pending = TRUE;
  g_mutex_lock(&bin->uri_playlist_barrier_mutex);
  {
    Asked asked(bin.get());
    Check(!asked.Get(), "InitialSeekPending answers yes for sources whose pairing was never set up");
  }
  g_mutex_unlock(&bin->uri_playlist_barrier_mutex);

  bin->uri_playlist_barrier_initialized = TRUE;
  Check(hm::sources::InitialSeekPending(bin.get()), "InitialSeekPending says no of seeks that are pending");
  CheckLockGivenBack(bin.get());
  bin->uri_playlist_initial_seek_pending = FALSE;
  Check(!hm::sources::InitialSeekPending(bin.get()), "InitialSeekPending says yes of seeks that are not pending");
  CheckLockGivenBack(bin.get());

  // With the lock held here the question waits, and it reads what was written while it waited.
  g_mutex_lock(&bin->uri_playlist_barrier_mutex);
  Asked asked(bin.get());
  Check(!asked.Ready(std::chrono::milliseconds(300)), "InitialSeekPending answered without the pairing's lock");
  bin->uri_playlist_initial_seek_pending = TRUE;
  g_mutex_unlock(&bin->uri_playlist_barrier_mutex);
  Check(asked.Get(), "InitialSeekPending did not read the member under the pairing's lock");
  // And it gave the lock back.
  CheckLockGivenBack(bin.get());
}

} // namespace

int main() {
  CheckUnmade();
  CheckFlags();
  CheckCountAndElements();
  CheckPairFrameRate();
  CheckAllPlaylists();
  CheckRecordedCameras();
  CheckInitialSeekPending();
  if (failures != 0) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "application_sources_test: NVIDIA's side answers as the members stand\n";
  return 0;
}
