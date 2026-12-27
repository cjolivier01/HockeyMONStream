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
// or until the thread flushes or ends, and is then written and flushed in one
// call under the stream's lock, which the record writer takes too. No line's
// text changes and a thread's lines on one stream keep their order; a line
// reaches the log when it is complete.
//
// So a statement has to end its line. Text without a line end waits for the
// thread's next line end, flush or end, and is lost if the process ends first
// (an `exit` from another thread, `main` returning while the thread lives,
// `abort`, `_exit`). A thread that leaves a line unfinished and then writes
// with C stdio, to another stream or a record sees that later text first.
//
// Not covered: a line that C stdio writes in several calls (`fputs`,
// `g_printerr`), and what an SDK prints. `main` makes the object before it
// starts a thread; a second object while the first lives does nothing.
class WholeLineStreams {
 public:
  WholeLineStreams();
  ~WholeLineStreams();
  WholeLineStreams(const WholeLineStreams&) = delete;
  WholeLineStreams& operator=(const WholeLineStreams&) = delete;

 private:
  // Only the object that put the buffers in place takes them out again.
  bool installed_ = false;
};

} // namespace hm
