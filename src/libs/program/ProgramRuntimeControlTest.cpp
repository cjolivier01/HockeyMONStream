#include "hstream/src/libs/program/ProgramRuntimeControl.h"

#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace {
void Check(bool value, const std::string& message) {
  if (!value)
    throw std::runtime_error(message);
}
struct Fixture {
  int writer{-1};
  std::atomic<bool> cancelled{false};
  bool paused{false}, muted{false}, fail_pause{false}, refuse_seek{false};
  bool stopped{false};
  size_t pause_calls{0};
  uint64_t reset_generation{0}, seek_generation{0};
  int64_t seek_position{0};
  bool seek_relative{false};
  std::string preview_channel;
  uint64_t preview_generation{0};
  hm::pipeline_internal::PreviewOverlayCommand overlays;
  // What the three optional callbacks were given, where the fixture has them.
  std::vector<std::pair<std::string, bool>> property_lines;
  std::vector<uint32_t> drawings;
  std::vector<std::string> inspections;
  // The channel and the path of each capture the fixture was asked for.
  std::vector<std::pair<std::string, std::string>> captures;
  bool fail_capture{false};
  bool draws{true}, fail_drawing{false};
  std::mutex mutex;
  std::condition_variable wake;
  std::vector<std::string> messages;
  std::unique_ptr<hm::program::ProgramRuntimeControl> control;
  std::future<absl::Status> pending;
  // With `optional`, the fixture has the callbacks a runner may leave out.
  explicit Fixture(bool optional = false) {
    int pipefd[2];
    Check(pipe(pipefd) == 0, "pipe");
    writer = pipefd[1];
    hm::program::ProgramRuntimeControl::Callbacks callbacks{
        [this](bool value) {
          std::lock_guard<std::mutex> lock(mutex);
          if (fail_pause)
            return absl::UnavailableError("test output refused pause");
          paused = value;
          ++pause_calls;
          return absl::OkStatus();
        },
        [this](bool value) -> absl::StatusOr<size_t> {
          muted = value;
          return 1;
        },
        [this](const std::string& value) {
          {
            std::lock_guard<std::mutex> lock(mutex);
            messages.push_back(value);
          }
          wake.notify_all();
        },
        [this] { return cancelled.load(); },
        [this](uint64_t generation) {
          reset_generation = generation;
          return absl::OkStatus();
        },
        [this](int64_t position, bool relative, uint64_t generation) -> absl::StatusOr<bool> {
          if (refuse_seek)
            return false;
          seek_position = position;
          seek_relative = relative;
          seek_generation = generation;
          return true;
        },
        [this](const std::string& channel, uint64_t generation) {
          preview_channel = channel;
          preview_generation = generation;
          return absl::OkStatus();
        },
        [this](const hm::pipeline_internal::PreviewOverlayCommand& command) {
          overlays = command;
          return absl::OkStatus();
        },
        [this] { stopped = true; }};
    if (optional) {
      callbacks.properties = [this](const std::string& text, bool several) {
        property_lines.emplace_back(text, several);
        return absl::OkStatus();
      };
      callbacks.player_drawing = [this](uint32_t layers) -> absl::StatusOr<bool> {
        if (fail_drawing)
          return absl::InternalError("test drawing failed");
        if (draws)
          drawings.push_back(layers);
        return draws;
      };
      callbacks.inspect = [this](const std::string& line) {
        inspections.push_back(line);
        return absl::OkStatus();
      };
      callbacks.capture = [this](const std::string& channel, const std::string& path) {
        if (fail_capture)
          return absl::UnavailableError("test preview failed");
        captures.emplace_back(channel, path);
        return absl::OkStatus();
      };
    }
    auto created = hm::program::ProgramRuntimeControl::Create(pipefd[0], 64, 5000000, std::move(callbacks));
    close(pipefd[0]);
    Check(created.ok(), created.status().ToString());
    control = std::move(*created);
  }
  ~Fixture() {
    cancelled = true;
    if (pending.valid())
      pending.wait();
    if (writer >= 0)
      close(writer);
  }
  void Send(const std::string& bytes) {
    Check(write(writer, bytes.data(), bytes.size()) == ssize_t(bytes.size()), "write command");
  }
  void Start() {
    pending = std::async(std::launch::async, [this] { return control->Service(); });
  }
  void WaitMessage(const std::string& text) {
    std::unique_lock<std::mutex> lock(mutex);
    Check(
        wake.wait_for(
            lock,
            std::chrono::seconds(2),
            [&] {
              for (const auto& message : messages)
                if (message.find(text) != std::string::npos)
                  return true;
              return false;
            }),
        "missing acknowledgment: " + text);
  }
  absl::Status Complete() {
    Check(pending.wait_for(std::chrono::seconds(2)) == std::future_status::ready, "control did not unblock");
    return pending.get();
  }
};
} // namespace
int main() {
  try {
    {
      Fixture fixture;
      fixture.Send("@process-pa");
      Check(fixture.control->Service().ok() && fixture.pause_calls == 0, "partial command executed");
      std::atomic<unsigned> captures{0};
      std::atomic<unsigned> resumes{0};
      fixture.control->SetBeforeResume([&](uint64_t generation) {
        std::lock_guard lock(fixture.mutex);
        Check(fixture.paused && generation == 7, "layout update missed the media pause barrier");
        ++resumes;
      });
      fixture.control->SetPauseCapture([&](uint64_t generation) {
        std::lock_guard lock(fixture.mutex);
        Check(fixture.paused && generation == 7, "capture missed the media pause barrier");
        ++captures;
      });
      fixture.Send("use 7\n");
      fixture.Start();
      fixture.WaitMessage("status=prepared generation=7");
      Check(captures == 1, "prepared arrived before capture");
      fixture.Send("@seek 100 1\n");
      fixture.WaitMessage("reason=playback-paused");
      fixture.Send("@process-resume 6\n");
      fixture.WaitMessage("stale process pause/resume generation=6");
      {
        std::lock_guard<std::mutex> lock(fixture.mutex);
        Check(fixture.paused && fixture.pause_calls == 1 && resumes == 0, "stale resume changed state");
      }
      fixture.Send("@process-resume 7\n");
      Check(fixture.Complete().ok() && !fixture.paused && fixture.pause_calls == 2, "resume failed");
      fixture.WaitMessage("status=resumed generation=7");
      Check(captures == 1, "resume captured a new frame");
      Check(resumes == 1, "resume did not check for a layout update exactly once");
      fixture.Send("@set-render-audio-muted 1\n");
      Check(fixture.control->Service().ok() && fixture.muted, "mute failed");
      fixture.WaitMessage("HSTREAM_RENDER_AUDIO muted=1 branches=1");
      fixture.Send("@set-preview-active program 9\n");
      Check(
          fixture.control->Service().ok() && fixture.preview_channel == "program" && fixture.preview_generation == 9,
          "preview activation fields lost");
      for (const auto* command :
           {"@set-preview-active none 0\n", "@set-preview-active none -1\n", "@set-preview-active none 10 extra\n"}) {
        fixture.Send(command);
        Check(
            fixture.control->Service().ok() && fixture.preview_channel == "program" && fixture.preview_generation == 9,
            "malformed preview activation executed");
      }
      fixture.Send("@reset-progress-rate 3\n@seek 123456789 2\n");
      Check(
          fixture.control->Service().ok() && fixture.reset_generation == 3 && fixture.seek_position == 123456789 &&
              fixture.seek_generation == 2,
          "seek/reset fields lost");
      fixture.Send("@set-preview-overlays 9 1 0 1\n");
      Check(
          fixture.control->Service().ok() && fixture.overlays.generation == 9 && fixture.overlays.selection.players &&
              !fixture.overlays.selection.play && fixture.overlays.selection.rink,
          "overlay command fields lost");
      for (const auto* command :
           {"@set-preview-overlays 0 0 0 0\n",
            "@set-preview-overlays 10 2 0 0\n",
            "@set-preview-overlays 10 0 0\n",
            "@set-preview-overlays 10 0 0 0 extra\n"}) {
        fixture.Send(command);
        Check(
            fixture.control->Service().ok() && fixture.overlays.generation == 9, "malformed overlay command executed");
      }
      fixture.Send("@seek 999 1\n@seek 123 2 extra\n@seek -1 3\n");
      Check(
          fixture.control->Service().ok() && fixture.seek_position == 123456789 && fixture.seek_generation == 2,
          "stale/malformed seek executed");
      fixture.Send("@seek-relative -9223372036854775808 3\n");
      Check(
          fixture.control->Service().ok() && fixture.seek_relative && fixture.seek_position == INT64_MIN &&
              fixture.seek_generation == 3,
          "signed jump lost or overflowed");
      fixture.Send("@seek-relative 0 4\n");
      Check(fixture.control->Service().ok() && fixture.seek_generation == 3, "zero jump executed");
      // A seek that moved the run ends the call, so that the run can look at
      // where it stands. A command queued behind it waits for the next call.
      fixture.Send("@seek 7 5\n@reset-progress-rate 6\n");
      Check(
          fixture.control->Service().ok() && fixture.seek_generation == 5 && fixture.reset_generation == 3,
          "a command queued behind a seek was taken in the seek's call");
      Check(
          fixture.control->Service().ok() && fixture.reset_generation == 6, "a command queued behind a seek was lost");
      // A seek the run refuses leaves the run where it was, and ends no call:
      // the command behind it is taken with it.
      fixture.refuse_seek = true;
      fixture.Send("@seek 8 6\n@reset-progress-rate 7\n");
      Check(
          fixture.control->Service().ok() && fixture.seek_generation == 5 && fixture.reset_generation == 7,
          "a refused seek ended the parser's turn");
      fixture.refuse_seek = false;
      fixture.Send("@process-pause +8\n@process-pause 0\n@process-pause 8 extra\n");
      Check(fixture.control->Service().ok() && fixture.pause_calls == 2, "malformed generation executed");
      fixture.Send(std::string(100, 'x') + "@quit\n@set-render-audio-muted 0\n");
      for (int i = 0; i < 4; ++i)
        Check(fixture.control->Service().ok(), "overlong line escaped as a command");
      Check(!fixture.muted, "overlong line prevented following valid command");
      fixture.WaitMessage("line exceeds configured byte limit");
    }
    {
      Fixture fixture;
      fixture.Send("@process-pause 1\n");
      fixture.Start();
      fixture.WaitMessage("status=prepared");
      fixture.cancelled = true;
      Check(absl::IsCancelled(fixture.Complete()) && !fixture.stopped, "cancellation became an explicit stop");
    }
    {
      Fixture fixture;
      fixture.Send("@process-pause 1\n");
      fixture.Start();
      fixture.WaitMessage("status=prepared");
      close(fixture.writer);
      fixture.writer = -1;
      Check(absl::IsCancelled(fixture.Complete()) && !fixture.stopped, "paused EOF became an explicit stop");
    }
    {
      // While the run is paused, the wait for a command comes round to the
      // idle hook, and the hook's error ends the wait. A run that is not
      // paused does not wait, and the hook is not called.
      Fixture fixture;
      std::atomic<int> rounds{0};
      fixture.control->SetIdle([&]() -> absl::Status {
        return ++rounds < 3 ? absl::OkStatus() : absl::DataLossError("test output failed while paused");
      });
      Check(fixture.control->Service().ok() && rounds == 0, "the idle hook ran for a run that is not paused");
      fixture.Send("@process-pause 1\n");
      fixture.Start();
      fixture.WaitMessage("status=prepared");
      const auto status = fixture.Complete();
      Check(absl::IsDataLoss(status) && rounds == 3, "the idle hook's failure did not end the paused wait");
    }
    {
      Fixture fixture;
      fixture.Send("@process-pause 1\n");
      fixture.fail_pause = true;
      Check(
          !fixture.control->Service().ok() && fixture.messages.empty(),
          "failed output received a success acknowledgment");
    }
    for (const char* command : {"q\n", "@quit\n"}) {
      Fixture fixture;
      fixture.Send(command);
      Check(absl::IsCancelled(fixture.control->Service()) && fixture.stopped, "quit failed");
    }
    for (const char* command : {"q\n", "@quit\n"}) {
      Fixture fixture;
      fixture.Send("@process-pause 1\n");
      fixture.Start();
      fixture.WaitMessage("status=prepared");
      fixture.Send(command);
      Check(absl::IsCancelled(fixture.Complete()) && fixture.stopped, "paused quit failed");
    }
    {
      Fixture fixture;
      fixture.Send("@process-pause 1");
      close(fixture.writer);
      fixture.writer = -1;
      Check(fixture.control->Service().ok() && fixture.pause_calls == 0, "partial command executed at EOF");
      Check(fixture.control->Service().ok(), "ordinary EOF stopped playback");
    }
    {
      // A runner that takes the three optional commands is given each one's text.
      Fixture fixture(true);
      // One call reads no more than the line limit, so each command has its own.
      fixture.Send("@set-property hmstitcher0 exposure=1.25\n");
      Check(fixture.control->Service().ok(), "a property command");
      fixture.Send("@set-properties a b=1;c d=x y\n");
      Check(fixture.control->Service().ok(), "a batch of property commands");
      Check(
          fixture.property_lines ==
              std::vector<std::pair<std::string, bool>>{
                  {" hmstitcher0 exposure=1.25", false}, {" a b=1;c d=x y", true}},
          "the property commands' text");
      fixture.Send("@inspect-pipeline 4 0 1\n@inspect-nothing\n");
      Check(
          fixture.control->Service().ok() &&
              fixture.inspections == std::vector<std::string>{"inspect-pipeline 4 0 1", "inspect-nothing"},
          "the inspector's lines");
      // The Program picture's layers: a generation, and a mask kept to the five layers there are.
      fixture.Send("@set-player-drawing 3 1\n");
      Check(fixture.control->Service().ok() && fixture.drawings == std::vector<uint32_t>{1}, "player drawing");
      fixture.WaitMessage("HSTREAM_PLAYER_DRAWING status=applied generation=3 layers=1\n");
      fixture.Send("@set-player-drawing 4 95\n");
      Check(fixture.control->Service().ok() && fixture.drawings == std::vector<uint32_t>({1, 31}), "the layer mask");
      fixture.WaitMessage("HSTREAM_PLAYER_DRAWING status=applied generation=4 layers=31\n");
      // A generation that is not newer is refused, and nothing is drawn for it. The whole answer is
      // held, the refused generation included: answering the last accepted one, or zero, would pass a
      // search for its two halves.
      const std::vector<std::pair<std::string, int>> stale_requests = {
          {"@set-player-drawing 4 0\n", 4}, {"@set-player-drawing 2 0\n", 2}};
      for (const auto& stale : stale_requests) {
        fixture.messages.clear();
        fixture.Send(stale.first.c_str());
        Check(fixture.control->Service().ok() && fixture.drawings.size() == 2, "a stale drawing was applied");
        fixture.WaitMessage(
            "HSTREAM_PLAYER_DRAWING status=failed generation=" + std::to_string(stale.second) +
            " layers=0 reason=stale-generation\n");
      }
      // A line that is no such command is answered with generation 0.
      for (const auto* malformed :
           {"@set-player-drawing\n",
            "@set-player-drawing 5\n",
            "@set-player-drawing 0 1\n",
            "@set-player-drawing 5 1 2\n",
            "@set-player-drawing 5 x\n",
            "@set-player-drawing -5 1\n",
            "@set-player-drawing 5 -1\n",
            "@set-player-drawing 5 4294967296\n"}) {
        fixture.messages.clear();
        fixture.Send(malformed);
        Check(fixture.control->Service().ok() && fixture.drawings.size() == 2, "a malformed drawing was applied");
        fixture.WaitMessage("HSTREAM_PLAYER_DRAWING status=failed generation=0 layers=0 reason=malformed-command\n");
      }
      // A run with nothing that draws says so, and the generation stays open for the next request.
      fixture.draws = false;
      fixture.Send("@set-player-drawing 5 1\n");
      Check(fixture.control->Service().ok() && fixture.drawings.size() == 2, "nothing drew");
      fixture.WaitMessage("HSTREAM_PLAYER_DRAWING status=failed generation=5 layers=1 reason=no-drawing-targets\n");
      fixture.draws = true;
      fixture.Send("@set-player-drawing 5 2\n");
      Check(fixture.control->Service().ok() && fixture.drawings == std::vector<uint32_t>({1, 31, 2}), "a retry");
      // A drawing that fails retires the run, without an answer.
      fixture.messages.clear();
      fixture.fail_drawing = true;
      fixture.Send("@set-player-drawing 6 1\n");
      Check(absl::IsInternal(fixture.control->Service()) && fixture.messages.empty(), "a failed drawing was answered");
    }
    {
      // A capture names a channel and a path. The path is the rest of the line, with the blanks inside it
      // and without the ones around it.
      Fixture fixture(true);
      using Captures = std::vector<std::pair<std::string, std::string>>;
      fixture.Send("@capture-preview-frame stitched /tmp/a frame.png\n");
      Check(fixture.control->Service().ok(), "a capture");
      fixture.Send("@capture-preview-frame \t source0 \t /tmp/b.png \t\r\n");
      Check(fixture.control->Service().ok(), "a capture with blanks around its parts");
      Check(
          fixture.captures == Captures({{"stitched", "/tmp/a frame.png"}, {"source0", "/tmp/b.png"}}),
          "the captures' channel and path");
      Check(fixture.messages.empty(), "the control answered a capture its runner answers");
      // A line without a channel or without a path is no capture, and the runner is not asked. Neither is
      // a longer word that begins as the command does, with a channel and a path behind it.
      for (const auto* malformed :
           {"@capture-preview-frame\n",
            "@capture-preview-frame program\n",
            "@capture-preview-frame program \t \n",
            "@capture-preview-frameprogram /tmp/c.png\n",
            "@capture-preview-frames program /tmp/c.png\n",
            "@capture-preview-frameprogram stitched /tmp/c.png\n"}) {
        fixture.messages.clear();
        fixture.Send(malformed);
        Check(fixture.control->Service().ok() && fixture.captures.size() == 2, "a malformed capture was taken");
        fixture.WaitMessage("runtime command failed: unsupported or malformed AMD Program command");
      }
      // A paused run takes a capture: its window still holds a picture.
      fixture.Send("@process-pause 1\n");
      fixture.Start();
      fixture.WaitMessage("status=prepared generation=1");
      fixture.Send("@capture-preview-frame program /tmp/d.png\n@process-resume 1\n");
      Check(fixture.Complete().ok() && fixture.captures.size() == 3, "a paused run did not take a capture");
      Check(fixture.captures.back() == std::make_pair(std::string("program"), std::string("/tmp/d.png")), "paused");
      // A capture whose preview has failed retires the run, without an answer.
      fixture.messages.clear();
      fixture.fail_capture = true;
      fixture.Send("@capture-preview-frame program /tmp/e.png\n");
      Check(
          absl::IsUnavailable(fixture.control->Service()) && fixture.messages.empty(),
          "a failed preview's capture was answered");
    }
    {
      // A runner without them answers every one of these as a command it cannot take, the drawing
      // command included. The typed refusal is for a runner that draws and found no target: the desktop
      // clears what it published on that answer and schedules its selection again, so a runner that can
      // never draw must not give it, or one operator click writes a command per debounce for the rest of
      // the run.
      Fixture fixture;
      for (const auto* command :
           {"@set-property a b=1\n",
            "@set-properties a b=1\n",
            "@inspect-pipeline 4 0 1\n",
            "@capture-preview-frame program /tmp/f.png\n",
            "@set-player-drawing 7 3\n"}) {
        fixture.messages.clear();
        fixture.Send(command);
        Check(fixture.control->Service().ok(), "an optional command stopped the run");
        fixture.WaitMessage("runtime command failed: unsupported or malformed AMD Program command");
        for (const auto& said : fixture.messages)
          Check(
              said.find("HSTREAM_PLAYER_DRAWING") == std::string::npos,
              "a runner that draws nothing answered the drawing command in its own form: " + said);
      }
    }
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
