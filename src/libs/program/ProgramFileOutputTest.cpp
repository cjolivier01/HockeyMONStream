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
    Check(entries.size() == 1, "Named fallback left unexpected crash artifacts");
    Check(
        entries.front().filename().string().rfind(".hstream-program-output-", 0) == 0,
        "Named fallback crash artifact is not its private temporary");
    fs::remove(entries.front());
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
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
