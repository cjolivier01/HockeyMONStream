// MIOpen's kernel cache as model preparation looks at it (MiopenCache.h): which directory the process's
// environment gives MIOpen, what makes a directory one MIOpen cannot keep its kernels in, and the words a
// launch is refused with. Directories of the test's own; no library of MIOpen's and no GPU.
// docs/gpu-backend-one-application-plan.md, unit 25.
#include <glib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>

#include "src/apps/hstream-cli/amd_sides/MiopenCache.h"

namespace {
namespace fs = std::filesystem;
using hm::application::amd::MiopenCannotKeepKernels;
using hm::application::amd::MiopenKernelCache;
using hm::application::amd::RequireMiopenKernelCache;

int failures = 0;
int checked = 0;

void Expect(bool condition, const std::string& what) {
  ++checked;
  if (!condition) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

std::string Why(const fs::path& directory) {
  const auto why = MiopenCannotKeepKernels(directory);
  return why ? *why : std::string("it can");
}

void Touch(const fs::path& file) {
  std::ofstream(file) << "kernels";
}

void TestTheDirectory(const fs::path& scratch) {
  const fs::path home = scratch / "home";
  fs::create_directories(home);
  g_setenv("HOME", home.c_str(), TRUE);
  g_unsetenv("MIOPEN_CUSTOM_CACHE_DIR");
  const fs::path standard = MiopenKernelCache();
  Expect(
      standard == home / ".cache" / "miopen",
      "with no directory named, MIOpen's own below the home: " + standard.string());
  g_setenv("XDG_CACHE_HOME", (scratch / "xdg").c_str(), TRUE);
  Expect(MiopenKernelCache() == standard, "a cache home of the session's does not move it");
  g_setenv("MIOPEN_CUSTOM_CACHE_DIR", (scratch / "named").c_str(), TRUE);
  Expect(MiopenKernelCache() == scratch / "named", "a named directory is the one");
  g_setenv("MIOPEN_CUSTOM_CACHE_DIR", "", TRUE);
  Expect(MiopenKernelCache() == standard, "a name that is empty names none");
  g_unsetenv("MIOPEN_CUSTOM_CACHE_DIR");
  g_setenv("HOME", (scratch / "another").c_str(), TRUE);
  Expect(
      MiopenKernelCache() == scratch / "another" / ".cache" / "miopen",
      "the home is the one the environment names when the directory is asked for");
  g_unsetenv("HOME");
  Expect(
      MiopenKernelCache() == fs::path(g_get_home_dir()) / ".cache" / "miopen", "and the account's where it names none");
  g_setenv("HOME", "", TRUE);
  Expect(
      MiopenKernelCache() == fs::path(g_get_home_dir()) / ".cache" / "miopen" && MiopenKernelCache().is_absolute(),
      "or names an empty one: " + MiopenKernelCache().string());
  g_setenv("HOME", home.c_str(), TRUE);
}

void TestWhatCanBeWritten(const fs::path& scratch) {
  const bool root = geteuid() == 0;
  if (root)
    std::cout << "the test runs as root, which may write anywhere: the cases of a mode are left out" << std::endl;

  // A directory that is there.
  const fs::path there = scratch / "there";
  fs::create_directories(there);
  Expect(Why(there) == "it can", "an empty directory the process may write: " + Why(there));
  Touch(there / "gfx1200_16.ukdb");
  Touch(there / "notes.txt");
  Expect(Why(there) == "it can", "with a database it may write, and another file");
  if (!root) {
    chmod((there / "notes.txt").c_str(), 0400);
    Expect(Why(there) == "it can", "a file that is no database may be read-only");
    chmod((there / "gfx1200_16.ukdb").c_str(), 0400);
    Expect(
        Why(there) == "its kernel database gfx1200_16.ukdb cannot be written",
        "a database that is read-only: " + Why(there));
    chmod((there / "gfx1200_16.ukdb").c_str(), 0200);
    Expect(
        Why(there) == "its kernel database gfx1200_16.ukdb cannot be written",
        "a database that cannot be read is not one MIOpen can open: " + Why(there));
    chmod((there / "gfx1200_16.ukdb").c_str(), 0600);
    chmod(there.c_str(), 0500);
    Expect(Why(there) == "it cannot be written", "a directory that takes no new entry: " + Why(there));
    chmod(there.c_str(), 0200);
    Expect(Why(there) == "it cannot be written", "nor one that cannot be searched: " + Why(there));
    // One that takes an entry and cannot be listed: its databases cannot be looked at.
    chmod(there.c_str(), 0300);
    Expect(Why(there) == "it cannot be read", "a directory that cannot be listed: " + Why(there));
    chmod(there.c_str(), 0700);
  }
  fs::create_directories(there / "data.ukdb");
  Expect(Why(there) == "it can", "a directory with a database's name is none");
  if (!root) {
    chmod((there / "data.ukdb").c_str(), 0500);
    Expect(Why(there) == "it can", "whether it can be written or not: " + Why(there));
    chmod((there / "data.ukdb").c_str(), 0700);
  }

  // A directory in it that is named for a version of the library holds a database too.
  const fs::path versions = scratch / "versions";
  fs::create_directories(versions / "3.4.0.f10c6ed80-dirty");
  fs::create_directories(versions / "3.6.2.8faffed0f");
  fs::create_directories(versions / "another");
  fs::create_directories(versions / "3.x.1");
  fs::create_directories(versions / "12.0");
  Touch(versions / "3.4.0.f10c6ed80-dirty" / "gfx1200_16.ukdb");
  Touch(versions / "another" / "gfx1200_16.ukdb");
  Expect(Why(versions) == "it can", "versions' directories the process may write: " + Why(versions));
  if (!root) {
    chmod((versions / "3.4.0.f10c6ed80-dirty" / "gfx1200_16.ukdb").c_str(), 0400);
    Expect(
        Why(versions) == "its kernel database 3.4.0.f10c6ed80-dirty/gfx1200_16.ukdb cannot be written",
        "a version's database that is read-only: " + Why(versions));
    chmod((versions / "3.4.0.f10c6ed80-dirty" / "gfx1200_16.ukdb").c_str(), 0600);
    chmod((versions / "3.6.2.8faffed0f").c_str(), 0500);
    Expect(
        Why(versions) == "its directory 3.6.2.8faffed0f cannot be written",
        "a version's directory that takes no new entry: " + Why(versions));
    chmod((versions / "3.6.2.8faffed0f").c_str(), 0300);
    Expect(
        Why(versions) == "its directory 3.6.2.8faffed0f/ cannot be read",
        "a version's directory that cannot be listed: " + Why(versions));
    chmod((versions / "3.6.2.8faffed0f").c_str(), 0700);
    // A directory that is not named as a version is not MIOpen's: what it holds is not looked at. A name
    // with a part that holds no digit, the third as much as the first two, or with another mark than a dot
    // between its parts, is none.
    chmod((versions / "another" / "gfx1200_16.ukdb").c_str(), 0400);
    for (const char* name : {".1.2", "3..1", "3x6x2", "3.6.x"})
      fs::create_directories(versions / name);
    for (const char* name : {"another", "3.x.1", "12.0", ".1.2", "3..1", "3x6x2", "3.6.x"})
      chmod((versions / name).c_str(), 0500);
    Expect(Why(versions) == "it can", "directories of other names are not looked into: " + Why(versions));
    for (const char* name : {"another", "3.x.1", "12.0", ".1.2", "3..1", "3x6x2", "3.6.x"})
      chmod((versions / name).c_str(), 0700);
    // A version's name with nothing behind its third number, and a file of such a name.
    fs::create_directories(versions / "3.6.2");
    chmod((versions / "3.6.2").c_str(), 0500);
    Expect(
        Why(versions) == "its directory 3.6.2 cannot be written",
        "three numbers are a version's name: " + Why(versions));
    chmod((versions / "3.6.2").c_str(), 0700);
    Touch(versions / "1.2.3");
    chmod((versions / "1.2.3").c_str(), 0400);
    Expect(Why(versions) == "it can", "a file named as a version is no directory of one");
  }

  // Something else in its place.
  Touch(scratch / "file");
  Expect(Why(scratch / "file") == "it is not a directory", "a file in its place: " + Why(scratch / "file"));
  fs::create_directory_symlink(there, scratch / "link");
  Expect(Why(scratch / "link") == "it can", "a link to a directory is that directory");

  // A directory that is not there.
  Expect(Why(scratch / "new") == "it can", "a directory MIOpen can make");
  Expect(
      Why(scratch / "new" / "deeper" / "still") == "it can", "also several levels below the nearest one that is there");
  Expect(
      Why(scratch / "file" / "below") == "it is not there and " + (scratch / "file").string() + " is not a directory",
      "one below a file: " + Why(scratch / "file" / "below"));
  if (!root) {
    const fs::path closed = scratch / "closed";
    fs::create_directories(closed);
    chmod(closed.c_str(), 0500);
    Expect(
        Why(closed / "miopen") == "it is not there and cannot be made: " + closed.string() + " cannot be written",
        "one below a directory that takes no new entry: " + Why(closed / "miopen"));
    Expect(
        Why(closed / "a" / "b") == "it is not there and cannot be made: " + closed.string() + " cannot be written",
        "however far below");
    chmod(closed.c_str(), 0700);
  }
  // A name that does not begin at the root.
  const fs::path before = fs::current_path();
  fs::current_path(scratch);
  Expect(
      Why("relative-and-new") == "it can", "a name that begins where the process stands: " + Why("relative-and-new"));
  Expect(Why("file/below") != "it can", "and one below a file there is not taken for one MIOpen can make");
  fs::current_path(before);
}

void TestTheRefusal(const fs::path& scratch) {
  const fs::path good = scratch / "good";
  fs::create_directories(good);
  g_setenv("MIOPEN_CUSTOM_CACHE_DIR", good.c_str(), TRUE);
  Expect(RequireMiopenKernelCache().ok(), "a launch whose MIOpen can keep its kernels goes on");
  Expect(fs::is_empty(good), "and nothing was written there to find that out");
  g_setenv("MIOPEN_CUSTOM_CACHE_DIR", (scratch / "file").c_str(), TRUE);
  const absl::Status refused = RequireMiopenKernelCache();
  Expect(
      absl::IsFailedPrecondition(refused) &&
          refused.message() ==
              "MIOpen cannot keep its kernel cache in " + (scratch / "file").string() +
                  " (it is not a directory): a model would run without it and give wrong results. Name a directory "
                  "the launch can write in MIOPEN_CUSTOM_CACHE_DIR (hm::application::PrepareModels)",
      "one whose MIOpen cannot is refused by the directory, the reason and the variable: " +
          std::string(refused.message()));
  g_setenv("MIOPEN_CUSTOM_CACHE_DIR", (scratch / "not-yet" / "made").c_str(), TRUE);
  Expect(
      RequireMiopenKernelCache().ok() && !fs::exists(scratch / "not-yet"),
      "a directory MIOpen will make is not made by the check");
  // A name with a `~` in it: MIOpen reads the `~` as the account's home, so the directory as it is written
  // is not the one MIOpen writes. It is refused by the variable and the name, where it begins with the `~`
  // and where the `~` stands inside, though a directory of that very name is there and can be written.
  const fs::path before = fs::current_path();
  fs::current_path(scratch);
  fs::create_directories(scratch / "~" / "kernels");
  fs::create_directories(scratch / "in~side");
  for (const std::string& name : {std::string("~/kernels"), (scratch / "in~side").string(), std::string("~")}) {
    Expect(Why(name) == "it can", "a directory named " + name + " is there and can be written: " + Why(name));
    g_setenv("MIOPEN_CUSTOM_CACHE_DIR", name.c_str(), TRUE);
    const absl::Status tilde = RequireMiopenKernelCache();
    Expect(
        absl::IsFailedPrecondition(tilde) &&
            tilde.message() ==
                "MIOPEN_CUSTOM_CACHE_DIR names " + name +
                    ": MIOpen reads each `~` of a name as the account's home, and the directory it then keeps its "
                    "kernel cache in is not looked at here. Name the directory by its full path "
                    "(hm::application::PrepareModels)",
        "a name with a `~` in it is refused by the variable and the name: " + std::string(tilde.message()));
  }
  fs::current_path(before);
  // The home's own default is no named directory, whatever the home's name holds.
  g_unsetenv("MIOPEN_CUSTOM_CACHE_DIR");
  const fs::path tilde_home = scratch / "ho~me";
  fs::create_directories(tilde_home);
  g_setenv("HOME", tilde_home.c_str(), TRUE);
  Expect(RequireMiopenKernelCache().ok(), "a home with a `~` in its name is not a named directory");
  g_setenv("HOME", (scratch / "home").c_str(), TRUE);
  g_unsetenv("MIOPEN_CUSTOM_CACHE_DIR");
}
} // namespace

int main() {
  const char* const given = g_getenv("TEST_TMPDIR");
  const fs::path scratch =
      fs::path(given && *given ? given : g_get_tmp_dir()) / ("miopen-cache-" + std::to_string(getpid()));
  fs::remove_all(scratch);
  fs::create_directories(scratch);
  TestTheDirectory(scratch);
  TestWhatCanBeWritten(scratch);
  TestTheRefusal(scratch);
  std::error_code ignored;
  fs::remove_all(scratch, ignored);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
