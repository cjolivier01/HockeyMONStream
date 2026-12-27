// NVIDIA's side of a seek: the nine functions by which the application's seek replaces its
// sources (ApplicationSources.h), and which sinks a seek may run under (deepstream_sinks.h).
//
// Each function is the lines the application's seek ran itself, on the source bin that
// deepstream_source_bin.cpp fills, in the order it ran them. The application still pauses its
// pipeline between SeekFlush() and SeekStop(), and what it retires, positions and starts around
// the other steps is its own.
#include "src/apps/apps-common/ApplicationSources.h"

#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "hstream/src/apps/apps-common/deepstream_streammux.h"
#include "hstream/src/libs/common/pipeline_utils.h" // For gst_element_request_pad_simple on jetson

#include <string>

namespace hm::sources {

gboolean SeekBegin(NvDsSrcParentBin* sources, SeekSkipsPad skip, gpointer data, SeekRecord* record) {
  GstIterator* iterator = gst_element_iterate_src_pads(sources->bin);
  GValue item = G_VALUE_INIT;
  while (gst_iterator_next(iterator, &item) == GST_ITERATOR_OK) {
    auto* pad = GST_PAD(g_value_get_object(&item));
    if (skip(pad, data)) {
      g_value_reset(&item);
      continue;
    }
    GstPad* peer = gst_pad_get_peer(pad);
    if (peer) {
      int audio_source = -1;
      GstPad* target = GST_PAD(gst_object_ref(pad));
      while (GST_IS_GHOST_PAD(target)) {
        GstPad* next = gst_ghost_pad_get_target(GST_GHOST_PAD(target));
        gst_object_unref(target);
        target = next;
        if (!target)
          break;
      }
      if (target) {
        for (guint i = 0; i < sources->num_bins; ++i) {
          if (GST_OBJECT_PARENT(target) == GST_OBJECT(sources->sub_bins[i].uri_audio_tee))
            audio_source = static_cast<int>(i);
        }
        gst_object_unref(target);
      }
      record->links.push_back({GST_PAD_NAME(pad), peer, audio_source});
    }
    g_value_reset(&item);
  }
  g_value_unset(&item);
  gst_iterator_free(iterator);
  if (record->links.empty())
    return FALSE;
  for (const auto& link : record->links) {
    if (link.name != "src" && link.audio_source < 0)
      return FALSE;
  }
  return TRUE;
}

void SeekFlush(NvDsSrcParentBin* sources, const SeekRecord& record) {
  // Flush downstream before joining decoders: queued GPU work and sink clock
  // waits must release the old surfaces before the source pool can retire.
  for (const auto& link : record.links)
    gst_pad_send_event(link.peer, gst_event_new_flush_start());
  cancel_uri_playlist_frame_barrier(sources);
}

gboolean SeekStop(NvDsSrcParentBin* sources) {
  if (gst_element_set_state(sources->bin, GST_STATE_NULL) == GST_STATE_CHANGE_FAILURE)
    return FALSE;
  release_stopped_uri_playlist_decoders(sources);
  return TRUE;
}

void SeekUnlink(NvDsSrcParentBin* sources, const SeekRecord& record) {
  for (const auto& link : record.links) {
    GstPad* pad = gst_element_get_static_pad(sources->bin, link.name.c_str());
    if (pad) {
      gst_pad_unlink(pad, link.peer);
      gst_object_unref(pad);
    }
  }
}

gboolean SeekRemove(NvDsSrcParentBin* sources, GstElement* pipeline) {
  if (!gst_bin_remove(GST_BIN(pipeline), sources->bin))
    return FALSE;
  release_uri_playlist_generation_state(sources);
  *sources = {};
  return TRUE;
}

gboolean SeekCreate(NvDsSrcParentBin* sources, GstElement* pipeline, guint count, NvDsSourceConfig* configs) {
  if (!create_multi_source_bin(count, configs, sources) || !gst_bin_add(GST_BIN(pipeline), sources->bin))
    return FALSE;
  return TRUE;
}

gboolean SeekConfigure(NvDsSrcParentBin* sources, NvDsStreammuxConfig* mux) {
  if (mux->is_parsed && !set_streammux_properties(mux, sources->streammux))
    return FALSE;
  if (!defer_uri_playlist_main_context_callbacks(sources))
    return FALSE;
  if (g_getenv("HM_TEST_RUNTIME_SEEK_INJECT_REPLACEMENT_PLAYLIST_CALLBACK")) {
    const gboolean queued = queue_uri_playlist_switch_callback_for_test(sources, 0, 1);
    g_print(
        "HSTREAM_URI_PLAYLIST_CALLBACK status=%s action=replacement-switch source=0\n",
        queued ? "unsafe-queued" : "replacement-fenced");
    if (queued)
      return FALSE;
  }
  return TRUE;
}

gboolean SeekLink(NvDsSrcParentBin* sources, const SeekRecord& record) {
  for (const auto& link : record.links) {
    if (link.audio_source >= 0) {
      auto& source = sources->sub_bins[link.audio_source];
      GstPad* tee_pad = gst_element_request_pad_simple(source.uri_audio_tee, "src_%u");
      if (!tee_pad)
        return FALSE;
      const std::string name = "uri_audio_src_" + std::to_string(source.uri_audio_link_count++);
      GstPad* sub_pad = gst_ghost_pad_new(name.c_str(), tee_pad);
      gst_object_unref(tee_pad);
      if (!sub_pad || !gst_element_add_pad(source.bin, sub_pad))
        return FALSE;
      GstPad* outer_pad = gst_ghost_pad_new(link.name.c_str(), sub_pad);
      if (!outer_pad || !gst_element_add_pad(sources->bin, outer_pad))
        return FALSE;
    }
    GstPad* pad = gst_element_get_static_pad(sources->bin, link.name.c_str());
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
    if (!gst_pad_send_event(link.peer, flush)) {
      g_printerr("Source seek flush was rejected by link %s\n", link.name.c_str());
      return FALSE;
    }
  }
  return TRUE;
}

gboolean SeekStart(NvDsSrcParentBin* sources) {
  if (!gst_element_sync_state_with_parent(sources->bin))
    return FALSE;
  return TRUE;
}

} // namespace hm::sources

gboolean sink_type_admits_seek(NvDsSinkType type, gboolean private_browser) {
  if (private_browser)
    return type == NV_DS_SINK_WEBRTC;
#if defined(IS_TEGRA)
  return type == NV_DS_SINK_RENDER_3D || type == NV_DS_SINK_RENDER_DRM;
#else
  return type == NV_DS_SINK_RENDER_EGL || type == NV_DS_SINK_RENDER_DRM;
#endif
}
