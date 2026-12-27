#pragma once
#include "hstream/src/apps/apps-common/WebPreviewObserver.h"

#include <string>

namespace hm::webrtc {
// The caller owns the thread-default GLib context. Start and Stop run on that
// context; stop each server before its graph reaches EOS or changes to NULL.
// A null graph stops all servers (legacy whole-process CLI shutdown).
bool Start(GstElement* endpoint, unsigned port, std::shared_ptr<preview::WebPreviewSignaling> preview);
void Stop(GstElement* graph);
// Sends `text` to the client that is connected to the endpoint's server, on the server's context: at once
// where the calling thread runs that context or can take it, and when the context next runs otherwise. It
// goes to whoever is connected at that moment; with nobody connected it is dropped. False when no server
// serves the endpoint.
bool Send(GstElement* endpoint, std::string text);
} // namespace hm::webrtc
