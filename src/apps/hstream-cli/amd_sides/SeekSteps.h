#pragma once

#include <gst/gst.h>

#include <functional>

#include "absl/status/status.h"
#include "src/apps/apps-common/ApplicationSources.h"
#include "src/apps/hstream-cli/amd_sides/RunSeek.h"

// The replacement of the sources at a seek, for AMD: the nine steps the application's seek asks of the
// sources' seam (ApplicationSources.h), over the one element an AMD stage's sources are.
//
// NVIDIA's steps replace a bin of sources under a pipeline that stays (deepstream_seek.cpp). These do the
// same with the stereo source element (program/VaStereoSourceElement.h), which plays once: the element
// that stands is flushed behind, stopped, unlinked and removed, and a new one is made as a start makes it,
// linked where the old one was and started. A reader is worked with on its element's own thread alone: no
// step reads or places one. Stopping the old element joins its thread, which leaves its reader with the
// element where it ended in order or was interrupted; the sources' side takes that reader where it lets
// go of the old source (step 4) and gives it to the element it makes next (step 5), and starting the new
// element starts the thread that places it (LentReader.h, unit 29d). A reader that was not left, or that
// is not the new source's, is not used: the new thread makes its own, once the other is gone. The last
// step waits for that thread where the sources' side holds the new source back: until the source stands
// in its hold, its reader at its place. So the reader's placing, and its making where there is none to
// take, is part of the replacement, as the making of NVIDIA's decoders is, and what the application then
// waits for, under an allowance of its own, is the first picture's way alone.
//
// What the steps add to NVIDIA's is what an AMD run's outputs need. Each output plays in a pipeline of its
// own behind the graph, so the flush is announced to them first (RunSeek.h): one number is made for the
// seek, the outputs begin the seek under it, and the flush's two events carry it. When the second of the
// two has been sent, the outputs are told that the flush is over.
//
// Each step is a function of the bin the application hands the seam, which the sources' side fills as
// NVIDIA's does: `bin`, the element, and `streammux`, its mux. The sources' side gives the four things
// only it can do (SeekOwner). The steps are called in the application's order, on its seek worker, one seek
// at a time: nothing here is guarded for more. A step that returns FALSE has failed, has said why on the
// standard error and has undone nothing; the application then ends the run.
// docs/gpu-backend-one-application-plan.md, units 29 and 29d.
struct NvDsSourceConfig;
struct NvDsSrcParentBin;
struct NvDsStreammuxConfig;

namespace hm::application::amd {

// What the steps ask of the sources' side.
struct SeekOwner {
  // Makes sources from the launch's `count` configurations as a start makes them, for a pipeline whose
  // run goes on: fills the bin. The element is new, stopped and in no pipeline. FALSE: it could not, and
  // has said why.
  std::function<gboolean(guint count, NvDsSourceConfig* configs, NvDsSrcParentBin* sources)> make;
  // Lets go of what the side keeps of the bin's sources: the pipeline has given them up.
  std::function<void(NvDsSrcParentBin* sources)> release;
  // Ends every wait of the bin's sources. They deliver nothing more.
  std::function<void(NvDsSrcParentBin* sources)> interrupt;
  // Waits until the bin's new source, which has just been started, is ready to be let go: where the side
  // holds it back, until it stands in that hold. OK: it stands, nothing holds it, or its thread has ended:
  // a failed source posts its element's error right behind the wake that ends this wait. A status: it does not stand
  // after as long as the side gives it, with what did not stand. A side that gives none is not waited for.
  std::function<absl::Status(NvDsSrcParentBin* sources)> ready;
};

class SeekSteps {
 public:
  // `outputs` is where the run's outputs meet the seek. It outlives the steps.
  SeekSteps(SeekOwner owner, RunSeek* outputs);

  // Step 1, what the sources feed: each pad of the element that feeds a pad, but for the ones `skip`
  // answers for. FALSE where there is no element, where it feeds nothing, or where it feeds through a pad
  // that is not the one that carries the pictures: an AMD source has no other.
  gboolean Begin(
      NvDsSrcParentBin* sources,
      hm::sources::SeekSkipsPad skip,
      gpointer data,
      hm::sources::SeekRecord* record);

  // Step 2, before the application pauses its pipeline. In this order: the run's outputs begin the seek
  // under a number made here; each pad the sources feed is sent the start of a flush under that number;
  // the sources' own waits are ended. An output without which the run does not go on and that could not
  // begin is said here, and Stop() fails for it: this step cannot.
  void Flush(NvDsSrcParentBin* sources, const hm::sources::SeekRecord& record);

  // Step 2, once the pipeline is paused: the element stops, which joins its thread; the thread leaves its
  // reader with the element, or ends it where it failed.
  gboolean Stop(NvDsSrcParentBin* sources);

  // Step 3: the element no longer feeds the pads of the record.
  void Unlink(NvDsSrcParentBin* sources, const hm::sources::SeekRecord& record);

  // Step 4: `pipeline` gives the element up, the sources' side lets go of what it keeps, and the bin is
  // zeros. FALSE where the pipeline does not hold the element; nothing is let go then.
  gboolean Remove(NvDsSrcParentBin* sources, GstElement* pipeline);

  // Step 5, create: the sources' side makes new sources, and `pipeline` takes their element.
  gboolean Create(NvDsSrcParentBin* sources, GstElement* pipeline, guint count, NvDsSourceConfig* configs);

  // Step 5, once they are made: the mux is given the launch's settings, where the launch gave any, as at
  // a start.
  gboolean Configure(NvDsSrcParentBin* sources, NvDsStreammuxConfig* mux);

  // Step 5, link: the new element feeds each pad of the record, and that pad is sent the end of the flush
  // under the seek's number, with the running time started again and the word that the camera the play
  // tracker follows stays. Then the run's outputs are told that the flush is over.
  gboolean Link(NvDsSrcParentBin* sources, const hm::sources::SeekRecord& record);

  // Step 6: the new element takes its pipeline's state, which starts its thread; the step waits until the
  // sources' side says the source is ready; and the element then says on the pipeline's bus that its start
  // can be asked for, in the application message NVIDIA's sources say it with: the application asks the
  // sources' pending question for that message whatever else it waits for. FALSE where the element cannot
  // be started, and where it is not ready in the side's time: nothing is said on the bus then.
  gboolean Start(NvDsSrcParentBin* sources);

  // The number of the seek whose flush Flush() started last, and GST_SEQNUM_INVALID before any.
  guint32 sequence() const {
    return sequence_;
  }

 private:
  SeekOwner owner_;
  RunSeek* outputs_;
  guint32 sequence_ = GST_SEQNUM_INVALID;
  // What the outputs answered when the seek began.
  absl::Status began_;
};

} // namespace hm::application::amd
