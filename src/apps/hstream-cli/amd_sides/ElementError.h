#pragma once

#include <gst/gst.h>

#include <string>
#include <utility>

// An element's error, said from another thread.
//
// A message an element posts reaches the application's synchronous bus handler on the thread that posts it.
// A party of the run's pause (RunPause.h) is asked under the pause's lock, so one that posted its failure
// itself would run that handler under the lock, and what the handler asks then is the shared application's to
// change. A party says its failure through this: GStreamer makes the post from a thread of its own and keeps
// the element for as long as the call takes. The error is the element's as before, with its domain, its code
// and its words; it arrives once the caller has gone on.
// docs/gpu-backend-one-application-plan.md, unit 27.
namespace hm::application::amd {

inline void SayResourceErrorFromAnotherThread(GstElement* element, GstResourceError code, std::string words) {
  struct Said {
    GstResourceError code;
    std::string words;
  };
  gst_element_call_async(
      element,
      [](GstElement* of, gpointer data) {
        const auto* said = static_cast<const Said*>(data);
        gst_element_message_full(
            of,
            GST_MESSAGE_ERROR,
            GST_RESOURCE_ERROR,
            said->code,
            g_strdup(said->words.c_str()),
            nullptr,
            __FILE__,
            GST_FUNCTION,
            __LINE__);
      },
      new Said{code, std::move(words)},
      [](gpointer data) { delete static_cast<Said*>(data); });
}

} // namespace hm::application::amd
