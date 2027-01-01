// Where the channels of an AMD launch's preview are attached (PreviewAttach.h), on stopped graphs of
// stand-in elements: where the tees stand and what they are linked to, a second camera at the first's tee,
// that pictures reach what stood behind a tap and each channel, what a failed attachment leaves, and the
// channels that stand in a graph. The channels are real, with stand-ins for their outputs. No device.
// docs/gpu-backend-one-application-plan.md, units 28 and 29b.
#include <gst/app/gstappsrc.h>
#include <gst/gst.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "hstream/src/libs/program/ProgramHandoffSink.h"
#include "src/apps/hstream-cli/amd_sides/PreviewAttach.h"
#include "src/apps/hstream-cli/amd_sides/PreviewChannel.h"

namespace {
using namespace hm::application::amd;

int failures = 0;
int checks = 0;
// What GStreamer or GObject was asked and refused: nothing, in a test that passes.
std::atomic<int> refusals{0};
void CountRefused(const gchar* domain, GLogLevelFlags, const gchar* message, gpointer) {
  ++refusals;
  std::cerr << (domain ? domain : "") << ": " << (message ? message : "") << std::endl;
}

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
  }
}

bool Until(const std::function<bool()>& holds, int milliseconds = 10000) {
  for (int waited = 0; waited < milliseconds && !holds(); waited += 5)
    g_usleep(5000);
  return holds();
}

const PreviewChannelName kStitched{PreviewPicture::kStitched, 0};
PreviewChannelName Camera(unsigned camera) {
  return {PreviewPicture::kCamera, camera};
}

// An output of the test's own: it reads the element its branch ends in, on a thread of its own, counts the
// pictures and ends with the stream.
class Reader final : public PreviewOutput {
 public:
  Reader(GstElement* handoff, std::atomic<int>* pictures)
      : handoff_(GST_ELEMENT(gst_object_ref(handoff))), pictures_(pictures) {
    thread_ = std::thread([this] { Read(); });
  }
  ~Reader() override {
    Cancel();
    if (thread_.joinable())
      thread_.join();
    gst_object_unref(handoff_);
  }
  std::pair<int, int> Size() const override {
    return {64, 36};
  }
  absl::Status SetVisible(bool, GstClockTime) override {
    return absl::OkStatus();
  }
  absl::StatusOr<bool> Ready() override {
    return false;
  }
  absl::Status Failure() override {
    return absl::OkStatus();
  }
  absl::Status SetLayers(bool, bool, const PreviewRinkMask*, const std::string&) override {
    return absl::OkStatus();
  }
  absl::StatusOr<hm::program::PreviewFrameCapture> Capture(size_t, std::optional<hm::preview::CaptureMetadata>*)
      override {
    return absl::NotFoundError("the test's output presents nothing");
  }
  absl::Status SetMuted(bool) override {
    return absl::OkStatus();
  }
  absl::Status SetWindow(uintptr_t) override {
    return absl::OkStatus();
  }
  absl::StatusOr<bool> SetPaused(bool) override {
    return true;
  }
  GstClockTime PausedPicture() override {
    return GST_CLOCK_TIME_NONE;
  }
  absl::StatusOr<PreviewDraws> Drawn() override {
    return PreviewDraws{};
  }
  absl::Status BeginSeek(uint32_t) override {
    return absl::OkStatus();
  }
  absl::Status SetFirstPair(GstClockTime) override {
    return absl::OkStatus();
  }
  absl::Status Finish() override {
    if (thread_.joinable())
      thread_.join();
    return absl::OkStatus();
  }
  void Cancel() override {
    if (!stopped_.exchange(true))
      hm::program::EndProgramHandoff(handoff_, GST_FLOW_FLUSHING);
  }

 private:
  void Read() {
    for (;;) {
      GstMiniObject* item = nullptr;
      const GstFlowReturn flow = hm::program::WaitProgramHandoff(handoff_, &item);
      if (item && GST_IS_BUFFER(item))
        ++*pictures_;
      const bool end = item && GST_IS_EVENT(item) && GST_EVENT_TYPE(GST_EVENT_CAST(item)) == GST_EVENT_EOS;
      if (item)
        gst_mini_object_unref(item);
      if (end) {
        hm::program::EndProgramHandoff(handoff_, GST_FLOW_EOS);
        return;
      }
      if (!item && (flow != GST_FLOW_FLUSHING || stopped_.load()))
        return;
    }
  }
  GstElement* const handoff_;
  std::atomic<int>* const pictures_;
  std::atomic<bool> stopped_{false};
  std::thread thread_;
};

// A channel with such an output behind it, and how many pictures it took.
GstElement* Channel(const PreviewChannelName& name, std::atomic<int>* pictures) {
  PreviewChannelParts parts;
  parts.channel = name;
  parts.pending_events = 10;
  parts.say = [](const std::string&) {};
  parts.frames = [](GstPad** src) {
    GstElement* identity = gst_element_factory_make("identity", nullptr);
    *src = gst_element_get_static_pad(identity, "src");
    return identity;
  };
  parts.open = [pictures](const GstCaps*, GstElement* handoff, PreviewPictureTaken) {
    return absl::StatusOr<std::unique_ptr<PreviewOutput>>(std::make_unique<Reader>(handoff, pictures));
  };
  return MakePreviewChannel(std::move(parts));
}

// A graph of stand-ins in the application's order: the sources, the stitcher, the element the tracked
// panorama leaves, what takes that panorama for Program, and the sink Program's pictures end in. The
// stitcher's and the cropper's stand-ins are queues: each of those elements takes a picture and works on it
// on a thread of its own, and that is what lets the tee before it go on to its next branch while the sinks
// behind it wait for the graph to play. The attachment adds no queue there, as NVIDIA's graph and the AMD
// launcher's have none.
struct Graph {
  GstElement* pipeline = gst_pipeline_new("graph");
  GstElement* sources = gst_element_factory_make("appsrc", "sources");
  GstElement* stitcher = gst_element_factory_make("queue", "stitcher");
  GstElement* tracked = gst_element_factory_make("identity", "tracked");
  GstElement* program = gst_element_factory_make("queue", "program");
  GstElement* shown = gst_element_factory_make("fakesink", "shown");
  std::atomic<int> program_pictures{0};
  // What the graph's bus said where the stream did not end.
  std::string error;

  Graph() {
    GstCaps* caps = gst_caps_from_string("video/x-raw(memory:NVMM),format=RGBA,width=64,height=36,framerate=30/1");
    g_object_set(sources, "caps", caps, "format", GST_FORMAT_TIME, nullptr);
    gst_caps_unref(caps);
    g_object_set(shown, "sync", FALSE, "signal-handoffs", TRUE, nullptr);
    g_signal_connect(
        shown,
        "handoff",
        G_CALLBACK(+[](GstElement*, GstBuffer*, GstPad*, gpointer count) { ++*static_cast<std::atomic<int>*>(count); }),
        &program_pictures);
    gst_bin_add_many(GST_BIN(pipeline), sources, stitcher, tracked, program, shown, nullptr);
    Expect(gst_element_link_many(sources, stitcher, tracked, program, shown, nullptr), "the test's graph is linked");
  }
  ~Graph() {
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(pipeline);
  }
  void Play(int pictures) {
    gst_element_set_state(pipeline, GST_STATE_PLAYING);
    for (int at = 0; at < pictures; ++at) {
      GstBuffer* buffer = gst_buffer_new_allocate(nullptr, 16, nullptr);
      GST_BUFFER_PTS(buffer) = at * 100;
      gst_app_src_push_buffer(GST_APP_SRC(sources), buffer);
    }
    gst_app_src_end_of_stream(GST_APP_SRC(sources));
  }
  bool Ended() {
    GstBus* bus = gst_element_get_bus(pipeline);
    GstMessage* message = gst_bus_timed_pop_filtered(
        bus, 10 * GST_SECOND, static_cast<GstMessageType>(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
    const bool ended = message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS;
    if (!message) {
      error = "no end within ten seconds";
    } else if (!ended) {
      GError* said = nullptr;
      gst_message_parse_error(message, &said, nullptr);
      error = std::string(GST_OBJECT_NAME(GST_MESSAGE_SRC(message))) + ": " + (said ? said->message : "an error");
      g_clear_error(&said);
    }
    if (message)
      gst_message_unref(message);
    gst_object_unref(bus);
    return ended;
  }
  // The element by this name, borrowed; nothing where the graph has none.
  GstElement* Named(const char* name) {
    GstElement* element = gst_bin_get_by_name(GST_BIN(pipeline), name);
    if (element)
      gst_object_unref(element);
    return element;
  }
  int Elements() {
    return GST_BIN_NUMCHILDREN(pipeline);
  }
};

// The name of the element the pad `name` of `element` is linked to, through a bin's own pad where it is
// one; nothing where the pad is not linked.
std::string Behind(GstElement* element, const char* name) {
  GstPad* pad = gst_element_get_static_pad(element, name);
  if (!pad)
    return "no pad";
  GstPad* peer = gst_pad_get_peer(pad);
  gst_object_unref(pad);
  if (!peer)
    return "";
  GstElement* owner = gst_pad_get_parent_element(peer);
  gst_object_unref(peer);
  if (!owner)
    return "nobody";
  const std::string result = GST_OBJECT_NAME(owner);
  gst_object_unref(owner);
  return result;
}

// The names of the elements a tee's branches go to, sorted.
std::vector<std::string> Branches(GstElement* tee) {
  std::vector<std::string> names;
  GstIterator* pads = gst_element_iterate_src_pads(tee);
  GValue item = G_VALUE_INIT;
  while (gst_iterator_next(pads, &item) == GST_ITERATOR_OK) {
    GstPad* peer = gst_pad_get_peer(GST_PAD(g_value_get_object(&item)));
    GstElement* owner = peer ? gst_pad_get_parent_element(peer) : nullptr;
    names.push_back(owner ? GST_OBJECT_NAME(owner) : "");
    if (owner)
      gst_object_unref(owner);
    if (peer)
      gst_object_unref(peer);
    g_value_reset(&item);
  }
  g_value_unset(&item);
  gst_iterator_free(pads);
  std::sort(names.begin(), names.end());
  return names;
}

std::string Joined(const std::vector<std::string>& names) {
  std::string text;
  for (const std::string& name : names)
    text += "[" + name + "]";
  return text;
}

void TestTheThreeChannels() {
  Graph graph;
  std::atomic<int> stitched{0}, left{0}, right{0};
  // Stitched's: behind the element the tracked panorama leaves, by a tee of NVIDIA's name for it.
  int published = 0;
  bool linked_when_published = false;
  GstElement* channel = Channel(kStitched, &stitched);
  const absl::Status attached = AttachStitchedPreview(graph.pipeline, graph.tracked, channel, [&] {
    ++published;
    GstElement* tee = graph.Named("stitched_tracking_gpu_preview_tee");
    linked_when_published = tee && Behind(graph.tracked, "src") == "stitched_tracking_gpu_preview_tee" &&
        Branches(tee) == (std::vector<std::string>{"program", "stitched_gpu_preview_sink"});
    return true;
  });
  Expect(attached.ok(), "Stitched's channel is attached: " + attached.ToString());
  Expect(published == 1 && linked_when_published, "its route is asked for once, when every link stands");
  GstElement* tee = graph.Named(kStitchedPreviewTee);
  Expect(tee != nullptr, "a tee of the name NVIDIA's builder gives its own");
  if (tee) {
    Expect(Behind(graph.tracked, "src") == kStitchedPreviewTee, "the tee stands behind the tracked panorama's element");
    Expect(
        Branches(tee) == (std::vector<std::string>{"program", "stitched_gpu_preview_sink"}),
        "it goes on to what stood there and to the channel: " + Joined(Branches(tee)));
  }
  Expect(GST_OBJECT_PARENT(channel) == GST_OBJECT(graph.pipeline), "the channel's element is the pipeline's");
  Expect(Behind(graph.sources, "src") == "stitcher", "nothing else of the graph is touched");
  GstElement* standing = StandingPreviewChannel(graph.pipeline, kStitched);
  Expect(standing == channel, "Stitched's channel stands in the graph");
  if (standing)
    gst_object_unref(standing);
  Expect(!StandingPreviewChannel(graph.pipeline, Camera(0)), "no camera's channel stands yet");

  // The left camera's: behind the sources, by a tee of the side's own.
  GstElement* first = Channel(Camera(0), &left);
  Expect(AttachCameraPreview(graph.pipeline, graph.sources, first, nullptr).ok(), "the left camera's channel");
  GstElement* cameras = graph.Named(kCameraPreviewTee);
  Expect(cameras != nullptr, "the side's tee for the cameras");
  if (cameras) {
    Expect(Behind(graph.sources, "src") == kCameraPreviewTee, "it stands behind the sources");
    Expect(
        Branches(cameras) == (std::vector<std::string>{"source0_gpu_preview_sink", "stitcher"}),
        "it goes on to the stitcher and to the camera's channel: " + Joined(Branches(cameras)));
  }
  const int with_one = graph.Elements();
  // The right camera's: one more branch of that tee, and no second tee.
  GstElement* second = Channel(Camera(1), &right);
  const int tee_held = cameras ? GST_OBJECT_REFCOUNT_VALUE(cameras) : 0;
  Expect(AttachCameraPreview(graph.pipeline, graph.sources, second, nullptr).ok(), "the right camera's channel");
  Expect(graph.Named(kCameraPreviewTee) == cameras, "the same tee serves the second camera");
  Expect(cameras && GST_OBJECT_REFCOUNT_VALUE(cameras) == tee_held, "and is let go of again once it is found");
  Expect(graph.Elements() == with_one + 1, "the second camera adds its channel and nothing else");
  if (cameras)
    Expect(
        Branches(cameras) ==
            (std::vector<std::string>{"source0_gpu_preview_sink", "source1_gpu_preview_sink", "stitcher"}),
        "the tee has a branch a camera: " + Joined(Branches(cameras)));
  for (unsigned camera = 0; camera < 2; ++camera) {
    GstElement* found = StandingPreviewChannel(graph.pipeline, Camera(camera));
    Expect(found == (camera ? second : first), "each camera's channel stands in the graph");
    if (found)
      gst_object_unref(found);
  }
  Expect(!StandingPreviewChannel(graph.pipeline, Camera(2)), "a third camera's does not");
  Expect(!StandingPreviewChannel(graph.pipeline, {PreviewPicture::kProgram, 0}), "Program's is not attached here");
  // Nor is the stitched monitor's (unit 29b), which has Stitched's name: Stitched's own channel stands in
  // this graph, and is not the monitor's.
  Expect(
      !StandingPreviewChannel(graph.pipeline, {PreviewPicture::kMonitor, 0}),
      "the stitched monitor's is not attached here, with Stitched's own standing under the same name");

  // Pictures reach what stood behind each tap, and every channel; the stream ends for all.
  graph.Play(12);
  Expect(graph.Ended(), "the stream's end reaches the pipeline through both tees: " + graph.error);
  Expect(graph.program_pictures == 12, "Program's sink took every picture: " + std::to_string(graph.program_pictures));
  Expect(
      Until([&] { return stitched == 12 && left == 12 && right == 12; }),
      "each channel took every picture: " + std::to_string(stitched) + ", " + std::to_string(left) + ", " +
          std::to_string(right));
}

// A channel's element that the test watches: gone when nothing holds it any more.
struct Watched {
  GstElement* element;
  gpointer alive;
  explicit Watched(const PreviewChannelName& name, std::atomic<int>* pictures)
      : element(Channel(name, pictures)), alive(element) {
    g_object_add_weak_pointer(G_OBJECT(element), &alive);
  }
  ~Watched() {
    if (alive)
      g_object_remove_weak_pointer(G_OBJECT(alive), &alive);
  }
};

void TestWhatAFailedAttachmentLeaves() {
  std::atomic<int> pictures{0};
  const auto as_it_was = [](Graph& graph, const std::string& what) {
    Expect(graph.Elements() == 5, what + ": no element is left in the graph");
    Expect(!graph.Named(kStitchedPreviewTee) && !graph.Named(kCameraPreviewTee), what + ": no tee is left");
    Expect(
        Behind(graph.sources, "src") == "stitcher" && Behind(graph.stitcher, "src") == "tracked" &&
            Behind(graph.tracked, "src") == "program" && Behind(graph.program, "src") == "shown",
        what + ": the links stand as they stood");
  };
  {
    // A route that is not taken: everything that was made is undone.
    Graph graph;
    Watched stitched(kStitched, &pictures);
    const absl::Status refused =
        AttachStitchedPreview(graph.pipeline, graph.tracked, stitched.element, [] { return false; });
    Expect(
        absl::IsInternal(refused) &&
            refused.message() == "Could not attach the preview of stitched: its route was not taken",
        "a route that is not taken: " + refused.ToString());
    as_it_was(graph, "a route that is not taken");
    Expect(!stitched.alive, "the channel's element is gone");
    Watched camera(Camera(1), &pictures);
    const absl::Status untaken =
        AttachCameraPreview(graph.pipeline, graph.sources, camera.element, [] { return false; });
    Expect(
        absl::IsInternal(untaken) &&
            untaken.message() == "Could not attach the preview of source1: its route was not taken",
        "a camera's route that is not taken: " + untaken.ToString());
    as_it_was(graph, "a camera's route that is not taken");
    Expect(!camera.alive, "the camera's element is gone");
    // The graph still plays as it would have.
    graph.Play(3);
    Expect(graph.Ended() && graph.program_pictures == 3, "the graph plays as it would have: " + graph.error);
  }
  {
    // A graph that has started takes no attachment.
    Graph graph;
    gst_element_set_state(graph.pipeline, GST_STATE_PAUSED);
    Watched stitched(kStitched, &pictures);
    const absl::Status started = AttachStitchedPreview(graph.pipeline, graph.tracked, stitched.element, nullptr);
    Expect(
        absl::IsInternal(started) &&
            started.message() ==
                "Could not attach the preview of stitched: Preview attachment requires its parent to be stopped",
        "a graph that has started: " + started.ToString());
    as_it_was(graph, "a graph that has started");
    Expect(!stitched.alive, "the channel's element is gone");
  }
  {
    // An element that is not the graph's, and one nothing stands behind.
    Graph graph;
    GstElement* stranger = GST_ELEMENT(gst_object_ref_sink(gst_element_factory_make("identity", "stranger")));
    Watched stitched(kStitched, &pictures);
    const absl::Status foreign = AttachStitchedPreview(graph.pipeline, stranger, stitched.element, nullptr);
    Expect(
        absl::IsInternal(foreign) &&
            foreign.message() ==
                "Could not attach the preview of stitched: Preview tap requires a parent and an upstream element in "
                "that parent",
        "an element that is not the graph's: " + foreign.ToString());
    as_it_was(graph, "an element that is not the graph's");
    Expect(!stitched.alive, "the channel's element is gone");
    gst_object_unref(stranger);
    gst_element_unlink(graph.tracked, graph.program);
    Watched loose(kStitched, &pictures);
    const absl::Status unlinked = AttachStitchedPreview(graph.pipeline, graph.tracked, loose.element, nullptr);
    Expect(
        absl::IsInternal(unlinked) &&
            unlinked.message() == "Could not attach the preview of stitched: Could not detach the original preview tap",
        "an element nothing stands behind: " + unlinked.ToString());
    Expect(graph.Elements() == 5 && !graph.Named(kStitchedPreviewTee) && !loose.alive, "nothing is left of it");
  }
  {
    // Without a graph, without the element to attach behind, without a channel.
    Graph graph;
    Watched stitched(kStitched, &pictures);
    const absl::Status graphless = AttachStitchedPreview(nullptr, graph.tracked, stitched.element, nullptr);
    Expect(
        absl::IsInvalidArgument(graphless) &&
            graphless.message() ==
                "Could not attach the preview of stitched: the graph has no element the tracked panorama leaves",
        "without a graph: " + graphless.ToString());
    Expect(!stitched.alive, "the channel's element is gone");
    Watched untracked(kStitched, &pictures);
    Expect(
        absl::IsInvalidArgument(AttachStitchedPreview(graph.pipeline, nullptr, untracked.element, nullptr)) &&
            !untracked.alive,
        "without the element the tracked panorama leaves");
    Watched camera(Camera(0), &pictures);
    const absl::Status sourceless = AttachCameraPreview(graph.pipeline, nullptr, camera.element, nullptr);
    Expect(
        absl::IsInvalidArgument(sourceless) &&
            sourceless.message() == "Could not attach the preview of source0: the graph has no sources",
        "without sources: " + sourceless.ToString());
    Expect(!camera.alive, "the camera's element is gone");
    Watched other(Camera(0), &pictures);
    Expect(
        absl::IsInvalidArgument(AttachCameraPreview(nullptr, graph.sources, other.element, nullptr)) && !other.alive,
        "a camera without a graph");
    const absl::Status channelless = AttachStitchedPreview(graph.pipeline, graph.tracked, nullptr, nullptr);
    Expect(
        absl::IsInvalidArgument(channelless) &&
            channelless.message() == "A preview was to be attached without its channel",
        "without a channel: " + channelless.ToString());
    Expect(
        absl::IsInvalidArgument(AttachCameraPreview(graph.pipeline, graph.sources, nullptr, nullptr)),
        "a camera without a channel");
    // The words name what was to be attached: an element that is no channel by its own name, and nothing
    // at all as nothing.
    const absl::Status foreign = AttachStitchedPreview(nullptr, graph.tracked, gst_bin_new("other"), nullptr);
    Expect(
        absl::IsInvalidArgument(foreign) &&
            foreign.message() ==
                "Could not attach the preview of other: the graph has no element the tracked panorama leaves",
        "an element that is no channel, by its own name: " + foreign.ToString());
    const absl::Status nothing = AttachCameraPreview(nullptr, nullptr, nullptr, nullptr);
    Expect(
        absl::IsInvalidArgument(nothing) &&
            nothing.message() == "Could not attach the preview of nothing: the graph has no sources",
        "nothing at all: " + nothing.ToString());
    // A graph that is no bin has no tee to look for.
    Watched binless(Camera(0), &pictures);
    Expect(
        !AttachCameraPreview(graph.shown, graph.sources, binless.element, nullptr).ok() && !binless.alive,
        "a camera's channel for a graph that is no bin");
    as_it_was(graph, "what was never attached");
  }
  {
    // A second camera whose route is not taken leaves the first camera's tee and channel as they were.
    Graph graph;
    std::atomic<int> left{0};
    Expect(
        AttachCameraPreview(graph.pipeline, graph.sources, Channel(Camera(0), &left), nullptr).ok(),
        "the left camera's channel");
    const int before = graph.Elements();
    Watched right(Camera(1), &pictures);
    Expect(
        !AttachCameraPreview(graph.pipeline, graph.sources, right.element, [] { return false; }).ok(),
        "the right camera's route is not taken");
    GstElement* tee = graph.Named(kCameraPreviewTee);
    Expect(
        tee && graph.Elements() == before &&
            Branches(tee) == (std::vector<std::string>{"source0_gpu_preview_sink", "stitcher"}) && !right.alive,
        "the first camera's attachment stands as it stood");
    graph.Play(5);
    Expect(
        graph.Ended() && graph.program_pictures == 5 && Until([&] { return left == 5; }), "and plays: " + graph.error);
  }
  {
    // An element that only has a channel's name is no channel that stands.
    Graph graph;
    GstElement* named = gst_bin_new("stitched_gpu_preview_sink");
    gst_bin_add(GST_BIN(graph.pipeline), named);
    const int held = GST_OBJECT_REFCOUNT_VALUE(named);
    Expect(!StandingPreviewChannel(graph.pipeline, kStitched), "an element with a channel's name alone");
    Expect(GST_OBJECT_REFCOUNT_VALUE(named) == held, "which is let go of again");
    Expect(!StandingPreviewChannel(nullptr, kStitched), "no graph, no channel");
    Expect(!StandingPreviewChannel(graph.shown, kStitched), "an element that is no bin holds none");
    Expect(!StandingPreviewChannel(graph.pipeline, Camera(0)), "nor a graph an element it has not");
  }
  {
    // A channel that stands under another channel's name is not that channel; and Program's is not found
    // here, whatever stands by its name.
    Graph graph;
    std::atomic<int> none{0};
    GstElement* cameras_under_stitched = Channel(Camera(0), &none);
    gst_object_set_name(GST_OBJECT(cameras_under_stitched), "stitched_gpu_preview_sink");
    GstElement* right_under_left = Channel(Camera(1), &none);
    gst_object_set_name(GST_OBJECT(right_under_left), "source0_gpu_preview_sink");
    gst_bin_add_many(GST_BIN(graph.pipeline), cameras_under_stitched, right_under_left, nullptr);
    Expect(
        !StandingPreviewChannel(graph.pipeline, kStitched),
        "a camera's channel under Stitched's name is not Stitched's");
    Expect(!StandingPreviewChannel(graph.pipeline, Camera(0)), "nor the right camera's the left's under its name");
    PreviewChannelParts parts;
    parts.channel = {PreviewPicture::kProgram, 0};
    parts.pending_events = 4;
    parts.say = [](const std::string&) {};
    GstElement* programs = NewProgramPreviewChannel("program_gpu_preview_sink", std::move(parts));
    Expect(programs != nullptr, "Program's channel is made");
    if (programs) {
      gst_bin_add(GST_BIN(graph.pipeline), programs);
      Expect(
          !StandingPreviewChannel(graph.pipeline, {PreviewPicture::kProgram, 0}),
          "Program's channel is not one that stands here, whatever its element is called");
    }
    // The stitched monitor's channel (unit 29b) under the name a whole Stitched channel has: not found.
    PreviewChannelParts monitors;
    monitors.channel = {PreviewPicture::kMonitor, 0};
    monitors.pending_events = 4;
    monitors.say = [](const std::string&) {};
    GstElement* monitor = NewProgramPreviewChannel("stitched_gpu_preview_sink", std::move(monitors));
    Expect(monitor != nullptr, "the stitched monitor's channel is made");
    if (monitor) {
      // The camera's channel that stood under Stitched's name goes first: a bin holds a name once.
      gst_bin_remove(GST_BIN(graph.pipeline), cameras_under_stitched);
      gst_bin_add(GST_BIN(graph.pipeline), monitor);
      Expect(
          !StandingPreviewChannel(graph.pipeline, {PreviewPicture::kMonitor, 0}) &&
              !StandingPreviewChannel(graph.pipeline, kStitched),
          "the monitor's channel is not one that stands here, for itself or for Stitched's");
    }
  }
  Expect(refusals == 0, "and GStreamer was asked nothing that it refuses: " + std::to_string(refusals.load()));
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  g_log_set_handler("GStreamer", G_LOG_LEVEL_CRITICAL, CountRefused, nullptr);
  g_log_set_handler(
      "GLib-GObject", static_cast<GLogLevelFlags>(G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING), CountRefused, nullptr);
  TestTheThreeChannels();
  TestWhatAFailedAttachmentLeaves();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
