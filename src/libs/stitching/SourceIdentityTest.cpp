#include "hstream/src/libs/stitching/SourceIdentity.h"

#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>

#include <unistd.h>

namespace {
namespace fs = std::filesystem;
using namespace hm::stitching;

void check(bool condition, const char* message) {
  if (!condition)
    throw std::runtime_error(message);
}

void write(const fs::path& path, const std::string& bytes) {
  fs::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << bytes;
}

struct Game {
  fs::path root;
  std::vector<std::string> left{"GX010107.MP4", "GX020107.MP4"};
  std::vector<std::string> right{"GX010106.MP4", "GX020106.MP4"};
  CameraSourceStarts starts;
  CameraFrameFlips flips;
  std::string sync_method{"audio"};
  std::string rink_model{"ice-rink-model-0123.onnx"};
  // Not round numbers: what is saved has to read back as the same offsets.
  std::array<double, 2> offsets{31.253457, 0.1};

  SourceIdentity identity() const {
    const auto current = CurrentSourceIdentity(root, left, right, starts, flips, sync_method, rink_model, offsets);
    check(current.ok(), "The record of an intact game must be readable");
    return *current;
  }
};

Game make_game(const fs::path& root) {
  Game game;
  game.root = root;
  for (const auto* playlist : {&game.left, &game.right})
    for (const auto& chapter : *playlist)
      write(root / chapter, "recording " + chapter);
  return game;
}

} // namespace

int main() {
  char pattern[] = "/tmp/source-identity-XXXXXX";
  const char* created = ::mkdtemp(pattern);
  if (!created)
    return 1;
  const fs::path scratch(created);
  struct Cleanup {
    fs::path path;
    ~Cleanup() {
      std::error_code error;
      fs::remove_all(path, error);
    }
  } cleanup{scratch};
  try {
    const Game game = make_game(scratch / "game");
    const SourceIdentity saved = game.identity();
    check(saved == game.identity(), "Unchanged sources have one identity");
    check(
        saved.left.chapters.size() == 2 && saved.left.chapters[0].path == "GX010107.MP4" &&
            saved.left.chapters[0].size == std::string("recording GX010107.MP4").size() &&
            saved.right.chapters[1].path == "GX020106.MP4" && saved.frame_offsets == game.offsets,
        "The record names every chapter of each camera with its size, and the offsets");

    // What is saved reads back as the same record, whatever rewrote the file in between.
    const auto reread = ParseSourceIdentity(YAML::Load(YAML::Dump(WriteSourceIdentity(saved))));
    check(reread && *reread == saved, "The record must round trip through the game's config");
    // An offset is written as its saved text is, not with every digit of the double.
    check(
        WriteSourceIdentity(saved)["frame_offsets"]["left"].as<std::string>() == "31.253457" &&
            WriteSourceIdentity(saved)["frame_offsets"]["right"].as<std::string>() == "0.1",
        "The record must write an offset as the shortest text that reads back as it");
    {
      Game awkward = game;
      // No short text: each needs all its digits to read back as itself.
      awkward.offsets = {1.0 / 3, 59.94005994005994};
      const auto thirds = ParseSourceIdentity(YAML::Load(YAML::Dump(WriteSourceIdentity(awkward.identity()))));
      check(thirds && thirds->frame_offsets == awkward.offsets, "Any offset must read back as the same number");
    }
    YAML::Node reordered(YAML::NodeType::Map);
    {
      // Another writer may sort keys, quote scalars and use block style.
      const auto original = WriteSourceIdentity(saved);
      for (const char* role : {"right", "left"}) {
        YAML::Node camera(YAML::NodeType::Map);
        YAML::Node chapters(YAML::NodeType::Sequence);
        for (const auto& chapter : original[role]["chapters"]) {
          YAML::Node entry(YAML::NodeType::Map);
          entry["size"] = chapter["size"].as<std::string>();
          entry["mtime_ns"] = chapter["mtime_ns"].as<std::string>();
          entry["path"] = "./" + chapter["path"].as<std::string>();
          chapters.push_back(entry);
        }
        camera["chapters"] = chapters;
        camera["flip_vertical"] = "false";
        camera["flip_horizontal"] = "false";
        camera["start"] = "0.0";
        reordered[role] = camera;
      }
      reordered["rink_model"] = original["rink_model"].as<std::string>();
      reordered["frame_offsets"]["right"] = original["frame_offsets"]["right"].as<std::string>();
      reordered["frame_offsets"]["left"] = original["frame_offsets"]["left"].as<std::string>();
      reordered["sync_method"] = original["sync_method"].as<std::string>();
      reordered["version"] = "1";
    }
    const auto rewritten = ParseSourceIdentity(YAML::Load(YAML::Dump(reordered)));
    check(rewritten && *rewritten == saved, "Key order, scalar style and path spelling must not change the record");

    // A record that cannot vouch for anything is the same as none.
    check(!ParseSourceIdentity(YAML::Node()), "An absent record is no record");
    check(!ParseSourceIdentity(YAML::Load("just text")), "A scalar is no record");
    for (const char* field : {"version", "sync_method", "rink_model", "frame_offsets", "left", "right"}) {
      auto partial = YAML::Clone(WriteSourceIdentity(saved));
      partial.remove(field);
      check(!ParseSourceIdentity(partial), "A record with a missing field is no record");
    }
    {
      auto other = YAML::Clone(WriteSourceIdentity(saved));
      other["version"] = 2;
      check(!ParseSourceIdentity(other), "A record written for another inference is no record");
      auto broken = YAML::Clone(WriteSourceIdentity(saved));
      broken["left"]["chapters"][0]["size"] = "many";
      check(!ParseSourceIdentity(broken), "A record with an unreadable size is no record");
      auto empty = YAML::Clone(WriteSourceIdentity(saved));
      empty["right"]["chapters"] = YAML::Node(YAML::NodeType::Sequence);
      check(!ParseSourceIdentity(empty), "A record without chapters is no record");
      auto one_offset = YAML::Clone(WriteSourceIdentity(saved));
      one_offset["frame_offsets"].remove("right");
      check(!ParseSourceIdentity(one_offset), "A record with one offset is no record");
      auto no_number = YAML::Clone(WriteSourceIdentity(saved));
      no_number["frame_offsets"]["left"] = "later";
      check(!ParseSourceIdentity(no_number), "A record whose offset is not a number is no record");
    }

    // Each input the roles and offsets were derived from changes the record.
    {
      Game changed = game;
      const fs::path chapter = changed.root / "GX020106.MP4";
      const auto recorded_time = fs::last_write_time(chapter);
      // Other bytes under the recorded modification time, as cp -p or rsync -t
      // leave a replaced file: only the size differs.
      write(chapter, "recording GX020106.MP4 with more bytes");
      fs::last_write_time(chapter, recorded_time);
      check(
          changed.identity().right.chapters[1].modification_time_ns == saved.right.chapters[1].modification_time_ns &&
              !(changed.identity() == saved),
          "A chapter of another size is another source");
      // The recorded bytes, written later: only the modification time differs.
      write(chapter, "recording GX020106.MP4");
      fs::last_write_time(chapter, recorded_time + std::chrono::hours(1));
      check(
          changed.identity().right.chapters[1].size == saved.right.chapters[1].size && !(changed.identity() == saved),
          "A chapter with another modification time is another source");
      fs::last_write_time(chapter, recorded_time);
      check(changed.identity() == saved, "The recorded size and modification time are the recorded source");
    }
    const Game restored = make_game(scratch / "restored");
    const SourceIdentity baseline = restored.identity();
    {
      Game changed = restored;
      changed.starts = {{"GX010106.MP4", 5.5}};
      check(!(changed.identity() == baseline), "A source start changes the frame a role is inferred from");
      check(changed.identity().right.start_seconds == 5.5 && changed.identity().left.start_seconds == 0, "start");
      changed = restored;
      changed.flips = {{"GX010107.MP4", hm::media::FrameFlip{true, false}}};
      check(!(changed.identity() == baseline), "A flip changes the frame a role is inferred from");
      check(changed.identity().left.flip.horizontal && !changed.identity().right.flip.enabled(), "flip");
      changed = restored;
      changed.rink_model = "ice-rink-model-4567.onnx";
      check(!(changed.identity() == baseline), "Another rink model may classify a camera differently");
      changed = restored;
      changed.sync_method = "imu";
      check(!(changed.identity() == baseline), "Another synchronization method gives other offsets");
      changed = restored;
      changed.offsets[1] += 1;
      check(!(changed.identity() == baseline), "Offsets that synchronization did not give are not the recorded ones");
      changed = restored;
      std::swap(changed.left, changed.right);
      check(!(changed.identity() == baseline), "Exchanged roles are another record");
      changed = restored;
      write(changed.root / "GX030106.MP4", "a third chapter");
      changed.right.push_back("GX030106.MP4");
      check(!(changed.identity() == baseline), "A camera with another chapter is another source");
      changed = restored;
      fs::remove(changed.root / "GX020107.MP4");
      check(
          !CurrentSourceIdentity(
               changed.root,
               changed.left,
               changed.right,
               changed.starts,
               changed.flips,
               changed.sync_method,
               changed.rink_model,
               changed.offsets)
               .ok(),
          "A missing chapter has no identity");
    }
    check(
        !CurrentSourceIdentity(restored.root, {}, restored.right, {}, {}, "audio", "model", {}).ok() &&
            !CurrentSourceIdentity(restored.root, restored.left, restored.right, {}, {}, "", "model", {}).ok() &&
            !CurrentSourceIdentity(restored.root, restored.left, restored.right, {}, {}, "audio", "", {}).ok(),
        "A record needs both cameras, a synchronization method and a model");

    // A game that is moved or copied with its timestamps keeps its record, and
    // so does a private copy made of hard links: neither path nor inode is in it.
    {
      const Game original = make_game(scratch / "original");
      const SourceIdentity before = original.identity();
      Game moved = original;
      moved.root = scratch / "moved";
      fs::rename(original.root, moved.root);
      check(moved.identity() == before, "A moved game keeps its record");
      Game linked = original;
      linked.root = scratch / "linked";
      fs::create_directories(linked.root);
      for (const auto* playlist : {&linked.left, &linked.right})
        for (const auto& chapter : *playlist)
          fs::create_hard_link(moved.root / chapter, linked.root / chapter);
      check(linked.identity() == before, "A copy made of links to the same recordings keeps its record");
    }

    // A start binds its recordings before it reads them. Its record holds only
    // for files that are still the bound ones when it is written.
    {
      const Game read = make_game(scratch / "read");
      const auto bound = BindSourceChapters(read.root, {read.right, read.left});
      check(bound.size() == 4, "Every chapter of every camera is bound");
      check(RecordedSourcesAre(read.root, read.identity(), bound), "Unchanged recordings are the ones that were read");
      check(
          RecordedSourcesAre(
              read.root,
              read.identity(),
              BindSourceChapters(read.root, {{(read.root / read.left[0]).string(), read.left[1]}, read.right})),
          "Absolute and game-relative chapter names bind the same recording");
      check(!RecordedSourcesAre(read.root, read.identity(), {}), "A start that bound nothing has no record to write");
      check(
          !RecordedSourcesAre(read.root, read.identity(), BindSourceChapters(read.root, {read.left})),
          "A chapter that was not bound is not vouched for");
      const fs::path chapter = read.root / "GX020106.MP4";
      const auto bound_time = fs::last_write_time(chapter);
      fs::last_write_time(chapter, bound_time + std::chrono::hours(1));
      check(
          !RecordedSourcesAre(read.root, read.identity(), bound),
          "A chapter written while the start read it is not the bound recording");
      write(chapter, "recording GX020106.MP4, replaced meanwhile");
      fs::last_write_time(chapter, bound_time);
      check(
          !RecordedSourcesAre(read.root, read.identity(), bound),
          "A chapter replaced under its bound modification time is not the bound recording");
      write(chapter, "recording GX020106.MP4");
      fs::last_write_time(chapter, bound_time);
      check(RecordedSourcesAre(read.root, read.identity(), bound), "The bound size and time are the bound recording");
      // A game whose chapters are links to recordings kept elsewhere.
      Game linked = read;
      linked.root = scratch / "read-links";
      fs::create_directories(linked.root);
      for (const auto* playlist : {&linked.left, &linked.right})
        for (const auto& name : *playlist)
          fs::create_symlink(read.root / name, linked.root / name);
      check(
          RecordedSourcesAre(
              linked.root, linked.identity(), BindSourceChapters(linked.root, {linked.left, linked.right})),
          "Linked chapters are bound and recorded as the recordings they point to");
      const SourceIdentity whole = read.identity();
      fs::remove(read.root / "GX020107.MP4");
      check(
          BindSourceChapters(read.root, {read.left, read.right}).size() == 3 &&
              !RecordedSourcesAre(read.root, whole, bound),
          "A chapter that cannot be read is left out, and no record that names it holds");
    }

    // The cameras found in the game have to be the two saved playlists.
    const fs::path root = restored.root;
    const std::vector<std::string> left = restored.left, right = restored.right;
    check(SameCameraPlaylists(root, {left, right}, left, right), "The saved playlists are the discovered cameras");
    check(SameCameraPlaylists(root, {right, left}, left, right), "Discovery order does not name a side");
    check(
        SameCameraPlaylists(root, {{(root / left[0]).string(), (root / left[1]).string()}, right}, left, right),
        "Absolute and game-relative chapter names are the same recording");
    check(!SameCameraPlaylists(root, {left, {right[0]}}, left, right), "A camera that lost a chapter is another set");
    check(
        !SameCameraPlaylists(root, {left, {right[0], right[1], "GX030106.MP4"}}, left, right),
        "A camera that gained a chapter is another set");
    check(!SameCameraPlaylists(root, {left, {right[1], right[0]}}, left, right), "Chapter order is part of a playlist");
    check(!SameCameraPlaylists(root, {left}, left, right), "One camera is not two");
    check(!SameCameraPlaylists(root, {left, right, {"GX010108.MP4"}}, left, right), "A third camera is another set");
    check(!SameCameraPlaylists(root, {left, left}, left, right), "Both sides need their own camera");
    check(!SameCameraPlaylists(root, {left, right}, {}, right), "A side without a playlist matches nothing");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
}
