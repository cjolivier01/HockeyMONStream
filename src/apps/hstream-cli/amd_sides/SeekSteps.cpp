// The replacement of the sources at a seek, for AMD (SeekSteps.h): the nine steps over the stereo source
// element. Each step stands beside NVIDIA's of the same name in deepstream_seek.cpp, and does what that
// one does where an AMD source has the same thing; what differs is said at the step.
// docs/gpu-backend-one-application-plan.md, unit 29.
#include "src/apps/hstream-cli/amd_sides/SeekSteps.h"

#include <string>
#include <utility>

#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "hstream/src/apps/apps-common/deepstream_streammux.h"

namespace hm::application::amd {
namespace {
// The pad that carries the pictures, which is the one pad an AMD source has.
constexpr char kPictures[] = "src";

// An event of the seek's flush, sent to a pad the sources feed under the seek's number.
gboolean Send(GstPad* peer, GstEvent* event, guint32 sequence) {
  if (sequence != GST_SEQNUM_INVALID)
    gst_event_set_seqnum(event, sequence);
  return gst_pad_send_event(peer, event);
}
} // namespace

SeekSteps::SeekSteps(SeekOwner owner, RunSeek* outputs) : owner_(std::move(owner)), outputs_(outputs) {}

gboolean SeekSteps::Begin(
    NvDsSrcParentBin* sources,
    hm::sources::SeekSkipsPad skip,
    gpointer data,
    hm::sources::SeekRecord* record) {
  // A seek begins: nothing of the one before it stands.
  sequence_ = GST_SEQNUM_INVALID;
  began_ = absl::OkStatus();
  if (!sources->bin) {
    g_printerr("Source seek found no cameras' source to replace\n");
    return FALSE;
  }
  GstIterator* iterator = gst_element_iterate_src_pads(sources->bin);
  GValue item = G_VALUE_INIT;
  while (gst_iterator_next(iterator, &item) == GST_ITERATOR_OK) {
    auto* pad = GST_PAD(g_value_get_object(&item));
    if (skip && skip(pad, data)) {
      g_value_reset(&item);
      continue;
    }
    // No pad of an AMD source carries a source's sound: a launch's sound is read beside the cameras.
    if (GstPad* peer = gst_pad_get_peer(pad))
      record->links.push_back({GST_PAD_NAME(pad), peer, -1});
    g_value_reset(&item);
  }
  g_value_unset(&item);
  gst_iterator_free(iterator);
  if (record->links.empty()) {
    g_printerr("Source seek found that the cameras' source feeds nothing\n");
    return FALSE;
  }
  for (const auto& link : record->links) {
    if (link.name != kPictures) {
      g_printerr(
          "Source seek found the cameras' source feeding through %s, which carries no pictures\n", link.name.c_str());
      return FALSE;
    }
  }
  return TRUE;
}

void SeekSteps::Flush(NvDsSrcParentBin* sources, const hm::sources::SeekRecord& record) {
  // The outputs first: each retires its work on the old place, and counts no picture of it after that.
  // Then the graph is flushed under the same number, which is how an output tells the new place's
  // pictures. Then the source's own waits are ended, as NVIDIA's are: what the graph holds of the old
  // surfaces has to be let go before the source that made them can stop.
  sequence_ = gst_util_seqnum_next();
  began_ = outputs_->Begin(sequence_);
  if (!began_.ok())
    g_printerr("Source seek could not begin at the run's outputs: %s\n", std::string(began_.message()).c_str());
  for (const auto& link : record.links)
    Send(link.peer, gst_event_new_flush_start(), sequence_);
  owner_.interrupt(sources);
}

gboolean SeekSteps::Stop(NvDsSrcParentBin* sources) {
  // Said where it happened, in the step before, which cannot fail.
  if (!began_.ok())
    return FALSE;
  if (!sources->bin || gst_element_set_state(sources->bin, GST_STATE_NULL) == GST_STATE_CHANGE_FAILURE) {
    g_printerr("Source seek could not stop the cameras' source\n");
    return FALSE;
  }
  // The element's own change of state has joined its thread, which left its reader with the element or
  // ended it (unit 29d): this step has no decoder to release, as NVIDIA's step has. The reader that was
  // left is the sources' side's to carry to the new source, where it lets go of this one.
  return TRUE;
}

void SeekSteps::Unlink(NvDsSrcParentBin* sources, const hm::sources::SeekRecord& record) {
  if (!sources->bin)
    return;
  for (const auto& link : record.links) {
    GstPad* pad = gst_element_get_static_pad(sources->bin, link.name.c_str());
    if (pad) {
      gst_pad_unlink(pad, link.peer);
      gst_object_unref(pad);
    }
  }
}

gboolean SeekSteps::Remove(NvDsSrcParentBin* sources, GstElement* pipeline) {
  if (!sources->bin || GST_OBJECT_PARENT(sources->bin) != GST_OBJECT(pipeline) ||
      !gst_bin_remove(GST_BIN(pipeline), sources->bin)) {
    g_printerr("Source seek could not take the cameras' source out of its pipeline\n");
    return FALSE;
  }
  owner_.release(sources);
  *sources = {};
  return TRUE;
}

gboolean SeekSteps::Create(NvDsSrcParentBin* sources, GstElement* pipeline, guint count, NvDsSourceConfig* configs) {
  // What cannot be made is said by whoever makes it.
  if (!owner_.make(count, configs, sources))
    return FALSE;
  if (!sources->bin || !gst_bin_add(GST_BIN(pipeline), sources->bin)) {
    g_printerr("Source seek could not put the new cameras' source into its pipeline\n");
    return FALSE;
  }
  return TRUE;
}

gboolean SeekSteps::Configure(NvDsSrcParentBin* sources, NvDsStreammuxConfig* mux) {
  // An AMD source asks nothing of the application's main context, so there is nothing to hold back, and
  // NVIDIA's test hook of that holding is not read.
  if (mux->is_parsed && !set_streammux_properties(mux, sources->streammux)) {
    g_printerr("Source seek could not give the new cameras' mux the launch's settings\n");
    return FALSE;
  }
  return TRUE;
}

gboolean SeekSteps::Link(NvDsSrcParentBin* sources, const hm::sources::SeekRecord& record) {
  for (const auto& link : record.links) {
    GstPad* pad = sources->bin ? gst_element_get_static_pad(sources->bin, link.name.c_str()) : nullptr;
    const bool linked = pad && gst_pad_link(pad, link.peer) == GST_PAD_LINK_OK;
    if (pad)
      gst_object_unref(pad);
    if (!linked) {
      g_printerr("Source seek could not restore link %s\n", link.name.c_str());
      return FALSE;
    }
    GstEvent* flush = gst_event_new_flush_stop(TRUE);
    gst_structure_set(
        gst_event_writable_structure(flush), "hstream-preserve-playtracker", G_TYPE_BOOLEAN, TRUE, nullptr);
    if (!Send(link.peer, flush, sequence_)) {
      g_printerr("Source seek flush was rejected by link %s\n", link.name.c_str());
      return FALSE;
    }
  }
  // Every pad the sources feed has taken the flush's end: a picture from here on is the new place's.
  outputs_->Flushed();
  return TRUE;
}

gboolean SeekSteps::Start(NvDsSrcParentBin* sources) {
  if (!sources->bin || !gst_element_sync_state_with_parent(sources->bin)) {
    g_printerr("Source seek could not start the new cameras' source\n");
    return FALSE;
  }
  // The element's thread has started and places the reader it was given, or makes its own. The step waits
  // for it here, where the sources' side holds the source back, so that the application publishes a source
  // that has only to be let go.
  if (owner_.ready) {
    if (const absl::Status stands = owner_.ready(sources); !stands.ok()) {
      g_printerr("Source seek's new cameras' source is not ready: %s\n", std::string(stands.message()).c_str());
      return FALSE;
    }
  }
  gst_element_post_message(
      sources->bin,
      gst_message_new_application(
          GST_OBJECT(sources->bin), gst_structure_new_empty("hstream-uri-playlist-initial-seek-ready")));
  return TRUE;
}

} // namespace hm::application::amd
