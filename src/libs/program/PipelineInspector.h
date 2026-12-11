#pragma once

#include <gst/gst.h>

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace hm::program {
// Answers the desktop's Pipeline tab for one running graph, on the wire the
// NVIDIA application speaks: one line for each record, the word
// `HSTREAM_PIPELINE_INSPECTOR`, a space, and one JSON object without line
// breaks. Every object begins with `version` 1, `kind`, `requestId` and
// `status`, which is `ok` or `error`.
//
// A session names a stage and a topology generation. A request that names
// another stage or generation is answered with an error whose message begins
// `Stale pipeline inspector`, which the desktop takes as its cue to read the
// graph again. The generations of one process count up from one.
//
// The graph is read and written on the caller's thread, while it plays. The
// elements and their properties come from `pipeline::GstPropertyService`.
class PipelineInspector {
 public:
  // `graph` outlives the inspector. `allowed`, where it is given, is the
  // run's own answer to what a command may change: the tab offers and sets
  // only what it admits, so the tab cannot reach a property the run refuses
  // by name, such as a queue's leaky mode on a branch that holds one buffer
  // or a key an element shares with another of its class and ignores.
  PipelineInspector(
      GstElement* graph,
      int64_t stage,
      std::function<bool(std::string_view element, std::string_view property)> allowed = {});

  // Opens a session, or opens the next one after the graph's elements have
  // changed, and returns its record:
  // `{"version":1,"kind":"session","requestId":0,"status":"ok","stage":S,"generation":G}`.
  std::string Session();

  // The record that answers one command line, given without its `@`:
  //   inspect-pipeline REQUEST STAGE GENERATION
  //   inspect-properties REQUEST STAGE GENERATION INSTANCE PATH
  //   inspect-set-property REQUEST STAGE GENERATION INSTANCE PATH PROPERTY VALUE
  // REQUEST is a positive number that fits 63 bits, and GENERATION a positive
  // one. INSTANCE is 0: a run has one graph. PATH, PROPERTY and VALUE are
  // base64 in the standard alphabet, written as an encoder writes them, of 1
  // to 16384 bytes of UTF-8 without a NUL. PATH is an element's path as the
  // graph record gives it.
  //
  // `graph` lists the elements and the links between their pads. `properties`
  // lists one element's properties. `set-result` says a property was set: one
  // that can be read, that its element declares changeable while playing, and
  // whose value is a switch, a number or a choice. The service marks a property
  // secret by its name, and every property whose value is text. A secret
  // property's value is never sent, and no property that is secret, or that
  // the service marks unsafe, is set.
  std::string Answer(std::string_view command);

  uint64_t generation() const {
    return generation_;
  }

 private:
  GstElement* graph_;
  int64_t stage_;
  std::function<bool(std::string_view element, std::string_view property)> allowed_;
  bool Admitted(const std::string& path, const std::string& property) const;
  uint64_t generation_ = 0;
};
} // namespace hm::program
