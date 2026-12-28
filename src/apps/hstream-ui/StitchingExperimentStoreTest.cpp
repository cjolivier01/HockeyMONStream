#include "src/apps/hstream-ui/StitchingExperimentStore.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"

namespace fs = std::filesystem;
using namespace hm::stitching;

namespace {

bool expect(bool condition, const std::string& message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

void write_file(const fs::path& path, const std::string& text) {
  fs::create_directories(path.parent_path());
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output << text;
  output.close();
  if (!output)
    throw std::runtime_error("Cannot write fixture " + path.string());
}

std::string read_file(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input)
    throw std::runtime_error("Cannot read fixture " + path.string());
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

StitchingExperimentStore open_store(const fs::path& game) {
  fs::create_directories(game);
  auto store = OpenStitchingExperimentStore(game);
  if (!store.ok())
    throw std::runtime_error(store.status().ToString());
  return *store;
}

StoredStitchingExperiment make_record(
    const StitchingExperimentStore& store,
    const std::string& session,
    int sequence,
    int count = 2,
    const std::string& reference = "00:00:10") {
  StoredStitchingExperiment record;
  record.workspace.root = store.directory / "sessions" / session;
  record.workspace.game_id = "candidate-" + std::to_string(sequence);
  record.workspace.game_directory = record.workspace.root / record.workspace.game_id;
  record.workspace.invalidation_id = session + "-owner-" + std::to_string(sequence);
  record.workspace.settings = {
      30 + sequence, count, reference, std::array<double, 3>{0, 1.23456789123, -2.34567891234}};
  record.state = "queued";
  record.sequence = sequence;
  fs::create_directories(record.workspace.game_directory);
  YAML::Node config;
  config["stitching"]["calibration_frame_count"] = count;
  config["stitching"]["stitch_frame_time"] = reference;
  auto calibration = config["hstream_ui"]["stitching_calibration"];
  calibration["invalidation_id"] = record.workspace.invalidation_id;
  calibration["control_points"] = record.workspace.settings.control_points;
  calibration["frame_count"] = count;
  calibration["status"] = "pending";
  write_file(record.workspace.game_directory / "_hockeymon/config.yaml", YAML::Dump(config));
  return record;
}

PlayerFrameSelectionPlan make_plan(const fs::path& root, int count, uint64_t anchor_ns = 10 * kPlayerFrameSecond) {
  PlayerFrameSelectionPlan plan;
  plan.settings.frame_count = count;
  plan.context = {
      {"source_context", "frozen-camera-chapters-offsets"},
      {"baseline_generation", "baseline"},
      {"output_generation", "output"},
      {"detector_identity", "detector"},
      {"rink_mask_sha256", "mask-sha"},
      {"rink_mask_revision", "output:authority"},
      {"fieldmask_settings", "existing-program-mask-settings"},
      {"output_rotation_degrees", "0"},
      {"decode_anchor_ns", std::to_string(anchor_ns)}};
  for (const char* role : {"left", "right"}) {
    const fs::path path = root / (std::string(role) + ".mp4");
    if (!fs::exists(path))
      write_file(path, "camera-source-fixture");
    auto bound = BindPlayerFrameSource(path);
    if (!bound.ok())
      throw std::runtime_error(bound.status().ToString());
    plan.sources.push_back(*bound);
  }
  for (int index = 0; index < count; ++index) {
    PlayerFrameObservation observation;
    observation.pair.timeline_pts_ns = anchor_ns + index * 2 * kPlayerFrameSecond;
    for (size_t camera = 0; camera < 2; ++camera)
      observation.pair.cameras[camera] = {
          plan.sources[camera].path,
          observation.pair.timeline_pts_ns + camera * 100,
          static_cast<uint32_t>(camera),
          static_cast<uint64_t>(300 + index * 60)};
    if (index > 0) {
      observation.eligible_people = 1;
      observation.size_band_counts[0] = 1;
      observation.coverage = {static_cast<uint16_t>(index)};
      observation.quality = 0.9;
    }
    plan.selected.push_back(observation);
  }
  auto hash = PlayerFrameSelectionFingerprint(plan);
  if (!hash.ok())
    throw std::runtime_error(hash.status().ToString());
  plan.fingerprint = *hash;
  return plan;
}

void install_plan(StoredStitchingExperiment& record, const PlayerFrameSelectionPlan& plan) {
  const auto path = record.workspace.game_directory / "_hockeymon/config.yaml";
  auto config = YAML::Load(read_file(path));
  config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(plan);
  write_file(path, YAML::Dump(config));
  record.selection_fingerprint = plan.fingerprint;
}

bool workflow_references(const fs::path& root) {
  auto store = open_store(root / "workflow-references");
  auto record = make_record(store, "session", 1);
  record.source_config_revision = std::string(64, 'a');
  bool ok = expect(SaveStitchingExperiment(store, record).ok(), "save original workflow candidate");
  const auto original = record.workspace;
  record.workflow_id = "workflow-test";
  record.workflow_directory = store.game_directory / "_hockeymon/workflows" / record.workflow_id;
  record.workflow_active = true;
  fs::create_directories(record.workflow_directory);
  ok &= expect(!SaveStitchingExperiment(store, record).ok(), "workflow rows require durable admission");
  auto owner = hm::game_operation::LocalOwner("workflow", record.workflow_id, "workflow-test-token");
  owner.workflow_directory = record.workflow_directory.string();
  {
    auto admission = hm::game_operation::Lock::Acquire(store.game_directory);
    if (!admission.ok())
      throw std::runtime_error(admission.status().ToString());
    ok &= expect((*admission)->Claim(owner).ok(), "claim workflow game");
  }
  hm::game_operation::RegisterAuthorization(store.game_directory, owner.token);
  ok &= expect(SaveStitchingExperiment(store, record).ok(), "bind row to admitted workflow");
  auto selected = record.workspace;
  selected.root = record.workflow_directory / "attempts/materialize/workspace";
  selected.game_directory = selected.root / selected.game_id;
  write_file(
      selected.game_directory / "_hockeymon/config.yaml",
      read_file(original.game_directory / "_hockeymon/config.yaml"));
  auto selected_record = record;
  selected_record.workspace = selected;
  install_plan(selected_record, make_plan(store.game_directory, 2));
  record.selection_workspace = selected;
  record.selection_attempt_id = "materialize";
  record.selection_fingerprint = selected_record.selection_fingerprint;
  record.state = "frozen";
  ok &=
      expect(SaveStitchingExperiment(store, record, true).ok(), "adopt retained selection under original catalog key");
  record.state = "failed";
  ok &= expect(SaveStitchingExperiment(store, record).ok(), "failed solve retains successful materialization");
  const auto catalog = LoadStitchingExperimentStore(store);
  ok &= expect(
      catalog.ok() && catalog->experiments.size() == 1 &&
          catalog->experiments.front().workspace.game_directory == original.game_directory &&
          ResolvedStitchingExperimentWorkspace(catalog->experiments.front()).game_directory ==
              selected.game_directory &&
          catalog->selected_by_count.at(2) ==
              original.game_directory.lexically_relative(store.directory).generic_string(),
      "restored remote selection preserves immutable catalog identity and count reuse");
  auto replaced = record;
  replaced.selection_attempt_id = "another";
  ok &= expect(!SaveStitchingExperiment(store, replaced).ok(), "adopted selection cannot be replaced");
  ok &= expect(!DiscardStitchingExperimentStore(store).ok(), "active remote rows prevent discard");
  {
    auto admission = hm::game_operation::Lock::Acquire(store.game_directory);
    ok &= expect(
        admission.ok() && (*admission)->RequestCancel(owner.token, owner.revision).ok(),
        "cancel uses the same game lock as adoption");
  }
  ok &= expect(!SaveStitchingExperiment(store, record).ok(), "cancellation fences subsequent active-row adoption");
  record.workflow_active = false;
  ok &= expect(
      SaveStitchingExperiment(store, record).ok(), "cancelled supervisor may retire row without losing selection");
  {
    auto admission = hm::game_operation::Lock::Acquire(store.game_directory);
    ok &= expect(
        admission.ok() && (*admission)->Release(owner.token, owner.revision + 1, true).ok(),
        "retired workflow releases exact admission revision");
  }
  hm::game_operation::ForgetAuthorization(store.game_directory, owner.token);
  const auto restored = LoadStitchingExperimentStore(store);
  ok &= expect(
      restored.ok() && !restored->experiments.front().workflow_active &&
          ResolvedStitchingExperimentWorkspace(restored->experiments.front()).game_directory == selected.game_directory,
      "selection remains inspectable after workflow admission release");
  auto variant = make_record(store, "later-session", 1);
  variant.source_config_revision = std::string(64, 'b');
  ok &= expect(SaveStitchingExperiment(store, variant).ok(), "queue a variant from the updated main config");
  const auto reuse =
      ReserveStitchingExperimentFrameCount(store, 2, 10 * kPlayerFrameSecond, variant.workspace, "new-scan");
  ok &= expect(
      reuse.ok() && reuse->has_value() && (**reuse).workspace.game_directory == original.game_directory &&
          ResolvedStitchingExperimentWorkspace(**reuse).game_directory == selected.game_directory &&
          (**reuse).selection_fingerprint == selected_record.selection_fingerprint,
      "a new variant must receive retained workflow frames under their original catalog key");
  return ok;
}

bool workflow_preview(const fs::path& root) {
  auto store = open_store(root / "workflow-preview");
  auto record = make_record(store, "session", 1);
  bool ok = expect(SaveStitchingExperiment(store, record).ok(), "save preview candidate");
  record.workflow_id = "completed-workflow";
  record.workflow_directory = store.game_directory / "_hockeymon/workflows" / record.workflow_id;
  record.workflow_active = true;
  fs::create_directories(record.workflow_directory);
  auto owner = hm::game_operation::LocalOwner("workflow", record.workflow_id, "workflow-preview-token");
  owner.workflow_directory = record.workflow_directory.string();
  {
    auto lock = hm::game_operation::Lock::Acquire(store.game_directory);
    ok &= expect(lock.ok() && (*lock)->Claim(owner).ok(), "claim preview fixture workflow");
  }
  hm::game_operation::RegisterAuthorization(store.game_directory, owner.token);
  auto result = record.workspace;
  result.root = record.workflow_directory / "attempts/solve/workspace";
  result.game_directory = result.root / result.game_id;
  write_file(
      result.game_directory / "_hockeymon/config.yaml",
      read_file(record.workspace.game_directory / "_hockeymon/config.yaml"));
  record.result_workspace = result;
  record.result_attempt_id = "solve";
  record.artifact_generation_id = "completed-generation";
  record.state = "complete";
  ok &= expect(SaveStitchingExperiment(store, record).ok(), "adopt completed workflow calibration");
  ok &= expect(
      !RecordStitchingExperimentPreview(store, record, 0, "preview").ok(),
      "active workflow cannot start local preview");
  ok &= expect(
      !MarkStitchingExperimentProcessStopped(store, record, "").ok(),
      "local PID proof cannot retire workflow ownership");
  record.workflow_active = false;
  ok &= expect(SaveStitchingExperiment(store, record).ok(), "retire completed workflow");
  {
    auto lock = hm::game_operation::Lock::Acquire(store.game_directory);
    ok &= expect(lock.ok() && (*lock)->Release(owner.token, owner.revision, true).ok(), "release completed workflow");
  }
  hm::game_operation::ForgetAuthorization(store.game_directory, owner.token);
  ok &= expect(
      !RecordStitchingExperimentPreview(store, record, 0, "preview").ok(), "preview requires durable local admission");
  owner = hm::game_operation::LocalOwner("experiment", "local-preview", "local-preview-token");
  {
    auto lock = hm::game_operation::Lock::Acquire(store.game_directory);
    ok &= expect(lock.ok() && (*lock)->Claim(owner).ok(), "claim local preview");
  }
  hm::game_operation::RegisterAuthorization(store.game_directory, owner.token);
  auto stale = record;
  record.state = "failed";
  record.failure = "must not alter scientific state";
  record.artifact_generation_id = "forged";
  record.result_attempt_id = "forged";
  ok &= expect(
      RecordStitchingExperimentPreview(store, record, 0, "preview").ok(),
      "completed workflow records pending local preview intent");
  ok &= expect(
      record.state == "complete" && record.failure.empty() && record.artifact_generation_id == "completed-generation" &&
          record.result_attempt_id == "solve",
      "preview updates only process ownership and preserves canonical scientific state");
  ok &= expect(!RecordStitchingExperimentPreview(store, stale, 42, "preview").ok(), "stale preview revision rejected");
  ok &= expect(!RecordStitchingExperimentPreview(store, record, 42, "other").ok(), "different preview token rejected");
  ok &= expect(RecordStitchingExperimentPreview(store, record, 42, "preview").ok(), "record started preview session");
  ok &= expect(!RecordStitchingExperimentPreview(store, record, 43, "preview").ok(), "different preview PID rejected");
  ok &= expect(!SaveStitchingExperiment(store, record).ok(), "generic workflow mutation still requires supervisor");
  ok &= expect(
      !DiscardStitchingExperimentStore(store).ok() &&
          !RemoveStitchingExperiments(
               store, {record.workspace.game_directory.lexically_relative(store.directory).generic_string()})
               .ok(),
      "active local preview prevents discard and removal");
  ok &= expect(
      !RecordStitchingExperimentPreview(store, record, 43, "preview", true).ok(),
      "shutdown proof must match exact local preview");
  ok &=
      expect(RecordStitchingExperimentPreview(store, record, 42, "preview", true).ok(), "retire exact stopped preview");
  ok &= expect(
      record.process_session_id == 0 && record.process_token.empty() && !record.workflow_active &&
          record.workflow_id == "completed-workflow" && record.state == "complete" &&
          record.result_workspace->game_directory == result.game_directory &&
          record.artifact_generation_id == "completed-generation",
      "preview shutdown retains immutable completed workflow result");
  {
    auto lock = hm::game_operation::Lock::Acquire(store.game_directory);
    ok &= expect(lock.ok() && (*lock)->Release(owner.token, owner.revision, true).ok(), "release local preview");
  }
  hm::game_operation::ForgetAuthorization(store.game_directory, owner.token);
  return ok;
}

struct InterruptCleanup {
  std::string previous;
  bool was_set{false};
  InterruptCleanup() {
    if (const char* value = std::getenv("HM_TEST_TRANSACTION_CLEANUP_INTERRUPT_AFTER_ENTRY")) {
      previous = value;
      was_set = true;
    }
    if (::setenv("HM_TEST_TRANSACTION_CLEANUP_INTERRUPT_AFTER_ENTRY", "1", 1) != 0)
      throw std::runtime_error("Cannot enable cleanup interruption fixture");
  }
  ~InterruptCleanup() {
    if (was_set)
      ::setenv("HM_TEST_TRANSACTION_CLEANUP_INTERRUPT_AFTER_ENTRY", previous.c_str(), 1);
    else
      ::unsetenv("HM_TEST_TRANSACTION_CLEANUP_INTERRUPT_AFTER_ENTRY");
  }
};

bool failed_attempt_removal(const fs::path& root) {
  bool ok = true;
  for (bool frozen : {false, true}) {
    auto store = open_store(root / (frozen ? "failed-frozen-removal" : "failed-reserved-removal"));
    auto owner = make_record(store, "session", 1);
    owner.reservation_token = "failed-owner";
    const auto reserved = ReserveStitchingExperimentFrameCount(
        store, 2, 10 * kPlayerFrameSecond, owner.workspace, owner.reservation_token);
    ok &= expect(reserved.ok() && !reserved->has_value(), "reserve failed-removal fixture");
    if (frozen)
      install_plan(owner, make_plan(store.game_directory, 2));
    owner.state = frozen ? "frozen" : "failed";
    ok &= expect(SaveStitchingExperiment(store, owner, frozen).ok(), "save stopped failed attempt");
    const auto key = owner.workspace.game_directory.lexically_relative(store.directory).generic_string();
    write_file(store.game_directory / "_hockeymon/config.yaml", "main sentinel");
    fs::create_directory_symlink(store.game_directory, owner.workspace.game_directory / "linked-main");
    write_file(owner.workspace.game_directory / "runner.log", "failed runner");
    ok &= expect(
        RemoveStitchingExperiments(store, {key}).ok() && !fs::exists(owner.workspace.game_directory) &&
            read_file(store.game_directory / "_hockeymon/config.yaml") == "main sentinel",
        "failed removal deletes private files without following media links into main");
    const auto loaded = LoadStitchingExperimentStore(store);
    ok &= expect(
        loaded.ok() && loaded->experiments.empty() && loaded->selected_by_count.empty() &&
            loaded->retained_by_count.empty(),
        "failed removal forgets frozen selections as well as history");
    auto fresh = make_record(store, "fresh", 1);
    const auto retry =
        ReserveStitchingExperimentFrameCount(store, 2, 10 * kPlayerFrameSecond, fresh.workspace, "new-attempt");
    ok &= expect(retry.ok() && !retry->has_value(), "removed attempts cannot block a new selection of that count");
    fresh.state = "quarantined";
    fresh.reservation_token = "new-attempt";
    ok &= expect(SaveStitchingExperiment(store, fresh).ok(), "save unconfirmed process ownership");
    ok &= expect(
        !RemoveStitchingExperiments(
             store, {fresh.workspace.game_directory.lexically_relative(store.directory).generic_string()})
                .ok() &&
            fs::exists(fresh.workspace.game_directory),
        "removal must reject quarantined attempts even without a recorded PID");
  }
  return ok;
}

bool completed_result_removal(const fs::path& root) {
  bool ok = true;
  auto store = open_store(root / "completed-removal");
  auto owner = make_record(store, "owner-session", 1);
  const auto key = [&](const StoredStitchingExperiment& record) {
    return record.workspace.game_directory.lexically_relative(store.directory).generic_string();
  };
  owner.reservation_token = "complete-owner";
  const auto reserved =
      ReserveStitchingExperimentFrameCount(store, 2, 10 * kPlayerFrameSecond, owner.workspace, owner.reservation_token);
  ok &= expect(reserved.ok() && !reserved->has_value(), "reserve completed selection owner");
  ok &= expect(SaveStitchingExperiment(store, owner).ok(), "save queued selection owner before completion");
  install_plan(owner, make_plan(store.game_directory, 2));
  owner.state = "complete";
  owner.artifact_generation_id = "completed-generation";
  ok &= expect(SaveStitchingExperiment(store, owner, true).ok(), "publish completed selection owner");
  const auto completed_index = read_file(store.directory / "index.yaml");
  ok &= expect(
      !RemoveStitchingExperiments(store, {key(owner)}).ok() &&
          read_file(store.directory / "index.yaml") == completed_index && fs::exists(owner.workspace.game_directory),
      "stale queued handles cannot remove newly completed results without confirmation");
  auto child = make_record(store, "child-session", 1);
  child.state = "complete";
  child.artifact_generation_id = "child-generation";
  child.selection_owner_sequence = owner.sequence;
  child.selection_owner_workspace_key = key(owner);
  auto unrelated = make_record(store, "unrelated-session", 1, 3);
  unrelated.state = "complete";
  unrelated.artifact_generation_id = "unrelated-generation";
  ok &= expect(
      SaveStitchingExperiment(store, child).ok() && SaveStitchingExperiment(store, unrelated).ok(),
      "save completed dependent and unrelated result");
  const auto original = read_file(store.directory / "index.yaml");
  ok &= expect(
      !RemoveStitchingExperiments(store, {key(owner)}, true).ok() &&
          read_file(store.directory / "index.yaml") == original && fs::exists(owner.workspace.game_directory),
      "completed removal must preserve a surviving dependent's inputs");
  for (int64_t session_id : {0, 12345}) {
    child.process_session_id = session_id;
    child.process_token = "preview-intent";
    ok &= expect(SaveStitchingExperiment(store, child).ok(), "save completed preview ownership");
    const auto active = read_file(store.directory / "index.yaml");
    ok &= expect(
        !RemoveStitchingExperiments(store, {key(owner), key(child)}, true).ok() &&
            read_file(store.directory / "index.yaml") == active && fs::exists(child.workspace.game_directory),
        "preview intent or an active process prevents completed deletion");
  }
  child.process_session_id = 0;
  child.process_token.clear();
  ok &= expect(SaveStitchingExperiment(store, child).ok(), "release preview ownership");
  write_file(store.game_directory / "_hockeymon/config.yaml", "main calibration sentinel");
  fs::create_directories(store.game_directory / "_hockeymon/player-frame-inputs");
  write_file(store.game_directory / "_hockeymon/player-frame-inputs" / "promoted.png", "promoted input sentinel");
  fs::create_directory_symlink(store.game_directory, owner.workspace.game_directory / "linked-main");
  write_file(owner.workspace.game_directory / "runner.log", "completed runner");
  ok &= expect(
      RemoveStitchingExperiments(store, {key(owner), key(child)}, true).ok() &&
          !fs::exists(owner.workspace.game_directory) && !fs::exists(child.workspace.game_directory) &&
          fs::exists(unrelated.workspace.game_directory) &&
          read_file(store.game_directory / "_hockeymon/config.yaml") == "main calibration sentinel" &&
          read_file(store.game_directory / "_hockeymon/player-frame-inputs" / "promoted.png") ==
              "promoted input sentinel",
      "completed cascade removes only owned results and preserves main's promoted inputs");
  const auto loaded = LoadStitchingExperimentStore(store);
  ok &= expect(
      loaded.ok() && loaded->experiments.size() == 1 && loaded->selected_by_count.empty() &&
          !loaded->retained_by_count.count(2),
      "completed owner removal forgets its frame-count selection");
  auto fresh = make_record(store, "fresh-session", 1);
  const auto retry =
      ReserveStitchingExperimentFrameCount(store, 2, 10 * kPlayerFrameSecond, fresh.workspace, "new-selection");
  ok &= expect(retry.ok() && !retry->has_value(), "removed completed count can choose new frames");
  return ok;
}

bool deletion_recovery(const fs::path& root) {
  bool ok = true;
  auto queued_store = open_store(root / "queued-deletion-recovery");
  auto removed = make_record(queued_store, "session", 1);
  auto retained = make_record(queued_store, "session", 2);
  ok &= expect(
      SaveStitchingExperiment(queued_store, removed).ok() && SaveStitchingExperiment(queued_store, retained).ok(),
      "prepare independent queued-removal recovery rows");
  write_file(removed.workspace.game_directory / "first.png", "first private captured input");
  write_file(removed.workspace.game_directory / "second.png", "second private captured input");
  absl::Status removed_status;
  {
    InterruptCleanup interrupt;
    removed_status = RemoveStitchingExperiments(
        queued_store, {removed.workspace.game_directory.lexically_relative(queued_store.directory).generic_string()});
  }
  ok &= expect(
      !removed_status.ok() && fs::exists(removed.workspace.game_directory / "_hockeymon/config.yaml"),
      "failed queued cleanup retains ownership of the remaining private files");
  auto remaining = LoadStitchingExperimentStore(queued_store);
  ok &= expect(
      remaining.ok() && remaining->experiments.size() == 1 &&
          remaining->experiments.front().workspace.game_directory == retained.workspace.game_directory,
      "queued removal commits a valid surviving catalog before deleting files");
  ok &= expect(
      !SaveStitchingExperiment(queued_store, removed).ok(),
      "an old queued-row handle cannot resurrect a partially removed row");
  ok &= expect(
      DiscardStitchingExperimentStore(queued_store).ok() && !fs::exists(queued_store.directory),
      "explicit whole-cache discard cleans leftover files from a failed queued removal");

  auto full_store = open_store(root / "full-deletion-recovery");
  auto candidate = make_record(full_store, "session", 1);
  ok &= expect(SaveStitchingExperiment(full_store, candidate).ok(), "prepare interrupted whole-cache discard");
  const fs::path main_input = full_store.game_directory / "_hockeymon/left.png";
  write_file(main_input, "main calibration must survive discard");
  absl::Status discard_status;
  {
    InterruptCleanup interrupt;
    discard_status = DiscardStitchingExperimentStore(full_store);
  }
  ok &= expect(!discard_status.ok(), "injected whole-cache deletion failure is reported");
  const auto pending_marker = read_file(full_store.directory / "owner.yaml");
  ok &= expect(
      YAML::Load(pending_marker)["discard_pending"].as<bool>(false),
      "discard intent is durably retained before its first deletion");
  auto pending = OpenStitchingExperimentStore(full_store.game_directory);
  if (!expect(pending.ok() && pending->discard_pending, "reopening exposes interrupted discard for explicit retry"))
    return false;
  ok &= expect(
      read_file(full_store.directory / "owner.yaml") == pending_marker && fs::exists(full_store.directory),
      "ordinary reopen never resumes deletion automatically");
  ok &= expect(
      !LoadStitchingExperimentStore(*pending).ok() && !SaveStitchingExperiment(*pending, candidate).ok(),
      "pending discard blocks ordinary catalog operations");
  ok &= expect(
      DiscardStitchingExperimentStore(*pending).ok() && !fs::exists(full_store.directory),
      "explicit retry finishes discard without relying on the deleted index or workspace");
  ok &= expect(
      read_file(main_input) == "main calibration must survive discard", "discard recovery preserves main artifacts");
  auto fresh = OpenStitchingExperimentStore(full_store.game_directory);
  ok &= expect(fresh.ok() && !fresh->discard_pending, "a new store is available after explicit cleanup completes");
  return ok;
}

bool stopped_process_with_corrupt_config(const fs::path& root) {
  auto store = open_store(root);
  auto owner = make_record(store, "interrupted", 1);
  owner.state = "scan";
  owner.process_session_id = 2147483647;
  owner.process_token = "stopped-process";
  owner.reservation_token = "retain-corrupt-selection";
  bool ok = expect(SaveStitchingExperiment(store, owner).ok(), "persist interrupted process ownership");
  const auto reservation =
      ReserveStitchingExperimentFrameCount(store, 2, 10 * kPlayerFrameSecond, owner.workspace, owner.reservation_token);
  ok &= expect(reservation.ok() && !reservation->has_value(), "retain the interrupted selection reservation");
  write_file(owner.workspace.game_directory / "_hockeymon/config.yaml", "stitching: [invalid yaml");
  ok &= expect(!DiscardStitchingExperimentStore(store).ok(), "unreconciled process intent prevents discard");
  auto wrong_process = owner;
  wrong_process.process_token = "different-process";
  ok &= expect(
      absl::IsAborted(MarkStitchingExperimentProcessStopped(store, wrong_process, "stopped")),
      "shutdown proof must match the exact persisted process identity");
  auto stale = owner;
  ok &= expect(
      MarkStitchingExperimentProcessStopped(store, owner, "Selection metadata is corrupt").ok(),
      "confirmed shutdown can be recorded despite an unreadable config");
  const auto stopped_index = read_file(store.directory / "index.yaml");
  ok &= expect(
      absl::IsAborted(MarkStitchingExperimentProcessStopped(store, stale, "stale shutdown")) &&
          read_file(store.directory / "index.yaml") == stopped_index,
      "stale shutdown reconciliation cannot overwrite newer row state");
  const auto restored = LoadStitchingExperimentStore(store);
  ok &= expect(
      restored.ok() && restored->experiments.size() == 1 && restored->experiments[0].state == "failed" &&
          restored->experiments[0].process_session_id == 0 && restored->experiments[0].process_token.empty() &&
          restored->experiments[0].reservation_token == "retain-corrupt-selection" &&
          YAML::Load(stopped_index)["reservations"].size() == 1,
      "clearing process intent preserves the blocked count's reservation");
  write_file(store.game_directory / "main-artifact", "main survives explicit discard");
  ok &= expect(
      DiscardStitchingExperimentStore(store).ok() &&
          read_file(store.game_directory / "main-artifact") == "main survives explicit discard",
      "explicit discard removes corrupt stopped history while preserving main data");
  return ok;
}

bool retained_main_counts(const fs::path& root) {
  bool ok = true;
  for (const std::string scenario : {"single", "newer", "reserved"}) {
    auto store = open_store(root / scenario);
    auto plan = make_plan(store.game_directory, 2);
    auto first = make_record(store, "session-a", 1);
    first.saved_selection_fingerprint = plan.fingerprint;
    install_plan(first, plan);
    auto contender = make_record(store, "reservation", 1);
    if (scenario == "reserved") {
      const auto reservation = ReserveStitchingExperimentFrameCount(
          store, 2, 10 * kPlayerFrameSecond, contender.workspace, "existing-selection");
      ok &= expect(
          reservation.ok() && !reservation->has_value(), "reserve a fresh count before another snapshot is saved");
    }
    ok &= expect(SaveStitchingExperiment(store, first).ok(), "queue a frozen main-derived row before any solve");
    YAML::Node main;
    main["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(make_plan(store.game_directory, 3));
    write_file(store.game_directory / "_hockeymon/config.yaml", YAML::Dump(main));
    const auto first_key = first.workspace.game_directory.lexically_relative(store.directory).generic_string();
    auto restored = LoadStitchingExperimentStore(store);
    ok &= expect(
        restored.ok() && restored->selected_by_count.empty() &&
            (scenario == "reserved" ? restored->retained_by_count.empty()
                                    : restored->retained_by_count.at(2) == first_key),
        "unstarted frozen frames remain discoverable unless a reservation already exists");
    if (scenario != "reserved") {
      const auto before_start = read_file(store.directory / "index.yaml");
      const auto stale_start =
          ReserveStitchingExperimentFrameCount(store, 2, 10 * kPlayerFrameSecond, contender.workspace, "stale-search");
      ok &= expect(
          stale_start.ok() && stale_start->has_value() && (**stale_start).selection_fingerprint == plan.fingerprint &&
              read_file(store.directory / "index.yaml") == before_start,
          "starting an older queued search must return retained frames without creating a reservation");
    }
    if (scenario == "newer") {
      auto replacement = plan;
      replacement.selected[1].pair.cameras[0].source_pts_ns += 123;
      replacement.fingerprint = *PlayerFrameSelectionFingerprint(replacement);
      auto second = make_record(store, "session-b", 1);
      second.saved_selection_fingerprint = replacement.fingerprint;
      install_plan(second, replacement);
      ok &=
          expect(SaveStitchingExperiment(store, second).ok(), "queue a later main-derived snapshot of the same count");
      const auto second_key = second.workspace.game_directory.lexically_relative(store.directory).generic_string();
      first.state = "failed";
      ok &= expect(
          SaveStitchingExperiment(store, first, true, plan.fingerprint).ok(),
          "the older snapshot can finish after a newer snapshot was queued");
      restored = LoadStitchingExperimentStore(store);
      ok &= expect(
          restored.ok() && restored->selected_by_count.empty() && restored->retained_by_count.at(2) == second_key,
          "late revisions cannot revive the older snapshot or replace the newest queued fallback");
      second.state = "failed";
      ok &= expect(
          SaveStitchingExperiment(store, second, true, replacement.fingerprint).ok(),
          "the latest retained snapshot fills its count's otherwise empty default");
      ok &=
          expect(SaveStitchingExperiment(store, first, true, plan.fingerprint).ok(), "older history remains writable");
      restored = LoadStitchingExperimentStore(store);
      ok &= expect(
          restored.ok() && restored->selected_by_count.at(2) == second_key && restored->retained_by_count.empty(),
          "an existing newer default cannot be overwritten by stale-main completion");
    } else if (scenario == "reserved") {
      first.state = "failed";
      ok &= expect(
          SaveStitchingExperiment(store, first, true, plan.fingerprint).ok(),
          "stale completion remains durable beside an existing count reservation");
      restored = LoadStitchingExperimentStore(store);
      ok &= expect(
          restored.ok() && restored->selected_by_count.empty() && restored->retained_by_count.empty(),
          "reserved counts cannot lend stale fallback frames or receive an old default");
      ok &= expect(
          !ReserveStitchingExperimentFrameCount(store, 2, 10 * kPlayerFrameSecond, first.workspace, "old-selection")
               .ok(),
          "stale completion preserves the existing reservation");
    } else {
      first.state = "failed";
      ok &= expect(
          SaveStitchingExperiment(store, first, true, plan.fingerprint).ok(),
          "completion preserves a retained count when main now selects a different count");
      restored = LoadStitchingExperimentStore(store);
      ok &= expect(
          restored.ok() && restored->selected_by_count.at(2) == first_key,
          "completion publishes the retained count without requiring it to be current main");
    }
  }
  return ok;
}

bool playback_start_settings(const fs::path& root) {
  auto store = open_store(root);
  auto legacy = make_record(store, "playback", 1);
  bool ok = expect(SaveStitchingExperiment(store, legacy).ok(), "legacy playback setting remains absent");
  auto record = make_record(store, "playback", 2);
  record.workspace.settings.player_scan_playback_start = "00:03:45.125";
  ok &= expect(SaveStitchingExperiment(store, record).ok(), "nonzero playback start persists");
  auto restored = LoadStitchingExperimentStore(store);
  if (!expect(restored.ok() && restored->experiments.size() == 2, "playback history reloads"))
    return false;
  ok &= expect(
      !restored->experiments[0].workspace.settings.player_scan_playback_start &&
          restored->experiments[1].workspace.settings.player_scan_playback_start == "00:03:45.125",
      "history preserves legacy absence and exact frozen playback start");
  record.workspace.settings.player_scan_playback_start = "00:00:00";
  ok &= expect(!SaveStitchingExperiment(store, record).ok(), "queued playback start is immutable");
  return ok;
}

// The strict time parser reads the number a YAML 1.1 writer leaves of a time. The catalog holds a time as it
// is spelled and reads back at most -HH:MM:SS.mmm: a row at such a number is refused, the catalog's file is
// left as it was, and the catalog stays readable and writable.
bool rewritten_reference_settings(const fs::path& root) {
  auto store = open_store(root);
  auto kept = make_record(store, "numbers", 1, 2, "00:01:01.029");
  bool ok = expect(SaveStitchingExperiment(store, kept).ok(), "a reference spelled as a time persists");
  const auto before = read_file(store.directory / "index.yaml");
  int sequence = 1;
  for (const std::string number : {"61.028999999999996", "-61.028999999999996", "5.5", "8.0", "36000"}) {
    auto record = make_record(store, "numbers", ++sequence, 2, number);
    const auto saved = SaveStitchingExperiment(store, record);
    ok &= expect(
        !saved.ok() && std::string(saved.message()).find("must be HH:MM:SS or HH:MM:SS.mmm") != std::string::npos,
        "a row whose reference is the number " + number + " must be refused: " + saved.ToString());
    ok &= expect(
        read_file(store.directory / "index.yaml") == before, "a refused row must leave the catalog's file as it was");
  }
  auto playback = make_record(store, "numbers", ++sequence);
  playback.workspace.settings.player_scan_playback_start = "5.5";
  ok &= expect(
      !SaveStitchingExperiment(store, playback).ok() && read_file(store.directory / "index.yaml") == before,
      "a row whose Playback start is a number must be refused and nothing written");
  auto restored = LoadStitchingExperimentStore(store);
  ok &= expect(
      restored.ok() && restored->experiments.size() == 1 &&
          restored->experiments[0].workspace.settings.stitch_frame_time == "00:01:01.029",
      "the catalog must still load after the refused rows");
  auto later = make_record(store, "numbers", ++sequence, 2, "00:00:05.500");
  ok &= expect(SaveStitchingExperiment(store, later).ok(), "a later row must still be saved");
  restored = LoadStitchingExperimentStore(store);
  ok &= expect(restored.ok() && restored->experiments.size() == 2, "and the catalog must load with it");
  return ok;
}

bool resolution_settings(const fs::path& root) {
  auto store = open_store(root);
  auto legacy = make_record(store, "resolution", 1);
  bool ok = expect(SaveStitchingExperiment(store, legacy).ok(), "legacy rows without image size remain saveable");
  int sequence = 1;
  for (const std::string size : {"native", "1k", "2k"}) {
    auto record = make_record(store, "resolution", ++sequence);
    record.workspace.settings.control_point_resolution = size;
    YAML::Node config = YAML::LoadFile((record.workspace.game_directory / "_hockeymon/config.yaml").string());
    config["stitching"]["control_point_resolution"] = size;
    write_file(record.workspace.game_directory / "_hockeymon/config.yaml", YAML::Dump(config));
    ok &= expect(SaveStitchingExperiment(store, record).ok(), "each explicit image size persists independently");
    auto changed = record;
    changed.workspace.settings.control_point_resolution = size == "native" ? "1k" : "native";
    config["stitching"]["control_point_resolution"] = *changed.workspace.settings.control_point_resolution;
    write_file(record.workspace.game_directory / "_hockeymon/config.yaml", YAML::Dump(config));
    ok &= expect(
        !SaveStitchingExperiment(store, changed).ok(),
        "updating an existing candidate cannot change its frozen image size even when config agrees");
    ok &= expect(
        !SaveStitchingExperiment(store, record).ok(), "a changed workspace size cannot retain the old catalog setting");
    config["stitching"]["control_point_resolution"] = size;
    write_file(record.workspace.game_directory / "_hockeymon/config.yaml", YAML::Dump(config));
  }
  const auto restored = LoadStitchingExperimentStore(store);
  if (!expect(restored.ok() && restored->experiments.size() == 4, "image size variants survive history reload"))
    return false;
  ok &= expect(
      !restored->experiments[0].workspace.settings.control_point_resolution &&
          restored->experiments[1].workspace.settings.control_point_resolution == "native" &&
          restored->experiments[2].workspace.settings.control_point_resolution == "1k" &&
          restored->experiments[3].workspace.settings.control_point_resolution == "2k",
      "history distinguishes absent legacy image size from every explicit size");
  auto invalid = make_record(store, "resolution", ++sequence);
  invalid.workspace.settings.control_point_resolution = "bad-size";
  ok &= expect(!SaveStitchingExperiment(store, invalid).ok(), "catalog rejects invalid image-size settings");
  return ok;
}

bool matcher_settings(const fs::path& root) {
  auto store = open_store(root);
  auto legacy = make_record(store, "matcher", 1);
  bool ok = expect(SaveStitchingExperiment(store, legacy).ok(), "legacy matcher inheritance remains readable");
  auto record = make_record(store, "matcher", 2);
  record.workspace.settings.control_point_matcher = "loftr";
  auto config = YAML::LoadFile((record.workspace.game_directory / "_hockeymon/config.yaml").string());
  config["stitching"]["control_point_matcher"] = "loftr";
  write_file(record.workspace.game_directory / "_hockeymon/config.yaml", YAML::Dump(config));
  ok &= expect(SaveStitchingExperiment(store, record).ok(), "explicit matcher persists");
  const auto restored = LoadStitchingExperimentStore(store);
  ok &= expect(
      restored.ok() && restored->experiments.size() == 2 &&
          !restored->experiments[0].workspace.settings.control_point_matcher &&
          restored->experiments[1].workspace.settings.control_point_matcher == "loftr",
      "history distinguishes a frozen matcher from legacy inheritance");
  config["stitching"]["control_point_matcher"] = "akaze-hamming";
  write_file(record.workspace.game_directory / "_hockeymon/config.yaml", YAML::Dump(config));
  ok &= expect(!SaveStitchingExperiment(store, record).ok(), "workspace matcher changes invalidate saved settings");
  record.workspace.settings.control_point_matcher = "akaze-hamming";
  ok &= expect(!SaveStitchingExperiment(store, record).ok(), "a catalog matcher cannot change even if config agrees");
  auto invalid = make_record(store, "matcher", 3);
  invalid.workspace.settings.control_point_matcher = "invalid";
  ok &= expect(!SaveStitchingExperiment(store, invalid).ok(), "invalid matchers cannot enter the catalog");
  return ok;
}

bool lens_settings(const fs::path& root) {
  auto store = open_store(root);
  auto record = make_record(store, "lens", 1);
  record.workspace.settings.camera = StitchCameraSelection{"gopro-hero-11", 121.413487813061, 90};
  record.workspace.settings.camera->input_lens.projection = "full-frame-fisheye";
  record.workspace.settings.camera->input_lens.optimization = "fixed";
  record.workspace.settings.camera->input_cameras = {
      {"cam1/source.mp4", {125.12, 70.36, record.workspace.settings.camera->input_lens}},
      {"cam2/source.mp4", {97.07, 54.59, record.workspace.settings.camera->input_lens}}};
  auto config = YAML::LoadFile((record.workspace.game_directory / "_hockeymon/config.yaml").string());
  write_stitch_camera_selection(config, *record.workspace.settings.camera);
  write_file(record.workspace.game_directory / "_hockeymon/config.yaml", YAML::Dump(config));
  bool ok = expect(SaveStitchingExperiment(store, record).ok(), "input optics must persist");
  const auto restored = LoadStitchingExperimentStore(store);
  ok &= expect(
      restored.ok() && restored->experiments.size() == 1 &&
          restored->experiments[0].workspace.settings.camera == record.workspace.settings.camera,
      "stored optics and FOV must survive reopening");
  auto original = record;
  for (const std::string field : {"profile", "auto_fov", "auto_lens", "frozen"}) {
    auto changed = original;
    auto& camera = changed.workspace.settings.camera->input_cameras.at("cam1/source.mp4");
    if (field == "profile")
      camera.configuration = "manual";
    else if (field == "auto_fov")
      camera.auto_fov = true;
    else if (field == "auto_lens")
      camera.auto_lens = true;
    else
      camera.frozen = true;
    write_stitch_camera_selection(config, *changed.workspace.settings.camera);
    write_file(record.workspace.game_directory / "_hockeymon/config.yaml", YAML::Dump(config));
    ok &= expect(!SaveStitchingExperiment(store, original).ok(), "workspace camera policies must match the snapshot");
    ok &= expect(!SaveStitchingExperiment(store, changed).ok(), "persisted per-camera policies are immutable");
  }
  write_stitch_camera_selection(config, *original.workspace.settings.camera);
  config["stitching"]["input_lens"]["optimization"] = "refine";
  write_file(record.workspace.game_directory / "_hockeymon/config.yaml", YAML::Dump(config));
  ok &= expect(!SaveStitchingExperiment(store, record).ok(), "a workspace cannot silently change its input optics");
  record.workspace.settings.camera->input_lens.optimization = "refine";
  ok &= expect(!SaveStitchingExperiment(store, record).ok(), "persisted candidate optics are immutable");
  return ok;
}

bool manual_match_settings(const fs::path& root) {
  auto store = open_store(root);
  auto record = make_record(store, "manual", 1);
  record.workspace.settings.manual_control_points = std::string(64, 'a');
  YAML::Node config = YAML::LoadFile((record.workspace.game_directory / "_hockeymon/config.yaml").string());
  config["stitching"]["manual_control_points"] = *record.workspace.settings.manual_control_points;
  write_file(record.workspace.game_directory / "_hockeymon/config.yaml", YAML::Dump(config));
  bool ok = expect(SaveStitchingExperiment(store, record).ok(), "manual match identity must persist");
  const auto restored = LoadStitchingExperimentStore(store);
  ok &= expect(
      restored.ok() && restored->experiments.size() == 1 &&
          restored->experiments[0].workspace.settings.manual_control_points ==
              record.workspace.settings.manual_control_points,
      "manual match identity must survive catalog reload");
  auto changed = record;
  changed.workspace.settings.manual_control_points = std::string(64, 'b');
  config["stitching"]["manual_control_points"] = *changed.workspace.settings.manual_control_points;
  write_file(record.workspace.game_directory / "_hockeymon/config.yaml", YAML::Dump(config));
  ok &= expect(
      !SaveStitchingExperiment(store, changed).ok(), "an existing candidate cannot replace its manual match identity");
  ok &= expect(!SaveStitchingExperiment(store, record).ok(), "catalog rejects a mismatched workspace manual identity");
  return ok;
}

// Whether that thread came to be asleep in one of these system calls. Gives up
// after a few seconds.
bool wait_until_in(const std::atomic<pid_t>& thread, std::initializer_list<long> calls) {
  for (int attempt = 0; attempt < 5000; ++attempt) {
    if (const pid_t id = thread.load(); id > 0) {
      std::ifstream state("/proc/self/task/" + std::to_string(id) + "/syscall");
      long number = -1;
      if (state >> number && std::find(calls.begin(), calls.end(), number) != calls.end())
        return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return false;
}

// flock() is where an open waits for a store lock someone else holds.
bool wait_until_locked_out(const std::atomic<pid_t>& thread) {
  return wait_until_in(thread, {SYS_flock});
}

// A history with everything a row can name its game directory in: a frozen
// selection, a retired workflow result, and media links into the game.
struct SavedHistory {
  StitchingExperimentStore store;
  StoredStitchingExperiment local;
  StoredStitchingExperiment remote;
  std::vector<fs::path> workspaces;
};

SavedHistory make_history(const fs::path& game) {
  SavedHistory history;
  history.store = open_store(game);
  const auto& store = history.store;
  write_file(store.game_directory / "left.mp4", "left-recording");
  write_file(store.game_directory / "cam2/right.mp4", "right-recording");
  history.local = make_record(store, "session", 1);
  install_plan(history.local, make_plan(store.game_directory, 2));
  history.remote = make_record(store, "session", 2);
  auto& remote = history.remote;
  auto status = SaveStitchingExperiment(store, history.local);
  if (status.ok())
    status = SaveStitchingExperiment(store, remote);
  if (!status.ok())
    throw std::runtime_error(status.ToString());
  remote.workflow_id = "moved-workflow";
  remote.workflow_directory = store.game_directory / "_hockeymon/workflows" / remote.workflow_id;
  remote.workflow_active = true;
  auto owner = hm::game_operation::LocalOwner("workflow", remote.workflow_id, "moved-workflow-token");
  owner.workflow_directory = remote.workflow_directory.string();
  {
    auto lock = hm::game_operation::Lock::Acquire(store.game_directory);
    if (!lock.ok() || !(*lock)->Claim(owner).ok())
      throw std::runtime_error("Cannot claim the saved history fixture");
  }
  hm::game_operation::RegisterAuthorization(store.game_directory, owner.token);
  auto result = remote.workspace;
  result.root = remote.workflow_directory / "attempts/solve/work/candidate";
  result.game_directory = result.root / result.game_id;
  write_file(
      result.game_directory / "_hockeymon/config.yaml",
      read_file(remote.workspace.game_directory / "_hockeymon/config.yaml"));
  remote.result_workspace = result;
  remote.result_attempt_id = "solve";
  remote.artifact_generation_id = "moved-generation";
  remote.state = "complete";
  status = SaveStitchingExperiment(store, remote);
  remote.workflow_active = false;
  if (status.ok())
    status = SaveStitchingExperiment(store, remote);
  {
    auto lock = hm::game_operation::Lock::Acquire(store.game_directory);
    if (!status.ok() || !lock.ok() || !(*lock)->Release(owner.token, owner.revision, true).ok())
      throw std::runtime_error("Cannot retire the saved history fixture: " + status.ToString());
  }
  hm::game_operation::ForgetAuthorization(store.game_directory, owner.token);
  history.workspaces = {history.local.workspace.game_directory, remote.workspace.game_directory, result.game_directory};
  for (const auto& workspace : history.workspaces) {
    fs::create_directories(workspace / "cam2");
    fs::create_symlink(store.game_directory / "left.mp4", workspace / "left.mp4");
    fs::create_symlink(store.game_directory / "cam2/right.mp4", workspace / "cam2/right.mp4");
  }
  return history;
}

fs::path moved(const fs::path& path, const fs::path& from, const fs::path& to) {
  return to / path.lexically_relative(from);
}

// No media link was rewritten: each still names the directory it was made for.
bool links_untouched(const std::vector<fs::path>& workspaces, const fs::path& game) {
  for (const auto& workspace : workspaces) {
    if (fs::read_symlink(workspace / "left.mp4") != game / "left.mp4" ||
        fs::read_symlink(workspace / "cam2/right.mp4") != game / "cam2/right.mp4")
      return false;
  }
  return true;
}

std::vector<fs::path> kept_histories(const fs::path& game) {
  std::vector<fs::path> kept;
  for (const auto& entry : fs::directory_iterator(game / "_hockeymon"))
    if (entry.path().filename().string().rfind(".stitching-experiments-unusable-", 0) == 0)
      kept.push_back(entry.path());
  std::sort(kept.begin(), kept.end());
  return kept;
}

// A complete, empty store for game: what recovery publishes in place of a
// history it keeps aside.
bool fresh_store(const StitchingExperimentStore& store, const fs::path& game) {
  const auto catalog = LoadStitchingExperimentStore(store);
  return store.game_directory == game && !store.discard_pending && catalog.ok() && catalog->experiments.empty() &&
      catalog->selected_by_count.empty() &&
      YAML::Load(read_file(store.directory / "index.yaml"))["reservations"].size() == 0 &&
      YAML::Load(read_file(store.directory / "owner.yaml"))["game_directory"].as<std::string>() == game.string() &&
      fs::is_directory(store.directory / "sessions") && !fs::is_symlink(store.directory / "sessions") &&
      fs::is_empty(store.directory / "sessions") && OpenStitchingExperimentStore(game).ok();
}

// Directories a replacement is written in before it is published.
std::vector<fs::path> staged_replacements(const fs::path& game) {
  std::vector<fs::path> staged;
  for (const auto& entry : fs::directory_iterator(game / "_hockeymon"))
    if (entry.path().filename().string().rfind(".stitching-experiments-new", 0) == 0)
      staged.push_back(entry.path());
  return staged;
}

// The dialog must always get a working store. A history it cannot use is kept
// aside exactly as found, and never while something else owns the game.
bool unusable_history(const fs::path& temporary) {
  bool ok = true;
  // Stores record canonical directories; compare against the same spelling.
  const fs::path root = fs::canonical(temporary);
  const fs::path store_path = "_hockeymon/stitching-experiments";

  // A renamed game: every row names the directory the history was saved in.
  auto history = make_history(root / "renamed-from");
  const fs::path before = history.store.game_directory;
  const fs::path after = root / "relocated";
  const auto saved_owner = read_file(history.store.directory / "owner.yaml");
  const auto saved_index = read_file(history.store.directory / "index.yaml");
  fs::rename(before, after);
  const auto strict = OpenStitchingExperimentStore(after);
  ok &= expect(
      !strict.ok() && absl::IsInvalidArgument(strict.status()) &&
          strict.status().message() ==
              "Invalid saved stitching experiments: Experiment store belongs to another game or schema",
      "the strict open reports a history saved elsewhere exactly as it always has");
  ok &= expect(
      !LoadStitchingExperimentStore({after / store_path, after}).ok() && kept_histories(after).empty(),
      "a workflow task neither uses nor replaces a history saved for another directory");
  auto opening = OpenOrRecoverStitchingExperimentStore(after);
  if (!expect(opening.ok() && opening->unusable.size() == 1, "a renamed game opens with a working store")) {
    std::cerr << opening.status() << '\n';
    return false;
  }
  const fs::path kept = opening->unusable.front();
  ok &= expect(
      opening->notice.find("saved for " + before.string() + ", but this game is " + after.string()) !=
              std::string::npos &&
          opening->notice.find(kept.string()) != std::string::npos && opening->kept == kept &&
          kept.parent_path() == after / "_hockeymon" && kept.filename().string().front() == '.' &&
          fresh_store(opening->store, after) && staged_replacements(after).empty(),
      "the history saved for the old directory is kept aside, reported, and replaced by a complete empty store");
  ok &= expect(
      read_file(kept / "owner.yaml") == saved_owner && read_file(kept / "index.yaml") == saved_index &&
          links_untouched(
              {moved(history.workspaces[0], before / store_path, kept),
               moved(history.workspaces[1], before / store_path, kept),
               moved(history.workspaces[2], before, after)},
              before),
      "a history that is kept aside is not read into something else or modified");
  const auto again = OpenOrRecoverStitchingExperimentStore(after);
  ok &= expect(
      again.ok() && again->notice.empty() && again->kept.empty() && again->unusable.size() == 1 &&
          again->unusable.front() == kept,
      "the new history opens silently and the kept copy stays listed");

  // A copied game is in the same position, and its original is not touched.
  auto original = make_history(root / "copied-from");
  const auto original_index = read_file(original.store.directory / "index.yaml");
  const auto original_owner = read_file(original.store.directory / "owner.yaml");
  const fs::path copy = root / "duplicate";
  fs::copy(original.store.game_directory, copy, fs::copy_options::recursive | fs::copy_options::copy_symlinks);
  const auto copied = OpenOrRecoverStitchingExperimentStore(copy);
  ok &= expect(
      copied.ok() && !copied->notice.empty() && copied->unusable.size() == 1 && fresh_store(copied->store, copy) &&
          LoadStitchingExperimentStore(original.store).ok() &&
          read_file(original.store.directory / "index.yaml") == original_index &&
          read_file(original.store.directory / "owner.yaml") == original_owner &&
          links_untouched(original.workspaces, original.store.game_directory),
      "a copied game starts its own history and leaves the original's alone");

  // The owner marker decides it, however little the history holds: there is
  // one way of dealing with a history saved elsewhere, not a second one for
  // histories that look empty.
  auto empty = open_store(root / "empty-from");
  const auto empty_owner = read_file(empty.directory / "owner.yaml");
  fs::rename(empty.game_directory, root / "empty-to");
  const auto emptied = OpenOrRecoverStitchingExperimentStore(root / "empty-to");
  ok &= expect(
      emptied.ok() && !emptied->notice.empty() && emptied->unusable.size() == 1 &&
          read_file(emptied->kept / "owner.yaml") == empty_owner && fresh_store(emptied->store, root / "empty-to"),
      "an empty history saved for another directory is kept aside like any other");

  // A workspace can be on disk without a row. It stays with its history.
  auto unlisted = open_store(root / "unlisted-from");
  write_file(unlisted.directory / "sessions/session/candidate-1/_hockeymon/config.yaml", "stitching: {}\n");
  fs::rename(unlisted.game_directory, root / "unlisted-to");
  const auto kept_unlisted = OpenOrRecoverStitchingExperimentStore(root / "unlisted-to");
  ok &= expect(
      kept_unlisted.ok() && !kept_unlisted->notice.empty() && kept_unlisted->unusable.size() == 1 &&
          fs::exists(kept_unlisted->unusable.front() / "sessions/session/candidate-1/_hockeymon/config.yaml") &&
          fresh_store(kept_unlisted->store, root / "unlisted-to") &&
          !fs::exists(kept_unlisted->store.directory / "sessions/session"),
      "a workspace without a row is kept aside with its store, out of reach of Discard");

  // So does anything else in it, whatever its name.
  auto padded = open_store(root / "padded-from");
  write_file(padded.directory / ".lock/notes.txt", "kept by hand");
  fs::rename(padded.game_directory, root / "padded-to");
  const auto kept_padded = OpenOrRecoverStitchingExperimentStore(root / "padded-to");
  ok &= expect(
      kept_padded.ok() && !kept_padded->notice.empty() && kept_padded->unusable.size() == 1 &&
          read_file(kept_padded->unusable.front() / ".lock/notes.txt") == "kept by hand" &&
          !fs::exists(kept_padded->store.directory / ".lock"),
      "whatever else a store holds is kept aside with it");
  // A history the game inventory cannot read is reported, not moved.
  if (::geteuid() != 0) {
    auto hidden = open_store(root / "hidden-from");
    write_file(hidden.directory / "sessions/session/candidate-1/_hockeymon/config.yaml", "stitching: {}\n");
    fs::rename(hidden.game_directory, root / "hidden-to");
    const fs::path sessions_directory = root / "hidden-to" / store_path / "sessions";
    fs::permissions(sessions_directory, fs::perms::none);
    const auto unknown = OpenOrRecoverStitchingExperimentStore(root / "hidden-to");
    fs::permissions(sessions_directory, fs::perms::owner_all);
    ok &= expect(
        !unknown.ok() && kept_histories(root / "hidden-to").empty() &&
            YAML::Load(read_file(root / "hidden-to" / store_path / "owner.yaml"))["game_directory"].as<std::string>() ==
                hidden.game_directory.string(),
        "an unreadable sessions directory is an error, and the history stays where it is");
  }

  // A catalog that no longer validates must not leave the dialog without a store.
  auto broken = open_store(root / "broken-catalog");
  auto lost = make_record(broken, "session", 1);
  ok &= expect(SaveStitchingExperiment(broken, lost).ok(), "save a row whose workspace will be lost");
  fs::remove_all(lost.workspace.game_directory);
  ok &= expect(!OpenStitchingExperimentStore(broken.game_directory).ok(), "a lost workspace fails the strict open");
  // Any owner keeps the history as it is, including one this process holds.
  auto owner = hm::game_operation::LocalOwner("experiment", "busy", "busy-token");
  {
    auto lock = hm::game_operation::Lock::Acquire(broken.game_directory);
    ok &= expect(lock.ok() && (*lock)->Claim(owner).ok(), "claim the game before recovery");
  }
  for (const bool authorized : {false, true}) {
    if (authorized)
      hm::game_operation::RegisterAuthorization(broken.game_directory, owner.token);
    const auto refused = OpenOrRecoverStitchingExperimentStore(broken.game_directory);
    ok &= expect(
        !refused.ok() && refused.status().message().find("left as it is") != std::string::npos &&
            fs::exists(broken.directory / "index.yaml") && kept_histories(broken.game_directory).empty(),
        authorized ? "an operation this process owns keeps an unusable history in place"
                   : "another operation keeps an unusable history in place");
  }
  {
    auto lock = hm::game_operation::Lock::Acquire(broken.game_directory);
    ok &= expect(lock.ok() && (*lock)->Release(owner.token, owner.revision, true).ok(), "release the game");
  }
  hm::game_operation::ForgetAuthorization(broken.game_directory, owner.token);
  // Directories that merely have a staging name are not this attempt's to remove,
  // including the first name this process would have chosen.
  const fs::path parked = broken.game_directory / "_hockeymon/.stitching-experiments-new";
  const fs::path taken_name =
      broken.game_directory / "_hockeymon" / (".stitching-experiments-new-" + std::to_string(::getpid()) + "-0");
  write_file(parked / "notes.txt", "parked by hand");
  write_file(taken_name / "index.yaml", "left by an interrupted attempt");
  const auto replaced = OpenOrRecoverStitchingExperimentStore(broken.game_directory);
  if (!expect(replaced.ok() && replaced->unusable.size() == 1, "an unusable catalog is replaced once the game is idle"))
    return false;
  ok &= expect(
      !replaced->notice.empty() && replaced->notice.find("could not be used") != std::string::npos &&
          fs::exists(replaced->unusable.front() / "index.yaml") && fresh_store(replaced->store, broken.game_directory),
      "the replaced history is kept and reported");
  ok &= expect(
      read_file(parked / "notes.txt") == "parked by hand" &&
          read_file(taken_name / "index.yaml") == "left by an interrupted attempt" &&
          staged_replacements(broken.game_directory).size() == 2,
      "a replacement is staged under a name of its own and removes nothing it did not create");
  fs::remove_all(parked);
  fs::remove_all(taken_name);
  auto fresh_row = make_record(replaced->store, "session", 1);
  ok &= expect(SaveStitchingExperiment(replaced->store, fresh_row).ok(), "the new history accepts rows");
  // The next unusable catalog must get a name of its own, in the same second or not.
  write_file(replaced->store.directory / "index.yaml", "experiments: [unterminated");
  // Something else beside the store that merely shares the prefix is not ours.
  const fs::path foreign = broken.game_directory / "_hockeymon/.stitching-experiments-unusable-my-backup";
  fs::create_directories(foreign);
  const auto twice = OpenOrRecoverStitchingExperimentStore(broken.game_directory);
  if (!expect(twice.ok() && twice->unusable.size() == 2, "each unusable history is kept, and only those are listed"))
    return false;
  const auto first = replaced->unusable.front();
  const auto second = twice->unusable.front() == first ? twice->unusable.back() : twice->unusable.front();
  std::vector<fs::path> both{first, second};
  std::sort(both.begin(), both.end());
  ok &= expect(
      second != first && twice->kept == second && twice->unusable == both && fs::exists(foreign) &&
          fs::exists(first / "index.yaml") && fs::exists(second / "sessions/session/candidate-1") &&
          fresh_store(twice->store, broken.game_directory),
      "a second kept copy does not overwrite the first, and exactly those two are listed");
  // A replacement interrupted between its two renames leaves no store at all.
  // The next open creates one as for a new game, and the kept copies stay listed.
  fs::rename(twice->store.directory, broken.game_directory / "_hockeymon/.stitching-experiments-new-1-0");
  const auto resumed_open = OpenOrRecoverStitchingExperimentStore(broken.game_directory);
  ok &= expect(
      resumed_open.ok() && resumed_open->notice.empty() && resumed_open->unusable == twice->unusable &&
          fresh_store(resumed_open->store, broken.game_directory),
      "an interrupted replacement still leaves a working dialog and its kept copies listed");
  fs::remove_all(broken.game_directory / "_hockeymon/.stitching-experiments-new-1-0");
  ok &= expect(
      DiscardStitchingExperimentStore(twice->store).ok() && !fs::exists(twice->store.directory) &&
          fs::exists(first / "index.yaml") && fs::exists(second / "index.yaml") && fs::exists(foreign),
      "discard removes the store and never a kept copy");

  // A reader that cannot read a sound catalog is not a bad history.
  if (::geteuid() != 0) {
    auto unreadable = open_store(root / "unreadable-catalog");
    auto row = make_record(unreadable, "session", 1);
    ok &= expect(SaveStitchingExperiment(unreadable, row).ok(), "save a row behind an unreadable catalog");
    fs::permissions(unreadable.directory / "index.yaml", fs::perms::none);
    const auto failed = OpenOrRecoverStitchingExperimentStore(unreadable.game_directory);
    fs::permissions(unreadable.directory / "index.yaml", fs::perms::owner_read | fs::perms::owner_write);
    ok &= expect(
        !failed.ok() && absl::IsInternal(failed.status()) && kept_histories(unreadable.game_directory).empty() &&
            LoadStitchingExperimentStore(unreadable).ok(),
        "an I/O failure is reported and the history stays where it is");
  }

  // Data with no ownership marker is nobody's store to open.
  const fs::path unowned = root / "unowned-store";
  write_file(unowned / store_path / "sessions/session/candidate-1/_hockeymon/config.yaml", "stitching: {}\n");
  const auto adopted = OpenOrRecoverStitchingExperimentStore(unowned);
  ok &= expect(
      adopted.ok() && !adopted->notice.empty() && adopted->unusable.size() == 1 &&
          fs::exists(adopted->unusable.front() / "sessions/session/candidate-1/_hockeymon/config.yaml") &&
          fresh_store(adopted->store, unowned),
      "data without an ownership marker is kept aside, not adopted as a store");

  // Something that is not a directory can never be opened as a store.
  const fs::path linked = root / "linked-store";
  const fs::path elsewhere = root / "store-kept-elsewhere";
  write_file(elsewhere / "sentinel", "not ours to delete");
  // What the link points to can be anywhere, a share that has stopped
  // answering included. It is kept aside as a link without being looked into,
  // even where it holds what looks like a store.
  write_file(elsewhere / "owner.yaml", "version: 1\ngame_directory: /somewhere/else\n");
  fs::create_directories(linked / "_hockeymon");
  fs::create_directory_symlink(elsewhere, linked / store_path);
  ok &= expect(!OpenStitchingExperimentStore(linked).ok(), "a redirected store fails the strict open");
  const int watch = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
  if (watch < 0 || ::inotify_add_watch(watch, elsewhere.c_str(), IN_OPEN | IN_ACCESS) < 0)
    throw std::runtime_error("Cannot watch the redirected store's target");
  const auto unlinked = OpenOrRecoverStitchingExperimentStore(linked);
  std::array<char, 4096> looked{};
  const bool looked_into = ::read(watch, looked.data(), looked.size()) > 0;
  ::close(watch);
  ok &= expect(
      unlinked.ok() && !unlinked->notice.empty() && unlinked->unusable.size() == 1 &&
          fs::is_symlink(unlinked->unusable.front()) && fresh_store(unlinked->store, linked) && !looked_into &&
          read_file(elsewhere / "sentinel") == "not ours to delete",
      "a redirected store is kept aside as the link it is, and what it points to is not looked into");

  // The same holds for the sessions directory, even with nothing saved in it.
  auto redirected = open_store(root / "redirected-sessions");
  fs::remove(redirected.directory / "sessions");
  fs::create_directory_symlink(elsewhere, redirected.directory / "sessions");
  ok &=
      expect(!OpenStitchingExperimentStore(redirected.game_directory).ok(), "redirected sessions fail the strict open");
  const auto sessions = OpenOrRecoverStitchingExperimentStore(redirected.game_directory);
  ok &= expect(
      sessions.ok() && !sessions->notice.empty() && sessions->unusable.size() == 1 &&
          fs::is_symlink(sessions->unusable.front() / "sessions") &&
          fresh_store(sessions->store, redirected.game_directory) && fs::exists(elsewhere / "sentinel"),
      "redirected sessions are kept aside with their catalog, still as the link they were");

  // The game inventory rejects a FIFO anywhere in private state, so moving a
  // history that holds one could not give the dialog a store. It is reported.
  const fs::path special = root / "special-store";
  fs::create_directories(special / "_hockeymon");
  if (::mkfifo((special / store_path).c_str(), 0600) != 0)
    throw std::runtime_error("Cannot create the special-file fixture");
  const auto reported = OpenOrRecoverStitchingExperimentStore(special);
  ok &= expect(
      !reported.ok() && reported.status().message().find("special file") != std::string::npos &&
          fs::is_fifo(special / store_path) && kept_histories(special).empty() && staged_replacements(special).empty(),
      "a special file where the store belongs is reported and never renamed");
  auto inside = open_store(root / "special-inside");
  fs::remove(inside.directory / "index.yaml");
  if (::mkfifo((inside.directory / "index.yaml").c_str(), 0600) != 0)
    throw std::runtime_error("Cannot create the special-catalog fixture");
  const auto reported_inside = OpenOrRecoverStitchingExperimentStore(inside.game_directory);
  ok &= expect(
      !reported_inside.ok() && reported_inside.status().message().find("special file") != std::string::npos &&
          fs::is_fifo(inside.directory / "index.yaml") && kept_histories(inside.game_directory).empty() &&
          staged_replacements(inside.game_directory).empty(),
      "a special file inside the history is reported and the history is not moved");

  // An interrupted discard is still finished by Discard where the history was
  // saved, and is kept aside like any other history after the game is renamed.
  auto pending = open_store(root / "pending-from");
  auto pending_row = make_record(pending, "session", 1);
  ok &= expect(SaveStitchingExperiment(pending, pending_row).ok(), "save a row before an interrupted discard");
  auto pending_marker = YAML::Load(read_file(pending.directory / "owner.yaml"));
  pending_marker["discard_pending"] = true;
  write_file(pending.directory / "owner.yaml", YAML::Dump(pending_marker) + "\n");
  const auto in_place = OpenOrRecoverStitchingExperimentStore(pending.game_directory);
  ok &= expect(
      in_place.ok() && in_place->store.discard_pending && in_place->notice.empty() && in_place->unusable.empty(),
      "an interrupted discard is left for Discard to finish");
  fs::rename(pending.game_directory, root / "pending-to");
  const auto renamed = OpenOrRecoverStitchingExperimentStore(root / "pending-to");
  ok &= expect(
      renamed.ok() && !renamed->notice.empty() && renamed->unusable.size() == 1 &&
          YAML::Load(read_file(renamed->unusable.front() / "owner.yaml"))["discard_pending"].as<bool>(false) &&
          fresh_store(renamed->store, root / "pending-to"),
      "an interrupted discard saved for another directory is kept aside, not finished from here");

  // A kept name that is taken, whoever took it, is never reused: the next
  // history gets a suffix. Every name of the next two minutes is taken, so the
  // open below finds its own second among them.
  auto dated = open_store(root / "dated-names");
  write_file(dated.directory / "index.yaml", "experiments: [unterminated");
  std::vector<fs::path> dated_names;
  const std::time_t dated_now = std::time(nullptr);
  for (int ahead = 0; ahead < 120; ++ahead) {
    const std::time_t second = dated_now + ahead;
    std::tm utc{};
    ::gmtime_r(&second, &utc);
    std::array<char, 32> stamp{};
    std::strftime(stamp.data(), stamp.size(), "%Y%m%dT%H%M%SZ", &utc);
    dated_names.push_back(
        dated.game_directory / "_hockeymon" / (std::string(".stitching-experiments-unusable-") + stamp.data()));
    write_file(dated_names.back() / "sentinel", "taken");
  }
  const auto suffixed = OpenOrRecoverStitchingExperimentStore(dated.game_directory);
  const std::string suffixed_name = suffixed.ok() ? suffixed->kept.string() : std::string();
  ok &= expect(
      suffixed_name.size() > 2 && suffixed_name.compare(suffixed_name.size() - 2, 2, "-1") == 0 &&
          std::find(dated_names.begin(), dated_names.end(), suffixed_name.substr(0, suffixed_name.size() - 2)) !=
              dated_names.end() &&
          read_file(suffixed->kept / "index.yaml") == "experiments: [unterminated" &&
          std::all_of(
              dated_names.begin(),
              dated_names.end(),
              [](const fs::path& name) { return read_file(name / "sentinel") == "taken"; }) &&
          fresh_store(suffixed->store, dated.game_directory),
      "a kept name that is taken is left alone, and the next history gets a suffix");

  // Rows that lost their workspaces are still explained by where the history
  // was saved, not by what a row looks like when read against this directory.
  auto bare = open_store(root / "bare-from");
  auto bare_row = make_record(bare, "session", 1);
  ok &= expect(SaveStitchingExperiment(bare, bare_row).ok(), "save a row whose workspace is removed before a rename");
  fs::remove_all(bare.directory / "sessions/session");
  fs::rename(bare.game_directory, root / "bare-to");
  const auto bare_opening = OpenOrRecoverStitchingExperimentStore(root / "bare-to");
  ok &= expect(
      bare_opening.ok() && bare_opening->unusable.size() == 1 &&
          bare_opening->notice.find(
              "saved for " + bare.game_directory.string() + ", but this game is " + (root / "bare-to").string()) !=
              std::string::npos &&
          fresh_store(bare_opening->store, root / "bare-to"),
      "a renamed game whose rows lost their workspaces still says where its history was saved");

  // Where a history was saved decides it without its catalog being read.
  if (::geteuid() != 0) {
    auto sealed = open_store(root / "sealed-from");
    auto sealed_row = make_record(sealed, "session", 1);
    ok &= expect(SaveStitchingExperiment(sealed, sealed_row).ok(), "save a row behind a catalog made unreadable");
    fs::permissions(sealed.directory / "index.yaml", fs::perms::none);
    fs::rename(sealed.game_directory, root / "sealed-to");
    const auto sealed_opening = OpenOrRecoverStitchingExperimentStore(root / "sealed-to");
    ok &= expect(
        sealed_opening.ok() && sealed_opening->unusable.size() == 1 &&
            sealed_opening->notice.find("saved for " + sealed.game_directory.string()) != std::string::npos &&
            fs::exists(sealed_opening->unusable.front() / "index.yaml") &&
            fresh_store(sealed_opening->store, root / "sealed-to"),
        "a renamed game with saved workspaces is kept aside even when its catalog cannot be read");
  }

  // A game opened through a link is recovered, and then opened, as the
  // directory that link named: the open that follows recovery goes by path and
  // would create a store wherever the link pointed by then.
  auto aliased = open_store(root / "aliased-game");
  write_file(aliased.directory / "index.yaml", "experiments: [unterminated");
  fs::create_directory_symlink(aliased.game_directory, root / "aliased-link");
  const auto through_link = OpenOrRecoverStitchingExperimentStore(root / "aliased-link");
  ok &= expect(
      through_link.ok() && through_link->store.game_directory == aliased.game_directory &&
          through_link->unusable.size() == 1 &&
          through_link->kept.parent_path() == aliased.game_directory / "_hockeymon" &&
          read_file(through_link->kept / "index.yaml") == "experiments: [unterminated" &&
          fresh_store(through_link->store, aliased.game_directory),
      "a game opened through a link is recovered and opened as the directory the link names");

  // The caller's path is resolved once, before the first open. A link pointed
  // at another game while that open waits for the store lock does not send
  // recovery to the other game; the open ends, because the path the caller
  // will go on using no longer names the game that was recovered.
  auto waited = open_store(root / "waited-game");
  write_file(waited.directory / "index.yaml", "experiments: [unterminated");
  const fs::path waited_other = root / "waited-other";
  const fs::path waited_link = root / "waited-link";
  fs::create_directories(waited_other / "_hockeymon");
  fs::create_directory_symlink(waited.game_directory, waited_link);
  const int held =
      ::open((waited.game_directory / "_hockeymon/.stitching-experiments.lock").c_str(), O_RDWR | O_CLOEXEC);
  if (held < 0 || ::flock(held, LOCK_EX) != 0)
    throw std::runtime_error("Cannot hold the store lock");
  absl::StatusOr<StitchingExperimentStoreOpening> waiting = absl::UnknownError("the open did not run");
  std::atomic<pid_t> opener_thread{0};
  std::thread opener([&] {
    opener_thread = static_cast<pid_t>(::syscall(SYS_gettid));
    waiting = OpenOrRecoverStitchingExperimentStore(waited_link);
  });
  // The open has resolved the link by the time it waits for the lock.
  const bool opener_waited = wait_until_locked_out(opener_thread);
  fs::create_directory_symlink(waited_other, root / "waited-link-next");
  fs::rename(root / "waited-link-next", waited_link);
  ::flock(held, LOCK_UN);
  ::close(held);
  opener.join();
  ok &= expect(opener_waited, "the open was waiting for the store lock when its link was pointed elsewhere");
  ok &= expect(
      !waiting.ok() && absl::IsAborted(waiting.status()) &&
          waiting.status().message().find("The game was replaced") != std::string::npos &&
          kept_histories(waited.game_directory).size() == 1 && !fs::exists(waited_other / store_path) &&
          kept_histories(waited_other).empty(),
      "a link pointed elsewhere while the first open waits does not send recovery to the other game");

  // And once more with the link pointed at a game whose private state is itself
  // a link to the recovered game's. Followed, it leads to the right directory;
  // but the strict open does not follow it, so the path the caller goes on
  // using could not open what this open would return.
  auto shared_state = open_store(root / "shared-state-game");
  write_file(shared_state.directory / "index.yaml", "experiments: [unterminated");
  const fs::path sharing = root / "shared-state-other";
  const fs::path shared_link = root / "shared-state-link";
  fs::create_directories(sharing);
  fs::create_directory_symlink(shared_state.game_directory / "_hockeymon", sharing / "_hockeymon");
  fs::create_directory_symlink(shared_state.game_directory, shared_link);
  const int shared_lock =
      ::open((shared_state.game_directory / "_hockeymon/.stitching-experiments.lock").c_str(), O_RDWR | O_CLOEXEC);
  if (shared_lock < 0 || ::flock(shared_lock, LOCK_EX) != 0)
    throw std::runtime_error("Cannot hold the shared-state game's store lock");
  absl::StatusOr<StitchingExperimentStoreOpening> sharing_open = absl::UnknownError("the open did not run");
  std::atomic<pid_t> sharing_thread{0};
  std::thread sharer([&] {
    sharing_thread = static_cast<pid_t>(::syscall(SYS_gettid));
    sharing_open = OpenOrRecoverStitchingExperimentStore(shared_link);
  });
  const bool sharer_waited = wait_until_locked_out(sharing_thread);
  fs::create_directory_symlink(sharing, root / "shared-state-link-next");
  fs::rename(root / "shared-state-link-next", shared_link);
  ::flock(shared_lock, LOCK_UN);
  ::close(shared_lock);
  sharer.join();
  ok &= expect(sharer_waited, "the open was waiting for the store lock when its link was pointed at the sharing game");
  ok &= expect(
      !sharing_open.ok() && absl::IsAborted(sharing_open.status()) &&
          sharing_open.status().message().find("The game was replaced") != std::string::npos &&
          kept_histories(shared_state.game_directory).size() == 1,
      "a path that reaches the recovered private state only through a link does not get its store");

  // The same wait, but now the game itself is moved away and a link to another
  // game, a healthy one, is put at its path. That game's history is sound. Its
  // owner marker only looks wrong against a path that is not its name, so it
  // must not be set aside.
  auto departed = open_store(root / "departed-game");
  write_file(departed.directory / "index.yaml", "experiments: [unterminated");
  auto healthy = make_history(root / "healthy-game");
  const auto healthy_owner = read_file(healthy.store.directory / "owner.yaml");
  const auto healthy_index = read_file(healthy.store.directory / "index.yaml");
  const fs::path departed_path = departed.game_directory;
  const int departed_lock =
      ::open((departed_path / "_hockeymon/.stitching-experiments.lock").c_str(), O_RDWR | O_CLOEXEC);
  if (departed_lock < 0 || ::flock(departed_lock, LOCK_EX) != 0)
    throw std::runtime_error("Cannot hold the departing game's store lock");
  absl::StatusOr<StitchingExperimentStoreOpening> departing = absl::UnknownError("the open did not run");
  std::atomic<pid_t> departing_thread{0};
  std::thread departer([&] {
    departing_thread = static_cast<pid_t>(::syscall(SYS_gettid));
    departing = OpenOrRecoverStitchingExperimentStore(departed_path);
  });
  const bool departer_waited = wait_until_locked_out(departing_thread);
  fs::rename(departed_path, root / "departed-moved");
  fs::create_directory_symlink(healthy.store.game_directory, departed_path);
  ::flock(departed_lock, LOCK_UN);
  ::close(departed_lock);
  departer.join();
  ok &= expect(departer_waited, "the open was waiting for the store lock when its game was moved away");
  ok &= expect(
      !departing.ok() && absl::IsAborted(departing.status()) &&
          read_file(healthy.store.directory / "owner.yaml") == healthy_owner &&
          read_file(healthy.store.directory / "index.yaml") == healthy_index &&
          kept_histories(healthy.store.game_directory).empty() && kept_histories(root / "departed-moved").empty() &&
          read_file(root / "departed-moved" / store_path / "index.yaml") == "experiments: [unterminated",
      "a game replaced by a link to a healthy one does not get that game's history set aside");

  // Recovery takes the store lock and the inventory's lock while it holds game
  // admission. A restored backup that hard-links identical files can make two
  // of those one file, since lock files are all empty, and waiting for a lock
  // on a file that is already locked would never end. It is reported instead.
  // Each pair of the three: the first name is replaced by a link to the second.
  const std::array<std::array<const char*, 2>, 3> lock_pairs{{
      {".stitching-experiments.lock", ".game-operation.lock"},
      {".manifest.lock", ".game-operation.lock"},
      {".manifest.lock", ".stitching-experiments.lock"},
  }};
  for (const auto& [aliased, target] : lock_pairs) {
    const fs::path before_rename = root / (std::string("one-lock-from") + aliased + target);
    const fs::path one_lock = root / (std::string("one-lock-to") + aliased + target);
    auto fixture = open_store(before_rename);
    auto fixture_row = make_record(fixture, "session", 1);
    ok &= expect(
        SaveStitchingExperiment(fixture, fixture_row).ok() && hm::game_operation::Inspect(before_rename).ok(),
        "save a row in a game whose locks will be one file");
    fs::rename(before_rename, one_lock);
    const fs::path state = one_lock / "_hockeymon";
    const auto one_lock_owner = read_file(state / "stitching-experiments/owner.yaml");
    fs::remove(state / aliased);
    fs::create_hard_link(state / target, state / aliased);
    const auto refused = OpenOrRecoverStitchingExperimentStore(one_lock);
    ok &= expect(
        !refused.ok() && absl::IsFailedPrecondition(refused.status()) &&
            refused.status().message().find(aliased) != std::string::npos &&
            refused.status().message().find(" in " + state.string() + " ") != std::string::npos &&
            refused.status().message().find("one file") != std::string::npos && kept_histories(one_lock).empty() &&
            staged_replacements(one_lock).empty() &&
            read_file(state / "stitching-experiments/owner.yaml") == one_lock_owner,
        std::string("locks that are one file are reported, not waited on: ") + aliased + " and " + target);
  }

  // A directory whose name is not valid text does not survive being written
  // into an owner marker. No store can be published for it that the next open
  // would accept, so none is, however often the dialog is opened.
  // "Montréal" with its é as the single Latin-1 byte, which is not UTF-8.
  const fs::path unwritable_name = root /
      "Lions & Montr\xE9"
      "al";
  (void)open_store(unwritable_name);
  for (int attempt = 0; attempt < 2; ++attempt) {
    const auto unrecordable = OpenOrRecoverStitchingExperimentStore(unwritable_name);
    ok &= expect(
        !unrecordable.ok() && unrecordable.status().message().find("left as it is") != std::string::npos &&
            unrecordable.status().message().find("cannot be recorded") != std::string::npos &&
            kept_histories(unwritable_name).empty() && staged_replacements(unwritable_name).empty(),
        "a game directory whose name cannot be recorded keeps its history and gains no kept copies");
  }

  // The same wait once more, with a different real game moved into the path.
  // Its history was saved for the name it had, so it looks like one to keep
  // aside, and when that game is opened it will be. This open was for the
  // game that was there, though, and ends.
  auto vacated = open_store(root / "vacated-game");
  write_file(vacated.directory / "index.yaml", "experiments: [unterminated");
  auto incoming = make_history(root / "incoming-game");
  const auto incoming_owner = read_file(incoming.store.directory / "owner.yaml");
  const auto incoming_index = read_file(incoming.store.directory / "index.yaml");
  const fs::path vacated_path = vacated.game_directory;
  const int vacated_lock =
      ::open((vacated_path / "_hockeymon/.stitching-experiments.lock").c_str(), O_RDWR | O_CLOEXEC);
  if (vacated_lock < 0 || ::flock(vacated_lock, LOCK_EX) != 0)
    throw std::runtime_error("Cannot hold the vacated game's store lock");
  absl::StatusOr<StitchingExperimentStoreOpening> vacating = absl::UnknownError("the open did not run");
  std::atomic<pid_t> vacating_thread{0};
  std::thread vacater([&] {
    vacating_thread = static_cast<pid_t>(::syscall(SYS_gettid));
    vacating = OpenOrRecoverStitchingExperimentStore(vacated_path);
  });
  const bool vacater_waited = wait_until_locked_out(vacating_thread);
  fs::rename(vacated_path, root / "vacated-moved");
  fs::rename(incoming.store.game_directory, vacated_path);
  ::flock(vacated_lock, LOCK_UN);
  ::close(vacated_lock);
  vacater.join();
  ok &= expect(vacater_waited, "the open was waiting for the store lock when another game took its path");
  ok &= expect(
      !vacating.ok() && absl::IsAborted(vacating.status()) &&
          read_file(vacated_path / store_path / "owner.yaml") == incoming_owner &&
          read_file(vacated_path / store_path / "index.yaml") == incoming_index &&
          kept_histories(vacated_path).empty() && kept_histories(root / "vacated-moved").empty() &&
          read_file(root / "vacated-moved" / store_path / "index.yaml") == "experiments: [unterminated",
      "a different game moved into the path during an open is not recovered by that open");

  // A game renamed with a link left at its old name. The link is not a second
  // name the history could be in use under: opening it leads to the new name.
  // So the history is kept aside as after any rename, and the dialog is not
  // sent to a path that brings it straight back here.
  auto renamed_linked = make_history(root / "linked-old-name");
  const fs::path linked_old = renamed_linked.store.game_directory;
  const fs::path linked_new = root / "linked-new-name";
  fs::rename(linked_old, linked_new);
  fs::create_directory_symlink(linked_new, linked_old);
  const auto by_new_name = OpenOrRecoverStitchingExperimentStore(linked_new);
  ok &= expect(
      by_new_name.ok() && by_new_name->unusable.size() == 1 &&
          by_new_name->notice.find("saved for " + linked_old.string() + ", but this game is " + linked_new.string()) !=
              std::string::npos &&
          fresh_store(by_new_name->store, linked_new),
      "a game renamed with a link left at the old name has its history kept aside, as after any rename");
  const auto by_old_name = OpenOrRecoverStitchingExperimentStore(linked_old);
  ok &= expect(
      by_old_name.ok() && by_old_name->notice.empty() && by_old_name->store.game_directory == linked_new &&
          by_old_name->unusable == by_new_name->unusable,
      "and opening it through the old name opens the same store");

  // What counts as another name is exactly what the strict open would accept.
  // A recorded name that is this directory spelled differently is not one:
  // the strict open compares text, so that name could never open the history.
  auto respelled = make_history(root / "respelled");
  auto respelled_marker = YAML::Load(read_file(respelled.store.directory / "owner.yaml"));
  const std::string doubled = root.string() + "//respelled";
  respelled_marker["game_directory"] = doubled;
  write_file(respelled.store.directory / "owner.yaml", YAML::Dump(respelled_marker) + "\n");
  const auto by_text = OpenOrRecoverStitchingExperimentStore(respelled.store.game_directory);
  ok &= expect(
      by_text.ok() && by_text->unusable.size() == 1 &&
          by_text->notice.find(
              "saved for " + doubled + ", but this game is " + respelled.store.game_directory.string()) !=
              std::string::npos &&
          fresh_store(by_text->store, respelled.store.game_directory),
      "a recorded name that only spells this directory differently is not a name the history can be opened under");

  // Nor is an old directory whose private state is now a link to the state
  // that moved: the strict open does not follow such a link.
  auto state_linked = make_history(root / "state-linked-old");
  const fs::path state_old = state_linked.store.game_directory;
  const fs::path state_new = root / "state-linked-new";
  fs::rename(state_old, state_new);
  fs::create_directories(state_old);
  fs::create_directory_symlink(state_new / "_hockeymon", state_old / "_hockeymon");
  const auto by_state = OpenOrRecoverStitchingExperimentStore(state_new);
  ok &= expect(
      by_state.ok() && by_state->unusable.size() == 1 &&
          by_state->notice.find("saved for " + state_old.string() + ", but this game is " + state_new.string()) !=
              std::string::npos &&
          fresh_store(by_state->store, state_new),
      "an old directory whose private state is a link here is not a name the history can be opened under");

  // Whether the recorded name is another name of this directory has to be
  // answered. A name that cannot be looked up, for any reason but its being
  // gone, is not an answer: a history in use under it must not be set aside on
  // the strength of a failed lookup.
  if (::geteuid() != 0) {
    auto unreachable = make_history(root / "unreachable-name");
    fs::create_directories(root / "no-entry/inside");
    auto unreachable_marker = YAML::Load(read_file(unreachable.store.directory / "owner.yaml"));
    unreachable_marker["game_directory"] = (root / "no-entry/inside/game").string();
    write_file(unreachable.store.directory / "owner.yaml", YAML::Dump(unreachable_marker) + "\n");
    const auto unreachable_owner = read_file(unreachable.store.directory / "owner.yaml");
    fs::permissions(root / "no-entry", fs::perms::none);
    const auto unanswered = OpenOrRecoverStitchingExperimentStore(unreachable.store.game_directory);
    fs::permissions(root / "no-entry", fs::perms::owner_all);
    ok &= expect(
        !unanswered.ok() && absl::IsInternal(unanswered.status()) &&
            unanswered.status().message().find("Cannot tell whether " + (root / "no-entry/inside/game").string()) !=
                std::string::npos &&
            read_file(unreachable.store.directory / "owner.yaml") == unreachable_owner &&
            kept_histories(unreachable.store.game_directory).empty() &&
            staged_replacements(unreachable.store.game_directory).empty(),
        "a recorded name that cannot be looked up is reported, and the history stays");
  }

  // What recovery finds out about the recorded name, it finds out before it has
  // the locks, about the store that is there then. Another open can replace
  // that store in the meantime with one whose marker reads the same. This one
  // then starts again rather than judge the newcomer by the old one's answer.
  // Here admission is held, so recovery sleeps between its attempts to take
  // it, which is after the lookup; the store is swapped while it sleeps.
  auto overtaken = make_history(root / "overtaken-from");
  const fs::path overtaken_game = root / "overtaken-to";
  fs::rename(overtaken.store.game_directory, overtaken_game);
  const fs::path overtaken_store = overtaken_game / store_path;
  absl::StatusOr<StitchingExperimentStoreOpening> overtaking = absl::UnknownError("the open did not run");
  std::atomic<pid_t> overtaking_thread{0};
  bool overtaker_slept = false;
  std::string swapped_owner, swapped_index;
  {
    auto held_admission = hm::game_operation::Lock::Acquire(overtaken_game);
    if (!held_admission.ok())
      throw std::runtime_error("Cannot hold admission on the overtaken game");
    std::thread overtaker([&] {
      overtaking_thread = static_cast<pid_t>(::syscall(SYS_gettid));
      overtaking = OpenOrRecoverStitchingExperimentStore(overtaken_game);
    });
    overtaker_slept = wait_until_in(overtaking_thread, {SYS_clock_nanosleep, SYS_nanosleep});
    // Another store under the same name, with the same marker text.
    fs::rename(overtaken_store, overtaken_game / "_hockeymon/overtaken-store");
    fs::create_directories(overtaken_store / "sessions");
    fs::copy_file(overtaken_game / "_hockeymon/overtaken-store/owner.yaml", overtaken_store / "owner.yaml");
    write_file(
        overtaken_store / "index.yaml", "version: 1\nexperiments: []\nselected_by_count: {}\nreservations: {}\n");
    swapped_owner = read_file(overtaken_store / "owner.yaml");
    swapped_index = read_file(overtaken_store / "index.yaml");
    held_admission->reset();
    overtaker.join();
  }
  ok &= expect(overtaker_slept, "recovery was waiting for admission when the store was replaced");
  ok &= expect(
      !overtaking.ok() && absl::IsAborted(overtaking.status()) &&
          overtaking.status().message().find("changed while they were being opened") != std::string::npos &&
          read_file(overtaken_store / "owner.yaml") == swapped_owner &&
          read_file(overtaken_store / "index.yaml") == swapped_index && kept_histories(overtaken_game).empty() &&
          staged_replacements(overtaken_game).empty(),
      "a store that replaced the one looked up is not judged by what the old one's name led to");

  // Whatever stops a replacement after the history has moved, the history goes
  // back under the store's name before the locks are released, so that no
  // opener finds that name free. That includes running out of memory, which
  // is an exception rather than a status and has nothing to allocate with.
  auto interrupted = open_store(root / "interrupted");
  write_file(interrupted.directory / "index.yaml", "experiments: [unterminated");
  ::setenv("HSTREAM_TEST_EXPERIMENT_REPLACEMENT_FAILURE", "inventory", 1);
  const auto out_of_memory = OpenOrRecoverStitchingExperimentStore(interrupted.game_directory);
  ::unsetenv("HSTREAM_TEST_EXPERIMENT_REPLACEMENT_FAILURE");
  ok &= expect(
      !out_of_memory.ok() && absl::IsResourceExhausted(out_of_memory.status()) &&
          read_file(interrupted.directory / "index.yaml") == "experiments: [unterminated" &&
          fs::is_directory(interrupted.directory / "sessions") && kept_histories(interrupted.game_directory).empty() &&
          staged_replacements(interrupted.game_directory).empty(),
      "a replacement stopped by an exception leaves the history in place and nothing staged");
  // A publication that fails comes after the inventory has accepted the
  // layout. The history goes back all the same, and the published inventory is
  // the one from before: the check in between publishes nothing.
  const bool interrupted_current = hm::game_storage::RefreshManifest(interrupted.game_directory, "test").ok();
  const auto interrupted_inventory = read_file(interrupted.game_directory / "_hockeymon/manifest.json");
  ::setenv("HSTREAM_TEST_EXPERIMENT_REPLACEMENT_FAILURE", "publish", 1);
  const auto unpublished = OpenOrRecoverStitchingExperimentStore(interrupted.game_directory);
  ::unsetenv("HSTREAM_TEST_EXPERIMENT_REPLACEMENT_FAILURE");
  ok &= expect(
      !unpublished.ok() && absl::IsInternal(unpublished.status()) &&
          unpublished.status().message().find("It was left as it is: Cannot publish a new experiment history") !=
              std::string::npos &&
          read_file(interrupted.directory / "index.yaml") == "experiments: [unterminated" &&
          kept_histories(interrupted.game_directory).empty() &&
          staged_replacements(interrupted.game_directory).empty() && interrupted_current &&
          read_file(interrupted.game_directory / "_hockeymon/manifest.json") == interrupted_inventory,
      "a publication that fails leaves the history in place and the inventory as it was published");
  // A rename can happen and its reply be lost, as on NFS. Each one is then
  // settled by where the entry is, and the replacement goes through.
  ::setenv("HSTREAM_TEST_EXPERIMENT_REPLACEMENT_FAILURE", "rename-reply", 1);
  const auto resumed = OpenOrRecoverStitchingExperimentStore(interrupted.game_directory);
  ::unsetenv("HSTREAM_TEST_EXPERIMENT_REPLACEMENT_FAILURE");
  ok &= expect(
      resumed.ok() && resumed->unusable.size() == 1 &&
          read_file(resumed->kept / "index.yaml") == "experiments: [unterminated" &&
          fresh_store(resumed->store, interrupted.game_directory),
      "the same history is kept aside by the next open, though every rename's reply is lost");

  // Keeping a history aside lengthens every path under it and adds a store, so
  // the game inventory can refuse the result after accepting the game as it
  // was. Nothing may stay moved or added then: every operation on the game
  // needs the inventory.
  auto crowded = open_store(root / "crowded-from");
  auto crowded_row = make_record(crowded, "session", 1);
  ok &= expect(SaveStitchingExperiment(crowded, crowded_row).ok(), "save a row in a game near its inventory limit");
  const fs::path crowded_game = root / "crowded-to";
  fs::rename(crowded.game_directory, crowded_game);
  const auto crowded_owner = read_file(crowded_game / store_path / "owner.yaml");
  const auto crowded_index = read_file(crowded_game / store_path / "index.yaml");
  const auto inventoried = [&]() -> size_t {
    if (!hm::game_storage::RefreshManifest(crowded_game, "test").ok())
      return 0;
    const auto manifest = read_file(crowded_game / "_hockeymon/manifest.json");
    size_t entries = 0;
    for (size_t at = manifest.find("\n{\"path\":"); at != std::string::npos; at = manifest.find("\n{\"path\":", at + 1))
      ++entries;
    return entries;
  };
  // Adds or removes filler files, each one inventory entry.
  size_t filler_files = 0;
  const auto fill = [&](long change) {
    const fs::path filler = crowded_game / "_hockeymon/filler";
    const int directory = ::open(filler.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (directory < 0)
      throw std::runtime_error("Cannot open the filler directory");
    for (; change > 0; --change) {
      const int file =
          ::openat(directory, std::to_string(filler_files++).c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
      if (file < 0)
        throw std::runtime_error("Cannot fill the crowded game");
      ::close(file);
    }
    for (; change < 0; ++change) {
      if (filler_files == 0 || ::unlinkat(directory, std::to_string(--filler_files).c_str(), 0) != 0)
        throw std::runtime_error("Cannot make room in the crowded game");
    }
    ::close(directory);
  };
  // hm::game_storage inventories at most this many entries. Two below it, the
  // game is accepted as it is and refused with a new store's four entries.
  const long inventory_limit = 100000;
  // Every lock file recovery takes is in the inventory before it is counted.
  ok &= expect(hm::game_operation::Inspect(crowded_game).ok(), "inspect the crowded game");
  fs::create_directories(crowded_game / "_hockeymon/filler");
  fill(inventory_limit - 2 - static_cast<long>(inventoried()));
  // A staged store that cannot be removed still counts, so the error names it.
  ::setenv("HSTREAM_TEST_EXPERIMENT_REPLACEMENT_FAILURE", "unstage", 1);
  const auto littered = OpenOrRecoverStitchingExperimentStore(crowded_game);
  ::unsetenv("HSTREAM_TEST_EXPERIMENT_REPLACEMENT_FAILURE");
  const auto litter = staged_replacements(crowded_game);
  ok &= expect(
      !littered.ok() && litter.size() == 1 && littered.status().message().find("left as it is") != std::string::npos &&
          littered.status().message().find(litter.front().string() + " was left behind") != std::string::npos &&
          kept_histories(crowded_game).empty() && read_file(crowded_game / store_path / "index.yaml") == crowded_index,
      "a staged store that was left behind is named, and the history is back in place");
  for (const auto& left : litter)
    fs::remove_all(left);
  // The inventory as it is published now: a replacement that is put back must
  // never have described the game as it was in between.
  const bool inventory_current = hm::game_storage::RefreshManifest(crowded_game, "test").ok();
  const auto published_inventory = read_file(crowded_game / "_hockeymon/manifest.json");
  const auto crowded_opening = OpenOrRecoverStitchingExperimentStore(crowded_game);
  ok &= expect(
      !crowded_opening.ok() && absl::IsResourceExhausted(crowded_opening.status()) &&
          crowded_opening.status().message().find("left as it is") != std::string::npos &&
          crowded_opening.status().message().find("does not accept a kept copy beside a new history") !=
              std::string::npos &&
          crowded_opening.status().message().find("left behind") == std::string::npos && inventory_current &&
          read_file(crowded_game / "_hockeymon/manifest.json") == published_inventory,
      "a kept copy the game inventory refuses is the reason the history stays, and the inventory was not touched");
  ok &= expect(
      kept_histories(crowded_game).empty() && staged_replacements(crowded_game).empty() &&
          read_file(crowded_game / store_path / "owner.yaml") == crowded_owner &&
          read_file(crowded_game / store_path / "index.yaml") == crowded_index &&
          fs::is_directory(crowded_game / store_path / "sessions/session") &&
          static_cast<long>(inventoried()) == inventory_limit - 2,
      "the history is put back exactly as it was, two entries below the limit, and the inventory still refreshes");
  fill(-8);
  // Once the game has room the history is kept aside. Here the game is opened
  // through a link, and the link is pointed at another game while recovery
  // runs: as soon as the staged store appears, with an inventory scan of this
  // size still to come. The open that follows recovery goes by path, and so
  // does the caller afterwards, so it must end instead of returning one game's
  // store for a path that now names another, or creating a store there.
  const fs::path other_game = root / "crowded-other";
  const fs::path game_link = root / "crowded-link";
  fs::create_directories(other_game / "_hockeymon");
  fs::create_directory_symlink(crowded_game, game_link);
  std::atomic<bool> give_up{false};
  std::thread retarget([&] {
    try {
      while (!give_up && staged_replacements(crowded_game).empty())
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      if (give_up)
        return;
      fs::create_directory_symlink(other_game, root / "crowded-link-next");
      fs::rename(root / "crowded-link-next", game_link);
    } catch (const std::exception&) {
    }
  });
  const auto repointed = OpenOrRecoverStitchingExperimentStore(game_link);
  give_up = true;
  retarget.join();
  const auto crowded_kept = kept_histories(crowded_game);
  if (!expect(crowded_kept.size() == 1, "the recovery behind the re-pointed link kept the history aside"))
    return false;
  ok &= expect(
      !repointed.ok() && absl::IsAborted(repointed.status()) && crowded_kept.size() == 1 &&
          repointed.status().message().find("They were kept in " + crowded_kept.front().string()) !=
              std::string::npos &&
          repointed.status().message().find("The game was replaced") != std::string::npos &&
          fs::read_symlink(game_link) == other_game && !fs::exists(other_game / store_path),
      "a link pointed at another game during recovery ends the open, says what was kept, and creates nothing there");
  // Nothing has refreshed the inventory since but that open itself.
  const auto settled = read_file(crowded_game / "_hockeymon/manifest.json");
  ok &= expect(
      settled.find("\"_hockeymon/" + crowded_kept.front().filename().string() + "/index.yaml\"") != std::string::npos &&
          settled.find("\"_hockeymon/stitching-experiments/owner.yaml\"") != std::string::npos &&
          settled.find("\"_hockeymon/stitching-experiments/index.yaml\"") != std::string::npos &&
          settled.find("\"_hockeymon/stitching-experiments/sessions\"") != std::string::npos &&
          settled.find(".stitching-experiments-new-") == std::string::npos,
      "the recovered game's inventory lists the kept history and the new store, and nothing staged");
  // Nothing has opened the new store yet, so this is what was published: all
  // of it, as a strict reader waiting on the lock would have found it.
  ok &= expect(
      fs::is_directory(crowded_game / store_path / "sessions") &&
          YAML::Load(read_file(crowded_game / store_path / "owner.yaml"))["game_directory"].as<std::string>() ==
              crowded_game.string() &&
          YAML::Load(read_file(crowded_game / store_path / "index.yaml"))["experiments"].size() == 0 &&
          staged_replacements(crowded_game).empty(),
      "the new store is complete when it is published");
  const auto roomier = OpenOrRecoverStitchingExperimentStore(crowded_game);
  ok &= expect(
      roomier.ok() && roomier->notice.empty() && roomier->unusable == crowded_kept &&
          read_file(crowded_kept.front() / "index.yaml") == crowded_index && fresh_store(roomier->store, crowded_game),
      "the history kept aside by that recovery is listed, and the game has its new store");
  return ok;
}

bool run(const fs::path& root) {
  bool ok = true;
  ok &= manual_match_settings(root / "manual-settings");
  ok &= lens_settings(root / "lens-settings");
  ok &= resolution_settings(root / "resolution-settings");
  ok &= playback_start_settings(root / "playback-settings");
  ok &= rewritten_reference_settings(root / "rewritten-reference-settings");
  ok &= matcher_settings(root / "matcher-settings");
  ok &= stopped_process_with_corrupt_config(root / "stopped-corrupt-config");
  ok &= retained_main_counts(root / "retained-main-counts");
  {
    auto signed_references = open_store(root / "signed-references");
    auto record = make_record(signed_references, "session-a", 1, 3, "-00:00:01.125");
    ok &= expect(SaveStitchingExperiment(signed_references, record).ok(), "save a fractional negative reference");
    auto reopened = LoadStitchingExperimentStore(signed_references);
    ok &= expect(
        reopened.ok() && reopened->experiments.size() == 1 &&
            reopened->experiments[0].workspace.settings.stitch_frame_time == "-00:00:01.125",
        "reopening preserves a fractional negative reference");
  }
  {
    auto interrupted = open_store(root / "partial-preparation");
    auto baseline = make_record(interrupted, "session-a", 1);
    auto players = make_record(interrupted, "session-a", 2);
    players.baseline_sequence = baseline.sequence;
    players.selection_owner_sequence = players.sequence;
    players.selection_owner_workspace_key =
        players.workspace.game_directory.lexically_relative(interrupted.directory).generic_string();
    const auto baseline_config = read_file(baseline.workspace.game_directory / "_hockeymon/config.yaml");
    write_file(baseline.workspace.game_directory / "_hockeymon/config.yaml", "{}\n");
    ok &= expect(!SaveStitchingExperiment(interrupted, baseline).ok(), "inject a baseline preparation save failure");
    ok &= expect(
        !SaveStitchingExperiment(interrupted, players).ok(),
        "a dependent sequence without its workspace key cannot be saved");
    players.baseline_workspace_key =
        baseline.workspace.game_directory.lexically_relative(interrupted.directory).generic_string();
    ok &= expect(
        !SaveStitchingExperiment(interrupted, players).ok(),
        "an existing workspace from a failed baseline save cannot satisfy a durable dependency");
    auto reopened = LoadStitchingExperimentStore(interrupted);
    ok &= expect(
        reopened.ok() && reopened->experiments.empty(),
        "reopening partial preparation cannot restore an orphan Players row");
    write_file(baseline.workspace.game_directory / "_hockeymon/config.yaml", baseline_config);
    ok &= expect(
        SaveStitchingExperiment(interrupted, baseline).ok() && SaveStitchingExperiment(interrupted, players).ok(),
        "durably saved baseline and self-owned Players dependencies remain supported");
    auto partial_catalog = YAML::Load(read_file(interrupted.directory / "index.yaml"));
    YAML::Node orphan(YAML::NodeType::Sequence);
    orphan.push_back(YAML::Clone(partial_catalog["experiments"][1]));
    partial_catalog["experiments"] = orphan;
    write_file(interrupted.directory / "index.yaml", YAML::Dump(partial_catalog));
    ok &= expect(
        !LoadStitchingExperimentStore(interrupted).ok(), "reopening rejects a catalog whose baseline row disappeared");
  }
  auto store = open_store(root / "games-a" / "same-name");
  auto other_game = open_store(root / "games-b" / "same-name");
  ok &= expect(
      store.directory == fs::canonical(store.game_directory) / "_hockeymon/stitching-experiments",
      "all experiment data lives inside its canonical game");
  ok &= expect(store.directory != other_game.directory, "same-named games never share history");
  fs::create_directory_symlink(store.game_directory, root / "game-alias");
  auto alias = OpenStitchingExperimentStore(root / "game-alias");
  ok &= expect(alias.ok() && alias->directory == store.directory, "a game alias resolves to the same owned store");

  auto ordinary = make_record(store, "session-a", 1);
  ordinary.source_config_revision = std::string(64, 'a');
  ordinary.state = "complete";
  ordinary.artifact_generation_id = "ordinary-artifact-generation";
  ok &=
      expect(SaveStitchingExperiment(store, ordinary).ok() && ordinary.revision == 1, "save a completed ordinary row");
  auto stale = ordinary;
  ordinary.state = "failed";
  ordinary.failure = "Retained diagnostic after a later operation";
  ok &=
      expect(SaveStitchingExperiment(store, ordinary).ok() && ordinary.revision == 2, "new row revisions are durable");
  stale.state = "queued";
  ok &= expect(absl::IsAborted(SaveStitchingExperiment(store, stale)), "another dialog cannot overwrite a newer row");
  auto additional = make_record(store, "session-b", 1);
  ok &= expect(
      SaveStitchingExperiment(store, additional).ok(), "a second session merges its new row into current history");
  auto restored = LoadStitchingExperimentStore(store);
  if (!expect(restored.ok() && restored->experiments.size() == 2, "reopen restores all existing rows"))
    return false;
  ok &= expect(
      restored->experiments[0].workspace.settings.rink_rotation_degrees ==
          ordinary.workspace.settings.rink_rotation_degrees,
      "persistent settings preserve calibrated floating-point precision");
  ok &= expect(
      restored->experiments[0].artifact_generation_id == ordinary.artifact_generation_id &&
          restored->experiments[0].failure == ordinary.failure,
      "restored rows retain artifact identity and failure diagnostics");
  ok &= expect(
      restored->experiments[0].source_config_revision == ordinary.source_config_revision &&
          restored->experiments[1].source_config_revision.empty(),
      "source snapshot revisions survive reopening while legacy rows remain readable");
  auto changed_source = ordinary;
  changed_source.source_config_revision = std::string(64, 'b');
  ok &= expect(
      !SaveStitchingExperiment(store, changed_source).ok(), "saved source snapshot provenance cannot be replaced");

  auto owner = make_record(store, "session-a", 2);
  owner.baseline_sequence = 1;
  owner.baseline_workspace_key = ordinary.workspace.game_directory.lexically_relative(store.directory).generic_string();
  owner.reservation_token = "count-group-nonce";
  auto contender = make_record(store, "session-b", 2);
  const auto reserve =
      ReserveStitchingExperimentFrameCount(store, 2, 10 * kPlayerFrameSecond, owner.workspace, owner.reservation_token);
  ok &= expect(reserve.ok() && !reserve->has_value(), "reserve a new count before baseline or scan launch");
  ok &= expect(
      ReserveStitchingExperimentFrameCount(store, 2, 10 * kPlayerFrameSecond, owner.workspace, owner.reservation_token)
          .ok(),
      "the same count owner can resume its reservation idempotently");
  ok &= expect(
      !ReserveStitchingExperimentFrameCount(store, 2, 10 * kPlayerFrameSecond, contender.workspace, "other-group").ok(),
      "another dialog cannot duplicate an unfinished count's baseline or scan");
  ok &= expect(
      !ReleaseStitchingExperimentFrameCount(store, 2, owner.workspace, "wrong-token").ok(),
      "a count reservation cannot be released without its owner nonce");
  ok &= expect(SaveStitchingExperiment(store, owner).ok(), "queued owner persists its reservation nonce");
  owner.state = "scan";
  owner.process_token = "runner-process-token";
  owner.process_session_id = ::getpid();
  ok &= expect(SaveStitchingExperiment(store, owner).ok(), "persist process intent before launching a scan");
  ok &= expect(!DiscardStitchingExperimentStore(store).ok(), "active process intent blocks discard");
  auto during_scan = LoadStitchingExperimentStore(store);
  ok &= expect(
      during_scan.ok() && during_scan->experiments.back().process_token == owner.process_token &&
          during_scan->experiments.back().reservation_token == owner.reservation_token,
      "runner and count-group ownership survive reopening independently");
  owner.state = "frozen";
  owner.process_token.clear();
  owner.process_session_id = 0;
  const auto plan = make_plan(store.game_directory, 2);
  install_plan(owner, plan);
  auto wrong_nonce = owner;
  wrong_nonce.reservation_token = "wrong-token";
  ok &= expect(!SaveStitchingExperiment(store, wrong_nonce, true).ok(), "freezing cannot steal a count reservation");
  ok &= expect(
      SaveStitchingExperiment(store, owner, true).ok(),
      "publish a stopped frozen count owner and consume its reservation");
  auto reuse =
      ReserveStitchingExperimentFrameCount(store, 2, 10 * kPlayerFrameSecond, contender.workspace, "another-group");
  ok &= expect(
      reuse.ok() && reuse->has_value() && (**reuse).selection_fingerprint == plan.fingerprint,
      "the same count returns the existing selection after reopening");
  auto wrong_reference = make_record(store, "session-c", 1, 2, "00:00:11");
  ok &= expect(
      !ReserveStitchingExperimentFrameCount(
           store, 2, 11 * kPlayerFrameSecond, wrong_reference.workspace, "different-reference")
           .ok(),
      "reference conflicts never create an alternate same-count selection");
  owner.state = "failed";
  owner.failure = "Matcher model failed after inputs were frozen";
  ok &= expect(SaveStitchingExperiment(store, owner).ok(), "a failed solve retains its frozen plan");
  reuse = ReserveStitchingExperimentFrameCount(store, 2, 10 * kPlayerFrameSecond, contender.workspace, "another-group");
  ok &= expect(reuse.ok() && reuse->has_value(), "stopped failed owners remain reusable");
  owner.state = "quarantined";
  ok &= expect(SaveStitchingExperiment(store, owner).ok(), "persist an uncertain process owner honestly");
  ok &= expect(
      !ReserveStitchingExperimentFrameCount(store, 2, 10 * kPlayerFrameSecond, contender.workspace, "another-group")
           .ok(),
      "quarantined owners cannot lend their frame sets");
  ok &= expect(!DiscardStitchingExperimentStore(store).ok(), "quarantined workspaces cannot be discarded");
  owner.state = "failed";
  ok &= expect(SaveStitchingExperiment(store, owner).ok(), "proven shutdown permits a stopped owner state");

  auto count_three = make_record(store, "session-c", 2, 3);
  count_three.state = "frozen";
  install_plan(count_three, make_plan(store.game_directory, 3));
  ok &=
      expect(SaveStitchingExperiment(store, count_three, true).ok(), "a second count keeps its independent selection");
  restored = LoadStitchingExperimentStore(store);
  ok &= expect(restored.ok() && restored->selected_by_count.size() == 2, "reopening retains both count selections");

  auto replacement = make_record(store, "session-d", 1);
  replacement.state = "frozen";
  auto replacement_plan = plan;
  replacement_plan.selected[1].pair.cameras[0].source_pts_ns += 123;
  replacement_plan.fingerprint = *PlayerFrameSelectionFingerprint(replacement_plan);
  install_plan(replacement, replacement_plan);
  const auto before_conflict = read_file(store.directory / "index.yaml");
  ok &= expect(
      !SaveStitchingExperiment(store, replacement, true).ok() && replacement.revision == 0,
      "history cannot silently replace an established count's selection");
  ok &= expect(
      read_file(store.directory / "index.yaml") == before_conflict,
      "failed selection updates preserve exact catalog bytes");
  YAML::Node main;
  main["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(replacement_plan);
  write_file(store.game_directory / "_hockeymon/config.yaml", YAML::Dump(main));
  ok &= expect(
      !SaveStitchingExperiment(store, replacement, true, plan.fingerprint).ok(),
      "main authority must match the current main plan");
  ok &= expect(
      SaveStitchingExperiment(store, replacement, true, replacement_plan.fingerprint).ok(),
      "an explicitly changed main plan supersedes the historical count default");
  restored = LoadStitchingExperimentStore(store);
  ok &= expect(
      restored.ok() && restored->experiments.size() == 5 && restored->selected_by_count.size() == 2,
      "changing count authority retains older rows and other counts");
  const auto current_authorities = restored->selected_by_count;
  owner.failure = "Retained solve finished after main selected another frame set";
  ok &= expect(
      SaveStitchingExperiment(store, owner, true, plan.fingerprint).ok(),
      "a superseded main-derived solve still saves its result");
  restored = LoadStitchingExperimentStore(store);
  ok &= expect(
      restored.ok() && restored->experiments.size() == 5 && restored->selected_by_count == current_authorities &&
          std::any_of(
              restored->experiments.begin(),
              restored->experiments.end(),
              [&](const auto& record) {
                return record.workspace.game_directory == owner.workspace.game_directory &&
                    record.failure == owner.failure && record.selection_fingerprint == plan.fingerprint;
              }),
      "late completion preserves both immutable histories and the newer count authority");
  main["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(make_plan(store.game_directory, 3));
  write_file(store.game_directory / "_hockeymon/config.yaml", YAML::Dump(main));
  ok &= expect(
      SaveStitchingExperiment(store, owner, true, plan.fingerprint).ok(),
      "a main frame-count change also permits completion of the retained solve");
  restored = LoadStitchingExperimentStore(store);
  ok &= expect(
      restored.ok() && restored->selected_by_count == current_authorities,
      "a late result cannot republish authority after main changes frame count");

  // Competing processes must merge while holding the store lock, not publish
  // independent copies of the catalog read before taking that lock.
  auto merge_a = make_record(store, "concurrent-a", 1, 4);
  auto merge_b = make_record(store, "concurrent-b", 1, 4);
  const auto concurrent_writers = [&](const auto& update, absl::StatusCode expected_conflict) {
    std::array<pid_t, 2> children;
    for (size_t index = 0; index < children.size(); ++index) {
      children[index] = ::fork();
      if (children[index] == 0) {
        const absl::Status status = update(index);
        ::_exit(status.ok() ? 0 : status.code() == expected_conflict ? 1 : 2);
      }
      if (children[index] < 0)
        throw std::runtime_error("Cannot start concurrent catalog fixture");
    }
    int successes = 0;
    for (pid_t child : children) {
      int status = 0;
      if (::waitpid(child, &status, 0) < 0 || !WIFEXITED(status) || WEXITSTATUS(status) > 1)
        throw std::runtime_error("Unexpected concurrent catalog update failure");
      if (WEXITSTATUS(status) == 0)
        ++successes;
    }
    return successes;
  };
  ok &= expect(
      concurrent_writers(
          [&](size_t index) { return SaveStitchingExperiment(store, index == 0 ? merge_a : merge_b); },
          absl::StatusCode::kOk) == 2,
      "concurrent inserts for the same count both succeed");
  restored = LoadStitchingExperimentStore(store);
  if (!expect(restored.ok() && restored->experiments.size() == 7, "concurrent writers preserve both new records"))
    return false;
  const auto same_row = restored->experiments.back();
  ok &= expect(
      concurrent_writers(
          [&](size_t index) {
            auto update = same_row;
            update.state = "failed";
            update.failure = index == 0 ? "first attempt" : "second attempt";
            return SaveStitchingExperiment(store, update);
          },
          absl::StatusCode::kAborted) == 1,
      "only one concurrent update may advance the same catalog row revision");
  ok &= expect(
      concurrent_writers(
          [&](size_t index) {
            const auto& record = index == 0 ? merge_a : merge_b;
            return ReserveStitchingExperimentFrameCount(
                       store,
                       4,
                       10 * kPlayerFrameSecond,
                       record.workspace,
                       index == 0 ? "reservation-a" : "reservation-b")
                .status();
          },
          absl::StatusCode::kFailedPrecondition) == 1,
      "only one process reserves a fresh count");

  const auto valid_index = read_file(store.directory / "index.yaml");
  const auto invalid_index = [&](const std::string& contents, const std::string& description) {
    write_file(store.directory / "index.yaml", contents);
    const bool rejected = !LoadStitchingExperimentStore(store).ok();
    const bool preserved = read_file(store.directory / "index.yaml") == contents;
    write_file(store.directory / "index.yaml", valid_index);
    return expect(rejected && preserved, description);
  };
  ok &= invalid_index("[unterminated", "corrupt catalog is reported without resetting history");
  ok &= invalid_index(
      std::string(kMaximumStitchingExperimentCatalogBytes + 1, ' '), "catalog byte bound rejects oversized reads");
  auto invalid = YAML::Load(valid_index);
  invalid["experiments"][0]["key"] = "sessions/../outside";
  ok &= invalid_index(YAML::Dump(invalid), "catalog record paths cannot escape their owned session");
  invalid = YAML::Load(valid_index);
  invalid["selected_by_count"]["2"] = "sessions/missing/candidate";
  ok &= invalid_index(YAML::Dump(invalid), "selected counts cannot silently lose their owner");
  invalid = YAML::Load(valid_index);
  invalid["version"] = 99;
  ok &= invalid_index(YAML::Dump(invalid), "unknown catalog versions fail explicitly");
  invalid = YAML::Load(valid_index);
  invalid["experiments"][0]["source_config_revision"] = std::string(64, 'z');
  ok &= invalid_index(YAML::Dump(invalid), "source config revisions require a SHA-256 hex digest");
  invalid = YAML::Load(valid_index);
  invalid["experiments"][0]["source_config_revision"] = std::string(65, 'a');
  ok &= invalid_index(YAML::Dump(invalid), "source config revisions have a bounded length");
  invalid = YAML::Load(valid_index);
  while (invalid["experiments"].size() <= kMaximumStoredStitchingExperiments)
    invalid["experiments"].push_back(YAML::Clone(invalid["experiments"][0]));
  ok &= invalid_index(YAML::Dump(invalid), "oversized row history fails without eviction");

  const auto owner_file = store.directory / "owner.yaml";
  const auto valid_owner = read_file(owner_file);
  auto foreign_owner = YAML::Load(valid_owner);
  foreign_owner["game_directory"] = other_game.game_directory.string();
  write_file(owner_file, YAML::Dump(foreign_owner));
  ok &= expect(
      !LoadStitchingExperimentStore(store).ok() && !DiscardStitchingExperimentStore(store).ok(),
      "wrong game ownership blocks loading and destructive discard");
  write_file(owner_file, valid_owner);
  fs::rename(store.directory / "index.yaml", store.directory / "index.saved");
  fs::create_symlink(store.directory / "index.saved", store.directory / "index.yaml");
  ok &= expect(!LoadStitchingExperimentStore(store).ok(), "catalog manifests may not be symlinks");
  fs::remove(store.directory / "index.yaml");
  fs::rename(store.directory / "index.saved", store.directory / "index.yaml");
  fs::rename(store.directory / "sessions", store.directory / "sessions.saved");
  fs::create_directory_symlink(store.directory / "sessions.saved", store.directory / "sessions");
  ok &= expect(!LoadStitchingExperimentStore(store).ok(), "session directories may not redirect through symlinks");
  fs::remove(store.directory / "sessions");
  fs::rename(store.directory / "sessions.saved", store.directory / "sessions");
  write_file(store.directory / ".write-abandoned", "incomplete replacement");
  ok &= expect(
      LoadStitchingExperimentStore(store).ok(), "an interrupted staging write leaves the committed index readable");

  auto remove_parent = make_record(store, "remove-parent", 1);
  auto remove_child = make_record(store, "remove-child", 1);
  remove_child.baseline_sequence = remove_parent.sequence;
  remove_child.baseline_workspace_key =
      remove_parent.workspace.game_directory.lexically_relative(store.directory).generic_string();
  ok &= expect(
      SaveStitchingExperiment(store, remove_parent).ok() && SaveStitchingExperiment(store, remove_child).ok(),
      "queued dependencies can span retained sessions");
  const auto parent_key = remove_parent.workspace.game_directory.lexically_relative(store.directory).generic_string();
  const auto child_key = remove_child.workspace.game_directory.lexically_relative(store.directory).generic_string();
  ok &= expect(
      !RemoveStitchingExperiments(store, {parent_key}).ok(), "a surviving dependent prevents removing its input owner");
  ok &= expect(
      RemoveStitchingExperiments(store, {parent_key, child_key}).ok() &&
          !fs::exists(remove_parent.workspace.game_directory) && !fs::exists(remove_child.workspace.game_directory),
      "explicit queued removal discards the selected rows and their private files together");
  ok &= expect(
      !RemoveStitchingExperiments(
           store,
           {merge_a.workspace.game_directory.lexically_relative(store.directory).generic_string(),
            merge_b.workspace.game_directory.lexically_relative(store.directory).generic_string()})
           .ok(),
      "queued count reservations must be released before their workspaces can be removed");

  const fs::path promoted = store.game_directory / "_hockeymon/player-frame-inputs" / plan.fingerprint;
  fs::create_directories(promoted);
  write_file(promoted / "main-input.png", "promoted input sentinel");
  const auto main_config = read_file(store.game_directory / "_hockeymon/config.yaml");
  const fs::path stable_lock = store.game_directory / "_hockeymon/.stitching-experiments.lock";
  // Both Open and Discard must serialize on an inode outside the directory
  // being removed. Locking an old, subsequently unlinked cache lock is unsafe.
  for (bool discard : {false, true}) {
    const int held_lock = ::open(stable_lock.c_str(), O_RDWR | O_CLOEXEC);
    if (held_lock < 0 || ::flock(held_lock, LOCK_EX) != 0)
      throw std::runtime_error("Cannot hold stable game-level store lock");
    int notification[2];
    if (::pipe(notification) != 0)
      throw std::runtime_error("Cannot create lock serialization fixture");
    const pid_t child = ::fork();
    if (child == 0) {
      ::close(held_lock);
      ::close(notification[0]);
      const char ready = 'r';
      if (::write(notification[1], &ready, 1) != 1)
        ::_exit(2);
      const bool success = discard ? DiscardStitchingExperimentStore(store).ok()
                                   : OpenStitchingExperimentStore(store.game_directory).ok();
      const char done = success ? 'y' : 'n';
      if (::write(notification[1], &done, 1) != 1)
        ::_exit(2);
      ::_exit(success ? 0 : 1);
    }
    if (child < 0)
      throw std::runtime_error("Cannot start lock serialization fixture");
    ::close(notification[1]);
    char state = 0;
    if (::read(notification[0], &state, 1) != 1 || state != 'r')
      throw std::runtime_error("Concurrent cache operation did not start");
    pollfd poll_state{notification[0], POLLIN, 0};
    const int early_result = ::poll(&poll_state, 1, 100);
    ::flock(held_lock, LOCK_UN);
    ::close(held_lock);
    ok &= expect(
        early_result == 0,
        discard ? "discard waits for the stable game-level lock" : "reopen waits for the stable game-level lock");
    ok &= expect(
        ::read(notification[0], &state, 1) == 1 && state == 'y',
        "serialized cache operation completes after lock release");
    ::close(notification[0]);
    int status = 0;
    ok &= expect(
        ::waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0,
        "serialized cache worker exits successfully");
  }
  ok &= expect(
      !fs::exists(store.directory) && fs::is_regular_file(stable_lock),
      "explicit discard removes cache data while preserving the stable lock inode");
  ok &= expect(
      read_file(promoted / "main-input.png") == "promoted input sentinel" &&
          read_file(store.game_directory / "_hockeymon/config.yaml") == main_config,
      "discard preserves promoted main inputs and selected main configuration");
  auto reopened = OpenStitchingExperimentStore(store.game_directory);
  if (!expect(reopened.ok(), "opening after explicit discard creates a fresh store"))
    return false;
  auto empty = LoadStitchingExperimentStore(*reopened);
  ok &= expect(
      empty.ok() && empty->experiments.empty() && empty->selected_by_count.empty(),
      "discarded cache does not resurrect deleted rows");
  ok &= expect(
      !SaveStitchingExperiment(*reopened, ordinary).ok(),
      "a stale pre-discard row cannot write into a new empty history");
  ok &= deletion_recovery(root);
  ok &= failed_attempt_removal(root);
  ok &= completed_result_removal(root);
  ok &= workflow_references(root);
  ok &= workflow_preview(root);
  ok &= unusable_history(root);
  return ok;
}

} // namespace

int main() {
  std::string pattern = (fs::temp_directory_path() / "stitch-experiment-store-test-XXXXXX").string();
  std::vector<char> writable(pattern.begin(), pattern.end());
  writable.push_back('\0');
  const char* created = ::mkdtemp(writable.data());
  if (!created)
    return 1;
  struct Cleanup {
    fs::path root;
    ~Cleanup() {
      std::error_code error;
      fs::remove_all(root, error);
    }
  } cleanup{created};
  try {
    return run(cleanup.root) ? 0 : 1;
  } catch (const std::exception& error) {
    std::cerr << "Experiment store fixture failed: " << error.what() << '\n';
    return 1;
  }
}
