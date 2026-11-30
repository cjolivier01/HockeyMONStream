#pragma once

#include <gst/gst.h>

namespace hm::preview {

// Configure a fresh queue on the audio tee before decoding or admission.
void ConfigureProgramWatchAudioIngress(GstElement* queue, guint max_age_ms);

// Install after the private encoders, before RTP payloading. Both tracks share
// the video source-time intervals admitted on this endpoint.
bool LinkProgramWatchVideo(
    GstElement* bin,
    GstElement* endpoint,
    GstElement* parser,
    GstElement* payloader,
    guint rate_num,
    guint rate_den,
    guint max_frames,
    guint max_age_ms);
bool LinkProgramWatchAudio(GstElement* bin, GstElement* endpoint, GstElement* encoder, GstElement* payloader);

} // namespace hm::preview
