#include "hstream/src/libs/program/ProgramOutputRotation.h"

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <utility>

#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"

namespace {
using hm::program::MaskRotationRecordIsStale;
using hm::program::RecordMaskRotation;
using hm::program::SavedOutputRotation;
using hm::program::ValidateSavedOutputRotation;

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

    // A launch plays the output the mask was saved for, and no other. A game that names no output is left
    // to each frame's own check.
    Check(ValidateSavedOutputRotation(Saved(0), 0).ok(), "An unrotated game was refused");
    Check(ValidateSavedOutputRotation(Saved(3), 3).ok(), "A game was refused at its saved rotation");
    Check(ValidateSavedOutputRotation(Saved(0), -0.0).ok(), "Negative zero is not another rotation");
    Check(ValidateSavedOutputRotation(YAML::Load("{}"), 5).ok(), "A game that names no output was refused");
    for (const auto& [saved, launched] :
         {std::pair{3., 0.}, std::pair{0., 3.}, std::pair{3., -3.}, std::pair{3., 3.0000001}, std::pair{2.5, 2.}}) {
      const auto status = ValidateSavedOutputRotation(Saved(saved), launched);
      Check(
          absl::IsFailedPrecondition(status) &&
              status.message().find("stitched output is rotated by") != std::string::npos &&
              status.message().find("--force-reconfigure") != std::string::npos,
          "Another rotation than the saved one was admitted, or refused without saying what to do: " +
              status.ToString());
    }
    {
      const auto status = ValidateSavedOutputRotation(Saved(2.5), -1.5);
      Check(
          status.message().find("rotated by -1.5 degrees") != std::string::npos &&
              status.message().find("saved for one rotated by 2.5.") != std::string::npos,
          "The refusal does not name both rotations: " + status.ToString());
      // Two angles that differ are never printed alike, however close they are.
      const auto close = ValidateSavedOutputRotation(Saved(1.234568), 1.23456789);
      Check(
          close.message().find("rotated by 1.23456789 degrees") != std::string::npos &&
              close.message().find("saved for one rotated by 1.234568.") != std::string::npos,
          "Two close rotations are not told apart: " + close.ToString());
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

    // A calibration that made a mask writes the record where that launcher would otherwise make the mask
    // again, and only for the mask the game names.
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
    publish(Saved(3));
    auto status = RecordMaskRotation(game.path, "solve", 3);
    Check(
        status.ok() && record().as<double>() == 3, "A rotated mask's rotation was not recorded: " + status.ToString());
    Check(
        !MaskRotationRecordIsStale(YAML::LoadFile(config.string()), 3),
        "The NVIDIA launcher would still make the recorded mask again");
    // Recorded once: a second call changes nothing, not even the file's bytes.
    auto before = text();
    Check(RecordMaskRotation(game.path, "solve", 3).ok() && text() == before, "The record was written twice");
    // A mask of another rotation than the one named is not described: the record must not run ahead of it.
    Check(RecordMaskRotation(game.path, "solve", 5).ok() && text() == before, "A record ran ahead of its mask");
    // Another calibration's game is not written to.
    Check(
        !RecordMaskRotation(game.path, "another", 3).ok() && text() == before,
        "Another calibration's game was written");
    // A mask made again without rotation replaces a record of one, as that launcher would.
    auto unrotated = Saved(0);
    unrotated["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] = 3;
    publish(unrotated);
    Check(
        RecordMaskRotation(game.path, "solve", 0).ok() && record().as<double>() == 0, "A record of a rotation stayed");
    // An unrotated game that never had a record gets none.
    publish(Saved(0));
    before = text();
    Check(RecordMaskRotation(game.path, "solve", 0).ok() && text() == before, "An unrotated game got a record");
    // A game that names no mask gets none either.
    auto maskless = Saved(3);
    maskless.remove("rink");
    publish(maskless);
    before = text();
    Check(RecordMaskRotation(game.path, "solve", 3).ok() && text() == before, "A game without a mask got a record");
    for (const auto& [owner, angle] :
         {std::pair<std::string, double>{"", 3.}, std::pair<std::string, double>{"solve", std::nan("")}})
      Check(!RecordMaskRotation(game.path, owner, angle).ok(), "A record without a calibration or an angle");
    Check(!RecordMaskRotation({}, "solve", 3).ok(), "A record without a game");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
