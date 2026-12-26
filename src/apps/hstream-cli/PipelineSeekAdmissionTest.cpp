#include <unistd.h>
#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/common/Status.h"
#include "src/apps/hstream-cli/PipelineApp.h"
#include "src/apps/hstream-cli/WebPreviewSession.h"

#include <signal.h>
#include <sys/select.h>
#include <cerrno>
#include <iostream>
#include <stdexcept>

namespace {
void Check(bool value, const char* message) {
  if (!value)
    throw std::runtime_error(message);
}
std::string output;
void Capture(const gchar* text) {
  output += text;
}
// Makes this thread's next select() answer as the kernel does when a signal handler runs during the call.
thread_local bool interrupt_next_poll = false;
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

  void Run() {
    CheckOwnershipCancellation();
    CheckInterruptAfterDestruction();
    CheckInterruptedInputPoll();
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
  try {
    PipelineSeekAdmissionTestAccess fixture;
    fixture.Run();
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  return 0;
}
