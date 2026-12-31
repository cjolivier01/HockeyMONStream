#pragma once

#include <gst/gst.h>

#include <cstdint>
#include <mutex>

// Whether the scoreboard's selection is pending in the run's pipeline: the one question the sinks' side asks
// before it admits a seek (sink_type_admits_seek).
//
// The shared cropper opens the selector itself, on the worker that hands its pictures on, and holds its
// process lock for as long as the page stands: up to the selector's half an hour. A seek that is taken then
// sends its flush into the cropper, where the seek's worker waits for the operator; the application says
// that the seek failed when its own time has run out, and the run ends once the operator has answered. So
// no seek is admitted while a selection is pending, and the watch says when one is, from what an AMD side
// can see without a line of the application's:
//
// - The page is open. The application tells the sources' seam where the operator's selection phase begins
//   and ends (update_uri_playlist_operator_selection_phase, from the bus's synchronous handler, on the
//   cropper's worker), and the side hands each on (Phase). And the cropper says so itself, by its readable
//   `waiting-for-user-input`, which it sets before it posts the phase's message.
// - The first picture is still owed, in a launch the start-up saw ask for corners at its first picture
//   (ScoreboardLaunch.h): from the making of a pipeline's sources until a picture has come out. Before its
//   page is said, the cropper holds its lock over that picture already: it reads the game and, where the
//   game has no stitched snapshot, saves one.
//
// What it cannot see is a request. The cropper's `scoreboard-reselect` is a write-only property, for which
// no notification is raised, and the cropper keeps a request to itself until the next picture reaches it.
// A seek that is read in between (one picture's time at the run's rate; longer where the cropper saves a
// snapshot first) is admitted and meets the page, with the end told above. The AMD launcher, which holds a
// request from the accepted command on, refuses that seek. Nor does it see a game whose corners only the
// configurator retires before the page is said: such a launch is one the start-up took for a playback.
//
// One watch for the run: an AMD stage has one pipeline. Any thread may ask and tell; nothing here waits.
// docs/gpu-backend-one-application-plan.md, unit 30d.
namespace hm::application::amd {

class SelectionWatch {
 public:
  static SelectionWatch& OfTheRun();

  // A pipeline's sources are made, which the application makes before the rest of its pipeline: whatever
  // was told of the pipeline before is forgotten, its cropper with it. `asks_at_first_picture`: the
  // pipeline will have a cropper, and the start-up saw the launch ask for corners at its first picture.
  // Said by the sources' side where it makes a pipeline's source; not at a seek, which keeps the pipeline
  // and its cropper.
  void Begin(bool asks_at_first_picture);
  // The pipeline is built: its cropper, or nothing where it has none (a stitched playback, a pass of a
  // calibration). The cropper is not kept alive: once it is gone the watch reads nothing of it. Said by the
  // sources' side at its source's first event, before a picture reaches the cropper.
  void Cropper(GstElement* cropper);
  // The pipeline goes: nothing is watched and nothing is owed.
  void Forget();

  // The operator's selection phase began (`active`) or ended. Phases nest: a selection is open until the
  // phase that began first has ended. An end without a beginning is nothing.
  void Phase(bool active);

  enum class Pending {
    kNone,
    // The selector's page is open, or the cropper has begun a selection.
    kOpen,
    // The launch asks at its first picture, and none has come out yet.
    kFirstPicture,
  };
  // What is pending now. `pictures_out`: how many pictures of the run have come out (run::PicturesOut). The
  // first picture is owed until this is asked once with a picture out, and never again for this pipeline:
  // a seek's new run of pairs counts its pictures from nought, and a seek is taken only once this has
  // answered that nothing is pending.
  Pending Now(uint64_t pictures_out);

  // Why a seek is not taken, as a line for the launch's log; nothing for kNone.
  static const char* WhyNoSeek(Pending pending);

 private:
  SelectionWatch();

  std::mutex mutex_;
  GWeakRef cropper_;
  // Counts the pipelines the watch was given: what was read of one's cropper is not taken for the next's.
  uint64_t pipeline_ = 0;
  bool first_owed_ = false;
  unsigned depth_ = 0;
};

} // namespace hm::application::amd
