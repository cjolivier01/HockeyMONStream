// Program's preview as an output of the sinks' bin (PreviewBranch.h), with a stand-in for the output and
// Program's own channel in front of it: that the output is lent to the channel while the branch stands and
// taken back when it goes, what the channel keeps of it then, that its end is the output's and a pause goes
// through the channel, and that each picture is said to the channel and to the bin; and a seek (unit 29):
// its beginning goes through the channel, and the first picture of the place it came to gives the output
// that place's first pair. No device is needed.
// docs/gpu-backend-one-application-plan.md, units 28 and 29.
#include <gst/gst.h>

#include <cstdlib>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/apps/apps-common/PreviewRouteOwner.h"
#include "src/apps/hstream-cli/amd_sides/PreviewBranch.h"
#include "src/apps/hstream-cli/amd_sides/PreviewTestOutput.h"

namespace {
using hm::application::amd::ArchiveOutput;
using hm::application::amd::LookAtPreviewChannel;
using hm::application::amd::MutePreviewChannel;
using hm::application::amd::NewProgramPreviewChannel;
using hm::application::amd::PreviewChannelDrawn;
using hm::application::amd::PreviewChannelParts;
using hm::application::amd::PreviewChannelRoute;
using hm::application::amd::PreviewDraws;
using hm::application::amd::PreviewPicture;
using hm::application::amd::PreviewPictureTaken;
using hm::application::amd::ProgramPreviewBranch;
using hm::application::amd::TakenByBoth;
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

std::string Joined(const std::vector<std::string>& lines) {
  std::string text;
  for (const std::string& line : lines)
    text += "[" + line + "]";
  return text;
}

// Program's channel, as the launch's preview makes it for the render sink's branch, and what it says.
struct Channel {
  std::vector<std::string> records;
  GstElement* element = nullptr;
  Channel() {
    PreviewChannelParts parts;
    parts.channel = {PreviewPicture::kProgram, 0};
    parts.say = [this](const std::string& record) { records.push_back(record); };
    element = GST_ELEMENT(gst_object_ref_sink(NewProgramPreviewChannel("sink_sub_bin1", std::move(parts))));
  }
  ~Channel() {
    gst_object_unref(element);
  }
  int References() const {
    return GST_OBJECT_REFCOUNT_VALUE(element);
  }
};

const char kReady[] =
    "HSTREAM_PREVIEW channel=program status=ready generation=2 message=First GPU frame presented "
    "resolution=1192x670\n";

void TestTheBranch() {
  {
    Channel channel;
    auto controls = std::make_shared<Controls>();
    Expect(
        !ProgramPreviewBranch(nullptr, std::make_unique<StandIn>(controls)), "no branch without a channel to lend to");
    Expect(controls->destroyed, "and the output that was handed over has gone");
    Expect(!ProgramPreviewBranch(channel.element, nullptr), "nor without an output");
    Expect(channel.References() == 1, "and the channel is not kept");
  }
  for (const bool whole : {true, false}) {
    // What the channel was asked for before the output stood: it is shown under request 2, which the
    // application armed, and its sound is muted.
    Channel channel;
    RouteOwner owner;
    owner.initialize_selection("program", 1);
    owner.register_route("program", PreviewChannelRoute(channel.element));
    owner.reconcile_selection();
    Expect(owner.select_current("program", 2, {}).reason == "GPU preview branch re-armed", "the channel is armed");
    Expect(MutePreviewChannel(channel.element, true).ok(), "and muted before its output stands");
    const int before = channel.References();

    auto controls = std::make_shared<Controls>();
    controls->whole = whole ? absl::OkStatus() : absl::UnavailableError("its window was closed");
    std::unique_ptr<ArchiveOutput> branch = ProgramPreviewBranch(channel.element, std::make_unique<StandIn>(controls));
    Expect(branch != nullptr, "a branch of an output and its channel");
    if (!branch)
      continue;
    Expect(channel.References() == before + 1, "the branch keeps its channel");
    Expect(
        controls->Calls() == (std::vector<std::string>{"visible 1 0", "muted 1"}),
        "the output is lent to the channel, which gives it what it was asked for: " + Joined(controls->Calls()));
    Expect(!branch->Element(), "the branch brings no element: the sinks' bin made its own");
    controls->Clear();
    // A pause of the process goes to the output through its channel, and is the output's answer.
    absl::StatusOr<bool> paused = branch->SetPaused(true);
    Expect(paused.ok() && *paused, "the output is paused");
    paused = branch->SetPaused(false);
    Expect(paused.ok() && *paused, "and goes on");
    controls->paused = false;
    paused = branch->SetPaused(true);
    Expect(paused.ok() && !*paused, "an output with nothing to pause says so");
    (void)branch->SetPaused(false);
    controls->paused = absl::InternalError("the device");
    paused = branch->SetPaused(true);
    Expect(!paused.ok() && paused.status().message() == "the device", "one that cannot be paused: its status");
    (void)branch->SetPaused(false);
    Expect(
        controls->Calls() == (std::vector<std::string>{"paused 1", "paused 0", "paused 1", "paused 1"}),
        "each asked of the output once: " + Joined(controls->Calls()));
    controls->Clear();
    // A mute meanwhile reaches the output through the channel.
    Expect(MutePreviewChannel(channel.element, false).ok(), "a mute while the output stands");
    Expect(controls->Calls() == std::vector<std::string>{"muted 0"}, "reaches it: " + Joined(controls->Calls()));
    controls->Clear();
    // The end: the output's own. What its window had drawn is kept by the channel when the branch goes,
    // and a selection that waited for one of its last pictures is answered where it ended in order.
    const absl::Status ended = branch->Finish();
    Expect(
        whole ? ended.ok() : absl::IsUnavailable(ended) && ended.message() == "its window was closed",
        "the branch's end is the output's: " + ended.ToString());
    Expect(controls->Calls() == std::vector<std::string>{"finish"}, "asked once: " + Joined(controls->Calls()));
    Expect(channel.records.empty(), "nothing is said while the branch stands: " + Joined(channel.records));
    controls->drawn = PreviewDraws{7, 1, 6};
    controls->ready = true;
    branch.reset();
    Expect(controls->destroyed, "the output goes with the branch");
    Expect(channel.References() == before, "and the channel is let go of");
    const auto drawn = PreviewChannelDrawn(channel.element);
    Expect(
        drawn && drawn->pictures == 7 && drawn->cleared == 1 && drawn->different == 6,
        "what its window had drawn stays with the channel");
    Expect(
        channel.records == (whole ? std::vector<std::string>{kReady} : std::vector<std::string>{}),
        std::string(
            whole ? "an output that ended in order answers the selection that waited"
                  : "one that did not answers nothing") +
            ": " + Joined(channel.records));
    // No output stands behind the channel any more.
    controls->Clear();
    Expect(MutePreviewChannel(channel.element, true).ok(), "a mute after the branch has gone");
    Expect(controls->Calls().empty(), "reaches no output: " + Joined(controls->Calls()));
    owner.forget_routes();
  }
  {
    // A branch that is given up: the output is cancelled, and nothing is answered for it.
    Channel channel;
    auto controls = std::make_shared<Controls>();
    std::unique_ptr<ArchiveOutput> branch = ProgramPreviewBranch(channel.element, std::make_unique<StandIn>(controls));
    controls->Clear();
    branch->Cancel();
    Expect(controls->Calls() == std::vector<std::string>{"cancel"}, "a branch given up gives its output up");
    branch.reset();
    Expect(controls->destroyed && channel.records.empty(), "and says nothing going");
  }
}

// A seek at the branch: the bin's word that a seek begins goes to the channel, which begins it for the
// output and for its own count of the output's timeline; and at the first picture of the place the seek
// came to, the output is given that place's first pair's time.
void TestASeek() {
  Channel channel;
  RouteOwner owner;
  owner.initialize_selection("program", 1);
  owner.register_route("program", PreviewChannelRoute(channel.element));
  owner.reconcile_selection();
  Expect(owner.select_current("program", 2, {}).reason == "GPU preview branch re-armed", "the channel is armed");
  auto controls = std::make_shared<Controls>();
  std::optional<GstClockTime> first_pair;
  int asked = 0;
  std::unique_ptr<ArchiveOutput> branch =
      ProgramPreviewBranch(channel.element, std::make_unique<StandIn>(controls), [&] {
        ++asked;
        return first_pair;
      });
  const PreviewPictureTaken both = TakenByBoth(channel.element, {});
  both(0, 1000);
  both(1, 1100);
  controls->ready = true;
  Expect(!LookAtPreviewChannel(channel.element), "the armed channel answers");
  Expect(channel.records == std::vector<std::string>{kReady}, "ready: " + Joined(channel.records));
  channel.records.clear();
  controls->Clear();

  // The beginning: the output's, under the seek's number, and the channel's with it.
  controls->ready = false;
  Expect(branch->BeginSeek(77).ok(), "the branch begins a seek");
  Expect(
      controls->Calls() == std::vector<std::string>{"seek 77"}, "the output begins it: " + Joined(controls->Calls()));
  Expect(
      LookAtPreviewChannel(channel.element) && channel.records.empty(),
      "and the channel owes its answer again: the seek went through it");
  controls->ready = true;
  Expect(!LookAtPreviewChannel(channel.element), "the new place is drawn");
  Expect(channel.records == std::vector<std::string>{kReady}, "ready again: " + Joined(channel.records));
  channel.records.clear();
  controls->Clear();
  controls->seek = absl::DeadlineExceededError("the device");
  const absl::Status stuck = branch->BeginSeek(78);
  Expect(!stuck.ok() && stuck.message() == "the device", "an output that cannot begin a seek: its status");
  controls->seek = absl::OkStatus();
  controls->Clear();

  // The first picture of the new place: the first pair's time there, asked for then and not before.
  Expect(asked == 0, "the first pair is not asked for before a first picture");
  const absl::Status unknown = branch->AtFirstPicture();
  Expect(
      absl::IsFailedPrecondition(unknown) &&
          unknown.message() == "the first pair there is not known at its first picture",
      "a first picture whose first pair is not known: " + unknown.ToString());
  Expect(controls->Calls().empty(), "gives the output nothing: " + Joined(controls->Calls()));
  first_pair = 62010904171;
  Expect(branch->AtFirstPicture().ok(), "a first picture whose first pair is known");
  Expect(
      controls->Calls() == std::vector<std::string>{"first pair 62010904171"},
      "gives the output that pair's time: " + Joined(controls->Calls()));
  Expect(asked == 2, "asked once a first picture");
  controls->first_pair = absl::InvalidArgumentError("Invalid Program audio source offset");
  const absl::Status refused = branch->AtFirstPicture();
  Expect(
      !refused.ok() && refused.message() == "Invalid Program audio source offset",
      "an output that refuses the pair: its status");
  controls->first_pair = absl::OkStatus();
  branch.reset();

  // A branch that is given no first pair has no place to tell its output.
  auto plain = std::make_shared<Controls>();
  branch = ProgramPreviewBranch(channel.element, std::make_unique<StandIn>(plain));
  plain->Clear();
  Expect(branch->AtFirstPicture().ok() && plain->Calls().empty(), "a branch without a first pair tells nothing");
  branch.reset();
  owner.forget_routes();
}

// What an output of the branch is opened with for its pictures: the channel first, then the bin.
void TestThePictures() {
  Channel channel;
  RouteOwner owner;
  owner.initialize_selection("none", 1);
  owner.register_route("program", PreviewChannelRoute(channel.element));
  owner.reconcile_selection();
  auto controls = std::make_shared<Controls>();
  std::unique_ptr<ArchiveOutput> branch = ProgramPreviewBranch(channel.element, std::make_unique<StandIn>(controls));
  std::vector<std::pair<uint64_t, GstClockTime>> bin;
  const PreviewPictureTaken both = TakenByBoth(
      channel.element, [&](uint64_t sequence, GstClockTime timestamp) { bin.emplace_back(sequence, timestamp); });
  both(0, 1000);
  both(1, 1100);
  both(2, 1200);
  Expect(
      bin == (std::vector<std::pair<uint64_t, GstClockTime>>{{0, 1000}, {1, 1100}, {2, 1200}}),
      "each picture is said to the bin, as it was said");
  // The channel kept them: a selection counts from the picture after the last it took.
  controls->Clear();
  Expect(owner.select_current("program", 2, {}).reason == "GPU preview branch activated", "the channel is selected");
  Expect(
      controls->Calls() == std::vector<std::string>{"visible 1 201"},
      "the channel counts a selection from the pictures said to it: " + Joined(controls->Calls()));
  // Without a channel the bin is told all the same; without a bin the channel is.
  bin.clear();
  TakenByBoth(nullptr, [&](uint64_t sequence, GstClockTime timestamp) { bin.emplace_back(sequence, timestamp); })(4, 9);
  Expect(bin == (std::vector<std::pair<uint64_t, GstClockTime>>{{4, 9}}), "no channel: the bin is told");
  TakenByBoth(channel.element, {})(3, 1300);
  controls->Clear();
  Expect(owner.select_current("none", 3, {}).status == RouteOwner::Status::kDeactivated, "the channel is left");
  Expect(owner.select_current("program", 4, {}).reason == "GPU preview branch activated", "and selected again");
  Expect(
      !controls->Calls().empty() && controls->Calls().back() == "visible 1 301",
      "no bin: the channel is told: " + Joined(controls->Calls()));
  TakenByBoth(nullptr, {})(0, 0);
  branch.reset();
  owner.forget_routes();
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  TestTheBranch();
  TestASeek();
  TestThePictures();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
