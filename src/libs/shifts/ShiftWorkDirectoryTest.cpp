// Where a scan builds its evidence: which places qualify, with made-up answers for what file system a
// directory is on and how much room it has.
#include "hstream/src/libs/shifts/ShiftWorkDirectory.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <string>

#include "hstream/src/libs/shifts/ShiftJson.h"

namespace {
namespace fs = std::filesystem;
using namespace hm::shifts;

int failures = 0;

void Check(bool condition, const std::string& what) {
  if (condition)
    return;
  ++failures;
  std::cerr << "FAIL: " << what << '\n';
}

constexpr uint64_t kExt4 = 0xef53, kNfs = 0x6969, kSmb = 0x517b, kCifs = 0xff534d42, kSmb2 = 0xfe534d42;
constexpr uint64_t kFuse = 0x65735546, kTmpfs = 0x01021994, kRamfs = 0x858458f6, kXfs = 0x58465342;
constexpr uint64_t kGigabyte = 1000000000;

// The answers a test gives for its directories; a directory it does not name cannot be asked.
struct Answers {
  std::map<std::string, FilesystemAnswer> of;
  FilesystemProbe probe() const {
    return [this](const fs::path& directory) -> std::optional<FilesystemAnswer> {
      const auto found = of.find(directory.string());
      return found == of.end() ? std::nullopt : std::optional<FilesystemAnswer>(found->second);
    };
  }
};

void Kinds() {
  Check(NotALocalDisk(kExt4).empty() && NotALocalDisk(kXfs).empty(), "ext4 and XFS are local disks");
  Check(NotALocalDisk(kNfs) == "a network file system (NFS)", "NFS is none");
  Check(NotALocalDisk(kSmb) == "a network file system (SMB)", "nor SMB");
  Check(
      NotALocalDisk(kCifs) == "a network file system (SMB)" && NotALocalDisk(kSmb2) == "a network file system (SMB)",
      "under its three numbers");
  Check(NotALocalDisk(kFuse) == "a file system served by a program (FUSE)", "nor FUSE");
  Check(NotALocalDisk(kTmpfs) == "memory, not a disk" && NotALocalDisk(kRamfs) == "memory, not a disk", "nor memory");
  const std::string name = WorkDirectoryName();
  const std::string start = "hstream-shifts-" + std::to_string(::geteuid()) + "-";
  Check(name.rfind(start, 0) == 0 && name.size() == start.size() + 16, "the per-user directory's name: " + name);
  Check(
      name.find_first_not_of("0123456789abcdef", start.size()) == std::string::npos,
      "ends in sixteen hexadecimal digits");
  Check(WorkDirectoryName() == name, "and is the same every time on one host");
  // The digits are of this host's name: two hosts that share a disk have a directory each.
  char host[256] = {};
  Check(
      ::gethostname(host, sizeof(host) - 1) == 0 && name.substr(start.size()) == json::Sha256Hex(host).substr(0, 16),
      "the first sixteen digits of its host name's hash");
}

void Chosen(const fs::path& root) {
  const fs::path share = root / "share", memory = root / "memory", full = root / "full", disk = root / "disk";
  const fs::path second = root / "second", file = root / "a-file";
  for (const fs::path& directory : {share, memory, full, disk, second})
    fs::create_directories(directory);
  std::ofstream(file) << "x";
  Answers answers;
  answers.of[share.string()] = {kNfs, 100 * kGigabyte};
  answers.of[memory.string()] = {kTmpfs, 100 * kGigabyte};
  answers.of[full.string()] = {kExt4, kGigabyte / 2};
  answers.of[disk.string()] = {kExt4, 100 * kGigabyte};
  answers.of[second.string()] = {kXfs, 100 * kGigabyte};

  WorkDirectoryRequest request;
  request.probe = answers.probe();
  request.needed_bytes = kGigabyte / 4 + 1; // twice that is a byte more than the full disk has
  request.candidates = {root / "absent", file, "relative/place", share, memory, full, disk, second};
  auto chosen = ChooseWorkDirectory(request);
  Check(chosen.ok(), "a place is found: " + std::string(chosen.status().message()));
  if (chosen.ok()) {
    Check(
        chosen->directory == disk / WorkDirectoryName(),
        "the first local disk with room: " + chosen->directory.string());
    Check(chosen->warnings.empty(), "without a warning");
    struct stat status {};
    Check(
        ::lstat(chosen->directory.c_str(), &status) == 0 && S_ISDIR(status.st_mode) && (status.st_mode & 0777) == 0700,
        "its per-user directory is made, for this user alone");
    Check(
        !fs::exists(share / WorkDirectoryName()) && !fs::exists(full / WorkDirectoryName()),
        "nothing is made in a place that was passed over");
  }
  // Room for exactly twice the evidence is room.
  answers.of[full.string()] = {kExt4, 2 * request.needed_bytes};
  request.probe = answers.probe();
  chosen = ChooseWorkDirectory(request);
  Check(chosen.ok() && chosen->directory == full / WorkDirectoryName(), "exactly twice the evidence fits");
  answers.of[full.string()] = {kExt4, 2 * request.needed_bytes - 1};
  request.probe = answers.probe();
  chosen = ChooseWorkDirectory(request);
  Check(chosen.ok() && chosen->directory == disk / WorkDirectoryName(), "a byte less does not");

  // A per-user directory that is there is taken only where it is this user's alone.
  request.candidates = {second};
  chosen = ChooseWorkDirectory(request);
  Check(chosen.ok(), "made once");
  chosen = ChooseWorkDirectory(request);
  Check(chosen.ok() && chosen->directory == second / WorkDirectoryName(), "and taken again");
  ::chmod((second / WorkDirectoryName()).c_str(), 0750);
  chosen = ChooseWorkDirectory(request);
  Check(
      absl::IsFailedPrecondition(chosen.status()) &&
          chosen.status().message() ==
              "no local disk was found for the scan's work (" + second.string() +
                  " its per-user directory is open to other users): name a directory on a local disk with --work-dir",
      "one that others may enter is refused: " + std::string(chosen.status().message()));
  fs::remove(second / WorkDirectoryName());
  std::ofstream(second / WorkDirectoryName()) << "x";
  chosen = ChooseWorkDirectory(request);
  Check(
      absl::IsFailedPrecondition(chosen.status()) &&
          chosen.status().message().find("its per-user directory is no directory") != std::string::npos,
      "a file of its name: " + std::string(chosen.status().message()));
  fs::remove(second / WorkDirectoryName());
  fs::create_directory(root / "elsewhere");
  fs::create_directory_symlink(root / "elsewhere", second / WorkDirectoryName());
  chosen = ChooseWorkDirectory(request);
  Check(
      absl::IsFailedPrecondition(chosen.status()) &&
          chosen.status().message().find("its per-user directory is no directory") != std::string::npos,
      "a link of its name: " + std::string(chosen.status().message()));
  fs::remove(second / WorkDirectoryName());

  // A place that takes no new directory: its per-user directory cannot be made, and the system's reason is said.
  if (::geteuid() != 0) {
    const fs::path closed = root / "closed";
    fs::create_directory(closed);
    ::chmod(closed.c_str(), 0500);
    answers.of[closed.string()] = {kExt4, 100 * kGigabyte};
    request.probe = answers.probe();
    request.candidates = {closed};
    chosen = ChooseWorkDirectory(request);
    Check(
        absl::IsFailedPrecondition(chosen.status()) &&
            chosen.status().message() ==
                "no local disk was found for the scan's work (" + closed.string() +
                    " its per-user directory cannot be made: Permission denied): name a directory on a local disk "
                    "with --work-dir",
        "a place that takes no directory: " + std::string(chosen.status().message()));
    request.named = closed;
    chosen = ChooseWorkDirectory(request);
    Check(
        absl::IsFailedPrecondition(chosen.status()) &&
            chosen.status().message() ==
                closed.string() +
                    " cannot hold a scan's work: its per-user directory cannot be made: Permission denied",
        "the same place, named: " + std::string(chosen.status().message()));
    request.named.reset();
    ::chmod(closed.c_str(), 0700);
  } else {
    std::cout << "SKIPPED: the test runs as root, for whom every directory takes a new one: a place whose "
                 "per-user directory cannot be made was not tried\n";
  }

  // Nothing qualifies: every place with why.
  answers.of[full.string()] = {kExt4, kGigabyte / 2};
  request.probe = answers.probe();
  request.candidates = {root / "absent", file, "relative/place", share, memory, full, root / "unasked"};
  fs::create_directory(root / "unasked");
  chosen = ChooseWorkDirectory(request);
  Check(
      absl::IsFailedPrecondition(chosen.status()) &&
          chosen.status().message() ==
              "no local disk was found for the scan's work (" + (root / "absent").string() +
                  " is not a directory that is there; " + file.string() +
                  " is not a directory that is there; relative/place is not a directory that is there; " +
                  share.string() + " is a network file system (NFS); " + memory.string() + " is memory, not a disk; " +
                  full.string() + " has no room for twice the evidence (500 MB are needed, 500 MB are free); " +
                  (root / "unasked").string() +
                  " cannot be asked what file system it is on): name a directory on a local disk with --work-dir",
      "no place qualifies: " + std::string(chosen.status().message()));
  request.candidates.clear();
  chosen = ChooseWorkDirectory(request);
  Check(
      chosen.status().message() ==
          "no local disk was found for the scan's work (no place was looked at): name a directory on a local disk with "
          "--work-dir",
      "no place to look at: " + std::string(chosen.status().message()));

  // A directory a person names is taken as given, with a warning where it is no local disk.
  request.candidates = {disk};
  request.named = share;
  chosen = ChooseWorkDirectory(request);
  Check(chosen.ok() && chosen->directory == share / WorkDirectoryName(), "a named directory on a share is taken");
  Check(
      chosen.ok() && chosen->warnings.size() == 1 &&
          chosen->warnings[0] ==
              share.string() +
                  " is a network file system (NFS): a scan writes its work there all the same, as it was named, and is "
                  "slower for it or does not outlast this host's next start",
      "with a warning: " + (chosen.ok() && !chosen->warnings.empty() ? chosen->warnings[0] : std::string()));
  request.named = full;
  chosen = ChooseWorkDirectory(request);
  Check(chosen.ok() && chosen->warnings.empty(), "a named directory is not asked for room");
  request.named = root / "unasked";
  chosen = ChooseWorkDirectory(request);
  Check(chosen.ok() && chosen->warnings.empty(), "nor does it need an answer about its file system");
  request.named = root / "absent";
  chosen = ChooseWorkDirectory(request);
  Check(
      absl::IsFailedPrecondition(chosen.status()) &&
          chosen.status().message() ==
              (root / "absent").string() + " is not the full path of a directory that is there",
      "a named directory that is not there: " + std::string(chosen.status().message()));
  request.named = fs::path("relative");
  Check(absl::IsFailedPrecondition(ChooseWorkDirectory(request).status()), "nor a relative one");
  request.named = file;
  Check(absl::IsFailedPrecondition(ChooseWorkDirectory(request).status()), "nor a file");
  // The same answer before a command's long work, from a check that makes nothing.
  {
    const absl::Status absent = CheckNamedWorkDirectory(root / "absent");
    Check(
        absl::IsFailedPrecondition(absent) &&
            absent.message() == (root / "absent").string() + " is not the full path of a directory that is there",
        "a named directory that is not there, asked ahead: " + std::string(absent.message()));
    Check(
        absl::IsFailedPrecondition(CheckNamedWorkDirectory("relative")) &&
            absl::IsFailedPrecondition(CheckNamedWorkDirectory(file)),
        "nor a relative one or a file, asked ahead");
    fs::create_directories(root / "untouched");
    Check(
        CheckNamedWorkDirectory(root / "untouched").ok() && fs::is_empty(root / "untouched") &&
            !fs::exists(root / "absent"),
        "a directory that is there is taken, and the check makes nothing in it");
  }
  // A relative path is no place where it names a directory from where the command stands, either: neither as
  // the directory a person names nor as a place to look at.
  {
    const fs::path stood = fs::current_path();
    fs::current_path(root);
    request.named = fs::path("disk");
    chosen = ChooseWorkDirectory(request);
    Check(
        absl::IsFailedPrecondition(chosen.status()) &&
            chosen.status().message() == "disk is not the full path of a directory that is there",
        "a relative path to a directory that is there, named: " + std::string(chosen.status().message()));
    request.named.reset();
    request.candidates = {"disk"};
    chosen = ChooseWorkDirectory(request);
    Check(
        absl::IsFailedPrecondition(chosen.status()) &&
            chosen.status().message() ==
                "no local disk was found for the scan's work (disk is not a directory that is there): name a "
                "directory on a local disk with --work-dir",
        "and as a place to look at: " + std::string(chosen.status().message()));
    request.candidates = {disk};
    fs::current_path(stood);
  }
  ::chmod((full / WorkDirectoryName()).c_str(), 0777);
  request.named = full;
  chosen = ChooseWorkDirectory(request);
  Check(
      absl::IsFailedPrecondition(chosen.status()) &&
          chosen.status().message() ==
              full.string() + " cannot hold a scan's work: its per-user directory is open to other users",
      "a named directory whose per-user directory others may enter: " + std::string(chosen.status().message()));
}

void TheSystem(const fs::path& root) {
  // The system's own answer for the test's directory: a type and some room.
  const auto answer = ProbeFilesystem(root);
  Check(answer.has_value() && answer->type != 0, "the system answers for a directory");
  Check(!ProbeFilesystem(root / "nowhere").has_value(), "and not for one that is not there");
  const auto candidates = DefaultWorkCandidates();
  Check(!candidates.empty() && candidates.back() == "/var/tmp", "the last place looked at is /var/tmp");
  const char* home = std::getenv("HOME");
  if (home != nullptr && *home == '/')
    Check(candidates.size() == 2 && candidates[0] == fs::path(home) / ".hstream", "the first is the product's home");
  // A home that is no full path, and no home at all, are no place to look at.
  const std::string kept = home != nullptr ? home : "";
  ::setenv("HOME", "somewhere/relative", 1);
  Check(DefaultWorkCandidates() == std::vector<fs::path>{"/var/tmp"}, "a home that is no full path is not looked at");
  ::unsetenv("HOME");
  Check(DefaultWorkCandidates() == std::vector<fs::path>{"/var/tmp"}, "nor is a home that is not set");
  ::setenv("HOME", "/a/home", 1);
  Check(
      DefaultWorkCandidates() == std::vector<fs::path>({"/a/home/.hstream", "/var/tmp"}),
      "a home that is a full path is, before /var/tmp");
  if (home != nullptr)
    ::setenv("HOME", kept.c_str(), 1);
  else
    ::unsetenv("HOME");
}

} // namespace

int main() {
  const char* temporary = std::getenv("TEST_TMPDIR");
  std::string made =
      (fs::path(temporary != nullptr && *temporary != '\0' ? temporary : "/tmp") / "shift-work-XXXXXX").string();
  if (::mkdtemp(made.data()) == nullptr) {
    std::cerr << "FAIL: no directory for the test's files\n";
    return 1;
  }
  Kinds();
  Chosen(made);
  TheSystem(made);
  std::error_code ignored;
  fs::remove_all(made, ignored);
  if (failures != 0) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "shift_work_directory_test: every check passed\n";
  return 0;
}
