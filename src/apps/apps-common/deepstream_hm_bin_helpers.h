// What the bin builders that began in deepstream_dsfieldmask.cpp share: that file's own builders and the
// builders that left it for a source of NVIDIA's side. It is private to this directory's library: only
// those sources include it.
//
// The two macros make an element or leave for the caller's `done:` label, and add it to the caller's
// `bin->bin`. link_to_tee() stands in an unnamed namespace on purpose: each source that includes this
// has the function it had while the builders were one file, under the name and with the linkage it had
// there.

#ifndef HSTREAM_APPS_COMMON_DEEPSTREAM_HM_BIN_HELPERS_H_
#define HSTREAM_APPS_COMMON_DEEPSTREAM_HM_BIN_HELPERS_H_

#include <gst/gst.h>

#include <sstream>
#include <string>

#define HMGST_ELEMENT_MAKE(dest$, factoryname$, name$)                                 \
  do {                                                                                 \
    (dest$) = gst_element_factory_make(factoryname$, name$);                           \
    if (!(dest$)) {                                                                    \
      std::stringstream ss;                                                            \
      ss << "Failed to create '" << (name$) << "' of type '" << (factoryname$) << "'"; \
      std::string msg = ss.str();                                                      \
      g_print("** ERROR: <%s:%d>: %s\n", __func__, __LINE__, msg.c_str());             \
      goto done;                                                                       \
    }                                                                                  \
  } while (false)

#define HMGST_ELEMENT_MAKE_BINADD(dest$, factoryname$, name$) \
  do {                                                        \
    HMGST_ELEMENT_MAKE(dest$, factoryname$, name$);           \
    gst_bin_add(GST_BIN(bin->bin), dest$);                    \
  } while (false)

namespace {

bool link_to_tee(GstElement* src_tee, GstElement* target) {
  auto tee_src_pad_template = gst_element_class_get_pad_template(GST_ELEMENT_GET_CLASS(src_tee), "src_%u");
  GstPad* tee_pad = gst_element_request_pad(src_tee, tee_src_pad_template, NULL, NULL);
  GstPad* target_pad = gst_element_get_static_pad(target, "sink");
  bool link_ok = tee_pad && target_pad && gst_pad_link(tee_pad, target_pad) == GST_PAD_LINK_OK;
  if (target_pad) {
    gst_object_unref(target_pad);
  }
  if (tee_pad) {
    gst_object_unref(tee_pad);
  }

  if (!link_ok) {
    g_printerr("Tee could not be linked to the target.\n");
    return false;
  }
  return true;
}

} // namespace

#endif // HSTREAM_APPS_COMMON_DEEPSTREAM_HM_BIN_HELPERS_H_
