#include "hstream/src/libs/shifts/ShiftGameEvidence.h"

#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <utility>
#include <vector>

#include "hstream/src/libs/shifts/ShiftRefusal.h"
#include "hstream/src/libs/shifts/ShiftSolver.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"

namespace hm::shifts {
namespace {
namespace fs = std::filesystem;

constexpr char kEvidenceSuffix[] = ".evidence";

std::string Joined(const std::vector<std::string>& numbers) {
  std::string text;
  for (const std::string& number : numbers)
    text += (text.empty() ? "" : ", ") + number;
  return text;
}
} // namespace

absl::StatusOr<GameEvidence> FindGameEvidence(const fs::path& game, const std::optional<int64_t>& run) {
  const fs::path directory = ShiftDirectory(game);
  std::vector<std::pair<int64_t, std::string>> found;
  if (DIR* listing = ::opendir(directory.c_str())) {
    const size_t suffix = std::strlen(kEvidenceSuffix);
    while (const dirent* entry = ::readdir(listing)) {
      const std::string name = entry->d_name;
      if (name.size() <= suffix || name.compare(name.size() - suffix, suffix, kEvidenceSuffix) != 0)
        continue;
      const auto parsed = ParseListName(name.substr(0, name.size() - suffix));
      if (parsed && !parsed->imported)
        found.emplace_back(parsed->run, name);
    }
    ::closedir(listing);
  }
  std::sort(found.begin(), found.end());
  std::vector<std::string> names;
  for (const auto& [number, name] : found)
    if (!run || number == *run)
      names.push_back(name);
  if (names.empty())
    return Refused(
        Refusal::kNoEvidence,
        absl::NotFoundError(
            game.string() + " has no evidence" + (run ? " of run " + std::to_string(*run) : std::string()) +
            ": `hstream-shifts scan` reads a run's numbers into one"));
  if (names.size() > 1)
    return absl::FailedPreconditionError(
        game.string() +
        (run ? " has the evidence of more than one run of the number " + std::to_string(*run)
             : std::string(" has the evidence of more than one run")) +
        ": " + Joined(names) +
        (run ? ". Solve one of them by its file: --evidence FILE --roster FILE --out FILE"
             : ". Say which with --run N"));
  GameEvidence evidence;
  evidence.name = names[0];
  evidence.file = directory / evidence.name;
  evidence.list_name = evidence.name.substr(0, evidence.name.size() - std::strlen(kEvidenceSuffix));
  return evidence;
}

absl::StatusOr<GameEvidence> FindGameEvidence(
    const fs::path& game,
    const std::string& named,
    const std::optional<int64_t>& run) {
  if (named.empty())
    return FindGameEvidence(game, run);
  // What `ChooseList` refuses of a name that is no list's, in its words: asked of no list, it says that, or
  // that the list is not there, which is no fault here.
  if (const auto chosen = ChooseAmong({}, named, std::nullopt); absl::IsInvalidArgument(chosen.status()))
    return chosen.status();
  GameEvidence evidence;
  evidence.list_name = named;
  evidence.name = named + kEvidenceSuffix;
  evidence.file = ShiftDirectory(game) / evidence.name;
  // An import's list was never scanned, whatever stands under its name.
  struct stat status {};
  if (ParseListName(named)->imported || ::stat(evidence.file.c_str(), &status) != 0 || !S_ISREG(status.st_mode))
    return Refused(
        Refusal::kNoEvidence,
        absl::NotFoundError(
            game.string() + " has no evidence " + evidence.name +
            ": `hstream-shifts scan` reads a run's numbers into one"));
  return evidence;
}

absl::StatusOr<WholeEvidence> ReadEvidenceWhole(const fs::path& file) {
  const auto identity = [&file](struct stat* status) { return ::stat(file.c_str(), status) == 0; };
  struct stat before {
  }, after{};
  if (!identity(&before))
    return absl::NotFoundError(file.string() + " is not there: " + std::strerror(errno));
  auto hash = FileSha256(file);
  if (!hash.ok())
    return hash.status();
  auto evidence = ReadEvidence(file);
  if (!evidence.ok())
    return evidence.status();
  if (!identity(&after) || before.st_ino != after.st_ino || before.st_size != after.st_size ||
      before.st_mtim.tv_sec != after.st_mtim.tv_sec || before.st_mtim.tv_nsec != after.st_mtim.tv_nsec)
    return absl::AbortedError(file.string() + " changed while it was read: a scan published it anew. Solve again");
  WholeEvidence read;
  read.evidence = std::move(*evidence);
  read.sha256 = std::move(*hash);
  return read;
}

} // namespace hm::shifts
