#include <unistd.h>
#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/common/PacedPlayback.h"
#include "hstream/src/libs/common/Status.h"
#include "src/apps/hstream-cli/PipelineApp.h"
#include "src/apps/hstream-cli/WebPreviewSession.h"

#include <signal.h>
#include <sys/select.h>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
void Check(bool value, const char* message) {
  if (!value)
    throw std::runtime_error(message);
}
std::string output;
// Called when the application prints its runtime commands: playPipelines does that once its pipelines are
// started and before it runs its loop, and a test has no other place to stand between the two.
std::function<void()> at_runtime_commands;
void Capture(const gchar* text) {
  output += text;
  if (at_runtime_commands && std::strstr(text, "Runtime commands:"))
    at_runtime_commands();
}
// What the application says on its error stream: kept for the checks, and passed on to the test's log.
std::string errors;
void CaptureErrors(const gchar* text) {
  errors += text;
  std::fputs(text, stderr);
}
// Makes this thread's next select() answer as the kernel does when a signal handler runs during the call.
thread_local bool interrupt_next_poll = false;

// The cropper while it waits for an operator, as far as the application asks: its waiting-for-user-input
// reads true.
struct WaitingCropper {
  GstElement parent;
};
struct WaitingCropperClass {
  GstElementClass parent;
};
G_DEFINE_TYPE(WaitingCropper, waiting_cropper, GST_TYPE_ELEMENT)
void Waiting(GObject*, guint, GValue* value, GParamSpec*) {
  g_value_set_boolean(value, TRUE);
}
void waiting_cropper_class_init(WaitingCropperClass* type) {
  G_OBJECT_CLASS(type)->get_property = Waiting;
  g_object_class_install_property(
      G_OBJECT_CLASS(type),
      1,
      g_param_spec_boolean("waiting-for-user-input", "Waiting", "Waiting", FALSE, G_PARAM_READABLE));
}
void waiting_cropper_init(WaitingCropper*) {}
} // namespace

// The application's select() resolves to this one: a test has no other way to put an interrupt inside the
// zero-timeout poll of stdin. Armed, it returns -1 with EINTR and leaves the sets as they were passed. Otherwise
// it asks the kernel, through pselect().
extern "C" int select(int count, fd_set* readable, fd_set* writable, fd_set* exceptional, struct timeval* timeout) {
  if (interrupt_next_poll) {
    interrupt_next_poll = false;
    errno = EINTR;
    return -1;
  }
  timespec wait{};
  if (timeout)
    wait = {timeout->tv_sec, timeout->tv_usec * 1000};
  return pselect(count, readable, writable, exceptional, timeout ? &wait : nullptr, nullptr);
}

struct PipelineSeekAdmissionTestAccess {
  PipelineApplication application;
  std::shared_ptr<HmApp> context = std::make_shared<HmApp>("seek-admission", "", 0);

  PipelineSeekAdmissionTestAccess() {
    application.stage_app_contexts_[0] = {context};
    application.enabled_sink_types_ = {{NV_DS_SINK_WEBRTC}};
    application.stitching_calibration_only_ = true;
    application.web_preview_run_id_ = "01234567-89ab-cdef-0123-456789abcdef";
    context->config.num_source_sub_bins = 1;
    context->config.multi_source_config[0].enable = TRUE;
    context->config.multi_source_config[0].type = NV_DS_SOURCE_URI_MULTIPLE;
    context->config.num_sink_sub_bins = 1;
    context->config.sink_bin_sub_bin_config[0].enable = TRUE;
    context->config.sink_bin_sub_bin_config[0].type = NV_DS_SINK_WEBRTC;
    const auto options = hm::preview::ReadWebPreviewOptions(YAML::LoadFile("configs/baseline.yaml"));
    Check(options.ok(), "Invalid baseline preview options");
    // Admission needs an owned session, not an encoder, socket or GPU graph.
    auto* session = new hm::preview::WebPreviewSession(*context, *options);
    application.web_preview_.reset(session);
    application.inspector_topology_generation_ = 1;
    session->routes_.bind_session({application.web_preview_run_id_, 0, 1});
  }

  bool Admitted() const {
    return application.runtime_seek_is_local_render_only();
  }

  void CheckOwnershipCancellation() {
    namespace op = hm::game_operation;
    const auto game = std::filesystem::temp_directory_path() / ("pipeline-owner-" + std::to_string(getpid()));
    std::filesystem::create_directories(game);
    auto owner = op::LocalOwner("pipeline", "cancel-test", "cancel-test-token");
    {
      auto lock = op::Lock::Acquire(game);
      Check(lock.ok() && (*lock)->Claim(owner).ok(), "Claim cancellation fixture");
      Check((*lock)->RequestCancel(owner.token, owner.revision).ok(), "Request durable cancellation");
    }
    op::RegisterAuthorization(game, owner.token);
    PipelineApplication cancelled;
    Check(!cancelled.check_for_interrupt(), "Durable cancellation stops the control timer");
    Check(!cancelled.cintr_ && cancelled.was_interrupted(), "Consumed interrupt retains failed-completion evidence");
    {
      auto lock = op::Lock::Acquire(game);
      const auto current = (*lock)->Read();
      Check((*lock)->Recover(owner.token, (**current).revision, true, "startup test").ok(), "Revoke fixture");
    }
    op::ForgetAuthorization(game, owner.token);
    setenv("HM_GAME_DIR", game.parent_path().c_str(), 1);
    setenv("HSTREAM_GAME_OPERATION_GAME", game.c_str(), 1);
    setenv("HSTREAM_GAME_OPERATION_TOKEN", owner.token.c_str(), 1);
    PipelineApplication delayed;
    auto id = game.filename().string();
    gchar* name = id.data();
    delayed.game_id_ = &name;
    CleanupStack cleanup;
    Check(!delayed.initializeInstances(cleanup).ok(), "Revoked inherited startup cannot claim a fresh token");
    delayed.game_id_ = nullptr;
    unsetenv("HSTREAM_GAME_OPERATION_GAME");
    unsetenv("HSTREAM_GAME_OPERATION_TOKEN");
    unsetenv("HM_GAME_DIR");
    std::filesystem::remove_all(game);
  }

  // The stage's look for a stop request, as playPipelines sets it up beside the stage's loop. The library looks
  // on a thread of its own, and what that thread finds it may only hand to the stage's loop: the thread that
  // runs the loop makes the control timer's check, at the loop's first turn if the stop was found before the
  // loop ran. The stages here have no pipeline. createMainLoop makes the loop and the timer, start_stop_watch
  // the watch, as playPipelines calls it before it runs the loop, and the test runs the loop or ends the stage.
  void CheckStopObserver() {
    namespace op = hm::game_operation;
    // A game this process owns and is authorized for, as a pipeline that claimed it is.
    struct Game {
      std::filesystem::path path;
      op::Owner owner;
      explicit Game(const std::string& name)
          : path(std::filesystem::temp_directory_path() / ("pipeline-stop-" + name + "-" + std::to_string(getpid()))),
            owner(op::LocalOwner("pipeline", "stop-" + name, "stop-" + name + "-token")) {
        std::filesystem::create_directories(path);
        auto lock = op::Lock::Acquire(path);
        Check(lock.ok() && (*lock)->Claim(owner).ok(), "Claim the stop observer's game");
        op::RegisterAuthorization(path, owner.token);
      }
      ~Game() {
        op::ForgetAuthorization(path, owner.token);
        std::filesystem::remove_all(path);
      }
      bool RequestStop() const {
        auto lock = op::Lock::Acquire(path);
        return lock.ok() && (*lock)->RequestCancel(owner.token, owner.revision).ok();
      }
    };
    // Whether the watch's thread has found the stop. While a watch has a thread this reads its answer only.
    const auto found = [] {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
      while (!op::CancellationObserved() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      return op::CancellationObserved();
    };
    // Runs the stage's loop. False if nothing of the stage ended it within twenty seconds.
    const auto ends = [](PipelineApplication& stage) {
      struct Guard {
        GMainLoop* loop;
        bool fired;
      } guard{stage.main_loop_, false};
      const guint source = g_timeout_add_seconds(
          20,
          [](gpointer data) -> gboolean {
            auto* guard = static_cast<Guard*>(data);
            guard->fired = true;
            g_main_loop_quit(guard->loop);
            return G_SOURCE_REMOVE;
          },
          &guard);
      g_main_loop_run(stage.main_loop_);
      if (!guard.fired)
        g_source_remove(source);
      return !guard.fired;
    };

    // A stage whose loop is not running makes no look: createMainLoop, which makes the pause for the models, starts no
    // watch. A look takes the game's shared admission, and a plugin that asks for that admission without waiting,
    // through a copy of the library that the watch cannot give way to, can be refused during one
    // (docs/ownership-recovery.md). The wait here is two and a half periods of a watch, whose first look is made as it
    // starts.
    {
      Game game("unwatched");
      PipelineApplication stage;
      std::vector<std::shared_ptr<HmApp>> contexts;
      std::map<int, guintptr> windows;
      CleanupStack cleanup;
      const auto looks = op::CancellationLooks();
      Check(stage.createMainLoop(contexts, windows, cleanup).ok(), "A stage without a pipeline did not make its loop");
      std::this_thread::sleep_for(std::chrono::milliseconds(1000));
      Check(op::CancellationLooks() == looks, "A stage looked for a stop request while its loop was not running");
    }

    // A stop recorded before the stage's loop runs: earlier in the stage, or between the watch's start and the
    // loop's first turn. The watch's first look finds it at once. Nothing of the application may change then:
    // a quit asked of a loop that is not running yet is lost, and an interrupt that a signal left must still
    // be there for the loop's own check. The second time round such an interrupt is pending beside the stop.
    for (const bool interrupted : {false, true}) {
      Game game(interrupted ? "interrupt" : "before");
      Check(game.RequestStop(), "Record a stop before the stage's loop runs");
      PipelineApplication stage;
      std::vector<std::shared_ptr<HmApp>> contexts;
      std::map<int, guintptr> windows;
      // The stage's cleanup runs when this goes out of scope, before the application does.
      CleanupStack cleanup;
      if (interrupted)
        stage.cintr_ = TRUE;
      Check(stage.createMainLoop(contexts, windows, cleanup).ok(), "A stage without a pipeline did not make its loop");
      stage.start_stop_watch();
      Check(found(), "The watch did not find a stop recorded before the stage's loop ran");
      // Stopping the watch waits for its look, and for what it does on finding a stop.
      op::StopCancellationWatch();
      Check(
          !stage.quit_ && !stage.player_scan_interrupted_ && (stage.cintr_ != 0) == interrupted,
          "The watch's thread acted on a stop it found before the stage's loop ran");
      // True as well once the control timer is due, 0.4 s after the stage began: a watch that asked nothing
      // would pass here on a computer that slow, and on no other.
      Check(g_main_context_pending(nullptr), "The watch did not ask the stage's loop to act on the stop");
      Check(ends(stage), "A stop found before the stage's loop ran did not end the loop");
      Check(
          stage.quit_ && stage.was_interrupted() && !stage.cintr_,
          "The loop that a stop ended did not leave the stage stopped and interrupted");
    }

    // A stop recorded while the loop runs: the watch finds it at its next look and the loop ends.
    {
      Game game("during");
      PipelineApplication stage;
      std::vector<std::shared_ptr<HmApp>> contexts;
      std::map<int, guintptr> windows;
      CleanupStack cleanup;
      Check(stage.createMainLoop(contexts, windows, cleanup).ok(), "A stage without a pipeline did not make its loop");
      stage.start_stop_watch();
      struct Request {
        const Game* game;
        bool recorded;
      } request{&game, false};
      g_idle_add(
          [](gpointer data) -> gboolean {
            auto* request = static_cast<Request*>(data);
            request->recorded = request->game->RequestStop();
            return G_SOURCE_REMOVE;
          },
          &request);
      Check(ends(stage), "A stop recorded while the stage's loop ran did not end the loop");
      op::StopCancellationWatch();
      Check(
          request.recorded && stage.quit_ && stage.was_interrupted(),
          "The loop ended without the stop that was recorded while it ran");
    }

    // A stage that ends with a watch started and its loop never run. The check the watch asked for goes with
    // the stage: the next stage's loop must not make it, and here nothing may make it once the stage's cleanup
    // has run.
    {
      Game game("ended");
      Check(game.RequestStop(), "Record a stop for a stage that ends before its loop runs");
      PipelineApplication stage;
      std::vector<std::shared_ptr<HmApp>> contexts;
      std::map<int, guintptr> windows;
      {
        CleanupStack cleanup;
        Check(
            stage.createMainLoop(contexts, windows, cleanup).ok(), "A stage without a pipeline did not make its loop");
        stage.start_stop_watch();
        Check(found(), "The watch did not find a stop recorded before the stage ended");
      }
      while (g_main_context_iteration(nullptr, FALSE)) {
      }
      Check(!stage.quit_ && !stage.was_interrupted(), "A check that no loop made outlived its stage");
    }
  }

  // A Stop can still arrive while the process exits, after its application is gone.
  void CheckInterruptAfterDestruction() {
    {
      PipelineApplication finished;
      finished._intr_setup();
      output.clear();
      raise(SIGINT);
      Check(
          finished.was_interrupted() && output.find("User Interrupted") != std::string::npos,
          "A live application did not take the interrupt");
    }
    output.clear();
    raise(SIGINT);
    Check(output.empty(), "An interrupt reached an application that had been destroyed");
  }

  // A Stop that is handled during the stdin poll must not be taken for input. On the desktop's pipe, which is
  // empty, the read that followed would wait inside the main loop's timer, and the Stop would go unanswered.
  void CheckInterruptedInputPoll() {
    const int stdin_before = dup(STDIN_FILENO);
    int ends[2];
    Check(pipe(ends) == 0 && dup2(ends[0], STDIN_FILENO) == STDIN_FILENO, "Could not put stdin on a pipe");
    // With a byte waiting, a read that follows the interrupted poll shows at once: it takes the byte.
    Check(write(ends[1], "q", 1) == 1, "Could not write to the pipe");
    char key = '-';
    interrupt_next_poll = true;
    const bool taken = application.read_stdin_char(&key);
    const bool polled = !interrupt_next_poll;
    interrupt_next_poll = false;
    Check(polled, "The application did not ask select() about stdin");
    Check(!taken && key == '-', "An interrupted stdin poll was taken for input");
    Check(application.read_stdin_char(&key) && key == 'q', "Input after an interrupted stdin poll was lost");
    if (stdin_before >= 0) {
      dup2(stdin_before, STDIN_FILENO);
      close(stdin_before);
    }
    close(ends[0]);
    close(ends[1]);
  }

  // The main loop's timer and a launch's sampler. A launch that samples nothing has none, and its tick asks
  // nothing and stops nothing. A tick asks a sampler once whether every frame is taken, and stops the run when
  // it is. No pipeline plays: the run is one context that has not ended, with the desktop's empty pipe as its
  // input, so a tick that leaves the run going returns at the poll of that pipe.
  void CheckSamplerStopsRun() {
    struct Sampler final : hm::application::FrameSampler {
      bool done = false;
      mutable int asked = 0;
      int published = 0;
      bool complete() const override {
        ++asked;
        return done;
      }
      absl::Status Finish() override {
        ++published;
        return absl::OkStatus();
      }
    };
    const int stdin_before = dup(STDIN_FILENO);
    int ends[2];
    Check(pipe(ends) == 0 && dup2(ends[0], STDIN_FILENO) == STDIN_FILENO, "Could not put stdin on a pipe");
    {
      PipelineApplication run;
      run.stage_app_contexts_[0] = {std::make_shared<HmApp>("sampler", "", 0)};
      Check(run.event_thread_func() && !run.quit_, "A tick stopped a run that has no sampler");
      Check(!run.timed_run_stop_requested_.load(), "A tick of a run that has no sampler asked for its stop");
      Sampler* sampler = new Sampler;
      run.int8_frame_sampler_.reset(sampler);
      Check(run.event_thread_func() && !run.quit_, "A tick stopped a run whose sampler has frames to take");
      Check(sampler->asked == 1, "A tick did not ask the sampler once whether it is done");
      Check(run.event_thread_func() && !run.quit_ && sampler->asked == 2, "The next tick did not ask again");
      sampler->done = true;
      Check(!run.event_thread_func() && run.quit_, "A tick did not stop the run of a sampler that is done");
      Check(sampler->asked == 3, "The tick that stopped the run did not ask the sampler once");
      Check(sampler->published == 0, "A tick published the sampler's frames: that is for the end of playback");
      run.stage_app_contexts_.clear();
    }
    if (stdin_before >= 0) {
      dup2(stdin_before, STDIN_FILENO);
      close(stdin_before);
    }
    close(ends[0]);
    close(ends[1]);
  }

  // What a time limit comes to in a run's bookkeeping, asked of the functions that keep it: the watchdog of a
  // timed run and what it takes for progress, the horizon, the position a run reports, and what the outputs'
  // observer makes of a picture. No pipeline plays, and no game is opened.
  void CheckTimedRun() {
    using Clock = std::chrono::steady_clock;
    const Clock::time_point none{};
    const uint64_t limit = 5 * GST_SECOND;
    PipelineApplication run;
    const auto watched = [&run] { return run.timed_run_last_progress_wall_; };
    const auto progress = [&run] { return run.timed_run_last_progress_ns_; };

    // The watchdog is armed where a run's accounting starts: a timed run's, and not while it calibrates or,
    // for the detection benchmark, before its first frame.
    run.reset_playback_timing_state(0);
    Check(watched() == none, "A run without a limit armed its watchdog");
    run.record_timed_run_progress(GST_SECOND);
    Check(progress() == GST_CLOCK_TIME_NONE && watched() == none, "A run without a limit recorded progress");
    run.time_limit_ns_ = limit;
    run.reset_playback_timing_state(0);
    Check(watched() != none, "A limited run did not arm its watchdog");
    run.benchmark_detection_ = TRUE;
    run.reset_playback_timing_state(0);
    Check(watched() == none, "The detection benchmark armed its watchdog before its first frame");
    run.benchmark_detection_ = FALSE;
    run.stitch_frame_calibration_active_.store(true);
    run.reset_playback_timing_state(0);
    Check(watched() == none, "A calibrating run armed its watchdog");
    run.stitch_frame_calibration_active_.store(false);

    // Progress is a position, and a later one than the last. A position that is none is not taken for one.
    const Clock::time_point earlier = Clock::now() - std::chrono::seconds(1);
    run.timed_run_last_progress_wall_ = earlier;
    run.record_timed_run_progress(GST_CLOCK_TIME_NONE);
    Check(progress() == GST_CLOCK_TIME_NONE && watched() == earlier, "No position was taken for progress");
    run.record_timed_run_progress(GST_SECOND);
    Check(progress() == GST_SECOND && watched() > earlier, "A limited run did not record its progress");

    // The watchdog itself, in the control timer: a minute without progress stops a limited run and no other.
    const auto stale = [] { return Clock::now() - std::chrono::seconds(61); };
    run.time_limit_ns_ = 0;
    run.timed_run_last_progress_wall_ = stale();
    Check(run.check_for_interrupt() && !run.quit_, "A run without a limit was stopped for making no progress");
    run.time_limit_ns_ = limit;
    run.timed_run_last_progress_wall_ = none;
    Check(run.check_for_interrupt() && !run.quit_, "A limited run was stopped by a watchdog that is not armed");
    run.timed_run_last_progress_wall_ = Clock::now();
    Check(run.check_for_interrupt() && !run.quit_, "A limited run that makes progress was stopped");
    run.timed_run_last_progress_wall_ = stale();
    Check(!run.check_for_interrupt() && run.quit_, "A limited run was not stopped after a minute without progress");
    run.quit_ = FALSE;

    // While the cropper waits for an operator the minute starts over, for a limited run. A run without a
    // limit keeps no such time.
    auto waiting = std::make_shared<HmApp>("timed-run-waiting", "", 0);
    GstElement* cropper = GST_ELEMENT(gst_object_ref_sink(g_object_new(waiting_cropper_get_type(), nullptr)));
    waiting->pipeline.common_elements.hmplaycropper_bin.playcropper = cropper;
    run.stage_app_contexts_[0] = {waiting};
    run.timed_run_last_progress_wall_ = stale();
    const Clock::time_point asked = Clock::now();
    Check(
        run.check_for_interrupt() && !run.quit_ && watched() >= asked,
        "A limited run was stopped while its cropper waited for an operator");
    run.time_limit_ns_ = 0;
    run.timed_run_last_progress_wall_ = earlier;
    Check(
        run.check_for_interrupt() && watched() == earlier,
        "A run without a limit kept the watchdog's time while its cropper waited");
    run.stage_app_contexts_.clear();
    waiting->pipeline.common_elements.hmplaycropper_bin.playcropper = nullptr;
    gst_object_unref(cropper);

    // A pause of the process is no time without progress either. While it stands the minute starts over at
    // every look, as it does while the cropper waits. Where it ends the minute starts over once more: a
    // desktop continues the process it stopped and then says so, and the look and the command come from two
    // timers that are both due by then. A watchdog that is not armed stays so, and a run without a limit
    // keeps no such time. The stage has no pipeline here, so the commands pause and resume none.
    const auto command = [&run](const char* line) { return run.handle_runtime_command_line(line); };
    run.time_limit_ns_ = limit;
    Check(command("process-pause 7") && run.process_pause_active_, "A pause of the process was not taken");
    run.timed_run_last_progress_wall_ = stale();
    Clock::time_point looked = Clock::now();
    Check(
        run.check_for_interrupt() && !run.quit_ && watched() >= looked,
        "A limited run was stopped while its process was paused");
    run.timed_run_last_progress_wall_ = stale();
    looked = Clock::now();
    Check(
        command("process-resume 7") && !run.process_pause_active_ && watched() >= looked,
        "The end of a process's pause left the watchdog the time the process stood");
    Check(run.check_for_interrupt() && !run.quit_, "A limited run was stopped at the look after its process's pause");
    run.timed_run_last_progress_wall_ = stale();
    Check(
        !run.check_for_interrupt() && run.quit_,
        "A limited run was not stopped after a minute without progress that followed a pause of its process");
    run.quit_ = FALSE;
    // The resume starts the minute over because it ended a pause. Said once more for the same generation it
    // ends none: the minute stays as it was, and a run that stalls is stopped on time.
    const Clock::time_point spent = stale();
    run.timed_run_last_progress_wall_ = spent;
    Check(
        command("process-resume 7") && !run.process_pause_active_ && watched() == spent,
        "A resume of a process's pause that was over already started the watchdog's minute again");
    Check(
        !run.check_for_interrupt() && run.quit_,
        "A limited run that stalled was kept from its watchdog by a second resume of its process's pause");
    run.quit_ = FALSE;
    run.timed_run_last_progress_wall_ = none;
    Check(
        command("process-pause 8") && run.check_for_interrupt() && command("process-resume 8") && watched() == none,
        "A pause of the process armed a watchdog that was not armed");
    run.time_limit_ns_ = 0;
    run.timed_run_last_progress_wall_ = earlier;
    Check(
        command("process-pause 9") && run.check_for_interrupt() && watched() == earlier,
        "A run without a limit kept the watchdog's time while its process was paused");
    Check(command("process-resume 9") && !run.process_pause_active_, "A pause of the process was not ended");

    // The horizon of a pipeline whose sources give no duration is the limit. Without a limit it has none.
    auto bare = std::make_shared<HmApp>("timed-run", "", 0);
    bare->pipeline.pipeline = gst_pipeline_new("timed-run");
    run.time_limit_ns_ = limit;
    Check(run.playback_horizon_ns(bare.get()) == limit, "The horizon of a limited run is not its limit");
    run.time_limit_ns_ = 0;
    Check(run.playback_horizon_ns(bare.get()) == GST_CLOCK_TIME_NONE, "A run without a limit has a horizon");

    // The position a limited run or a playlist reports is the one its outputs completed. Any other run asks
    // its pipeline, and this pipeline has no position of two seconds to give.
    {
      std::lock_guard<std::mutex> lock(run.playback_timing_mu_);
      auto& completed = run.observed_playback_by_instance_[bare->index];
      completed.observe_pts(0);
      completed.observe_pts(2 * GST_SECOND);
    }
    const auto reports_completed = [&] {
      const hm::PlaybackProgressMetrics metrics = run.collect_progress_metrics(bare.get());
      return metrics.valid && metrics.processed_ns == 2 * GST_SECOND;
    };
    NvDsSrcParentBin& sources = bare->pipeline.multi_src_bin;
    Check(!reports_completed(), "A run without a limit or a playlist reported its outputs' position");
    sources.has_uri_playlist = TRUE;
    Check(reports_completed(), "A playlist did not report its outputs' position");
    sources.has_uri_playlist = FALSE;
    run.time_limit_ns_ = limit;
    Check(reports_completed(), "A limited run did not report its outputs' position");

    // The outputs' observer counts the pictures of a limited run and of a playlist, with their batch. A limited
    // run's are its progress, and the picture at the limit, or at a clip's end before it, asks for the stop.
    const NvDsBatchMeta batch{};
    GstBuffer* picture = gst_buffer_new();
    const auto leaves = [&](PipelineApplication& of, GstClockTime at, const NvDsBatchMeta* with) {
      GST_BUFFER_PTS(picture) = at;
      of.observe_processed_output(bare.get(), picture, with);
    };
    const auto counted = [&](PipelineApplication& of) { return of.observed_playback_position_ns(bare->index); };
    PipelineApplication plain;
    leaves(plain, 0, &batch);
    leaves(plain, GST_SECOND, &batch);
    Check(counted(plain) == GST_CLOCK_TIME_NONE, "A run without a limit or a playlist counted its pictures");
    sources.has_uri_playlist = TRUE;
    leaves(plain, 0, &batch);
    leaves(plain, GST_SECOND, &batch);
    Check(counted(plain) == GST_SECOND, "A playlist did not count its pictures");
    Check(
        plain.timed_run_last_progress_ns_ == GST_CLOCK_TIME_NONE && !plain.timed_run_stop_requested_.load(),
        "A playlist without a limit kept a timed run's progress or asked for its stop");
    sources.has_uri_playlist = FALSE;
    PipelineApplication limited;
    limited.time_limit_ns_ = limit;
    leaves(limited, 0, nullptr);
    Check(counted(limited) == GST_CLOCK_TIME_NONE, "A picture without its batch was counted");
    leaves(limited, 0, &batch);
    leaves(limited, GST_SECOND, &batch);
    Check(
        counted(limited) == GST_SECOND && limited.timed_run_last_progress_ns_ == GST_SECOND,
        "A limited run did not take its pictures for progress");
    Check(!limited.timed_run_stop_requested_.load(), "A limited run asked for its stop before the limit");
    leaves(limited, limit, &batch);
    Check(
        limited.timed_run_stop_requested_.load() && !limited.clip_end_boundary_reached_.load(),
        "The picture at the limit did not ask for the stop");
    PipelineApplication clipped;
    clipped.time_limit_ns_ = limit;
    clipped.clip_end_time_nearest_ns_ = 2 * GST_SECOND;
    leaves(clipped, 0, &batch);
    leaves(clipped, GST_SECOND, &batch);
    Check(!clipped.timed_run_stop_requested_.load(), "A clip asked for its stop before its end");
    leaves(clipped, 2 * GST_SECOND, &batch);
    Check(
        clipped.timed_run_stop_requested_.load() && clipped.clip_end_boundary_reached_.load(),
        "The picture at a clip's end did not ask for the stop");
    gst_buffer_unref(picture);
    gst_object_unref(bare->pipeline.pipeline);
    bare->pipeline.pipeline = nullptr;
  }

  // The operator's keys and the no-progress watchdog. A pause that an operator made by a key is no time
  // without progress: the minute starts over at every look while a pipeline of the stage stands paused under
  // that note, and once more where a key resumes. Two handlers take such keys, the application's input (p
  // and r) and a window the application made (P and R, on a thread of that window's), and both pass one
  // place: pause_by_key notes the pause where pause_pipeline answered that a pipeline is paused, which it
  // also answers for a pipeline that stood paused already, whoever paused it, and nowhere else; and
  // resume_by_key forgets the note whatever the pipelines make of the key, and starts the minute over where
  // there was a note to forget. A key r that ended no pause leaves the minute as it was. A pipeline that a
  // key could not pause, and one that something else paused and no key was pressed on, are a run that makes
  // no progress, and the watchdog ends it after its minute as before. And the look trusts the note only while
  // a pipeline of the stage does not play: a note that stands over pipelines which all play is forgotten
  // there, however it came to stand, and a stall behind it is stopped after its minute. A watchdog that is
  // not armed stays so through all of it. The pipelines are stand-ins with no element. The run's input is the
  // desktop's empty pipe: a key is written into it and taken by one tick of the control timer's function.
  void CheckKeyPause() {
    using Clock = std::chrono::steady_clock;
    const Clock::time_point none{};
    const auto stale = [] { return Clock::now() - std::chrono::seconds(61); };
    const int stdin_before = dup(STDIN_FILENO);
    int ends[2];
    Check(pipe(ends) == 0 && dup2(ends[0], STDIN_FILENO) == STDIN_FILENO, "Could not put stdin on a pipe");
    {
      PipelineApplication run;
      run.time_limit_ns_ = 5 * GST_SECOND;
      auto context = std::make_shared<HmApp>("key-pause", "", 0);
      context->pipeline.pipeline = gst_pipeline_new("key-pause");
      run.stage_app_contexts_[0] = {context};
      const auto watched = [&run] { return run.timed_run_last_progress_wall_; };
      const auto noted = [&run] { return run.key_pause_active_.load(); };
      const auto state_of = [](const std::shared_ptr<HmApp>& of) {
        GstState now = GST_STATE_VOID_PENDING;
        gst_element_get_state(of->pipeline.pipeline, &now, nullptr, 0);
        return now;
      };
      const auto is = [&](GstState state) { return state_of(context) == state; };
      const auto becomes = [&](GstState state) {
        return gst_element_set_state(context->pipeline.pipeline, state) == GST_STATE_CHANGE_SUCCESS;
      };
      const auto key = [&](char byte) { return write(ends[1], &byte, 1) == 1 && run.event_thread_func(); };
      // A minute has gone by with no picture: the look stops the run.
      const auto stopped_after_a_minute = [&] {
        run.timed_run_last_progress_wall_ = stale();
        const bool stopped = !run.check_for_interrupt() && run.quit_;
        run.quit_ = FALSE;
        return stopped;
      };
      // A minute has gone by with no picture: the look stops nothing and starts the minute over.
      const auto held_past_a_minute = [&] {
        run.timed_run_last_progress_wall_ = stale();
        const Clock::time_point looked = Clock::now();
        const bool held = run.check_for_interrupt() && !run.quit_ && watched() >= looked;
        run.quit_ = FALSE;
        return held;
      };

      // A pipeline that is not playing and is not paused: the key pauses nothing and notes nothing.
      Check(becomes(GST_STATE_READY), "The stand-in pipeline did not become ready");
      Check(key('p') && is(GST_STATE_READY) && !noted(), "The key p noted a pause over a pipeline that is not paused");
      Check(stopped_after_a_minute(), "A limited run that the key p could not pause was not stopped after its minute");

      // A pipeline that stands paused, and not by a key, with no key pressed on it.
      Check(becomes(GST_STATE_PAUSED), "The stand-in pipeline did not pause");
      Check(
          !noted() && stopped_after_a_minute(),
          "A limited run whose pipeline was paused, and not by a key, was not stopped after its minute");

      // The key p on that pipeline. pause_pipeline answers that it is paused, whoever paused it, so the key
      // notes a pause it did not make, and the watchdog stays off for as long as the pipeline stands paused.
      // Where whatever paused it plays it again the note is left over a pipeline that plays: the look forgets
      // it, and a stall is stopped after its minute.
      Check(
          key('p') && is(GST_STATE_PAUSED) && noted(),
          "The key p did not note a pause over a pipeline that stood paused already");
      Check(
          held_past_a_minute() && noted(),
          "A limited run was stopped while its pipeline stood paused under the key p's note");
      Check(becomes(GST_STATE_PLAYING), "The stand-in pipeline did not play");
      Check(
          stopped_after_a_minute() && !noted(),
          "The key p's note over a pipeline that something else paused kept the watchdog off once it played");

      // The key p pauses a pipeline that plays, and the pause it made holds the watchdog off past its minute.
      Check(
          key('p') && is(GST_STATE_PAUSED) && noted(),
          "The key p did not pause the pipeline, or did not note that it had");
      Check(held_past_a_minute() && noted(), "A limited run was stopped while the key p held it paused");

      // The key r ends the pause, and the minute starts over there.
      run.timed_run_last_progress_wall_ = stale();
      Clock::time_point looked = Clock::now();
      Check(
          key('r') && is(GST_STATE_PLAYING) && !noted() && watched() >= looked,
          "The key r left the pause noted, or left the watchdog the time the pause took");
      Check(run.check_for_interrupt() && !run.quit_, "A limited run was stopped at the look after the key r");
      Check(stopped_after_a_minute(), "A limited run was not stopped after a minute without progress past the key r");

      // The key r with no pause by a key noted ends none and leaves the minute as it was: a run that stalls
      // is not kept from its watchdog by that key.
      const Clock::time_point spent = stale();
      run.timed_run_last_progress_wall_ = spent;
      Check(
          key('r') && is(GST_STATE_PLAYING) && !noted() && watched() == spent,
          "The key r started the watchdog's minute again where no pause by a key was noted");
      Check(
          !run.check_for_interrupt() && run.quit_,
          "A limited run that stalled was kept from its watchdog by a key r that ended no pause");
      run.quit_ = FALSE;

      // A watchdog that is not armed stays so under a pause by a key, at the look and where the key r ends
      // the pause: a player scan and the detection benchmark come to their loop unarmed, and their first
      // observation arms them.
      Check(
          key('p') && is(GST_STATE_PAUSED) && noted(),
          "The key p did not pause the pipeline of a run whose watchdog is not armed");
      run.timed_run_last_progress_wall_ = none;
      Check(
          run.check_for_interrupt() && !run.quit_ && noted() && watched() == none,
          "A pause by a key armed a watchdog that was not armed");
      Check(
          key('r') && is(GST_STATE_PLAYING) && !noted() && watched() == none,
          "The key r armed a watchdog that was not armed");

      // The key r on a pipeline that it cannot resume: the operator's pause is over all the same, and what
      // stands there is a pipeline that no key holds.
      Check(key('p') && is(GST_STATE_PAUSED) && noted(), "The key p did not pause the pipeline a second time");
      Check(becomes(GST_STATE_READY), "The stand-in pipeline did not become ready under the key's pause");
      run.timed_run_last_progress_wall_ = stale();
      looked = Clock::now();
      Check(
          key('r') && is(GST_STATE_READY) && !noted() && watched() >= looked,
          "The key r kept the note of a pause over a pipeline it could not resume");
      Check(stopped_after_a_minute(), "A limited run whose pipeline the key r could not resume was not stopped");

      // The same place from a second thread, as the thread of the application's own window calls it for its
      // keys P and R: under the lock that thread holds, while the looks stay on this one.
      Check(becomes(GST_STATE_PLAYING), "The stand-in pipeline did not play again");
      const auto on_the_windows_thread = [&run](void (PipelineApplication::*seat)()) {
        std::thread([&run, seat] {
          std::lock_guard<std::mutex> lock(run.pipeline_access_mu_);
          (run.*seat)();
        }).join();
      };
      on_the_windows_thread(&PipelineApplication::pause_by_key);
      Check(is(GST_STATE_PAUSED) && noted(), "A pause by a key on a second thread paused nothing, or was not noted");
      Check(held_past_a_minute() && noted(), "A limited run was stopped while a key of a second thread held it paused");
      run.timed_run_last_progress_wall_ = stale();
      looked = Clock::now();
      on_the_windows_thread(&PipelineApplication::resume_by_key);
      Check(
          is(GST_STATE_PLAYING) && !noted() && watched() >= looked,
          "A resume by a key on a second thread left the pause noted, or left the watchdog the time the pause took");
      Check(
          stopped_after_a_minute(), "A limited run was not stopped after its minute past a resume on a second thread");

      // A note that stands over pipelines which all play holds nothing, however it came to stand: the look
      // forgets it, and a stall is stopped after its minute, at that look. Three ways to leave one there.
      // The stage's pipeline is made again under the pause, as a restart behind a calibration makes it.
      Check(key('p') && is(GST_STATE_PAUSED) && noted(), "The key p did not pause the pipeline that is made again");
      gst_element_set_state(context->pipeline.pipeline, GST_STATE_NULL);
      gst_object_unref(context->pipeline.pipeline);
      context->pipeline.pipeline = gst_pipeline_new("key-pause-again");
      Check(becomes(GST_STATE_PLAYING) && noted(), "The pipeline made again did not play under the note");
      Check(
          stopped_after_a_minute() && !noted(),
          "The note of a pause by a key kept the watchdog off a pipeline that was made again and plays");
      // A resume that does not pass resume_by_key, as the window's key R was before it asked the application.
      Check(key('p') && is(GST_STATE_PAUSED) && noted(), "The key p did not pause the pipeline that is resumed aside");
      Check(
          resume_pipeline(context.get()) && is(GST_STATE_PLAYING) && noted(),
          "A resume past resume_by_key did not play the pipeline under the note");
      Check(
          stopped_after_a_minute() && !noted(),
          "The note of a pause by a key kept the watchdog off a pipeline that a resume past resume_by_key plays");
      // A note written late by another thread, behind a resume, as the two handlers can leave one.
      std::thread([&run] { run.key_pause_active_.store(true); }).join();
      Check(is(GST_STATE_PLAYING) && noted(), "The late note was not written over a playing pipeline");
      Check(
          stopped_after_a_minute() && !noted(),
          "A note written over a playing pipeline by another thread kept the watchdog off");

      // A pipeline whose change to PAUSED is under way does not play, and a note over it holds: the stand-in
      // is given the state such a change leaves a pipeline in, and gets its own back.
      const auto under_way = [&](bool changing) {
        GstElement* pipeline = context->pipeline.pipeline;
        GST_OBJECT_LOCK(pipeline);
        GST_STATE_NEXT(pipeline) = changing ? GST_STATE_PAUSED : GST_STATE_VOID_PENDING;
        GST_STATE_PENDING(pipeline) = changing ? GST_STATE_PAUSED : GST_STATE_VOID_PENDING;
        GST_STATE_RETURN(pipeline) = changing ? GST_STATE_CHANGE_ASYNC : GST_STATE_CHANGE_SUCCESS;
        GST_OBJECT_UNLOCK(pipeline);
      };
      run.key_pause_active_.store(true);
      under_way(true);
      Check(
          is(GST_STATE_PLAYING) && held_past_a_minute() && noted(),
          "A pause by a key was forgotten while a pipeline's change of state was under way");
      under_way(false);
      Check(
          stopped_after_a_minute() && !noted(),
          "A note over a pipeline that has settled in PLAYING held the watchdog off");

      // Two pipelines, both paused by the key; one is played again past resume_by_key. The other still stands
      // paused by the operator, and the note holds.
      auto second = std::make_shared<HmApp>("key-pause-second", "", 0);
      second->pipeline.pipeline = gst_pipeline_new("key-pause-second");
      Check(
          gst_element_set_state(second->pipeline.pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_SUCCESS,
          "The second stand-in pipeline did not play");
      run.stage_app_contexts_[0] = {context, second};
      Check(
          key('p') && is(GST_STATE_PAUSED) && state_of(second) == GST_STATE_PAUSED && noted(),
          "The key p did not pause both pipelines of the stage");
      Check(
          resume_pipeline(second.get()) && state_of(second) == GST_STATE_PLAYING,
          "A resume past resume_by_key did not play the second pipeline");
      Check(
          held_past_a_minute() && noted(),
          "A pause by a key was forgotten while a pipeline of the stage still stood paused");
      Check(
          key('r') && is(GST_STATE_PLAYING) && state_of(second) == GST_STATE_PLAYING && !noted(),
          "The key r did not resume both pipelines of the stage");

      // The key p under a pause of the process. The process's pause pauses a paced pipeline itself; the key p
      // then finds it paused, and its pause is noted; the process's resume plays the pipeline and ends the
      // process's pause, and the key's note is left over a pipeline that plays. The look forgets it, and a
      // stall is stopped after its minute. The stand-in is paced as far as the process's pause asks: it has
      // the owner of a paced playback, on a pad of no element.
      auto paced = std::make_shared<HmApp>("key-pause-paced", "", 0);
      paced->pipeline.pipeline = gst_pipeline_new("key-pause-paced");
      GstPad* ingress = GST_PAD(gst_object_ref_sink(gst_pad_new("ingress", GST_PAD_SRC)));
      Check(
          hm::gst::PacedPlayback::Create(
              paced->pipeline.pipeline, ingress, {20000, 5000, 0, 128, 200 * GST_MSECOND, 1, 4096, 2, GST_SECOND}) !=
                  nullptr &&
              gst_element_set_state(paced->pipeline.pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_SUCCESS,
          "The paced stand-in pipeline was not made, or did not play");
      run.stage_app_contexts_[0] = {paced};
      Check(
          run.handle_runtime_command_line("process-pause 3") && run.process_pause_active_ &&
              state_of(paced) == GST_STATE_PAUSED && !noted(),
          "A pause of the process did not pause the paced pipeline");
      Check(
          key('p') && state_of(paced) == GST_STATE_PAUSED && noted(),
          "The key p under a pause of the process was not noted");
      Check(
          held_past_a_minute() && noted(),
          "A limited run was stopped while its process stood paused with the key p's note beside it");
      Check(
          run.handle_runtime_command_line("process-resume 3") && !run.process_pause_active_ &&
              state_of(paced) == GST_STATE_PLAYING && noted(),
          "The resume of the process did not play the paced pipeline under the key's note");
      Check(
          stopped_after_a_minute() && !noted(),
          "A key p's note taken under a pause of the process kept the watchdog off the pipeline its resume plays");

      // A resume started each pipeline's rate measurement again, on a timer of the default context that holds
      // the context's own structure. Nothing here runs that context; the timers are taken away all the same.
      pause_perf_measurement(&context->perf_struct);
      pause_perf_measurement(&second->perf_struct);
      pause_perf_measurement(&paced->perf_struct);
      run.stage_app_contexts_.clear();
      for (const auto& of : {context, second, paced}) {
        gst_element_set_state(of->pipeline.pipeline, GST_STATE_NULL);
        gst_object_unref(of->pipeline.pipeline);
        of->pipeline.pipeline = nullptr;
      }
      gst_object_unref(ingress);
    }
    if (stdin_before >= 0) {
      dup2(stdin_before, STDIN_FILENO);
      close(stdin_before);
    }
    close(ends[0]);
    close(ends[1]);
  }

  // The watchdog's minute and the stage's loop, made as run() makes them: createMainLoop, which arms the
  // watchdog and then pauses each pipeline for its models, where a detector's missing engine is built for
  // minutes, and playPipelines, whose loop has the timer that looks. The minute is of the loop's time. A run
  // that comes to its loop with its minute long gone plays on: here until its operator's q. The minute is
  // spent twice there: before playPipelines, as in the pause for the models, and inside it where it prints
  // its runtime commands, which is the one place a case can act from inside it. By the code that print stands
  // behind the pipelines' start, where an engine is built on a device that gets no such pause, and ahead of
  // the loop; the case starts no pipeline, so what it holds is that the minute starts over behind the print.
  // A minute that goes by while the loop runs still stops the run, at the timer's next look. So it does where
  // an earlier loop left a pause by a key noted and a pipeline of this stage stands paused that no key
  // paused: playPipelines forgets the note where it has started the stage's pipelines. It forgets it there
  // and not where the loop starts: a window the application made takes its keys from createMainLoop on, and a
  // pause by its key between the pipelines' start and the loop's is the operator's, which the loop respects.
  // And a run that comes to its loop with a watchdog that is not armed, as the detection benchmark and a
  // player scan do, is not armed by the loop's start: its first observation arms it. The stage has one
  // context, which keeps its loop turning; it has no pipeline, or a stand-in with no element whose state the
  // case sets, and playPipelines is given no pipeline to start.
  void CheckWatchdogAndLoop() {
    using Clock = std::chrono::steady_clock;
    const int stdin_before = dup(STDIN_FILENO);
    int ends[2];
    Check(pipe(ends) == 0 && dup2(ends[0], STDIN_FILENO) == STDIN_FILENO, "Could not put stdin on a pipe");
    // What the test does from inside a loop, on the loop's own thread, and what came of it.
    struct Turn {
      PipelineApplication* stage;
      int input;
      bool looked = false, armed = false, minute_gone = false, plays_on = false, gave_up = false;
    };
    // Half a second into the loop, which is more than the 0.4 s between two looks of its timer: whether the
    // watchdog is armed by then, one more look, and then, for a run that is still playing, the operator's q.
    const GSourceFunc look_then_quit = [](gpointer data) -> gboolean {
      auto* turn = static_cast<Turn*>(data);
      turn->looked = true;
      {
        std::lock_guard<std::mutex> lock(turn->stage->playback_timing_mu_);
        turn->armed = turn->stage->timed_run_last_progress_wall_ != Clock::time_point{};
      }
      const char q = 'q';
      turn->plays_on = turn->stage->check_for_interrupt() && write(turn->input, &q, 1) == 1;
      return G_SOURCE_REMOVE;
    };
    // A minute goes by with no picture, while the loop runs.
    const GSourceFunc minute_goes_by = [](gpointer data) -> gboolean {
      auto* turn = static_cast<Turn*>(data);
      turn->minute_gone = true;
      std::lock_guard<std::mutex> lock(turn->stage->playback_timing_mu_);
      turn->stage->timed_run_last_progress_wall_ = Clock::now() - std::chrono::seconds(61);
      return G_SOURCE_REMOVE;
    };
    // Nothing of the stage ended its loop in twenty seconds.
    const GSourceFunc give_up = [](gpointer data) -> gboolean {
      auto* turn = static_cast<Turn*>(data);
      turn->gave_up = true;
      g_main_loop_quit(turn->stage->main_loop_);
      return G_SOURCE_REMOVE;
    };
    struct Case {
      // The minute is spent before playPipelines and again behind its printed runtime commands.
      bool minute_gone_before_loop;
      // An earlier loop left a pause by a key noted; this stage's pipeline stands paused, and no key paused it.
      bool key_pause_left;
      // A key pauses the stage's pipeline between the pipelines' start and the loop's, as a key of the
      // application's window can.
      bool key_pause_at_start;
      // The run is the detection benchmark, whose watchdog createMainLoop leaves unarmed.
      bool unarmed;
      const char* failed;
    };
    const Case cases[] = {
        {true,
         false,
         false,
         false,
         "A limited run whose minute went by before its loop began was stopped for making no progress"},
        {false,
         false,
         false,
         false,
         "A limited run was not stopped after a minute without progress while its loop ran"},
        {false,
         true,
         false,
         false,
         "A pause by a key that an earlier loop left kept the watchdog off a stage whose loop began"},
        {false,
         false,
         true,
         false,
         "A pause by a key between the pipelines' start and the loop's start was forgotten where the loop began"},
        {false, false, false, true, "The start of a stage's loop armed a watchdog that was not armed"},
    };
    for (const Case& test : cases) {
      PipelineApplication stage;
      stage.time_limit_ns_ = 5 * GST_SECOND;
      stage.benchmark_detection_ = test.unarmed;
      auto context = std::make_shared<HmApp>("watchdog-loop", "", 0);
      stage.stage_app_contexts_[0] = {context};
      if (test.key_pause_left || test.key_pause_at_start) {
        context->pipeline.pipeline = gst_pipeline_new("watchdog-loop");
        Check(
            gst_element_set_state(
                context->pipeline.pipeline, test.key_pause_left ? GST_STATE_PAUSED : GST_STATE_PLAYING) ==
                GST_STATE_CHANGE_SUCCESS,
            "The stage's stand-in pipeline did not take its state");
      }
      std::vector<std::shared_ptr<HmApp>> nothing_to_start;
      std::map<int, guintptr> windows;
      {
        // The stage's cleanup runs when this goes out of scope, before the application does.
        CleanupStack cleanup;
        Check(
            stage.createMainLoop(nothing_to_start, windows, cleanup).ok(),
            "A stage without a pipeline did not make its loop");
        Check(
            (stage.timed_run_last_progress_wall_ != Clock::time_point{}) != test.unarmed,
            test.unarmed ? "createMainLoop armed the detection benchmark's watchdog before its first frame"
                         : "createMainLoop did not arm a limited run's watchdog");
        stage.key_pause_active_ = test.key_pause_left;
        // What the case does from inside playPipelines, where it prints its runtime commands.
        const bool acts_inside = test.minute_gone_before_loop || test.key_pause_at_start;
        bool acted_inside = false;
        if (test.minute_gone_before_loop) {
          stage.timed_run_last_progress_wall_ = Clock::now() - std::chrono::seconds(61);
          at_runtime_commands = [&] {
            std::lock_guard<std::mutex> lock(stage.playback_timing_mu_);
            stage.timed_run_last_progress_wall_ = Clock::now() - std::chrono::seconds(61);
            acted_inside = true;
          };
        } else if (test.key_pause_at_start) {
          at_runtime_commands = [&] {
            stage.pause_by_key();
            acted_inside = true;
          };
        }
        Turn turn{&stage, ends[1]};
        // A case in which the minute goes by while the loop runs lets it go by a tenth of a second in; a
        // case that is to play on looks once more at half a second and then has its operator's q. The
        // unarmed run is given no time: its watchdog is left as the application left it.
        const bool plays_on = acts_inside || test.unarmed;
        const guint minute =
            test.minute_gone_before_loop || test.unarmed ? 0 : g_timeout_add(100, minute_goes_by, &turn);
        const guint look = plays_on ? g_timeout_add(500, look_then_quit, &turn) : 0;
        const guint guard = g_timeout_add_seconds(20, give_up, &turn);
        errors.clear();
        const absl::Status played = stage.playPipelines(nothing_to_start, cleanup);
        at_runtime_commands = nullptr;
        Check(
            acted_inside == acts_inside,
            "playPipelines did not print its runtime commands, which is where a case acts from inside it");
        if (minute && !turn.minute_gone)
          g_source_remove(minute);
        if (look && !turn.looked)
          g_source_remove(look);
        if (!turn.gave_up)
          g_source_remove(guard);
        // A key that no loop took is not left for the next one.
        for (char left = 0; stage.read_stdin_char(&left);) {
        }
        const bool stopped_by_watchdog = errors.find("Timed run saw no video-time progress") != std::string::npos;
        const bool noted = stage.key_pause_active_.load();
        Check(
            plays_on ? !stopped_by_watchdog && turn.looked && turn.plays_on && turn.armed != test.unarmed &&
                    noted == test.key_pause_at_start && turn.minute_gone == test.key_pause_at_start
                     : stopped_by_watchdog && turn.minute_gone && !turn.gave_up && !noted,
            test.failed);
        Check(played.ok() && stage.quit_ && !turn.gave_up, "A stage's loop was not ended by its own run");
        stage.stage_app_contexts_.clear();
      }
      if (context->pipeline.pipeline) {
        gst_element_set_state(context->pipeline.pipeline, GST_STATE_NULL);
        gst_object_unref(context->pipeline.pipeline);
        context->pipeline.pipeline = nullptr;
      }
    }
    if (stdin_before >= 0) {
      dup2(stdin_before, STDIN_FILENO);
      close(stdin_before);
    }
    close(ends[0]);
    close(ends[1]);
  }

  void Run() {
    CheckTimedRun();
    CheckKeyPause();
    CheckWatchdogAndLoop();
    CheckOwnershipCancellation();
    CheckStopObserver();
    CheckInterruptAfterDestruction();
    CheckInterruptedInputPoll();
    CheckSamplerStopsRun();
    Check(Admitted(), "Completed Calibration browser playback cannot seek");
    output.clear();
    application.publish_web_preview_capability();
    Check(
        output.find("HSTREAM_PREVIEW_PRESENTATION ") != std::string::npos &&
            output.find("\"seek\":true") != std::string::npos,
        "Completed Calibration did not advertise seek support");
    application.stitching_calibration_only_ = false;
    Check(Admitted(), "Program browser playback cannot seek");
    application.stitching_calibration_only_ = true;
    context->config.multi_source_config[0].type = NV_DS_SOURCE_URI;
    Check(Admitted(), "Single-file Calibration playback cannot seek");
    context->config.multi_source_config[0].type = NV_DS_SOURCE_CAMERA_V4L2;
    Check(!Admitted(), "Live source admitted a browser seek");
    context->config.multi_source_config[0].type = NV_DS_SOURCE_URI_MULTIPLE;
    context->config.multi_source_config[0].enable = FALSE;
    Check(!Admitted(), "Missing file source admitted a browser seek");
    context->config.multi_source_config[0].enable = TRUE;

    for (const auto type :
         {NV_DS_SINK_ENCODE_FILE,
          NV_DS_SINK_ENCODE_STITCHED_FILE,
          NV_DS_SINK_ENCODE_PROGRAM_4K_FILE,
          NV_DS_SINK_UDPSINK}) {
      application.enabled_sink_types_[0].insert(type);
      Check(!Admitted(), "Requested archive/network sink admitted a browser seek");
      application.enabled_sink_types_[0].erase(type);
      context->config.num_sink_sub_bins = 2;
      context->config.sink_bin_sub_bin_config[1].enable = TRUE;
      context->config.sink_bin_sub_bin_config[1].type = type;
      Check(!Admitted(), "Active archive/network sink admitted a browser seek");
      context->config.num_sink_sub_bins = 1;
    }
    context->config.sink_bin_sub_bin_config[0].enable = FALSE;
    Check(!Admitted(), "No active preview sink admitted a browser seek");
    context->config.sink_bin_sub_bin_config[0].enable = TRUE;
    context->config.dsplaytracker_config.enable = TRUE;
    for (const auto name : {"telemetry-csv-dir", "telemetry-db-dir", "telemetry_csv_dir", "telemetry_db_dir"}) {
      context->config.dsplaytracker_config.private_properties = {{name, "/unused/test-telemetry"}};
      Check(!Admitted(), "Active telemetry admitted a browser seek");
    }
    context->config.dsplaytracker_config.private_properties.clear();
    context->config.dsplaytracker_config.enable = FALSE;
    application.stage_app_contexts_[0].push_back(context);
    Check(!Admitted(), "Multiple pipelines admitted a browser seek");
    application.stage_app_contexts_[0].pop_back();
    application.web_preview_run_id_.clear();
    Check(!Admitted(), "Unowned WebRTC sink admitted a browser seek");
    application.web_preview_run_id_ = "01234567-89ab-cdef-0123-456789abcdef";
    Check(Admitted(), "Calibration admission did not recover after rejected states");

    // Without a browser's session a seek runs under the sinks that draw on a display, and under no other.
    application.web_preview_run_id_.clear();
    const std::pair<NvDsSinkType, bool> kinds[] = {
        {NV_DS_SINK_FAKE, false},
#if defined(IS_TEGRA)
        {NV_DS_SINK_RENDER_3D, true},
#else
        {NV_DS_SINK_RENDER_EGL, true},
#endif
        {NV_DS_SINK_RENDER_DRM, true},
        {NV_DS_SINK_WEBRTC, false},
        {NV_DS_SINK_ENCODE_FILE, false},
    };
    for (const auto& [type, draws] : kinds) {
      application.enabled_sink_types_ = {{type}};
      context->config.sink_bin_sub_bin_config[0].type = type;
      Check(
          Admitted() == draws,
          draws ? "A sink that draws refused a seek" : "A sink that does not draw admitted a seek");
    }
    // A requested sink that draws does not admit a seek beside an enabled one that does not.
    application.enabled_sink_types_ = {{NV_DS_SINK_RENDER_DRM}};
    context->config.sink_bin_sub_bin_config[0].type = NV_DS_SINK_FAKE;
    Check(!Admitted(), "An enabled discard sink admitted a seek");
    application.enabled_sink_types_ = {{NV_DS_SINK_WEBRTC}};
    context->config.sink_bin_sub_bin_config[0].type = NV_DS_SINK_WEBRTC;
    application.web_preview_run_id_ = "01234567-89ab-cdef-0123-456789abcdef";
    Check(Admitted(), "A browser's session did not admit a seek again");

    application.stitch_frame_calibration_active_.store(true);
    output.clear();
    Check(!application.seek_runtime(1000000000, 7), "Seek during active calibration succeeded");
    Check(
        output.find("status=rejected generation=7 reason=stitching-calibration-active") != std::string::npos,
        "Active calibration was not rejected before graph mutation");
    Check(
        !application.runtime_seek_pending_ && !application.runtime_seek_recreation_active_.load(),
        "Rejected seek scheduled graph reconstruction");
  }
};

int main() {
  // Whatever the caller left in the mask, the interrupt check needs SIGINT delivered.
  sigset_t interrupt;
  sigemptyset(&interrupt);
  sigaddset(&interrupt, SIGINT);
  pthread_sigmask(SIG_UNBLOCK, &interrupt, nullptr);
  gst_init(nullptr, nullptr);
  g_set_print_handler(Capture);
  g_set_printerr_handler(CaptureErrors);
  try {
    PipelineSeekAdmissionTestAccess fixture;
    fixture.Run();
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  return 0;
}
