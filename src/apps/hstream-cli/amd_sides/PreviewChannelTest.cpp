// One channel of the preview of the one application on AMD (PreviewChannel.h), with stand-ins for its
// outputs: the element's class and its four properties as the application sets and reads them, its names
// under the application's test for a preview's own error, the six callables of a route on the application's
// own route owner, each record in its order, what is kept before an output opens and given to it then, the
// capture, the hold, the mute and the window, the watch's life, and a whole channel in a pipeline: its
// output opened at the first picture, held back by a paused process, an output that cannot be opened,
// with the AMD launcher's own opener among those that fail and a branch of the stream beside the channel,
// a branch that fails behind an output that had opened, what the entry answers whoever pushes a picture,
// and the element going down with and without its stream's end; and an output that follows its pipeline to
// PAUSED and back, a lent one as an owned one, beside the process's pause, and not for a seek; and a seek
// across a channel: its output's beginning, the timeline counted from nought, the answer owed again, the
// capture's wait, the first pair; and the size of Stitched's pictures, asked of the stitcher where the
// play tracker's caps keep another. A stand-in reads the element its branch ends in as an output of the AMD
// launcher's does, on a thread of its own. No device is needed.
// docs/gpu-backend-one-application-plan.md, units 28, 28b, 29, 29b and 30m.
#include <sys/resource.h>

#include <gst-nvevent.h>
#include <gst/app/gstappsrc.h>
#include <gst/gst.h>
#include <gst/video/video.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "hstream/src/libs/program/ProgramHandoffSink.h"
#include "src/apps/hstream-cli/amd_sides/LaterCaps.h"
#include "src/apps/hstream-cli/amd_sides/PreviewChannel.h"
#include "src/apps/hstream-cli/amd_sides/PreviewOutputs.h"
#include "src/apps/hstream-cli/amd_sides/PreviewSettings.h"
#include "src/apps/hstream-cli/amd_sides/PreviewTestOutput.h"
#include "src/apps/hstream-cli/amd_sides/RunSeek.h"

namespace {
using hm::application::amd::BeginPreviewChannelSeek;
using hm::application::amd::CapturePreviewChannel;
using hm::application::amd::ChannelOfPreviewElement;
using hm::application::amd::HoldPreviewChannelPicture;
using hm::application::amd::LendPreviewOutput;
using hm::application::amd::LookAtPreviewChannel;
using hm::application::amd::MakePreviewChannel;
using hm::application::amd::MutePreviewChannel;
using hm::application::amd::NewPreviewChannelPicture;
using hm::application::amd::NewProgramPreviewChannel;
using hm::application::amd::PauseLentPreviewOutput;
using hm::application::amd::PausePreviewChannel;
using hm::application::amd::PreviewChannelDrawn;
using hm::application::amd::PreviewChannelName;
using hm::application::amd::PreviewChannelParts;
using hm::application::amd::PreviewChannelPictures;
using hm::application::amd::PreviewChannelRoute;
using hm::application::amd::PreviewChannelSeekParty;
using hm::application::amd::PreviewChannelSize;
using hm::application::amd::PreviewDraws;
using hm::application::amd::PreviewOutput;
using hm::application::amd::PreviewPicture;
using hm::application::amd::PreviewPictureTaken;
using hm::application::amd::PreviewRinkMask;
using hm::application::amd::PreviewWatch;
using hm::application::amd::RunSeek;
using hm::application::amd::SetPreviewChannelFirstPair;
using hm::application::amd::SetPreviewChannelWindow;
using hm::application::amd::SizeSaidAt;
using hm::application::amd::ShowPreviewChannelFromTheStart;
using hm::application::amd::TakeBackPreviewOutput;
using hm::application::amd::preview_test::Controls;
using hm::application::amd::preview_test::StandIn;
using hm::preview::RouteOwner;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
    // A sweep of single edits asks one thing of a run: whether anything fails. With this variable set the
    // test ends at its first failure, and does not wait out what would fail after it.
    if (std::getenv("HSTREAM_TEST_ENDS_AT_FIRST_FAILURE")) {
      std::cout << checks << " checks, " << failures << " failed" << std::endl;
      std::_Exit(1);
    }
  }
}

// The calls GLib and GStreamer refuse while the tests run: each is said as a critical message, on whichever
// thread made the call, and none is expected of a channel. The first few are printed; under a sweep of
// single edits the first one ends the test, where an edit can make a thread ask again and again.
std::atomic<int> refused{0};

void CountRefused(const gchar* domain, GLogLevelFlags, const gchar* message, gpointer) {
  if (++refused <= 5)
    std::cerr << "REFUSED: " << (domain ? domain : "") << ": " << (message ? message : "") << std::endl;
  if (std::getenv("HSTREAM_TEST_ENDS_AT_FIRST_FAILURE")) {
    std::cout << checks << " checks, a call was refused" << std::endl;
    std::_Exit(1);
  }
}

bool Until(const std::function<bool()>& holds, int milliseconds = 10000) {
  for (int waited = 0; waited < milliseconds && !holds(); waited += 5)
    g_usleep(5000);
  return holds();
}

std::string Joined(const std::vector<std::string>& lines) {
  std::string text;
  for (const std::string& line : lines)
    text += "[" + line + "]";
  return text;
}

const PreviewChannelName kProgram{PreviewPicture::kProgram, 0};
const PreviewChannelName kStitched{PreviewPicture::kStitched, 0};
// The stitched monitor's channel (unit 29b): the render sink's channel of a launch that only stitches.
const PreviewChannelName kMonitor{PreviewPicture::kMonitor, 0};
PreviewChannelName Camera(unsigned camera) {
  return {PreviewPicture::kCamera, camera};
}

// The records a test's channels say, in their order.
struct Records {
  std::mutex mutex;
  std::vector<std::string> lines;
  std::function<void(const std::string&)> Say() {
    return [this](const std::string& record) {
      std::lock_guard<std::mutex> lock(mutex);
      lines.push_back(record);
    };
  }
  std::vector<std::string> Take() {
    std::lock_guard<std::mutex> lock(mutex);
    std::vector<std::string> taken;
    taken.swap(lines);
    return taken;
  }
};

// The mask a test's channels are given, and how often it was asked for.
struct Masks {
  std::atomic<int> asked{0};
  bool has_image = true;
  std::function<PreviewRinkMask()> Provider() {
    return [this] {
      ++asked;
      PreviewRinkMask mask;
      if (has_image)
        mask.image = std::make_shared<const hm::gpu_preview::RinkMaskImage>();
      mask.file = "/games/g/_hockeymon/rink_mask_0.png";
      mask.generation = "generation-7";
      mask.authorization = "authorization-3";
      return mask;
    };
  }
};

// A channel of the test's own that nothing flows through: its output is lent to it, as Program's is.
struct Lent {
  std::shared_ptr<Controls> controls = std::make_shared<Controls>();
  GstElement* element = nullptr;
  std::unique_ptr<StandIn> output;
  PreviewPictureTaken taken;

  Lent(const PreviewChannelName& channel, Records* records, Masks* masks = nullptr) {
    PreviewChannelParts parts;
    parts.channel = channel;
    parts.pending_events = 10;
    parts.say = records->Say();
    if (masks)
      parts.rink_mask = masks->Provider();
    if (channel.picture == PreviewPicture::kProgram || channel.picture == PreviewPicture::kMonitor) {
      element = NewProgramPreviewChannel("sink_sub_bin2", std::move(parts));
    } else {
      // Never started: its opener is not asked.
      parts.open = [](const GstCaps*, GstElement*, PreviewPictureTaken) {
        return absl::StatusOr<std::unique_ptr<PreviewOutput>>(absl::InternalError("the test opens none here"));
      };
      parts.frames = [](GstPad** src) {
        GstElement* identity = gst_element_factory_make("identity", nullptr);
        *src = gst_element_get_static_pad(identity, "src");
        return identity;
      };
      element = MakePreviewChannel(std::move(parts));
    }
    if (element)
      gst_object_ref_sink(element);
  }
  ~Lent() {
    if (output)
      TakeBackPreviewOutput(element, output.get(), false);
    output.reset();
    if (element)
      gst_object_unref(element);
  }
  void Open() {
    taken = PreviewChannelPictures(element);
    output = std::make_unique<StandIn>(controls);
    LendPreviewOutput(element, output.get());
  }
};

// The application's test for a layer's property (PipelineApp.cpp, apply_preview_overlay_state).
bool IsALayer(GstElement* element, const char* name) {
  GParamSpec* spec = g_object_class_find_property(G_OBJECT_GET_CLASS(element), name);
  return spec && G_PARAM_SPEC_VALUE_TYPE(spec) == G_TYPE_BOOLEAN && (spec->flags & G_PARAM_READABLE) != 0 &&
      (spec->flags & G_PARAM_WRITABLE) != 0;
}

// The application's test for an error that is a preview's own (deepstream_app.cpp,
// message_source_is_ui_preview): the source, or a bin it stands in, has such a name.
bool IsAPreviewsOwn(GstObject* source) {
  GstObject* current = source ? GST_OBJECT(gst_object_ref(source)) : nullptr;
  while (current) {
    const gchar* name = GST_OBJECT_NAME(current);
    const bool preview = name && (g_strrstr(name, "gpu_preview") || g_strrstr(name, "hmstitcher_preview"));
    GstObject* parent = gst_object_get_parent(current);
    gst_object_unref(current);
    if (preview) {
      if (parent)
        gst_object_unref(parent);
      return true;
    }
    current = parent;
  }
  return false;
}

struct Flags {
  gboolean players = FALSE, play = FALSE, rink = FALSE;
};
Flags Read(GstElement* element) {
  Flags flags;
  g_object_get(
      G_OBJECT(element),
      "show-player-tracking",
      &flags.players,
      "show-play-tracking",
      &flags.play,
      "show-rink-mask",
      &flags.rink,
      nullptr);
  return flags;
}
// As the application sets them: the three in one call.
void Set(GstElement* element, bool players, bool play, bool rink) {
  g_object_set(
      G_OBJECT(element),
      "show-player-tracking",
      players ? TRUE : FALSE,
      "show-play-tracking",
      play ? TRUE : FALSE,
      "show-rink-mask",
      rink ? TRUE : FALSE,
      nullptr);
}
bool Are(GstElement* element, bool players, bool play, bool rink) {
  const Flags flags = Read(element);
  return (flags.players != FALSE) == players && (flags.play != FALSE) == play && (flags.rink != FALSE) == rink;
}

void TestTheClass() {
  Records records;
  Lent program(kProgram, &records), stitched(kStitched, &records), camera(Camera(1), &records);
  Expect(program.element && stitched.element && camera.element, "the three kinds of channel are made");
  if (!program.element || !stitched.element || !camera.element)
    return;
  // Which channel an element is.
  const auto is = [](GstElement* element, PreviewPicture picture, unsigned number) {
    const auto channel = ChannelOfPreviewElement(element);
    return channel && channel->picture == picture && channel->camera == number;
  };
  Expect(is(program.element, PreviewPicture::kProgram, 0), "Program's element is Program's channel");
  Expect(is(stitched.element, PreviewPicture::kStitched, 0), "Stitched's element is Stitched's channel");
  Expect(is(camera.element, PreviewPicture::kCamera, 1), "the right camera's element is its channel");
  GstElement* other = gst_bin_new("other");
  Expect(!ChannelOfPreviewElement(other), "a bin of another class is no channel");
  Expect(!ChannelOfPreviewElement(nullptr), "no element is no channel");
  gst_object_unref(gst_object_ref_sink(other));

  // Each is a bin, with the name the application's error test goes by.
  Expect(GST_IS_BIN(program.element) && GST_IS_BIN(stitched.element), "a channel is a bin");
  Expect(std::string(GST_OBJECT_NAME(program.element)) == "sink_sub_bin2", "Program's is named as its branch");
  Expect(std::string(GST_OBJECT_NAME(stitched.element)) == "stitched_gpu_preview_sink", "Stitched's element's name");
  Expect(std::string(GST_OBJECT_NAME(camera.element)) == "source1_gpu_preview_sink", "a camera's element's name");
  Expect(IsAPreviewsOwn(GST_OBJECT(stitched.element)), "an error of Stitched's element is a preview's own");
  Expect(IsAPreviewsOwn(GST_OBJECT(camera.element)), "an error of a camera's element is a preview's own");
  Expect(!IsAPreviewsOwn(GST_OBJECT(program.element)), "an error of Program's element is the run's");
  // What stands inside Stitched's and a camera's: a queue of one picture, the frame's element and the
  // element the output reads, each under the channel's name; and the pad `sink`.
  for (GstElement* element : {stitched.element, camera.element}) {
    const std::string prefix = element == stitched.element ? "stitched_gpu_preview_" : "source1_gpu_preview_";
    GstElement* queue = gst_bin_get_by_name(GST_BIN(element), (prefix + "queue").c_str());
    GstElement* handoff = gst_bin_get_by_name(GST_BIN(element), (prefix + "handoff").c_str());
    Expect(queue && handoff, prefix + ": the queue and the element the output reads");
    Expect(GST_BIN_NUMCHILDREN(element) == 3, prefix + ": three children");
    if (queue) {
      guint buffers = 0, bytes = 1;
      guint64 time = 1;
      g_object_get(queue, "max-size-buffers", &buffers, "max-size-bytes", &bytes, "max-size-time", &time, nullptr);
      Expect(buffers == 1 && bytes == 0 && time == 0, prefix + ": the queue holds one picture");
      gst_object_unref(queue);
    }
    if (handoff) {
      Expect(
          std::string(G_OBJECT_TYPE_NAME(handoff)) == "ProgramHandoffSink",
          prefix + ": the branch ends in the element an output of the launcher's reads");
      Expect(IsAPreviewsOwn(GST_OBJECT(handoff)), prefix + ": an error of that element is a preview's own");
      gst_object_unref(handoff);
    }
    GstPad* sink = gst_element_get_static_pad(element, "sink");
    Expect(sink && GST_IS_GHOST_PAD(sink) && gst_pad_get_direction(sink) == GST_PAD_SINK, prefix + ": the pad sink");
    if (sink)
      gst_object_unref(sink);
  }
  Expect(GST_BIN_NUMCHILDREN(program.element) == 0, "Program's element is for its maker to fill");

  // What is not made.
  PreviewChannelParts parts;
  parts.pending_events = 10;
  parts.open = [](const GstCaps*, GstElement*, PreviewPictureTaken) {
    return absl::StatusOr<std::unique_ptr<PreviewOutput>>(absl::InternalError("none"));
  };
  parts.frames = [](GstPad** src) {
    GstElement* identity = gst_element_factory_make("identity", nullptr);
    *src = gst_element_get_static_pad(identity, "src");
    return identity;
  };
  parts.channel = kProgram;
  Expect(!MakePreviewChannel(parts), "Program's channel is not made whole: it is the sinks' branch");
  parts.channel = kStitched;
  Expect(!NewProgramPreviewChannel("x", parts), "Stitched's channel is no branch for another to fill");
  parts.channel = Camera(0);
  Expect(!NewProgramPreviewChannel("x", parts), "nor is a camera's");
  PreviewChannelParts unopened = parts;
  unopened.open = nullptr;
  Expect(!MakePreviewChannel(unopened), "a whole channel needs its opener");
  PreviewChannelParts uncounted = parts;
  uncounted.pending_events = 0;
  Expect(!MakePreviewChannel(uncounted), "and how many events its element keeps");
  PreviewChannelParts frameless = parts;
  frameless.frames = [](GstPad** src) -> GstElement* {
    *src = nullptr;
    return nullptr;
  };
  Expect(!MakePreviewChannel(frameless), "and the element that takes its frame");
  PreviewChannelParts padless = parts;
  padless.frames = [](GstPad** src) {
    *src = nullptr;
    return gst_element_factory_make("identity", nullptr);
  };
  Expect(!MakePreviewChannel(padless), "with the pad the frame leaves by");

  // The four properties, as the application tests, sets and reads them.
  for (GstElement* element : {program.element, stitched.element, camera.element}) {
    const std::string name = GST_OBJECT_NAME(element);
    for (const char* property : {"show-player-tracking", "show-play-tracking", "show-rink-mask"})
      Expect(IsALayer(element, property), name + ": " + property + " is a readable and writable boolean");
    Expect(!IsALayer(element, "player-drawing-layers"), name + ": the drawing's layers are no boolean");
    Expect(!IsALayer(element, "show-everything"), name + ": a property it has not is no layer");
    GParamSpec* drawing = g_object_class_find_property(G_OBJECT_GET_CLASS(element), "player-drawing-layers");
    Expect(
        drawing && G_PARAM_SPEC_VALUE_TYPE(drawing) == G_TYPE_UINT &&
            (drawing->flags & G_PARAM_READWRITE) == G_PARAM_READWRITE,
        name + ": player-drawing-layers is a readable and writable number");
    Expect(Are(element, false, false, false), name + ": no layer at first");
    guint layers = 9;
    g_object_get(element, "player-drawing-layers", &layers, nullptr);
    Expect(layers == 0, name + ": no drawing at first");
    // Each of the three by itself, read back, and the others as they were.
    g_object_set(element, "show-player-tracking", TRUE, nullptr);
    Expect(Are(element, true, false, false), name + ": the players' layer alone");
    g_object_set(element, "show-play-tracking", TRUE, nullptr);
    Expect(Are(element, true, true, false), name + ": the play's layer with it");
    g_object_set(element, "show-rink-mask", TRUE, nullptr);
    Expect(Are(element, true, true, true), name + ": the rink's layer with them");
    g_object_set(element, "show-player-tracking", FALSE, nullptr);
    Expect(Are(element, false, true, true), name + ": the players' layer off again");
    Set(element, true, false, false);
    Expect(Are(element, true, false, false), name + ": the three in one call");
    Set(element, false, false, false);
    Expect(Are(element, false, false, false), name + ": all off in one call");
    // The drawing's layers are kept and read back.
    g_object_set(element, "player-drawing-layers", 31u, nullptr);
    g_object_get(element, "player-drawing-layers", &layers, nullptr);
    Expect(layers == 31, name + ": the drawing's layers are read back");
    Expect(Are(element, false, false, false), name + ": and are no layer of the preview");
    g_object_set(element, "player-drawing-layers", G_MAXUINT, nullptr);
    g_object_get(element, "player-drawing-layers", &layers, nullptr);
    Expect(layers == G_MAXUINT, name + ": every bit of the drawing's layers");
  }
  Expect(records.Take().empty(), "making channels and setting their properties says nothing");
}

std::string Selected(RouteOwner& owner, const std::string& channel, uint64_t request, int* changed = nullptr) {
  const RouteOwner::Result result = owner.select_current(channel, request, [changed] {
    if (changed)
      ++*changed;
  });
  const char* status = result.status == RouteOwner::Status::kActivated ? "activated"
      : result.status == RouteOwner::Status::kDeactivated              ? "deactivated"
      : result.status == RouteOwner::Status::kUnavailable              ? "unavailable"
      : result.status == RouteOwner::Status::kStale                    ? "stale"
      : result.status == RouteOwner::Status::kFailed                   ? "failed"
                                                                       : "other";
  return std::string(status) + ": " + result.reason;
}

std::string Deactivated(const std::string& channel, uint64_t request) {
  return "HSTREAM_PREVIEW channel=" + channel + " status=deactivated generation=" + std::to_string(request) +
      " message=GPU preview hidden and idle\n";
}
std::string Ready(const std::string& channel, uint64_t request, const std::string& size) {
  return "HSTREAM_PREVIEW channel=" + channel + " status=ready generation=" + std::to_string(request) +
      " message=First GPU frame presented resolution=" + size + "\n";
}
std::string Failed(const std::string& channel, uint64_t request, const std::string& why) {
  return "HSTREAM_PREVIEW channel=" + channel + " status=failed generation=" + std::to_string(request) +
      " message=" + why + "\n";
}

// The launch's own selection, a switch, a channel with no route, the same channel again, a request that is
// not newer, and none: on the application's route owner, as the application asks it.
void TestTheRoutes() {
  Records records;
  Lent program(kProgram, &records), stitched(kStitched, &records), camera(Camera(0), &records);
  stitched.controls->size = {1778, 468};
  camera.controls->size = {1192, 670};
  RouteOwner owner;
  // The launch names its channel under request 1 before any graph is made.
  Expect(owner.initialize_selection("program", 1), "the launch's selection is taken");
  Expect(
      owner.register_route("program", PreviewChannelRoute(program.element)) &&
          owner.register_route("stitched", PreviewChannelRoute(stitched.element)) &&
          owner.register_route("source0", PreviewChannelRoute(camera.element)),
      "the owner takes each channel's route");
  ShowPreviewChannelFromTheStart(program.element, owner.operation_generation());
  owner.reconcile_selection();
  Expect(owner.selected_channel() == "program", "the launch's channel is the selected one");
  Expect(!LookAtPreviewChannel(program.element), "nothing is owed for the launch's selection until it is armed");

  // The application selects the launch's channel again, under 2, straight after it has asked for PLAYING:
  // no output is open yet.
  int changed = 0;
  Expect(
      Selected(owner, "program", 2, &changed) == "activated: GPU preview branch re-armed",
      "the first selection arms the launch's channel again");
  Expect(changed == 0, "arming the selected channel again changes no selection");
  Expect(LookAtPreviewChannel(program.element), "an answer is owed, and no output is open to give it");
  Expect(records.Take().empty(), "nothing is said before an output is open");

  // The outputs open at their branches' first pictures: each is told what its channel is.
  program.Open();
  stitched.Open();
  camera.Open();
  Expect(
      program.controls->Calls() == std::vector<std::string>{"visible 1 0"},
      "Program's output is shown from its start: " + Joined(program.controls->Calls()));
  Expect(
      stitched.controls->Calls() == std::vector<std::string>{"visible 0 0"},
      "Stitched's output is hidden: " + Joined(stitched.controls->Calls()));
  Expect(
      camera.controls->Calls() == std::vector<std::string>{"visible 0 0"},
      "the camera's output is hidden: " + Joined(camera.controls->Calls()));
  Expect(PreviewChannelSize(program.element) == std::make_optional(std::make_pair(1192, 670)), "Program's size");
  Expect(PreviewChannelSize(stitched.element) == std::make_optional(std::make_pair(1778, 468)), "Stitched's size");
  program.controls->Clear();
  stitched.controls->Clear();
  camera.controls->Clear();

  // The window has not drawn: the answer stays owed. Then it has: `ready`, once, under the request that armed.
  Expect(LookAtPreviewChannel(program.element) && records.Take().empty(), "no answer before a picture is drawn");
  Expect(program.controls->readies == 1, "the output is asked once a look");
  program.controls->ready = true;
  Expect(!LookAtPreviewChannel(program.element), "the answer is given, and nothing more is owed");
  Expect(
      records.Take() == std::vector<std::string>{Ready("program", 2, "1192x670")},
      "Program is ready under the request that armed it");
  Expect(!LookAtPreviewChannel(program.element) && records.Take().empty(), "ready is said once");
  Expect(program.controls->readies == 2, "a channel that owes nothing does not ask its output");
  Expect(!LookAtPreviewChannel(stitched.element) && stitched.controls->readies == 0, "nor does a hidden one");

  // The pictures the outputs have taken: a selection counts from each channel's own next one.
  program.taken(0, 5000);
  program.taken(1, 5400);
  stitched.taken(0, 7000);
  stitched.taken(1, 7300);
  stitched.taken(2, 7600);

  // A switch: Program is hidden and says so, under the request that switched it off; Stitched is shown from
  // its next picture.
  Expect(Selected(owner, "stitched", 3, &changed) == "activated: GPU preview branch activated", "a switch to Stitched");
  Expect(changed == 1, "the selection's change is told once, before the channel is opened");
  Expect(
      program.controls->Calls() == std::vector<std::string>{"visible 0 401"},
      "Program is hidden: " + Joined(program.controls->Calls()));
  Expect(
      stitched.controls->Calls() == std::vector<std::string>{"visible 1 601"},
      "Stitched is shown from its own next picture: " + Joined(stitched.controls->Calls()));
  Expect(
      records.Take() == std::vector<std::string>{Deactivated("program", 3)},
      "Program says that it was switched off, under the request that did it");
  Expect(!LookAtPreviewChannel(program.element), "nothing is owed for a channel that was switched off");
  stitched.controls->ready = true;
  Expect(!LookAtPreviewChannel(stitched.element), "Stitched's answer is given");
  Expect(
      records.Take() == std::vector<std::string>{Ready("stitched", 3, "1778x468")},
      "Stitched is ready under 3, at its own size");
  program.controls->Clear();
  stitched.controls->Clear();

  // A request that is not newer changes nothing and asks no output.
  Expect(
      Selected(owner, "source0", 3, &changed) == "stale: activation generation is not newer than 3",
      "a request that is not newer is stale");
  Expect(Selected(owner, "program", 2, &changed).rfind("stale: ", 0) == 0, "and so is an older one");
  Expect(
      changed == 1 && stitched.controls->Calls().empty() && camera.controls->Calls().empty() &&
          program.controls->Calls().empty() && records.Take().empty(),
      "a stale request reaches no channel");

  // A channel with no route: the shown one is switched off and says so; nothing is shown.
  Expect(
      Selected(owner, "source1", 4, &changed) == "unavailable: the requested camera source is unavailable",
      "a camera the launch named no window for");
  Expect(
      stitched.controls->Calls() == std::vector<std::string>{"visible 0 601"},
      "Stitched is hidden: " + Joined(stitched.controls->Calls()));
  Expect(records.Take() == std::vector<std::string>{Deactivated("stitched", 4)}, "Stitched says so under 4");
  Expect(owner.selected_channel().empty() && changed == 2, "no channel is selected");
  stitched.controls->Clear();

  // The camera's channel, then the same channel again: it is armed again and answers again.
  Expect(Selected(owner, "source0", 5, &changed) == "activated: GPU preview branch activated", "the camera");
  Expect(
      camera.controls->Calls() == std::vector<std::string>{"visible 1 0"},
      "the camera, which has taken no picture, is shown from its first: " + Joined(camera.controls->Calls()));
  Expect(records.Take().empty(), "no channel was shown before it: none says it was switched off");
  camera.controls->ready = true;
  Expect(!LookAtPreviewChannel(camera.element), "the camera's answer is given");
  Expect(records.Take() == std::vector<std::string>{Ready("source0", 5, "1192x670")}, "the camera is ready under 5");
  camera.controls->Clear();
  camera.taken(0, 100);
  Expect(
      Selected(owner, "source0", 6, &changed) == "activated: GPU preview branch re-armed",
      "the shown channel asked for again");
  Expect(
      camera.controls->Calls() == std::vector<std::string>{"visible 1 1"},
      "it is shown again, from its next picture: " + Joined(camera.controls->Calls()));
  Expect(!LookAtPreviewChannel(camera.element), "and answers again");
  Expect(records.Take() == std::vector<std::string>{Ready("source0", 6, "1192x670")}, "ready under 6");
  camera.controls->Clear();

  // None: the shown channel is switched off, says so, and nothing more is owed.
  Expect(Selected(owner, "source0", 7, &changed) == "activated: GPU preview branch re-armed", "armed once more");
  Expect(Selected(owner, "none", 8, &changed) == "deactivated: all GPU preview branches are inactive", "none");
  Expect(records.Take() == std::vector<std::string>{Deactivated("source0", 8)}, "the camera says so under 8");
  Expect(
      !LookAtPreviewChannel(camera.element) && records.Take().empty(),
      "the answer that was owed under 7 is owed no longer");
  Expect(owner.explicitly_disabled(), "the owner holds no channel");
  camera.controls->Clear();
  program.controls->Clear();

  // A newer request that takes the channel while an answer is owed: the answer is the newer request's.
  Expect(Selected(owner, "program", 9, &changed) == "activated: GPU preview branch activated", "Program again");
  program.controls->ready = false;
  Expect(LookAtPreviewChannel(program.element), "owed under 9");
  Expect(Selected(owner, "program", 10, &changed) == "activated: GPU preview branch re-armed", "and under 10");
  program.controls->ready = true;
  Expect(!LookAtPreviewChannel(program.element), "answered");
  Expect(records.Take() == std::vector<std::string>{Ready("program", 10, "1192x670")}, "under 10 alone");
  program.controls->Clear();

  // A channel whose window cannot be shown is not active: the owner answers that it has failed, and the
  // channel says that it is switched off.
  stitched.controls->visible = absl::UnavailableError("the window is gone");
  Expect(
      Selected(owner, "stitched", 11, &changed) == "failed: the requested GPU preview channel has failed locally",
      "a channel that cannot be shown");
  Expect(
      records.Take() == std::vector<std::string>{Deactivated("program", 11), Deactivated("stitched", 11)},
      "Program was switched off for it, and it says that it is off too");
  Expect(owner.selected_channel().empty(), "nothing is selected after it");
  Expect(!LookAtPreviewChannel(stitched.element), "and nothing is owed for it");
  stitched.controls->visible = absl::OkStatus();
  stitched.controls->Clear();
  // The same for the selected channel asked for again.
  Expect(Selected(owner, "stitched", 12, &changed) == "activated: GPU preview branch activated", "shown again");
  stitched.controls->visible = absl::UnavailableError("the window is gone");
  Expect(
      Selected(owner, "stitched", 13, &changed) == "failed: the selected GPU preview channel cannot be re-armed",
      "the shown channel that cannot be shown again");
  stitched.controls->visible = absl::OkStatus();
  (void)records.Take();

  // Stitched's output fails while its channel is shown: said once, under the request it is shown under,
  // and its route is not active from then on.
  Expect(Selected(owner, "stitched", 14, &changed) == "activated: GPU preview branch activated", "shown once more");
  stitched.controls->ready = false;
  Expect(LookAtPreviewChannel(stitched.element) && records.Take().empty(), "its answer is owed");
  // An output that cannot say whether it is ready: the answer stays owed and nothing is said.
  stitched.controls->cannot_say_ready = absl::UnavailableError("the window does not answer");
  Expect(
      LookAtPreviewChannel(stitched.element) && records.Take().empty(),
      "an output that cannot say whether it is ready still owes its answer");
  stitched.controls->cannot_say_ready = absl::OkStatus();
  // A failure's text is said in one line, whichever way its lines end.
  stitched.controls->failure = absl::InternalError("the display\r\nwent away");
  Expect(!LookAtPreviewChannel(stitched.element), "a failed channel owes nothing");
  Expect(
      records.Take() == std::vector<std::string>{Failed("stitched", 14, "the display  went away")},
      "the failure is said in one line, under the request the channel is shown under");
  Expect(!LookAtPreviewChannel(stitched.element) && records.Take().empty(), "and is said once");
  // An output that has failed refuses to be shown, as the launcher's does.
  stitched.controls->visible = absl::FailedPreconditionError("The preview has failed: the display went away");
  Expect(
      Selected(owner, "stitched", 15, &changed) == "failed: the selected GPU preview channel cannot be re-armed",
      "asked for again, it has failed");
  (void)records.Take();
  // A failure of Program's output is the run's, which its own element says: the channel says none.
  Expect(Selected(owner, "program", 16, &changed) == "activated: GPU preview branch activated", "Program");
  program.controls->ready = false;
  program.controls->failure = absl::InternalError("an encoder");
  Expect(LookAtPreviewChannel(program.element) && records.Take().empty(), "Program's channel says no failure");
  // A hidden channel whose output has failed says nothing until it is asked for.
  camera.controls->failure = absl::InternalError("its window");
  Expect(!LookAtPreviewChannel(camera.element) && records.Take().empty(), "a hidden channel says no failure");
  Expect(
      Selected(owner, "source0", 17, &changed) == "failed: the requested GPU preview channel has failed locally",
      "asked for, a channel whose output has failed is not active");
  owner.forget_routes();
}

// The layers: one call into the output for the three, the mask where the Rink layer is asked for, what is
// kept before an output opens, and an output that refuses.
void TestTheLayers() {
  Records records;
  Masks masks;
  const std::string mask = "mask /games/g/_hockeymon/rink_mask_0.png of generation-7/authorization-3";
  for (const PreviewChannelName& channel : {kProgram, kStitched}) {
    const std::string name = hm::application::amd::PreviewChannelText(channel);
    const std::string record =
        "HSTREAM_PREVIEW_OVERLAY channel=" + name + " rink-mask=/games/g/_hockeymon/rink_mask_0.png";
    masks.asked = 0;
    masks.has_image = true;
    Lent lent(channel, &records, &masks);
    // Before an output: kept and read back; the mask is read where the layer is asked for.
    Set(lent.element, true, false, false);
    Expect(Are(lent.element, true, false, false) && masks.asked == 0, name + ": the players' layer is kept");
    Set(lent.element, true, true, true);
    Expect(Are(lent.element, true, true, true), name + ": the three layers are kept");
    Expect(masks.asked == 1, name + ": the mask is read when the Rink layer is asked for, output or none");
    // The output that opens is given them, in one call, after it is told whether it is shown.
    lent.Open();
    Expect(
        lent.controls->Calls() ==
            (std::vector<std::string>{"visible 0 0", "layers 1 1 " + mask + " record '" + record + "'"}),
        name + ": the output that opens is given the layers: " + Joined(lent.controls->Calls()));
    Expect(masks.asked == 2, name + ": with the mask");
    lent.controls->Clear();

    // As the application applies a selection: the three set in one call, one call into the output.
    Set(lent.element, true, false, false);
    Expect(
        lent.controls->Calls() == std::vector<std::string>{"layers 1 0 no mask record ''"},
        name + ": the players' layer alone, in one call: " + Joined(lent.controls->Calls()));
    Expect(masks.asked == 2, name + ": no mask is read for a selection without the Rink layer");
    lent.controls->Clear();
    Set(lent.element, false, true, true);
    Expect(
        lent.controls->Calls() == std::vector<std::string>{"layers 0 1 " + mask + " record '" + record + "'"},
        name + ": Play and Rink: " + Joined(lent.controls->Calls()));
    Expect(masks.asked == 3 && Are(lent.element, false, true, true), name + ": read back");
    lent.controls->Clear();
    // The stitched output the run is on has changed (unit 30c): a channel whose Rink layer is on gives its
    // output its layers again, on a thread of GStreamer's own, with the mask asked for again.
    hm::application::amd::FollowPreviewChannelOutput(lent.element);
    Expect(
        Until([&] { return !lent.controls->Calls().empty(); }) &&
            lent.controls->Calls() == std::vector<std::string>{"layers 0 1 " + mask + " record '" + record + "'"},
        name + ": the layers are given again for the output that plays now: " + Joined(lent.controls->Calls()));
    Expect(masks.asked == 4, name + ": with the mask asked for again");
    lent.controls->Clear();
    // One property by itself is one call too.
    g_object_set(lent.element, "show-rink-mask", FALSE, nullptr);
    Expect(
        lent.controls->Calls() == std::vector<std::string>{"layers 0 1 no mask record ''"},
        name + ": the Rink layer off: " + Joined(lent.controls->Calls()));
    lent.controls->Clear();
    // With the Rink layer off a changed output is followed by nothing.
    hm::application::amd::FollowPreviewChannelOutput(lent.element);
    Expect(
        !Until([&] { return !lent.controls->Calls().empty(); }, 200) && masks.asked == 4,
        name + ": a channel whose Rink layer is off does not follow the output");
    // The same selection again is given again: whoever sets it is answered by what the output takes.
    Set(lent.element, false, true, false);
    Expect(lent.controls->Calls().size() == 1, name + ": the same selection again is given again");
    lent.controls->Clear();
    // The drawing's layers, the element's name and its other properties reach no output.
    g_object_set(lent.element, "player-drawing-layers", 3u, nullptr);
    g_object_set(lent.element, "async-handling", FALSE, nullptr);
    g_object_set(lent.element, "message-forward", FALSE, nullptr);
    Expect(lent.controls->Calls().empty(), name + ": no other property is a layer");

    // A mask that could not be read: the layer is on and has nothing to draw.
    masks.has_image = false;
    Set(lent.element, false, false, true);
    Expect(
        lent.controls->Calls() == std::vector<std::string>{"layers 0 0 no mask record ''"},
        name + ": the Rink layer without a mask: " + Joined(lent.controls->Calls()));
    Expect(Are(lent.element, false, false, true), name + ": and reads back as set");
    masks.has_image = true;
    lent.controls->Clear();

    // An output that refuses: the layers read back as the output last took them, and the application, which
    // reads them back, finds that they did not take.
    Set(lent.element, true, false, false);
    lent.controls->Clear();
    lent.controls->layers = absl::FailedPreconditionError("Program branch has ended");
    Set(lent.element, false, true, true);
    Expect(Are(lent.element, true, false, false), name + ": layers the output refuses read back as the ones it draws");
    Expect(lent.controls->Calls().size() == 1, name + ": the output was asked once");
    lent.controls->layers = absl::OkStatus();
    Set(lent.element, false, true, true);
    Expect(Are(lent.element, false, true, true), name + ": and take once the output takes them");
    (void)records.Take();
  }
  // Without a provider of the mask the Rink layer has none.
  {
    Lent bare(kProgram, &records);
    bare.Open();
    bare.controls->Clear();
    Set(bare.element, false, false, true);
    Expect(
        bare.controls->Calls() == std::vector<std::string>{"layers 0 0 no mask record ''"},
        "a channel that was given no mask draws none: " + Joined(bare.controls->Calls()));
  }
  // An output that opens with no layer set is asked for none.
  {
    Lent plain(kStitched, &records, &masks);
    masks.asked = 0;
    plain.Open();
    Expect(
        plain.controls->Calls() == std::vector<std::string>{"visible 0 0"},
        "an output that opens without layers is given none: " + Joined(plain.controls->Calls()));
    Expect(masks.asked == 0, "and no mask is read for it");
  }
  // A camera's picture has no layers: its flags are kept and read back, and reach no output.
  {
    masks.asked = 0;
    Lent camera(Camera(0), &records, &masks);
    Set(camera.element, true, true, true);
    camera.Open();
    Expect(
        camera.controls->Calls() == std::vector<std::string>{"visible 0 0"},
        "a camera's output is given no layers when it opens: " + Joined(camera.controls->Calls()));
    camera.controls->Clear();
    Set(camera.element, false, true, true);
    Expect(camera.controls->Calls().empty() && Are(camera.element, false, true, true), "nor when they are set");
    Expect(masks.asked == 0, "and no mask is read for a camera");
    // Nor when the run's output has changed; and what is no channel follows nothing.
    hm::application::amd::FollowPreviewChannelOutput(camera.element);
    hm::application::amd::FollowPreviewChannelOutput(nullptr);
    Expect(
        !Until([&] { return !camera.controls->Calls().empty(); }, 200) && masks.asked == 0,
        "a camera's channel does not follow the output");
  }
  Expect(records.Take().empty(), "the layers say no record of the channel's");
}

void TestTheCaptureAndTheRest() {
  Records records;
  Lent program(kProgram, &records), stitched(kStitched, &records);
  // Before an output is open.
  const auto none = CapturePreviewChannel(program.element, 1024);
  Expect(
      !none.ok() && absl::IsNotFound(none.status()) &&
          none.status().message() == "GPU preview has not presented a frame",
      "a channel without an output has presented no frame: " + none.status().ToString());
  Expect(HoldPreviewChannelPicture(program.element, 1) == GST_CLOCK_TIME_NONE, "nor is one held");
  Expect(!PreviewChannelDrawn(program.element) && !PreviewChannelSize(program.element), "it has drawn nothing");
  const auto windowless = SetPreviewChannelWindow(program.element, 77);
  Expect(windowless.ok() && !*windowless, "a window given before an output is open is for its opener to name");
  // A mute before an output is open is kept for it.
  Expect(MutePreviewChannel(program.element, true).ok(), "a mute before an output is open is taken");
  ShowPreviewChannelFromTheStart(program.element, 4);
  program.Open();
  Expect(
      program.controls->Calls() == (std::vector<std::string>{"visible 1 0", "muted 1"}),
      "the output that opens is shown and muted: " + Joined(program.controls->Calls()));
  program.controls->Clear();
  Expect(MutePreviewChannel(program.element, false).ok(), "the sound is heard again");
  Expect(program.controls->Calls() == std::vector<std::string>{"muted 0"}, "the output is told");
  program.controls->muted = absl::FailedPreconditionError("The Program branch has no recorded audio");
  const absl::Status silent = MutePreviewChannel(program.element, true);
  Expect(
      !silent.ok() && silent.message() == "The Program branch has no recorded audio",
      "an output that refuses a mute says why: " + silent.ToString());
  program.controls->Clear();

  // The window.
  const auto given = SetPreviewChannelWindow(program.element, 0x1234567890abcdefULL);
  Expect(given.ok() && *given, "an open output takes a window");
  Expect(
      program.controls->Calls() == std::vector<std::string>{"window 1311768467294899695"},
      "whole: " + Joined(program.controls->Calls()));
  program.controls->window = absl::UnavailableError("no such window");
  const auto refused = SetPreviewChannelWindow(program.element, 5);
  Expect(!refused.ok() && refused.status().message() == "no such window", "an output that refuses a window says why");
  program.controls->Clear();

  // The capture: the picture, and its identity where it is of the selection the channel shows.
  hm::program::PreviewFrameCapture picture;
  picture.rgba = {1, 2, 3, 4, 5, 6, 7, 8};
  picture.width = 2;
  picture.height = 1;
  picture.time = 123456;
  picture.current = true;
  program.controls->capture = picture;
  hm::preview::CaptureMetadata metadata{};
  program.controls->metadata = metadata;
  const auto captured = CapturePreviewChannel(program.element, 32u * 1024u * 1024u);
  Expect(captured.ok(), "a capture: " + captured.status().ToString());
  if (captured.ok()) {
    Expect(
        captured->rgba == std::vector<uint8_t>({1, 2, 3, 4, 5, 6, 7, 8}) && captured->width == 2 &&
            captured->height == 1,
        "the picture's bytes and size");
    Expect(
        captured->identified && captured->request == 4 && captured->time == 123456 && captured->metadata,
        "a picture of the shown selection is identified by the request the channel is shown under");
  }
  Expect(program.controls->capture_bytes == 32u * 1024u * 1024u, "the bound is the caller's");
  // An older picture, which the window goes on showing, has no identity.
  picture.current = false;
  program.controls->capture = picture;
  const auto older = CapturePreviewChannel(program.element, 100);
  Expect(
      older.ok() && !older->identified && !older->metadata && older->request == 0 &&
          older->time == GST_CLOCK_TIME_NONE && older->width == 2,
      "a picture older than the selection has none");
  picture.current = true;
  picture.time = GST_CLOCK_TIME_NONE;
  program.controls->capture = picture;
  const auto timeless = CapturePreviewChannel(program.element, 100);
  Expect(timeless.ok() && !timeless->identified, "nor has a picture without a time");

  {
    // The element that hands the application a presented picture where a window has no channels: one
    // property, `last-sample`, read as the application reads a render sink's (PipelineApp.cpp,
    // save_preview_frame): a sample of RGBA in host memory, of the picture's size.
    const int asked_before = program.controls->captures;
    Expect(!NewPreviewChannelPicture(nullptr), "no picture's element without a channel");
    GstElement* no_channel = gst_bin_new(nullptr);
    Expect(!NewPreviewChannelPicture(no_channel), "nor for an element that is no channel");
    gst_object_unref(gst_object_ref_sink(no_channel));
    const int kept = GST_OBJECT_REFCOUNT_VALUE(program.element);
    GstElement* handed = NewPreviewChannelPicture(program.element);
    Expect(handed != nullptr, "a channel's picture as an element");
    if (handed) {
      Expect(
          !g_object_is_floating(handed) && GST_OBJECT_REFCOUNT_VALUE(handed) == 1 &&
              GST_OBJECT_REFCOUNT_VALUE(program.element) == kept + 1,
          "which is the caller's own, and keeps its channel");
      GParamSpec* spec = g_object_class_find_property(G_OBJECT_GET_CLASS(handed), "last-sample");
      Expect(
          spec && spec->value_type == GST_TYPE_SAMPLE && (spec->flags & G_PARAM_READABLE) &&
              !(spec->flags & G_PARAM_WRITABLE),
          "with a sample to read, and nothing to write");
      GstSample* sample = nullptr;
      g_object_get(handed, "last-sample", &sample, nullptr);
      Expect(sample != nullptr, "the sample is the picture the window presents");
      if (sample) {
        GstVideoInfo info;
        gst_video_info_init(&info);
        Expect(
            gst_sample_get_caps(sample) && gst_video_info_from_caps(&info, gst_sample_get_caps(sample)) &&
                GST_VIDEO_INFO_FORMAT(&info) == GST_VIDEO_FORMAT_RGBA && GST_VIDEO_INFO_WIDTH(&info) == 2 &&
                GST_VIDEO_INFO_HEIGHT(&info) == 1,
            "of the picture's format and size");
        // A picture has no rate: its caps are a still's.
        GstCaps* still = gst_caps_from_string("video/x-raw,format=RGBA,width=2,height=1,framerate=0/1");
        Expect(
            gst_sample_get_caps(sample) && gst_caps_is_equal(gst_sample_get_caps(sample), still),
            "in the caps of a still picture");
        gst_caps_unref(still);
        GstVideoFrame frame;
        const bool mapped = gst_video_frame_map(&frame, &info, gst_sample_get_buffer(sample), GST_MAP_READ);
        Expect(mapped, "which maps as a picture");
        if (mapped) {
          const uint8_t expected[] = {1, 2, 3, 4, 5, 6, 7, 8};
          Expect(
              GST_VIDEO_FRAME_PLANE_STRIDE(&frame, 0) == 8 &&
                  std::memcmp(GST_VIDEO_FRAME_PLANE_DATA(&frame, 0), expected, sizeof expected) == 0,
              "with the picture's bytes");
          gst_video_frame_unmap(&frame);
        }
        gst_sample_unref(sample);
      }
      Expect(
          program.controls->captures == asked_before + 1 && program.controls->capture_bytes == 32u * 1024u * 1024u,
          "one capture a read, of at most what a capture may read back");
      // No picture: no sample.
      program.controls->capture = absl::NotFoundError("GPU preview has not presented a frame");
      sample = reinterpret_cast<GstSample*>(1);
      g_object_get(handed, "last-sample", &sample, nullptr);
      Expect(sample == nullptr, "a window that presents no picture has no sample");
      hm::program::PreviewFrameCapture sizeless = picture;
      sizeless.rgba.clear();
      sizeless.width = sizeless.height = 0;
      program.controls->capture = sizeless;
      sample = reinterpret_cast<GstSample*>(1);
      g_object_get(handed, "last-sample", &sample, nullptr);
      Expect(sample == nullptr, "nor has a picture without a size");
      gst_object_unref(handed);
      Expect(GST_OBJECT_REFCOUNT_VALUE(program.element) == kept, "the element lets go of its channel when it goes");
    }
    // The rows below count the output's captures from where the rows above left them.
    program.controls->captures = asked_before;
    program.controls->capture = picture;
  }
  // Without the frame's metadata the identity stands alone.
  picture.time = 9;
  program.controls->capture = picture;
  program.controls->metadata.reset();
  const auto bare = CapturePreviewChannel(program.element, 100);
  Expect(bare.ok() && bare->identified && bare->time == 9 && !bare->metadata, "an identity without metadata");
  // Why there is no picture is the output's to say.
  program.controls->capture = absl::NotFoundError("The preview is hidden");
  const auto hidden = CapturePreviewChannel(program.element, 100);
  Expect(
      !hidden.ok() && absl::IsNotFound(hidden.status()) && hidden.status().message() == "The preview is hidden",
      "the output's own words for no picture: " + hidden.status().ToString());
  Expect(program.controls->captures == 5, "each capture asks the output once");
  GstElement* other = gst_bin_new("other");
  const auto foreign = CapturePreviewChannel(other, 100);
  Expect(!foreign.ok() && absl::IsInvalidArgument(foreign.status()), "an element that is no channel is refused");
  Expect(!MutePreviewChannel(other, true).ok(), "for a mute");
  Expect(!SetPreviewChannelWindow(other, 1).ok(), "for a window");
  Expect(HoldPreviewChannelPicture(other, 1) == GST_CLOCK_TIME_NONE, "it holds no picture");
  Expect(!LookAtPreviewChannel(other) && !PreviewChannelDrawn(other) && !PreviewChannelSize(other), "it owes nothing");
  const auto unpaused = PausePreviewChannel(other, true);
  Expect(unpaused.ok() && !*unpaused, "and has nothing to pause");
  Expect(!PreviewChannelPictures(other), "it has no pictures to be told of");
  LendPreviewOutput(other, program.output.get());
  Expect(!PreviewChannelRoute(other).drain, "and has no route");
  gst_object_unref(gst_object_ref_sink(other));

  // The hold: the time of the paused window's picture, under the request the channel is shown under.
  program.controls->paused_picture = 777;
  Expect(HoldPreviewChannelPicture(program.element, 4) == 777, "the picture a paused window shows");
  Expect(HoldPreviewChannelPicture(program.element, 5) == GST_CLOCK_TIME_NONE, "under another request: none");
  Expect(
      HoldPreviewChannelPicture(program.element, std::nullopt) == GST_CLOCK_TIME_NONE,
      "without a request nothing is held");
  Expect(program.controls->holds == 1, "the output is asked for the one hold that is its channel's");
  stitched.Open();
  stitched.controls->paused_picture = 5;
  Expect(HoldPreviewChannelPicture(stitched.element, 0) == GST_CLOCK_TIME_NONE, "a hidden channel holds none");
  Expect(stitched.controls->holds == 0, "and its output is not asked");

  // The process's pause is not the channel's for an output another lends it.
  const auto lender = PausePreviewChannel(program.element, true);
  Expect(lender.ok() && !*lender && program.controls->Calls().empty(), "Program's output is its lender's to pause");

  // What the window had drawn stays with the channel when the output goes; a selection that waited for one
  // of the last pictures is answered where the stream ended in order.
  RouteOwner owner;
  owner.register_route("program", PreviewChannelRoute(program.element));
  owner.select_current("program", 9, {});
  program.controls->ready = false;
  Expect(LookAtPreviewChannel(program.element), "an answer is owed at the end");
  program.controls->drawn = PreviewDraws{12, 3, 11};
  program.controls->ready = true;
  StandIn* lent = program.output.get();
  StandIn stranger(std::make_shared<Controls>());
  TakeBackPreviewOutput(program.element, &stranger, true);
  Expect(!PreviewChannelDrawn(program.element), "an output the channel was not lent is not taken back");
  TakeBackPreviewOutput(program.element, lent, true);
  program.output.reset();
  const auto drawn = PreviewChannelDrawn(program.element);
  Expect(drawn && drawn->pictures == 12 && drawn->cleared == 3 && drawn->different == 11, "what the window had drawn");
  Expect(
      records.Take() == std::vector<std::string>{Ready("program", 9, "1192x670")},
      "the selection that waited is answered from what held at the end");
  Expect(!LookAtPreviewChannel(program.element), "nothing is owed after it");
  const auto after = CapturePreviewChannel(program.element, 100);
  Expect(!after.ok() && absl::IsNotFound(after.status()), "a channel whose output has gone presents nothing");
  // An output taken back without its stream's end answers nothing that was owed.
  owner.register_route("stitched", PreviewChannelRoute(stitched.element));
  owner.select_current("stitched", 10, {});
  (void)records.Take();
  stitched.controls->ready = true;
  stitched.controls->drawn = PreviewDraws{1, 2, 1};
  TakeBackPreviewOutput(stitched.element, stitched.output.get(), false);
  stitched.output.reset();
  Expect(records.Take().empty(), "an output that did not end in order answers nothing at its end");
  const auto partial = PreviewChannelDrawn(stitched.element);
  Expect(partial && partial->pictures == 1 && partial->cleared == 2, "what it had drawn is kept all the same");
  owner.forget_routes();
}

// How often a context's sources were dispatched in so many milliseconds.
// A seek across a channel (BeginPreviewChannelSeek, unit 29): the output behind the channel begins it; the
// channel counts the output's timeline from nought again, which its next selection counts from; a channel
// the application armed owes its answer again, and one it did not arm owes none; a capture waits for the
// new place's first picture; and the first pair's time goes to the output.
void TestASeek() {
  Records records;
  Lent program(kProgram, &records), stitched(kStitched, &records);
  // Before an output is open there is nothing to retire and nothing to place.
  Expect(
      BeginPreviewChannelSeek(program.element, 5).ok() && SetPreviewChannelFirstPair(program.element, 9).ok(),
      "a channel with no output begins a seek and takes a first pair");
  GstElement* other = gst_element_factory_make("fakesink", nullptr);
  Expect(
      BeginPreviewChannelSeek(other, 5).ok() && SetPreviewChannelFirstPair(other, 9).ok() &&
          BeginPreviewChannelSeek(nullptr, 5).ok(),
      "an element that is no channel, and none, have nothing to begin");
  gst_object_unref(gst_object_ref_sink(other));

  RouteOwner owner;
  Expect(
      owner.initialize_selection("program", 1) &&
          owner.register_route("program", PreviewChannelRoute(program.element)) &&
          owner.register_route("stitched", PreviewChannelRoute(stitched.element)),
      "the owner takes the two routes");
  ShowPreviewChannelFromTheStart(program.element, 1);
  program.Open();
  stitched.Open();
  // The output takes two pictures: a selection from here counts behind them.
  program.taken(0, 1000);
  program.taken(1, 1040);
  program.controls->Clear();
  stitched.controls->Clear();

  // The launch's own selection has not been armed: a seek owes nothing for it, and the output is asked to
  // begin it under the seek's number.
  Expect(BeginPreviewChannelSeek(program.element, 11).ok(), "the seek begins at the channel");
  Expect(
      program.controls->Calls() == std::vector<std::string>{"seek 11"},
      "the output behind the channel begins the seek under its number: " + Joined(program.controls->Calls()));
  Expect(
      !LookAtPreviewChannel(program.element) && records.Take().empty(),
      "a channel the application has not armed owes no answer for the place a seek came to");
  program.controls->Clear();
  // The channel's count of the output's timeline is at nought: the application's first selection shows the
  // new timeline from its start, not from behind the two pictures of the old one.
  Expect(Selected(owner, "program", 2) == "activated: GPU preview branch re-armed", "the channel is armed");
  Expect(
      program.controls->Calls() == std::vector<std::string>{"visible 1 0"},
      "a selection behind a seek counts from the new timeline's start: " + Joined(program.controls->Calls()));
  program.controls->ready = true;
  Expect(!LookAtPreviewChannel(program.element), "the armed channel answers");
  Expect(records.Take() == std::vector<std::string>{Ready("program", 2, "1192x670")}, "ready under its request");
  // The new place's pictures are counted from 0 again, as the output says them.
  program.taken(0, 5000);
  program.taken(1, 5040);
  program.taken(2, 5080);
  program.controls->Clear();
  Expect(Selected(owner, "program", 3) == "activated: GPU preview branch re-armed", "armed again");
  Expect(
      program.controls->Calls() == std::vector<std::string>{"visible 1 81"},
      "a selection counts behind the new place's pictures: " + Joined(program.controls->Calls()));
  Expect(!LookAtPreviewChannel(program.element), "and is answered");
  Expect(records.Take() == std::vector<std::string>{Ready("program", 3, "1192x670")}, "ready under 3");
  program.controls->Clear();

  // An armed channel owes its answer again for the place a seek comes to: said under the request it is
  // shown under, once the window has drawn there. A channel that is not shown owes none.
  program.controls->ready = false;
  Expect(BeginPreviewChannelSeek(program.element, 12).ok(), "the next seek begins");
  Expect(BeginPreviewChannelSeek(stitched.element, 12).ok(), "at the hidden channel too");
  Expect(
      stitched.controls->Calls() == std::vector<std::string>{"seek 12"},
      "a hidden channel's output begins the seek as well: " + Joined(stitched.controls->Calls()));
  Expect(
      LookAtPreviewChannel(program.element) && records.Take().empty(),
      "the answer is owed again, and not given before the window has drawn the new place");
  Expect(!LookAtPreviewChannel(stitched.element), "a channel that is not shown owes none");
  program.controls->ready = true;
  Expect(!LookAtPreviewChannel(program.element), "the window has drawn the new place");
  Expect(
      records.Take() == std::vector<std::string>{Ready("program", 3, "1192x670")},
      "ready again, under the request the channel is shown under");
  Expect(!LookAtPreviewChannel(program.element) && records.Take().empty(), "once a seek");
  program.controls->Clear();
  stitched.controls->Clear();
  // A channel that is switched off owes none either, and one that is shown again is armed by its selection.
  Expect(Selected(owner, "stitched", 4) == "activated: GPU preview branch activated", "Stitched is selected");
  stitched.controls->ready = true;
  Expect(!LookAtPreviewChannel(stitched.element), "Stitched answers its selection");
  Expect(
      records.Take() == (std::vector<std::string>{Deactivated("program", 4), Ready("stitched", 4, "1192x670")}),
      "Program is switched off and Stitched is ready");
  Expect(BeginPreviewChannelSeek(program.element, 13).ok(), "a seek at a channel that was switched off");
  Expect(
      !LookAtPreviewChannel(program.element) && records.Take().empty(),
      "a channel that was switched off owes no answer");
  Expect(BeginPreviewChannelSeek(stitched.element, 13).ok(), "and at the one that is shown now");
  Expect(!LookAtPreviewChannel(stitched.element), "which answers for the seek");
  Expect(
      records.Take() == std::vector<std::string>{Ready("stitched", 4, "1192x670")},
      "Stitched is ready again under its request");
  program.controls->Clear();
  stitched.controls->Clear();

  // An output that cannot begin a seek: its status is the caller's, and nothing of the channel changes.
  stitched.taken(0, 100);
  stitched.taken(1, 140);
  stitched.controls->seek = absl::DeadlineExceededError("the output's timeline did not start again");
  const absl::Status stuck = BeginPreviewChannelSeek(stitched.element, 14);
  Expect(
      absl::IsDeadlineExceeded(stuck) && stuck.message() == "the output's timeline did not start again",
      "an output that cannot begin a seek says why: " + stuck.ToString());
  Expect(!LookAtPreviewChannel(stitched.element), "no answer is owed for a seek the output did not begin");
  stitched.controls->Clear();
  Expect(Selected(owner, "stitched", 5) == "activated: GPU preview branch re-armed", "Stitched is armed again");
  Expect(
      stitched.controls->Calls() == std::vector<std::string>{"visible 1 41"},
      "and its timeline is counted as before: " + Joined(stitched.controls->Calls()));
  stitched.controls->seek = absl::OkStatus();
  (void)LookAtPreviewChannel(stitched.element);
  (void)records.Take();
  stitched.controls->Clear();

  // The first pair of the place a seek came to goes to the output; an output that refuses it says why.
  Expect(SetPreviewChannelFirstPair(program.element, 62010904171).ok(), "the first pair's time is taken");
  Expect(
      program.controls->Calls() == std::vector<std::string>{"first pair 62010904171"},
      "by the output behind the channel: " + Joined(program.controls->Calls()));
  program.controls->first_pair = absl::FailedPreconditionError("The Program branch has no recorded audio");
  const absl::Status silent = SetPreviewChannelFirstPair(program.element, 7);
  Expect(
      !silent.ok() && silent.message() == "The Program branch has no recorded audio",
      "an output that refuses the first pair says why: " + silent.ToString());
  program.controls->first_pair = absl::OkStatus();
  program.controls->Clear();

  // A capture behind a seek waits for the first picture of the new place, for as long as its caller gives
  // it, and then asks the output; a capture with no seek before it, or behind a place's first picture,
  // asks at once.
  hm::program::PreviewFrameCapture picture;
  picture.rgba = {1, 2, 3, 4};
  picture.width = 1;
  picture.height = 1;
  picture.time = 77;
  picture.current = true;
  program.controls->capture = picture;
  const auto took = [&](GstClockTime wait) {
    const gint64 began = g_get_monotonic_time();
    const auto captured = CapturePreviewChannel(program.element, 1024, wait);
    Expect(captured.ok(), "the capture is made: " + captured.status().ToString());
    return (g_get_monotonic_time() - began) / 1000;
  };
  program.taken(0, 9000);
  Expect(took(5 * GST_SECOND) < 1000, "a capture behind a place's first picture asks at once");
  Expect(BeginPreviewChannelSeek(program.element, 15).ok(), "a seek before a capture");
  const int before = program.controls->captures;
  Expect(took(0) < 1000 && program.controls->captures == before + 1, "a capture that is given no time asks at once");
  {
    std::thread first([&] {
      g_usleep(300 * G_TIME_SPAN_MILLISECOND);
      program.taken(0, 12000);
    });
    const gint64 waited = took(20 * GST_SECOND);
    first.join();
    Expect(
        waited >= 250 && waited < 5000,
        "a capture behind a seek waits for the new place's first picture and no longer: " + std::to_string(waited) +
            " ms");
  }
  Expect(took(5 * GST_SECOND) < 1000, "the next capture asks at once");
  // The picture a capture waits for comes to the output through the channel: the first pair's time of the
  // new place is handed on before the picture is. A capture that waits holds nothing that call needs.
  Expect(BeginPreviewChannelSeek(program.element, 17).ok(), "a seek before a capture that waits");
  {
    std::atomic<gint64> placed{-1};
    std::thread first([&] {
      g_usleep(300 * G_TIME_SPAN_MILLISECOND);
      const gint64 began_at = g_get_monotonic_time();
      (void)SetPreviewChannelFirstPair(program.element, 5);
      placed = (g_get_monotonic_time() - began_at) / 1000;
      program.taken(0, 13000);
    });
    const gint64 waited = took(20 * GST_SECOND);
    first.join();
    Expect(
        placed >= 0 && placed < 1000 && waited >= 250 && waited < 5000,
        "the new place's first pair is handed to the output while a capture waits for its picture: the pair "
        "after " +
            std::to_string(placed.load()) + " ms, the capture after " + std::to_string(waited) + " ms");
  }
  Expect(BeginPreviewChannelSeek(program.element, 16).ok(), "a seek no picture follows");
  const int asked = program.controls->captures;
  const gint64 bounded = took(400 * GST_MSECOND);
  Expect(
      bounded >= 350 && bounded < 3000 && program.controls->captures == asked + 1,
      "a capture waits as long as its caller gives it and then asks the output all the same: " +
          std::to_string(bounded) + " ms");
  // The picture element of a window without channels waits as it was made to.
  GstElement* window = NewPreviewChannelPicture(program.element, 400 * GST_MSECOND);
  const gint64 began = g_get_monotonic_time();
  GstSample* sample = nullptr;
  g_object_get(window, "last-sample", &sample, nullptr);
  const gint64 through = (g_get_monotonic_time() - began) / 1000;
  Expect(sample != nullptr && through >= 350 && through < 3000, "the window's picture waits the same");
  if (sample)
    gst_sample_unref(sample);
  gst_object_unref(window);

  // Stitched's place in a run's seek (PreviewChannelSeekParty): no seek begins without the channel, and
  // what its output answered is said in the channel's name.
  const auto place = [&] {
    return PreviewChannelSeekParty(
        std::shared_ptr<GstElement>(GST_ELEMENT(gst_object_ref(stitched.element)), gst_object_unref));
  };
  stitched.controls->Clear();
  stitched.controls->seek = absl::FailedPreconditionError("Program branch has ended");
  {
    RunSeek run;
    run.Join(place());
    const absl::Status ended = run.Begin(18);
    Expect(
        absl::IsFailedPrecondition(ended) &&
            ended.message() == "The preview of stitched could not begin a seek: Program branch has ended",
        "a seek does not begin without a channel whose output cannot begin it: " + ended.ToString());
  }
  stitched.controls->seek = absl::OkStatus();
  {
    RunSeek run;
    run.Join(place());
    Expect(run.Begin(19).ok(), "and begins with one whose output does");
  }
  Expect(
      stitched.controls->Calls() == (std::vector<std::string>{"seek 18", "seek 19"}),
      "the output was asked under each seek's number: " + Joined(stitched.controls->Calls()));
  Expect(!place().ended(), "the stream's end has reached no channel whose sink has not said it");
  // A Stitched or camera preview that has failed is not an output that cannot begin: the launcher's output
  // keeps such a failure to itself and answers that it began (program/VaProgramBridge.h, BeginSeek). So
  // the seek begins and the run goes on without that preview, as in the launcher; the channel, which is
  // the one shown, says the failure once, under its request.
  (void)LookAtPreviewChannel(stitched.element);
  (void)records.Take();
  stitched.controls->Clear();
  stitched.controls->failure = absl::InternalError("its window is gone");
  {
    RunSeek run;
    run.Join(place());
    Expect(run.Begin(24).ok(), "a seek begins with a channel whose output has failed and keeps that to itself");
  }
  Expect(
      stitched.controls->Calls() == std::vector<std::string>{"seek 24"},
      "the output that has failed was asked to begin the seek: " + Joined(stitched.controls->Calls()));
  Expect(!LookAtPreviewChannel(stitched.element), "a look at the channel, which is the one shown");
  Expect(
      records.Take() == std::vector<std::string>{Failed("stitched", 5, "its window is gone")},
      "says the preview's failure once, under the request it is shown under");
  Expect(!LookAtPreviewChannel(stitched.element) && records.Take().empty(), "and nothing more is owed for it");
  // The place of an element that is no channel: it begins every seek, and no end has reached it.
  GstElement* none = gst_element_factory_make("fakesink", nullptr);
  const RunSeek::Party nobody =
      PreviewChannelSeekParty(std::shared_ptr<GstElement>(GST_ELEMENT(gst_object_ref_sink(none)), gst_object_unref));
  Expect(nobody.begin(20).ok() && !nobody.ended(), "an element that is no channel begins a seek and has had no end");
}

void Turn(GMainContext* context, int milliseconds) {
  const gint64 until = g_get_monotonic_time() + gint64{milliseconds} * 1000;
  while (g_get_monotonic_time() < until) {
    g_main_context_iteration(context, FALSE);
    g_usleep(1000);
  }
}

void TestTheWatch() {
  Records records;
  GMainContext* context = g_main_context_new();
  {
    Lent program(kProgram, &records), stitched(kStitched, &records);
    program.Open();
    stitched.Open();
    RouteOwner owner;
    owner.register_route("program", PreviewChannelRoute(program.element));
    owner.register_route("stitched", PreviewChannelRoute(stitched.element));
    PreviewWatch watch(context, 5);
    Expect(!watch.Standing(), "a watch with no channel does not stand");
    watch.Add(program.element);
    watch.Add(stitched.element);
    Turn(context, 30);
    Expect(!watch.Standing() && program.controls->readies == 0, "nor while no channel owes an answer");

    // A selection arms its channel: the timeout stands and looks, turn after turn.
    owner.select_current("program", 2, {});
    Expect(watch.Standing(), "the timeout stands once an answer is owed");
    Turn(context, 60);
    Expect(program.controls->readies >= 3, "it looks turn after turn: " + std::to_string(program.controls->readies));
    Expect(stitched.controls->readies == 0, "at the channel that owes, not at the one that does not");
    Expect(watch.Standing() && records.Take().empty(), "and stands while the answer is owed");
    // The answer is given: the timeout goes.
    program.controls->ready = true;
    Expect(
        Until([&] {
          g_main_context_iteration(context, FALSE);
          return !watch.Standing();
        }),
        "the timeout is gone once nothing is owed");
    Expect(records.Take() == std::vector<std::string>{Ready("program", 2, "1192x670")}, "the answer was the watch's");
    const int asked = program.controls->readies;
    Turn(context, 40);
    Expect(program.controls->readies == asked, "a watch that does not stand looks no more");

    // Two channels in turn: it stands until the last answer.
    program.controls->ready = false;
    owner.select_current("stitched", 3, {});
    Expect(watch.Standing(), "it stands again for the next selection");
    owner.select_current("program", 4, {});
    stitched.controls->ready = true;
    Turn(context, 40);
    Expect(watch.Standing(), "it stands while Program owes");
    program.controls->ready = true;
    Expect(
        Until([&] {
          g_main_context_iteration(context, FALSE);
          return !watch.Standing();
        }),
        "and goes with Program's answer");
    (void)records.Take();

    // The routes are forgotten while an answer is owed: the timeout is gone, and no channel tells the watch
    // any more.
    program.controls->ready = false;
    owner.select_current("program", 5, {});
    Expect(watch.Standing(), "an answer is owed");
    watch.Forget();
    Expect(!watch.Standing(), "the timeout is gone when the routes are forgotten");
    const int before = program.controls->readies;
    Turn(context, 40);
    Expect(program.controls->readies == before, "and no look follows");
    owner.select_current("program", 6, {});
    Expect(!watch.Standing(), "a channel the watch forgot does not arm it");
    // Given the channel again while its answer is owed, the watch stands at once.
    watch.Add(program.element);
    Expect(watch.Standing(), "an answer owed before the watch had the channel");
    program.controls->ready = true;
    Expect(
        Until([&] {
          g_main_context_iteration(context, FALSE);
          return !watch.Standing();
        }),
        "is given by it");
    Expect(records.Take() == std::vector<std::string>{Ready("program", 6, "1192x670")}, "under its request");
    // A seek owes the shown channel's answer again and tells the watch so: the timeout stands until the
    // window has drawn the place the seek came to, and the answer is the watch's, under the request the
    // channel is shown under.
    program.controls->ready = false;
    Expect(BeginPreviewChannelSeek(program.element, 31).ok(), "a seek begins at the channel that is shown");
    Expect(watch.Standing(), "the watch stands again for the place a seek comes to");
    program.controls->ready = true;
    Expect(
        Until([&] {
          g_main_context_iteration(context, FALSE);
          return !watch.Standing();
        }),
        "and goes once the window has drawn there");
    Expect(
        records.Take() == std::vector<std::string>{Ready("program", 6, "1192x670")},
        "ready again behind the seek, said by the watch under the channel's request");
    // An element that is no channel is not watched.
    GstElement* other = gst_bin_new("other");
    watch.Add(other);
    Expect(!watch.Standing(), "a watch does not stand for an element that is no channel");
    gst_object_unref(gst_object_ref_sink(other));

    // A watch that goes while it stands takes its timeout with it.
    program.controls->ready = false;
    {
      PreviewWatch brief(context, 5);
      brief.Add(stitched.element);
      stitched.controls->ready = false;
      owner.select_current("stitched", 7, {});
      Expect(brief.Standing(), "a second watch stands for its channel");
    }
    const int stitched_before = stitched.controls->readies;
    Turn(context, 40);
    Expect(stitched.controls->readies == stitched_before, "a watch that is gone looks no more");
    owner.select_current("stitched", 8, {});
    Expect(stitched.controls->readies == stitched_before, "and its channel arms nothing");

    // An answer that comes to be owed during a turn, at a channel the turn has looked at already: the
    // timeout stands on for it, and a later turn gives it.
    watch.Forget();
    {
      PreviewWatch late(context, 5);
      late.Add(program.element);
      Expect(!late.Standing(), "a channel that owes no answer does not arm the watch it is given to");
      late.Add(stitched.element);
      Expect(late.Standing(), "one that owes its answer does");
      const auto programs = PreviewChannelRoute(program.element);
      bool came = false;
      {
        std::lock_guard<std::mutex> lock(stitched.controls->mutex);
        // While the turn asks Stitched's output, which it looks at after Program's, Program is selected; and
        // Stitched gives its own answer in that look.
        stitched.controls->when_asked_ready = [&] {
          if (!std::exchange(came, true))
            programs.prepare(9);
        };
        stitched.controls->ready = true;
      }
      Turn(context, 30);
      {
        std::lock_guard<std::mutex> lock(stitched.controls->mutex);
        stitched.controls->when_asked_ready = nullptr;
      }
      Expect(came && late.Standing(), "the timeout stands on for an answer that came to be owed while it looked");
      program.controls->ready = true;
      Expect(
          Until([&] {
            g_main_context_iteration(context, FALSE);
            return !late.Standing();
          }),
          "and goes once that answer is given");
      const std::vector<std::string> said = records.Take();
      Expect(!said.empty() && said.back() == Ready("program", 9, "1192x670"), "which a later turn gave");
    }
    // The timeout turns once in its period, and an answer that comes to be owed while it stands makes no
    // second one: a watch of 50 ms looks a few times in 200.
    {
      PreviewWatch slow(context, 50);
      slow.Add(program.element);
      program.controls->ready = false;
      const auto programs = PreviewChannelRoute(program.element);
      programs.prepare(10);
      programs.prepare(11);
      Expect(slow.Standing(), "a slow watch stands for its channel");
      const int before = program.controls->readies;
      Turn(context, 200);
      const int looks = program.controls->readies - before;
      Expect(looks <= 5, "it looks once in its period, however often it was armed: " + std::to_string(looks));
    }
    // Two channels owe their answers at once, which the application's one selection never makes: a turn
    // looks at every channel it was given, so the second is answered while the first still owes.
    {
      PreviewWatch both(context, 5);
      both.Add(program.element);
      both.Add(stitched.element);
      program.controls->ready = false;
      stitched.controls->ready = true;
      PreviewChannelRoute(program.element).prepare(12);
      PreviewChannelRoute(stitched.element).prepare(13);
      (void)records.Take();
      Turn(context, 60);
      Expect(both.Standing(), "the watch stands while the first of two channels owes");
      Expect(
          records.Take() == std::vector<std::string>{Ready("stitched", 13, "1192x670")},
          "a turn looks at every channel: the second is answered while the first still owes");
      program.controls->ready = true;
      Expect(
          Until([&] {
            g_main_context_iteration(context, FALSE);
            return !both.Standing();
          }),
          "and the watch goes with the first one's answer");
      Expect(records.Take() == std::vector<std::string>{Ready("program", 12, "1192x670")}, "which is said too");
    }
    owner.forget_routes();
  }
  // Nothing of a watch is left on the context.
  Expect(!g_main_context_pending(context), "no source is left on the context");
  g_main_context_unref(context);
}

// A pipeline of the test's own around one whole channel: a source of the test's pictures and the channel.
struct Graph {
  Records records;
  Masks masks;
  std::shared_ptr<Controls> controls = std::make_shared<Controls>();
  // What the opener answers: an output of the test's, or this failure.
  absl::Status cannot_open;
  bool opens_none = false;
  // Called by the opener before it makes anything: a test holds an opening open with it.
  std::function<void()> opening;
  // Called by the opener once it has made its output, before it answers: a test holds the opening open
  // behind what the output's own thread does first.
  std::function<void()> made;
  std::atomic<int> opened{0};
  std::string opened_caps;
  GstElement* pipeline = nullptr;
  GstElement* source = nullptr;
  GstElement* channel = nullptr;
  GstBus* bus = nullptr;
  uint64_t pushed = 0;
  // How many of the pictures it pushed have been let go of by everything that held them.
  std::atomic<uint64_t> freed{0};
  // How many pictures reached the element the channel's branch ends in (CountAtTheEnd).
  std::atomic<int> at_the_end{0};

  // `picture_size`: who names the size of the channel's pictures, where the test has somebody
  // (PreviewChannelParts::picture_size).
  explicit Graph(
      const PreviewChannelName& name = kStitched,
      std::function<bool(int* width, int* height)> picture_size = nullptr) {
    PreviewChannelParts parts;
    parts.channel = name;
    parts.pending_events = 10;
    parts.say = records.Say();
    parts.rink_mask = masks.Provider();
    parts.picture_size = std::move(picture_size);
    parts.frames = [](GstPad** src) {
      GstElement* identity = gst_element_factory_make("identity", nullptr);
      *src = gst_element_get_static_pad(identity, "src");
      return identity;
    };
    parts.open = [this](const GstCaps* caps, GstElement* handoff, PreviewPictureTaken taken)
        -> absl::StatusOr<std::unique_ptr<PreviewOutput>> {
      ++opened;
      gchar* text = gst_caps_to_string(caps);
      opened_caps = text;
      g_free(text);
      if (opening)
        opening();
      if (!cannot_open.ok())
        return cannot_open;
      if (opens_none)
        return std::unique_ptr<PreviewOutput>();
      std::unique_ptr<PreviewOutput> output = std::make_unique<StandIn>(controls, handoff, std::move(taken));
      if (made)
        made();
      return output;
    };
    pipeline = gst_pipeline_new("graph");
    source = gst_element_factory_make("appsrc", "pictures");
    channel = MakePreviewChannel(std::move(parts));
    GstCaps* caps = gst_caps_from_string("video/x-raw(memory:NVMM),format=RGBA,width=64,height=36,framerate=30/1");
    g_object_set(source, "caps", caps, "format", GST_FORMAT_TIME, nullptr);
    gst_caps_unref(caps);
    gst_bin_add_many(GST_BIN(pipeline), source, channel, nullptr);
    Expect(gst_element_link(source, channel), "the test's source is linked to the channel");
    bus = gst_element_get_bus(pipeline);
  }
  ~Graph() {
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(bus);
    gst_object_unref(pipeline);
  }
  void Play() {
    gst_element_set_state(pipeline, GST_STATE_PLAYING);
  }
  // The next picture of the test's, counted as pushed: for its caller to push.
  GstBuffer* Picture() {
    GstBuffer* buffer = gst_buffer_new_allocate(nullptr, 16, nullptr);
    GST_BUFFER_PTS(buffer) = 1000 + pushed * 100;
    GST_BUFFER_DURATION(buffer) = 100;
    gst_mini_object_set_qdata(
        GST_MINI_OBJECT_CAST(buffer),
        g_quark_from_static_string("preview-channel-test-picture"),
        &freed,
        +[](gpointer count) { ++*static_cast<std::atomic<uint64_t>*>(count); });
    ++pushed;
    return buffer;
  }
  void Push(int pictures = 1) {
    for (int at = 0; at < pictures; ++at)
      gst_app_src_push_buffer(GST_APP_SRC(source), Picture());
  }
  void End() {
    gst_app_src_end_of_stream(GST_APP_SRC(source));
  }
  // Counts the pictures that reach the sink of the channel's branch, which an output reads.
  void CountAtTheEnd() {
    GstIterator* sinks = gst_bin_iterate_sinks(GST_BIN(channel));
    GValue item = G_VALUE_INIT;
    if (gst_iterator_next(sinks, &item) == GST_ITERATOR_OK) {
      GstPad* pad = gst_element_get_static_pad(GST_ELEMENT(g_value_get_object(&item)), "sink");
      gst_pad_add_probe(
          pad,
          GST_PAD_PROBE_TYPE_BUFFER,
          +[](GstPad*, GstPadProbeInfo*, gpointer count) {
            ++*static_cast<std::atomic<int>*>(count);
            return GST_PAD_PROBE_OK;
          },
          &at_the_end,
          nullptr);
      gst_object_unref(pad);
      g_value_unset(&item);
    } else {
      Expect(false, "the channel has a sink at its branch's end");
    }
    gst_iterator_free(sinks);
  }
  // A whole flush, sent to the source: the source stops its own task for the flush's start and starts it
  // again at the flush's stop, with a segment before its next picture. Pushed on the source's pad from the
  // test's thread instead, a flush that the source's task met between its start and its stop, on the task's
  // way to its next wait for a picture, would stop that task for good.
  bool Flush() {
    return gst_element_send_event(source, gst_event_new_flush_start()) &&
        gst_element_send_event(source, gst_event_new_flush_stop(TRUE));
  }
  // The next message of this kind, or nothing within the time.
  std::string Message(GstMessageType type, int milliseconds = 5000, std::string* from = nullptr) {
    GstMessage* message = gst_bus_timed_pop_filtered(bus, guint64(milliseconds) * GST_MSECOND, type);
    if (!message)
      return "";
    std::string text = GST_MESSAGE_TYPE_NAME(message);
    if (from)
      *from = GST_MESSAGE_SRC(message) ? GST_OBJECT_NAME(GST_MESSAGE_SRC(message)) : "";
    if (type == GST_MESSAGE_ERROR) {
      GError* error = nullptr;
      gst_message_parse_error(message, &error, nullptr);
      text = error ? error->message : "";
      g_clear_error(&error);
    }
    gst_message_unref(message);
    return text;
  }
};

// A whole channel: its output opens at the first picture and is given what the channel was asked for; it
// takes every picture; the stream's end lets it finish when the element goes down.
void TestAWholeChannel() {
  Graph graph;
  RouteOwner owner;
  owner.initialize_selection("stitched", 1);
  owner.register_route("stitched", PreviewChannelRoute(graph.channel));
  ShowPreviewChannelFromTheStart(graph.channel, 1);
  owner.reconcile_selection();
  Set(graph.channel, true, false, true);
  graph.Play();
  Expect(owner.select_current("stitched", 2, {}).reason == "GPU preview branch re-armed", "the first selection");
  g_usleep(100000);
  Expect(graph.opened == 0, "no output opens before a picture comes");
  graph.Push();
  Expect(Until([&] { return graph.controls->pictures == 1; }), "the first picture is taken by the output");
  Expect(graph.opened == 1, "the first picture opened the output, once");
  Expect(
      graph.opened_caps.find("width=(int)64") != std::string::npos &&
          graph.opened_caps.find("memory:NVMM") != std::string::npos,
      "the opener is given the picture's caps: " + graph.opened_caps);
  const std::string mask = "mask /games/g/_hockeymon/rink_mask_0.png of generation-7/authorization-3";
  const std::string record = "HSTREAM_PREVIEW_OVERLAY channel=stitched rink-mask=/games/g/_hockeymon/rink_mask_0.png";
  Expect(
      graph.controls->Calls() ==
          (std::vector<std::string>{"visible 1 0", "layers 1 0 " + mask + " record '" + record + "'"}),
      "the output that opens is given what the channel was asked for: " + Joined(graph.controls->Calls()));
  graph.controls->Clear();
  graph.Push(4);
  Expect(Until([&] { return graph.controls->pictures == 5; }), "every picture is taken");
  Expect(graph.opened == 1, "and opens nothing more");
  // The answer, from a look; then a selection counts from the channel's next picture.
  Expect(LookAtPreviewChannel(graph.channel), "the answer is owed while the window has not drawn");
  graph.controls->ready = true;
  Expect(!LookAtPreviewChannel(graph.channel), "and is given");
  Expect(graph.records.Take() == std::vector<std::string>{Ready("stitched", 2, "1192x670")}, "ready under 2");
  Expect(owner.select_current("stitched", 3, {}).reason == "GPU preview branch re-armed", "asked for again");
  Expect(
      graph.controls->Calls() == std::vector<std::string>{"visible 1 401"},
      "from the picture after the five it took: " + Joined(graph.controls->Calls()));
  graph.controls->Clear();
  graph.controls->ready = false;
  // The stream ends in order: the element's end reaches the pipeline, and going down the output is let
  // finish, not given up; what it drew is kept and the selection that waited is answered.
  graph.End();
  Expect(graph.Message(GST_MESSAGE_EOS) == "eos", "the stream's end reaches the pipeline");
  graph.controls->drawn = PreviewDraws{5, 0, 5};
  graph.controls->ready = true;
  gst_element_set_state(graph.pipeline, GST_STATE_NULL);
  Expect(
      graph.controls->Calls() == std::vector<std::string>{"finish"},
      "going down after its end the output is let finish: " + Joined(graph.controls->Calls()));
  Expect(graph.controls->finished && graph.controls->destroyed, "and has gone when the element is down");
  const auto drawn = PreviewChannelDrawn(graph.channel);
  Expect(drawn && drawn->pictures == 5 && drawn->different == 5, "what it drew is kept");
  Expect(
      graph.records.Take() == std::vector<std::string>{Ready("stitched", 3, "1192x670")},
      "the selection that waited for one of the last pictures is answered");
  // An element that has run is not started again.
  Expect(
      gst_element_set_state(graph.pipeline, GST_STATE_PAUSED) == GST_STATE_CHANGE_FAILURE,
      "a channel that has gone down is not started again");
  Expect(
      graph.Message(GST_MESSAGE_ERROR, 1000) ==
          "This preview channel has run: a pipeline makes its channels again for another run",
      "and says why");
  owner.forget_routes();
}

// A pipeline taken down with no end: the output is given up, and what it had drawn is kept.
void TestGoingDownWithoutAnEnd() {
  Graph graph(Camera(0));
  Expect(std::string(GST_OBJECT_NAME(graph.channel)) == "source0_gpu_preview_sink", "the left camera's channel");
  graph.Play();
  graph.Push(3);
  Expect(Until([&] { return graph.controls->pictures == 3; }), "three pictures are taken");
  Expect(
      graph.controls->Calls() == std::vector<std::string>{"visible 0 0"},
      "a channel nobody selected opens hidden: " + Joined(graph.controls->Calls()));
  graph.controls->Clear();
  graph.controls->drawn = PreviewDraws{0, 2, 0};
  gst_element_set_state(graph.pipeline, GST_STATE_NULL);
  Expect(
      graph.controls->Calls() == std::vector<std::string>{"cancel"},
      "going down without its end the output is given up: " + Joined(graph.controls->Calls()));
  Expect(!graph.controls->finished && graph.controls->destroyed, "it is not waited for, and has gone");
  const auto drawn = PreviewChannelDrawn(graph.channel);
  Expect(drawn && drawn->pictures == 0 && drawn->cleared == 2, "what its window had drawn is kept");
  Expect(graph.records.Take().empty(), "and nothing is said");
}

// A pipeline taken down while the stream's end is on its way through the channel. The sink the output reads
// from does not play when the end comes, as no sink does after a pipeline's first step down, and keeps it:
// the output has no end to finish by, and is given up. An output asked to finish there would be waited for
// by a pipeline that lets the end go only after the wait.
void TestGoingDownWithItsEndOnTheWay() {
  Graph graph;
  graph.Play();
  graph.Push(2);
  Expect(Until([&] { return graph.controls->pictures == 2; }), "two pictures are taken");
  graph.controls->Clear();
  GstElement* handoff = gst_bin_get_by_name(GST_BIN(graph.channel), "stitched_gpu_preview_handoff");
  Expect(handoff != nullptr, "the sink the channel's output reads from");
  if (!handoff)
    return;
  // The sink alone waits in PAUSED: the channel and its pipeline play on, and the end is pushed into them.
  gst_element_set_locked_state(handoff, TRUE);
  Expect(
      gst_element_set_state(handoff, GST_STATE_PAUSED) == GST_STATE_CHANGE_SUCCESS, "the sink is taken out of PLAYING");
  graph.End();
  Expect(
      graph.Message(GST_MESSAGE_EOS, 500).empty(),
      "an end that comes to a sink that does not play stays there: none reaches the pipeline");
  gst_element_set_locked_state(handoff, FALSE);
  graph.controls->drawn = PreviewDraws{2, 0, 2};
  // The pipeline is taken down on a thread of the test's: an element that waited here for its output
  // would not come down, and the test says so and lets the wait go, where it would stand for ever.
  std::atomic<bool> down{false};
  std::thread taking([&] {
    gst_element_set_state(graph.pipeline, GST_STATE_NULL);
    down.store(true);
  });
  const bool came_down = Until([&] { return down.load(); }, 5000);
  Expect(came_down, "the pipeline comes down while the end stands in the sink");
  if (!came_down)
    hm::program::EndProgramHandoff(handoff, GST_FLOW_EOS);
  taking.join();
  gst_object_unref(handoff);
  Expect(
      graph.controls->Calls() == std::vector<std::string>{"cancel"},
      "going down with its end kept in the sink the output is given up, not asked to finish: " +
          Joined(graph.controls->Calls()));
  Expect(!graph.controls->finished && graph.controls->destroyed, "it is not waited for, and has gone");
  const auto drawn = PreviewChannelDrawn(graph.channel);
  Expect(drawn && drawn->pictures == 2, "what its window had drawn is kept");
  Expect(graph.records.Take().empty(), "and nothing is said");
}

// An end the sink handed on, and then a flush: the flush takes the end back, and going down the output is
// given up.
void TestAFlushAfterTheEnd() {
  for (const bool whole : {false, true}) {
    // Half a flush, which still stands at the sink when the pipeline goes down; and a whole one.
    Graph graph;
    graph.Play();
    graph.Push();
    Expect(Until([&] { return graph.controls->pictures == 1; }), "a picture is taken");
    graph.End();
    Expect(graph.Message(GST_MESSAGE_EOS) == "eos", "the stream's end reaches the pipeline");
    graph.controls->Clear();
    GstPad* out = gst_element_get_static_pad(graph.source, "src");
    Expect(gst_pad_push_event(out, gst_event_new_flush_start()), "a flush begins");
    if (whole)
      Expect(gst_pad_push_event(out, gst_event_new_flush_stop(TRUE)), "and ends");
    gst_object_unref(out);
    gst_element_set_state(graph.pipeline, GST_STATE_NULL);
    Expect(
        graph.controls->Calls() == std::vector<std::string>{"cancel"},
        std::string(whole ? "after a flush" : "under a flush") +
            " the output is given up, whatever end it had been handed: " + Joined(graph.controls->Calls()));
  }
}

// A seek and the stream's end at one channel (unit 29). The application takes a seek for as long as its
// pipeline plays, and the source ends its stream by itself: the old place's end can reach the sink the
// output reads from behind the seek's beginning. That sink says the end and then hands it to its reader
// (program/ProgramHandoffSink.cpp, Event), and a flush that reaches it between the two leaves the end said
// and not handed on. The test says the end as the sink does, with nothing behind it for the reader. Until
// the seek's flush is over at the channel's entry that word is the old place's: going down, the output is
// given up. Asked to finish by it, the output would be waited for without an end, as the test's own is.
// Once the flush is over an end the sink says is the new place's, and the output is let finish by it.
void TestAnEndAcrossASeek() {
  struct Row {
    const char* name;
    // Whether the seek's flush begins before the sink says the end, and whether it ends after that.
    bool starts, stops;
    // Whether the sink says the end before the seek begins, where the output begins the seek all the same:
    // it had not read that end.
    bool before = false;
  };
  for (const Row& row : {
           Row{"behind a seek's beginning", false, false},
           Row{"behind the start of the seek's flush", true, false},
           Row{"under the seek's flush, which then ends", true, true},
           Row{"before a seek its output began", false, false, true},
       }) {
    Graph graph;
    graph.Play();
    graph.Push(2);
    Expect(Until([&] { return graph.controls->pictures == 2; }), "two pictures are taken");
    graph.controls->Clear();
    GstElement* handoff = gst_bin_get_by_name(GST_BIN(graph.channel), "stitched_gpu_preview_handoff");
    Expect(handoff != nullptr, "the sink the channel's output reads from");
    if (!handoff)
      return;
    const RunSeek::Party place = PreviewChannelSeekParty(
        std::shared_ptr<GstElement>(GST_ELEMENT(gst_object_ref(graph.channel)), gst_object_unref));
    const auto says = [&] { return gst_element_post_message(handoff, gst_message_new_eos(GST_OBJECT(handoff))); };
    if (row.before) {
      Expect(says(), "the sink says the stream's end before the seek, and hands none on");
      Expect(place.ended(), "the stream's end has reached the channel: its sink has said it");
    }
    Expect(BeginPreviewChannelSeek(graph.channel, 21).ok(), "the output begins a seek");
    // The flush's two events are sent to the source, which stops its own task for the start and starts it
    // again at the stop: pushed on its pad from this thread, they could meet that task on its way.
    if (row.starts)
      Expect(gst_element_send_event(graph.source, gst_event_new_flush_start()), "the seek's flush begins");
    if (!row.before)
      Expect(says(), "the sink says the stream's end, and hands none on");
    Expect(!place.ended(), std::string("the stream's end has not reached the channel by an end said ") + row.name);
    if (row.stops)
      Expect(gst_element_send_event(graph.source, gst_event_new_flush_stop(TRUE)), "the flush ends");
    // On a thread of the test's: an element that waited for its output here would not come down, and the
    // test says so and lets the wait go.
    std::atomic<bool> down{false};
    std::thread taking([&] {
      gst_element_set_state(graph.pipeline, GST_STATE_NULL);
      down.store(true);
    });
    const bool came_down = Until([&] { return down.load(); }, 5000);
    Expect(came_down, std::string("the pipeline comes down with an end said ") + row.name);
    if (!came_down)
      hm::program::EndProgramHandoff(handoff, GST_FLOW_EOS);
    taking.join();
    gst_object_unref(handoff);
    Expect(
        graph.controls->Calls() == (std::vector<std::string>{"seek 21", "cancel"}),
        std::string("an end the sink says ") + row.name +
            " is the old place's: the output is given up, not asked to finish: " + Joined(graph.controls->Calls()));
    Expect(!graph.controls->finished && graph.controls->destroyed, "it is not waited for, and has gone");
  }

  // The flush is over, the new place's pictures come, and its stream ends in order: that end is the
  // output's, as any end of a run without a seek.
  Graph graph;
  graph.Play();
  graph.Push(2);
  Expect(Until([&] { return graph.controls->pictures == 2; }), "two pictures are taken");
  graph.controls->Clear();
  Expect(BeginPreviewChannelSeek(graph.channel, 22).ok(), "the output begins a seek");
  Expect(graph.Flush(), "the seek's flush passes, and the source's segment after it");
  graph.Push();
  Expect(Until([&] { return graph.controls->pictures == 3; }), "a picture of the new place is taken");
  const RunSeek::Party place = PreviewChannelSeekParty(
      std::shared_ptr<GstElement>(GST_ELEMENT(gst_object_ref(graph.channel)), gst_object_unref));
  Expect(!place.ended(), "the stream's end has not reached a channel that plays the new place");
  graph.End();
  Expect(graph.Message(GST_MESSAGE_EOS) == "eos", "the new place's end reaches the pipeline");
  Expect(place.ended(), "the stream's end has reached the channel: who takes a seek is told so");
  gst_element_set_state(graph.pipeline, GST_STATE_NULL);
  Expect(
      graph.controls->Calls() == (std::vector<std::string>{"seek 22", "finish"}),
      "an end the sink says once the seek's flush is over is the output's to finish by: " +
          Joined(graph.controls->Calls()));
  Expect(graph.controls->finished && graph.controls->destroyed, "and it has finished and gone");

  // An output that cannot begin a seek: no seek begins, so the channel awaits no flush of one at its entry,
  // and the end its sink says from there is counted as any end: the output is let finish by it.
  Graph refusing;
  refusing.Play();
  refusing.Push(2);
  Expect(Until([&] { return refusing.controls->pictures == 2; }), "two pictures are taken");
  refusing.controls->Clear();
  refusing.controls->seek = absl::FailedPreconditionError("its timeline cannot start again");
  const absl::Status refused = BeginPreviewChannelSeek(refusing.channel, 25);
  Expect(
      absl::IsFailedPrecondition(refused) && refused.message() == "its timeline cannot start again",
      "an output that cannot begin a seek says why: " + refused.ToString());
  const RunSeek::Party behind = PreviewChannelSeekParty(
      std::shared_ptr<GstElement>(GST_ELEMENT(gst_object_ref(refusing.channel)), gst_object_unref));
  refusing.End();
  Expect(refusing.Message(GST_MESSAGE_EOS) == "eos", "the stream's end reaches the pipeline");
  Expect(behind.ended(), "an end said behind a seek that the output could not begin has reached the channel");
  gst_element_set_state(refusing.pipeline, GST_STATE_NULL);
  Expect(
      refusing.controls->Calls() == (std::vector<std::string>{"seek 25", "finish"}),
      "and the output is let finish by it: " + Joined(refusing.controls->Calls()));
}

// What the routes do where no output stands yet, and what a channel that is shown from the start tells an
// output that stands already.
void TestBeforeAnOutputIsOpen() {
  Records records;
  Lent program(kProgram, &records), stitched(kStitched, &records), camera(Camera(0), &records);
  Lent refusing(Camera(1), &records);
  RouteOwner owner;
  owner.initialize_selection("program", 1);
  owner.register_route("program", PreviewChannelRoute(program.element));
  owner.register_route("stitched", PreviewChannelRoute(stitched.element));
  owner.register_route("source0", PreviewChannelRoute(camera.element));
  // A channel that is not shown is not active, whoever asks.
  Expect(!PreviewChannelRoute(stitched.element).active(), "a channel that is not shown is not active");
  Expect(!PreviewChannelRoute(program.element).active(), "nor is the launch's before it is shown");
  // The launch's channel is shown from the start: active, with no output to ask.
  ShowPreviewChannelFromTheStart(program.element, 1);
  Expect(PreviewChannelRoute(program.element).active(), "the launch's channel is active from the start");
  Expect(
      HoldPreviewChannelPicture(program.element, 1) == GST_CLOCK_TIME_NONE,
      "a shown channel without an output holds no picture");
  // Another channel is asked for before its first picture: it is active, and the output that opens is told.
  Expect(
      Selected(owner, "stitched", 2) == "activated: GPU preview branch activated",
      "a channel is selected before it has an output");
  Expect(
      records.Take() == std::vector<std::string>{Deactivated("program", 2)},
      "the launch's channel says that it was switched off");
  stitched.Open();
  Expect(
      stitched.controls->Calls() == std::vector<std::string>{"visible 1 0"},
      "its output opens shown: " + Joined(stitched.controls->Calls()));
  program.Open();
  Expect(
      program.controls->Calls() == std::vector<std::string>{"visible 0 0"},
      "the launch's opens hidden: " + Joined(program.controls->Calls()));
  // A channel that is shown from the start when its output stands already: the output is shown at once.
  camera.Open();
  camera.controls->Clear();
  ShowPreviewChannelFromTheStart(camera.element, 5);
  Expect(
      camera.controls->Calls() == std::vector<std::string>{"visible 1 0"},
      "an output that stands is shown at once: " + Joined(camera.controls->Calls()));
  Expect(PreviewChannelRoute(camera.element).active(), "and its channel is active");
  Expect(!LookAtPreviewChannel(camera.element), "no answer is owed for a channel shown from the start");
  camera.controls->ready = true;
  Expect(!LookAtPreviewChannel(camera.element) && records.Take().empty(), "and none is given");
  // One whose output refuses to be shown is not active.
  refusing.Open();
  refusing.controls->Clear();
  refusing.controls->visible = absl::FailedPreconditionError("The preview has failed: no display");
  ShowPreviewChannelFromTheStart(refusing.element, 5);
  Expect(
      refusing.controls->Calls() == std::vector<std::string>{"visible 1 0"},
      "the output is asked: " + Joined(refusing.controls->Calls()));
  Expect(
      !PreviewChannelRoute(refusing.element).active(),
      "an output that refuses to be shown leaves its channel inactive");
  // One that has taken pictures when its channel is shown from the start is shown from the channel's next
  // picture, as any selection counts: the pictures it has taken stay as they were.
  Lent counted(Camera(0), &records);
  counted.Open();
  counted.taken(0, 1000);
  counted.taken(1, 1100);
  counted.controls->Clear();
  ShowPreviewChannelFromTheStart(counted.element, 6);
  Expect(
      counted.controls->Calls() == std::vector<std::string>{"visible 1 101"},
      "an output that has taken pictures is shown from the one after them: " + Joined(counted.controls->Calls()));
  owner.forget_routes();
}

// A channel that never had a picture goes down with nothing to end.
void TestGoingDownBeforeAPicture() {
  Graph graph;
  graph.Play();
  g_usleep(50000);
  gst_element_set_state(graph.pipeline, GST_STATE_NULL);
  Expect(graph.opened == 0 && graph.controls->Calls().empty(), "no output was opened or ended");
  Expect(!PreviewChannelDrawn(graph.channel), "and it has drawn nothing");
}

// An output that cannot be opened: an error of the element, which the application takes for a preview's
// own; the channel takes its pictures off the stream at its entry and answers its stream's end itself; the
// channel has failed.
void TestAnOutputThatCannotBeOpened(bool none) {
  Graph graph;
  if (none)
    graph.opens_none = true;
  else
    graph.cannot_open = absl::UnavailableError("no display");
  const std::string why = none ? "its opener made none" : "no display";
  RouteOwner owner;
  owner.initialize_selection("stitched", 1);
  owner.register_route("stitched", PreviewChannelRoute(graph.channel));
  ShowPreviewChannelFromTheStart(graph.channel, 1);
  graph.CountAtTheEnd();
  graph.Play();
  graph.Push(6);
  std::string from;
  Expect(
      graph.Message(GST_MESSAGE_ERROR, 5000, &from) == "The preview of stitched could not be opened: " + why,
      "the element says that its output could not be opened");
  Expect(from == "stitched_gpu_preview_sink", "under the name a preview's own error has: " + from);
  Expect(graph.opened == 1, "the opener was asked once");
  // An error ends a pipeline's wait for its sinks: an application whose graph plays goes on playing.
  graph.Play();
  // The branch holds nobody up: its pictures are taken at the entry and dropped, and its end reaches the
  // pipeline.
  graph.Push(20);
  graph.End();
  Expect(graph.Message(GST_MESSAGE_EOS) == "eos", "the stream's end still reaches the pipeline");
  Expect(
      graph.at_the_end == 0,
      "none of its pictures goes further than the channel's entry, the one that asked for the output included: " +
          std::to_string(graph.at_the_end.load()));
  Expect(graph.opened == 1, "and no second opening was tried");
  // The channel has failed: said once where it is shown, and its route is not active.
  Expect(!LookAtPreviewChannel(graph.channel), "a failed channel owes nothing");
  Expect(
      graph.records.Take() ==
          std::vector<std::string>{Failed("stitched", 1, "The preview of stitched could not be opened: " + why)},
      "the failure is said under the request the channel is shown under");
  Expect(!LookAtPreviewChannel(graph.channel) && graph.records.Take().empty(), "once");
  Expect(
      owner.select_current("stitched", 2, {}).status == RouteOwner::Status::kFailed,
      "asked for again, the channel has failed");
  const auto captured = CapturePreviewChannel(graph.channel, 100);
  Expect(
      !captured.ok() && captured.status().message().find("The preview has failed") == 0,
      "a capture of it says that the preview has failed: " + captured.status().ToString());
  // What a failed channel answers the rest it can be asked.
  const absl::Status muted = MutePreviewChannel(graph.channel, true);
  Expect(
      absl::IsFailedPrecondition(muted) && muted.message().find("The preview has failed") == 0,
      "a mute of it: " + muted.ToString());
  const auto window = SetPreviewChannelWindow(graph.channel, 7);
  Expect(
      !window.ok() && window.status().message().find("The preview has failed") == 0,
      "a window for it: " + window.status().ToString());
  Expect(
      HoldPreviewChannelPicture(graph.channel, 1) == GST_CLOCK_TIME_NONE,
      "it holds no picture for a paused layout frame");
  const auto paused = PausePreviewChannel(graph.channel, true);
  Expect(paused.ok() && *paused, "a pause of the process is made, with nothing of its own to pause");
  const auto resumed = PausePreviewChannel(graph.channel, false);
  Expect(resumed.ok() && *resumed, "and its resume");
  // The layers it is asked for are kept and read back, as before an output opens: the application sets a
  // selection on every channel's sink or on none (PipelineApp.cpp, apply_preview_overlay_state), and a
  // channel that shows nothing has nothing of it to refuse.
  Set(graph.channel, true, false, true);
  Expect(Are(graph.channel, true, false, true), "the layers set on a failed channel read back as they were set");
  Set(graph.channel, false, false, false);
  Expect(Are(graph.channel, false, false, false), "and so do none");
  // Behind a seek's beginning a capture of it says so at once: nothing takes a picture of the new place,
  // so there is none to wait for.
  Expect(BeginPreviewChannelSeek(graph.channel, 41).ok(), "a seek begins across a failed channel");
  const gint64 asked_at = g_get_monotonic_time();
  const auto behind = CapturePreviewChannel(graph.channel, 100, 5 * GST_SECOND);
  const gint64 answered_after = (g_get_monotonic_time() - asked_at) / 1000;
  Expect(
      !behind.ok() && behind.status().message().find("The preview has failed") == 0 && answered_after < 1000,
      "a capture of it behind a seek's beginning says at once that the preview has failed: after " +
          std::to_string(answered_after) + " ms, " + behind.status().ToString());
  gst_element_set_state(graph.pipeline, GST_STATE_NULL);
  const auto drawn = PreviewChannelDrawn(graph.channel);
  Expect(drawn && drawn->pictures == 0 && drawn->cleared == 0, "it drew nothing");
  Expect(!PreviewChannelSize(graph.channel), "and it has no preview's size: what stands in its place is given nothing");
  Expect(Until([&] { return graph.freed == graph.pushed; }), "every picture it took off the stream was let go of");
  owner.forget_routes();
}

// A failed channel that goes down without its stream's end: nothing waits for it, and nothing of it is
// left behind.
void TestAFailedChannelGoingDownWithoutAnEnd() {
  gpointer handoff = nullptr;
  uint64_t pushed = 0;
  {
    Graph graph;
    graph.cannot_open = absl::UnavailableError("no display");
    graph.Play();
    graph.Push(4);
    Expect(
        graph.Message(GST_MESSAGE_ERROR) == "The preview of stitched could not be opened: no display",
        "the element says that its output could not be opened");
    graph.Play();
    graph.Push(9);
    // Every picture is taken at the entry, with no end behind them: the branch holds nobody up.
    Expect(Until([&] { return graph.freed == graph.pushed; }), "its pictures are taken and let go of as they come");
    GstElement* element = gst_bin_get_by_name(GST_BIN(graph.channel), "stitched_gpu_preview_handoff");
    Expect(element != nullptr, "the element the output would have read");
    if (element) {
      handoff = element;
      g_object_add_weak_pointer(G_OBJECT(element), &handoff);
      gst_object_unref(element);
    }
    gst_element_set_state(graph.pipeline, GST_STATE_NULL);
    Expect(graph.opened == 1, "the opener was asked once");
    const auto drawn = PreviewChannelDrawn(graph.channel);
    Expect(drawn && drawn->pictures == 0 && drawn->cleared == 0, "it drew nothing");
    pushed = graph.pushed;
    Expect(graph.freed == pushed, "and holds none of its pictures");
  }
  Expect(pushed == 13, "thirteen pictures were pushed");
  Expect(handoff == nullptr, "nothing holds the element the output would have read");
}

// A failed channel goes on taking its branch's pictures through a pipeline that waits in PAUSED and plays
// again, as the application's pause key makes it, and through a flush. The stream's end, which the channel
// answers itself, is said again when a pipeline that waited behind it plays again, as a sink at its end
// says it (GstBaseSink): a pipeline on its way to PAUSED forgets every end it was given (unit 26c). A flush
// takes the end back: behind one the channel says none.
void TestAFailedChannelThroughAWake() {
  const int refused_before = refused.load();
  // What GStreamer warns of while this case runs: a picture that comes to a pad without its stream's start
  // or without a segment is one. The pad at a failed channel's entry keeps both, though it hands nothing on.
  static std::atomic<int> warned{0};
  warned = 0;
  const guint listening = g_log_set_handler(
      "GStreamer",
      G_LOG_LEVEL_WARNING,
      +[](const gchar*, GLogLevelFlags, const gchar*, gpointer) { ++warned; },
      nullptr);
  Graph graph;
  graph.cannot_open = absl::UnavailableError("no display");
  graph.Play();
  graph.Push(2);
  Expect(
      graph.Message(GST_MESSAGE_ERROR) == "The preview of stitched could not be opened: no display",
      "the element says that its output could not be opened");
  graph.Play();
  Expect(Until([&] { return graph.freed == graph.pushed; }), "its pictures are taken and let go of");
  Expect(
      gst_element_set_state(graph.pipeline, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE &&
          gst_element_get_state(graph.pipeline, nullptr, nullptr, 5 * GST_SECOND) == GST_STATE_CHANGE_SUCCESS,
      "the pipeline waits in PAUSED");
  graph.Play();
  graph.Push(5);
  Expect(
      Until([&] { return graph.freed == graph.pushed; }, 5000),
      "after its pipeline waited in PAUSED the branch's pictures are taken as before");
  Expect(graph.Flush(), "a flush passes, and the source's segment after it");
  graph.Push(5);
  Expect(Until([&] { return graph.freed == graph.pushed; }, 5000), "after a flush they are taken as before");
  Expect(
      graph.Message(GST_MESSAGE_EOS, 200).empty(),
      "and no end is said while the stream goes on: a segment behind a flush is no end");
  // The end the channel answers carries the number of the stream's own end, as a sink's word of it does.
  static std::atomic<guint32> ended_with{GST_SEQNUM_INVALID};
  ended_with = GST_SEQNUM_INVALID;
  GstPad* leaving = gst_element_get_static_pad(graph.source, "src");
  gst_pad_add_probe(
      leaving,
      GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
      +[](GstPad*, GstPadProbeInfo* info, gpointer) {
        if (GST_EVENT_TYPE(GST_PAD_PROBE_INFO_EVENT(info)) == GST_EVENT_EOS)
          ended_with = gst_event_get_seqnum(GST_PAD_PROBE_INFO_EVENT(info));
        return GST_PAD_PROBE_OK;
      },
      nullptr,
      nullptr);
  gst_object_unref(leaving);
  graph.End();
  GstMessage* ended = gst_bus_timed_pop_filtered(graph.bus, 5 * GST_SECOND, GST_MESSAGE_EOS);
  Expect(ended != nullptr, "and the stream's end still reaches the pipeline");
  if (ended) {
    Expect(
        ended_with != GST_SEQNUM_INVALID && gst_message_get_seqnum(ended) == ended_with,
        "under the number the stream's end has: " + std::to_string(gst_message_get_seqnum(ended)) + " and " +
            std::to_string(ended_with.load()));
    gst_message_unref(ended);
  }
  const auto waits_and_plays = [&] {
    return gst_element_set_state(graph.pipeline, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE &&
        gst_element_get_state(graph.pipeline, nullptr, nullptr, 5 * GST_SECOND) == GST_STATE_CHANGE_SUCCESS &&
        graph.Message(GST_MESSAGE_EOS, 300).empty() &&
        gst_element_set_state(graph.pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE &&
        gst_element_get_state(graph.pipeline, nullptr, nullptr, 5 * GST_SECOND) == GST_STATE_CHANGE_SUCCESS;
  };
  Expect(waits_and_plays(), "behind its end the pipeline waits, says no end while it does, and plays again");
  Expect(
      graph.Message(GST_MESSAGE_EOS) == "eos",
      "the end a failed channel answered itself is said again when its pipeline plays again");
  // A flush takes the end back: a pipeline that waits and plays behind it hears none. The flush is pushed
  // on the source's pad: sent to the source, which has ended, it would start the source's task again, and
  // the source would say its end once more.
  GstPad* out = gst_element_get_static_pad(graph.source, "src");
  Expect(
      gst_pad_push_event(out, gst_event_new_flush_start()) && gst_pad_push_event(out, gst_event_new_flush_stop(TRUE)),
      "a flush behind the end");
  gst_object_unref(out);
  Expect(waits_and_plays(), "the pipeline waits and plays again");
  Expect(graph.Message(GST_MESSAGE_EOS, 300).empty(), "an end a flush took back is not said again");
  gst_element_set_state(graph.pipeline, GST_STATE_NULL);
  Expect(graph.pushed == 12 && graph.freed == graph.pushed, "twelve pictures were pushed, and none is held");
  Expect(
      refused == refused_before,
      "no call of GLib's or GStreamer's was refused meanwhile: " + std::to_string(refused - refused_before));
  g_log_remove_handler("GStreamer", listening);
  Expect(
      warned == 0,
      "and GStreamer warned of nothing: the pictures behind a flush came with their segment: " +
          std::to_string(warned.load()));
}

// A paused process: no output opens until the resume; an open one is paused behind its picture.
void TestAPausedProcess() {
  {
    Graph graph;
    graph.Play();
    const auto before = PausePreviewChannel(graph.channel, true);
    Expect(before.ok() && *before, "a pause before any output is made, and a resume is owed");
    graph.Push();
    g_usleep(300000);
    Expect(graph.opened == 0, "no output opens while the process is paused");
    const auto resumed = PausePreviewChannel(graph.channel, false);
    Expect(resumed.ok() && *resumed, "the resume");
    Expect(
        Until([&] { return graph.controls->pictures == 1; }), "the picture that waited opens the output and goes on");
    Expect(
        graph.controls->Calls() == std::vector<std::string>{"visible 0 0"},
        "an output that opened after the resume was not paused: " + Joined(graph.controls->Calls()));
    graph.controls->Clear();
    // An open output is paused, and resumed.
    const auto paused = PausePreviewChannel(graph.channel, true);
    Expect(paused.ok() && *paused, "a pause with an open output");
    Expect(graph.controls->Calls() == std::vector<std::string>{"paused 1"}, "the output is paused");
    const auto again = PausePreviewChannel(graph.channel, false);
    Expect(again.ok() && *again, "its resume");
    Expect(
        graph.controls->Calls() == (std::vector<std::string>{"paused 1", "paused 0"}),
        "the output goes on: " + Joined(graph.controls->Calls()));
    graph.controls->Clear();
    // A resume without a pause asks the output nothing.
    (void)PausePreviewChannel(graph.channel, false);
    Expect(graph.controls->Calls().empty(), "a resume without a pause asks the output nothing");
    // An output that had nothing to pause is not resumed.
    graph.controls->paused = false;
    (void)PausePreviewChannel(graph.channel, true);
    (void)PausePreviewChannel(graph.channel, false);
    Expect(
        graph.controls->Calls() == std::vector<std::string>{"paused 1"},
        "an output with nothing to pause is not resumed: " + Joined(graph.controls->Calls()));
    graph.controls->Clear();
    // One that cannot be paused: its own status, and no output is held back from opening for it.
    graph.controls->paused = absl::InternalError("the window");
    const auto broken = PausePreviewChannel(graph.channel, true);
    Expect(!broken.ok() && broken.status().message() == "the window", "an output that cannot be paused says why");
    graph.controls->paused = true;
    graph.controls->Clear();
    // One that cannot go on: its own status too.
    graph.controls->resumed = absl::InternalError("the device");
    (void)PausePreviewChannel(graph.channel, true);
    const auto stuck = PausePreviewChannel(graph.channel, false);
    Expect(!stuck.ok() && stuck.status().message() == "the device", "an output that cannot go on says why");
    graph.controls->resumed = true;
    graph.controls->Clear();
    // Going down while its output is paused: the output cannot finish, and is given up.
    (void)PausePreviewChannel(graph.channel, true);
    graph.End();
    g_usleep(100000);
    graph.controls->Clear();
    gst_element_set_state(graph.pipeline, GST_STATE_NULL);
    Expect(
        graph.controls->Calls() == std::vector<std::string>{"cancel"},
        "a paused output is given up going down: " + Joined(graph.controls->Calls()));
    const auto gone = PausePreviewChannel(graph.channel, true);
    Expect(gone.ok() && !*gone, "a channel that has gone down has nothing to pause");
    const auto back = PausePreviewChannel(graph.channel, false);
    Expect(back.ok() && !*back, "nor to resume");
  }
  {
    // A pause that comes while an output is being opened waits for the opening, which has deadlines of its
    // own, and pauses the output once it stands.
    Graph graph;
    std::mutex gate;
    std::condition_variable turned;
    bool entered = false, released = false;
    graph.opening = [&] {
      std::unique_lock<std::mutex> lock(gate);
      entered = true;
      turned.notify_all();
      turned.wait(lock, [&] { return released; });
    };
    graph.Play();
    graph.Push();
    {
      std::unique_lock<std::mutex> lock(gate);
      turned.wait(lock, [&] { return entered; });
    }
    std::atomic<bool> answered{false};
    absl::StatusOr<bool> paused = false;
    std::thread pauser([&] {
      paused = PausePreviewChannel(graph.channel, true);
      answered = true;
    });
    g_usleep(200000);
    Expect(!answered, "a pause waits for an opening that is under way");
    {
      std::lock_guard<std::mutex> lock(gate);
      released = true;
    }
    turned.notify_all();
    pauser.join();
    Expect(paused.ok() && *paused, "the pause is made once the output stands");
    Expect(
        graph.controls->Calls() == (std::vector<std::string>{"visible 0 0", "paused 1"}),
        "the output that was being opened is paused: " + Joined(graph.controls->Calls()));
    const auto on = PausePreviewChannel(graph.channel, false);
    Expect(on.ok() && *on, "and goes on at the resume");
  }
  {
    // Going down while a first picture waits for the resume: the picture waits no longer.
    Graph graph;
    graph.Play();
    (void)PausePreviewChannel(graph.channel, true);
    graph.Push();
    g_usleep(200000);
    gst_element_set_state(graph.pipeline, GST_STATE_NULL);
    Expect(graph.opened == 0, "going down while paused before the first picture opens nothing");
  }
}
// The pipeline's wait in PAUSED: the output behind a channel is paused where its pipeline is asked to wait
// there after it played, and goes on when the pipeline plays again; a pipeline on its way down pauses
// nothing; and the output stays paused while the pipeline's wait or the process's pause holds.
void TestAPausedPipeline() {
  // The pipeline is asked to wait in PAUSED. The element an output reads takes the next picture as the one
  // it waits with, and the pipeline has changed its state once it has that picture.
  const auto waits = [](Graph& graph) {
    if (gst_element_set_state(graph.pipeline, GST_STATE_PAUSED) == GST_STATE_CHANGE_FAILURE)
      return false;
    graph.Push();
    return gst_element_get_state(graph.pipeline, nullptr, nullptr, 10 * GST_SECOND) == GST_STATE_CHANGE_SUCCESS;
  };
  const auto plays = [](Graph& graph) {
    return gst_element_set_state(graph.pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_SUCCESS;
  };
  {
    Graph graph;
    graph.Play();
    graph.Push();
    Expect(Until([&] { return graph.controls->pictures == 1; }), "the output stands and has a picture");
    graph.controls->Clear();
    Expect(waits(graph), "the pipeline is asked to wait in PAUSED, and waits");
    Expect(
        graph.controls->Calls() == std::vector<std::string>{"paused 1"},
        "the output is paused with its pipeline: " + Joined(graph.controls->Calls()));
    Expect(plays(graph), "the pipeline plays again");
    Expect(
        graph.controls->Calls() == (std::vector<std::string>{"paused 1", "paused 0"}),
        "and the output goes on: " + Joined(graph.controls->Calls()));
    Expect(Until([&] { return graph.controls->pictures == 2; }), "with the picture the pipeline waited with");
    graph.controls->Clear();
    // The process is paused while the pipeline waits: the output is paused already and is asked nothing;
    // it goes on only when both have gone, whichever goes last.
    Expect(waits(graph), "the pipeline waits again");
    const auto held = PausePreviewChannel(graph.channel, true);
    Expect(held.ok() && *held, "the process's pause while the pipeline waits");
    Expect(
        graph.controls->Calls() == std::vector<std::string>{"paused 1"},
        "the output is asked once for the two: " + Joined(graph.controls->Calls()));
    const auto on = PausePreviewChannel(graph.channel, false);
    Expect(on.ok() && *on, "the process goes on");
    Expect(
        graph.controls->Calls() == std::vector<std::string>{"paused 1"},
        "the output stays paused while its pipeline waits: " + Joined(graph.controls->Calls()));
    Expect(plays(graph), "the pipeline plays");
    Expect(
        graph.controls->Calls() == (std::vector<std::string>{"paused 1", "paused 0"}),
        "and the output goes on when the last has gone: " + Joined(graph.controls->Calls()));
    graph.controls->Clear();
    // The other way round: the process first, the pipeline's wait inside it.
    (void)PausePreviewChannel(graph.channel, true);
    Expect(waits(graph) && plays(graph), "the pipeline waits and plays");
    Expect(
        graph.controls->Calls() == std::vector<std::string>{"paused 1"},
        "an output the process paused stays paused through its pipeline's wait: " + Joined(graph.controls->Calls()));
    (void)PausePreviewChannel(graph.channel, false);
    Expect(
        graph.controls->Calls() == (std::vector<std::string>{"paused 1", "paused 0"}),
        "and goes on with the process: " + Joined(graph.controls->Calls()));
    graph.controls->Clear();
    // An output that had nothing to pause is not asked to go on.
    graph.controls->paused = false;
    Expect(waits(graph) && plays(graph), "the pipeline waits and plays");
    Expect(
        graph.controls->Calls() == std::vector<std::string>{"paused 1"},
        "an output with nothing to pause is not resumed: " + Joined(graph.controls->Calls()));
    graph.controls->paused = true;
    graph.controls->Clear();
    // A seek pauses nothing either (unit 29): the application takes its pipeline to PAUSED while it
    // replaces the sources, between the seek's beginning and its end, and an output that has begun a seek
    // goes on reading. Once the seek is over a wait in PAUSED pauses the output again.
    Expect(RunSeek::OfTheRun().Begin(31).ok() && RunSeek::OfTheRun().UnderWay(), "a seek is under way");
    Expect(waits(graph) && plays(graph), "the pipeline waits and plays for the seek");
    Expect(
        graph.controls->Calls().empty(),
        "no output is paused for a seek's wait in PAUSED: " + Joined(graph.controls->Calls()));
    RunSeek::OfTheRun().Flushed();
    RunSeek::OfTheRun().End();
    Expect(waits(graph), "the pipeline waits once the seek is over");
    Expect(
        graph.controls->Calls() == std::vector<std::string>{"paused 1"},
        "and the output is paused with it as before: " + Joined(graph.controls->Calls()));
    Expect(plays(graph), "the pipeline plays");
    graph.controls->Clear();
    // A pipeline on its way down passes through PAUSED and pauses nothing: the output is given up.
    gst_element_set_state(graph.pipeline, GST_STATE_NULL);
    Expect(
        graph.controls->Calls() == std::vector<std::string>{"cancel"},
        "a pipeline that goes down pauses no output: " + Joined(graph.controls->Calls()));
  }
  {
    // The order at the element's own change of state: the output is paused before the element's children
    // are, so that its clock stands still from the picture it has, and goes on only once they play again.
    Graph graph;
    graph.Play();
    graph.Push();
    Expect(Until([&] { return graph.controls->pictures == 1; }), "the output stands and has a picture");
    GstElement* handoff = gst_bin_get_by_name(GST_BIN(graph.channel), "stitched_gpu_preview_handoff");
    Expect(handoff != nullptr, "the sink the channel's output reads from");
    if (handoff) {
      std::string at_the_pause, at_the_resume;
      {
        std::lock_guard<std::mutex> lock(graph.controls->mutex);
        graph.controls->when_paused = [&](bool paused) {
          (paused ? at_the_pause : at_the_resume) = gst_element_state_get_name(GST_STATE(handoff));
        };
      }
      Expect(waits(graph) && plays(graph), "the pipeline waits and plays");
      {
        std::lock_guard<std::mutex> lock(graph.controls->mutex);
        graph.controls->when_paused = nullptr;
      }
      Expect(
          at_the_pause == "PLAYING",
          "the output is paused while the element's children still play: its sink was in " + at_the_pause);
      Expect(at_the_resume == "PLAYING", "and goes on only once they play again: its sink was in " + at_the_resume);
      gst_object_unref(handoff);
    }
  }
  {
    // A channel below its pipeline's own level, as the render sink's stands in the sinks' bins: what it
    // follows is its pipeline, not the bin it stands in. A pipeline that waits pauses its output; one on its
    // way down pauses none, though the bin around the channel is asked for PAUSED on that way.
    Records records;
    Lent program(kProgram, &records);
    GstElement* pipeline = gst_pipeline_new("below");
    GstElement* around = gst_bin_new("sink_bin");
    gst_bin_add(GST_BIN(around), program.element);
    gst_bin_add(GST_BIN(pipeline), around);
    const auto to = [&](GstState state) { return gst_element_set_state(pipeline, state) != GST_STATE_CHANGE_FAILURE; };
    Expect(to(GST_STATE_PLAYING), "a pipeline with a channel inside a bin plays");
    program.Open();
    program.controls->Clear();
    Expect(to(GST_STATE_PAUSED) && to(GST_STATE_PLAYING), "the pipeline waits and plays");
    Expect(
        program.controls->Calls() == (std::vector<std::string>{"paused 1", "paused 0"}),
        "a channel inside a bin follows its pipeline's wait: " + Joined(program.controls->Calls()));
    program.controls->Clear();
    gst_element_set_state(pipeline, GST_STATE_NULL);
    Expect(
        program.controls->Calls().empty(),
        "and a pipeline on its way down pauses no output of a channel inside a bin: " +
            Joined(program.controls->Calls()));
    gst_object_unref(pipeline);
  }
  {
    // An output that cannot be paused with its pipeline: an error of the element, in the output's name. An
    // error fails a pipeline's change of state that is still under way, so nothing more is asked of this
    // pipeline.
    Graph graph;
    graph.Play();
    graph.Push();
    Expect(Until([&] { return graph.controls->pictures == 1; }), "the output stands and has a picture");
    graph.controls->paused = absl::InternalError("the window");
    gst_element_set_state(graph.pipeline, GST_STATE_PAUSED);
    std::string from;
    Expect(
        graph.Message(GST_MESSAGE_ERROR, 5000, &from) == "The preview of stitched could not be paused: the window" &&
            from == "stitched_gpu_preview_sink",
        "an output that cannot be paused with its pipeline is the element's error");
  }
  {
    // One that cannot go on when its pipeline plays again.
    Graph graph;
    graph.Play();
    graph.Push();
    Expect(Until([&] { return graph.controls->pictures == 1; }), "the output stands and has a picture");
    graph.controls->resumed = absl::InternalError("the device");
    Expect(waits(graph), "the pipeline waits");
    gst_element_set_state(graph.pipeline, GST_STATE_PLAYING);
    std::string from;
    Expect(
        graph.Message(GST_MESSAGE_ERROR, 5000, &from) == "The preview of stitched could not be resumed: the device" &&
            from == "stitched_gpu_preview_sink",
        "an output that cannot go on with its pipeline is the element's error");
  }
  {
    // The element its output reads changes its state without waiting for a picture: a pipeline that is
    // asked to wait in PAUSED has waited at once, with no picture on its way to the channel.
    Graph graph;
    GstElement* handoff = gst_bin_get_by_name(GST_BIN(graph.channel), "stitched_gpu_preview_handoff");
    Expect(handoff != nullptr, "the channel's element for its output");
    if (handoff) {
      gboolean waits_for_a_picture = TRUE;
      g_object_get(handoff, "async", &waits_for_a_picture, nullptr);
      Expect(!waits_for_a_picture, "which does not wait for a picture at a change of state");
      gst_object_unref(handoff);
    }
    Expect(
        gst_element_set_state(graph.pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_SUCCESS,
        "a pipeline with a channel plays without a picture");
    graph.Push();
    Expect(Until([&] { return graph.controls->pictures == 1; }), "the output stands and has a picture");
    Expect(
        gst_element_set_state(graph.pipeline, GST_STATE_PAUSED) == GST_STATE_CHANGE_SUCCESS,
        "and waits in PAUSED without another");
    Expect(gst_element_set_state(graph.pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_SUCCESS, "and plays again");
  }
  for (const bool while_the_children_change : {true, false}) {
    // A sink that changes its state without waiting for a picture can still say that an asynchronous change
    // of its state is done: GstBaseSink commits a state that is pending from its streaming thread, where a
    // picture reaches the sink in the moment of the change, and posts the message whatever `async` is. A bin
    // that is not the pipeline takes such a message, on the way to PLAYING, for the end of its own change:
    // it lets go of the state it was going to and leaves the rest to its parent. The channel would then stay
    // in PAUSED under a pipeline that plays, until the pipeline's continuation of its own state came by on
    // another thread, and a wait of the pipeline's that came first would pause no output. The message is
    // said here at the two places a channel's change of state has: while its children change (at the sink's
    // own report that it plays, which is where a sink says it), and while its output is asked to go on.
    // The pipeline's state lock is the test's from the moment the pipeline plays until it waits again, so
    // that no continuation gets in between.
    Graph graph;
    graph.Play();
    graph.Push();
    Expect(Until([&] { return graph.controls->pictures == 1; }), "the output stands and has a picture");
    GstElement* handoff = gst_bin_get_by_name(GST_BIN(graph.channel), "stitched_gpu_preview_handoff");
    Expect(handoff != nullptr, "the sink the channel's output reads from");
    if (!handoff)
      continue;
    graph.controls->Clear();
    const auto done = [](GstElement* sink) {
      gst_element_post_message(sink, gst_message_new_async_done(GST_OBJECT(sink), GST_CLOCK_TIME_NONE));
    };
    const auto state_of = [](GstElement* element) {
      GstState state = GST_STATE_NULL;
      const GstStateChangeReturn changed = gst_element_get_state(element, &state, nullptr, 0);
      return std::string(gst_element_state_get_name(state)) + "/" + gst_element_state_change_return_get_name(changed);
    };
    Expect(waits(graph), "the pipeline waits");
    Expect(
        graph.controls->Calls() == std::vector<std::string>{"paused 1"},
        "and the output with it: " + Joined(graph.controls->Calls()));
    graph.controls->Clear();
    gst_bus_set_flushing(graph.bus, TRUE);
    gst_bus_set_flushing(graph.bus, FALSE);
    static std::atomic<int> said_while_the_children_change{0};
    said_while_the_children_change = 0;
    if (while_the_children_change) {
      gst_bus_set_sync_handler(
          graph.bus,
          +[](GstBus*, GstMessage* message, gpointer sink) -> GstBusSyncReply {
            if (GST_MESSAGE_TYPE(message) != GST_MESSAGE_STATE_CHANGED || GST_MESSAGE_SRC(message) != GST_OBJECT(sink))
              return GST_BUS_PASS;
            GstState to = GST_STATE_NULL;
            gst_message_parse_state_changed(message, nullptr, &to, nullptr);
            if (to == GST_STATE_PLAYING && said_while_the_children_change.fetch_add(1) == 0)
              gst_element_post_message(
                  GST_ELEMENT(sink), gst_message_new_async_done(GST_OBJECT(sink), GST_CLOCK_TIME_NONE));
            return GST_BUS_PASS;
          },
          handoff,
          nullptr);
    } else {
      std::lock_guard<std::mutex> lock(graph.controls->mutex);
      graph.controls->when_paused = [&](bool paused) {
        if (!paused)
          done(handoff);
      };
    }
    GST_STATE_LOCK(graph.pipeline);
    Expect(plays(graph), "the pipeline plays again, and the sink says an async-done meanwhile");
    if (while_the_children_change) {
      gst_bus_set_sync_handler(graph.bus, nullptr, nullptr, nullptr);
      Expect(said_while_the_children_change == 1, "the sink said it while the channel's children changed");
    }
    {
      std::lock_guard<std::mutex> lock(graph.controls->mutex);
      graph.controls->when_paused = nullptr;
    }
    Expect(
        state_of(graph.channel) == "PLAYING/SUCCESS",
        "the channel plays, whatever its sink said: " + state_of(graph.channel));
    Expect(
        graph.controls->Calls() == std::vector<std::string>{"paused 0"},
        "its output goes on, once: " + Joined(graph.controls->Calls()));
    Expect(waits(graph), "the pipeline waits again, before anything could continue its state");
    GST_STATE_UNLOCK(graph.pipeline);
    Expect(
        graph.controls->Calls() == (std::vector<std::string>{"paused 0", "paused 1"}),
        "and the output is paused with it: " + Joined(graph.controls->Calls()));
    GstMessage* said = gst_bus_pop_filtered(graph.bus, GST_MESSAGE_ASYNC_DONE);
    Expect(said == nullptr, "the pipeline was told of no asynchronous change of state");
    if (said)
      gst_message_unref(said);
    Expect(plays(graph), "the pipeline plays");
    Expect(Until([&] { return graph.controls->pictures == 3; }), "with the pictures the pipeline waited with");
    // The start of such a change is kept from the pipeline as well: a bin that is told of one while it
    // plays takes its own state for lost and goes back to PAUSED until the end is said.
    gst_element_post_message(handoff, gst_message_new_async_start(GST_OBJECT(handoff)));
    Expect(
        state_of(graph.channel) == "PLAYING/SUCCESS" && state_of(graph.pipeline) == "PLAYING/SUCCESS",
        "a start of an asynchronous change, said by the sink, loses no state: the channel " + state_of(graph.channel) +
            ", the pipeline " + state_of(graph.pipeline));
    done(handoff);
    said = gst_bus_pop_filtered(graph.bus, GstMessageType(GST_MESSAGE_ASYNC_START | GST_MESSAGE_ASYNC_DONE));
    Expect(said == nullptr, "and neither message reaches the pipeline's bus");
    if (said)
      gst_message_unref(said);
    gst_object_unref(handoff);
  }
  for (const bool played : {false, true}) {
    // A pipeline that waits in PAUSED with no output behind its channel pauses nothing, whether it had
    // played before the wait or not: the output opens at the first picture, in a pipeline that waits, and
    // is not paused. From then on it follows its pipeline.
    Graph graph;
    if (played)
      graph.Play();
    Expect(waits(graph), "a pipeline waits, and its first picture comes");
    Expect(Until([&] { return graph.opened == 1; }), "which opens the output");
    Expect(plays(graph), "the pipeline plays");
    Expect(Until([&] { return graph.controls->pictures == 1; }), "and the output takes the picture");
    Expect(
        graph.controls->Calls() == std::vector<std::string>{"visible 0 0"},
        "an output that opened in a waiting pipeline is neither paused nor resumed: " +
            Joined(graph.controls->Calls()));
    graph.controls->Clear();
    Expect(waits(graph) && plays(graph), "the pipeline waits and plays");
    Expect(
        graph.controls->Calls() == (std::vector<std::string>{"paused 1", "paused 0"}),
        "from then on it follows its pipeline: " + Joined(graph.controls->Calls()));
  }
  {
    // Program's channel, whose output is lent: it follows the pipeline as any other, and the process's
    // pause, which its lender asks, goes through the same place.
    Records records;
    Lent program(kProgram, &records);
    GstElement* pipeline = gst_pipeline_new("program");
    gst_bin_add(GST_BIN(pipeline), program.element);
    GstBus* bus = gst_element_get_bus(pipeline);
    const auto to = [&](GstState state) { return gst_element_set_state(pipeline, state) != GST_STATE_CHANGE_FAILURE; };
    const auto error = [&] {
      GstMessage* message = gst_bus_timed_pop_filtered(bus, 5 * GST_SECOND, GST_MESSAGE_ERROR);
      if (!message)
        return std::string();
      GError* said = nullptr;
      gst_message_parse_error(message, &said, nullptr);
      const std::string text = std::string(GST_OBJECT_NAME(GST_MESSAGE_SRC(message))) + ": " + said->message;
      g_clear_error(&said);
      gst_message_unref(message);
      return text;
    };
    Expect(to(GST_STATE_PLAYING), "the pipeline plays");
    Expect(to(GST_STATE_PAUSED) && to(GST_STATE_PLAYING), "a pipeline without an output waits and plays");
    program.Open();
    program.controls->Clear();
    Expect(to(GST_STATE_PAUSED), "the pipeline waits");
    Expect(
        program.controls->Calls() == std::vector<std::string>{"paused 1"},
        "the lent output is paused with its pipeline: " + Joined(program.controls->Calls()));
    auto asked = PauseLentPreviewOutput(program.element, true);
    Expect(asked.ok() && *asked, "the process's pause finds it paused");
    asked = PauseLentPreviewOutput(program.element, false);
    Expect(asked.ok() && !*asked, "and its resume leaves it paused for its pipeline");
    Expect(
        program.controls->Calls() == std::vector<std::string>{"paused 1"},
        "the output was asked once: " + Joined(program.controls->Calls()));
    Expect(to(GST_STATE_PLAYING), "the pipeline plays");
    Expect(
        program.controls->Calls() == (std::vector<std::string>{"paused 1", "paused 0"}),
        "and it goes on: " + Joined(program.controls->Calls()));
    program.controls->Clear();
    // The process's pause alone, as its lender asks it.
    asked = PauseLentPreviewOutput(program.element, true);
    Expect(asked.ok() && *asked, "the process's pause is the output's answer");
    asked = PauseLentPreviewOutput(program.element, false);
    Expect(asked.ok() && *asked, "and so is its resume");
    Expect(
        program.controls->Calls() == (std::vector<std::string>{"paused 1", "paused 0"}),
        "the output is paused and goes on: " + Joined(program.controls->Calls()));
    program.controls->Clear();
    program.controls->paused = false;
    asked = PauseLentPreviewOutput(program.element, true);
    Expect(asked.ok() && !*asked, "an output with nothing to pause says so");
    asked = PauseLentPreviewOutput(program.element, false);
    Expect(
        asked.ok() && !*asked && program.controls->Calls() == std::vector<std::string>{"paused 1"},
        "and is not asked to go on: " + Joined(program.controls->Calls()));
    program.controls->paused = absl::InternalError("the device");
    asked = PauseLentPreviewOutput(program.element, true);
    Expect(!asked.ok() && asked.status().message() == "the device", "one that cannot be paused: its own status");
    (void)PauseLentPreviewOutput(program.element, false);
    // With its pipeline: the element's error, in the words the sinks have for Program's preview.
    Expect(to(GST_STATE_PAUSED), "the pipeline waits");
    Expect(
        error() == "sink_sub_bin2: Program's preview could not be paused: the device",
        "a lent output that cannot be paused with its pipeline is the element's error");
    Expect(to(GST_STATE_PLAYING), "the pipeline plays");
    program.controls->paused = true;
    program.controls->resumed = absl::InternalError("the clock");
    Expect(to(GST_STATE_PAUSED) && to(GST_STATE_PLAYING), "the pipeline waits and plays");
    Expect(error() == "sink_sub_bin2: Program's preview could not be resumed: the clock", "nor one that cannot go on");
    program.controls->resumed = true;
    // The process's pause of Program's own channel is its lender's: the channel's is none.
    const auto own = PausePreviewChannel(program.element, true);
    Expect(own.ok() && !*own, "the channel's own pause is nothing for Program's");
    // An output that was paused and is taken back leaves nothing paused behind it: the next one is asked.
    program.controls->Clear();
    Expect(to(GST_STATE_PAUSED), "the pipeline waits");
    TakeBackPreviewOutput(program.element, program.output.get(), false);
    program.output.reset();
    Expect(to(GST_STATE_PLAYING), "the pipeline plays with no output behind the channel");
    program.Open();
    program.controls->Clear();
    Expect(to(GST_STATE_PAUSED) && to(GST_STATE_PLAYING), "the pipeline waits and plays");
    Expect(
        program.controls->Calls() == (std::vector<std::string>{"paused 1", "paused 0"}),
        "another output behind the channel follows the pipeline: " + Joined(program.controls->Calls()));
    // No channel, no answer.
    asked = PauseLentPreviewOutput(nullptr, true);
    Expect(asked.ok() && !*asked, "no element has nothing to pause");
    GstElement* other = gst_bin_new(nullptr);
    asked = PauseLentPreviewOutput(other, true);
    Expect(asked.ok() && !*asked, "nor has an element that is no channel");
    gst_object_unref(gst_object_ref_sink(other));
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(bus);
    gst_object_unref(pipeline);
  }
  {
    // Program's channel is the bin of the render sink's branch, with the sink its lent output reads from
    // inside it: what that sink says of an asynchronous change of state goes no further either, and the
    // lent output is paused at the pipeline's next wait.
    Records records;
    Lent program(kProgram, &records);
    GstElement* sink = gst_element_factory_make("fakesink", "sink_sub_bin_sink2");
    g_object_set(sink, "async", FALSE, nullptr);
    Expect(gst_bin_add(GST_BIN(program.element), sink), "Program's channel takes its branch's sink");
    GstElement* pipeline = gst_pipeline_new("program");
    gst_bin_add(GST_BIN(pipeline), program.element);
    GstBus* bus = gst_element_get_bus(pipeline);
    const auto to = [&](GstState state) { return gst_element_set_state(pipeline, state) == GST_STATE_CHANGE_SUCCESS; };
    Expect(to(GST_STATE_PLAYING), "the pipeline plays");
    program.Open();
    Expect(to(GST_STATE_PAUSED), "the pipeline waits");
    program.controls->Clear();
    {
      std::lock_guard<std::mutex> lock(program.controls->mutex);
      program.controls->when_paused = [sink](bool paused) {
        if (!paused)
          gst_element_post_message(sink, gst_message_new_async_done(GST_OBJECT(sink), GST_CLOCK_TIME_NONE));
      };
    }
    GST_STATE_LOCK(pipeline);
    Expect(to(GST_STATE_PLAYING), "the pipeline plays again, and the branch's sink says an async-done meanwhile");
    GstState state = GST_STATE_NULL;
    const GstStateChangeReturn changed = gst_element_get_state(program.element, &state, nullptr, 0);
    Expect(
        changed == GST_STATE_CHANGE_SUCCESS && state == GST_STATE_PLAYING,
        std::string("Program's channel plays, whatever its sink said: ") + gst_element_state_get_name(state));
    Expect(to(GST_STATE_PAUSED), "the pipeline waits again, before anything could continue its state");
    GST_STATE_UNLOCK(pipeline);
    Expect(
        program.controls->Calls() == (std::vector<std::string>{"paused 0", "paused 1"}),
        "and the lent output is paused with it: " + Joined(program.controls->Calls()));
    GstMessage* said = gst_bus_pop_filtered(bus, GST_MESSAGE_ASYNC_DONE);
    Expect(said == nullptr, "the pipeline was told of no asynchronous change of state");
    if (said)
      gst_message_unref(said);
    {
      std::lock_guard<std::mutex> lock(program.controls->mutex);
      program.controls->when_paused = nullptr;
    }
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(bus);
    gst_object_unref(pipeline);
  }
}

// The stitched monitor's channel (unit 29b): the render sink's channel of a launch that only stitches. It
// is the sinks' branch as Program's is, with its output lent to it and paused by its lender, and its name
// is `stitched`: its records, its layers and the words of its failure say so. Its output's failure is the
// run's.
void TestTheStitchedMonitorsChannel() {
  Records records;
  Masks masks;
  {
    Lent monitor(kMonitor, &records, &masks), camera(Camera(0), &records);
    Expect(monitor.element != nullptr, "the stitched monitor's channel is made as a branch for the sinks to fill");
    if (!monitor.element)
      return;
    const auto channel = ChannelOfPreviewElement(monitor.element);
    Expect(channel && channel->picture == PreviewPicture::kMonitor, "its element is the stitched monitor's channel");
    Expect(
        std::string(GST_OBJECT_NAME(monitor.element)) == "sink_sub_bin2" && GST_BIN_NUMCHILDREN(monitor.element) == 0,
        "it is named as its branch, and is for its maker to fill");
    Expect(!IsAPreviewsOwn(GST_OBJECT(monitor.element)), "an error of the monitor's element is the run's");
    // It is not made whole, whatever a whole channel is made with.
    PreviewChannelParts parts;
    parts.channel = kMonitor;
    parts.pending_events = 10;
    parts.open = [](const GstCaps*, GstElement*, PreviewPictureTaken) {
      return absl::StatusOr<std::unique_ptr<PreviewOutput>>(absl::InternalError("none"));
    };
    parts.frames = [](GstPad** src) {
      GstElement* identity = gst_element_factory_make("identity", nullptr);
      *src = gst_element_get_static_pad(identity, "src");
      return identity;
    };
    Expect(!MakePreviewChannel(parts), "the stitched monitor's channel is not made whole: it is the sinks' branch");
    // Its properties are a channel's.
    for (const char* property : {"show-player-tracking", "show-play-tracking", "show-rink-mask"})
      Expect(IsALayer(monitor.element, property), std::string("the monitor's ") + property + " is a layer");

    // Its route on the application's owner, under the desktop's channels: the launch's own selection, armed
    // and answered under the name `stitched`.
    monitor.controls->size = {1778, 468};
    camera.controls->size = {1192, 670};
    RouteOwner owner;
    Expect(owner.initialize_selection("stitched", 1), "the launch's selection is taken");
    Expect(
        owner.register_route("stitched", PreviewChannelRoute(monitor.element)) &&
            owner.register_route("source0", PreviewChannelRoute(camera.element)),
        "the owner takes the monitor's route as stitched");
    ShowPreviewChannelFromTheStart(monitor.element, owner.operation_generation());
    owner.reconcile_selection();
    Expect(owner.selected_channel() == "stitched", "the launch's channel is the selected one");
    int changed = 0;
    Expect(
        Selected(owner, "stitched", 2, &changed) == "activated: GPU preview branch re-armed",
        "the first selection arms the launch's channel again");
    monitor.Open();
    camera.Open();
    Expect(
        monitor.controls->Calls() == std::vector<std::string>{"visible 1 0"},
        "the monitor's output is shown from its start: " + Joined(monitor.controls->Calls()));
    Expect(PreviewChannelSize(monitor.element) == std::make_optional(std::make_pair(1778, 468)), "the monitor's size");
    monitor.controls->ready = true;
    Expect(!LookAtPreviewChannel(monitor.element), "the answer is given");
    Expect(
        records.Take() == std::vector<std::string>{Ready("stitched", 2, "1778x468")},
        "the monitor is ready under the name stitched, at its own size");
    monitor.controls->Clear();
    monitor.taken(0, 7000);
    // Program is no channel of such a launch: asked for, the monitor is switched off and says so by name.
    Expect(
        Selected(owner, "program", 3, &changed) == "unavailable: the requested camera source is unavailable",
        "a selection of Program, which the launch has not");
    Expect(
        records.Take() == std::vector<std::string>{Deactivated("stitched", 3)},
        "the monitor says that it was switched off, as stitched");
    Expect(
        monitor.controls->Calls() == std::vector<std::string>{"visible 0 1"},
        "and its output is hidden: " + Joined(monitor.controls->Calls()));
    // A camera, and the monitor again.
    Expect(Selected(owner, "source0", 4, &changed) == "activated: GPU preview branch activated", "a camera");
    Expect(Selected(owner, "stitched", 5, &changed) == "activated: GPU preview branch activated", "the monitor again");
    Expect(!LookAtPreviewChannel(monitor.element), "which answers again");
    const std::vector<std::string> switched = records.Take();
    Expect(
        switched == (std::vector<std::string>{Deactivated("source0", 5), Ready("stitched", 5, "1778x468")}),
        "the camera is switched off and the monitor is ready, each by its name: " + Joined(switched));

    // The layers reach its output, with the mask under the name `stitched`.
    monitor.controls->Clear();
    Set(monitor.element, false, true, true);
    Expect(
        monitor.controls->Calls() ==
            std::vector<std::string>{"layers 0 1 mask /games/g/_hockeymon/rink_mask_0.png of "
                                     "generation-7/authorization-3 record 'HSTREAM_PREVIEW_OVERLAY "
                                     "channel=stitched rink-mask=/games/g/_hockeymon/rink_mask_0.png'"},
        "the monitor draws the layers, and says the mask as stitched: " + Joined(monitor.controls->Calls()));

    // A failure of its output is the run's, which its own element says: the channel says none.
    monitor.controls->ready = false;
    Expect(Selected(owner, "stitched", 6, &changed) == "activated: GPU preview branch re-armed", "armed once more");
    monitor.controls->failure = absl::InternalError("its window");
    Expect(LookAtPreviewChannel(monitor.element) && records.Take().empty(), "the monitor's channel says no failure");
    monitor.controls->failure = absl::OkStatus();
    owner.forget_routes();
  }
  {
    // With its pipeline: it is paused where the pipeline waits, and one that cannot be paused or resumed is
    // its element's error, in the monitor's own name.
    Lent monitor(kMonitor, &records);
    if (!monitor.element)
      return;
    GstElement* pipeline = gst_pipeline_new("stitched");
    gst_bin_add(GST_BIN(pipeline), monitor.element);
    GstBus* bus = gst_element_get_bus(pipeline);
    const auto to = [&](GstState state) { return gst_element_set_state(pipeline, state) != GST_STATE_CHANGE_FAILURE; };
    const auto error = [&] {
      GstMessage* message = gst_bus_timed_pop_filtered(bus, 5 * GST_SECOND, GST_MESSAGE_ERROR);
      if (!message)
        return std::string();
      GError* said = nullptr;
      gst_message_parse_error(message, &said, nullptr);
      const std::string text = std::string(GST_OBJECT_NAME(GST_MESSAGE_SRC(message))) + ": " + said->message;
      g_clear_error(&said);
      gst_message_unref(message);
      return text;
    };
    Expect(to(GST_STATE_PLAYING), "the pipeline plays");
    monitor.Open();
    monitor.controls->Clear();
    Expect(to(GST_STATE_PAUSED) && to(GST_STATE_PLAYING), "the pipeline waits and plays");
    Expect(
        monitor.controls->Calls() == (std::vector<std::string>{"paused 1", "paused 0"}),
        "the lent monitor follows its pipeline: " + Joined(monitor.controls->Calls()));
    // The process's pause is its lender's: the channel's own is nothing, and the lender's is the output's.
    monitor.controls->Clear();
    const auto own = PausePreviewChannel(monitor.element, true);
    Expect(own.ok() && !*own && monitor.controls->Calls().empty(), "the channel's own pause is nothing for it");
    auto asked = PauseLentPreviewOutput(monitor.element, true);
    Expect(asked.ok() && *asked, "its lender's pause is the output's answer");
    asked = PauseLentPreviewOutput(monitor.element, false);
    Expect(
        asked.ok() && *asked && monitor.controls->Calls() == (std::vector<std::string>{"paused 1", "paused 0"}),
        "and so is its resume: " + Joined(monitor.controls->Calls()));
    monitor.controls->paused = absl::InternalError("the device");
    Expect(to(GST_STATE_PAUSED), "the pipeline waits");
    const std::string paused = error();
    Expect(
        paused == "sink_sub_bin2: The preview of stitched could not be paused: the device",
        "a monitor that cannot be paused with its pipeline is its element's error, by its own name: " + paused);
    Expect(to(GST_STATE_PLAYING), "the pipeline plays");
    monitor.controls->paused = true;
    monitor.controls->resumed = absl::InternalError("the clock");
    Expect(to(GST_STATE_PAUSED) && to(GST_STATE_PLAYING), "the pipeline waits and plays");
    const std::string resumed = error();
    Expect(
        resumed == "sink_sub_bin2: The preview of stitched could not be resumed: the clock",
        "nor one that cannot go on: " + resumed);
    monitor.controls->resumed = true;
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(bus);
    gst_object_unref(pipeline);
  }
  (void)records.Take();
}

// The AMD launcher's own opener for Stitched's channel (PreviewOutputs.h), failing on its output's thread
// before any device is asked: its sink is given one surface where a window's asks for two
// (program/VaProgramSink.cpp, Create). Every failure of that thread takes the same way out
// (program/VaProgramBridge.cpp, Work): it ends the element the output was to read, and only then does the
// opener answer. The status is the opener's.
absl::Status TheLaunchersOpenerFails(GstElement* handoff) {
  hm::application::amd::PreviewLaunch launch;
  launch.pool_frames = 2;
  launch.operation_timeout = 5 * GST_SECOND;
  launch.cancellation_poll = GST_MSECOND;
  launch.maximum_encoded_packet_bytes = 4 * 1024 * 1024;
  launch.pending_events = 16;
  launch.resolution = {16384, 16384, 32 * 1024 * 1024, 3};
  launch.overlay_reference = {1600, 900};
  auto settings = hm::application::amd::ResolvePreviewOutput(launch, kStitched, 768, 384, 25, 1, 0, nullptr);
  if (!settings.ok())
    return absl::InternalError("the test's settings were refused: " + settings.status().ToString());
  settings->sink.pool_frames = 1;
  hm::application::amd::PreviewClock clock;
  gst_video_colorimetry_from_string(&clock.colorimetry, "bt709");
  const auto opened =
      hm::application::amd::OpenPreviewOutput(*settings, clock, std::nullopt, std::nullopt, handoff, {});
  return opened.ok() ? absl::InternalError("the launcher's opener opened an output") : opened.status();
}

// A pusher that reads no answer of its push, as the output thread of the play tracker's bin reads none
// (gst-videoprep/algorithm-base/CustomAlgorithmBase.cpp), which is what stands before Stitched's tee in the
// application: the chain function of a pad, wrapped to answer that the picture was taken.
GstPadChainFunction the_chain_that_is_not_read = nullptr;
GstFlowReturn AnswersThatItWasTaken(GstPad* pad, GstObject* parent, GstBuffer* buffer) {
  (void)the_chain_that_is_not_read(pad, parent, buffer);
  return GST_FLOW_OK;
}

// A channel whose output cannot be opened, beside another branch of its stream (unit 28b). The channel
// stands behind a tee whose first branch counts what it takes and whose second is the channel, the order
// the application's route graph gives. Whatever the opener did to the element an output would have read,
// the channel holds nobody up: the branch beside it takes every picture, the pipeline's end comes, and the
// channel answers as one that has failed.
//
// The opener of the unit's first rows fails and touches nothing. The AMD launcher's own does not: wherever
// its output's thread fails it ends the element the output was to read, with an error of that element's,
// and an ended one refuses every picture and every event from then on, the stream's end among them. Where
// its output opened and is let go again within the opening, the element is left cancelled, with no error:
// a reader then takes its answer for a wake and asks again.
void TestAnOpeningThatFailsBesideABranch() {
  enum class Opener { kTouchesNothing, kTheLaunchers, kLeavesItCancelled };
  struct Row {
    const char* name;
    Opener opener;
    // Whether what pushes into the tee reads the answer of its push.
    bool reads_the_answer;
  };
  for (const Row& row : {
           Row{"an opener that touches nothing", Opener::kTouchesNothing, true},
           Row{"the launcher's opener failing on its output's thread", Opener::kTheLaunchers, true},
           Row{"the launcher's opener, behind a pusher that reads no answer", Opener::kTheLaunchers, false},
           Row{"an opener that leaves the element cancelled", Opener::kLeavesItCancelled, true},
       }) {
    const std::string name = row.name;
    Graph graph;
    GstElement* tee = gst_element_factory_make("tee", nullptr);
    GstElement* queue = gst_element_factory_make("queue", nullptr);
    GstElement* beside = gst_element_factory_make("fakesink", nullptr);
    std::atomic<int> taken{0};
    g_object_set(beside, "signal-handoffs", TRUE, "sync", FALSE, "async", FALSE, nullptr);
    g_signal_connect(
        beside,
        "handoff",
        G_CALLBACK(+[](GstElement*, GstBuffer*, GstPad*, gpointer count) { ++*static_cast<std::atomic<int>*>(count); }),
        &taken);
    gst_element_unlink(graph.source, graph.channel);
    gst_bin_add_many(GST_BIN(graph.pipeline), tee, queue, beside, nullptr);
    Expect(
        gst_element_link(graph.source, tee) && gst_element_link_many(tee, queue, beside, nullptr) &&
            gst_element_link(tee, graph.channel),
        name + ": a tee stands between the source and the channel, the branch beside the channel first");
    if (!row.reads_the_answer) {
      GstPad* in = gst_element_get_static_pad(tee, "sink");
      the_chain_that_is_not_read = GST_PAD_CHAINFUNC(in);
      gst_pad_set_chain_function(in, AnswersThatItWasTaken);
      gst_object_unref(in);
    }
    GstElement* handoff = gst_bin_get_by_name(GST_BIN(graph.channel), "stitched_gpu_preview_handoff");
    Expect(handoff != nullptr, name + ": the element an output would have read");
    if (!handoff)
      continue;
    std::string why;
    bool ended = false;
    graph.opening = [&] {
      if (row.opener == Opener::kTheLaunchers) {
        graph.cannot_open = TheLaunchersOpenerFails(handoff);
      } else {
        // What the launcher's opener leaves where its output opened and is let go again within the opening
        // (program/VaProgramBridge.cpp: a hide that fails, the bridge's destructor, Cancel).
        if (row.opener == Opener::kLeavesItCancelled)
          hm::program::EndProgramHandoff(handoff, GST_FLOW_FLUSHING);
        graph.cannot_open = absl::UnavailableError("no display");
      }
      why = std::string(graph.cannot_open.message());
      GstPad* pad = gst_element_get_static_pad(handoff, "sink");
      ended = GST_PAD_IS_FLUSHING(pad);
      gst_object_unref(pad);
    };
    RouteOwner owner;
    owner.initialize_selection("stitched", 1);
    owner.register_route("stitched", PreviewChannelRoute(graph.channel));
    ShowPreviewChannelFromTheStart(graph.channel, 1);
    graph.CountAtTheEnd();
    graph.Play();
    graph.Push(6);
    // The errors the opening leaves on the bus, each under a name the application takes for a preview's own:
    // the channel's, and before it the ended element's where the launcher's opener ended it.
    std::string errors;
    bool previews_own = true;
    for (int said = 0; said < (row.opener == Opener::kTheLaunchers ? 2 : 1); ++said) {
      GstMessage* message = gst_bus_timed_pop_filtered(graph.bus, 5 * GST_SECOND, GST_MESSAGE_ERROR);
      if (!message)
        break;
      GError* error = nullptr;
      gst_message_parse_error(message, &error, nullptr);
      errors +=
          std::string("[") + GST_OBJECT_NAME(GST_MESSAGE_SRC(message)) + ": " + (error ? error->message : "") + "]";
      previews_own = previews_own && IsAPreviewsOwn(GST_MESSAGE_SRC(message));
      g_clear_error(&error);
      gst_message_unref(message);
    }
    const std::string failure = "The preview of stitched could not be opened: " + why;
    Expect(graph.opened == 1, name + ": the opener was asked once");
    Expect(
        ended == (row.opener != Opener::kTouchesNothing),
        name + ": the opener left the element it was given " +
            (row.opener == Opener::kTouchesNothing ? "as it was" : "ended, its pad refusing what comes"));
    if (row.opener == Opener::kTheLaunchers) {
      Expect(
          why == "GL preview requires two surfaces so a displayed frame cannot block its replacement",
          name + ": it failed on its output's thread, before a device was asked: " + why);
      Expect(
          errors ==
              "[stitched_gpu_preview_handoff: Program output branch failed][stitched_gpu_preview_sink: " + failure +
                  "]",
          name + ": the element it ended says so, and the channel says that its output could not be opened: " + errors);
    } else {
      Expect(
          errors == "[stitched_gpu_preview_sink: " + failure + "]",
          name + ": the channel says that its output could not be opened, and nothing else is said: " + errors);
    }
    Expect(previews_own, name + ": every error is under a name the application takes for a preview's own");
    // An error ends a pipeline's wait for its sinks: an application whose graph plays goes on playing.
    graph.Play();
    // A reader that takes a cancelled element's answer for a wake asks again without end: nothing of the
    // channel's reads, so the process stands still while nothing comes.
    struct rusage before, after;
    getrusage(RUSAGE_SELF, &before);
    g_usleep(500 * G_TIME_SPAN_MILLISECOND);
    getrusage(RUSAGE_SELF, &after);
    const auto used = [](const struct rusage& use) {
      return (use.ru_utime.tv_sec + use.ru_stime.tv_sec) * 1000 + (use.ru_utime.tv_usec + use.ru_stime.tv_usec) / 1000;
    };
    Expect(
        used(after) - used(before) < 50,
        name + ": with nothing coming, nothing of a failed channel works: the process used " +
            std::to_string(used(after) - used(before)) + " ms of processor in half a second");
    graph.Push(20);
    // More events of the stream than the element an output would have read keeps for a reader: that
    // element fails once it has been given more than its bound, and nobody reads here. None reaches it.
    bool sent = true;
    for (int event = 0; event < 24; ++event)
      sent = gst_element_send_event(
                 graph.source,
                 gst_event_new_custom(GST_EVENT_CUSTOM_DOWNSTREAM, gst_structure_new_empty("preview-channel-test"))) &&
          sent;
    Expect(sent, name + ": the source takes two dozen events of the stream behind the pictures");
    graph.Push(1);
    const bool all = Until([&] { return taken == 27; }, 3000);
    Expect(
        all, name + ": the branch beside the channel takes every picture: " + std::to_string(taken.load()) + " of 27");
    // What the pipeline says within a time, up to its end: the end, and every error before it. (A wait for
    // one kind of message lets go of the others.)
    const auto said_within = [&](int milliseconds) {
      std::string said;
      const gint64 until = g_get_monotonic_time() + gint64{milliseconds} * 1000;
      while (g_get_monotonic_time() < until) {
        GstMessage* message = gst_bus_timed_pop_filtered(
            graph.bus, 20 * GST_MSECOND, static_cast<GstMessageType>(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
        if (!message)
          continue;
        if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS) {
          gst_message_unref(message);
          return said + "[the end]";
        }
        GError* error = nullptr;
        gst_message_parse_error(message, &error, nullptr);
        said +=
            std::string("[") + GST_OBJECT_NAME(GST_MESSAGE_SRC(message)) + ": " + (error ? error->message : "") + "]";
        g_clear_error(&error);
        gst_message_unref(message);
      }
      return said;
    };
    std::string said = said_within(200);
    Expect(
        said.empty(),
        name + ": no end and no error is said while the stream goes on, whatever events it carries: " + said);
    graph.End();
    said = said_within(3000);
    Expect(said == "[the end]", name + ": the pipeline's end comes, and no error before it: " + said);
    Expect(
        graph.at_the_end == 0,
        name + ": no picture goes further than the channel's entry: " + std::to_string(graph.at_the_end.load()));
    said = said_within(100);
    Expect(said.empty(), name + ": and nothing more is said: " + said);
    // It answers as any channel whose output could not be opened.
    Expect(!PreviewChannelRoute(graph.channel).active(), name + ": the channel has failed");
    Expect(!LookAtPreviewChannel(graph.channel), name + ": a failed channel owes nothing");
    Expect(
        graph.records.Take() == std::vector<std::string>{Failed("stitched", 1, failure)},
        name + ": its failure is said under the request it is shown under");
    const auto captured = CapturePreviewChannel(graph.channel, 100);
    Expect(
        !captured.ok() && captured.status().message().find("The preview has failed") == 0,
        name + ": a capture of it says that the preview has failed: " + captured.status().ToString());
    gst_element_set_state(graph.pipeline, GST_STATE_NULL);
    Expect(Until([&] { return graph.freed == graph.pushed; }), name + ": every picture was let go of");
    gst_object_unref(handoff);
    owner.forget_routes();
  }
}

// A tee before a test's channel, with a branch beside the channel that counts what it takes: the order the
// application's route graph gives, the branch beside the channel first.
struct Beside {
  std::atomic<int> taken{0};
  Beside(Graph* graph, const std::string& name, bool reads_the_answer) {
    GstElement* tee = gst_element_factory_make("tee", nullptr);
    GstElement* queue = gst_element_factory_make("queue", nullptr);
    GstElement* sink = gst_element_factory_make("fakesink", nullptr);
    g_object_set(sink, "signal-handoffs", TRUE, "sync", FALSE, "async", FALSE, nullptr);
    g_signal_connect(
        sink,
        "handoff",
        G_CALLBACK(+[](GstElement*, GstBuffer*, GstPad*, gpointer count) { ++*static_cast<std::atomic<int>*>(count); }),
        &taken);
    gst_element_unlink(graph->source, graph->channel);
    gst_bin_add_many(GST_BIN(graph->pipeline), tee, queue, sink, nullptr);
    Expect(
        gst_element_link(graph->source, tee) && gst_element_link_many(tee, queue, sink, nullptr) &&
            gst_element_link(tee, graph->channel),
        name + ": a tee stands between the source and the channel, the branch beside the channel first");
    if (!reads_the_answer) {
      GstPad* in = gst_element_get_static_pad(tee, "sink");
      the_chain_that_is_not_read = GST_PAD_CHAINFUNC(in);
      gst_pad_set_chain_function(in, AnswersThatItWasTaken);
      gst_object_unref(in);
    }
  }
};

// What a pipeline says within a time, up to its end: the end, and every error before it under the name it
// is said by. (A wait for one kind of message lets go of the others.) `foreign` counts the errors under a
// name the application does not take for a preview's own; `number` is the end's.
std::string SaidWithin(Graph& graph, int milliseconds, int* foreign = nullptr, guint32* number = nullptr) {
  std::string said;
  const gint64 until = g_get_monotonic_time() + gint64{milliseconds} * 1000;
  while (g_get_monotonic_time() < until) {
    GstMessage* message = gst_bus_timed_pop_filtered(
        graph.bus, 20 * GST_MSECOND, static_cast<GstMessageType>(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
    if (!message)
      continue;
    if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS) {
      if (number)
        *number = gst_message_get_seqnum(message);
      gst_message_unref(message);
      return said + "[the end]";
    }
    GError* error = nullptr;
    gst_message_parse_error(message, &error, nullptr);
    said += std::string("[") + GST_OBJECT_NAME(GST_MESSAGE_SRC(message)) + ": " + (error ? error->message : "") + "]";
    if (foreign && !IsAPreviewsOwn(GST_MESSAGE_SRC(message)))
      ++*foreign;
    g_clear_error(&error);
    gst_message_unref(message);
  }
  return said;
}

// Whether the queue of Stitched's channel has stopped pushing: its task pauses once the queue has kept
// what the element behind it answered, so that the queue answers the next picture the same way.
bool TheChannelsQueueHasStopped(Graph& graph) {
  GstElement* queue = gst_bin_get_by_name(GST_BIN(graph.channel), "stitched_gpu_preview_queue");
  GstPad* out = queue ? gst_element_get_static_pad(queue, "src") : nullptr;
  const bool stopped = out && Until([&] { return gst_pad_get_task_state(out) == GST_TASK_PAUSED; }, 3000);
  if (out)
    gst_object_unref(out);
  if (queue)
    gst_object_unref(queue);
  return stopped;
}

// A channel whose branch fails behind an output that had opened, beside another branch of its stream
// (unit 28b). An output of the AMD launcher's ends the element it reads where its own thread cannot go on
// (program/VaProgramBridge.cpp, Work): for caps it cannot take, which it can read within its opening or
// after it, and for a picture that lacks what it needs. The element, ended so, answers the picture it was
// being offered with an error, makes its own pad flushing, and only then says its error
// (program/ProgramHandoffSink.cpp, Render and EndProgramHandoff). The stand-in does the same on a thread of
// its own. Whatever is inside the channel then, a picture that waits at its queue or the stream's end, the
// channel holds nobody up: the branch beside it takes every picture and the pipeline's end comes. The
// channel says that it has failed, by itself and in the element's words, and its output is given up when
// the element goes down, never asked to finish.
void TestABranchThatFailsBehindAnOpenOutput() {
  enum class Fails { kAtItsCaps, kAtItsCapsWithinTheOpening, kAtAPicture, kWithTheEndInside, kWithNoError };
  struct Row {
    const char* name;
    Fails fails;
    // Whether what pushes into the tee reads the answer of its push.
    bool reads_the_answer;
  };
  GMainContext* context = g_main_context_new();
  for (const Row& row : {
           Row{"an output that cannot take its caps, once it has opened", Fails::kAtItsCaps, true},
           Row{"an output that cannot take its caps, within its opening", Fails::kAtItsCapsWithinTheOpening, true},
           Row{"an output that cannot take a picture, a pusher waiting at the channel", Fails::kAtAPicture, true},
           Row{"an output that cannot take a picture, its pusher reading no answer", Fails::kAtAPicture, false},
           Row{"an output that cannot take a picture, the stream's end inside the channel",
               Fails::kWithTheEndInside,
               true},
           Row{"an output that ends the element it reads and says no error", Fails::kWithNoError, true},
       }) {
    const std::string name = row.name;
    const bool at_caps = row.fails == Fails::kAtItsCaps || row.fails == Fails::kAtItsCapsWithinTheOpening;
    // What the output's own thread cannot take, in the launcher's words for it.
    const std::string cannot = at_caps ? "Program branch needs progressive packed RGB at the pair clock rate"
                                       : "Program output needs one frame's metadata";
    std::atomic<bool> let_go{false};
    std::atomic<int> pictures_read{0};
    Graph graph;
    Beside beside(&graph, name, row.reads_the_answer);
    RouteOwner owner;
    owner.initialize_selection("stitched", 1);
    owner.register_route("stitched", PreviewChannelRoute(graph.channel));
    ShowPreviewChannelFromTheStart(graph.channel, 1);
    PreviewWatch watch(context, 5);
    watch.Add(graph.channel);
    graph.CountAtTheEnd();
    graph.controls->when_read = [&](GstMiniObject* item) -> absl::Status {
      if (at_caps) {
        if (!GST_IS_EVENT(item) || GST_EVENT_TYPE(GST_EVENT_CAST(item)) != GST_EVENT_CAPS)
          return absl::OkStatus();
        // Once the opening is over: the channel has the size of the output it opened.
        if (row.fails == Fails::kAtItsCaps)
          Until([&] { return PreviewChannelSize(graph.channel).has_value(); }, 5000);
        return absl::InvalidArgumentError(cannot);
      }
      if (!GST_IS_BUFFER(item) || pictures_read++ != 0)
        return absl::OkStatus();
      if (row.fails == Fails::kWithNoError)
        return absl::CancelledError("as a cancelled output ends the element it reads");
      Until([&] { return let_go.load(); }, 10000);
      return absl::InvalidArgumentError(cannot);
    };
    // Within the opening: the opener answers once its output's thread has ended the element it reads.
    if (row.fails == Fails::kAtItsCapsWithinTheOpening)
      graph.made = [&] { Until([&] { return graph.controls->ended_its_sink.load(); }, 5000); };
    // The number the stream's own end has when it leaves the source.
    static std::atomic<guint32> ended_with{GST_SEQNUM_INVALID};
    ended_with = GST_SEQNUM_INVALID;
    GstPad* leaving = gst_element_get_static_pad(graph.source, "src");
    gst_pad_add_probe(
        leaving,
        GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
        +[](GstPad*, GstPadProbeInfo* info, gpointer) {
          if (GST_EVENT_TYPE(GST_PAD_PROBE_INFO_EVENT(info)) == GST_EVENT_EOS)
            ended_with = gst_event_get_seqnum(GST_PAD_PROBE_INFO_EVENT(info));
          return GST_PAD_PROBE_OK;
        },
        nullptr,
        nullptr);
    gst_object_unref(leaving);

    graph.Play();
    int pushed = 0;
    int foreign = 0;
    guint32 number = GST_SEQNUM_INVALID;
    std::string said;
    const std::string element_says = "[stitched_gpu_preview_handoff: Program output branch failed]";
    switch (row.fails) {
      case Fails::kAtItsCaps:
      case Fails::kAtItsCapsWithinTheOpening:
        graph.Push(pushed = 6);
        break;
      case Fails::kAtAPicture:
        graph.Push(pushed = 6);
        // The output holds the first, the element it reads offers it the second, the third waits in the
        // channel's queue of one, and the fourth waits for that queue, with the source that pushed it: the
        // branch beside the channel, which the tee serves first, has four.
        Expect(Until([&] { return beside.taken == 4; }, 3000), name + ": the branch beside the channel takes four");
        g_usleep(100 * G_TIME_SPAN_MILLISECOND);
        Expect(
            beside.taken == 4 && !graph.controls->ended_its_sink,
            name + ": and no more while the channel's output holds its first picture: " +
                std::to_string(beside.taken.load()));
        Expect(!watch.Standing(), name + ": nothing is owed while the output reads");
        let_go = true;
        break;
      case Fails::kWithTheEndInside:
        graph.Push(pushed = 3);
        graph.End();
        Expect(Until([&] { return ended_with != GST_SEQNUM_INVALID; }), name + ": the stream's end leaves the source");
        said = SaidWithin(graph, 300);
        Expect(
            said.empty() && !graph.controls->ended_its_sink,
            name + ": the end is inside the channel, behind two pictures, and the pipeline's has not come: " + said);
        let_go = true;
        break;
      case Fails::kWithNoError:
        graph.Push(1);
        Expect(
            Until([&] { return graph.controls->ended_its_sink.load(); }),
            name + ": the output's thread ends the element it reads");
        // The next is taken by the channel's queue and refused by the ended element's pad, which answers
        // as a flushing pad though no flush has passed the entry. Nobody has been told.
        graph.Push(1);
        Expect(TheChannelsQueueHasStopped(graph), name + ": the next picture is refused behind the channel's queue");
        Expect(
            PreviewChannelRoute(graph.channel).active() && !watch.Standing(),
            name + ": and the channel has not failed yet: nothing has said so");
        // The one after it is answered by the queue as the element answered: flushing, by the branch itself.
        graph.Push(1);
        pushed = 3;
        break;
    }
    Expect(
        Until([&] { return graph.controls->ended_its_sink.load(); }),
        name + ": the output's thread has ended the element it reads");
    if (row.fails == Fails::kWithTheEndInside) {
      // The channel answers the end that had passed its entry, once an error of its branch has gone on to
      // the pipeline. Two elements say one: the ended one, and the channel's queue, which has the stream's
      // end and was refused a picture.
      said = SaidWithin(graph, 3000, &foreign, &number);
      Expect(
          said.size() > 9 && said.compare(said.size() - 9, 9, "[the end]") == 0,
          name + ": the pipeline's end comes, behind an error of the channel's branch: " + said);
      Expect(
          number != GST_SEQNUM_INVALID && number == ended_with,
          name + ": under the number the stream's own end has: " + std::to_string(number) + " and " +
              std::to_string(ended_with.load()));
      said += SaidWithin(graph, 200, &foreign);
      Expect(
          said.find(element_says) != std::string::npos && foreign == 0,
          name + ": the ended element says its error, and every error is a preview's own: " + said);
    } else {
      said = SaidWithin(graph, 300, &foreign);
      Expect(
          said == (row.fails == Fails::kWithNoError ? "" : element_says) && foreign == 0,
          name + ": " +
              (row.fails == Fails::kWithNoError ? "nothing is said on the bus"
                                                : "the ended element says its error, under a preview's own name, and "
                                                  "nothing else is said") +
              ": " + said);
    }
    // The channel says that it has failed without being asked: its failure wakes the launch's watch.
    const std::string failure = row.fails == Fails::kWithNoError
        ? "The preview of stitched has failed: its branch refused a picture: flushing"
        : "The preview of stitched has failed: Program output branch failed: INVALID_ARGUMENT: " + cannot;
    Expect(
        Until([&] { return !PreviewChannelRoute(graph.channel).active(); }, 3000), name + ": the channel has failed");
    Expect(
        Until(
            [&] {
              g_main_context_iteration(context, FALSE);
              return !watch.Standing();
            },
            3000),
        name + ": the watch looks, and has nothing left to look for");
    const std::vector<std::string> records = graph.records.Take();
    Expect(
        records == std::vector<std::string>{Failed("stitched", 1, failure)},
        name + ": its failure is said under the request it is shown under, in the element's words: " + Joined(records));
    if (row.fails != Fails::kWithTheEndInside) {
      // The stream goes on as if the channel were not there, whatever it carries.
      graph.Play();
      graph.Push(20);
      bool sent = true;
      for (int event = 0; event < 24; ++event)
        sent =
            gst_element_send_event(
                graph.source,
                gst_event_new_custom(GST_EVENT_CUSTOM_DOWNSTREAM, gst_structure_new_empty("preview-channel-test"))) &&
            sent;
      Expect(sent, name + ": the source takes two dozen events of the stream behind the pictures");
      graph.Push(1);
      pushed += 21;
      Expect(
          Until([&] { return beside.taken == pushed; }, 3000),
          name + ": the branch beside the channel takes every picture: " + std::to_string(beside.taken.load()) +
              " of " + std::to_string(pushed));
      said = SaidWithin(graph, 200, &foreign);
      Expect(said.empty(), name + ": no end and no error is said while the stream goes on: " + said);
      graph.End();
      said = SaidWithin(graph, 3000, &foreign, &number);
      Expect(said == "[the end]", name + ": the pipeline's end comes, and no error before it: " + said);
      Expect(
          number != GST_SEQNUM_INVALID && number == ended_with,
          name + ": under the number the stream's own end has: " + std::to_string(number));
    } else {
      Expect(
          Until([&] { return beside.taken == pushed; }, 3000),
          name + ": the branch beside the channel has taken every picture: " + std::to_string(beside.taken.load()));
    }
    said = SaidWithin(graph, 100, &foreign);
    Expect(said.empty() && foreign == 0, name + ": and nothing more is said: " + said);
    if (row.fails == Fails::kAtItsCapsWithinTheOpening)
      Expect(
          graph.at_the_end == 0,
          name + ": no picture went further than the channel's entry, the one that asked for the output included: " +
              std::to_string(graph.at_the_end.load()));
    // It answers as a channel that has failed, and asks nothing more of the output it had opened.
    Expect(!LookAtPreviewChannel(graph.channel), name + ": a failed channel owes nothing");
    Expect(graph.records.Take().empty(), name + ": and says its failure once");
    const auto captured = CapturePreviewChannel(graph.channel, 100);
    Expect(
        absl::IsFailedPrecondition(captured.status()) && captured.status().message() == failure,
        name + ": a capture of it is refused in the failure's words, which say once that the preview has failed: " +
            captured.status().ToString());
    Set(graph.channel, true, true, true);
    Expect(Are(graph.channel, true, true, true), name + ": it keeps the layers it is asked for");
    const auto paused = PausePreviewChannel(graph.channel, true);
    Expect(paused.ok() && *paused, name + ": a pause of the process is made");
    Expect(PausePreviewChannel(graph.channel, false).ok(), name + ": and a resume");
    const std::string before = Joined(graph.controls->Calls());
    Expect(
        before == (row.fails == Fails::kAtItsCapsWithinTheOpening ? "" : "[visible 1 0]"),
        name + ": the output it had opened was asked nothing since it opened: " + before);
    gst_element_set_state(graph.pipeline, GST_STATE_NULL);
    // Its stream's end, which the channel answered, never came to that output: asked to finish, it would
    // wait for it without end.
    Expect(
        Joined(graph.controls->Calls()) == before + "[cancel]" && graph.controls->cancelled &&
            !graph.controls->finished,
        name + ": going down, that output is given up and not asked to finish: " + Joined(graph.controls->Calls()));
    Expect(Until([&] { return graph.freed == graph.pushed; }), name + ": every picture was let go of");
    owner.forget_routes();
  }
  g_main_context_unref(context);
}

// What the entry of a channel answers whoever pushes a picture (unit 28b), read by a pusher of the test's
// own. A flush of the stream's answers a picture that is inside when it begins, and every picture until it
// ends, as a flush does, and so with the branch's failure taken in the middle of it. A branch past its
// stream's end answers that the stream has ended, and an element that goes down answers with the
// pipeline's stop. None is the channel's failure. What the branch refuses by itself is: an error, and the
// flushing answer of a sink that was ended with no flush of the stream's; whoever pushed reads that the
// picture was taken.
void TestWhatTheEntryAnswers() {
  // A picture pushed at the entry on a thread of its own, which waits where the channel's queue is full.
  struct Pusher {
    std::atomic<int> answer{GST_FLOW_CUSTOM_ERROR_2};
    std::atomic<bool> answered{false};
    std::thread thread;
    Pusher(GstPad* entry, GstBuffer* picture) {
      thread = std::thread([this, entry, picture] {
        answer = gst_pad_chain(entry, picture);
        answered = true;
      });
    }
    // The answer, within the time; the graph is taken down for one that does not come.
    std::string Answer(Graph& graph) {
      if (!Until([this] { return answered.load(); }, 3000))
        gst_element_set_state(graph.pipeline, GST_STATE_NULL);
      thread.join();
      return gst_flow_get_name(static_cast<GstFlowReturn>(answer.load()));
    }
  };
  enum class Does { kFlushes, kFlushesAndFails, kFails };
  for (const Does does : {Does::kFlushes, Does::kFlushesAndFails, Does::kFails}) {
    const std::string name = does == Does::kFlushes ? "a flush of the stream's"
        : does == Does::kFlushesAndFails            ? "a flush of the stream's, the branch failing during it"
                                                    : "a branch that fails with a picture waiting at it";
    std::atomic<bool> let_go{false};
    std::atomic<int> pictures_read{0};
    Graph graph;
    RouteOwner owner;
    owner.initialize_selection("stitched", 1);
    owner.register_route("stitched", PreviewChannelRoute(graph.channel));
    ShowPreviewChannelFromTheStart(graph.channel, 1);
    graph.controls->when_read = [&](GstMiniObject* item) -> absl::Status {
      if (!GST_IS_BUFFER(item) || pictures_read++ != 0)
        return absl::OkStatus();
      Until([&] { return let_go.load(); }, 10000);
      return does == Does::kFlushes ? absl::OkStatus()
                                    : absl::InvalidArgumentError("Program output needs one frame's metadata");
    };
    graph.Play();
    // The first comes from the source, with the stream's start, its caps and its segment.
    graph.Push();
    Expect(Until([&] { return pictures_read == 1; }), name + ": the output has read the first picture and holds it");
    GstPad* entry = gst_element_get_static_pad(graph.channel, "sink");
    Expect(
        gst_pad_chain(entry, graph.Picture()) == GST_FLOW_OK && gst_pad_chain(entry, graph.Picture()) == GST_FLOW_OK,
        name + ": two more are taken: one is offered to the output, one waits in the channel's queue");
    Pusher waiting(entry, graph.Picture());
    g_usleep(100 * G_TIME_SPAN_MILLISECOND);
    Expect(!waiting.answered, name + ": a fourth waits for the queue, and whoever pushed it with it");
    const std::string failure =
        "The preview of stitched has failed: Program output branch failed: INVALID_ARGUMENT: Program output needs "
        "one frame's metadata";
    if (does == Does::kFails) {
      let_go = true;
      const std::string answer = waiting.Answer(graph);
      Expect(answer == "ok", name + ": whoever pushed the picture that waited reads that it was taken: " + answer);
      Expect(
          Until([&] { return graph.controls->ended_its_sink.load(); }),
          name + ": the output's thread has ended the element it reads");
      Expect(
          gst_pad_chain(entry, graph.Picture()) == GST_FLOW_OK,
          name + ": and so does whoever pushes the next, which goes no further than the entry");
    } else {
      Expect(
          gst_pad_send_event(entry, gst_event_new_flush_start()),
          name + ": a flush of the stream's begins at the entry");
      const std::string answer = waiting.Answer(graph);
      Expect(
          answer == "flushing",
          name +
              ": the picture that was inside is answered as a flush answers it, and not taken for refused: " + answer);
      if (does == Does::kFlushesAndFails) {
        let_go = true;
        Expect(
            Until([&] { return graph.controls->ended_its_sink.load(); }),
            name + ": the output's thread ends the element it reads while the flush lasts");
        Expect(!PreviewChannelRoute(graph.channel).active(), name + ": the channel has failed");
      }
      Expect(
          gst_pad_chain(entry, graph.Picture()) == GST_FLOW_FLUSHING,
          name + ": a picture that comes while the flush lasts is answered so too");
      GstSegment segment;
      gst_segment_init(&segment, GST_FORMAT_TIME);
      Expect(
          gst_pad_send_event(entry, gst_event_new_flush_stop(TRUE)) &&
              gst_pad_send_event(entry, gst_event_new_segment(&segment)),
          name + ": the flush ends, and the stream's segment follows it");
      let_go = true;
      Expect(gst_pad_chain(entry, graph.Picture()) == GST_FLOW_OK, name + ": a picture behind the flush is taken");
      if (does == Does::kFlushes)
        Expect(
            Until([&] { return graph.controls->pictures == 2; }, 3000),
            name + ": by the channel's output, which reads again: the first picture and this one, " +
                std::to_string(graph.controls->pictures.load()));
    }
    int foreign = 0;
    const std::string said = SaidWithin(graph, 200, &foreign);
    (void)LookAtPreviewChannel(graph.channel);
    const std::vector<std::string> records = graph.records.Take();
    if (does == Does::kFlushes) {
      Expect(
          PreviewChannelRoute(graph.channel).active() && records.empty() && said.empty(),
          name + ": the channel has not failed, and nothing is said: " + said + Joined(records));
    } else {
      Expect(
          !PreviewChannelRoute(graph.channel).active() &&
              records == std::vector<std::string>{Failed("stitched", 1, failure)},
          name + ": the channel has failed, in the ended element's words: " + Joined(records));
      Expect(
          said == "[stitched_gpu_preview_handoff: Program output branch failed]" && foreign == 0,
          name + ": the ended element's error is all that is said on the bus: " + said);
    }
    gst_object_unref(entry);
    gst_element_set_state(graph.pipeline, GST_STATE_NULL);
    Expect(Until([&] { return graph.freed == graph.pushed; }), name + ": every picture was let go of");
    owner.forget_routes();
  }
  for (const bool ended_in_order : {true, false}) {
    const std::string name = ended_in_order
        ? "a branch past its stream's end"
        : "a branch whose sink was ended with no error and no flush of the stream's";
    std::atomic<int> pictures_read{0};
    Graph graph;
    RouteOwner owner;
    owner.initialize_selection("stitched", 1);
    owner.register_route("stitched", PreviewChannelRoute(graph.channel));
    ShowPreviewChannelFromTheStart(graph.channel, 1);
    if (!ended_in_order)
      graph.controls->when_read = [&](GstMiniObject* item) -> absl::Status {
        return GST_IS_BUFFER(item) && pictures_read++ == 0
            ? absl::CancelledError("as a cancelled output ends the element it reads")
            : absl::OkStatus();
      };
    graph.Play();
    graph.Push();
    GstElement* handoff = gst_bin_get_by_name(GST_BIN(graph.channel), "stitched_gpu_preview_handoff");
    GstPad* entry = gst_element_get_static_pad(graph.channel, "sink");
    GstPad* last = handoff ? gst_element_get_static_pad(handoff, "sink") : nullptr;
    Expect(handoff && last, name + ": the element the output reads");
    if (!handoff || !last)
      continue;
    if (ended_in_order) {
      Expect(Until([&] { return graph.controls->pictures == 1; }), name + ": the output takes the first picture");
      // What an output does once it has read its stream's end (the launcher's in Work, the stand-in at its own).
      hm::program::EndProgramHandoff(handoff, GST_FLOW_EOS);
    } else {
      Expect(
          Until([&] { return graph.controls->ended_its_sink.load(); }),
          name + ": the output's thread ends the element it reads");
    }
    Expect(gst_pad_chain(entry, graph.Picture()) == GST_FLOW_OK, name + ": the next picture is taken by the queue");
    Expect(Until([&] { return graph.freed == 2; }, 3000), name + ": and refused behind it");
    Expect(
        (GST_PAD_IS_FLUSHING(last) != 0) == !ended_in_order && !GST_PAD_IS_FLUSHING(entry),
        name + ": the pad of the element the output read is " + (ended_in_order ? "not flushing" : "flushing") +
            ", and the entry's is not: no flush of the stream's has passed");
    // The queue answers a picture as the element behind it answered once it has kept that answer: a queue
    // that was answered flushing stops pushing, and one that was answered that the stream has ended keeps
    // pushing and refuses from the next picture or the one after.
    std::string answer = "ok";
    if (ended_in_order) {
      for (int more = 0; more < 5 && answer == "ok"; ++more) {
        answer = gst_flow_get_name(gst_pad_chain(entry, graph.Picture()));
        if (answer == "ok")
          g_usleep(20 * G_TIME_SPAN_MILLISECOND);
      }
    } else {
      Expect(TheChannelsQueueHasStopped(graph), name + ": the channel's queue has kept that answer");
      answer = gst_flow_get_name(gst_pad_chain(entry, graph.Picture()));
    }
    int foreign = 0;
    const std::string said = SaidWithin(graph, 200, &foreign);
    (void)LookAtPreviewChannel(graph.channel);
    const std::vector<std::string> records = graph.records.Take();
    if (ended_in_order) {
      Expect(answer == "eos", name + ": whoever pushes behind it reads that the stream has ended: " + answer);
      Expect(
          PreviewChannelRoute(graph.channel).active() && records.empty() && said.empty(),
          name + ": the channel has not failed, and nothing is said: " + said + Joined(records));
    } else {
      Expect(
          answer == "ok",
          name +
              ": whoever pushes the one after it reads that it was taken: the flushing answer was the branch's "
              "own: " +
              answer);
      Expect(
          !PreviewChannelRoute(graph.channel).active() &&
              records ==
                  std::vector<std::string>{Failed(
                      "stitched", 1, "The preview of stitched has failed: its branch refused a picture: flushing")} &&
              said.empty(),
          name + ": the channel has failed, in its own words, and nothing is said on the bus: " + said +
              Joined(records));
    }
    gst_object_unref(last);
    gst_object_unref(entry);
    gst_object_unref(handoff);
    gst_element_set_state(graph.pipeline, GST_STATE_NULL);
    Expect(Until([&] { return graph.freed == graph.pushed; }), name + ": every picture was let go of");
    owner.forget_routes();
  }
  // A whole flush of the stream's that has passed the entry is over: a flushing answer that the branch makes
  // by itself behind it is the branch's own. By both ways a flush comes to a pad: pushed by the element
  // before the channel, as a tee pushes a seek's, and sent to the entry's pad, where GStreamer gives the
  // pad's probes the flush's type for the start alone (gst_pad_send_event_unchecked).
  for (const bool pushed : {true, false}) {
    const std::string name = pushed ? "a sink ended with no error behind a flush that the source pushed"
                                    : "a sink ended with no error behind a flush that was sent to the entry";
    std::atomic<bool> behind_the_flush{false};
    Graph graph;
    RouteOwner owner;
    owner.initialize_selection("stitched", 1);
    owner.register_route("stitched", PreviewChannelRoute(graph.channel));
    ShowPreviewChannelFromTheStart(graph.channel, 1);
    graph.controls->when_read = [&](GstMiniObject* item) -> absl::Status {
      return GST_IS_BUFFER(item) && behind_the_flush
          ? absl::CancelledError("as a cancelled output ends the element it reads")
          : absl::OkStatus();
    };
    graph.Play();
    graph.Push();
    Expect(Until([&] { return graph.controls->pictures == 1; }), name + ": the output takes the first picture");
    GstPad* entry = gst_element_get_static_pad(graph.channel, "sink");
    if (pushed) {
      Expect(graph.Flush(), name + ": a whole flush of the stream's passes the entry");
    } else {
      GstSegment segment;
      gst_segment_init(&segment, GST_FORMAT_TIME);
      Expect(
          gst_pad_send_event(entry, gst_event_new_flush_start()) &&
              gst_pad_send_event(entry, gst_event_new_flush_stop(TRUE)) &&
              gst_pad_send_event(entry, gst_event_new_segment(&segment)),
          name + ": a whole flush of the stream's passes the entry, and the stream's segment after it");
    }
    Expect(Until([&] { return graph.freed == 1; }, 3000), name + ": the flush takes back the picture the sink held");
    behind_the_flush = true;
    // The picture the output cannot take: from the source where the source flushed, behind its segment.
    if (pushed)
      graph.Push();
    else
      Expect(gst_pad_chain(entry, graph.Picture()) == GST_FLOW_OK, name + ": a picture behind the flush is taken");
    Expect(
        Until([&] { return graph.controls->ended_its_sink.load(); }),
        name + ": the output's thread ends the element it reads");
    Expect(gst_pad_chain(entry, graph.Picture()) == GST_FLOW_OK, name + ": the next picture is taken by the queue");
    Expect(Until([&] { return graph.freed == 3; }, 3000), name + ": and refused behind it");
    Expect(TheChannelsQueueHasStopped(graph), name + ": the channel's queue has kept that answer");
    const std::string answer = gst_flow_get_name(gst_pad_chain(entry, graph.Picture()));
    int foreign = 0;
    const std::string said = SaidWithin(graph, 200, &foreign);
    (void)LookAtPreviewChannel(graph.channel);
    const std::vector<std::string> records = graph.records.Take();
    Expect(
        answer == "ok",
        name +
            ": whoever pushes the one after it reads that it was taken: the flush is over, and the flushing "
            "answer was the branch's own: " +
            answer);
    Expect(
        !PreviewChannelRoute(graph.channel).active() &&
            records ==
                std::vector<std::string>{Failed(
                    "stitched", 1, "The preview of stitched has failed: its branch refused a picture: flushing")} &&
            said.empty(),
        name + ": the channel has failed, in its own words, and nothing is said on the bus: " + said + Joined(records));
    gst_object_unref(entry);
    gst_element_set_state(graph.pipeline, GST_STATE_NULL);
    Expect(Until([&] { return graph.freed == graph.pushed; }), name + ": every picture was let go of");
    owner.forget_routes();
  }
  {
    const std::string name = "an element that goes down with a picture waiting at it";
    Graph graph;
    RouteOwner owner;
    owner.initialize_selection("stitched", 1);
    owner.register_route("stitched", PreviewChannelRoute(graph.channel));
    ShowPreviewChannelFromTheStart(graph.channel, 1);
    graph.Play();
    graph.Push();
    Expect(Until([&] { return graph.controls->pictures == 1; }), name + ": the output takes the first picture");
    // A pipeline that waits in PAUSED: the sink the output reads holds the next picture it is given until
    // the pipeline plays again, and the channel's queue fills behind it.
    Expect(
        gst_element_set_state(graph.pipeline, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE &&
            gst_element_get_state(graph.pipeline, nullptr, nullptr, 5 * GST_SECOND) == GST_STATE_CHANGE_SUCCESS,
        name + ": the pipeline waits in PAUSED");
    GstPad* entry = gst_element_get_static_pad(graph.channel, "sink");
    Expect(
        gst_pad_chain(entry, graph.Picture()) == GST_FLOW_OK && gst_pad_chain(entry, graph.Picture()) == GST_FLOW_OK,
        name + ": two more are taken: the sink the output reads holds one, one waits in the channel's queue");
    Pusher waiting(entry, graph.Picture());
    g_usleep(100 * G_TIME_SPAN_MILLISECOND);
    Expect(!waiting.answered, name + ": a fourth waits for the queue, and whoever pushed it with it");
    std::thread down([&] { gst_element_set_state(graph.pipeline, GST_STATE_NULL); });
    const std::string answer = waiting.Answer(graph);
    down.join();
    Expect(
        answer == "flushing",
        name + ": whoever pushed it reads the pipeline's stop, as the channel's queue says it: " + answer);
    Expect(
        PreviewChannelRoute(graph.channel).active() && !LookAtPreviewChannel(graph.channel) &&
            graph.records.Take().empty(),
        name + ": the channel has not failed, and says nothing");
    gst_object_unref(entry);
    Expect(Until([&] { return graph.freed == graph.pushed; }), name + ": every picture was let go of");
    owner.forget_routes();
  }
}

// Which error says why a channel has failed (unit 28b), with errors the test says by hand under the
// children's names: the first error of the sink the output reads, which holds the output's own words. The
// error of another child, and a picture's refusal, can come before it and leave the reason open to it; a
// second error of the sink's does not take the first one's place; and an error with nothing added to it is
// said by its words alone, as is one whose place ends its line with nothing behind it. A message that
// carries no error at all, which GStreamer's own macro never makes, is still the channel's failure, in
// words of the channel's.
void TestWhichErrorSaysWhy() {
  enum class First { kAnotherChildsError, kARefusal, kTheSinksErrorBare, kNothingBehindTheLine, kNoErrorInIt };
  for (const First first :
       {First::kAnotherChildsError,
        First::kARefusal,
        First::kTheSinksErrorBare,
        First::kNothingBehindTheLine,
        First::kNoErrorInIt}) {
    const std::string name = first == First::kAnotherChildsError ? "an error of the channel's queue first"
        : first == First::kARefusal                              ? "a picture's refusal first"
        : first == First::kTheSinksErrorBare                     ? "an error of the sink's with nothing added"
        : first == First::kNothingBehindTheLine                  ? "an error with nothing behind its place's line"
                                                                 : "an error message that carries no error";
    std::atomic<int> pictures_read{0};
    Graph graph;
    RouteOwner owner;
    owner.initialize_selection("stitched", 1);
    owner.register_route("stitched", PreviewChannelRoute(graph.channel));
    ShowPreviewChannelFromTheStart(graph.channel, 1);
    if (first == First::kARefusal)
      graph.controls->when_read = [&](GstMiniObject* item) -> absl::Status {
        return GST_IS_BUFFER(item) && pictures_read++ == 0
            ? absl::CancelledError("as a cancelled output ends the element it reads")
            : absl::OkStatus();
      };
    graph.Play();
    graph.Push();
    GstElement* queue = gst_bin_get_by_name(GST_BIN(graph.channel), "stitched_gpu_preview_queue");
    GstElement* handoff = gst_bin_get_by_name(GST_BIN(graph.channel), "stitched_gpu_preview_handoff");
    GstPad* entry = gst_element_get_static_pad(graph.channel, "sink");
    Expect(queue && handoff, name + ": the channel's queue and the element its output reads");
    if (!queue || !handoff)
      continue;
    std::string expected = "the sink's own words: what the output could not take";
    if (first == First::kARefusal) {
      Expect(
          Until([&] { return graph.controls->ended_its_sink.load(); }),
          name + ": the output's thread ends the element it reads, with no error");
      Expect(gst_pad_chain(entry, graph.Picture()) == GST_FLOW_OK, name + ": the next picture is taken by the queue");
      Expect(TheChannelsQueueHasStopped(graph), name + ": and refused behind it");
      Expect(gst_pad_chain(entry, graph.Picture()) == GST_FLOW_OK, name + ": the one after it is answered as taken");
    } else {
      Expect(Until([&] { return graph.controls->pictures == 1; }), name + ": the output takes the first picture");
      if (first == First::kAnotherChildsError)
        GST_ELEMENT_ERROR(queue, STREAM, FAILED, ("the queue's own words"), ("%s", "its reason"));
    }
    const bool one_message = first != First::kAnotherChildsError && first != First::kARefusal;
    if (!one_message) {
      Expect(!PreviewChannelRoute(graph.channel).active(), name + ": the channel has failed by it");
      GST_ELEMENT_ERROR(handoff, STREAM, FAILED, ("the sink's own words"), ("%s", "what the output could not take"));
      GST_ELEMENT_ERROR(handoff, STREAM, FAILED, ("the sink's later words"), ("%s", "what followed"));
    } else {
      expected = "the sink's own words";
      if (first == First::kTheSinksErrorBare) {
        GST_ELEMENT_ERROR(handoff, STREAM, FAILED, ("the sink's own words"), (nullptr));
      } else if (first == First::kNothingBehindTheLine) {
        GError* error = g_error_new_literal(GST_STREAM_ERROR, GST_STREAM_ERROR_FAILED, "the sink's own words");
        gst_element_post_message(
            handoff, gst_message_new_error(GST_OBJECT(handoff), error, "somewhere (): its name:\n"));
        g_error_free(error);
      } else {
        gst_element_post_message(handoff, gst_message_new_error(GST_OBJECT(handoff), nullptr, nullptr));
        expected = "its branch failed";
      }
      Expect(!PreviewChannelRoute(graph.channel).active(), name + ": the channel has failed by it");
    }
    Expect(!LookAtPreviewChannel(graph.channel), name + ": a failed channel owes nothing");
    const std::vector<std::string> records = graph.records.Take();
    Expect(
        records == std::vector<std::string>{Failed("stitched", 1, "The preview of stitched has failed: " + expected)},
        name + ": the sink's first error says why: " + Joined(records));
    int foreign = 0;
    const std::string said = SaidWithin(graph, 200, &foreign);
    const std::string by_hand = first == First::kNoErrorInIt ? "[stitched_gpu_preview_handoff: ]"
        : one_message
        ? "[stitched_gpu_preview_handoff: the sink's own words]"
        : std::string(
              first == First::kAnotherChildsError ? "[stitched_gpu_preview_queue: the queue's own words]" : "") +
            "[stitched_gpu_preview_handoff: the sink's own words][stitched_gpu_preview_handoff: the sink's later "
            "words]";
    Expect(
        said == by_hand && foreign == 0,
        name + ": each error went on to the pipeline as it came, under a preview's own name: " + said);
    gst_object_unref(entry);
    gst_object_unref(handoff);
    gst_object_unref(queue);
    gst_element_set_state(graph.pipeline, GST_STATE_NULL);
    Expect(
        graph.controls->cancelled && !graph.controls->finished,
        name + ": going down, the output is given up and not asked to finish");
    Expect(Until([&] { return graph.freed == graph.pushed; }), name + ": every picture was let go of");
    owner.forget_routes();
  }
}

// A channel whose branch fails before its output has opened (unit 28b), with its first picture waiting at
// the entry for a paused process: when the process goes on, that picture opens nothing. The channel has
// failed, its pictures go no further than its entry, and its stream's end still comes.
void TestABranchThatFailsBeforeAnOutputOpens() {
  Graph graph;
  RouteOwner owner;
  owner.initialize_selection("stitched", 1);
  owner.register_route("stitched", PreviewChannelRoute(graph.channel));
  ShowPreviewChannelFromTheStart(graph.channel, 1);
  graph.CountAtTheEnd();
  graph.Play();
  const auto paused = PausePreviewChannel(graph.channel, true);
  Expect(paused.ok() && *paused, "a pause of the process before any picture");
  graph.Push(2);
  g_usleep(100 * G_TIME_SPAN_MILLISECOND);
  Expect(graph.opened == 0 && graph.freed == 0, "the first picture waits at the entry and opens nothing");
  GstElement* handoff = gst_bin_get_by_name(GST_BIN(graph.channel), "stitched_gpu_preview_handoff");
  Expect(handoff != nullptr, "the element an output would read");
  if (!handoff)
    return;
  GST_ELEMENT_ERROR(handoff, STREAM, FAILED, ("the sink's own words"), ("%s", "before any output"));
  gst_object_unref(handoff);
  Expect(!PreviewChannelRoute(graph.channel).active(), "an error of its branch: the channel has failed");
  Expect(PausePreviewChannel(graph.channel, false).ok(), "the process goes on");
  Expect(
      Until([&] { return graph.freed == graph.pushed; }, 3000),
      "the pictures that waited are taken at the entry and let go of");
  Expect(
      graph.opened == 0 && graph.at_the_end == 0,
      "no output is opened for a branch that has failed, and no picture goes further than the entry: " +
          std::to_string(graph.opened.load()) + " and " + std::to_string(graph.at_the_end.load()));
  Expect(!LookAtPreviewChannel(graph.channel), "a failed channel owes nothing");
  Expect(
      graph.records.Take() ==
          std::vector<std::string>{
              Failed("stitched", 1, "The preview of stitched has failed: the sink's own words: before any output")},
      "its failure is said under the request it is shown under, in the error's words");
  Expect(
      graph.Message(GST_MESSAGE_ERROR, 1000) == "the sink's own words", "the error went on to the pipeline as it came");
  // A second pause of the process: a picture of a channel that has failed does not wait for the resume, as
  // one that could still open an output would.
  const auto again = PausePreviewChannel(graph.channel, true);
  Expect(again.ok() && *again, "a second pause of the process");
  graph.Push();
  Expect(
      Until([&] { return graph.freed == graph.pushed; }, 2000),
      "a picture that comes to a failed channel while the process is paused is taken at the entry at once");
  Expect(PausePreviewChannel(graph.channel, false).ok(), "the process goes on again");
  graph.End();
  Expect(graph.Message(GST_MESSAGE_EOS) == "eos", "and the stream's end reaches the pipeline");
  // Gone down, the answer that stood in an output's place has gone with the element, and the channel names
  // it no more: the launch's watch still looks at a channel whose pipeline is gone (PreviewChannel.h).
  gst_element_set_state(graph.pipeline, GST_STATE_NULL);
  Expect(
      !LookAtPreviewChannel(graph.channel) && graph.records.Take().empty(),
      "gone down, the channel owes nothing and says nothing");
  const auto captured = CapturePreviewChannel(graph.channel, 100);
  Expect(
      absl::IsNotFound(captured.status()) && captured.status().message() == "GPU preview has not presented a frame",
      "a capture of it finds no output, as of any channel that has gone down: " + captured.status().ToString());
  Set(graph.channel, true, false, true);
  Expect(
      Are(graph.channel, true, false, true), "and the layers it is asked for are kept, with nothing to give them to");
  owner.forget_routes();
}

// An end that passed the entry while the output read, a flush that took it back, and a branch that fails
// behind the flush (unit 28b): the channel has failed, and has no end to answer: the one that had passed its
// entry went with the flush.
void TestAFailureBehindAFlushThatTookTheEndBack() {
  Graph graph;
  RouteOwner owner;
  owner.initialize_selection("stitched", 1);
  owner.register_route("stitched", PreviewChannelRoute(graph.channel));
  ShowPreviewChannelFromTheStart(graph.channel, 1);
  graph.Play();
  graph.Push();
  Expect(Until([&] { return graph.controls->pictures == 1; }), "a picture is taken");
  graph.End();
  Expect(graph.Message(GST_MESSAGE_EOS) == "eos", "the stream's end passes the entry and reaches the pipeline");
  // The flush is pushed on the source's pad: sent to the source, which has ended, it would start the source's
  // task again, and the source would say its end once more.
  GstPad* out = gst_element_get_static_pad(graph.source, "src");
  Expect(
      gst_pad_push_event(out, gst_event_new_flush_start()) && gst_pad_push_event(out, gst_event_new_flush_stop(TRUE)),
      "a flush behind the end");
  gst_object_unref(out);
  GstElement* handoff = gst_bin_get_by_name(GST_BIN(graph.channel), "stitched_gpu_preview_handoff");
  Expect(handoff != nullptr, "the element the output read");
  if (!handoff)
    return;
  GST_ELEMENT_ERROR(handoff, STREAM, FAILED, ("the sink's own words"), ("%s", "behind the flush"));
  gst_object_unref(handoff);
  Expect(
      !PreviewChannelRoute(graph.channel).active(), "an error of its branch behind the flush: the channel has failed");
  Expect(graph.Message(GST_MESSAGE_ERROR, 1000) == "the sink's own words", "the error went on to the pipeline");
  Expect(
      graph.Message(GST_MESSAGE_EOS, 500).empty(),
      "the channel answers no end: the flush had taken back the one that passed its entry");
  owner.forget_routes();
}

// An error that the output's own thread says while a call into the output waits for that thread
// (unit 28b). The process's pause waits for an output that draws what it holds behind its stream's end; the
// output's thread, on its way out, says an error under the name of the element it reads. The channel takes
// that failure on the output's thread without the lock that is held across the pause's call into the
// output, so the output's thread goes on, the output finishes, and the pause is made. With that lock the
// two would wait for each other: the test says so and ends there, where it would stand for ever.
// The order is the output's own word and no time: the first thing the stand-in's Finish does is to say that
// it was called, and its thread says the error only once that stands.
void TestAnErrorFromTheOutputsThreadDuringACall() {
  std::atomic<bool> inside{false};
  Graph graph;
  RouteOwner owner;
  owner.initialize_selection("stitched", 1);
  owner.register_route("stitched", PreviewChannelRoute(graph.channel));
  ShowPreviewChannelFromTheStart(graph.channel, 1);
  GstElement* handoff = gst_bin_get_by_name(GST_BIN(graph.channel), "stitched_gpu_preview_handoff");
  Expect(handoff != nullptr, "the element the output reads");
  if (!handoff)
    return;
  {
    std::lock_guard<std::mutex> lock(graph.controls->mutex);
    graph.controls->when_at_end = [&] {
      // Not before the pause is inside its call into the output, which then waits for this thread.
      inside = Until([&] {
        const std::vector<std::string> calls = graph.controls->Calls();
        return std::find(calls.begin(), calls.end(), "finish") != calls.end();
      });
      GST_ELEMENT_ERROR(handoff, STREAM, FAILED, ("the sink's own words"), ("%s", "while its output finished"));
    };
  }
  graph.Play();
  graph.Push(2);
  Expect(Until([&] { return graph.controls->pictures == 2; }), "two pictures are taken");
  graph.End();
  Expect(graph.Message(GST_MESSAGE_EOS) == "eos", "the stream's end reaches the pipeline");
  // As an output that has read its end answers a pause: it has nothing to pause.
  graph.controls->paused = false;
  std::atomic<bool> answered{false};
  absl::StatusOr<bool> paused = false;
  std::thread pauser([&] {
    paused = PausePreviewChannel(graph.channel, true);
    answered = true;
  });
  // The output's thread gives the pause ten seconds to come into the output, and the pause is given that
  // and eight more to be made.
  const bool made = Until([&] { return answered.load(); }, 18000);
  Expect(made, "the pause is made though the output's thread said an error while the pause waited for it");
  if (!made) {
    // The output's thread and the pause wait for each other: nothing here can be taken down.
    std::cout << checks << " checks, " << failures << " failed" << std::endl;
    std::_Exit(1);
  }
  pauser.join();
  Expect(inside.load(), "the output's thread said its error once the pause was inside its call into the output");
  Expect(paused.ok() && *paused, "and it answers as a pause that was made");
  Expect(!PreviewChannelRoute(graph.channel).active(), "the channel has failed by that error");
  Expect(!LookAtPreviewChannel(graph.channel), "a failed channel owes nothing");
  Expect(
      graph.records.Take() ==
          std::vector<std::string>{Failed(
              "stitched", 1, "The preview of stitched has failed: the sink's own words: while its output finished")},
      "its failure is said under the request it is shown under, in the error's words");
  Expect(
      graph.Message(GST_MESSAGE_ERROR, 1000) == "the sink's own words", "the error went on to the pipeline as it came");
  (void)PausePreviewChannel(graph.channel, false);
  gst_object_unref(handoff);
  gst_element_set_state(graph.pipeline, GST_STATE_NULL);
  Expect(graph.controls->finished, "the output was let finish by the pause");
  owner.forget_routes();
}

// A capture that is waiting behind a seek when its channel's branch fails (unit 28b). Behind a seek a
// capture waits for the new place's first picture, for as long as its caller gives it. A channel whose
// branch fails takes no picture of any place: the capture that waited is answered then, in the failure's
// words, and does not wait its time out. The failure comes 300 ms after the capture was asked, which is
// time enough for it to be in its wait; one that came behind the failure is answered at once all the same.
void TestACaptureThatWaitsWhenItsBranchFails() {
  Graph graph;
  RouteOwner owner;
  owner.initialize_selection("stitched", 1);
  owner.register_route("stitched", PreviewChannelRoute(graph.channel));
  ShowPreviewChannelFromTheStart(graph.channel, 1);
  graph.Play();
  graph.Push();
  Expect(Until([&] { return graph.controls->pictures == 1; }), "a picture is taken");
  GstElement* handoff = gst_bin_get_by_name(GST_BIN(graph.channel), "stitched_gpu_preview_handoff");
  Expect(handoff != nullptr, "the element the output reads");
  if (!handoff)
    return;
  Expect(BeginPreviewChannelSeek(graph.channel, 51).ok(), "a seek begins at the channel");
  std::atomic<bool> asking{false};
  std::thread fails([&] {
    Until([&] { return asking.load(); });
    g_usleep(300 * G_TIME_SPAN_MILLISECOND);
    GST_ELEMENT_ERROR(handoff, STREAM, FAILED, ("the sink's own words"), ("%s", "behind a seek"));
  });
  const gint64 asked_at = g_get_monotonic_time();
  asking = true;
  const auto captured = CapturePreviewChannel(graph.channel, 100, 5 * GST_SECOND);
  const gint64 waited = (g_get_monotonic_time() - asked_at) / 1000;
  fails.join();
  Expect(
      waited < 2500,
      "a capture that waits behind a seek is answered when the branch fails, and does not wait out its five "
      "seconds: after " +
          std::to_string(waited) + " ms");
  Expect(
      absl::IsFailedPrecondition(captured.status()) &&
          captured.status().message() == "The preview of stitched has failed: the sink's own words: behind a seek",
      "in the failure's words, which say once that the preview has failed: " + captured.status().ToString());
  gst_object_unref(handoff);
  owner.forget_routes();
}

// A channel whose branch failed with the stream's end inside it, taken down with no look in between
// (unit 28b). The channel answered that end itself, so going down makes its last look as behind any end,
// and the failure nobody had looked for is said then, under the request the channel is shown under.
void TestAFailedBranchTakenDownWithNoLook() {
  std::atomic<bool> let_go{false};
  std::atomic<int> pictures_read{0};
  Graph graph;
  RouteOwner owner;
  owner.initialize_selection("stitched", 1);
  owner.register_route("stitched", PreviewChannelRoute(graph.channel));
  ShowPreviewChannelFromTheStart(graph.channel, 1);
  graph.controls->when_read = [&](GstMiniObject* item) -> absl::Status {
    if (!GST_IS_BUFFER(item) || pictures_read++ != 0)
      return absl::OkStatus();
    Until([&] { return let_go.load(); }, 10000);
    return absl::InvalidArgumentError("Program output needs one frame's metadata");
  };
  graph.Play();
  graph.Push(3);
  graph.End();
  // The end is inside the channel once the pad at its entry keeps the end's event: behind two pictures, the
  // output holding the first.
  GstPad* entry = gst_element_get_static_pad(graph.channel, "sink");
  Expect(
      Until(
          [&] {
            GstEvent* end = gst_pad_get_sticky_event(entry, GST_EVENT_EOS, 0);
            if (end)
              gst_event_unref(end);
            return end != nullptr;
          },
          5000),
      "the stream's end passes the channel's entry while the output holds its first picture");
  gst_object_unref(entry);
  let_go = true;
  Expect(graph.Message(GST_MESSAGE_EOS) == "eos", "the branch fails, and the channel answers the end itself");
  // The ended element's own error, which has the last word on the reason, has been said by then.
  Expect(
      Until([&] { return graph.controls->ended_its_sink.load(); }),
      "the output's thread has ended the element it read");
  gst_element_set_state(graph.pipeline, GST_STATE_NULL);
  const std::vector<std::string> records = graph.records.Take();
  Expect(
      records ==
          std::vector<std::string>{Failed(
              "stitched",
              1,
              "The preview of stitched has failed: Program output branch failed: INVALID_ARGUMENT: Program output "
              "needs one frame's metadata")},
      "going down with no look before, the channel says the failure nobody had looked for: " + Joined(records));
  owner.forget_routes();
}

// A child's error while the element goes down (unit 28b) is not the channel's failure: what the children
// say then is the pipeline's own stop. The output says an error under its sink's name while it is let
// finish, which is on the element's way down; the channel says no `failed` and has not failed.
void TestAChildsErrorOnTheWayDown() {
  Graph graph;
  RouteOwner owner;
  owner.initialize_selection("stitched", 1);
  owner.register_route("stitched", PreviewChannelRoute(graph.channel));
  ShowPreviewChannelFromTheStart(graph.channel, 1);
  GstElement* handoff = gst_bin_get_by_name(GST_BIN(graph.channel), "stitched_gpu_preview_handoff");
  Expect(handoff != nullptr, "the element the output reads");
  if (!handoff)
    return;
  {
    std::lock_guard<std::mutex> lock(graph.controls->mutex);
    graph.controls->when_finished = [&] {
      GST_ELEMENT_ERROR(handoff, STREAM, FAILED, ("the sink's own words"), ("%s", "on the way down"));
    };
  }
  graph.Play();
  graph.Push(2);
  Expect(Until([&] { return graph.controls->pictures == 2; }), "two pictures are taken");
  graph.End();
  Expect(graph.Message(GST_MESSAGE_EOS) == "eos", "the stream's end reaches the pipeline");
  (void)graph.records.Take();
  gst_element_set_state(graph.pipeline, GST_STATE_NULL);
  Expect(graph.controls->finished, "going down, the output is let finish, and says its error on the way");
  const std::vector<std::string> records = graph.records.Take();
  Expect(
      records.empty() && PreviewChannelRoute(graph.channel).active(),
      "an error of a child on the element's way down is not the channel's failure: no `failed` is said, and the "
      "channel has not failed: " +
          Joined(records));
  gst_object_unref(handoff);
  owner.forget_routes();
}

// An error in the branch of Program's channel, the render sink's (unit 28b): none of it is the channel's.
// The error reaches the pipeline as it came, under a name the application does not take for a preview's
// own, so it ends the run by name as before; the channel has not failed, says nothing, and asks nothing of
// the output that is lent to it.
void TestAnErrorInProgramsBranch() {
  Records records;
  Lent program(kProgram, &records);
  Expect(program.element != nullptr, "Program's channel");
  if (!program.element)
    return;
  program.Open();
  RouteOwner owner;
  owner.initialize_selection("program", 1);
  owner.register_route("program", PreviewChannelRoute(program.element));
  ShowPreviewChannelFromTheStart(program.element, 1);
  GstElement* pipeline = gst_pipeline_new("programs");
  GstElement* inside = gst_element_factory_make("fakesink", "inside");
  gst_bin_add(GST_BIN(program.element), inside);
  gst_bin_add(GST_BIN(pipeline), program.element);
  GstBus* bus = gst_element_get_bus(pipeline);
  const std::string before = Joined(program.controls->Calls());
  GST_ELEMENT_ERROR(inside, STREAM, FAILED, ("the render sink's branch failed"), ("%s", "why it did"));
  GstMessage* message = gst_bus_timed_pop_filtered(bus, 5 * GST_SECOND, GST_MESSAGE_ERROR);
  Expect(message != nullptr, "an error of a child of Program's channel reaches the pipeline");
  if (message) {
    GError* error = nullptr;
    gchar* detail = nullptr;
    gst_message_parse_error(message, &error, &detail);
    Expect(
        GST_MESSAGE_SRC(message) == GST_OBJECT_CAST(inside) && error &&
            std::string(error->message) == "the render sink's branch failed" && detail &&
            std::strstr(detail, "why it did"),
        "as it came: under the child's name, with its words");
    Expect(!IsAPreviewsOwn(GST_MESSAGE_SRC(message)), "under a name that is not a preview's own: it is the run's");
    g_clear_error(&error);
    g_free(detail);
    gst_message_unref(message);
  }
  Expect(PreviewChannelRoute(program.element).active(), "Program's channel has not failed");
  Expect(!LookAtPreviewChannel(program.element) && records.Take().empty(), "and says nothing");
  Expect(
      Joined(program.controls->Calls()) == before,
      "nor is anything asked of the output that is lent to it: " + Joined(program.controls->Calls()));
  gst_object_unref(bus);
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(pipeline);
  owner.forget_routes();
}

// An output that cannot say what its window drew when its element goes down: the channel keeps nothing of it.
void TestAnOutputThatCannotSayWhatItDrew() {
  Graph graph;
  graph.Play();
  graph.Push();
  Expect(Until([&] { return graph.controls->pictures == 1; }), "a picture is taken");
  {
    std::lock_guard<std::mutex> lock(graph.controls->mutex);
    graph.controls->cannot_say_drawn = absl::UnavailableError("the window is gone");
  }
  gst_element_set_state(graph.pipeline, GST_STATE_NULL);
  Expect(!PreviewChannelDrawn(graph.channel), "nothing is kept of what an output could not say it drew");
}

// Program's channel goes down before its lender takes the output back, as the sinks' bin lets go of its
// outputs after its children have gone down: what the output's window drew is kept all the same.
void TestALentOutputTakenBackAfterItsElementWentDown() {
  Records records;
  Lent program(kProgram, &records);
  program.Open();
  program.controls->drawn.pictures = 7;
  GstElement* pipeline = gst_pipeline_new("lent");
  gst_bin_add(GST_BIN(pipeline), program.element);
  Expect(
      gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE,
      "Program's channel plays in a pipeline");
  gst_element_set_state(pipeline, GST_STATE_NULL);
  TakeBackPreviewOutput(program.element, program.output.get(), true);
  program.output.reset();
  const auto drawn = PreviewChannelDrawn(program.element);
  Expect(
      drawn && drawn->pictures == 7,
      "what a lent output drew is kept where its element went down before the output was taken back");
  gst_object_unref(pipeline);
}

// A look at a channel whose element has gone down, as the application's watch goes on looking until it
// forgets its channels: nothing is owed, and the output, which went with the element, is asked nothing.
void TestALookAfterTheElementWentDown() {
  Graph graph;
  ShowPreviewChannelFromTheStart(graph.channel, 1);
  graph.Play();
  graph.Push();
  Expect(Until([&] { return graph.controls->pictures == 1; }), "a picture is taken");
  gst_element_set_state(graph.pipeline, GST_STATE_NULL);
  int asked = 0;
  bool gone = false;
  {
    std::lock_guard<std::mutex> lock(graph.controls->mutex);
    asked = graph.controls->readies + graph.controls->failures_asked;
    gone = graph.controls->destroyed;
  }
  Expect(gone, "the output went with its element");
  Expect(!LookAtPreviewChannel(graph.channel), "a channel that has gone down owes nothing");
  std::lock_guard<std::mutex> lock(graph.controls->mutex);
  Expect(
      graph.controls->readies + graph.controls->failures_asked == asked,
      "and its output, which is gone, is asked nothing");
}

// What GLib's print function was given while a test listened.
std::string printed;

// A channel that is given no `say` prints its records itself, and one that is given a `say` prints nothing.
void TestARecordWithoutSay() {
  const GPrintFunc before = g_set_print_handler(+[](const gchar* text) { printed += text ? text : ""; });
  {
    PreviewChannelParts parts;
    parts.channel = kStitched;
    parts.pending_events = 10;
    parts.open = [](const GstCaps*, GstElement*, PreviewPictureTaken) {
      return absl::StatusOr<std::unique_ptr<PreviewOutput>>(absl::InternalError("the test opens none here"));
    };
    parts.frames = [](GstPad** src) {
      GstElement* identity = gst_element_factory_make("identity", nullptr);
      *src = gst_element_get_static_pad(identity, "src");
      return identity;
    };
    GstElement* element = MakePreviewChannel(std::move(parts));
    Expect(element != nullptr, "a channel is made without `say`");
    if (element) {
      gst_object_ref_sink(element);
      printed.clear();
      Expect(PreviewChannelRoute(element).quiesce(7), "and is switched off");
      Expect(printed == Deactivated("stitched", 7), "it prints its record itself: [" + printed + "]");
      gst_object_unref(element);
    }
  }
  {
    Records records;
    Lent stitched(kStitched, &records);
    printed.clear();
    Expect(PreviewChannelRoute(stitched.element).quiesce(8), "a channel with `say` is switched off");
    Expect(
        records.Take() == std::vector<std::string>{Deactivated("stitched", 8)},
        "its record goes where it was told to say it");
    Expect(printed.empty(), "and nothing is printed beside: [" + printed + "]");
  }
  g_set_print_handler(before);
}

// What a channel keeps before its output opens, one thing at a time, and what the output took of it.
void TestWhatIsKeptOneAtATime() {
  const std::string file = "/games/g/_hockeymon/rink_mask_0.png";
  const std::string with_mask = "layers 0 0 mask " + file + " of generation-7/authorization-3 record '" +
      "HSTREAM_PREVIEW_OVERLAY channel=stitched rink-mask=" + file + "'";
  struct One {
    const char* property;
    std::string call;
    int masks;
  };
  for (const One& one :
       {One{"show-player-tracking", "layers 1 0 no mask record ''", 0},
        One{"show-play-tracking", "layers 0 1 no mask record ''", 0},
        One{"show-rink-mask", with_mask, 1}}) {
    Records records;
    Masks masks;
    Lent stitched(kStitched, &records, &masks);
    g_object_set(G_OBJECT(stitched.element), one.property, TRUE, nullptr);
    const int asked = masks.asked;
    stitched.Open();
    Expect(
        stitched.controls->Calls() == (std::vector<std::string>{"visible 0 0", one.call}),
        std::string(one.property) + " alone, kept before the output opens, is given to it at its opening: " +
            Joined(stitched.controls->Calls()));
    Expect(
        masks.asked - asked == one.masks,
        std::string(one.property) +
            ": the mask is read at the opening only for the rink's layer: " + std::to_string(masks.asked - asked));
  }
  {
    // A channel that was given no provider of a mask keeps the rink's layer without one.
    Records records;
    Lent stitched(kStitched, &records);
    g_object_set(G_OBJECT(stitched.element), "show-rink-mask", TRUE, nullptr);
    stitched.Open();
    Expect(
        stitched.controls->Calls() == (std::vector<std::string>{"visible 0 0", "layers 0 0 no mask record ''"}),
        "the rink's layer of a channel with no provider of a mask: " + Joined(stitched.controls->Calls()));
  }
  {
    // What the output took at its opening is what the properties go back to when it refuses a later one.
    Records records;
    Lent stitched(kStitched, &records);
    g_object_set(G_OBJECT(stitched.element), "show-player-tracking", TRUE, nullptr);
    stitched.Open();
    stitched.controls->layers = absl::InternalError("the layers");
    g_object_set(G_OBJECT(stitched.element), "show-play-tracking", TRUE, nullptr);
    Expect(
        Are(stitched.element, true, false, false),
        "a layer the output refuses leaves the properties at what it took at its opening");
  }
  {
    // Layers the output refused at its opening are not what the properties go back to.
    Records records;
    Lent stitched(kStitched, &records);
    stitched.controls->layers = absl::InternalError("the layers");
    g_object_set(G_OBJECT(stitched.element), "show-player-tracking", TRUE, nullptr);
    stitched.Open();
    g_object_set(G_OBJECT(stitched.element), "show-play-tracking", TRUE, nullptr);
    Expect(
        Are(stitched.element, false, false, false),
        "layers an output refused at its opening and after it leave the properties at none");
  }
  {
    // An output that refuses to be shown at its opening leaves a channel that is shown inactive.
    Records records;
    Lent stitched(kStitched, &records);
    ShowPreviewChannelFromTheStart(stitched.element, 3);
    Expect(PreviewChannelRoute(stitched.element).active(), "a channel shown from the start is active with no output");
    stitched.controls->visible = absl::FailedPreconditionError("no display");
    stitched.Open();
    Expect(
        !PreviewChannelRoute(stitched.element).active(),
        "an output that refuses to be shown at its opening leaves its channel inactive");
  }
  {
    // One that refuses to be hidden at its opening has refused nothing of a channel that is shown later.
    Records records;
    Lent stitched(kStitched, &records);
    stitched.controls->visible = absl::FailedPreconditionError("no display");
    stitched.Open();
    stitched.controls->visible = absl::OkStatus();
    ShowPreviewChannelFromTheStart(stitched.element, 3);
    Expect(
        PreviewChannelRoute(stitched.element).active(),
        "a channel that was hidden when its output refused, and is shown once the output takes it, is active");
  }
}

// A newer request arms the channel while its output is asked whether it is ready: the answer is the newer
// one's to get, and nothing is said for the request the look began under.
void TestANewerRequestDuringALook() {
  Records records;
  Lent stitched(kStitched, &records);
  stitched.Open();
  const auto route = PreviewChannelRoute(stitched.element);
  route.prepare(4);
  route.drain(true, 4);
  stitched.controls->ready = true;
  {
    std::lock_guard<std::mutex> lock(stitched.controls->mutex);
    stitched.controls->when_asked_ready = [&] { route.prepare(5); };
  }
  Expect(LookAtPreviewChannel(stitched.element), "a look that a newer request overtakes still owes an answer");
  Expect(records.Take().empty(), "and says nothing for the request it began under");
  {
    std::lock_guard<std::mutex> lock(stitched.controls->mutex);
    stitched.controls->when_asked_ready = nullptr;
  }
  Expect(!LookAtPreviewChannel(stitched.element), "the next look answers");
  Expect(records.Take() == std::vector<std::string>{Ready("stitched", 5, "1192x670")}, "under the newer request");
}

// The element goes down while its first picture's opening is under way: the going down waits for the
// opening, the output that then stands is given nothing of what the channel kept, and it is given up by the
// opening, which finds the element stopped, and by the going down.
void TestGoingDownDuringAnOpening() {
  Graph graph;
  std::mutex gate;
  std::condition_variable released;
  bool open = false;
  std::atomic<bool> at_the_opening{false};
  graph.opening = [&] {
    at_the_opening = true;
    std::unique_lock<std::mutex> lock(gate);
    released.wait(lock, [&] { return open; });
  };
  ShowPreviewChannelFromTheStart(graph.channel, 1);
  graph.Play();
  graph.Push();
  Expect(Until([&] { return at_the_opening.load(); }), "the first picture's opening is under way");
  std::thread down([&] { gst_element_set_state(graph.pipeline, GST_STATE_NULL); });
  g_usleep(200000);
  Expect(graph.controls->Calls().empty(), "nothing is asked of an output that does not stand yet");
  {
    std::lock_guard<std::mutex> lock(gate);
    open = true;
  }
  released.notify_all();
  down.join();
  Expect(
      graph.controls->Calls() == (std::vector<std::string>{"cancel", "cancel"}),
      "an output that opens while its element goes down is told nothing and is given up twice: " +
          Joined(graph.controls->Calls()));
  bool destroyed;
  {
    std::lock_guard<std::mutex> lock(graph.controls->mutex);
    destroyed = graph.controls->destroyed;
  }
  Expect(destroyed, "and it is gone when the element is down");

  // An opening that fails while its element goes down: no output was opened, so there is none to give up.
  Graph failing;
  std::mutex door;
  std::condition_variable let_out;
  bool out = false;
  std::atomic<bool> at_its_opening{false};
  failing.opening = [&] {
    at_its_opening = true;
    std::unique_lock<std::mutex> lock(door);
    let_out.wait(lock, [&] { return out; });
    failing.cannot_open = absl::UnavailableError("no display");
  };
  ShowPreviewChannelFromTheStart(failing.channel, 1);
  failing.Play();
  failing.Push();
  Expect(Until([&] { return at_its_opening.load(); }), "the first picture's opening is under way");
  std::atomic<bool> is_down{false};
  std::thread taking([&] {
    gst_element_set_state(failing.pipeline, GST_STATE_NULL);
    is_down = true;
  });
  g_usleep(200000);
  {
    std::lock_guard<std::mutex> lock(door);
    out = true;
  }
  let_out.notify_all();
  Expect(Until([&] { return is_down.load(); }, 5000), "the element comes down behind an opening that failed meanwhile");
  taking.join();
  Expect(
      failing.opened == 1 && failing.controls->Calls().empty(),
      "the opener was asked once, and nothing was asked of an output that never stood: " +
          Joined(failing.controls->Calls()));
}

// A seek that begins before a channel has an output (unit 29), which is before its first picture. Until
// the seek's flush is over at the channel's entry no output opens: a picture that comes there is the old
// place's, and the flush takes it back. An output it opened would have begun no seek and would take that
// picture as its timeline's first. The first picture behind the flush opens the output as any first. An
// opening that is under way when the seek begins is waited for, and the output that opened begins the
// seek.
void TestASeekBeforeTheFirstPicture() {
  // How many seeks the graph's output was asked to begin.
  const auto began = [](Graph& graph) {
    int seeks = 0;
    for (const std::string& call : graph.controls->Calls())
      seeks += call.rfind("seek ", 0) == 0;
    return seeks;
  };
  {
    Graph graph;
    graph.CountAtTheEnd();
    graph.Play();
    Expect(BeginPreviewChannelSeek(graph.channel, 51).ok(), "a seek begins at a channel that has no output");
    graph.Push();
    Expect(
        Until([&] { return graph.at_the_end == 1; }),
        "a picture of the old place comes to the channel behind the seek's beginning");
    Expect(graph.opened == 0, "and opens no output: the seek's flush is not over");
    Expect(graph.Flush(), "the seek's flush passes, and takes the picture back");
    Expect(graph.opened == 0, "no output was opened under the flush");
    graph.Push();
    Expect(Until([&] { return graph.controls->pictures == 1; }), "the first picture behind the flush is taken");
    Expect(graph.opened == 1, "by the output it opened, as a run's first picture opens one");
    Expect(began(graph) == 0, "an output that opened behind the flush has no seek to begin");
    // The next seek finds the output and asks it.
    Expect(BeginPreviewChannelSeek(graph.channel, 52).ok(), "the next seek begins");
    Expect(began(graph) == 1, "at the output that stands");
  }
  {
    Graph graph;
    std::mutex gate;
    std::condition_variable released;
    bool open = false;
    std::atomic<bool> at_the_opening{false};
    graph.opening = [&] {
      at_the_opening = true;
      std::unique_lock<std::mutex> lock(gate);
      released.wait(lock, [&] { return open; });
    };
    graph.Play();
    graph.Push();
    Expect(Until([&] { return at_the_opening.load(); }), "the first picture's opening is under way");
    std::atomic<bool> answered{false};
    absl::Status status;
    std::thread seek([&] {
      status = BeginPreviewChannelSeek(graph.channel, 53);
      answered = true;
    });
    g_usleep(300 * G_TIME_SPAN_MILLISECOND);
    Expect(!answered, "a seek waits for an opening that is under way");
    Expect(began(graph) == 0, "and has asked nothing of an output that does not stand yet");
    {
      std::lock_guard<std::mutex> lock(gate);
      open = true;
    }
    released.notify_all();
    seek.join();
    Expect(status.ok(), "the seek begins once the output stands: " + status.ToString());
    const std::vector<std::string> calls = graph.controls->Calls();
    Expect(
        std::find(calls.begin(), calls.end(), "seek 53") != calls.end(),
        "and the output that opened begins it: " + Joined(calls));
  }
}

// The end of a stream that another child than the sink says is not the end the sink hands its reader: an
// element that goes down after it gives its output up.
void TestAnEndOfAnotherChild() {
  Graph graph;
  graph.Play();
  graph.Push();
  Expect(Until([&] { return graph.controls->pictures == 1; }), "the output stands and has a picture");
  GstElement* queue = gst_bin_get_by_name(GST_BIN(graph.channel), "stitched_gpu_preview_queue");
  Expect(queue != nullptr, "the channel's queue");
  if (queue) {
    Expect(
        gst_element_post_message(queue, gst_message_new_eos(GST_OBJECT(queue))), "the queue says an end of its stream");
    gst_object_unref(queue);
  }
  graph.controls->Clear();
  gst_element_set_state(graph.pipeline, GST_STATE_NULL);
  Expect(
      graph.controls->Calls() == std::vector<std::string>{"cancel"},
      "an end that another child says is not the sink's: the output is given up: " + Joined(graph.controls->Calls()));
}

// Before the first picture: a flush opens nothing and is no error, and the first picture then opens the
// output as ever; a picture that comes with no caps cannot open one, which is the element's error.
void TestBeforeTheFirstPicture() {
  {
    Graph graph;
    graph.Play();
    Expect(graph.Flush(), "a flush before any picture");
    Expect(graph.opened == 0, "opens nothing");
    Expect(graph.Message(GST_MESSAGE_ERROR, 300).empty(), "and is no error");
    graph.Push();
    Expect(Until([&] { return graph.controls->pictures == 1; }), "the first picture is taken by the output");
    Expect(graph.opened == 1, "which it opened, once");
  }
  {
    Records records;
    std::atomic<int> asked{0};
    PreviewChannelParts parts;
    parts.channel = kStitched;
    parts.pending_events = 10;
    parts.say = records.Say();
    parts.open = [&asked](const GstCaps*, GstElement*, PreviewPictureTaken) {
      ++asked;
      return absl::StatusOr<std::unique_ptr<PreviewOutput>>(absl::InternalError("the test opens none here"));
    };
    parts.frames = [](GstPad** src) {
      GstElement* identity = gst_element_factory_make("identity", nullptr);
      *src = gst_element_get_static_pad(identity, "src");
      return identity;
    };
    GstElement* pipeline = gst_pipeline_new("capless");
    GstElement* channel = MakePreviewChannel(std::move(parts));
    gst_bin_add(GST_BIN(pipeline), channel);
    GstBus* bus = gst_element_get_bus(pipeline);
    Expect(
        gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_SUCCESS,
        "a channel alone in a pipeline plays");
    GstPad* entry = gst_element_get_static_pad(channel, "sink");
    (void)gst_pad_chain(entry, gst_buffer_new_allocate(nullptr, 16, nullptr));
    gst_object_unref(entry);
    GstMessage* message = gst_bus_timed_pop_filtered(bus, 5 * GST_SECOND, GST_MESSAGE_ERROR);
    std::string said;
    if (message) {
      GError* error = nullptr;
      gst_message_parse_error(message, &error, nullptr);
      said = error ? error->message : "";
      g_clear_error(&error);
      gst_message_unref(message);
    }
    Expect(
        said == "The preview of stitched could not be opened: the picture came without its caps",
        "a picture without caps cannot open an output: [" + said + "]");
    Expect(asked == 0, "and the opener is not asked for one");
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(bus);
    gst_object_unref(pipeline);
  }
}

// How often whoever listens for the rink's property was told.
int told_of_the_rink = 0;

// The layers' properties one at a time, a layer and the player drawing in one call in either order, and the
// notification of whoever listens.
void TestPropertiesOneAtATime() {
  const std::string file = "/games/g/_hockeymon/rink_mask_0.png";
  const std::string mask = " mask " + file + " of generation-7/authorization-3 record '" +
      "HSTREAM_PREVIEW_OVERLAY channel=stitched rink-mask=" + file + "'";
  Records records;
  Masks masks;
  Lent stitched(kStitched, &records, &masks);
  stitched.Open();
  GObject* object = G_OBJECT(stitched.element);
  told_of_the_rink = 0;
  g_signal_connect(
      object,
      "notify::show-rink-mask",
      G_CALLBACK(+[](GObject*, GParamSpec*, gpointer) { ++told_of_the_rink; }),
      nullptr);
  const auto after = [&](const std::string& what, const std::vector<std::string>& calls) {
    Expect(stitched.controls->Calls() == calls, what + ": " + Joined(stitched.controls->Calls()));
    stitched.controls->Clear();
  };
  stitched.controls->Clear();
  g_object_set(object, "show-player-tracking", TRUE, nullptr);
  after("the players' layer set alone reaches the output", {"layers 1 0 no mask record ''"});
  g_object_set(object, "show-play-tracking", TRUE, nullptr);
  after("the play's layer set alone", {"layers 1 1 no mask record ''"});
  g_object_set(object, "show-rink-mask", TRUE, nullptr);
  after("the rink's layer set alone", {"layers 1 1" + mask});
  Expect(told_of_the_rink == 1, "whoever listens for the property is told: " + std::to_string(told_of_the_rink));
  g_object_set(object, "show-play-tracking", FALSE, "player-drawing-layers", 5u, nullptr);
  after("a layer set before the player drawing in one call", {"layers 1 0" + mask});
  g_object_set(object, "player-drawing-layers", 6u, "show-play-tracking", TRUE, nullptr);
  after("a layer set after the player drawing in one call", {"layers 1 1" + mask});
  guint drawing = 0;
  g_object_get(object, "player-drawing-layers", &drawing, nullptr);
  Expect(drawing == 6, "the player drawing is kept and read back: " + std::to_string(drawing));
}

// The element that takes a channel's frame out of its batch, where whoever makes the channel names none:
// the batch demux, under the channel's name, and the pad of the channel's frame at the sink the output reads.
// A channel whose parts say that its stream can say its caps a second time (Stitched's, in a graph that
// calibrates and is kept: unit 30m) hands the later size on to its frame's pad (LaterCaps.h). Every other
// channel's demux is left as the demux is, and its frame's pad keeps the first size.
void TestTheFramesOfABatch() {
  struct One {
    PreviewChannelName channel;
    std::string name;
    std::string pad;
    bool later_caps;
  };
  for (const One& one :
       {One{kStitched, "stitched", "src_0", true},
        One{PreviewChannelName{PreviewPicture::kStitched, 3}, "stitched", "src_0", false},
        One{Camera(0), "source0", "src_0", false},
        One{Camera(1), "source1", "src_1", false}}) {
    PreviewChannelParts parts;
    parts.channel = one.channel;
    parts.pending_events = 10;
    parts.later_caps = one.later_caps;
    parts.open = [](const GstCaps*, GstElement*, PreviewPictureTaken) {
      return absl::StatusOr<std::unique_ptr<PreviewOutput>>(absl::InternalError("the test opens none here"));
    };
    GstElement* element = MakePreviewChannel(std::move(parts));
    Expect(element != nullptr, "the channel of " + one.name + " is made with the batch's own element");
    if (!element)
      continue;
    gst_object_ref_sink(element);
    GstElement* frames = gst_bin_get_by_name(GST_BIN(element), (one.name + "_gpu_preview_frames").c_str());
    GstElement* handoff = gst_bin_get_by_name(GST_BIN(element), (one.name + "_gpu_preview_handoff").c_str());
    Expect(frames && handoff, one.name + ": the element that takes the frame and the sink, under the channel's name");
    if (frames && handoff) {
      GstElementFactory* factory = gst_element_get_factory(frames);
      Expect(
          factory && std::string(GST_OBJECT_NAME(factory)) == "hstreambatchdemux",
          one.name + ": the element is the batch demux");
      GstPad* taken = gst_element_get_static_pad(handoff, "sink");
      GstPad* from = taken ? gst_pad_get_peer(taken) : nullptr;
      Expect(
          from && GST_PAD_PARENT(from) == frames && GST_PAD_NAME(from) == one.pad,
          one.name + ": the sink reads the pad of the channel's frame: " +
              (from ? std::string(GST_PAD_NAME(from)) : std::string("none")));
      // The batch's stream as a stitcher that starts without its maps says it, given to the demux itself:
      // its start, caps of one size, the mux's update-caps event for the channel's frame, caps of another.
      const guint stream = one.channel.picture == PreviewPicture::kCamera ? one.channel.camera : 0u;
      GstPad* into = gst_element_get_static_pad(frames, "sink");
      const auto caps = [&](int width, int height) {
        GstCaps* said = gst_caps_new_simple(
            "video/x-raw",
            "format",
            G_TYPE_STRING,
            "RGBA",
            "width",
            G_TYPE_INT,
            width,
            "height",
            G_TYPE_INT,
            height,
            "framerate",
            GST_TYPE_FRACTION,
            25,
            1,
            "batch-size",
            G_TYPE_UINT,
            2u,
            nullptr);
        gst_caps_set_features(said, 0, gst_caps_features_new("memory:NVMM", nullptr));
        const bool taken = gst_pad_send_event(into, gst_event_new_caps(said));
        gst_caps_unref(said);
        return taken;
      };
      const auto size = [&] {
        GstCaps* has = from ? gst_pad_get_current_caps(from) : nullptr;
        int width = 0, height = 0;
        if (has) {
          gst_structure_get_int(gst_caps_get_structure(has, 0), "width", &width);
          gst_structure_get_int(gst_caps_get_structure(has, 0), "height", &height);
          gst_caps_unref(has);
        }
        return std::to_string(width) + "x" + std::to_string(height);
      };
      const bool started = into && gst_element_set_state(element, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE &&
          gst_pad_send_event(into, gst_event_new_stream_start("a-batch"));
      GstStructure* camera = gst_structure_new_empty("video/x-raw");
      std::string id = "camera-" + std::to_string(stream);
      Expect(
          started && caps(640, 480) &&
              gst_pad_send_event(into, gst_nvevent_new_update_caps(stream, 640, 480, camera, id.data(), FALSE)),
          one.name + ": the demux takes a stream's start, its caps and the mux's update-caps event");
      gst_structure_free(camera);
      Expect(size() == "640x480", one.name + ": the frame's pad has the caps the demux made: " + size());
      Expect(started && caps(320, 96), one.name + ": the demux takes caps of another size behind them");
      Expect(
          size() == (one.later_caps ? "320x96" : "640x480"),
          one.name +
              (one.later_caps ? ": the frame's pad is handed the later size: "
                              : ": the frame's pad keeps the size the demux gave it: ") +
              size());
      gst_element_set_state(element, GST_STATE_NULL);
      if (into)
        gst_object_unref(into);
      if (from)
        gst_object_unref(from);
      if (taken)
        gst_object_unref(taken);
    }
    if (frames)
      gst_object_unref(frames);
    if (handoff)
      gst_object_unref(handoff);
    gst_object_unref(element);
  }
}

// A stand-in for a stitcher's source pad: it has said the caps the test had it say, and no others.
struct SaysSizes {
  GstPad* pad = gst_pad_new("src", GST_PAD_SRC);
  SaysSizes() {
    gst_pad_set_active(pad, TRUE);
    (void)gst_pad_store_sticky_event(pad, gst_event_new_stream_start("a-stitcher"));
  }
  ~SaysSizes() {
    gst_object_unref(pad);
  }
  bool Say(int width, int height) {
    GstCaps* caps = gst_caps_new_simple(
        "video/x-raw", "format", G_TYPE_STRING, "RGBA", "width", G_TYPE_INT, width, "height", G_TYPE_INT, height, nullptr);
    gst_caps_set_features(caps, 0, gst_caps_features_new("memory:NVMM", nullptr));
    const bool kept = gst_pad_store_sticky_event(pad, gst_event_new_caps(caps)) == GST_FLOW_OK;
    gst_caps_unref(caps);
    return kept;
  }
  std::function<bool(int*, int*)> Size() {
    return [pad = pad](int* width, int* height) { return SizeSaidAt(pad, width, height); };
  }
};

// The size a pad's caps name now, and one more field of them, as text; nothing for a pad without caps.
std::string SaidAt(GstPad* pad, const char* field = nullptr) {
  GstCaps* has = pad ? gst_pad_get_current_caps(pad) : nullptr;
  if (!has)
    return "";
  const GstStructure* fields = gst_caps_get_structure(has, 0);
  int width = 0, height = 0;
  gst_structure_get_int(fields, "width", &width);
  gst_structure_get_int(fields, "height", &height);
  std::string text = std::to_string(width) + "x" + std::to_string(height);
  int numerator = 0, denominator = 0;
  if (field && gst_structure_get_fraction(fields, field, &numerator, &denominator))
    text += " " + std::to_string(numerator) + "/" + std::to_string(denominator);
  gst_caps_unref(has);
  return text;
}

// Stitched's channel as a graph that calibrates and is kept gives it its stream (unit 30m, LaterCaps.h).
// The stitcher says the cameras' size and, once its canvas is sized, the canvas's. The caps that come to
// the channel are the play tracker's, and the play tracker says the cameras' size both times. The picture
// that follows is the canvas's. A channel that asks the stitcher (PreviewChannelParts::picture_size) keeps
// the canvas's size at its entry from the second caps on, hands its opener that size at the first picture
// and sends it on to the sink its output reads. A channel that asks nobody is the fault this was made for:
// its opener is handed the cameras' size for a picture of the canvas's. A stitcher that has said no caps
// yet answers nothing, and the caps that come stand.
//
// The channel does not count on the second caps. Where none come behind the stitcher's later size, the
// picture that opens the output asks the stitcher once more: the entry is sent its own caps at the canvas's
// size, ahead of that picture, and the opener and the sink the output reads have that size. Where the
// stitcher names the size the entry keeps, or the channel asks nobody, nothing is sent.
void TestThePicturesSizeFromTheStitcher() {
  struct One {
    std::string what;
    // Whether the channel asks the stitcher, and what the stitcher says before each of the two caps that
    // come to the channel: a size, or nothing.
    bool asks;
    bool first, second;
    // Whether the second caps come: the play tracker's first size again, with another frame rate.
    bool again;
    // The size the entry keeps at the first picture, the opener is handed and the sink is sent.
    std::string size;
  };
  for (const One& one :
       {One{"a channel that asks a stitcher which sized its canvas later", true, true, true, true, "32x18"},
        One{"a channel that asks nobody", false, true, true, true, "64x36"},
        One{"a channel that asks a stitcher which has said no caps yet", true, false, false, true, "64x36"},
        One{"a channel that asks and is sent no second caps", true, true, true, false, "32x18"},
        One{"a channel that asks nobody and is sent no second caps", false, true, true, false, "64x36"},
        One{"a channel that asks a stitcher of one size and is sent no second caps", true, true, false, false, "64x36"}}) {
    SaysSizes stitcher;
    Graph graph(kStitched, one.asks ? stitcher.Size() : nullptr);
    GstPad* entry = gst_element_get_static_pad(graph.channel, "sink");
    GstElement* handoff = gst_bin_get_by_name(GST_BIN(graph.channel), "stitched_gpu_preview_handoff");
    GstPad* read = handoff ? gst_element_get_static_pad(handoff, "sink") : nullptr;
    Expect(entry && read, one.what + ": the channel's entry and the sink its output reads");
    // How many caps events reach the sink the output reads.
    std::atomic<int> sent_on{0};
    if (read)
      gst_pad_add_probe(
          read,
          GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
          +[](GstPad*, GstPadProbeInfo* info, gpointer count) {
            if (GST_EVENT_TYPE(GST_PAD_PROBE_INFO_EVENT(info)) == GST_EVENT_CAPS)
              ++*static_cast<std::atomic<int>*>(count);
            return GST_PAD_PROBE_OK;
          },
          &sent_on,
          nullptr);
    // The cameras' size at the stitcher, and the play tracker's first caps: the test's source says them
    // when it starts.
    if (one.first)
      Expect(stitcher.Say(64, 36), one.what + ": the stitcher says the cameras' size");
    graph.Play();
    // Each wait is over before what stands then is put into words: a function's arguments have no order.
    const bool came = Until([&] { return SaidAt(entry, "framerate") == "64x36 30/1"; });
    Expect(came, one.what + ": the first caps stand at the entry as they came: " + SaidAt(entry, "framerate"));
    const bool first_sent = Until([&] { return SaidAt(read, "framerate") == "64x36 30/1"; });
    Expect(first_sent, one.what + ": and go on to the sink the output reads: " + SaidAt(read, "framerate"));
    // The canvas is sized: the stitcher says its size, and the play tracker says its first size again, or
    // says nothing.
    if (one.second)
      Expect(stitcher.Say(32, 18), one.what + ": the stitcher says its canvas's size");
    const std::string rate = one.again ? "25/1" : "30/1";
    if (one.again) {
      GstCaps* again =
          gst_caps_from_string("video/x-raw(memory:NVMM),format=RGBA,width=64,height=36,framerate=25/1");
      gst_app_src_set_caps(GST_APP_SRC(graph.source), again);
      gst_caps_unref(again);
      const bool stand = Until([&] { return SaidAt(entry, "framerate") == one.size + " 25/1"; });
      Expect(
          stand,
          one.what + ": the second caps stand at the entry at " + one.size + ", with what else they say: " +
              SaidAt(entry, "framerate"));
      const bool sent = Until([&] { return SaidAt(read, "framerate") == one.size + " 25/1"; });
      Expect(sent, one.what + ": and go on to the sink the output reads: " + SaidAt(read, "framerate"));
    } else {
      Expect(
          SaidAt(entry, "framerate") == "64x36 30/1" && sent_on == 1,
          one.what + ": nothing comes to the entry when the stitcher sizes its canvas: " + SaidAt(entry, "framerate") +
              ", caps events at the sink " + std::to_string(sent_on.load()));
    }
    Expect(graph.opened == 0, one.what + ": no output opens for caps");
    const int before = sent_on;
    // The picture, which in the graph is the canvas's.
    graph.Push();
    Expect(Until([&] { return graph.controls->pictures == 1; }), one.what + ": the first picture is taken");
    const std::string width = "width=(int)" + one.size.substr(0, one.size.find('x'));
    const std::string height = "height=(int)" + one.size.substr(one.size.find('x') + 1);
    Expect(
        graph.opened == 1 && graph.opened_caps.find(width) != std::string::npos &&
            graph.opened_caps.find(height) != std::string::npos &&
            graph.opened_caps.find("framerate=(fraction)" + rate) != std::string::npos,
        one.what + ": the opener is handed caps of " + one.size + " at " + rate + ": " + graph.opened_caps);
    Expect(
        SaidAt(entry, "framerate") == one.size + " " + rate && SaidAt(read, "framerate") == one.size + " " + rate,
        one.what + ": the entry and the sink the output reads have " + one.size + " behind the first picture: " +
            SaidAt(entry, "framerate") + ", " + SaidAt(read, "framerate"));
    // The first picture sends the entry its caps at the stitcher's size where the entry kept another, and
    // nothing where it kept that size: one more caps event at the sink, or none.
    const bool sized_at_the_picture = !one.again && one.asks && one.second;
    Expect(
        sent_on - before == (sized_at_the_picture ? 1 : 0),
        one.what + ": caps events at the sink for the first picture: " + std::to_string(sent_on - before));
    // A picture behind the first asks nothing: the stitcher may say what it likes.
    Expect(stitcher.Say(48, 28), one.what + ": the stitcher says another size behind the first picture");
    const int at_the_second = sent_on;
    graph.Push();
    Expect(Until([&] { return graph.controls->pictures == 2; }), one.what + ": the second picture is taken");
    Expect(
        graph.opened == 1 && sent_on == at_the_second && SaidAt(entry, "framerate") == one.size + " " + rate,
        one.what + ": a picture behind the first changes nothing: " + SaidAt(entry, "framerate") + ", caps events " +
            std::to_string(sent_on - at_the_second));
    if (read)
      gst_object_unref(read);
    if (handoff)
      gst_object_unref(handoff);
    if (entry)
      gst_object_unref(entry);
  }
}

// The same stream given to a channel that has the batch's own element inside, at the channel's entry and
// with events alone: what comes out at the pad of the channel's frame, which the sink reads. The channel of
// a graph that calibrates and is kept asks the stitcher and hands later caps on (LaterCaps.h): its frame's
// pad ends at the canvas's size. With the hand-on alone, which is what the channel had before it asked the
// stitcher, the two caps that come name one size and there is nothing to hand on: the frame's pad keeps the
// cameras' size. A channel of a graph that plays asks too, of a stitcher that said its canvas's size from
// the start: nothing changes.
//
// And the same channels where no second caps come behind the stitcher's later size: a picture comes in
// their place, as the first picture of a kept graph would if the play tracker's two caps were one text.
// The kept graph's channel asks the stitcher at that picture, and its frame's pad ends at the canvas's size
// all the same; the others keep the cameras'.
void TestTheFramesBehindAPlayTracker() {
  struct One {
    std::string what;
    bool asks, later_caps;
    // What the stitcher has said before each of the two caps that come to the channel: a width, or none.
    int first, second;
    std::string size;
    // Whether the second caps come. Where they do not, a picture comes in their place.
    bool again = true;
  };
  for (const One& one :
       {One{"a kept graph's channel, which asks the stitcher and hands later caps on", true, true, 640, 320, "320x96"},
        One{"a channel that hands later caps on and asks nobody", false, true, 640, 320, "640x480"},
        One{"a kept graph's channel whose stitcher has said no caps yet", true, true, 0, 0, "640x480"},
        One{"a channel of a graph that plays", true, false, 640, 640, "640x480"},
        One{"a kept graph's channel that is sent a picture and no second caps", true, true, 640, 320, "320x96", false},
        One{"a channel that hands on, asks nobody and is sent a picture and no second caps",
            false,
            true,
            640,
            320,
            "640x480",
            false},
        One{"a channel of a graph that plays, sent a picture and no second caps", true, false, 640, 640, "640x480", false}}) {
    SaysSizes stitcher;
    PreviewChannelParts parts;
    parts.channel = kStitched;
    parts.pending_events = 10;
    parts.later_caps = one.later_caps;
    if (one.asks)
      parts.picture_size = stitcher.Size();
    parts.open = [](const GstCaps*, GstElement*, PreviewPictureTaken) {
      return absl::StatusOr<std::unique_ptr<PreviewOutput>>(absl::InternalError("the test opens none here"));
    };
    GstElement* element = MakePreviewChannel(std::move(parts));
    Expect(element != nullptr, one.what + ": the channel is made with the batch's own element");
    if (!element)
      continue;
    gst_object_ref_sink(element);
    GstElement* frames = gst_bin_get_by_name(GST_BIN(element), "stitched_gpu_preview_frames");
    GstPad* frame = frames ? gst_element_get_static_pad(frames, "src_0") : nullptr;
    GstPad* entry = gst_element_get_static_pad(element, "sink");
    Expect(frame && entry, one.what + ": the channel's entry and the pad of its frame");
    const auto caps = [&](int width, int height, int rate) {
      GstCaps* said = gst_caps_new_simple(
          "video/x-raw",
          "format",
          G_TYPE_STRING,
          "RGBA",
          "width",
          G_TYPE_INT,
          width,
          "height",
          G_TYPE_INT,
          height,
          "framerate",
          GST_TYPE_FRACTION,
          rate,
          1,
          "batch-size",
          G_TYPE_UINT,
          1u,
          nullptr);
      gst_caps_set_features(said, 0, gst_caps_features_new("memory:NVMM", nullptr));
      const bool taken = gst_pad_send_event(entry, gst_event_new_caps(said));
      gst_caps_unref(said);
      return taken;
    };
    const auto says = [&](int width) { return width == 0 || stitcher.Say(width, width == 640 ? 480 : 96); };
    const bool started = frame && entry && gst_element_set_state(element, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE &&
        gst_pad_send_event(entry, gst_event_new_stream_start("a-batch"));
    GstStructure* camera = gst_structure_new_empty("video/x-raw");
    std::string id = "camera-0";
    Expect(
        started && says(one.first) && caps(640, 480, 30) &&
            gst_pad_send_event(entry, gst_nvevent_new_update_caps(0, 640, 480, camera, id.data(), FALSE)),
        one.what + ": the entry takes a stream's start, the first caps and the mux's update-caps event");
    gst_structure_free(camera);
    const bool made = Until([&] { return SaidAt(frame) == "640x480"; });
    Expect(made, one.what + ": the frame's pad has the caps the demux made: " + SaidAt(frame));
    Expect(SaidAt(entry, "framerate") == "640x480 30/1", one.what + ": the entry keeps the first caps as they came");
    GstPad* into = frames ? gst_element_get_static_pad(frames, "sink") : nullptr;
    if (one.again) {
      // The canvas is sized; the play tracker says its first size again.
      Expect(started && says(one.second) && caps(640, 480, 25), one.what + ": the entry takes the second caps");
      Expect(
          SaidAt(entry, "framerate") == (one.asks && one.second == 320 ? "320x96 25/1" : "640x480 25/1"),
          one.what + ": the entry keeps the second caps at the size the stitcher says: " + SaidAt(entry, "framerate"));
      // The demux has the second caps once its own pad keeps them: what it made of them is made by then.
      const bool reached = Until([&] { return SaidAt(into, "framerate").find(" 25/1") != std::string::npos; });
      Expect(reached, one.what + ": the second caps reach the demux: " + SaidAt(into, "framerate"));
    } else {
      // The canvas is sized, and the play tracker says nothing: the next thing at the entry is a picture.
      // The test's opener makes no output, so the picture goes no further than the entry; what the channel
      // sends its branch for it has gone before.
      Expect(started && says(one.second), one.what + ": the stitcher says its later size");
      const bool sized = one.asks && one.second == 320;
      Expect(
          entry && gst_pad_chain(entry, gst_buffer_new_allocate(nullptr, 16, nullptr)) == GST_FLOW_OK,
          one.what + ": the entry takes a picture");
      Expect(
          SaidAt(entry, "framerate") == (sized ? "320x96 30/1" : "640x480 30/1"),
          one.what + ": the entry keeps its caps at the size the stitcher says: " + SaidAt(entry, "framerate"));
      // What the entry sent on reaches the demux behind the queue between them.
      const bool reached = Until([&] { return SaidAt(into) == (sized ? "320x96" : "640x480"); });
      Expect(reached, one.what + ": the demux has the entry's caps: " + SaidAt(into));
      const bool handed = Until([&] { return SaidAt(frame) == one.size; });
      Expect(handed, one.what + ": the frame's pad comes to " + one.size + ": " + SaidAt(frame));
    }
    Expect(SaidAt(frame) == one.size, one.what + ": the frame's pad is at " + one.size + ": " + SaidAt(frame));
    gst_element_set_state(element, GST_STATE_NULL);
    if (into)
      gst_object_unref(into);
    if (entry)
      gst_object_unref(entry);
    if (frame)
      gst_object_unref(frame);
    if (frames)
      gst_object_unref(frames);
    gst_object_unref(element);
  }
}

// What is asked of an element that is no channel is nothing, and so is an output that is none.
void TestWhatIsNoChannel() {
  Records records;
  Lent stitched(kStitched, &records);
  LendPreviewOutput(stitched.element, nullptr);
  const auto none = CapturePreviewChannel(stitched.element, 100);
  Expect(absl::IsNotFound(none.status()), "a channel that is lent no output has none: " + none.status().ToString());
  GstElement* other = GST_ELEMENT(gst_object_ref_sink(gst_bin_new(nullptr)));
  StandIn output(std::make_shared<Controls>());
  LendPreviewOutput(other, &output);
  TakeBackPreviewOutput(other, &output, true);
  ShowPreviewChannelFromTheStart(other, 1);
  Expect(!LookAtPreviewChannel(other), "an element that is no channel owes no answer");
  const auto captured = CapturePreviewChannel(other, 100);
  Expect(
      absl::IsInvalidArgument(captured.status()) &&
          captured.status().message() == "A presented picture was asked of an element that is no preview channel",
      "nor has it a picture: " + captured.status().ToString());
  const absl::Status muted = MutePreviewChannel(other, true);
  Expect(
      absl::IsInvalidArgument(muted) && muted.message() == "A mute was asked of an element that is no preview channel",
      "nor a sound to mute: " + muted.ToString());
  const auto window = SetPreviewChannelWindow(other, 7);
  Expect(
      absl::IsInvalidArgument(window.status()) &&
          window.status().message() == "A window was given to an element that is no preview channel",
      "nor does it take a window: " + window.status().ToString());
  Expect(HoldPreviewChannelPicture(other, 1) == GST_CLOCK_TIME_NONE, "nor does it hold one");
  gst_object_unref(other);
}

// The element that hands the application a window's picture has no sample for a picture that lacks its
// bytes, its width or its height, each by itself.
void TestAPictureThatLacksOneThing() {
  Records records;
  Lent program(kProgram, &records);
  ShowPreviewChannelFromTheStart(program.element, 4);
  program.Open();
  hm::program::PreviewFrameCapture picture;
  picture.rgba = {1, 2, 3, 4, 5, 6, 7, 8};
  picture.width = 2;
  picture.height = 1;
  picture.time = 5;
  picture.current = true;
  GstElement* handed = NewPreviewChannelPicture(program.element);
  Expect(handed != nullptr, "a channel's picture as an element");
  if (!handed)
    return;
  const auto sample_of = [&](const hm::program::PreviewFrameCapture& capture) {
    program.controls->capture = capture;
    GstSample* sample = nullptr;
    g_object_get(handed, "last-sample", &sample, nullptr);
    const bool has = sample != nullptr;
    if (sample)
      gst_sample_unref(sample);
    return has;
  };
  Expect(sample_of(picture), "a whole picture has a sample");
  hm::program::PreviewFrameCapture lacking = picture;
  lacking.rgba.clear();
  Expect(!sample_of(lacking), "a picture without its bytes has none");
  lacking = picture;
  lacking.width = 0;
  Expect(!sample_of(lacking), "nor one without its width");
  lacking = picture;
  lacking.height = 0;
  Expect(!sample_of(lacking), "nor one without its height");
  gst_object_unref(handed);
}

// The stream's end across a wait of the pipeline (unit 26c). A pipeline on its way to PAUSED forgets every
// end it was given, and a sink at its end says it again when the pipeline plays (GstBin and GstBaseSink, the
// same in GStreamer 1.24 and 1.28). The channel hands that end on as it handed the first, so the pipeline's
// end comes again; the output, which the first end lets finish when the element goes down, is finished once.
void TestTheEndSaidAgainAfterAWait() {
  Graph graph;
  graph.Play();
  graph.Push();
  Expect(Until([&] { return graph.controls->pictures == 1; }), "the output stands and has a picture");
  graph.End();
  Expect(graph.Message(GST_MESSAGE_EOS) == "eos", "the stream's end reaches the pipeline");
  Expect(
      gst_element_set_state(graph.pipeline, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE &&
          gst_element_get_state(graph.pipeline, nullptr, nullptr, 10 * GST_SECOND) == GST_STATE_CHANGE_SUCCESS,
      "behind its end the pipeline is asked to wait, and waits");
  Expect(graph.Message(GST_MESSAGE_EOS, 300).empty(), "a pipeline that waits says no end");
  Expect(
      gst_element_set_state(graph.pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE &&
          gst_element_get_state(graph.pipeline, nullptr, nullptr, 10 * GST_SECOND) == GST_STATE_CHANGE_SUCCESS,
      "and plays again");
  Expect(
      graph.Message(GST_MESSAGE_EOS) == "eos",
      "the end the channel's sink says again reaches the pipeline again: the channel drops none");
  const auto finishes = [&] {
    const auto calls = graph.controls->Calls();
    return std::count(calls.begin(), calls.end(), std::string("finish"));
  };
  Expect(finishes() == 0, "the output is not finished by an end said again: " + Joined(graph.controls->Calls()));
  gst_element_set_state(graph.pipeline, GST_STATE_NULL);
  Expect(finishes() == 1, "going down, the output is let finish, once: " + Joined(graph.controls->Calls()));
}

// A pause of the process that meets an output behind its stream's end (unit 28b). An output that has read
// its end draws what it holds on its own thread, each picture against a deadline of its own, and answers a
// pause that it has nothing to pause. A process stopped through that would run the deadline out: the pause
// waits until the output has drawn all it was given, as the sinks' bin waits for an output that is being
// finished. Going down afterwards, the output is not asked to finish a second time.
void TestAPauseBehindTheEnd() {
  Graph graph;
  std::mutex gate;
  std::condition_variable turned;
  bool at_the_end = false, drawn = false;
  {
    std::lock_guard<std::mutex> lock(graph.controls->mutex);
    graph.controls->when_at_end = [&] {
      std::unique_lock<std::mutex> held(gate);
      at_the_end = true;
      turned.notify_all();
      turned.wait(held, [&] { return drawn; });
    };
  }
  graph.Play();
  graph.Push(2);
  Expect(Until([&] { return graph.controls->pictures == 2; }), "two pictures are taken");
  graph.End();
  Expect(graph.Message(GST_MESSAGE_EOS) == "eos", "the stream's end reaches the pipeline");
  {
    std::unique_lock<std::mutex> held(gate);
    turned.wait(held, [&] { return at_the_end; });
  }
  // As an output that has read its end answers a pause: it has nothing to pause.
  graph.controls->paused = false;
  graph.controls->Clear();
  std::atomic<bool> answered{false};
  absl::StatusOr<bool> paused = false;
  std::thread pauser([&] {
    paused = PausePreviewChannel(graph.channel, true);
    answered = true;
  });
  g_usleep(300 * G_TIME_SPAN_MILLISECOND);
  Expect(!answered, "a pause of the process waits for an output that draws what it holds behind its end");
  {
    std::lock_guard<std::mutex> held(gate);
    drawn = true;
  }
  turned.notify_all();
  pauser.join();
  Expect(paused.ok() && *paused, "and is made once the output has drawn all it was given");
  Expect(
      graph.controls->Calls() == (std::vector<std::string>{"paused 1", "finish"}),
      "the output was asked to pause, and then let finish: " + Joined(graph.controls->Calls()));
  const auto resumed = PausePreviewChannel(graph.channel, false);
  Expect(resumed.ok() && *resumed, "the resume");
  Expect(
      graph.controls->Calls() == (std::vector<std::string>{"paused 1", "finish"}),
      "an output that had nothing to pause is not resumed: " + Joined(graph.controls->Calls()));
  // A second pause finds an output that has finished: it is asked to pause, and is not let finish again.
  const auto second = PausePreviewChannel(graph.channel, true);
  Expect(
      second.ok() && *second && graph.controls->Calls() == (std::vector<std::string>{"paused 1", "finish", "paused 1"}),
      "a second pause does not let a finished output finish again: " + Joined(graph.controls->Calls()));
  (void)PausePreviewChannel(graph.channel, false);
  graph.controls->drawn = PreviewDraws{2, 0, 2};
  gst_element_set_state(graph.pipeline, GST_STATE_NULL);
  Expect(
      graph.controls->Calls() == (std::vector<std::string>{"paused 1", "finish", "paused 1"}),
      "going down, an output a pause let finish is not asked again, and is not given up: " +
          Joined(graph.controls->Calls()));
  const auto kept = PreviewChannelDrawn(graph.channel);
  Expect(kept && kept->pictures == 2, "what it drew is kept");

  // An output that has nothing to pause and no end behind it is not waited for: the pause is made at once.
  // Asked on a thread of the test's: a pause that waited here would wait for an end that is not coming, and
  // the test says so and lets the stream end.
  Graph playing;
  playing.Play();
  playing.Push();
  Expect(Until([&] { return playing.controls->pictures == 1; }), "an output stands and has a picture");
  playing.controls->paused = false;
  playing.controls->Clear();
  std::atomic<bool> made{false};
  absl::StatusOr<bool> at_once = false;
  std::thread asking([&] {
    at_once = PausePreviewChannel(playing.channel, true);
    made = true;
  });
  const bool returned = Until([&] { return made.load(); }, 3000);
  Expect(returned, "a pause does not wait for an output that has nothing to pause and no end behind it");
  if (!returned)
    playing.End();
  asking.join();
  Expect(
      at_once.ok() && *at_once && playing.controls->Calls() == std::vector<std::string>{"paused 1"},
      "and such an output is not asked to finish: " + Joined(playing.controls->Calls()));
}

// What a channel keeps of an output that is let finish is what the output says once it has finished: its
// last pictures are drawn while it finishes, and a selection that waited for one of them is answered by the
// look that follows.
void TestTheEndKeptOnceTheOutputHasFinished() {
  Graph graph;
  RouteOwner owner;
  owner.initialize_selection("stitched", 1);
  owner.register_route("stitched", PreviewChannelRoute(graph.channel));
  ShowPreviewChannelFromTheStart(graph.channel, 1);
  owner.reconcile_selection();
  graph.Play();
  Expect(owner.select_current("stitched", 2, {}).reason == "GPU preview branch re-armed", "the channel is armed");
  graph.Push(3);
  Expect(Until([&] { return graph.controls->pictures == 3; }), "three pictures are taken");
  graph.End();
  Expect(graph.Message(GST_MESSAGE_EOS) == "eos", "the stream's end reaches the pipeline");
  {
    // The window has drawn one picture, and none of the selection, until the output finishes: the last two
    // are drawn while it does.
    std::lock_guard<std::mutex> lock(graph.controls->mutex);
    graph.controls->drawn = PreviewDraws{1, 0, 1};
    graph.controls->ready = false;
    graph.controls->when_finished = [&] {
      std::lock_guard<std::mutex> held(graph.controls->mutex);
      graph.controls->drawn = PreviewDraws{3, 0, 3};
      graph.controls->ready = true;
    };
  }
  gst_element_set_state(graph.pipeline, GST_STATE_NULL);
  const auto drawn = PreviewChannelDrawn(graph.channel);
  Expect(
      drawn && drawn->pictures == 3,
      "what the window drew is kept once the output has finished: " +
          (drawn ? std::to_string(drawn->pictures) : std::string("nothing")));
  Expect(
      graph.records.Take() == std::vector<std::string>{Ready("stitched", 2, "1192x670")},
      "and the selection that waited for a last picture is answered by what the finished output says");
  owner.forget_routes();
}

} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  for (const char* domain : {"GStreamer", "GLib-GObject", "GLib"})
    g_log_set_handler(domain, G_LOG_LEVEL_CRITICAL, CountRefused, nullptr);
  // GObject says a property's number that a class does not take as a warning: none is expected either.
  g_log_set_handler(
      "GLib-GObject", static_cast<GLogLevelFlags>(G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING), CountRefused, nullptr);
  // What is said under no domain is the sides' own, a property's number its class does not take among it,
  // and the launcher's sink's: none is expected.
  g_log_set_handler(
      nullptr, static_cast<GLogLevelFlags>(G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING), CountRefused, nullptr);
  TestTheClass();
  TestTheRoutes();
  TestTheLayers();
  TestTheCaptureAndTheRest();
  TestASeek();
  TestTheWatch();
  TestAWholeChannel();
  TestGoingDownWithoutAnEnd();
  TestGoingDownWithItsEndOnTheWay();
  TestAFlushAfterTheEnd();
  TestAnEndAcrossASeek();
  TestASeekBeforeTheFirstPicture();
  TestBeforeAnOutputIsOpen();
  TestGoingDownBeforeAPicture();
  TestAnOutputThatCannotBeOpened(false);
  TestAnOutputThatCannotBeOpened(true);
  TestAFailedChannelGoingDownWithoutAnEnd();
  TestAFailedChannelThroughAWake();
  TestAPausedProcess();
  TestAPausedPipeline();
  TestARecordWithoutSay();
  TestWhatIsKeptOneAtATime();
  TestANewerRequestDuringALook();
  TestGoingDownDuringAnOpening();
  TestAnEndOfAnotherChild();
  TestBeforeTheFirstPicture();
  TestPropertiesOneAtATime();
  TestTheFramesOfABatch();
  TestThePicturesSizeFromTheStitcher();
  TestTheFramesBehindAPlayTracker();
  TestWhatIsNoChannel();
  TestAPictureThatLacksOneThing();
  TestAnOutputThatCannotSayWhatItDrew();
  TestALentOutputTakenBackAfterItsElementWentDown();
  TestALookAfterTheElementWentDown();
  TestTheStitchedMonitorsChannel();
  TestAnOpeningThatFailsBesideABranch();
  TestABranchThatFailsBehindAnOpenOutput();
  TestWhatTheEntryAnswers();
  TestWhichErrorSaysWhy();
  TestABranchThatFailsBeforeAnOutputOpens();
  TestAFailureBehindAFlushThatTookTheEndBack();
  TestAnErrorFromTheOutputsThreadDuringACall();
  TestACaptureThatWaitsWhenItsBranchFails();
  TestAFailedBranchTakenDownWithNoLook();
  TestAChildsErrorOnTheWayDown();
  TestAnErrorInProgramsBranch();
  TestTheEndSaidAgainAfterAWait();
  TestAPauseBehindTheEnd();
  TestTheEndKeptOnceTheOutputHasFinished();
  Expect(refused == 0, "no call of GLib's or GStreamer's was refused: " + std::to_string(refused.load()));
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
