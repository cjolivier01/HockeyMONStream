// The sources for AMD, in the one application (ApplicationSources.h, deepstream_sources.h): the two
// recorded cameras of a saved game before the stitcher, read by one element that drives itself
// (program/VaStereoSourceElement.h, over the AMD launcher's own source chain and reader).
//
// What the application's bin holds for it. The bin is the application's, and the application reads no
// member of it; the side fills the members that have NVIDIA's meaning (the element, its mux, the count,
// the three flags a made pair of playlists has, whether a start was given, the number of pairs) and
// answers the questions that are one member from there, as NVIDIA's side does. Everything else is kept
// here, by the bin's address: the element with a reference of the side's own, so that it can be asked
// and stopped whatever has become of the pipeline, each camera's own frame rate, and the phases a stage
// reports.
//
// What a launch is refused for, by name, before anything is made: sources that are not two enabled
// playlists of recorded chapters behind a stitcher; a recording that loops, a live source, smart
// recording, a dewarper; a correction the cameras' converters do not have. The start-up asks the same
// rules of a launch before its game is claimed (CalibrationLaunch.h).
//
// A stage that has its stitching to calibrate or its rink mask to make gets its sources as any other
// (unit 30a): the calibration is the shared stitcher's own work behind them. What differs is the run's
// record and the source's count (CalibrationRecord.h). A graph that prepares a calibration and is retired
// for it says no picture and no end; and in every graph that prepares one, kept or not, the pairs that
// have come out are the pictures at the sinks and the batches the stitcher took and does not hand on
// (CalibrationPairs.h), which a watch at the stitcher's two pads counts from the source's first event on.
//
// The stitched output can be turned while a graph plays (unit 30c): the desktop's Rotation control gives
// the stitcher an epoch, the stitcher's worker makes the turned output's rink mask, and where that mask's
// publication is superseded the stitcher passes over the batches it has. So every graph's stitcher has
// that count at its two pads, and behind it the watch of its turns (TurnedOutput.h): in a graph that plays
// the pairs that have come out are the pictures at the sinks and, from the first epoch that carried an
// authorization, the batches the stitcher will not hand on; a bounded run's pairs are answered less those
// batches; and the run's dropped pairs are kept for its last record. The count and the watch are the
// stitcher's and not a source's: a seek's new source finds them standing, and they end with the pipeline.
// A run that replays a recording is not turned: an epoch of another angle ends it by name, in the watch.
//
// The graph of a player scan (unit 31f) gets its sources as any other too, and differs in the same two. It
// says no picture and no end. And the pairs that have come out are the pictures at the sinks and the
// pictures the scan's gate took out at the detector (GatedPairs.h), by the count the scan begins at the
// detector's bin once the graph is built, which is found at the source's first event.
// A scan's stitcher hands on every batch and its graph takes no turn: its stitcher has neither the count
// nor the watch.
//
// A launch whose scoreboard is the board's own camera (unit 31i) has one watch more, at its cropper's two
// pads (CropperPairs.h). The application's stop cancels the cropper's pending work first, which cancels the
// camera; a cropper whose camera is cancelled takes that for its stream's end, sends a plain end on itself
// and consumes every pair that reaches it from then on. Two things follow, and the watch answers each. The
// pairs the cropper consumed reach no sink, and a source that waited for them at the sinks would queue no
// end: so in such a launch the pairs that have come out are also the pairs the cropper took and does not
// hand on, from its own end on, and the source is finished as in any launch and ends in order behind the
// pairs it took. And the batch demux behind the cropper ends a pad only at a camera's own end, which the
// cropper's plain end is not and which it then lets through no more: so the watch sends each camera's end
// to the cropper's peer ahead of that plain end, and Program's sinks have theirs. The watch is the
// cropper's and not a source's, as the stitcher's is, and a seek's flush begins it anew. No other launch
// has it or its probes.
//
// What the application says that means "nothing can come out now, and that is no stall" (its pipeline is
// paused, a stage is in a calibration phase or waits for its operator's selection, the process is about to
// be stopped by its desktop) is kept for each bin as a set of reasons (WaitReasons.h): the source's one wait
// against a clock, for its last pairs to come out, is measured on a clock that stands while any holds. The
// process's pause is more than a reason: the source is held between two pairs and the sinks' outputs are
// paused, through the run's pause (RunPause.h), which a stop ends before the source is finished.
//
// A seek replaces the element (SeekSteps.h): the nine steps of the application's seek are asked of that
// file's steps, with what only this side can do for them: make a source for a run that goes on, let go of
// what is kept of one, end its waits, and wait for the new one's reader. The new source is held before it
// starts, so that no pair of the new place leaves it before the application has published the replacement;
// the worker's last step waits until it stands in that hold, its reader at its place; and it is
// let go when the application asks for the sources' start positions, which it does on its main context
// after the publication. The run's outputs meet the seek in RunSeek.h.
//
// The chapters' lengths are asked ahead of the application (ChapterLengthsAhead.h): where sources are made,
// a thread of the process's own asks every chapter's length by the path the application's playback horizon
// asks it by, so that the progress's first ask, or a first seek's, finds each remembered. One reading
// stands at a time, and none is begun once one has run to its end: a launch's first sources begin it, and
// sources that are made later only where the reading before them was ended early. It ends where the bin's
// sources are released.
//
// The cameras a source opened go to the source that follows it (unit 29d, LentReader.h): where sources are
// released, the reader their element's thread left is put where the next making finds it, and the element
// that is made next is given it, at a seek and where the application makes a pipeline again inside one
// preparation pass. The new element's thread places that reader, where its cameras and settings are the
// new source's, and makes none. And a seek's source is made from what the source it replaces was made
// from, without reading the launch's document and the chapters' headers again. The reader does not cross
// from one pass to the next: the release of what model preparation kept lets it go (Models.cpp).
//
// A launch's first source finds its cameras opened and placed (unit 24c, ReaderAhead.h): for a launch that
// has a detector to make, a step of model preparation begins the reader on a thread of the process's own,
// from the pipeline's document, which the application has not parsed then, and the making of sources
// waits for that thread and gives its element what the thread made. What the step begins from is read
// here, at the end of this file, by the functions a making of sources reads the same values with; the
// document's own four values are read only in the form the configurator writes them, and whatever else a
// document says begins no reader. The element uses a given reader only where it is the reader it would
// make, value for value, so a reading that went wrong costs that reader and nothing else.
//
// A single playlist's start, sources that are added while the graph runs and the two test hooks are refused
// by name where they are asked for.
// docs/gpu-backend-one-application-plan.md, units 22 to 24, 24c, 27, 29, 29d, 30a, 30c and 31f.
#include "src/apps/apps-common/ApplicationSources.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/apps/apps-common/HmStitcherRotation.h"
#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/gpu/AmdRuntime.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"
#include "hstream/src/libs/media/CutFrameOffset.h"
#include "hstream/src/libs/media/Mp4VideoTrack.h"
#include "hstream/src/libs/program/AmdGraphPlugins.h"
#include "hstream/src/libs/program/AmdProgramSettings.h"
#include "hstream/src/libs/program/VaStereoSourceElement.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/Synchronization.h"
#include "hstream/src/libs/stitching/TransactionState.h"
#include "src/apps/hstream-cli/StitchFrameTimePlan.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationLaunch.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationPairs.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationRecord.h"
#include "src/apps/hstream-cli/amd_sides/ChapterLengthsAhead.h"
#include "src/apps/hstream-cli/amd_sides/CropperPairs.h"
#include "src/apps/hstream-cli/amd_sides/ElementError.h"
#include "src/apps/hstream-cli/amd_sides/EpochGate.h"
#include "src/apps/hstream-cli/amd_sides/GatedPairs.h"
#include "src/apps/hstream-cli/amd_sides/LaterCaps.h"
#include "src/apps/hstream-cli/amd_sides/LentReader.h"
#include "src/apps/hstream-cli/amd_sides/PreviewRinkMasks.h"
#include "src/apps/hstream-cli/amd_sides/ReaderAhead.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"
#include "src/apps/hstream-cli/amd_sides/ResolvedDocument.h"
#include "src/apps/hstream-cli/amd_sides/RunPause.h"
#include "src/apps/hstream-cli/amd_sides/RunRecord.h"
#include "src/apps/hstream-cli/amd_sides/RunSeek.h"
#include "src/apps/hstream-cli/amd_sides/SeekSteps.h"
#include "src/apps/hstream-cli/amd_sides/SelectionWatch.h"
#include "src/apps/hstream-cli/amd_sides/StartUpRecord.h"
#include "src/apps/hstream-cli/amd_sides/StitchedMonitor.h"
#include "src/apps/hstream-cli/amd_sides/TurnedOutput.h"
#include "src/apps/hstream-cli/amd_sides/WaitReasons.h"
#include "src/apps/hstream-cli/deepstream_app.h"

namespace {
using hm::application::amd::CropperPairs;
using hm::application::amd::RunPause;
using hm::application::amd::RunSeek;
using hm::application::amd::SayResourceErrorFromAnotherThread;
using hm::application::amd::SayUnsupported;
using hm::application::amd::SelectionWatch;
using hm::application::amd::Unsupported;
using hm::application::amd::calibration::Record;
using hm::application::amd::calibration::StitcherPairs;
using hm::application::amd::scan::GatedPairs;
using hm::application::amd::turned::TurnedOutput;
using hm::program::VaStereoSourceElement;

struct Rate {
  int numerator = 0, denominator = 0;
};

// What a bin's source is made from: the reader's and the chain's settings, less the two questions the
// element asks of its bin, with each camera's own rate and the rate of the pairs. Read from the launch's
// resolved document and from each camera's first chapter (ReadSource).
struct MadeFrom {
  hm::program::VaStereoSourceSettings settings{};
  std::array<Rate, 2> rates{};
  Rate pair{};
  // Each camera's first chapter's file as it was just before its header was read: the camera's rate, its
  // codec and its size are that header's. Empty for a camera whose file could not be asked.
  hm::program::VaStereoChapterIdentities headers{};
};

// What the side keeps of one bin's sources beside the bin's own members.
struct Kept {
  // The element, with a reference of the side's own.
  GstElement* element = nullptr;
  // Each camera's own frame rate, as the configurator read it from the camera's first chapter: its
  // offset was cut to nanoseconds at this rate.
  std::array<Rate, 2> rate{};
  // The rate the pairs are delivered and counted at: the configuration's, which is the slower camera's.
  Rate pair{};
  // What the bin's source was made from. A seek's source is made from the same (unit 29d) while the
  // configurations name the same cameras and each camera's first chapter is the file its header was read
  // from (StillFrom): reading it again was a part of every seek. Kept across a seek, with what else stays
  // there; a pipeline's first source reads.
  std::optional<MadeFrom> made_from;
  // Why the source's waits stand still: the pipeline's pause, the stage's nested calibration phases and
  // operator selections, the process's pause; with the clock its wait for its last pairs is measured on.
  hm::application::amd::WaitReasons reasons;
  // The source's place in the process's pause (RunPause.h), or 0 before it has one.
  uint64_t party = 0;
  // Who holds the source between two pairs: the process's pause, and a seek, whose new source is held
  // until the application has published it. The element has one hold: it stands while either asks.
  bool held_for_pause = false, held_for_publication = false;
  // How long one operation of the source may take (`runtime.amd.operation_timeout_ms`): the reader's own
  // bound, and so the bound of a seek's wait for the new source's reader.
  GstClockTime operation = 0;
  // What the run's record says of the graph these sources feed (CalibrationRecord.h).
  Record record = Record::kPlays;
  // The stitcher of the bin's pipeline: where its bin is, the context's own, which holds the element once
  // the graph is built; the count at that element's two pads, from the first event of the pipeline's first
  // source on (CalibrationPairs.h); and behind the count, so that the count's probes stand before its own,
  // the watch of the stitcher's turns (TurnedOutput.h). The three are the stitcher's: they stay where a
  // seek's source takes this one's place.
  const HmStitcherBin* stitcher_bin = nullptr;
  std::shared_ptr<StitcherPairs> stitcher;
  std::shared_ptr<TurnedOutput> turned;
  // The run replays a recording, whose detections and tracks are of the output the launch plays: the watch
  // ends such a run at an epoch of another angle. The angle that output is of is the one the launch gave
  // its stitcher: the rotation the pipeline's configuration holds, as a float, at the six digits the bin
  // writes it with (apps-common/HmStitcherRotation.h). It is not read from the stitcher's element, whose
  // typed rotation an epoch's set writes over: a watch that begins behind an epoch would take the turn's
  // angle for the recording's.
  bool replays = false;
  double replays_at = 0;
  // The mask's reader of the bin's pipeline (unit 30p): where its bin is, the context's own, which holds the
  // element once the graph is built, and the game, whose saved mask the watch asks about. No bin where the
  // pipeline reads no mask, as a stitched playback's. The watch reads what leaves that element: an epoch's
  // command waits while a frame has its mask still to read (EpochGate.h).
  const NvDsDsFieldMaskBin* reader_bin = nullptr;
  std::string game;
  // For a player scan's graph (unit 31f): where its detector's bin is, the context's own, which holds the
  // bin once the graph is built; and the count the scan began at that bin's two pads (GatedPairs.h), from
  // the source's first event on.
  const NvDsPrimaryGieBin* detector_bin = nullptr;
  std::optional<GatedPairs> gate;
  // For a launch whose scoreboard is the board's own camera (unit 31i): where the pipeline's cropper is, the
  // context's own, which holds the element once the graph is built; and the count at that element's two
  // pads (CropperPairs.h), from the first event of the pipeline's first source on. Both are the cropper's:
  // they stay where a seek's source takes this one's place. No other launch has either.
  const NvDsHmVideoPrepBin* cropper_bin = nullptr;
  std::shared_ptr<CropperPairs> cropper;
};

// Asked from the thread that builds or destroys the graph, from the thread that dispatches the bus, and,
// for a cancellation and the phases, from whichever thread posts a message. Never held across a call
// into the element or GStreamer.
std::mutex kept_mutex;
std::map<const NvDsSrcParentBin*, Kept> kept;

// The bin's element with a reference the caller releases, or nothing for a bin that has none.
GstElement* ElementOf(const NvDsSrcParentBin* bin) {
  std::lock_guard lock(kept_mutex);
  const auto found = kept.find(bin);
  return found == kept.end() || !found->second.element ? nullptr : GST_ELEMENT(gst_object_ref(found->second.element));
}

// One line on the standard error, written in one call.
void Say(const std::string& line) {
  std::fputs((line + "\n").c_str(), stderr);
}

// The output a game's saved rink mask is of (`rink.stitched_output_generation`), read under the
// configuration's lock, as the AMD launcher reads it where it admits an epoch
// (program/LiveRotationEpoch.cpp): a mask's publication writes the name under that lock, so what is read
// here stands before a publication or behind it, never inside one. Nothing where the game's settings do
// not read or name no output. Asked on the application's main thread, by the watch's question of a turn
// that is given and not yet played (TurnedOutput.h, Unread).
std::string SavedMaskOutput(const std::string& game) {
  // The start-up's bound for a game's settings (ProgramLaunch.cpp).
  constexpr size_t kMostSettings = 4 * 1024 * 1024;
  try {
    const auto lock = hm::stitching::GameConfigTransactionLock::Acquire(game);
    if (!lock.ok())
      return {};
    const auto text = hm::stitching::read_bounded_regular_file_no_follow(
        hm::game_storage::StatePath(game, "config.yaml"), kMostSettings, "game settings");
    if (!text.ok())
      return {};
    const YAML::Node saved = YAML::Load(*text);
    const YAML::Node rink = saved.IsMap() ? saved["rink"] : YAML::Node();
    if (rink.IsMap() && rink["stitched_output_generation"].IsScalar())
      return rink["stitched_output_generation"].as<std::string>();
  } catch (const std::exception&) {
    // Settings that do not read name no output.
  }
  return {};
}

// The time on the clock the bin's source measures its wait for its last pairs on, in nanoseconds: the
// monotonic time less what the bin's waits were suspended for. For a bin nothing is kept of, the monotonic
// time. Asked on the source's thread.
GstClockTime WaitTime(const NvDsSrcParentBin* bin) {
  std::lock_guard lock(kept_mutex);
  const gint64 now = g_get_monotonic_time();
  const auto found = kept.find(bin);
  return static_cast<GstClockTime>(found == kept.end() ? now : found->second.reasons.Time(now)) * GST_USECOND;
}

// How many of the pairs the bin's source took have come out. For a graph that prepares a calibration: the
// pictures at the sinks and the batches the stitcher took and does not hand on. For a player scan's graph:
// the pictures at the sinks and the pictures the scan's gate took out at the detector. For a graph that
// plays: the pictures, and from the first epoch that carried an authorization the batches the stitcher will
// not hand on, which a turn's superseded publication makes it pass over (TurnedOutput.h); before such an
// epoch a batch the stitcher loses still ends the run by the source's name. In a launch whose scoreboard is
// the board's own camera, whatever its graph: and the pairs its cropper took and does not hand on once the
// cropper's own end has left it, which a stop's cancellation of the camera makes it consume
// (CropperPairs.h). Asked on the source's thread.
uint64_t PairsOut(const NvDsSrcParentBin* bin) {
  Record record = Record::kPlays;
  std::shared_ptr<StitcherPairs> stitcher;
  std::shared_ptr<TurnedOutput> turned;
  std::optional<GatedPairs> gate;
  std::shared_ptr<CropperPairs> cropper;
  {
    std::lock_guard lock(kept_mutex);
    const auto found = kept.find(bin);
    if (found != kept.end()) {
      record = found->second.record;
      stitcher = found->second.stitcher;
      turned = found->second.turned;
      gate = found->second.gate;
      cropper = found->second.cropper;
    }
  }
  const uint64_t pictures = hm::application::amd::run::PicturesOut();
  const uint64_t consumed = cropper ? cropper->NotHandedOn() : 0;
  if (record == Record::kPlays)
    return pictures + (turned ? turned->NotComing() : 0) + consumed;
  return hm::application::amd::calibration::PairsOut(record, pictures, stitcher.get(), gate ? &*gate : nullptr) +
      consumed;
}

// The watch of the bin's stitcher, or nothing where the bin has none.
std::shared_ptr<TurnedOutput> TurnedOf(const NvDsSrcParentBin* bin) {
  std::lock_guard lock(kept_mutex);
  const auto found = kept.find(bin);
  return found == kept.end() ? nullptr : found->second.turned;
}

// The first event a source sends down its pad, where its pipeline's stitcher is not watched yet: the graph
// is built by then, and no batch has left the source, so the count at the stitcher's pads begins before
// the stitcher takes its first, and the watch of its turns behind the count. On the source's streaming
// thread, once.
GstPadProbeReturn WatchTheStitcher(GstPad*, GstPadProbeInfo*, gpointer data) {
  const auto* bin = static_cast<const NvDsSrcParentBin*>(data);
  const HmStitcherBin* where = nullptr;
  bool replays = false;
  double replays_at = 0;
  const NvDsDsFieldMaskBin* reader_bin = nullptr;
  std::string game;
  GstClockTime operation = 0;
  {
    std::lock_guard lock(kept_mutex);
    const auto found = kept.find(bin);
    if (found != kept.end() && !found->second.stitcher) {
      where = found->second.stitcher_bin;
      replays = found->second.replays;
      replays_at = found->second.replays_at;
      reader_bin = found->second.reader_bin;
      game = found->second.game;
      operation = found->second.operation;
    }
  }
  // Made with no lock held: each adds its probes. A graph without a stitcher's element has none to watch.
  GstElement* element = where ? where->elem_hmstitcher : nullptr;
  std::shared_ptr<StitcherPairs> count = element ? StitcherPairs::Watch(element) : nullptr;
  std::shared_ptr<TurnedOutput> turned;
  if (count) {
    TurnedOutput::Parts parts;
    parts.not_handed_on = [count] { return count->NotHandedOn(); };
    // The output the recording is replayed on: the angle the launch gave its stitcher.
    if (replays)
      parts.replays_at = replays_at;
    // A frame of another output than the one before it: the preview's Rink layer follows it.
    parts.played = [](const hm::application::amd::turned::Output&) { hm::application::amd::PreviewOutputTurned(); };
    // Where the graph's mask reader hands its frames on, and the game whose saved mask it reads (unit 30p):
    // an epoch's command waits for a frame that has that mask still to read (EpochGate.h).
    GstPad* reader = reader_bin && reader_bin->elem_dsfieldmask
        ? gst_element_get_static_pad(reader_bin->elem_dsfieldmask, "src")
        : nullptr;
    parts.reader = reader;
    if (reader && !game.empty())
      parts.saved_output = [game] { return SavedMaskOutput(game); };
    parts.operation_us = static_cast<int64_t>(operation / GST_USECOND);
    turned = TurnedOutput::Watch(element, std::move(parts));
    if (reader)
      gst_object_unref(reader);
  }
  bool kept_here = false;
  if (count) {
    std::lock_guard lock(kept_mutex);
    const auto found = kept.find(bin);
    if (found != kept.end() && found->second.stitcher_bin == where && !found->second.stitcher) {
      found->second.stitcher = count;
      found->second.turned = turned;
      kept_here = true;
    }
  }
  // The run's watch, for the sides that are handed no bin. One that was not kept ends here, with no lock
  // held, and the count behind it.
  if (kept_here && turned)
    hm::application::amd::turned::KeepForTheRun(turned);
  return GST_PAD_PROBE_REMOVE;
}

// The first event a source sends down its pad, in a launch whose scoreboard is the board's own camera and
// a graph that has a cropper, where that cropper is not watched yet: the graph is built by then, and no
// pair has left the source, so the count at the cropper's pads begins before the cropper takes its first
// (CropperPairs.h). On the source's streaming thread, once.
GstPadProbeReturn WatchTheCropper(GstPad*, GstPadProbeInfo*, gpointer data) {
  const auto* bin = static_cast<const NvDsSrcParentBin*>(data);
  const NvDsHmVideoPrepBin* where = nullptr;
  {
    std::lock_guard lock(kept_mutex);
    const auto found = kept.find(bin);
    if (found != kept.end() && !found->second.cropper)
      where = found->second.cropper_bin;
  }
  // Made with no lock held: it adds its probes. A graph without a cropper's element has none to watch. The
  // cameras whose ends the watch sends for the cropper's own end are the bin's sources.
  GstElement* element = where ? where->playcropper : nullptr;
  std::shared_ptr<CropperPairs> count = element ? CropperPairs::Watch(element, bin->num_bins) : nullptr;
  if (count) {
    std::lock_guard lock(kept_mutex);
    const auto found = kept.find(bin);
    if (found != kept.end() && found->second.cropper_bin == where && !found->second.cropper)
      found->second.cropper = std::move(count);
  }
  // One that was not kept ends here, with no lock held.
  return GST_PAD_PROBE_REMOVE;
}

// The first event a source sends down its pad, in a graph that has a cropper: the graph is built by then,
// and no picture has reached the cropper, so the selection's watch has it before it can ask for the
// scoreboard's corners (SelectionWatch.h). `data` is the cropper's bin, the context's own, which holds the
// element once the graph is built. On the source's streaming thread, once.
GstPadProbeReturn GiveTheWatchItsCropper(GstPad*, GstPadProbeInfo*, gpointer data) {
  SelectionWatch::OfTheRun().Cropper(static_cast<const NvDsHmVideoPrepBin*>(data)->playcropper);
  return GST_PAD_PROBE_REMOVE;
}

// The first event a source sends down its pad, in a graph that calibrates and is kept, on a stage whose
// stream is the panorama: the graph is built by then, and nothing has reached its batch demux, which stands
// right behind the stitcher there. A stitcher that starts without its maps says the cameras' size first and
// its canvas's later, and the demux makes nothing of the later caps by itself: they are handed on from here
// (LaterCaps.h). `data` is the context's pipeline, which holds the demux once the graph is built. On the
// source's streaming thread, once.
GstPadProbeReturn HandOnTheDemuxsLaterCaps(GstPad*, GstPadProbeInfo*, gpointer data) {
  hm::application::amd::HandOnLaterCaps(static_cast<const NvDsPipeline*>(data)->demuxer);
  return GST_PAD_PROBE_REMOVE;
}

// The first event a source sends down its pad, in a player scan's graph: the graph is built by then and
// the scan has begun its count at the detector's bin, which it does where it asks for the graph's elements
// (ScanGraph.h), before anything flows; and no pair has left the source. The count is kept from here on. A
// graph whose detector's bin has no count has none to keep: its pictures at the sinks are all that comes
// out of it. On the source's streaming thread, once.
GstPadProbeReturn FindTheGate(GstPad*, GstPadProbeInfo*, gpointer data) {
  const auto* bin = static_cast<const NvDsSrcParentBin*>(data);
  const NvDsPrimaryGieBin* where = nullptr;
  {
    std::lock_guard lock(kept_mutex);
    const auto found = kept.find(bin);
    if (found != kept.end() && !found->second.gate)
      where = found->second.detector_bin;
  }
  // Asked with no lock held.
  std::optional<GatedPairs> gate = where ? GatedPairs::Of(where->bin) : std::nullopt;
  if (gate) {
    std::lock_guard lock(kept_mutex);
    const auto found = kept.find(bin);
    if (found != kept.end() && found->second.detector_bin == where && !found->second.gate)
      found->second.gate = std::move(gate);
  }
  return GST_PAD_PROBE_REMOVE;
}

// Where the launch plays from, as the application writes it for the stitcher of every graph it makes
// (`calibration-playback-start-ns`, the last one written); nought where it wrote none or one that is no
// number.
uint64_t PlaybackStart(const HmStitcherConfig& stitcher) {
  uint64_t start = 0;
  for (const auto& property : stitcher.private_properties) {
    if (property.name != "calibration-playback-start-ns")
      continue;
    // The number is all of the value, or the value is nought: the reader stops at what is no digit, and an
    // empty value reads as nought itself.
    char* end = nullptr;
    const guint64 value = g_ascii_strtoull(property.value.c_str(), &end, 10);
    start = *end ? 0 : value;
  }
  return start;
}

// The process's reason for the bin's waits to stand, set or cleared; and the bin's element with a
// reference the caller releases, or nothing for a bin that has none.
GstElement* ProcessPaused(const NvDsSrcParentBin* bin, bool paused) {
  std::lock_guard lock(kept_mutex);
  const auto found = kept.find(bin);
  if (found == kept.end() || !found->second.element)
    return nullptr;
  found->second.reasons.PauseProcess(paused, g_get_monotonic_time());
  return GST_ELEMENT(gst_object_ref(found->second.element));
}

// Who asks for the bin's source to be held between two pairs.
enum class HoldFor { kPause, kPublication };

// The two askers' words reach the element in the order they were said: this lock is held from the
// reckoning of what they come to until the element has been told. A hold's wait for the source's thread
// is inside it. The askers do not speak at once in a run: the application refuses a pause while a seek is
// pending, and this side a seek while the process is paused.
std::mutex hold_mutex;

// One asker holds the bin's source or lets it go, and the element is told what the two askers come to: it
// is held while either asks. A hold waits up to `wait` for the source's thread to stand
// (VaStereoSourceElement::Hold); the answer is whether it stands, and true where the bin has no source.
bool HoldSource(const NvDsSrcParentBin* bin, HoldFor asker, bool held, GstClockTime wait) {
  std::lock_guard order(hold_mutex);
  GstElement* element = nullptr;
  bool either = false;
  {
    std::lock_guard lock(kept_mutex);
    const auto found = kept.find(bin);
    if (found == kept.end() || !found->second.element)
      return true;
    Kept& record = found->second;
    (asker == HoldFor::kPause ? record.held_for_pause : record.held_for_publication) = held;
    either = record.held_for_pause || record.held_for_publication;
    element = GST_ELEMENT(gst_object_ref(record.element));
  }
  const bool stands = VaStereoSourceElement::Hold(element, either, wait);
  gst_object_unref(element);
  return stands;
}

// Whether the bin's source is held for the publication of a seek's replacement.
bool HeldForPublication(const NvDsSrcParentBin* bin) {
  std::lock_guard lock(kept_mutex);
  const auto found = kept.find(bin);
  return found != kept.end() && found->second.held_for_publication;
}

// A seek's new source, held for the publication and just started, stands in its hold: its thread has its
// reader, the one it was given or one it made, and has put it at its place. Waited for as long as one
// operation of the reader may take, on the seek's worker, so that this is part of the replacement and the
// application publishes a source that has only to be let go: its allowance for the first picture then
// holds that picture's way alone. A source that nothing holds for a publication is not waited for.
//
// A thread that has ended ends the wait too, and at once. One that failed says so itself, as its element's
// error, which its thread posts right behind the wake that ends this wait: the application ends the run on
// it where it next looks at its bus, at the publication. One whose waits the application ended (it ends them
// on the thread that posts any error, and at a stop) reports nothing: the application knows what it
// stopped for. Neither is this step's failure. The step fails where the bound passes and the source still
// does not stand.
absl::Status AwaitStanding(const NvDsSrcParentBin* bin) {
  GstClockTime bound = 0;
  {
    std::lock_guard lock(kept_mutex);
    const auto found = kept.find(bin);
    if (found == kept.end() || !found->second.element || !found->second.held_for_publication)
      return absl::OkStatus();
    bound = found->second.operation;
  }
  // The publication's own asker asks again, with time to wait: the hold is as it was.
  if (HoldSource(bin, HoldFor::kPublication, true, bound))
    return absl::OkStatus();
  return absl::DeadlineExceededError(
      "its reader was not made and at its place within " + std::to_string(bound / GST_MSECOND) + " ms");
}

// The source's part in a pause of the process (RunPause.h): its waits stand, and its cameras read no
// further pair until the resume. The pairs it took before stay in the graph. A source that cannot be
// held within an operation's time has failed the run: an error of its element, and the pause is undone
// for it.
RunPause::Party PauseParty(const NvDsSrcParentBin* bin, GstClockTime timeout) {
  RunPause::Party party;
  party.rank = RunPause::Rank::kSource;
  party.pause = [bin, timeout]() -> absl::StatusOr<bool> {
    GstElement* element = ProcessPaused(bin, true);
    if (!element)
      return false;
    const bool stands = HoldSource(bin, HoldFor::kPause, true, timeout);
    if (!stands) {
      HoldSource(bin, HoldFor::kPause, false, 0);
      if (GstElement* again = ProcessPaused(bin, false))
        gst_object_unref(again);
      // Said from another thread: this runs under the pause's lock (ElementError.h).
      SayResourceErrorFromAnotherThread(
          element, GST_RESOURCE_ERROR_READ, "The cameras could not be held for the pause of the process");
    }
    gst_object_unref(element);
    if (!stands)
      return absl::DeadlineExceededError("The cameras could not be held for the pause of the process");
    return true;
  };
  party.resume = [bin]() -> absl::Status {
    if (GstElement* element = ProcessPaused(bin, false)) {
      HoldSource(bin, HoldFor::kPause, false, 0);
      gst_object_unref(element);
    }
    return absl::OkStatus();
  };
  return party;
}

// A chapter's file from its entry in a source's list. The configurator writes an entry as `file://` and
// the file's path as it is; an entry written by hand can be a URI with its escapes. The path as it is
// wins where it names a file.
std::filesystem::path ChapterFile(const std::string& entry) {
  static constexpr char kScheme[] = "file://";
  if (entry.rfind(kScheme, 0) != 0)
    return entry;
  const std::filesystem::path plain = entry.substr(sizeof(kScheme) - 1);
  std::error_code ignored;
  if (std::filesystem::is_regular_file(plain, ignored))
    return plain;
  if (gchar* decoded = g_filename_from_uri(entry.c_str(), nullptr, nullptr)) {
    const std::filesystem::path file = decoded;
    g_free(decoded);
    return file;
  }
  return plain;
}

std::vector<std::filesystem::path> Chapters(const NvDsSourceConfig& config) {
  std::vector<std::filesystem::path> chapters;
  const std::string list = config.uri_list ? config.uri_list : "";
  for (size_t at = 0; at <= list.size();) {
    const size_t end = std::min(list.find(';', at), list.size());
    if (end > at)
      chapters.push_back(ChapterFile(list.substr(at, end - at)));
    at = end + 1;
  }
  return chapters;
}

// Whether a stitcher with these properties stitches at ten bits: its typed property, which is what the
// stitcher's bin reads to say which packed format the stitcher takes. The value is read as the plugin
// properties' parser reads a switch for that bin (gst_plugin_properties.cpp, parse_strict_bool): without
// the blanks at its two ends, in any case. A value that is no switch is an error. The properties are the
// parsed configuration's for a making, and the document's own, by the parser's function, for a reader that
// is begun ahead of the parse (ReaderAhead.h).
absl::StatusOr<bool> TenBitStitch(const hm::gst::PluginProperties& properties) {
  bool ten_bit = false;
  for (const auto& property : properties) {
    std::string name = property.name;
    std::replace(name.begin(), name.end(), '_', '-');
    if (name != "high-bit-depth")
      continue;
    std::string value = property.value;
    const auto blank = [](unsigned char c) { return std::isspace(c) != 0; };
    value.erase(value.begin(), std::find_if_not(value.begin(), value.end(), blank));
    value.erase(std::find_if_not(value.rbegin(), value.rend(), blank).base(), value.end());
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return std::tolower(c); });
    if (value == "1" || value == "true")
      ten_bit = true;
    else if (value == "0" || value == "false")
      ten_bit = false;
    else
      return absl::InvalidArgumentError(
          "hmstitcher.properties.high-bit-depth is neither on nor off: " + property.value);
  }
  return ten_bit;
}

absl::StatusOr<bool> TenBitStitch(const HmStitcherConfig& stitcher) {
  return TenBitStitch(stitcher.plugin_properties);
}

// What a reader needs of the process before its cameras are opened: the process imports VA surfaces one
// way, said before the first import, and the plugins a reader's cameras need are the selected private
// runtime's. A making of sources asks this, and so does a reader that is begun ahead of one.
absl::Status PrepareToRead(const hm::program::AmdProgramSettings& amd) {
  if (const auto mode = hm::gpu::SetVaImportMode(amd.va_import); !mode.ok())
    return mode;
  if (const auto va = hm::gpu::RequireAmdGstPlugin("va", hm::application::amd::StartUpKept().va_plugin); !va.ok())
    return va;
  for (const char* plugin : {"coreelements", "app", "isomp4", "videoparsersbad"})
    if (const auto found = hm::gpu::RequireAmdGstPlugin(plugin); !found.ok())
      return found;
  return absl::OkStatus();
}

// One camera of what a source, and so its reader, is made from, by its first chapter, which `made` names
// already: the chapter's file as it is before its header is read, in `header`; the camera's own rate, in
// `rate` and in `made`; and its codec and the size it is displayed at. The camera's correction is a
// making's own to add.
absl::Status ReadCamera(
    const hm::program::AmdProgramSettings& amd,
    size_t camera,
    hm::program::VaStereoSourceSettings::Camera* made,
    Rate* rate,
    hm::program::VaStereoChapterIdentities* headers) {
  // The first chapter's file as it is before its header is read: a seek's source is made from this
  // reading again only while the file is still this one (StillFrom). A file that changes between this
  // look and the two reads below is then one that has changed.
  {
    std::array<std::vector<std::filesystem::path>, 2> header;
    header[camera] = {made->chapters.front()};
    if (auto seen = hm::program::ReadVaStereoChapters(header))
      (*headers)[camera] = std::move((*seen)[camera]);
  }
  // The camera's own rate as the configurator read it, which is the rate its offset was cut at.
  const auto format = hm::stitching::ReadCameraTrackFormat(made->chapters.front().string());
  if (!format.ok())
    return format.status();
  *rate = {format->fps_n, format->fps_d};
  made->fps_n = format->fps_n;
  made->fps_d = format->fps_d;
  // Its codec and the size it is displayed at, from the same chapter's header, as the launcher takes
  // them.
  const auto track = hm::media::ReadMp4VideoTrack(made->chapters.front(), amd.operation_timeout_ns, {});
  if (!track.ok())
    return track.status();
  made->codec =
      track->codec == hm::media::VideoCodec::kHevc ? hm::gpu::VaVideoCodec::kHevc : hm::gpu::VaVideoCodec::kH264;
  made->display_width = track->displayWidth();
  made->display_height = track->displayHeight();
  return absl::OkStatus();
}

// The device, the decoded format and the decoders' numbers of a source's settings, from `runtime.amd` and
// the stitch's depth.
void SetDecoders(const hm::program::AmdProgramSettings& amd, bool ten_bit, hm::program::VaStereoSourceSettings* settings) {
  settings->gpu_id = static_cast<unsigned>(amd.gpu_id);
  settings->decoded_format = ten_bit ? GST_VIDEO_FORMAT_P010_10LE : GST_VIDEO_FORMAT_NV12;
  settings->queued_pairs = amd.reader_queue_frames;
  settings->reader_pool_frames = amd.graph_reader_pool_frames;
  settings->read_ahead = amd.compressed_queues.input;
  settings->operation_timeout = amd.operation_timeout_ns;
  settings->cancellation_poll = amd.cancellation_poll_ns;
}

// What a pipeline's source is made from, read: `runtime.amd` of the launch's resolved document, the plugins
// the cameras need, each camera's first chapter's header, and whether the stitch is of ten bits. The two
// questions the element asks of its bin are not part of it.
absl::StatusOr<MadeFrom> ReadSource(HmApp* context, NvDsSourceConfig* configs) {
  static constexpr char kFunction[] = "create_multi_source_bin";
  // What the reader is configured by: `runtime.amd` of the launch's resolved document.
  const auto amd = hm::program::ResolveAmdProgramSettings(context->configurator().config());
  if (!amd.ok())
    return amd.status();
  // The process imports VA surfaces one way, said before the first import. The plugins the cameras need
  // are the selected private runtime's and this build's own.
  if (const auto prepared = PrepareToRead(*amd); !prepared.ok())
    return prepared;
  if (const auto own = hm::program::LoadAmdGraphPlugins(); !own.ok())
    return own;

  MadeFrom read;
  hm::program::VaStereoSourceSettings& settings = read.settings;
  std::array<Rate, 2>& rates = read.rates;
  for (guint camera = 0; camera < 2; ++camera) {
    const NvDsSourceConfig& config = configs[camera];
    auto& made = settings.cameras[camera];
    made.chapters = Chapters(config);
    if (made.chapters.empty())
      return Unsupported(kFunction, "a source that is no playlist of recorded chapters");
    if (const auto seen = ReadCamera(*amd, camera, &made, &rates[camera], &read.headers); !seen.ok())
      return seen;
    made.correction = {
        config.camera_input_flip == 2 || config.camera_input_flip == 4,
        config.camera_input_flip == 2 || config.camera_input_flip == 6};
  }
  // The pairs are delivered at the slower camera's own rate, and the application counts a bounded run's
  // pairs at the rate the configuration gives its first source: the two have to be one rate.
  const bool left_slower =
      int64_t(rates[0].numerator) * rates[1].denominator <= int64_t(rates[1].numerator) * rates[0].denominator;
  const Rate delivered = left_slower ? rates[0] : rates[1];
  const Rate pair{configs[0].camera_fps_n, configs[0].camera_fps_d};
  read.pair = pair;
  if (pair.numerator <= 0 || pair.denominator <= 0 ||
      int64_t(pair.numerator) * delivered.denominator != int64_t(delivered.numerator) * pair.denominator)
    return absl::InvalidArgumentError(
        "The sources are configured for " + std::to_string(pair.numerator) + "/" + std::to_string(pair.denominator) +
        " pairs a second, and the cameras deliver " + std::to_string(delivered.numerator) + "/" +
        std::to_string(delivered.denominator));
  const auto ten_bit = TenBitStitch(context->config.hmsticher_config);
  if (!ten_bit.ok())
    return ten_bit.status();
  SetDecoders(*amd, *ten_bit, &settings);
  return read;
}

// Whether what a source was made from is what a source made now would be made from. As far as these
// configurations say it themselves: each camera's chapters and correction, and the rate of the pairs. And
// each camera's first chapter, whose header gave the camera's rate, codec and size, is still the file it
// was when that header was read, by one stat a camera and no open: a chapter can be replaced while a run
// plays, and a source made then is made from the file as it is, as every seek's source was. What else a
// source is made from (the launch's document, the stitcher's depth) is not read again in a run that goes
// on. The other chapters are the reader's to ask (VaStereoSourceElement::GiveReader).
bool StillFrom(const MadeFrom& from, const NvDsSourceConfig* configs) {
  std::array<std::vector<std::filesystem::path>, 2> headers;
  for (guint camera = 0; camera < 2; ++camera) {
    const NvDsSourceConfig& config = configs[camera];
    const auto& made = from.settings.cameras[camera];
    if (made.chapters.empty() || made.chapters != Chapters(config) ||
        made.correction.horizontal != (config.camera_input_flip == 2 || config.camera_input_flip == 4) ||
        made.correction.vertical != (config.camera_input_flip == 2 || config.camera_input_flip == 6))
      return false;
    headers[camera] = {made.chapters.front()};
  }
  return from.pair.numerator == configs[0].camera_fps_n && from.pair.denominator == configs[0].camera_fps_d &&
      hm::program::VaStereoChaptersAre(headers, from.headers);
}

// The sources of a pipeline, made: the bin filled and the side's record kept. `sought` says that the run
// goes on: a seek puts these where the sources before them stood, and the run's record keeps what came out
// (RunRecord.h, Sought).
absl::Status MakeSources(guint count, NvDsSourceConfig* configs, NvDsSrcParentBin* bin, bool sought = false) {
  static constexpr char kFunction[] = "create_multi_source_bin";
  if (!configs || !bin)
    return absl::InvalidArgumentError("The sources were asked for without their configuration or their bin");
  HmApp* context = hm::application::amd::ContextOf(bin);
  if (!context)
    return absl::InternalError("The sources' bin is no part of a pipeline of the stage the application is on");
  // A stage that calibrates its stitching or makes its rink mask is given its sources as any other: the
  // stitcher behind them does that work (unit 30a). What such a graph's record says is decided below.
  if (!context->config.hmsticher_config.enable)
    return Unsupported(kFunction, "sources without a stitcher behind them");
  // The count and each camera's source by the rules the start-up asks before the game is claimed
  // (CalibrationLaunch.h): one function for both. Whether a source is a playlist of recorded chapters is
  // this builder's alone to say: the playlists are the configurator's, made once the game is claimed.
  if (const absl::Status counted = hm::application::amd::SourceCountRefused(count); !counted.ok())
    return counted;
  for (guint camera = 0; camera < 2; ++camera) {
    const NvDsSourceConfig& config = configs[camera];
    if (!config.enable || config.type != NV_DS_SOURCE_URI_MULTIPLE || !config.uri_list || !*config.uri_list)
      return Unsupported(kFunction, "a source that is no playlist of recorded chapters");
    if (const absl::Status refused = hm::application::amd::SourceRefused(config); !refused.ok())
      return refused;
  }

  // What the source is made from. A pipeline's first source reads it. A seek's source is made from what the
  // source it replaces was made from (unit 29d), where the configurations still name the same cameras and
  // each camera's first chapter is still the file its header was read from: the launch's document and those
  // headers are what they were then, and reading them was a part of every seek.
  std::optional<MadeFrom> kept_from;
  if (sought) {
    std::lock_guard lock(kept_mutex);
    const auto found = kept.find(bin);
    if (found != kept.end())
      kept_from = found->second.made_from;
  }
  if (kept_from && !StillFrom(*kept_from, configs))
    kept_from.reset();
  if (!kept_from) {
    auto read = ReadSource(context, configs);
    if (!read.ok())
      return read.status();
    kept_from = std::move(*read);
  }
  const MadeFrom made_from = *kept_from;
  hm::program::VaStereoSourceSettings settings = made_from.settings;
  const std::array<Rate, 2> rates = made_from.rates;
  const Rate pair = made_from.pair;
  // A detection benchmark's launch says the device too (unit 31c): its record was said before the sources
  // are made (DetectionBenchmark.h). No other launch says it.
  if (context->config.hmsticher_config.repeat_fps_n || hm::application::amd::run::DetectionsReported()) {
    char pci[32]{};
    hipDeviceProp_t properties{};
    if (hipDeviceGetPCIBusId(pci, sizeof(pci), settings.gpu_id) != hipSuccess ||
        hipGetDeviceProperties(&properties, settings.gpu_id) != hipSuccess)
      return absl::InternalError("Cannot identify the benchmark GPU");
    g_print("HSTREAM_BENCHMARK_DEVICE name=%s node=/dev/dri/by-path/pci-%s-render\n", properties.name, pci);
  }
  // Which record the graph has (CalibrationRecord.h), by the application's two words at its sinks, the
  // document's mark of a pass and its reference, and where the launch plays from; and for a graph that
  // prepares nothing, by whether its pipeline is a player scan's. A seek's sources are made in a graph that
  // plays: the application takes a seek in no other.
  Record kind = Record::kPlays;
  if (!sought) {
    const auto resolved = hm::application::amd::calibration::RecordOfTheGraphBeingMade(
        context->configurator().config(), PlaybackStart(context->config.hmsticher_config));
    if (!resolved.ok())
      return resolved.status();
    kind = *resolved;
  }
  // The cameras stay open until every pair has come out at the sinks (RunRecord.h), and that wait is
  // measured on the bin's own clock, which stands while the application says nothing can come out. In a
  // graph that prepares a calibration a pair has also come out where the stitcher took it and will not
  // hand it on; in a player scan's graph, where the scan's gate took it out at the detector; in a graph that
  // plays, where a turn made the stitcher pass it over (PairsOut).
  settings.pairs_out = [bin] { return PairsOut(bin); };
  settings.wait_clock = [bin] { return WaitTime(bin); };
  const auto element = VaStereoSourceElement::Create(settings);
  if (!element.ok())
    return element.status();

  // The run begins with its source. The record's function names the element by a plain pointer and holds
  // no reference of its own. What keeps the element is the side's reference, which stands until
  // release_uri_playlist_generation_state; the record lets the function go before that, when the
  // application destroys the sinks (destroy_sink_bin comes before the release in its teardown). That
  // order is the application's: nothing in the record holds it.
  GstElement* made = GST_ELEMENT(gst_object_ref_sink(*element));
  // The reader the source before this one left, where one is lent (LentReader.h, unit 29d): the cameras
  // it opened are this source's, at a seek and where the application makes a pipeline again inside one
  // pass, and the new element's thread then only places it. A reader of other cameras or other settings,
  // and one of whose chapters is no longer the file it was, is destroyed by that thread before it makes its
  // own. For a launch's first source it is the reader a step of model preparation began ahead
  // (ReaderAhead.h, unit 24c): the giving waits for that making, and a reader that stands at this source's
  // start is not placed again.
  hm::application::amd::GiveLentReaderTo(made);
  auto first_pair = [made]() -> std::optional<hm::application::amd::run::FirstPair> {
    const auto first = VaStereoSourceElement::FirstPair(made);
    if (!first)
      return std::nullopt;
    return hm::application::amd::run::FirstPair{first->time, first->cameras};
  };
  // At a seek the record's function was let go before the element it named went (ReleaseSources). A graph
  // that prepares a calibration and is retired for it says neither a picture nor its end, and neither does
  // a player scan's. Which record the graph has is also said for the sides the application asks next of
  // this pipeline (its sinks).
  if (sought) {
    hm::application::amd::run::Sought(std::move(first_pair));
    // A graph that took a seek plays: one that calibrated and was kept has its calibration behind it.
    hm::application::amd::calibration::GraphBegan(Record::kPlays);
  } else {
    hm::application::amd::run::Begin(std::move(first_pair), hm::application::amd::calibration::SaysPictures(kind));
    hm::application::amd::calibration::GraphBegan(kind);
    // The selection's watch begins with a pipeline's sources, which the application makes first
    // (SelectionWatch.h). Whether the launch asks for its scoreboard's corners at its first picture is the
    // start-up's word, and holds for the pipeline that has a cropper: a pass of a calibration has none. A
    // seek keeps the pipeline, its cropper and what the watch knows of them.
    const bool crops = context->config.hmplaycropper_config.enable;
    SelectionWatch::OfTheRun().Begin(crops && hm::application::amd::StartUpKept().asks_at_first_picture);
    if (crops) {
      if (GstPad* out = gst_element_get_static_pad(made, "src")) {
        gst_pad_add_probe(
            out,
            GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
            GiveTheWatchItsCropper,
            &context->pipeline.common_elements.hmplaycropper_bin,
            nullptr);
        gst_object_unref(out);
      }
    }
    // A stage whose stream is the panorama has its batch demux right behind its stitcher, and the stitcher
    // of a graph that calibrates and is kept can say its caps a second time, at its canvas's size, with the
    // outputs behind that demux open (LaterCaps.h). No other graph's does: one that plays starts with the
    // game's maps and has its canvas there, and one that is retired for its calibration has every output
    // closed. A seek keeps the pipeline and its demux.
    if (kind == Record::kKept && hm::application::amd::InstanceStreamIsThePanorama(context->config)) {
      if (GstPad* out = gst_element_get_static_pad(made, "src")) {
        gst_pad_add_probe(
            out, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, HandOnTheDemuxsLaterCaps, &context->pipeline, nullptr);
        gst_object_unref(out);
      }
    }
  }
  // The cameras' recordings, for a sink that reads a camera's sound itself.
  hm::application::amd::run::Recorded(
      {{settings.cameras[0].chapters, settings.cameras[1].chapters},
       {std::pair<int, int>{rates[0].numerator, rates[0].denominator},
        std::pair<int, int>{rates[1].numerator, rates[1].denominator}}});
  GstElement* replaced = nullptr;
  std::shared_ptr<StitcherPairs> unwatched;
  std::shared_ptr<TurnedOutput> unturned;
  std::shared_ptr<CropperPairs> uncropped;
  bool watched = false;
  // A launch whose scoreboard is the board's own camera, in a graph that has a cropper (unit 31i): the pairs
  // that cropper takes and does not hand on are counted (CropperPairs.h). The start-up's word, as the
  // selection's watch takes its own above; no other launch is given the count or its probes.
  const bool counts_cropper = context->config.hmplaycropper_config.enable &&
      hm::application::amd::StartUpKept().scoreboard_camera;
  bool cropper_watched = false;
  uint64_t left = 0;
  {
    std::lock_guard lock(kept_mutex);
    Kept& record = kept[bin];
    replaced = record.element;
    // A seek's source finds its pipeline's stitcher watched, and the count and the watch stay (ReleaseSources).
    // Any other source begins a pipeline: what a record before it left is ended below.
    std::shared_ptr<StitcherPairs> count = std::move(record.stitcher);
    std::shared_ptr<TurnedOutput> turned = std::move(record.turned);
    // The cropper's count the same way: a seek's source finds it, any other source begins one.
    const NvDsHmVideoPrepBin* cropper_bin = record.cropper_bin;
    std::shared_ptr<CropperPairs> cropper = std::move(record.cropper);
    if (!sought) {
      unwatched = std::move(count);
      unturned = std::move(turned);
      uncropped = std::move(cropper);
      cropper_bin = counts_cropper ? &context->pipeline.common_elements.hmplaycropper_bin : nullptr;
    }
    left = record.party;
    // A seek's source takes what the application said of the bin's waits (ReleaseSources); any other source
    // begins with nothing said. Not the process's pause, which the source before it may have left written
    // there: that is the run's, and reaches this source through its place in the run's pause, below, as it
    // stands now. Kept, a pause that ended while the bin had no source would never end for this one.
    hm::application::amd::WaitReasons reasons = sought ? record.reasons : hm::application::amd::WaitReasons();
    reasons.PauseProcess(false, g_get_monotonic_time());
    record = {};
    record.reasons = reasons;
    record.element = made;
    record.rate = rates;
    record.pair = pair;
    record.made_from = made_from;
    record.operation = settings.operation_timeout;
    record.record = kind;
    if (kind == Record::kScans) {
      // A scan's stitcher hands on every batch, and a scan takes no turn: neither the count nor the watch.
      record.detector_bin = &context->pipeline.common_elements.primary_gie_bin;
    } else {
      record.stitcher_bin = &context->pipeline.hmstitcher_bin;
      record.stitcher = std::move(count);
      record.turned = std::move(turned);
      // The graph's mask reader, where its configuration has one: the game is the one whose saved mask it
      // is given (ProgramBins.cpp, BuildFieldMaskBin).
      if (context->config.dsfieldmask_config.enable) {
        record.reader_bin = &context->pipeline.dsfieldmask_bin;
        record.game = std::filesystem::path(context->config.dsfieldmask_config.detection_mask_file)
                          .parent_path()
                          .parent_path()
                          .string();
      }
    }
    record.replays = static_cast<bool>(context->telemetry_replay);
    record.replays_at = hm::gst::HmStitcherRotationGiven(context->config.hmsticher_config.post_stitch_rotate_degrees);
    watched = static_cast<bool>(record.stitcher);
    record.cropper_bin = cropper_bin;
    record.cropper = std::move(cropper);
    cropper_watched = static_cast<bool>(record.cropper);
  }
  // What a pipeline before this one left ends here, with no lock held: the watch, then the count, each
  // removes its probes; and the cropper's count.
  if (unturned)
    hm::application::amd::turned::EndForTheRun(unturned);
  unturned.reset();
  unwatched.reset();
  uncropped.reset();
  // The stitcher is watched from the first event of its pipeline's first source on: the application builds
  // the stitcher after its sources, and before anything flows. In a player scan's graph the count at the
  // detector's bin is found there instead, which the scan begins once the graph is built.
  if (kind == Record::kScans || !watched) {
    if (GstPad* out = gst_element_get_static_pad(made, "src")) {
      gst_pad_add_probe(
          out,
          GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
          kind == Record::kScans ? FindTheGate : WatchTheStitcher,
          bin,
          nullptr);
      gst_object_unref(out);
    }
  }
  // The cropper of a launch whose scoreboard is the camera is watched from the same event on, by a probe of
  // its own: a seek's source finds it watched. A seek's source adds no probe, where the stitcher's watch is
  // asked at every source: the watch is placed at the first source's first event, which the source sends at
  // its change of state, before a seek can be admitted, and ReleaseSources keeps it with the bin across a
  // replacement.
  if (!sought && counts_cropper && !cropper_watched) {
    if (GstPad* out = gst_element_get_static_pad(made, "src")) {
      gst_pad_add_probe(out, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, WatchTheCropper, bin, nullptr);
      gst_object_unref(out);
    }
  }
  // The source takes its place in the process's pause: one that is made while the process is paused is
  // held from its start. Never with the lock above held: a party is asked under the pause's own.
  RunPause::OfTheRun().Leave(left);
  if (replaced)
    gst_object_unref(replaced);
  const uint64_t party = RunPause::OfTheRun().Join(PauseParty(bin, settings.operation_timeout));
  {
    std::lock_guard lock(kept_mutex);
    kept[bin].party = party;
  }

  bin->bin = made;
  bin->streammux = VaStereoSourceElement::Mux(made);
  bin->num_bins = 2;
  bin->has_uri_playlist = TRUE;
  bin->uri_playlist_exact_pairing_enabled = TRUE;
  bin->lossless_nvstreammux = TRUE;
  // Every camera is converted on its own pad, to its own size and to the stitcher's packed format, whether
  // the two are of one size or of two. The graph reads that from each source's stitch input size, and
  // then puts no converter of its own before the stitcher: one there would pass the mux's batch through.
  for (guint camera = 0; camera < 2; ++camera) {
    if (!configs[camera].stitch_input_width || !configs[camera].stitch_input_height) {
      configs[camera].stitch_input_width = settings.cameras[camera].display_width;
      configs[camera].stitch_input_height = settings.cameras[camera].display_height;
    }
  }
  // The chapters' lengths are asked ahead of the application's own first ask of them, by the paths that ask
  // forms (ChapterLengthsAhead.h). A seek's sources ask for the reading too and begin none: the one their
  // pipeline's first sources began stands, or one has run to its end.
  hm::application::amd::ChapterLengthsAhead::OfTheProcess().Begin(
      bin, hm::application::amd::ChapterPathsAsAsked(count, configs));
  return absl::OkStatus();
}

// What the side kept for a bin goes: its place in the process's pause, and the element's last reference
// where the pipeline has let it go. At a seek (`replaced`) two things stay for the source that takes the
// place: the stitcher's own, which is its pipeline's and no source's (its bin, the count at its pads, the
// watch of its turns and whether the run replays), and what the application said of the bin's waits. It
// says its pipeline's pause and a stage's two
// phases once each, when one begins and when it ends (but for a pause's end at a stop, which the side's
// graceful stop makes), of the bin and not of a source: one that holds while the source is replaced holds
// for the new source too, with its depth and with the time the last calibration phase ended, and its end
// is still to come. One said while the bin has no source is kept the same way. The process's pause is the
// run's (RunPause.h) and no part of this: the source that goes leaves it without being resumed, and what
// its place wrote here is dropped where the next source is made (MakeSources).
void ReleaseSources(NvDsSrcParentBin* bin, bool replaced) {
  // The reader the element's thread left goes to the source that is made next (LentReader.h, unit 29d): a
  // seek's new source, or the source of the pipeline the application makes next. The element is stopped
  // where sources are released: a seek's second step has joined its thread, and a pipeline that goes is at
  // NULL. An element that is still at work, or whose thread failed, lends nothing. Asked with no lock held:
  // a reader that stood in the slot ends on this thread.
  if (GstElement* stopped = ElementOf(bin)) {
    hm::application::amd::LendReaderOf(stopped);
    gst_object_unref(stopped);
  }
  GstElement* element = nullptr;
  // Where the pipeline goes, the watch of the stitcher's turns and the count at its pads end when this
  // returns, with no lock held: each removes its probes.
  std::shared_ptr<StitcherPairs> unwatched;
  std::shared_ptr<TurnedOutput> unturned;
  std::shared_ptr<CropperPairs> uncropped;
  uint64_t party = 0;
  {
    std::lock_guard lock(kept_mutex);
    const auto found = kept.find(bin);
    if (found == kept.end())
      return;
    element = found->second.element;
    party = found->second.party;
    if (replaced) {
      Kept stays;
      stays.reasons = found->second.reasons;
      stays.made_from = std::move(found->second.made_from);
      stays.stitcher_bin = found->second.stitcher_bin;
      stays.stitcher = std::move(found->second.stitcher);
      stays.turned = std::move(found->second.turned);
      stays.replays = found->second.replays;
      stays.replays_at = found->second.replays_at;
      stays.cropper_bin = found->second.cropper_bin;
      stays.cropper = std::move(found->second.cropper);
      found->second = std::move(stays);
    } else {
      unwatched = std::move(found->second.stitcher);
      unturned = std::move(found->second.turned);
      uncropped = std::move(found->second.cropper);
      kept.erase(found);
    }
  }
  // The pipeline goes, and its cropper with it: the selection's watch has nothing to watch.
  if (!replaced)
    SelectionWatch::OfTheRun().Forget();
  if (unturned)
    hm::application::amd::turned::EndForTheRun(unturned);
  unturned.reset();
  unwatched.reset();
  uncropped.reset();
  RunPause::OfTheRun().Leave(party);
  if (element)
    gst_object_unref(element);
}

// What a making said, as the application is told it: a refusal is its own sentence; anything else names the
// function it stopped.
gboolean Made(const absl::Status& made) {
  if (made.ok())
    return TRUE;
  Say(absl::IsUnimplemented(made)
          ? std::string(made.message())
          : "The cameras' source could not be made: " + std::string(made.message()) + " (create_multi_source_bin)");
  return FALSE;
}

// The nine steps of a seek over this side's sources (SeekSteps.h), with what only this side can do for
// them. A seek's source is made for a run that goes on. Before a source goes, the run's record lets go of
// the function that names it: the record holds no reference, and at a seek nothing else ends the function
// before the element. The last step waits until the new source stands in the hold the arming put it in.
hm::application::amd::SeekSteps& Steps() {
  static auto* const steps = new hm::application::amd::SeekSteps(
      {[](guint count, NvDsSourceConfig* configs, NvDsSrcParentBin* bin) -> gboolean {
         return Made(MakeSources(count, configs, bin, /*sought=*/true));
       },
       [](NvDsSrcParentBin* bin) {
         hm::application::amd::run::ForgetSource();
         ReleaseSources(bin, /*replaced=*/true);
       },
       [](NvDsSrcParentBin* bin) { cancel_uri_playlist_frame_barrier(bin); },
       [](NvDsSrcParentBin* bin) { return AwaitStanding(bin); }},
      &RunSeek::OfTheRun());
  return *steps;
}
} // namespace

namespace hm::sources {
gboolean ExactPair(const NvDsSrcParentBin* sources) {
  return sources->uri_playlist_exact_pairing_enabled;
}

gboolean HasPlaylist(const NvDsSrcParentBin* sources) {
  return sources->has_uri_playlist;
}

gboolean AllPlaylists(const NvDsSrcParentBin* sources) {
  return sources->num_bins > 0 && sources->has_uri_playlist;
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
  std::lock_guard lock(kept_mutex);
  const auto found = kept.find(sources);
  if (found == kept.end() || !found->second.element)
    return std::nullopt;
  return FrameRate{found->second.pair.numerator, found->second.pair.denominator};
}

std::vector<RecordedCamera> RecordedCameras(const NvDsSrcParentBin* sources) {
  std::vector<RecordedCamera> cameras;
  for (guint camera = 0; camera < sources->num_bins; ++camera)
    cameras.push_back({sources->bin, TRUE});
  return cameras;
}

gboolean InitialOffsetsConfigured(const NvDsSrcParentBin* sources) {
  return sources->uri_playlist_initial_offsets_configured;
}

gboolean InitialSeekPending(NvDsSrcParentBin* sources) {
  // The reader is positioned before its first pair: no seek is made afterwards. What is pending is the
  // hold of a seek's new source, which the application lets go by asking for the start positions.
  return HeldForPublication(sources);
}

gboolean RecoverFromError(NvDsSrcParentBin*, GstMessage*, const GError*, const gchar*, gboolean) {
  // A camera's error is the run's: the element starts nothing again.
  return FALSE;
}

void TearDown(NvDsSrcParentBin*) {
  // Nothing of an element is kept that the next pipeline's sources would take for their own.
}

// The nine steps of a seek: SeekSteps.h, over this side's sources.
gboolean SeekBegin(NvDsSrcParentBin* sources, SeekSkipsPad skip, gpointer data, SeekRecord* record) {
  return Steps().Begin(sources, skip, data, record);
}

void SeekFlush(NvDsSrcParentBin* sources, const SeekRecord& record) {
  Steps().Flush(sources, record);
}

gboolean SeekStop(NvDsSrcParentBin* sources) {
  return Steps().Stop(sources);
}

void SeekUnlink(NvDsSrcParentBin* sources, const SeekRecord& record) {
  Steps().Unlink(sources, record);
}

gboolean SeekRemove(NvDsSrcParentBin* sources, GstElement* pipeline) {
  return Steps().Remove(sources, pipeline);
}

gboolean SeekCreate(NvDsSrcParentBin* sources, GstElement* pipeline, guint count, NvDsSourceConfig* configs) {
  return Steps().Create(sources, pipeline, count, configs);
}

gboolean SeekConfigure(NvDsSrcParentBin* sources, NvDsStreammuxConfig* mux) {
  return Steps().Configure(sources, mux);
}

gboolean SeekLink(NvDsSrcParentBin* sources, const SeekRecord& record) {
  return Steps().Link(sources, record);
}

gboolean SeekStart(NvDsSrcParentBin* sources) {
  return Steps().Start(sources);
}
} // namespace hm::sources

gboolean create_multi_source_bin(guint count, NvDsSourceConfig* configs, NvDsSrcParentBin* bin) {
  return Made(MakeSources(count, configs, bin));
}

gboolean create_nvmultiurisrcbin_bin(guint, NvDsSourceConfig*, NvDsSrcParentBin*) {
  SayUnsupported("create_nvmultiurisrcbin_bin", "a bin of sources that are added while it runs");
  return FALSE;
}

void release_uri_playlist_generation_state(NvDsSrcParentBin* bin) {
  // The pipeline these sources were in goes down: a seek that was under way is over with it.
  RunSeek::OfTheRun().End();
  ReleaseSources(bin, /*replaced=*/false);
  // A reading of the chapters' lengths that this bin's sources began ends with them: its thread asks no
  // further chapter and is waited for, here, where no lock of the side is held (ChapterLengthsAhead.h).
  hm::application::amd::ChapterLengthsAhead::OfTheProcess().End(bin);
}

gboolean configure_uri_playlist_initial_offsets(
    NvDsSrcParentBin* bin,
    guint64 left_video_offset_ns,
    guint64 right_video_offset_ns,
    guint audio_source_id,
    guint64 start_time_ns,
    std::string* error) {
  const auto refuse = [&](const std::string& why) {
    if (error)
      *error = why;
    else
      Say(why);
    return FALSE;
  };
  GstElement* element = ElementOf(bin);
  if (!element)
    return refuse("The cameras were given a start before they were made");
  std::array<Rate, 2> rates;
  {
    std::lock_guard lock(kept_mutex);
    rates = kept[bin].rate;
  }
  // The reader plans in frames, and the configurator handed the offsets on as nanoseconds, cut at each
  // camera's own rate: the frames they were cut from (media/CutFrameOffset.h).
  std::array<double, 2> frames{};
  const std::array<guint64, 2> offsets{left_video_offset_ns, right_video_offset_ns};
  bool as_saved = true;
  for (size_t camera = 0; camera < 2; ++camera) {
    const auto found =
        hm::media::FramesOfCutOffset(offsets[camera], rates[camera].numerator, rates[camera].denominator);
    if (!found) {
      gst_object_unref(element);
      return refuse(
          "A camera's offset of " + std::to_string(offsets[camera]) + " ns is no offset in frames at " +
          std::to_string(rates[camera].numerator) + "/" + std::to_string(rates[camera].denominator));
    }
    frames[camera] = found->frames;
    as_saved = as_saved && found->millionth;
  }
  const absl::Status positioned = VaStereoSourceElement::Position(element, start_time_ns, frames);
  gst_object_unref(element);
  if (!positioned.ok())
    return refuse(std::string(positioned.message()));
  bin->uri_playlist_initial_offsets_configured = TRUE;
  // A sink's side reads where the cameras begin from the run's record.
  hm::application::amd::run::Position({start_time_ns, frames, audio_source_id});
  if (!as_saved) {
    // An offset the application saved has six decimals and comes back as it was saved. One with more,
    // written by another program or by hand, comes back as the least number of frames in its nanosecond:
    // the one place where this program and the AMD launcher can begin a camera a frame apart.
    static std::once_flag said;
    std::call_once(said, [&] {
      Say("AMD cameras: an offset of this game is no multiple of a millionth of a frame (" +
          std::to_string(left_video_offset_ns) + " ns and " + std::to_string(right_video_offset_ns) +
          " ns); the cameras begin at the least number of frames in its nanosecond.");
    });
  }
  return TRUE;
}

gboolean configure_uri_playlist_initial_position(NvDsSrcParentBin*, guint64) {
  SayUnsupported("configure_uri_playlist_initial_position", "the playlists' first position");
  return FALSE;
}

gboolean set_uri_playlist_frame_limit(NvDsSrcParentBin* bin, guint64 frames) {
  GstElement* element = ElementOf(bin);
  if (!element)
    return FALSE;
  const absl::Status bounded = VaStereoSourceElement::BoundPairs(element, frames);
  gst_object_unref(element);
  if (!bounded.ok()) {
    Say("The cameras' pairs could not be bounded: " + std::string(bounded.message()));
    return FALSE;
  }
  bin->uri_playlist_frame_limit = frames;
  return TRUE;
}

UriPlaylistFrameLimitState uri_playlist_frame_limit_state(NvDsSrcParentBin* bin, guint64* frames) {
  if (frames)
    *frames = 0;
  GstElement* element = ElementOf(bin);
  if (!element)
    return URI_PLAYLIST_FRAMES_UNBOUNDED;
  uint64_t pairs = 0;
  const auto state = VaStereoSourceElement::Limit(element, &pairs);
  gst_object_unref(element);
  // The application holds a bounded run's pairs to the pictures its outputs completed: less the batches a
  // turn made the stitcher pass over, which complete nowhere (unit 30c).
  if (const auto turned = TurnedOf(bin))
    pairs -= std::min<uint64_t>(pairs, turned->NotComing());
  if (frames)
    *frames = pairs;
  switch (state) {
    case hm::program::VaStereoPairLimit::kPending:
      return URI_PLAYLIST_FRAMES_PENDING;
    case hm::program::VaStereoPairLimit::kDelivered:
      return URI_PLAYLIST_FRAMES_DELIVERED;
    case hm::program::VaStereoPairLimit::kNone:
      break;
  }
  return URI_PLAYLIST_FRAMES_UNBOUNDED;
}

gboolean arm_uri_playlist_initial_seeks(NvDsSrcParentBin* bin, gboolean hold_for_publication) {
  // A start has nothing to arm: the reader is positioned before it reads. A seek's new source is held
  // before it starts: it takes or makes its reader and puts it at its place, and hands the graph no pair
  // until the application has published the replacement and asks for the start positions. The application
  // completes a seek on the first picture it sees after the publication; a pair that left the source
  // before that would pass unseen.
  if (hold_for_publication)
    HoldSource(bin, HoldFor::kPublication, true, 0);
  return TRUE;
}

gboolean seek_uri_playlist_initial_positions(NvDsSrcParentBin* bin) {
  // The cameras are placed already. This lets a seek's new source go, on the thread that asks, without
  // waiting for anything: the seek is over for the pipeline, and its first pair comes next.
  HoldSource(bin, HoldFor::kPublication, false, 0);
  RunSeek::OfTheRun().End();
  return TRUE;
}

guint64 uri_playlist_initial_seek_fallback_ns(NvDsSrcParentBin*) {
  return 0;
}

void cancel_uri_playlist_frame_barrier(NvDsSrcParentBin* bin) {
  // Asked from the thread that posts an error, the source's own among them: it wakes every wait of the
  // source and waits for nothing.
  if (GstElement* element = ElementOf(bin)) {
    VaStereoSourceElement::Interrupt(element);
    gst_object_unref(element);
  }
}

void stop_uri_playlist_sources_gracefully(NvDsSrcParentBin* bin) {
  // A stop ends a pause of the process first: the application does not say that the pause is over, and a
  // run whose sources are held and whose outputs are paused cannot end. Nor does it say that its pipeline
  // plays again, which a stop makes a paused one do where its graph has neither ended nor failed
  // (stop_pipeline_gracefully): the pipeline's reason ends here, or the source's wait for its last pairs
  // would be measured on a clock that stands. Then the source takes no further pair and ends its stream once
  // the pairs it took are out. The application sends its own end next and waits for the stream's, not this.
  (void)RunPause::OfTheRun().EndForStop();
  set_uri_playlist_waits_paused(bin, FALSE);
  if (GstElement* element = ElementOf(bin)) {
    VaStereoSourceElement::Finish(element, 0);
    gst_object_unref(element);
  }
}

void suspend_uri_playlist_main_context_callbacks(NvDsSrcParentBin*) {
  // This source asks nothing of the application's main context.
}

gboolean defer_uri_playlist_main_context_callbacks(NvDsSrcParentBin*) {
  return TRUE;
}

void resume_uri_playlist_main_context_callbacks(NvDsSrcParentBin*) {}

// The three reasons the application says of one bin. Each is taken at the time it is said, read under the
// lock; the source's wait reads the same clock.
void update_uri_playlist_calibration_phase(NvDsSrcParentBin* bin, gboolean active) {
  std::lock_guard lock(kept_mutex);
  const auto found = kept.find(bin);
  if (found != kept.end())
    found->second.reasons.CalibrationPhase(active, g_get_monotonic_time());
}

void update_uri_playlist_operator_selection_phase(NvDsSrcParentBin* bin, gboolean active) {
  // The selection's watch is told each edge too, with no lock of this side held: the sinks' side asks it
  // before it admits a seek (SelectionWatch.h).
  SelectionWatch::OfTheRun().Phase(active);
  std::lock_guard lock(kept_mutex);
  const auto found = kept.find(bin);
  if (found != kept.end())
    found->second.reasons.OperatorSelectionPhase(active, g_get_monotonic_time());
}

gint64 uri_playlist_calibration_idle_time_us(NvDsSrcParentBin* bin) {
  std::lock_guard lock(kept_mutex);
  const auto found = kept.find(bin);
  return found == kept.end() ? G_MAXINT64 : found->second.reasons.CalibrationIdle(g_get_monotonic_time());
}

void set_uri_playlist_waits_paused(NvDsSrcParentBin* bin, gboolean paused) {
  std::lock_guard lock(kept_mutex);
  const auto found = kept.find(bin);
  if (found != kept.end())
    found->second.reasons.PausePipeline(paused, g_get_monotonic_time());
}

void set_uri_playlist_process_paused(gboolean paused) {
  // The desktop is about to stop the process, or the process goes on. The sources are held and the
  // outputs paused, or the other way round (RunPause.h). The question has no answer to give: a party that
  // could not be paused or resumed has said so itself, as an error of its element.
  (void)RunPause::OfTheRun().Process(paused);
}

gboolean exercise_uri_playlist_schedule_suspend_race_for_test(NvDsSrcParentBin*, guint, guint) {
  SayUnsupported("exercise_uri_playlist_schedule_suspend_race_for_test", "a test's race in the playlists' callbacks");
  return FALSE;
}

gboolean queue_uri_playlist_switch_callback_for_test(NvDsSrcParentBin*, guint, guint) {
  SayUnsupported("queue_uri_playlist_switch_callback_for_test", "a test's switch of a playlist");
  return FALSE;
}

// The recording's reader, begun ahead of the source that takes it (ReaderAhead.h, unit 24c): what it is
// begun from. Each part that a making of sources reads too is read by that making's own function above
// (PrepareToRead, ReadCamera, SetDecoders, TenBitStitch, ChapterFile), so that the reader a step of model
// preparation begins is the reader the launch's first source would make.
namespace hm::application::amd::ahead {

bool operator==(const Asked& a, const Asked& b) {
  return a.chapters == b.chapters && a.ten_bit == b.ten_bit && a.offsets_ns == b.offsets_ns;
}

namespace {
// A section's switch as the application's configurator writes one: the number 1, or 0, and off where the
// section has none. Nothing for any other value.
std::optional<bool> Switch(const YAML::Node& section) {
  const YAML::Node flag = section["enable"];
  if (!flag.IsDefined())
    return false;
  if (!flag.IsScalar())
    return std::nullopt;
  if (flag.Scalar() == "1")
    return true;
  if (flag.Scalar() == "0")
    return false;
  return std::nullopt;
}

// One offset of the stitcher's section: nought where the section has none, the number where it is a whole
// one, and nothing for anything else.
std::optional<uint64_t> Offset(const YAML::Node& stitcher, const char* key) {
  const YAML::Node value = stitcher[key];
  if (!value.IsDefined())
    return 0;
  if (!value.IsScalar())
    return std::nullopt;
  const std::string& text = value.Scalar();
  if (text.empty() || text.size() > 19 || text.find_first_not_of("0123456789") != std::string::npos)
    return std::nullopt;
  return std::stoull(text);
}
} // namespace

std::optional<Asked> AskedOfDocument(const YAML::Node& pipeline) {
  if (!pipeline.IsDefined() || !pipeline.IsMap())
    return std::nullopt;
  // The sources the application's parser will take, in the document's order: every section whose name
  // begins `source`, each that is enabled a source of the pipeline (parse_config_yaml). The configurator's
  // are `source0` and `source1`, and a reader is begun for those two alone.
  std::vector<std::pair<std::string, YAML::Node>> sources;
  for (const auto& entry : pipeline) {
    if (!entry.first.IsScalar())
      return std::nullopt;
    const std::string name = entry.first.Scalar();
    if (name.rfind("source", 0) != 0)
      continue;
    if (!entry.second.IsMap())
      return std::nullopt;
    const auto on = Switch(entry.second);
    if (!on)
      return std::nullopt;
    if (*on)
      sources.emplace_back(name, entry.second);
  }
  if (sources.size() != 2 || sources[0].first != "source0" || sources[1].first != "source1")
    return std::nullopt;
  Asked asked;
  for (size_t camera = 0; camera < 2; ++camera) {
    const YAML::Node& source = sources[camera].second;
    // The configurator's list: a sequence of `file://` and an absolute path each, which the parser joins
    // as they stand and a making splits again (Chapters). The list's other spelling, a list in one text,
    // a path the parser would complete and an entry a making would cut in two are another document's.
    const YAML::Node list = source["uri-list"];
    if (source["uri_list"].IsDefined() || !list.IsDefined() || !list.IsSequence() || list.size() == 0)
      return std::nullopt;
    for (const auto& item : list) {
      if (!item.IsScalar())
        return std::nullopt;
      const std::string& chapter = item.Scalar();
      if (chapter.rfind("file:///", 0) != 0 || chapter.find(';') != std::string::npos)
        return std::nullopt;
      asked.chapters[camera].push_back(ChapterFile(chapter));
    }
  }
  const YAML::Node stitcher = pipeline["hmstitcher"];
  if (!stitcher.IsDefined() || !stitcher.IsMap())
    return std::nullopt;
  if (const auto on = Switch(stitcher); !on || !*on)
    return std::nullopt;
  // The depth: the stitcher's properties as the application's parser keeps them, by the parser's own
  // function. It is asked of a map of plain values alone: of anything else the parser has words to say, and
  // nothing is said here.
  hm::gst::PluginProperties properties;
  if (const YAML::Node group = stitcher["properties"]; group.IsDefined()) {
    if (!group.IsMap())
      return std::nullopt;
    for (const auto& property : group)
      if (!property.first.IsScalar() || !property.second.IsScalar())
        return std::nullopt;
    if (!hm::gst::append_plugin_properties_from_yaml(stitcher, "properties", &properties))
      return std::nullopt;
  }
  const auto ten_bit = TenBitStitch(properties);
  if (!ten_bit.ok())
    return std::nullopt;
  asked.ten_bit = *ten_bit;
  // The two offsets, under the names the configurator writes them by. The parser also takes each with
  // underscores: a section that spells one so is another document's.
  for (const auto& entry : stitcher) {
    if (!entry.first.IsScalar())
      return std::nullopt;
    std::string name = entry.first.Scalar();
    const std::string written = name;
    std::replace(name.begin(), name.end(), '_', '-');
    if ((name == "left-frame-offset-ns" || name == "right-frame-offset-ns") && written != name)
      return std::nullopt;
  }
  const auto left = Offset(stitcher, "left-frame-offset-ns");
  const auto right = Offset(stitcher, "right-frame-offset-ns");
  if (!left || !right)
    return std::nullopt;
  asked.offsets_ns = {*left, *right};
  return asked;
}

absl::StatusOr<Asked> AskedOfConfiguration(const NvDsSourceConfig* sources, const HmStitcherConfig& stitcher) {
  Asked asked;
  for (size_t camera = 0; camera < 2; ++camera)
    asked.chapters[camera] = Chapters(sources[camera]);
  const auto ten_bit = TenBitStitch(stitcher);
  if (!ten_bit.ok())
    return ten_bit.status();
  asked.ten_bit = *ten_bit;
  asked.offsets_ns = {stitcher.left_frame_offset_ns, stitcher.right_frame_offset_ns};
  return asked;
}

std::optional<uint64_t> PlaceAsked(
    const YAML::Node& resolved,
    const YAML::Node& pipeline,
    const std::optional<Plays>& plays) {
  // The start-up keeps a start for Program's playback line and a job's, and for no other line.
  if (!plays || !resolved.IsDefined() || !pipeline.IsDefined() || !pipeline.IsMap())
    return std::nullopt;
  try {
    // A pass of a mask's preparation begins at the mask's own time or at the alignment's, and a graph that
    // only retains a plan's frames plays nothing: neither is begun for.
    const auto pass = calibration::PreparationPass(resolved);
    const auto retains = calibration::RetainsFrames(resolved);
    if (!pass.ok() || !retains.ok() || *pass || *retains)
      return std::nullopt;
    // The start: the line's, or the document's `playback.start_seconds`, by the application's arithmetic
    // (PipelineApp.cpp: the playback's defaults).
    uint64_t start = 0;
    if (plays->start_ns) {
      start = *plays->start_ns;
    } else {
      const YAML::Node playback = resolved["playback"];
      if (!playback.IsDefined() || !playback.IsMap())
        return std::nullopt;
      const double seconds = playback["start_seconds"].as<double>();
      if (!std::isfinite(seconds) || seconds < 0 ||
          static_cast<long double>(seconds) * GST_SECOND > std::numeric_limits<int64_t>::max())
        return std::nullopt;
      start = static_cast<uint64_t>(static_cast<long double>(seconds) * GST_SECOND);
    }
    const auto reference = calibration::ReferenceTime(resolved);
    if (!reference.ok())
      return std::nullopt;
    // The graph calibrates where the application has issued it a calibration run's generation.
    bool calibrates = false;
    if (const YAML::Node stitcher = pipeline["hmstitcher"]; stitcher.IsDefined() && stitcher.IsMap()) {
      if (const YAML::Node settings = stitcher["private-properties"]; settings.IsDefined() && settings.IsMap()) {
        const YAML::Node generation = settings["calibration-run-generation"];
        if (generation.IsDefined() && !generation.IsNull()) {
          if (!generation.IsScalar())
            return std::nullopt;
          calibrates = !generation.Scalar().empty();
        }
      }
    }
    // A reference counted from the recording's end is resolved from the chapters' lengths, where the
    // application makes its pipelines: not foretold.
    if (calibrates && *reference < 0)
      return std::nullopt;
    return hm::pipeline_internal::stitch_frame_initial_position(start, *reference, calibrates, /*rewind_complete=*/false);
  } catch (const std::exception&) {
    return std::nullopt;
  }
}

std::optional<Plan> PlanReader(const YAML::Node& resolved, const YAML::Node& pipeline) {
  const auto asked = AskedOfDocument(pipeline);
  if (!asked)
    return std::nullopt;
  const auto place = PlaceAsked(resolved, pipeline, KeptPlays());
  if (!place)
    return std::nullopt;
  const auto amd = hm::program::ResolveAmdProgramSettings(resolved);
  if (!amd.ok() || !PrepareToRead(*amd).ok())
    return std::nullopt;
  Plan plan;
  plan.place = *place;
  for (size_t camera = 0; camera < 2; ++camera) {
    auto& made = plan.settings.cameras[camera];
    made.chapters = asked->chapters[camera];
    Rate rate;
    hm::program::VaStereoChapterIdentities headers;
    if (!ReadCamera(*amd, camera, &made, &rate, &headers).ok())
      return std::nullopt;
    // The camera's offset in frames, as a start is told it (configure_uri_playlist_initial_offsets): the
    // frames it was cut from, at the camera's own rate. Where the application tells its sources no start,
    // which is where the start and both offsets are nought, the source's offsets are nought too, and so
    // are these.
    const auto frames = hm::media::FramesOfCutOffset(asked->offsets_ns[camera], rate.numerator, rate.denominator);
    if (!frames)
      return std::nullopt;
    plan.frame_offsets[camera] = frames->frames;
  }
  SetDecoders(*amd, asked->ten_bit, &plan.settings);
  return plan;
}

Ahead<hm::program::VaStereoLentReader>::Work OpenCameras(const Plan& plan) {
  // The device's render node is asked here, by whoever begins the making: it is what the opening asks of
  // the GPU's runtime, and the making's thread then asks that runtime nothing. No work where the device
  // has none: the source that follows says so in its own words.
  const auto node = hm::program::VaStereoRenderNode(plan.settings.gpu_id);
  if (!node.ok())
    return nullptr;
  return OpenedThenPlaced<hm::program::VaStereoLentReader>(
      [plan, node = *node]() -> std::optional<hm::program::VaStereoLentReader> {
        // As a source's thread opens its cameras (program/VaStereoSourceElement.cpp, Play): the reader's
        // configuration, every chapter's identity, the reader. But for the stop: a source's opening is cut
        // where its element is interrupted, and this one is not cut. A read of a chapter's header that is
        // cut makes FFmpeg say that the file has no header, and a making says nothing; a stop waits for
        // the opening under way instead (ReaderAhead.h).
        const auto config = hm::program::VaStereoReaderConfig(plan.settings, node, plan.frame_offsets);
        auto opened = hm::program::OpenVaStereoReader(config, [] { return false; });
        if (!opened.ok())
          return std::nullopt;
        // A camera that plays at another rate than its chapter's header gave is the source's to refuse,
        // in its own words: nothing is lent.
        if (!hm::program::VaStereoRatesAre(*opened->reader, plan.settings).ok())
          return std::nullopt;
        return std::move(*opened);
      },
      // A making that is stopped ends what it had opened, on its own thread, as a source's does: at the
      // process's end too, where a reader left as it is would still be decoding while the process's
      // libraries go (ReaderAhead.cpp).
      [place = plan.place](hm::program::VaStereoLentReader& opened, AheadStop& stop) {
        hm::gpu::VaStereoVideo* const reader = opened.reader.get();
        const absl::Status placed = stop.During([reader] { reader->Cancel(); }, [&] { return reader->Seek(place); });
        if (stop.Asked())
          return false;
        if (placed.ok()) {
          opened.placed = place;
          return true;
        }
        // A place past the recording is refused before a camera is touched: the reader is whole and
        // stands nowhere, and the source that takes it finds that place itself. Any other failure has
        // retired it.
        return absl::IsOutOfRange(placed);
      });
}

bool Begin(const YAML::Node& resolved, const YAML::Node& pipeline, const Opener& opener) {
#ifdef HSTREAM_CONFIGURATOR_GUARD
  // The capture of the configurator's document makes no graph and no decoder.
  (void)resolved;
  (void)pipeline;
  (void)opener;
  return false;
#else
  if (!opener)
    return false;
  const auto plan = PlanReader(resolved, pipeline);
  if (!plan)
    return false;
  auto work = opener(*plan);
  if (!work)
    return false;
  return BeginWork(std::move(work), plan->settings.operation_timeout);
#endif
}

} // namespace hm::application::amd::ahead

// What the run says of an epoch's command that stands first in its input (EpochGate.h, unit 30p).
hm::application::amd::epoch::Answer hm::application::amd::epoch::AskTheRun() {
  // A graph that still calibrates: what leaves its reader does not end an epoch's wait (EpochGate.h). Which
  // graph that is, is the record its sources began it with: one that prepares a calibration and is retired
  // for it, for as long as it is there; one that calibrates and is kept, until its stitcher has handed on an
  // output, which it does when its calibration is complete. The count at the stitcher's pads is asked with
  // no lock of this side held.
  {
    bool retired = false, is_kept = false;
    std::shared_ptr<StitcherPairs> kept_stitcher;
    int64_t operation_us = 0;
    {
      std::lock_guard lock(kept_mutex);
      for (const auto& [bin, record] : kept) {
        (void)bin;
        if (!record.element || (record.record != Record::kPrepares && record.record != Record::kKept))
          continue;
        operation_us = static_cast<int64_t>(record.operation / GST_USECOND);
        if (record.record == Record::kPrepares) {
          retired = true;
          break;
        }
        is_kept = true;
        kept_stitcher = record.stitcher;
      }
    }
    if (retired || (is_kept && (!kept_stitcher || kept_stitcher->HandedOn() == 0)))
      return {true, operation_us};
  }
  // The run's watch, from its graph's first event on: whether a frame has its mask still to read.
  if (const std::shared_ptr<TurnedOutput> watch = hm::application::amd::turned::OfTheRun())
    return {watch->Unread(), watch->OperationUs()};
  // No watch of the run's. A graph's first event puts the graph's watch into its bin's record a moment before
  // the run is given it (WatchTheStitcher): that watch answers for that moment. A graph that is built and
  // has taken no event has put out no frame: where it has a stitcher and a mask's reader and replays no
  // recording, its first frame has its mask to read, and an epoch let through now could be set behind that
  // frame's pair. A graph without either has nothing to wait for.
  std::shared_ptr<TurnedOutput> of_a_record;
  {
    std::lock_guard lock(kept_mutex);
    for (const auto& [bin, record] : kept) {
      (void)bin;
      if (!record.element)
        continue;
      if (record.turned) {
        of_a_record = record.turned;
        break;
      }
      if (!record.stitcher && !record.replays && record.stitcher_bin && record.stitcher_bin->elem_hmstitcher &&
          record.reader_bin && record.reader_bin->elem_dsfieldmask)
        return {true, static_cast<int64_t>(record.operation / GST_USECOND)};
    }
  }
  if (of_a_record)
    return {of_a_record->Unread(), of_a_record->OperationUs()};
  return {};
}
