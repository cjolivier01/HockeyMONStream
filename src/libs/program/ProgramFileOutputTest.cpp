#include "hstream/src/libs/program/ProgramFileOutput.h"

#include <sys/wait.h>
#include <unistd.h>

#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "yaml-cpp/yaml.h"

namespace hm::program {
class ProgramFileOutputTestPeer {
 public:
  static auto Create(const std::filesystem::path& path, bool force_named) {
    return ProgramFileOutput::Create(path, force_named);
  }
  static bool UsesNamedTemporary(const ProgramFileOutput& output) {
    return output.uses_named_temporary();
  }
};
} // namespace hm::program

namespace {
void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}
auto Create(const std::filesystem::path& path, bool force_named) {
  return hm::program::ProgramFileOutputTestPeer::Create(path, force_named);
}
std::filesystem::path TemporaryPath(const std::filesystem::path& directory) {
  namespace fs = std::filesystem;
  std::vector<fs::path> matches;
  for (const auto& entry : fs::directory_iterator(directory)) {
    if (entry.path().filename().string().rfind(".hstream-program-output-", 0) == 0)
      matches.push_back(entry.path());
  }
  Check(matches.size() == 1, "Expected one named Program temporary");
  return matches.front();
}
size_t QuarantineCount(const std::filesystem::path& directory) {
  size_t found = 0;
  for (const auto& entry : std::filesystem::directory_iterator(directory))
    if (entry.path().filename().string().rfind(".hstream-program-cleanup-", 0) == 0)
      ++found;
  return found;
}
std::string Contents(const std::filesystem::path& path) {
  std::ifstream input(path);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
void CheckNoNfsInventoryEntries(const std::filesystem::path& game) {
  const auto inventory = YAML::LoadFile((game / "_hockeymon/manifest.json").string());
  for (const auto& entry : inventory["files"]) {
    const auto path = entry["path"].as<std::string>();
    Check(path.find(".nfs") == std::string::npos, "Inventory retained an NFS temporary: " + path);
  }
}
YAML::Node InventoryEntry(const std::filesystem::path& game, const std::string& path) {
  const auto inventory = YAML::LoadFile((game / "_hockeymon/manifest.json").string());
  for (const auto& entry : inventory["files"])
    if (entry["path"].as<std::string>() == path)
      return entry;
  return YAML::Node(YAML::NodeType::Undefined);
}
void GameInventory(const std::filesystem::path& root, bool force_named) {
  namespace fs = std::filesystem;
  const auto game = root / "game";
  fs::create_directory(game);
  std::ofstream(game / "source.mp4") << "recording";
  const auto path = game / "program.mp4";
  {
    auto output = Create(path, force_named);
    Check(output.ok(), output.status().ToString());
    Check(write((*output)->fd(), "video", 5) == 5, "Write failed");
    Check(absl::IsCancelled((*output)->Commit([] { return true; }, game)), "Cancelled game output committed");
    Check(!fs::exists(path) && !fs::exists(game / "_hockeymon"), "Cancelled output created game inventory");
  }
  {
    auto output = Create(path, force_named);
    Check(output.ok(), output.status().ToString());
    Check(write((*output)->fd(), "video", 5) == 5, "Write failed");
    Check(!fs::exists(path), "Unfinished game output became visible");
    const auto status = (*output)->Commit({}, game);
    Check(status.ok(), status.ToString());
    const auto entry = InventoryEntry(game, "program.mp4");
    Check(
        entry && entry["role"].as<std::string>() == "published" &&
            entry["producer"].as<std::string>() == "amd-program" && entry["size_bytes"].as<int>() == 5,
        "Completed standalone game output is not inventoried");
    Check(!InventoryEntry(game, "source.mp4"), "Publication adopted unrelated source files");
  }
  {
    const auto private_path = game / "_hockeymon/work/private.mp4";
    fs::create_directories(private_path.parent_path());
    auto output = Create(private_path, force_named);
    Check(output.ok(), output.status().ToString());
    Check(write((*output)->fd(), "video", 5) == 5, "Write failed");
    const auto status = (*output)->Commit({}, game);
    Check(status.ok(), status.ToString());
    CheckNoNfsInventoryEntries(game);
    Check(
        InventoryEntry(game, "_hockeymon/work/private.mp4")["role"].as<std::string>() == "temporary",
        "Private output was published as a root asset");
    Check(
        InventoryEntry(game, "program.mp4")["role"].as<std::string>() == "published",
        "Private refresh lost public output");
  }
  {
    const auto old_directory = game / "old";
    const auto new_directory = game / "new";
    fs::create_directory(old_directory);
    auto output = Create(old_directory / "moved.mp4", force_named);
    Check(output.ok(), output.status().ToString());
    Check(write((*output)->fd(), "video", 5) == 5, "Write failed");
    fs::rename(old_directory, new_directory);
    fs::create_directory(old_directory);
    std::ofstream(old_directory / "moved.mp4") << "unrelated";
    const auto status = (*output)->Commit({}, game);
    Check(status.ok(), status.ToString());
    Check(
        InventoryEntry(game, "new/moved.mp4")["size_bytes"].as<int>() == 5 && !InventoryEntry(game, "old/moved.mp4"),
        "Inventory lost the pinned output directory after rename");
  }
  {
    const auto untouched_game = root / "untouched-game";
    fs::create_directory(untouched_game);
    const auto external = root / "external.mp4";
    auto output = Create(external, force_named);
    Check(output.ok(), output.status().ToString());
    Check(write((*output)->fd(), "video", 5) == 5, "Write failed");
    const auto status = (*output)->Commit({}, untouched_game);
    Check(status.ok(), status.ToString());
    Check(fs::is_regular_file(external) && fs::is_empty(untouched_game), "External export created game state");
  }
}
void TemporaryReplacement(const std::filesystem::path& root) {
  namespace fs = std::filesystem;
  Check(fs::create_directory(root), "Cannot create replacement test root");
  {
    const auto directory = root / "commit";
    Check(fs::create_directory(directory), "Cannot create commit replacement directory");
    const auto destination = directory / "video.mp4";
    auto output = Create(destination, true);
    Check(output.ok(), output.status().ToString());
    Check(write((*output)->fd(), "video", 5) == 5, "Write failed");
    const auto temporary = TemporaryPath(directory);
    const auto moved = directory / "moved.tmp";
    fs::rename(temporary, moved);
    std::ofstream(temporary) << "other";
    Check((*output)->Commit({}).ok(), "Publication with a replaced temporary failed");
    Check(Contents(destination) == "video", "Publication did not retain the original output bytes");
    Check(Contents(temporary) == "other", "Commit deleted a replacement temporary");
    Check(Contents(moved) == "video", "Commit changed the renamed original temporary");
  }
  {
    // The temporary is removed before Commit, which takes cleanup's ENOENT
    // arm. Whether publication still succeeds is the filesystem's choice and
    // not this class's: a local unlink leaves the inode with no links, so the
    // linkat through /proc/self/fd cannot resurrect it, while NFS silly-
    // renames an unlinked open file and the link survives. Assert what holds
    // either way — published bytes are the right ones, and cleanup neither
    // reports residue nor leaves a quarantine behind.
    const auto directory = root / "vanished";
    Check(fs::create_directory(directory), "Cannot create vanished temporary directory");
    const auto destination = directory / "video.mp4";
    bool published = false;
    {
      auto output = Create(destination, true);
      Check(output.ok(), output.status().ToString());
      Check(write((*output)->fd(), "video", 5) == 5, "Write failed");
      fs::remove(TemporaryPath(directory));
      published = (*output)->Commit({}).ok();
      if (published)
        Check((*output)->uncleaned_temporary().empty(), "A vanished temporary was reported as residue");
    }
    Check(fs::exists(destination) == published, "Publication outcome did not match the destination");
    if (published)
      Check(Contents(destination) == "video", "Publication did not retain the original output bytes");
    Check(QuarantineCount(directory) == 0, "Cleanup left a quarantine after its temporary vanished");
  }
  {
    // Cleanup cannot run at all, yet the archive is published and named; the
    // failure is reported as residue rather than failing the run.
    const auto directory = root / "unquarantinable";
    Check(fs::create_directory(directory), "Cannot create unquarantinable directory");
    const auto destination = directory / "video.mp4";
    auto output = Create(destination, true);
    Check(output.ok(), output.status().ToString());
    Check(write((*output)->fd(), "video", 5) == 5, "Write failed");
    const auto temporary = TemporaryPath(directory);
    Check(QuarantineCount(directory) == 1, "Expected one quarantine directory");
    for (const auto& entry : fs::directory_iterator(directory))
      if (entry.is_directory())
        fs::remove_all(entry.path());
    const auto status = (*output)->Commit({});
    Check(status.ok(), "Publication without a usable quarantine failed: " + status.ToString());
    Check(!(*output)->uncleaned_temporary().empty(), "Failed cleanup was not reported as residue");
    Check(Contents(destination) == "video", "Publication did not retain the original output bytes");
    Check(fs::exists(temporary), "Unquarantinable temporary was removed anyway");
  }
  {
    const auto directory = root / "destroy";
    Check(fs::create_directory(directory), "Cannot create destruction replacement directory");
    const auto destination = directory / "video.mp4";
    fs::path temporary, moved;
    {
      auto output = Create(destination, true);
      Check(output.ok(), output.status().ToString());
      Check(write((*output)->fd(), "video", 5) == 5, "Write failed");
      temporary = TemporaryPath(directory);
      moved = directory / "moved.tmp";
      fs::rename(temporary, moved);
      std::ofstream(temporary) << "other";
    }
    Check(!fs::exists(destination), "Uncommitted output became visible");
    Check(Contents(temporary) == "other", "Destruction deleted a replacement temporary");
    Check(Contents(moved) == "video", "Destruction changed the renamed original temporary");
  }
  fs::remove_all(root);
}
void OutputLifecycle(const std::filesystem::path& root, bool force_named) {
  namespace fs = std::filesystem;
  Check(fs::create_directory(root), "Cannot create test root");
  const auto path = root / "video.mp4";
  bool named = force_named;
  {
    auto output = Create(path, force_named);
    Check(output.ok(), output.status().ToString());
    named = hm::program::ProgramFileOutputTestPeer::UsesNamedTemporary(**output);
    Check(!force_named || named, "Forced named fallback was not used");
    Check(write((*output)->fd(), "video", 5) == 5, "Write failed");
    Check(!fs::exists(path), "Partial output became public");
  }
  Check(fs::is_empty(root), "Cancelled output left an entry");
  {
    auto output = Create(path, force_named);
    Check(output.ok(), output.status().ToString());
    Check(write((*output)->fd(), "video", 5) == 5, "Write failed");
    Check((*output)->Commit({}).ok(), "Publication failed");
    Check(!(*output)->Commit({}).ok(), "Repeated commit accepted");
  }
  std::string contents;
  std::ifstream(path) >> contents;
  Check(contents == "video", "Published output changed");
  Check(!Create(path, force_named).ok(), "Existing output accepted");
  fs::remove(path);
  {
    auto output = Create(path, force_named);
    Check(output.ok(), output.status().ToString());
    fs::create_symlink("absent", path);
    Check(absl::IsAlreadyExists((*output)->Commit({})), "Publication overwrote concurrent symlink");
    Check(fs::read_symlink(path) == "absent", "Symlink changed");
    Check(!Create(path, force_named).ok(), "Dangling symlink accepted");
  }
  fs::remove(path);
  {
    auto output = Create(path, force_named);
    Check(output.ok(), output.status().ToString());
    Check(write((*output)->fd(), "video", 5) == 5, "Write failed");
    int checks = 0;
    Check(
        absl::IsCancelled((*output)->Commit([&] { return ++checks >= 2; })),
        "Cancellation during flush published output");
    Check(!fs::exists(path), "Cancelled publication became visible");
  }
  const auto child = fork();
  Check(child >= 0, "fork failed");
  if (!child) {
    auto output = Create(path, force_named);
    if (!output.ok() || write((*output)->fd(), "video", 5) != 5)
      _exit(2);
    kill(getpid(), SIGKILL);
    _exit(3);
  }
  int status = 0;
  Check(waitpid(child, &status, 0) == child && WIFSIGNALED(status), "Child did not terminate");
  Check(!fs::exists(path), "SIGKILL exposed a partial destination");
  if (named) {
    std::vector<fs::path> entries;
    for (const auto& entry : fs::directory_iterator(root))
      entries.push_back(entry.path());
    Check(entries.size() == 2, "Named fallback left unexpected crash artifacts");
    bool temporary = false, quarantine = false;
    for (const auto& entry : entries) {
      const auto name = entry.filename().string();
      if (name.rfind(".hstream-program-output-", 0) == 0) {
        temporary = true;
        fs::remove(entry);
      } else if (name.rfind(".hstream-program-cleanup-", 0) == 0) {
        quarantine = true;
        fs::remove(entry);
      }
    }
    Check(temporary && quarantine, "Named fallback did not retain its private crash artifacts");
  } else {
    Check(fs::is_empty(root), "O_TMPFILE left partial output after SIGKILL");
  }
  GameInventory(root, force_named);
  fs::remove_all(root);
}
} // namespace
int main() {
  namespace fs = std::filesystem;
  try {
    const auto base = fs::path(std::getenv("TEST_TMPDIR") ? std::getenv("TEST_TMPDIR") : "/tmp");
    OutputLifecycle(base / ("program-output-" + std::to_string(getpid())), false);
    OutputLifecycle(base / ("program-output-named-" + std::to_string(getpid())), true);
    TemporaryReplacement(base / ("program-output-replacement-" + std::to_string(getpid())));
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
