#include "hstream/src/gst-plugins/gst-videoprep/stitcher/stitcher.h"

#include "videoprep_plugins.h"
#include "gstvideoprep.h"

#include "hstream/src/gst-plugins/gst-videoprep/playcropper/playcropper.h"
#include "hstream/src/gst-plugins/gst-videoprep/playtracker/playtracker.h"

namespace hm {
namespace videoprep {

// GST_DEBUG_CATEGORY_STATIC(gst_videoprep_debug);
GST_DEBUG_CATEGORY_STATIC(gst_playcropper_debug);
GST_DEBUG_CATEGORY_STATIC(gst_stitcher_debug);

IDSCustomLibrary* VideoPrepLibrary_Factory::CreateCustomAlgoCtx(
    std::string libName,
    GObject* object,
    int gpu_id,
    size_t batch_size) {
  if (libName == "playcropper") {
    return new playcropper::PlayCropperPriv(gpu_id, batch_size);
  }
  if (libName == "vpplaytracker") {
    return new playtracker::PlayTrackerPriv(gpu_id, batch_size);
  }
  if (libName == "hmstitcher") {
    return new stitcher::StitcherPriv(gpu_id, batch_size);
  }
  std::cerr << "Invalid videoprep plugin type: " << libName << std::endl;
  return DSCustomLibrary_Factory::CreateCustomAlgoCtx(libName, object);
}

/* entry point to initialize the plug-in
 * initialize the plug-in itself
 * register the element factories and other features
 */
static gboolean videoprep_init(GstPlugin* plugin) {
  /* debug category for filtering log messages
   *
   * exchange the string 'Template videoprep' with your description
   */
  // GST_DEBUG_CATEGORY_INIT(gst_videoprep_debug, "videoprep", 0, "videoprep");
  GST_DEBUG_CATEGORY_INIT(gst_playcropper_debug, "playcropper", 0, "playcropper");
  GST_DEBUG_CATEGORY_INIT(gst_playcropper_debug, "vpplaytracker", 0, "videoprop_playtracker");
  GST_DEBUG_CATEGORY_INIT(gst_stitcher_debug, "hmstitcher", 0, "hmstitcher");

#ifdef HSTREAM_USE_HIP
  return gst_element_register(plugin, "videoprep", GST_RANK_NONE, GST_TYPE_VIDEOPREP) &&
      gst_element_register(plugin, "playcropper", GST_RANK_NONE, GST_TYPE_VIDEOPREP) &&
      gst_element_register(plugin, "vpplaytracker", GST_RANK_NONE, GST_TYPE_VIDEOPREP) &&
      gst_element_register(plugin, "hmstitcher", GST_RANK_NONE, GST_TYPE_VIDEOPREP);
#else
  gboolean result = false;
  result |= gst_element_register(plugin, "videoprep", GST_RANK_NONE, GST_TYPE_VIDEOPREP);
  result |= gst_element_register(plugin, "playcropper", GST_RANK_NONE, GST_TYPE_VIDEOPREP);
  result |= gst_element_register(plugin, "vpplaytracker", GST_RANK_NONE, GST_TYPE_VIDEOPREP);
  result |= gst_element_register(plugin, "hmstitcher", GST_RANK_NONE, GST_TYPE_VIDEOPREP);
  return result;
#endif
}
} // namespace videoprep
} // namespace hm

#ifdef HSTREAM_USE_HIP
#ifndef PACKAGE
#define PACKAGE "hstream"
#endif
GST_PLUGIN_DEFINE(
    GST_VERSION_MAJOR,
    GST_VERSION_MINOR,
    hstreamvideoprep,
    "HockeyMONStream GPU video preparation and stitching",
    hm::videoprep::videoprep_init,
    "1.0",
    "GPL",
    "HockeyMONStream",
    "https://github.com/cjolivier01/HockeyMONStream")
#else
#ifndef PACKAGE
#define PACKAGE "videoprep"
#endif

#define PACKAGE_DESCRIPTION "Gstreamer plugin to do stuff"
#define PACKAGE_LICENSE "Proprietary"
#define PACKAGE_NAME "GStreamer Stuff Plugin"
#define PACKAGE_URL "http://ghute.fahrt/"

GST_PLUGIN_DEFINE(
    GST_VERSION_MAJOR,
    GST_VERSION_MINOR,
    nvdsgst_videoprep,
    PACKAGE_DESCRIPTION,
    hm::videoprep::videoprep_init,
    "7.1",
    PACKAGE_LICENSE,
    PACKAGE_NAME,
    PACKAGE_URL)
#endif
