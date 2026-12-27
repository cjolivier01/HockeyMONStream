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

// While one of these lives, std::cout, std::cerr and std::clog write whole
// lines. A statement such as
//
//   std::cerr << "Skipping pair " << n << ": " << status << std::endl;
//
// reaches stdio one piece at a time, and WriteRuntimeRecord starts every
// record on a new line. A record that another thread writes between two
// pieces therefore cuts the line in two, and a reader that anchors lines, the
// calibration failure analysis among them, reads two lines where the runner
// wrote one. With this in place a thread's text is held until its line ends,
// or until the thread flushes or ends, and is then written in one call under
// the stream's lock, which the record writer takes too. No text changes and a
// thread's own order is kept; a line reaches the log when it is complete.
// Text without a line end that a thread never flushes is written when the
// thread ends, and is lost if the process is killed first.
//
// Not covered: a line that C stdio writes in several calls (`fputs`,
// `g_printerr`), and what an SDK prints. `main` makes the one object of a
// process before it starts a thread.
class WholeLineStreams {
 public:
  WholeLineStreams();
  ~WholeLineStreams();
  WholeLineStreams(const WholeLineStreams&) = delete;
  WholeLineStreams& operator=(const WholeLineStreams&) = delete;
};

} // namespace hm
