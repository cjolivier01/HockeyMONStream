// The sinks' bin AMD's side makes for a sink that discards (FakeSinks.h) and the run's record it says its
// pictures to (RunRecord.h): what the bin is made of and named, what its sink is set to, what it refuses
// and leaves behind then, and the two records word for word, from pictures a stand-in source pushes. No
// device is needed.
// docs/gpu-backend-one-application-plan.md, unit 24.
#include <gst/app/gstappsrc.h>
#include <gst/gst.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

#include "src/apps/hstream-cli/amd_sides/FakeSinks.h"
#include "src/apps/hstream-cli/amd_sides/RunRecord.h"

namespace {
namespace run = hm::application::amd::run;
using hm::application::amd::MakeFakeSinks;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    // On the standard error: a case reads what is said on the standard output.
    std::cerr << "FAILED: " << what << std::endl;
  }
}

// What `call` writes to the standard output while it runs.
std::string Said(const std::function<void()>& call) {
  std::fflush(stdout);
  FILE* file = std::tmpfile();
  const int saved = dup(STDOUT_FILENO);
  dup2(fileno(file), STDOUT_FILENO);
  call();
  std::fflush(stdout);
  dup2(saved, STDOUT_FILENO);
  close(saved);
  std::string text;
  std::rewind(file);
  char buffer[4096];
  for (size_t count; (count = std::fread(buffer, 1, sizeof buffer, file)) > 0;)
    text.append(buffer, count);
  std::fclose(file);
  return text;
}

// A configuration of four sinks: the second is the one enabled for source 0.
std::vector<NvDsSinkSubBinConfig> Sinks() {
  std::vector<NvDsSinkSubBinConfig> sinks(4);
  // Not enabled, and of a type this bin does not make: it is not looked at.
  sinks[0].type = NV_DS_SINK_ENCODE_FILE;
  sinks[1].enable = TRUE;
  sinks[1].type = NV_DS_SINK_FAKE;
  sinks[1].sink_id = 1;
  // Another source's.
  sinks[2].enable = TRUE;
  sinks[2].type = NV_DS_SINK_ENCODE_FILE;
  sinks[2].source_id = 1;
  // Behind the demux.
  sinks[3].enable = TRUE;
  sinks[3].type = NV_DS_SINK_ENCODE_FILE;
  sinks[3].link_to_demux = TRUE;
  return sinks;
}

std::string Name(GstElement* element) {
  return element ? GST_OBJECT_NAME(element) : "";
}

template <class T>
T Property(GstElement* element, const char* name) {
  T value{};
  g_object_get(G_OBJECT(element), name, &value, nullptr);
  return value;
}

void TestTheBin() {
  auto sinks = Sinks();
  sinks[1].sync = 0;
  sinks[1].render_config.qos = FALSE;
  NvDsSinkBin bin{};
  const auto made = MakeFakeSinks(sinks.size(), sinks.data(), &bin, 0);
  Expect(made.ok(), "a bin for the one sink that discards: " + made.ToString());
  if (!made.ok())
    return;
  gst_object_ref_sink(bin.bin);
  Expect(g_object_is_floating(bin.bin) == FALSE && GST_IS_BIN(bin.bin) && Name(bin.bin) == "sink_bin", "the bin");
  Expect(Name(bin.queue) == "sink_bin_queue" && Name(bin.tee) == "sink_bin_tee", "its queue and its tee");
  Expect(Property<gboolean>(bin.tee, "allow-not-linked") == TRUE, "the tee takes a branch that is not linked");
  Expect(bin.num_bins == 1, "one branch is counted");
  // A pipeline ends when each of its sinks has ended, and takes a bin for a sink by this flag.
  Expect(GST_OBJECT_FLAG_IS_SET(bin.bin, GST_ELEMENT_FLAG_SINK), "the bin is a sink to the bin that takes it");
  Expect(!bin.stitched_queue && !bin.stitched_tee, "no route for the stitched canvas");
  GstPad* input = gst_element_get_static_pad(bin.bin, "sink");
  Expect(input && GST_IS_GHOST_PAD(input) && !gst_element_get_static_pad(bin.bin, "stitched_sink"), "one pad, `sink`");
  if (input)
    gst_object_unref(input);
  for (const int other : {0, 2, 3})
    Expect(!bin.sub_bins[other].bin && !bin.sub_bins[other].sink, "no branch in another sink's place");
  const auto& branch = bin.sub_bins[1];
  Expect(
      Name(branch.bin) == "sink_sub_bin1" && Name(branch.queue) == "render_queue1" &&
          Name(branch.sink) == "sink_sub_bin_sink1",
      "the branch in its sink's place, named by it");
  Expect(
      !branch.transform && !branch.cap_filter && !branch.encoder && !branch.mux && !branch.batch_demux,
      "the branch has a queue and a sink and nothing else");
  if (branch.sink) {
    GstElementFactory* factory = gst_element_get_factory(branch.sink);
    Expect(factory && std::string(GST_OBJECT_NAME(factory)) == "fakesink", "the sink discards");
    Expect(
        Property<gboolean>(branch.sink, "enable-last-sample") == FALSE &&
            Property<gboolean>(branch.sink, "sync") == FALSE && Property<gint64>(branch.sink, "max-lateness") == -1 &&
            Property<gboolean>(branch.sink, "async") == FALSE && Property<gboolean>(branch.sink, "qos") == FALSE,
        "the sink's settings");
    Expect(
        gst_object_has_as_ancestor(GST_OBJECT(branch.sink), GST_OBJECT(branch.bin)) &&
            gst_object_has_as_ancestor(GST_OBJECT(branch.bin), GST_OBJECT(bin.bin)),
        "the sink is in its branch, and the branch in the bin");
  }
  Expect(
      sinks[1].render_config.type == NV_DS_SINK_FAKE && sinks[1].render_config.sync == 0,
      "the sink's render settings take its type and its sync");
  // The builder keeps no reference of its own: the pads it looked at while it made the bin (the ones its
  // two ghost pads stand for, and the sink's, where its probe is) go when the bin goes, and the bin with them.
  gpointer watched[4] = {bin.bin, nullptr, nullptr, nullptr};
  GstElement* const looked_at[3] = {bin.queue, branch.queue, branch.sink};
  for (int pad = 0; pad < 3; ++pad) {
    if (!looked_at[pad])
      continue;
    watched[pad + 1] = gst_element_get_static_pad(looked_at[pad], "sink");
    Expect(watched[pad + 1] != nullptr, "an element of the bin has its sink pad");
    if (watched[pad + 1])
      gst_object_unref(watched[pad + 1]);
  }
  for (gpointer& object : watched)
    if (object)
      g_object_add_weak_pointer(G_OBJECT(object), &object);
  gst_object_unref(bin.bin);
  Expect(
      !watched[0] && !watched[1] && !watched[2] && !watched[3],
      "the bin and the three pads its builder looked at are gone with the last reference");
  for (gpointer& object : watched)
    if (object)
      g_object_remove_weak_pointer(G_OBJECT(object), &object);

  // The configuration's `sync` and `qos` reach the sink.
  sinks = Sinks();
  sinks[1].sync = 1;
  sinks[1].render_config.qos = TRUE;
  NvDsSinkBin timed{};
  Expect(MakeFakeSinks(sinks.size(), sinks.data(), &timed, 0).ok(), "a bin for a sink that keeps time");
  if (timed.bin) {
    gst_object_ref_sink(timed.bin);
    Expect(
        Property<gboolean>(timed.sub_bins[1].sink, "sync") == TRUE &&
            Property<gboolean>(timed.sub_bins[1].sink, "qos") == TRUE && sinks[1].render_config.sync == 1,
        "the configuration's sync and qos");
    gst_object_unref(timed.bin);
  }
}

void TestRefused() {
  const auto refused = [](std::vector<NvDsSinkSubBinConfig> sinks, guint index, const char* words) {
    NvDsSinkBin bin{};
    std::string said;
    absl::Status made;
    // The function says nothing: its caller says its status.
    said = Said([&] { made = MakeFakeSinks(sinks.size(), sinks.data(), &bin, index); });
    Expect(
        absl::IsUnimplemented(made) &&
            std::string(made.message()) ==
                std::string("The AMD application does not yet support ") + words + " (create_sink_bin)",
        std::string(words) + ": " + made.ToString());
    Expect(said.empty(), std::string(words) + ": nothing is printed");
    const NvDsSinkBin none{};
    Expect(std::memcmp(&bin, &none, sizeof bin) == 0, std::string(words) + ": the bin is as it was");
  };
  auto sinks = Sinks();
  sinks[1].type = NV_DS_SINK_ENCODE_FILE;
  refused(sinks, 0, "a sink of type 3");
  sinks = Sinks();
  sinks[1].type = NV_DS_SINK_WEBRTC;
  refused(sinks, 0, "a sink of type 7");
  sinks = Sinks();
  sinks[0].enable = TRUE;
  sinks[0].type = NV_DS_SINK_FAKE;
  refused(sinks, 0, "more than one sink for a source");
  sinks = Sinks();
  sinks[1].enable = FALSE;
  refused(sinks, 0, "a source without a sink");
  // Source 1's sink is a file's.
  refused(Sinks(), 1, "a sink of type 3");
  // A source nobody has a sink for.
  refused(Sinks(), 2, "a source without a sink");
  NvDsSinkBin bin{};
  auto all = Sinks();
  Expect(absl::IsInvalidArgument(MakeFakeSinks(all.size(), nullptr, &bin, 0)), "no configuration");
  Expect(absl::IsInvalidArgument(MakeFakeSinks(all.size(), all.data(), nullptr, 0)), "no place for the bin");

  // An instance has at most MAX_SINK_BINS sinks: a count beyond them reads no further. The entry past the
  // last one is a second sink for the source, which would be refused if it were read.
  std::vector<NvDsSinkSubBinConfig> many(MAX_SINK_BINS + 1);
  many[1] = Sinks()[1];
  many[MAX_SINK_BINS] = many[1];
  absl::Status made = MakeFakeSinks(many.size(), many.data(), &bin, 0);
  Expect(made.ok() && bin.bin && bin.num_bins == 1, "a count past the sinks an instance has: " + made.ToString());
  if (bin.bin)
    gst_object_unref(gst_object_ref_sink(bin.bin));

  // A GStreamer without one of the three elements the bin is made of: no bin, one status, and the place
  // for the bin as it was. The registry gets its factory back. Nothing is asked of an element that was not
  // made: GLib would say so, and what it says while the bin is refused is counted.
  int complaints = 0;
  const GLogFunc counted = [](const gchar*, GLogLevelFlags level, const gchar*, gpointer count) {
    if (level & (G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING | G_LOG_LEVEL_ERROR))
      ++*static_cast<int*>(count);
  };
  GstRegistry* registry = gst_registry_get();
  for (const char* missing : {"fakesink", "queue", "tee"}) {
    GstPluginFeature* factory = gst_registry_lookup_feature(registry, missing);
    Expect(factory != nullptr, std::string("this GStreamer has ") + missing);
    if (!factory)
      continue;
    gst_registry_remove_feature(registry, factory);
    NvDsSinkBin none{}, place{};
    auto sinks = Sinks();
    std::string said;
    complaints = 0;
    const GLogFunc before = g_log_set_default_handler(counted, &complaints);
    said = Said([&] { made = MakeFakeSinks(sinks.size(), sinks.data(), &place, 0); });
    g_log_set_default_handler(before, nullptr);
    Expect(
        complaints == 0, std::string("without ") + missing + ": GLib has no complaint: " + std::to_string(complaints));
    Expect(
        absl::IsInternal(made) && made.message() == "Could not make the sinks' bin for a sink that discards",
        std::string("without ") + missing + ": " + made.ToString());
    Expect(
        std::memcmp(&place, &none, sizeof place) == 0, std::string("without ") + missing + ": the place is as it was");
    Expect(said.empty(), std::string("without ") + missing + ": nothing is printed: " + said);
    gst_registry_add_feature(registry, factory);
    gst_object_unref(factory);
    said = Said([&] { made = MakeFakeSinks(sinks.size(), sinks.data(), &place, 0); });
    Expect(made.ok() && place.bin, std::string("with ") + missing + " back the bin is made: " + made.ToString());
    if (place.bin)
      gst_object_unref(gst_object_ref_sink(place.bin));
  }
}

// A stand-in source before a bin: pictures with timestamps, and the stream's end.
struct Graph {
  GstElement* pipeline = gst_pipeline_new(nullptr);
  GstElement* source = gst_element_factory_make("appsrc", nullptr);
  NvDsSinkBin bin{};
  std::vector<NvDsSinkSubBinConfig> sinks = Sinks();
  bool made = false;

  Graph() {
    made = MakeFakeSinks(sinks.size(), sinks.data(), &bin, 0).ok() && source;
    Expect(made, "a bin and a stand-in source");
    if (!made)
      return;
    GstCaps* caps = gst_caps_from_string("video/x-raw,format=RGBA,width=16,height=16,framerate=25/1");
    g_object_set(source, "caps", caps, "format", GST_FORMAT_TIME, nullptr);
    gst_caps_unref(caps);
    gst_bin_add_many(GST_BIN(pipeline), source, bin.bin, nullptr);
    made = gst_element_link(source, bin.bin) &&
        gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE;
    Expect(made, "the source feeds the bin, and the graph plays");
  }
  ~Graph() {
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(pipeline);
  }
  void Push(GstClockTime timestamp) {
    GstBuffer* buffer = gst_buffer_new_allocate(nullptr, 16 * 16 * 4, nullptr);
    GST_BUFFER_PTS(buffer) = timestamp;
    Expect(gst_app_src_push_buffer(GST_APP_SRC(source), buffer) == GST_FLOW_OK, "a picture is taken");
  }
  bool Until(const std::function<bool()>& holds) {
    for (int waited = 0; waited < 2000 && !holds(); ++waited)
      g_usleep(5000);
    return holds();
  }
  // Ends the stream and waits for the end on the bus.
  bool End() {
    gst_app_src_end_of_stream(GST_APP_SRC(source));
    GstBus* bus = gst_element_get_bus(pipeline);
    GstMessage* message =
        gst_bus_timed_pop_filtered(bus, 10 * GST_SECOND, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
    const bool ended = message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS;
    if (message)
      gst_message_unref(message);
    gst_object_unref(bus);
    return ended;
  }
};

void TestRecords() {
  constexpr GstClockTime kFrame = 40 * GST_MSECOND, kFirst = 270 * GST_SECOND + 17;
  int asked = 0;
  std::string said = Said([&] {
    run::Begin([&]() -> std::optional<run::FirstPair> {
      ++asked;
      run::FirstPair first{kFirst, {}};
      gst_video_info_set_format(&first.cameras[0], GST_VIDEO_FORMAT_P010_10LE, 384, 192);
      gst_video_info_set_format(&first.cameras[1], GST_VIDEO_FORMAT_P010_10LE, 256, 128);
      return first;
    });
    Expect(run::PicturesOut() == 0, "a run begins with no picture out");
    Expect(!run::Positioned(), "and with no position");
    run::Position({7 * GST_SECOND, {1.062687, 0.25}, 1});
    Graph graph;
    for (unsigned picture = 0; picture < 3; ++picture)
      graph.Push(picture * kFrame);
    Expect(graph.Until([] { return run::PicturesOut() == 3; }), "three pictures come out");
    // No end has reached the sinks: nothing is said of the run, and nothing of what would stand before its
    // last record (unit 30c: the pairs a turned output dropped).
    run::SayComplete(true, "HSTREAM_AMD_ROTATION status=dropped pairs=4");
  });
  Expect(
      said ==
          "HSTREAM_AMD_FRAME sequence=0 time-ns=270000000017\n"
          "HSTREAM_AMD_FRAME sequence=1 time-ns=270040000017\n"
          "HSTREAM_AMD_FRAME sequence=2 time-ns=270080000017\n",
      "the pictures' records, and none of a run that did not end: " + said);
  Expect(asked == 1, "the first pair is asked once");
  // What a sink's side reads of the run: the first pair with each camera's video, and where the cameras
  // begin.
  const auto first = run::First();
  Expect(
      first && first->time == kFirst && GST_VIDEO_INFO_WIDTH(&first->cameras[0]) == 384 &&
          GST_VIDEO_INFO_WIDTH(&first->cameras[1]) == 256 && asked == 1,
      "the first pair is kept for whoever asks");
  const auto begun = run::Positioned();
  Expect(
      begun && begun->start == 7 * GST_SECOND && begun->frame_offsets[0] == 1.062687 &&
          begun->frame_offsets[1] == 0.25 && begun->audio_source == 1,
      "and where the cameras begin");

  said = Said([&] {
    // The first pair is asked for before a picture comes, and is not known yet: it is asked again.
    int known = 0;
    run::Begin([&]() -> std::optional<run::FirstPair> {
      return ++known < 2 ? std::nullopt : std::optional<run::FirstPair>(run::FirstPair{0, {}});
    });
    Expect(run::PicturesOut() == 0 && !run::Positioned(), "a new run begins with no picture out and no position");
    Expect(!run::First() && known == 1, "a first pair the source has not looked at is none");
    Graph graph;
    graph.Push(0);
    graph.Push(kFrame);
    Expect(graph.End() && run::PicturesOut() == 2, "two pictures and the end come out");
    run::TrackObservations(3);
    run::TrackObservations(4);
    // What a side hands in to stand before the last record is said with it, ahead of it.
    run::SayComplete(true, "HSTREAM_AMD_ROTATION status=dropped pairs=4");
    // Once.
    run::SayComplete(true, "HSTREAM_AMD_ROTATION status=dropped pairs=4");
  });
  Expect(
      said ==
          "HSTREAM_AMD_FRAME sequence=0 time-ns=0\n"
          "HSTREAM_AMD_FRAME sequence=1 time-ns=40000000\n"
          "HSTREAM_AMD_ROTATION status=dropped pairs=4\n"
          "HSTREAM_AMD_COMPLETE frames=2 track-observations=7\n",
      "the records of a run that ended, the last one once, with what stands before it: " + said);

  // A run that ends with no picture, and one whose source names no first pair.
  said = Said([&] {
    run::Begin({});
    Graph graph;
    Expect(graph.End(), "the end alone comes out");
    run::SayComplete(true);
    run::Begin([&]() -> std::optional<run::FirstPair> { return std::nullopt; });
    Graph unnamed;
    unnamed.Push(5 * kFrame);
    Expect(unnamed.End(), "a picture and the end");
    run::SayComplete(true);
  });
  Expect(
      said ==
          "HSTREAM_AMD_COMPLETE frames=0 track-observations=0\n"
          "HSTREAM_AMD_FRAME sequence=0 time-ns=200000000\n"
          "HSTREAM_AMD_COMPLETE frames=1 track-observations=0\n",
      "a run of no picture, and a picture whose source names no first pair: " + said);

  // A run that failed says no last record, though its end came out: neither when it is asked for, nor
  // when it is asked for again as a run that ended well. The source's function goes all the same.
  int failed_asks = 0;
  said = Said([&] {
    run::Begin([&]() -> std::optional<run::FirstPair> {
      ++failed_asks;
      return std::nullopt;
    });
    Graph failed;
    failed.Push(0);
    Expect(failed.End() && run::PicturesOut() == 1, "a picture and the end of a run that failed come out");
    const int asked = failed_asks;
    run::SayComplete(false, "HSTREAM_AMD_ROTATION status=dropped pairs=4");
    Expect(!run::First() && failed_asks == asked, "after a failed run's end the source is not asked again");
    run::SayComplete(true, "HSTREAM_AMD_ROTATION status=dropped pairs=4");
  });
  Expect(
      said == "HSTREAM_AMD_FRAME sequence=0 time-ns=0\n",
      "a run that failed says no last record, and nothing of what would stand before it: " + said);

  // A run whose records are not said (unit 30a: a graph that prepares a stitching calibration and is
  // retired for it): its pictures are counted, because its source waits for them, and neither a picture
  // nor its end is said; nobody is asked for a first pair. The run after it says its own again.
  int silent_asks = 0;
  said = Said([&] {
    run::Begin(
        [&]() -> std::optional<run::FirstPair> {
          ++silent_asks;
          return run::FirstPair{kFirst, {}};
        },
        /*said=*/false);
    Graph silent;
    silent.Push(0);
    silent.Push(40 * GST_MSECOND);
    Expect(
        silent.End() && run::PicturesOut() == 2, "a run that is not said counts its pictures, and its end comes out");
    Expect(silent_asks == 0, "and asks its source for no first pair to say them with");
    run::SayComplete(true);
    run::Begin({});
    Graph spoken;
    spoken.Push(0);
    Expect(spoken.End() && run::PicturesOut() == 1, "the run after it counts from nought, and its end comes out");
    run::SayComplete(true);
  });
  Expect(
      said ==
          "HSTREAM_AMD_FRAME sequence=0 time-ns=0\n"
          "HSTREAM_AMD_COMPLETE frames=1 track-observations=0\n",
      "a run that is not said says nothing, and the run after it says its own: " + said);

  // A run whose end reached the sinks and whose last record nobody asked for, and then a new run: the new
  // run says no last record before its own end.
  said = Said([&] {
    run::Begin({});
    Graph ended;
    Expect(ended.End(), "a run's end comes out, and its last record is not asked for");
    run::Begin({});
    run::SayComplete(true);
  });
  Expect(said.empty(), "a new run does not say the last record of the one before it: " + said);

  // Once the last record has been asked for, the source's first pair is asked of nobody: the source may be
  // gone. A first pair that was known stays known.
  int asks = 0;
  said = Said([&] {
    run::Begin([&]() -> std::optional<run::FirstPair> {
      ++asks;
      return std::nullopt;
    });
    Expect(!run::First() && asks == 1, "a first pair that is not known yet is asked for");
    run::SayComplete(true);
    Expect(!run::First() && asks == 1, "after the last record the source is not asked again");
    run::Begin([&]() -> std::optional<run::FirstPair> {
      ++asks;
      return run::FirstPair{kFirst, {}};
    });
    const auto known = run::First();
    Expect(known && known->time == kFirst && asks == 2, "a first pair that is known");
    run::SayComplete(true);
    const auto kept = run::First();
    Expect(kept && kept->time == kFirst && asks == 2, "stays known after the last record, and nobody is asked");
  });
  Expect(said.empty(), "runs that did not end say nothing: " + said);

  // A seek (unit 29): the source is replaced and the run goes on. Before the source goes its function is let
  // go without a word, and what it answered stays. The new source's run of pairs counts from nought, with a
  // first pair and a start of its own. The last record is of every run of pairs, and of every track.
  constexpr GstClockTime kSought = 12 * GST_SECOND + 5;
  int earlier_asks = 0, later_asks = 0;
  said = Said([&] {
    run::Begin([&]() -> std::optional<run::FirstPair> {
      ++earlier_asks;
      return run::FirstPair{kFirst, {}};
    });
    run::Position({7 * GST_SECOND, {1.5, 0.25}, 1});
    {
      Graph before;
      before.Push(0);
      before.Push(kFrame);
      Expect(before.Until([] { return run::PicturesOut() == 2; }), "two pictures come out before the seek");
    }
    run::TrackObservations(5);
    run::ForgetSource();
    const auto kept = run::First();
    Expect(
        kept && kept->time == kFirst && earlier_asks == 1,
        "what a forgotten source answered stays, and the source is not asked again");
    Expect(run::PicturesOut() == 2 && run::Positioned(), "forgetting a source changes nothing else of the run");
    run::Sought([&]() -> std::optional<run::FirstPair> {
      ++later_asks;
      return run::FirstPair{kSought, {}};
    });
    Expect(run::PicturesOut() == 0, "the pairs of a seek's source count from nought");
    Expect(!run::Positioned(), "where the cameras begin is the new source's to say");
    run::Position({9 * GST_SECOND, {1.5, 0.25}, 1});
    Graph after;
    after.Push(0);
    Expect(after.End() && run::PicturesOut() == 1, "a picture of the new place and the end come out");
    const auto first = run::First();
    Expect(
        first && first->time == kSought && later_asks == 1 && earlier_asks == 1, "the first pair is the new source's");
    run::TrackObservations(2);
    run::SayComplete(true);
  });
  Expect(
      said ==
          "HSTREAM_AMD_FRAME sequence=0 time-ns=270000000017\n"
          "HSTREAM_AMD_FRAME sequence=1 time-ns=270040000017\n"
          "HSTREAM_AMD_FRAME sequence=0 time-ns=12000000005\n"
          "HSTREAM_AMD_COMPLETE frames=3 track-observations=7\n",
      "a seek's records: each run of pairs from nought, and one last record of all: " + said);

  // The stream's end and a seek. The application takes a seek for as long as its pipeline plays, and the
  // source ends its stream by itself, so the end can be at the sink before a seek is. It was the end of the
  // run of pairs the seek leaves: a run that sought behind it and has not ended again says no last record.
  said = Said([&] {
    run::Begin({});
    {
      Graph before;
      before.Push(0);
      Expect(before.End() && run::PicturesOut() == 1, "a picture and the end come out before the seek");
    }
    run::ForgetSource();
    run::Sought({});
    Graph after;
    after.Push(kFrame);
    Expect(after.Until([] { return run::PicturesOut() == 1; }), "a picture of the new place comes out");
    run::SayComplete(true);
  });
  Expect(
      said ==
          "HSTREAM_AMD_FRAME sequence=0 time-ns=0\n"
          "HSTREAM_AMD_FRAME sequence=0 time-ns=40000000\n",
      "an end before a seek is not the end of the run of pairs behind it: no last record: " + said);

  // A source that was forgotten before it knew its first pair is not asked for it, and the run after a
  // run that sought counts its own pictures alone.
  int forgotten_asks = 0;
  said = Said([&] {
    run::Begin([&]() -> std::optional<run::FirstPair> {
      ++forgotten_asks;
      return std::nullopt;
    });
    Expect(!run::First() && forgotten_asks == 1, "a first pair that is not known yet is asked for");
    Expect(run::NamesASource(), "a run that began with a source names it");
    run::ForgetSource();
    Expect(!run::NamesASource(), "a forgotten source is named no longer");
    Expect(!run::First() && forgotten_asks == 1, "a forgotten source is not asked");
    run::Sought({});
    Expect(!run::NamesASource(), "a seek's source that gives no function is not named");
    run::Sought([]() -> std::optional<run::FirstPair> { return std::nullopt; });
    Expect(run::NamesASource(), "a seek's source that gives one is");
    run::SayComplete(true);
    Expect(!run::NamesASource(), "and is named no longer once the last record was asked for");
    run::Sought({});
    Graph sought;
    sought.Push(kFrame);
    Expect(sought.Until([] { return run::PicturesOut() == 1; }), "a picture of a seek's source that names no pair");
    run::Begin({});
    Graph next;
    next.Push(0);
    Expect(next.End() && run::PicturesOut() == 1, "a picture and the end of the run after it");
    run::SayComplete(true);
  });
  Expect(
      said ==
          "HSTREAM_AMD_FRAME sequence=0 time-ns=40000000\n"
          "HSTREAM_AMD_FRAME sequence=0 time-ns=0\n"
          "HSTREAM_AMD_COMPLETE frames=1 track-observations=0\n",
      "a new run counts none of the pictures of a run before it that sought: " + said);
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  TestTheBin();
  TestRefused();
  TestRecords();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
