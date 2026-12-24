#include "hstream/src/libs/program/ProgramOutputRotation.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <thread>
#include <utility>

#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"

namespace {
using hm::program::DropOutputOfAnotherRotation;
using hm::program::MaskRotationRecordIsStale;
using hm::program::NvidiaNamesRotation;
using hm::program::RecordMaskRotation;
using hm::program::SavedOutputIsOfAnotherRotation;
using hm::program::SavedOutputRotation;
using hm::program::ValidateMaskOfAnotherRotation;
using hm::program::ValidateMaskRotation;

void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}
struct Directory {
  std::filesystem::path path;
  Directory() {
    char name[] = "/tmp/hstream-output-rotation-XXXXXX";
    Check(mkdtemp(name) != nullptr, "Cannot create a game for the rotation record");
    path = name;
  }
  ~Directory() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
};
// A saved game whose rink mask was published for an output of this rotation, by the function that names
// outputs for the stitcher and the mask.
YAML::Node Saved(double rotation, const std::string& hugin = "hstream-stitch-generation-v2\ntoken=4f\n") {
  const auto generation = hm::stitching::stitched_output_generation_id(hugin, rotation, 12050, 3258);
  Check(generation.ok(), generation.status().ToString());
  YAML::Node saved;
  saved["rink"]["stitched_output_generation"] = *generation;
  saved["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "solve";
  saved["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  return saved;
}
} // namespace

int main() {
  try {
    // The rotation a mask was saved for is the one its output's name holds, read back as the same number.
    for (const double angle : {0., 3., -1.5, 2.5, 90., -179.75, 0.1, 1.0 / 3, 1e-7, 123456.789}) {
      const auto read = SavedOutputRotation(Saved(angle));
      Check(read && *read == angle, "A saved output's rotation was not read back: " + std::to_string(angle));
    }
    {
      // An output named before its size was part of the name.
      const auto legacy = hm::stitching::stitched_output_generation_id("maps\n", 4.25);
      YAML::Node saved;
      saved["rink"]["stitched_output_generation"] = legacy.value();
      Check(SavedOutputRotation(saved) == 4.25, "A legacy output name lost its rotation");
      // The Hugin generation is stepped over by its length. Text of its own that looks like the field, or
      // like the header, is not read as either.
      const auto read = SavedOutputRotation(
          Saved(7, "hstream-stitched-output-v1\nhugin-bytes:3\nabcpost-stitch-rotate-degrees:45\noutput-size:1x1\n"));
      Check(read == 7., "The rotation was read out of the Hugin generation's own text");
    }
    // The stitching library reads the same field for a caller that knows the Hugin generation. The two
    // readers give the same angle for every name that library writes.
    for (const auto* hugin : {"maps\n", "hstream-stitch-generation-v2\ntoken=4f\n", "post-stitch-rotate-degrees:9\n"})
      for (const double angle : {0., 3., -2.5, 2.4999999, 12.345678, 359.75})
        for (const bool sized : {false, true}) {
          const auto name = sized ? hm::stitching::stitched_output_generation_id(hugin, angle, 12050, 3258)
                                  : hm::stitching::stitched_output_generation_id(hugin, angle);
          YAML::Node saved;
          saved["rink"]["stitched_output_generation"] = name.value();
          const auto shared = hm::stitching::stitched_output_generation_rotation(*name, hugin);
          Check(
              shared.ok() && SavedOutputRotation(saved) == *shared && *shared == angle,
              "The two readers of an output's rotation differ: " + *name);
        }
    for (const auto* unreadable :
         {"{}",
          "rink: {}",
          "rink: {stitched_output_generation: null}",
          "rink: {stitched_output_generation: [1]}",
          "rink: {stitched_output_generation: another output}",
          "rink: {stitched_output_generation: \"hstream-stitched-output-v1\\nhugin-bytes:\\n\"}",
          "rink: {stitched_output_generation: \"hstream-stitched-output-v1\\nhugin-bytes:99\\nab\"}",
          "rink: {stitched_output_generation: \"hstream-stitched-output-v1\\nhugin-bytes:2\\nabrotate:3\\n\"}",
          "rink: {stitched_output_generation: \"hstream-stitched-output-v1\\nhugin-bytes:2\\nab"
          "post-stitch-rotate-degrees:\\n\"}",
          "rink: {stitched_output_generation: \"hstream-stitched-output-v1\\nhugin-bytes:2\\nab"
          "post-stitch-rotate-degrees:3\"}",
          "rink: {stitched_output_generation: \"hstream-stitched-output-v1\\nhugin-bytes:2\\nab"
          "post-stitch-rotate-degrees:nan\\n\"}",
          "rink: {stitched_output_generation: \"hstream-stitched-output-v1\\nhugin-bytes:2\\nab"
          "post-stitch-rotate-degrees:3 degrees\\n\"}",
          "rink: {stitched_output_generation: \"hstream-stitched-output-v1\\n"
          "hugin-bytes:99999999999999999999999999999\\nab\"}"})
      Check(!SavedOutputRotation(YAML::Load(unreadable)), std::string("A rotation was read from ") + unreadable);

    // A launch plays the saved mask on the output it was saved for, and no other. A game that names no
    // output has nothing to disagree with.
    Check(!SavedOutputIsOfAnotherRotation(Saved(0), 0), "An unrotated game's output is of another rotation");
    Check(!SavedOutputIsOfAnotherRotation(Saved(3), 3), "A game's output is of another rotation than its own");
    Check(!SavedOutputIsOfAnotherRotation(Saved(0), -0.0), "Negative zero is another rotation");
    Check(!SavedOutputIsOfAnotherRotation(YAML::Load("{}"), 5), "A game that names no output names another");
    for (const auto& [saved, launched] :
         {std::pair{3., 0.}, std::pair{0., 3.}, std::pair{3., -3.}, std::pair{3., 3.0000001}, std::pair{2.5, 2.}})
      Check(
          SavedOutputIsOfAnotherRotation(Saved(saved), launched),
          "Another rotation than the saved one was taken for it: " + std::to_string(launched));

    // The angle NVIDIA's stitcher is given: a float printed by a stream, six significant digits.
    for (const double named : {0., 3., -1.5, 2.5, 1.1, 0.1, 12.3457, 359.99, 0.001235, 1e-7, -179.75})
      Check(NvidiaNamesRotation(named), "NVIDIA was said not to name " + std::to_string(named));
    for (const double other : {2.4999999, 12.345678, 1.2345678, 0.00123457891, 123456.789, 3.0000005})
      Check(!NvidiaNamesRotation(other), "NVIDIA was said to name " + std::to_string(other));
    // A rink mask is made only for such an angle. Another one is refused with both: itself and the one
    // NVIDIA's stitcher would be given in its place.
    for (const double named : {0., 3., -1.5, 2.5, 12.3457, 5e-7})
      Check(ValidateMaskRotation(named).ok(), "A mask was refused for " + std::to_string(named));
    for (const auto& [other, given] :
         {std::pair<double, const char*>{2.4999999, "2.5"},
          std::pair<double, const char*>{12.345678, "12.3457"},
          std::pair<double, const char*>{3.0000005, "3"}}) {
      const auto refused = ValidateMaskRotation(other);
      const std::string message(refused.message());
      Check(
          absl::IsFailedPrecondition(refused) && message.find("rotated by ") != std::string::npos &&
              message.find(std::string("six significant digits, ") + given + " for this one") != std::string::npos &&
              message.find(std::string("Set the rotation to ") + given + " degrees") != std::string::npos,
          "A mask for an angle NVIDIA cannot name was not refused by name: " + refused.ToString());
    }

    // The NVIDIA launcher's comparison. With a record, the launch is compared with it.
    const auto recorded = [](const char* text) { return YAML::Load(text); };
    const auto with_record = recorded("stitching: {generated_field_mask_post_stitch_rotate_degrees: 3}");
    Check(!MaskRotationRecordIsStale(with_record, 3), "A launch at the recorded rotation found it stale");
    Check(!MaskRotationRecordIsStale(with_record, 3 + 5e-7), "The launcher's tolerance was not applied");
    Check(
        MaskRotationRecordIsStale(with_record, 0) && MaskRotationRecordIsStale(with_record, -3), "A changed rotation");
    Check(
        MaskRotationRecordIsStale(recorded("stitching: {generated_field_mask_post_stitch_rotate_degrees: 0}"), 2) &&
            !MaskRotationRecordIsStale(recorded("stitching: {generated_field_mask_post_stitch_rotate_degrees: 0}"), 0),
        "A record of no rotation");
    // Without one, a rotated launch always finds the state stale, and an unrotated launch does where the
    // game's own setting is a rotation. A null record is no record.
    for (const auto* none :
         {"{}", "stitching: {}", "stitching: {generated_field_mask_post_stitch_rotate_degrees: null}"}) {
      Check(MaskRotationRecordIsStale(recorded(none), 3), std::string("A rotated launch without a record: ") + none);
      Check(!MaskRotationRecordIsStale(recorded(none), 0), std::string("An unrotated launch without one: ") + none);
    }
    Check(
        MaskRotationRecordIsStale(recorded("stitching: {post_stitch_rotate_degrees: 3}"), 0) &&
            !MaskRotationRecordIsStale(recorded("stitching: {post_stitch_rotate_degrees: 0}"), 0) &&
            !MaskRotationRecordIsStale(recorded("stitching: {post_stitch_rotate_degrees: null}"), 0),
        "An unrotated launch of a game whose own setting is a rotation");
    Check(
        !MaskRotationRecordIsStale(
            recorded("stitching: {post_stitch_rotate_degrees: 3, generated_field_mask_post_stitch_rotate_degrees: 0}"),
            0),
        "The game's own setting was read past a record");
    // The launcher's tolerance holds for the launch and for the game's own setting too: half a millionth of
    // a degree is no rotation.
    Check(!MaskRotationRecordIsStale(recorded("{}"), 5e-7), "A launch within the tolerance of none was rotated");
    Check(
        MaskRotationRecordIsStale(recorded("stitching: {post_stitch_rotate_degrees: 3}"), 5e-7),
        "A launch within the tolerance of none did not read the game's own setting");
    Check(
        !MaskRotationRecordIsStale(recorded("stitching: {post_stitch_rotate_degrees: 5e-7}"), 0),
        "An own setting within the tolerance of none was a rotation");

    // A calibration that is about to make a mask writes the record where that launcher would otherwise make
    // the mask again: before the pass, as that launcher does, so that no published mask is without it.
    Directory game;
    const auto config = hm::game_storage::StatePath(game.path, "config.yaml");
    const auto publish = [&](const YAML::Node& saved) {
      auto lock = hm::stitching::GameConfigTransactionLock::Acquire(game.path);
      Check(lock.ok(), lock.status().ToString());
      const auto status = hm::stitching::publish_game_config(game.path, YAML::Dump(saved));
      Check(status.ok(), status.ToString());
    };
    const auto text = [&] {
      std::ifstream file(config);
      return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    };
    const auto record = [&] {
      return YAML::LoadFile(config.string())["stitching"]["generated_field_mask_post_stitch_rotate_degrees"];
    };
    // Whether the game's record is this angle. A game without one has none.
    const auto recorded_as = [&](double angle) {
      const auto node = record();
      return node.IsScalar() && node.as<double>() == angle;
    };
    // The game names no output yet: its mask is the one about to be made.
    auto maskless = Saved(3);
    maskless.remove("rink");
    publish(maskless);
    auto status = RecordMaskRotation(game.path, "solve", 3);
    Check(status.ok() && recorded_as(3), "The record was not written ahead of its mask: " + status.ToString());
    Check(
        !MaskRotationRecordIsStale(YAML::LoadFile(config.string()), 3),
        "The NVIDIA launcher would still make the recorded mask again");
    // Recorded once: a second call changes nothing, not even the file's bytes.
    auto before = text();
    Check(RecordMaskRotation(game.path, "solve", 3).ok() && text() == before, "The record was written twice");
    // A game whose mask is of this rotation already and has no record gets one too.
    publish(Saved(3));
    status = RecordMaskRotation(game.path, "solve", 3);
    Check(status.ok() && recorded_as(3), "A rotated mask's rotation was not recorded: " + status.ToString());
    // Beside a completed mask of another rotation, a record of this one would make that launcher keep that
    // mask at a launch of this angle: nothing is written. The mask's rotation is compared exactly, not with
    // the launcher's tolerance.
    before = text();
    Check(
        RecordMaskRotation(game.path, "solve", 5).ok() && text() == before,
        "A record was written beside a mask of another rotation");
    auto nearly = Saved(0);
    nearly["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] = 3;
    publish(nearly);
    before = text();
    Check(
        RecordMaskRotation(game.path, "solve", 5e-7).ok() && text() == before,
        "A mask of nearly this rotation was taken for this one");
    // Another calibration's game is not written to.
    publish(maskless);
    before = text();
    Check(
        !RecordMaskRotation(game.path, "another", 3).ok() && text() == before,
        "Another calibration's game was written");
    // A mask made again without rotation replaces a record of one, as that launcher would.
    auto unrotated = Saved(0);
    unrotated["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] = 3;
    publish(unrotated);
    Check(RecordMaskRotation(game.path, "solve", 0).ok() && recorded_as(0), "A record of a rotation stayed");
    // An unrotated game that never had a record gets none.
    publish(Saved(0));
    before = text();
    Check(RecordMaskRotation(game.path, "solve", 0).ok() && text() == before, "An unrotated game got a record");
    // A saved output whose name does not read may be of another rotation, so nothing is written beside it,
    // whatever the calibration's state. Only a game that names no output, by a missing or a null key, has no
    // mask for the record to stand beside.
    for (const char* state : {"complete", "pending"}) {
      auto unread = Saved(3);
      unread["rink"]["stitched_output_generation"] = "another output";
      unread["hstream_ui"]["stitching_calibration"]["status"] = state;
      publish(unread);
      before = text();
      Check(
          RecordMaskRotation(game.path, "solve", 4).ok() && text() == before,
          std::string("A record was written beside a saved output whose name does not read: ") + state);
    }
    {
      auto unnamed_output = Saved(3);
      unnamed_output["rink"]["stitched_output_generation"] = YAML::Node();
      publish(unnamed_output);
      Check(
          RecordMaskRotation(game.path, "solve", 4).ok() && recorded_as(4),
          "A game whose output's name is null did not get the record of its next mask");
    }
    {
      // A name that is no scalar does not read either.
      auto listed = Saved(3);
      listed["rink"]["stitched_output_generation"] = YAML::Load("[1]");
      publish(listed);
      before = text();
      Check(
          RecordMaskRotation(game.path, "solve", 4).ok() && text() == before,
          "A record was written beside a saved output whose name is no scalar");
    }
    {
      // A fresh game and a cleanup reach their first pass with the calibration pending and no output named.
      // The record goes ahead of that pass as it does for a completed calibration.
      auto fresh = Saved(3);
      fresh.remove("rink");
      fresh["hstream_ui"]["stitching_calibration"]["status"] = "pending";
      publish(fresh);
      Check(
          RecordMaskRotation(game.path, "solve", 4).ok() && recorded_as(4),
          "A pending calibration that names no output did not get the record of its mask");
    }
    {
      // The record is written under the settings' lock: while another holder has it nothing is written, and
      // what that holder saves meanwhile is what the write then reads.
      publish(maskless);
      before = text();
      std::atomic<bool> finished{false};
      absl::Status written;
      std::thread calibration;
      bool waited = false;
      absl::Status saved_meanwhile;
      {
        const auto held = hm::stitching::GameConfigTransactionLock::Acquire(game.path);
        Check(held.ok(), held.status().ToString());
        calibration = std::thread([&] {
          written = RecordMaskRotation(game.path, "solve", 3);
          finished = true;
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        waited = !finished && text() == before;
        auto meanwhile = YAML::Clone(maskless);
        meanwhile["stitching"]["post_stitch_rotate_degrees"] = 5;
        saved_meanwhile = hm::stitching::publish_game_config(game.path, YAML::Dump(meanwhile));
      }
      calibration.join();
      Check(waited, "The record's write did not wait for the settings' lock");
      Check(saved_meanwhile.ok(), saved_meanwhile.ToString());
      const auto now = YAML::LoadFile(config.string());
      Check(
          written.ok() && now["stitching"]["generated_field_mask_post_stitch_rotate_degrees"].as<double>() == 3 &&
              now["stitching"]["post_stitch_rotate_degrees"].as<double>() == 5,
          "The record's write lost a setting saved while it waited: " + written.ToString());
    }
    // A rotation NVIDIA's stitcher is not given unchanged: no mask is made for it, so the record's write, which
    // comes before the pass, refuses it, and changes nothing whatever the game holds.
    auto unnamed = Saved(12.345678);
    for (int state = 0; state < 4; ++state) {
      if (state == 1)
        unnamed.remove("rink");
      else if (state == 2)
        unnamed["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] = 12.345678;
      else if (state == 3)
        unnamed["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] = 3;
      publish(unnamed);
      before = text();
      status = RecordMaskRotation(game.path, "solve", 12.345678);
      Check(
          absl::IsFailedPrecondition(status) && status.message().find("12.3457") != std::string::npos &&
              text() == before,
          "A mask's record for an angle NVIDIA cannot name was not refused: " + status.ToString());
    }
    // The angle next to it that NVIDIA does name is recorded like any other.
    publish(Saved(12.3457));
    Check(
        RecordMaskRotation(game.path, "solve", 12.3457).ok() && recorded_as(12.3457),
        "A rotation NVIDIA names was not recorded");
    {
      // A live rotation in progress owns the settings: nothing is written under it. One whose process is
      // gone holds nothing.
      const auto owner = hm::stitching::current_live_stitched_output_owner_process();
      Check(owner.ok(), owner.status().ToString());
      auto live = Saved(3);
      live["rink"]["stitched_output_pending_generation"] = Saved(5)["rink"]["stitched_output_generation"];
      live["rink"]["stitched_output_pending_authorization_id"] = "authorization";
      live["rink"]["stitched_output_pending_owner_process"] = *owner;
      publish(live);
      before = text();
      status = RecordMaskRotation(game.path, "solve", 3);
      Check(
          absl::IsAborted(status) && text() == before,
          "A record was written under a live rotation's authorization: " + status.ToString());
      live["rink"]["stitched_output_pending_owner_process"] = "999999999:1";
      publish(live);
      status = RecordMaskRotation(game.path, "solve", 3);
      Check(status.ok() && recorded_as(3), "An abandoned authorization held the record: " + status.ToString());
    }
    for (const auto& [owner, angle] :
         {std::pair<std::string, double>{"", 3.}, std::pair<std::string, double>{"solve", std::nan("")}})
      Check(!RecordMaskRotation(game.path, owner, angle).ok(), "A record without a calibration or an angle");
    Check(!RecordMaskRotation({}, "solve", 3).ok(), "A record without a game");

    // A launch at another rotation than the saved output's drops that output from the game: its name, the
    // mask's description and files, and the scoreboard corners. The alignment, the game's own rotation
    // and the launcher's record stay.
    Directory played;
    const auto state = hm::game_storage::StateDirectory(played.path);
    const auto settings = state / "config.yaml";
    const auto write = [&](const YAML::Node& saved) {
      auto lock = hm::stitching::GameConfigTransactionLock::Acquire(played.path);
      Check(lock.ok(), lock.status().ToString());
      const auto published = hm::stitching::publish_game_config(played.path, YAML::Dump(saved) + "\n");
      Check(published.ok(), published.ToString());
      for (const char* name : {"rink_mask_0.png", "rink_mask_1.png", "s.png", "seam_file.png", "mapping_0000.tif"})
        std::ofstream(state / name) << name;
    };
    // The settings' bytes and the names of the game's files, to see that a call wrote nothing.
    const auto snapshot = [&] {
      std::ifstream file(settings);
      std::string seen((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
      for (const char* name : {"rink_mask_0.png", "rink_mask_1.png", "s.png", "seam_file.png", "mapping_0000.tif"})
        seen += std::filesystem::exists(state / name) ? std::string("+") + name : std::string("-") + name;
      return seen;
    };
    const auto calibrated = [] {
      auto saved = Saved(3);
      saved["rink"]["stitched_output_persisted_rotation_degrees"] = 3;
      saved["rink"]["mask_frame"]["selection"] = "-00:00:01";
      saved["rink"]["ice_contours_mask_count"] = 3;
      saved["rink"]["ice_contours_mask_centroid"] = YAML::Load("[6000, 1800]");
      saved["rink"]["ice_contours_combined_bbox"] = YAML::Load("[200, 900, 11800, 3100]");
      saved["rink"]["scoreboard"]["perspective_polygon"] = YAML::Load("[[1, 2], [3, 2], [3, 4], [1, 4]]");
      saved["rink"]["scoreboard"]["position"] = "upper-left";
      saved["pipeline"]["hmplaycropper"]["scoreboard-perspective-polygon"] = "1,2,3,2,3,4,1,4";
      saved["hstream_ui"]["stitching_calibration"]["rink_mask_status"] = "complete";
      saved["stitching"]["post_stitch_rotate_degrees"] = 3;
      saved["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] = 3;
      saved["game"]["videos"]["left"].push_back("GX010106.MP4");
      return saved;
    };
    write(calibrated());
    auto read = YAML::LoadFile(settings.string());
    auto untouched = snapshot();
    // At its own rotation nothing is dropped.
    auto dropped = DropOutputOfAnotherRotation(played.path, read, 3, "solve");
    Check(dropped.ok() && !*dropped && snapshot() == untouched, "A launch at the saved rotation changed the game");
    dropped = DropOutputOfAnotherRotation(played.path, read, 4, "solve");
    Check(dropped.ok() && *dropped, "The output of another rotation was not dropped: " + dropped.status().ToString());
    {
      const auto now = YAML::LoadFile(settings.string());
      const auto rink = now["rink"];
      for (const char* gone :
           {"stitched_output_generation",
            "stitched_output_persisted_rotation_degrees",
            "mask_frame",
            "ice_contours_mask_count",
            "ice_contours_mask_centroid",
            "ice_contours_combined_bbox"})
        Check(!rink[gone].IsDefined(), std::string("The dropped output left rink.") + gone);
      Check(
          rink["scoreboard"]["perspective_polygon"].IsNull() &&
              !now["pipeline"]["hmplaycropper"]["scoreboard-perspective-polygon"].IsDefined(),
          "Scoreboard corners of the dropped output stayed");
      Check(rink["scoreboard"]["position"].as<std::string>() == "upper-left", "A scoreboard setting was dropped");
      const auto calibration = now["hstream_ui"]["stitching_calibration"];
      Check(
          calibration["status"].as<std::string>() == "complete" &&
              calibration["invalidation_id"].as<std::string>() == "solve" &&
              calibration["rink_mask_status"].as<std::string>() == "pending",
          "The alignment did not stay complete with its mask pending");
      // A launch's angle is not saved.
      Check(
          now["stitching"]["post_stitch_rotate_degrees"].as<double>() == 3 &&
              now["game"]["videos"]["left"][0].as<std::string>() == "GX010106.MP4",
          "The drop changed a setting that is not the output's");
      // The record is the one of the mask that is about to be made, written with the drop as the NVIDIA
      // launcher writes it: a launch stopped before or after the mask's publication leaves no older mask's.
      Check(
          now["stitching"]["generated_field_mask_post_stitch_rotate_degrees"].as<double>() == 4,
          "The drop left the record of the mask it dropped");
      Check(
          snapshot().find("-rink_mask_0.png-rink_mask_1.png-s.png+seam_file.png+mapping_0000.tif") != std::string::npos,
          "The mask's files were not removed, or the alignment's were");
      Check(YAML::Dump(read) == YAML::Dump(now), "The launch's reading is not the published game");
      Check(!SavedOutputRotation(now), "The dropped game still names an output");
    }
    // Dropped once: the game names no output now, so a second call has nothing to drop.
    untouched = snapshot();
    dropped = DropOutputOfAnotherRotation(played.path, read, 4, "solve");
    Check(dropped.ok() && !*dropped && snapshot() == untouched, "A dropped output was dropped again");
    // The drop wrote the record: the calibration's own write before its pass finds it there.
    Check(RecordMaskRotation(played.path, "solve", 4).ok() && snapshot() == untouched, "The record was written again");

    {
      // An angle NVIDIA's stitcher is not given unchanged: no mask is made for it, so nothing is dropped.
      write(calibrated());
      read = YAML::LoadFile(settings.string());
      untouched = snapshot();
      dropped = DropOutputOfAnotherRotation(played.path, read, 12.345678, "solve");
      Check(
          absl::IsFailedPrecondition(dropped.status()) &&
              dropped.status().message().find("12.3457") != std::string::npos && snapshot() == untouched,
          "A drop for an angle NVIDIA cannot name was not refused: " + dropped.status().ToString());
      // The launch is refused for it before it takes the calibration's way in.
      const auto unnameable = ValidateMaskOfAnotherRotation(read, 12.345678);
      Check(
          absl::IsFailedPrecondition(unnameable) && unnameable.message().find("12.3457") != std::string::npos,
          "A launch at an angle NVIDIA cannot name was not refused: " + unnameable.ToString());
      // At the saved rotation there is no mask to make, whatever the angle.
      write(Saved(12.345678));
      read = YAML::LoadFile(settings.string());
      untouched = snapshot();
      dropped = DropOutputOfAnotherRotation(played.path, read, 12.345678, "solve");
      Check(dropped.ok() && !*dropped && snapshot() == untouched, "A saved mask of such an angle was refused");
      Check(ValidateMaskOfAnotherRotation(read, 12.345678).ok(), "A launch at the saved mask's own angle was refused");
    }

    // A launch that would have played the saved mask asks this of the game before it takes the calibration's
    // way in, and writes nothing. The mask pass keeps the alignment of a completed calibration it can name: a
    // game that records another state, or no owner, is refused with both angles and the ways out.
    Check(ValidateMaskOfAnotherRotation(calibrated(), 4).ok(), "A completed game was refused another rotation");
    Check(
        ValidateMaskOfAnotherRotation(calibrated(), 3).ok() && ValidateMaskOfAnotherRotation(YAML::Load("{}"), 4).ok(),
        "A launch with no mask to make again was refused");
    for (const auto& [key, value] :
         {std::pair<std::string, std::string>{"status", "pending"},
          std::pair<std::string, std::string>{"status", ""},
          std::pair<std::string, std::string>{"invalidation_id", ""}}) {
      auto unowned = calibrated();
      if (value.empty())
        unowned["hstream_ui"]["stitching_calibration"].remove(key);
      else
        unowned["hstream_ui"]["stitching_calibration"][key] = value;
      const auto refused = ValidateMaskOfAnotherRotation(unowned, 4);
      Check(
          absl::IsFailedPrecondition(refused) && refused.message().find("rotated by 4 degrees") != std::string::npos &&
              refused.message().find("saved for one rotated by 3.") != std::string::npos &&
              refused.message().find("play this one at 3 degrees") != std::string::npos &&
              refused.message().find("--force-reconfigure") != std::string::npos,
          "A game whose alignment would not be kept was not refused by name: " + refused.ToString());
      // At the saved rotation there is nothing to refuse.
      Check(ValidateMaskOfAnotherRotation(unowned, 3).ok(), "The saved rotation was refused: " + key);
    }
    {
      // Two angles that differ are never printed alike, however close they are.
      auto unowned = Saved(1.23456);
      unowned["hstream_ui"]["stitching_calibration"].remove("invalidation_id");
      const auto close = ValidateMaskOfAnotherRotation(unowned, 1.23457);
      Check(
          close.message().find("rotated by 1.23457 degrees") != std::string::npos &&
              close.message().find("saved for one rotated by 1.23456.") != std::string::npos,
          "Two close rotations are not told apart: " + close.ToString());
    }
    // The saved rotation is compared exactly there too: an angle within the launcher's tolerance of it is
    // another output, and one NVIDIA cannot name.
    Check(
        absl::IsFailedPrecondition(ValidateMaskOfAnotherRotation(calibrated(), 3.0000001)),
        "A launch within the launcher's tolerance of the saved rotation was taken for it");

    // The file is what is changed: a setting saved since the launch read the game is kept.
    write(calibrated());
    read = YAML::LoadFile(settings.string());
    auto edited = calibrated();
    edited["stitching"]["post_stitch_rotate_degrees"] = 5;
    write(edited);
    dropped = DropOutputOfAnotherRotation(played.path, read, 4, "solve");
    Check(
        dropped.ok() && *dropped, "A setting saved since the launch stopped the drop: " + dropped.status().ToString());
    Check(
        YAML::LoadFile(settings.string())["stitching"]["post_stitch_rotate_degrees"].as<double>() == 5 &&
            read["stitching"]["post_stitch_rotate_degrees"].as<double>() == 5,
        "A setting saved since the launch read the game was lost");
    // The calibration and the output must be the ones the launch read. Another calibration's game, one that
    // is calibrating, and one whose mask was made again meanwhile are left as they are.
    for (const char* change : {"owner", "state", "output"}) {
      write(calibrated());
      read = YAML::LoadFile(settings.string());
      auto other = calibrated();
      if (std::string(change) == "owner")
        other["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "another";
      else if (std::string(change) == "state")
        other["hstream_ui"]["stitching_calibration"]["status"] = "pending";
      else
        other["rink"]["stitched_output_generation"] = Saved(5)["rink"]["stitched_output_generation"];
      write(other);
      untouched = snapshot();
      dropped = DropOutputOfAnotherRotation(played.path, read, 4, "solve");
      Check(
          absl::IsAborted(dropped.status()) && snapshot() == untouched,
          std::string("A game that changed under the launch was changed (") + change +
              "): " + dropped.status().ToString());
    }

    // A rotation in progress in a running Play owns the output. This process stands in for that Play.
    const auto identity = hm::stitching::current_live_stitched_output_owner_process();
    Check(identity.ok(), identity.status().ToString());
    auto live = calibrated();
    live["rink"]["stitched_output_pending_generation"] =
        hm::stitching::stitched_output_generation_id("hstream-stitch-generation-v2\ntoken=4f\n", 5, 12050, 3258)
            .value();
    live["rink"]["stitched_output_pending_authorization_id"] = "turn";
    live["rink"]["stitched_output_pending_owner_process"] = *identity;
    write(live);
    read = YAML::LoadFile(settings.string());
    untouched = snapshot();
    dropped = DropOutputOfAnotherRotation(played.path, read, 4, "solve");
    Check(
        absl::IsAborted(dropped.status()) && dropped.status().message().find("live rotation") != std::string::npos &&
            snapshot() == untouched,
        "A live rotation's output was dropped under it: " + dropped.status().ToString());
    // One whose Play is gone owns nothing, and goes with the output it was to replace.
    live["rink"].remove("stitched_output_pending_owner_process");
    write(live);
    read = YAML::LoadFile(settings.string());
    dropped = DropOutputOfAnotherRotation(played.path, read, 4, "solve");
    Check(dropped.ok() && *dropped, "An abandoned live rotation kept the output: " + dropped.status().ToString());
    for (const char* gone :
         {"stitched_output_generation",
          "stitched_output_pending_generation",
          "stitched_output_pending_authorization_id"})
      Check(!read["rink"][gone].IsDefined(), std::string("An abandoned live rotation left rink.") + gone);

    // The live authorization is read from the file under the locks, like the rest: one written since the
    // launch read the game changes neither the calibration's state, its owner nor the saved output's name.
    write(calibrated());
    read = YAML::LoadFile(settings.string());
    live["rink"]["stitched_output_pending_owner_process"] = *identity;
    write(live);
    untouched = snapshot();
    dropped = DropOutputOfAnotherRotation(played.path, read, 4, "solve");
    Check(
        absl::IsAborted(dropped.status()) && dropped.status().message().find("live rotation") != std::string::npos &&
            snapshot() == untouched,
        "A live rotation begun since the launch read the game lost its output: " + dropped.status().ToString());
    {
      // An authorization that does not read is not taken for none: the drop stops at it.
      auto half = calibrated();
      half["rink"]["stitched_output_pending_generation"] = live["rink"]["stitched_output_pending_generation"];
      write(half);
      read = YAML::LoadFile(settings.string());
      untouched = snapshot();
      dropped = DropOutputOfAnotherRotation(played.path, read, 4, "solve");
      Check(
          absl::IsInvalidArgument(dropped.status()) && snapshot() == untouched,
          "An authorization that does not read was taken for none: " + dropped.status().ToString());
    }

    // The saved rotation is compared exactly, as everywhere: an angle within the launcher's tolerance of it
    // is another output, and here one NVIDIA cannot name, so it is refused and not taken for the saved one.
    write(calibrated());
    read = YAML::LoadFile(settings.string());
    untouched = snapshot();
    dropped = DropOutputOfAnotherRotation(played.path, read, 3.0000001, "solve");
    Check(
        absl::IsFailedPrecondition(dropped.status()) && snapshot() == untouched,
        "An angle within the launcher's tolerance of the saved one was taken for it: " + dropped.status().ToString());

    // The edit is made under the stitching artifacts' lock and the settings' lock: while another holder has
    // either, nothing is written, and the drop goes on once it is free.
    for (const bool artifacts : {true, false}) {
      write(calibrated());
      read = YAML::LoadFile(settings.string());
      untouched = snapshot();
      std::atomic<bool> finished{false};
      absl::StatusOr<bool> result = false;
      std::thread launch;
      const auto waits = [&] {
        launch = std::thread([&] {
          result = DropOutputOfAnotherRotation(played.path, read, 4, "solve");
          finished = true;
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        return !finished && snapshot() == untouched;
      };
      bool waited = false;
      absl::Status saved_meanwhile;
      if (artifacts) {
        const auto held = hm::stitching::lock_canvas_constraint_artifacts(played.path);
        Check(held.ok(), held.status().ToString());
        waited = waits();
      } else {
        const auto held = hm::stitching::GameConfigTransactionLock::Acquire(played.path);
        Check(held.ok(), held.status().ToString());
        waited = waits();
        // What the holder saves meanwhile is what the drop then reads, under the lock.
        auto meanwhile = calibrated();
        meanwhile["stitching"]["post_stitch_rotate_degrees"] = 5;
        saved_meanwhile = hm::stitching::publish_game_config(played.path, YAML::Dump(meanwhile) + "\n");
      }
      launch.join();
      Check(
          waited,
          artifacts ? "The drop did not wait for the stitching artifacts' lock"
                    : "The drop did not wait for the settings' lock");
      Check(result.ok() && *result, "The drop did not go on once the lock was free: " + result.status().ToString());
      Check(saved_meanwhile.ok(), saved_meanwhile.ToString());
      Check(
          artifacts || YAML::LoadFile(settings.string())["stitching"]["post_stitch_rotate_degrees"].as<double>() == 5,
          "The drop read the game before it held the settings' lock");
    }

    // A launch that has reserved the calibration drops the output of another rotation whatever the
    // calibration's state. Where the desktop invalidated the mask alone the calibration is pending and
    // still names the old output: its passes replace that output, and without the drop they would leave the
    // new mask beside the old record.
    const auto mask_only = [&] {
      auto pending = calibrated();
      auto calibration = pending["hstream_ui"]["stitching_calibration"];
      calibration["status"] = "pending";
      calibration["stale_from"] = "rink-mask";
      calibration["artifacts_invalidated"] = true;
      calibration["rink_mask_status"] = "pending";
      return pending;
    };
    write(mask_only());
    read = YAML::LoadFile(settings.string());
    untouched = snapshot();
    // Another launch's calibration is not this launch's to drop.
    dropped = DropOutputOfAnotherRotation(played.path, read, 4, "another");
    Check(
        absl::IsAborted(dropped.status()) && snapshot() == untouched,
        "A calibration this launch did not reserve was dropped: " + dropped.status().ToString());
    dropped = DropOutputOfAnotherRotation(played.path, read, 4, "solve");
    Check(
        dropped.ok() && *dropped,
        "A reserved pending calibration kept the output of another rotation: " + dropped.status().ToString());
    {
      const auto now = YAML::LoadFile(settings.string());
      const auto calibration = now["hstream_ui"]["stitching_calibration"];
      Check(
          !SavedOutputRotation(now) && now["rink"]["scoreboard"]["perspective_polygon"].IsNull() &&
              now["stitching"]["generated_field_mask_post_stitch_rotate_degrees"].as<double>() == 4,
          "The pending calibration's old output was not dropped with the record of the mask to be made");
      Check(
          calibration["status"].as<std::string>() == "pending" &&
              calibration["stale_from"].as<std::string>() == "rink-mask" &&
              calibration["invalidation_id"].as<std::string>() == "solve" &&
              calibration["rink_mask_status"].as<std::string>() == "pending",
          "The drop changed the pending calibration's own state");
      Check(
          snapshot().find("-rink_mask_0.png-rink_mask_1.png-s.png+seam_file.png+mapping_0000.tif") != std::string::npos,
          "The pending calibration's mask files were not removed, or its alignment's were");
    }
    // A completed calibration is not another launch's to drop either. The one the launch has reserved is
    // dropped as before, and a calibration that is neither complete nor pending is not.
    write(calibrated());
    read = YAML::LoadFile(settings.string());
    untouched = snapshot();
    dropped = DropOutputOfAnotherRotation(played.path, read, 4, "another");
    Check(
        absl::IsAborted(dropped.status()) && snapshot() == untouched,
        "A completed calibration this launch did not reserve was dropped: " + dropped.status().ToString());
    dropped = DropOutputOfAnotherRotation(played.path, read, 4, "solve");
    Check(dropped.ok() && *dropped, "A reserved completed calibration was not dropped: " + dropped.status().ToString());
    {
      auto failed = calibrated();
      failed["hstream_ui"]["stitching_calibration"]["status"] = "failed";
      write(failed);
      read = YAML::LoadFile(settings.string());
      untouched = snapshot();
      dropped = DropOutputOfAnotherRotation(played.path, read, 4, "solve");
      Check(
          absl::IsAborted(dropped.status()) && snapshot() == untouched,
          "A calibration in no state the launch can have reserved was dropped: " + dropped.status().ToString());
    }
    {
      // A saved view edit that is still pending is carried out by the calibration's first pass, from the game
      // as the edit found it, and its commit drops the output itself. The drop leaves it alone, and so does
      // the record's write ahead of the passes, which would stand beside the old mask. Once the edit is
      // committed the game names no output, or the new mask's, and the same call writes the record.
      auto edited_view = mask_only();
      edited_view["hstream_ui"]["stitching_calibration"]["stale_from"] = "canvas";
      edited_view["hstream_ui"]["stitching_calibration"]["reframe"]["desired_owner"] = "solve";
      write(edited_view);
      read = YAML::LoadFile(settings.string());
      untouched = snapshot();
      dropped = DropOutputOfAnotherRotation(played.path, read, 4, "solve");
      Check(dropped.ok() && !*dropped && snapshot() == untouched, "A pending view edit's game was dropped");
      Check(
          RecordMaskRotation(played.path, "solve", 4).ok() && snapshot() == untouched,
          "A record was written beside the mask a pending view edit still names");
      // An edit staged since the launch read the game is caught under the locks.
      write(mask_only());
      read = YAML::LoadFile(settings.string());
      write(edited_view);
      untouched = snapshot();
      dropped = DropOutputOfAnotherRotation(played.path, read, 4, "solve");
      Check(
          absl::IsAborted(dropped.status()) && snapshot() == untouched,
          "A view edit staged since the launch read the game was dropped: " + dropped.status().ToString());
      // What the edit's commit leaves between its alignment pass and a mask pass of its own: the calibration
      // complete with its mask pending, no output named, the old record. The call ahead of that mask pass
      // writes the record of the mask it is about to make.
      auto committed = calibrated();
      committed["rink"].remove("stitched_output_generation");
      committed["rink"]["scoreboard"]["perspective_polygon"] = YAML::Node();
      committed["hstream_ui"]["stitching_calibration"]["rink_mask_status"] = "pending";
      write(committed);
      Check(
          RecordMaskRotation(played.path, "solve", 4).ok() &&
              YAML::LoadFile(settings.string())["stitching"]["generated_field_mask_post_stitch_rotate_degrees"]
                      .as<double>() == 4,
          "The record of a view edit's mask was not written ahead of its own mask pass");
      // What the passes leave: the calibration complete, the new output named, the old record.
      auto passed = calibrated();
      passed["rink"]["stitched_output_generation"] = Saved(4)["rink"]["stitched_output_generation"];
      write(passed);
      Check(
          RecordMaskRotation(played.path, "solve", 4).ok() &&
              YAML::LoadFile(settings.string())["stitching"]["generated_field_mask_post_stitch_rotate_degrees"]
                      .as<double>() == 4,
          "The record of a view edit's new mask was not written after its passes");
    }

    // A game, the reserved calibration and an angle are required.
    auto any = calibrated();
    Check(absl::IsInvalidArgument(DropOutputOfAnotherRotation({}, any, 4, "solve").status()), "A drop without a game");
    Check(
        absl::IsInvalidArgument(DropOutputOfAnotherRotation(played.path, any, 4, "").status()),
        "A drop without the calibration the launch reserved");
    Check(
        absl::IsInvalidArgument(DropOutputOfAnotherRotation(played.path, any, std::nan(""), "solve").status()),
        "A drop without an angle");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
