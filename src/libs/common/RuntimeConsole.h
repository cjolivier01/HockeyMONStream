#pragma once

namespace hm {

// GLib stdout handler: keep HSTREAM_ records on complete lines when SDK
// diagnostics share stdout/stderr. Ordinary fragmented output is unchanged.
void WriteRuntimeConsole(const char* message);

// One record on its own lines, whatever it is called. The handler above
// frames what begins with `HSTREAM_`; a reader that anchors a line of
// another name needs the same framing, and changing the name would change
// what that reader matches.
void WriteRuntimeRecord(const char* message);

} // namespace hm
