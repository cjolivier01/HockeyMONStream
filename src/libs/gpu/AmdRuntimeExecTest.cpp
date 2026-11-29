// Runs this binary as a child once per scenario. The child selects and applies
// a runtime and, when that returns, reports the environment it ended up with.
// A pass that re-executes never returns, so each scenario yields one report.
#include "hstream/src/libs/gpu/AmdRuntime.h"

#include <gst/gst.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;
constexpr char kActive[] = "HSTREAM_AMD_RUNTIME_ACTIVE";

void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}

std::string Value(const char* name) {
  const char* value = std::getenv(name);
  return value ? value : "";
}

std::string GstreamerCore() {
  guint major = 0, minor = 0, micro = 0, nano = 0;
  gst_version(&major, &minor, &micro, &nano);
  return std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(micro);
}

// "--process" selects the way a program does. "--core" also supplies the
// MIGraphX core a program linked against MIGraphX would have loaded, which
// this test binary does not link.
int Child(char** argv) {
  const bool reexecuted = !Value(kActive).empty();
  std::vector<std::string> notes;
  absl::Status status;
  if (std::strcmp(argv[1], "--process") == 0) {
    status = hm::gpu::UseAmdRuntime(argv, &notes);
  } else {
    hm::gpu::AmdRuntimeQuery query;
    query.explicit_va = Value("HSTREAM_AMD_VA_RUNTIME");
    query.explicit_migraphx = Value("HSTREAM_AMD_MIGRAPHX_RUNTIME");
    query.cache_root = Value("TEST_CACHE_ROOT");
    query.os_version = "test";
    query.gstreamer_core = GstreamerCore();
    query.migraphx_core = Value("TEST_MIGRAPHX_CORE");
    auto selection = hm::gpu::FindAmdRuntime(query);
    status = selection.status();
    if (selection.ok()) {
      notes = selection->notes;
      status = hm::gpu::ApplyAmdRuntime(*selection, argv);
    }
  }
  std::cout << "ok=" << status.ok() << "\nreexecuted=" << reexecuted << "\nactive=" << Value(kActive)
            << "\nlibrary=" << Value("LD_LIBRARY_PATH") << "\nplugins=" << Value("GST_PLUGIN_PATH_1_0")
            << "\nargument=" << argv[2] << "\nnotes=";
  for (const auto& note : notes)
    std::cout << note << "; ";
  std::cout << "\nerror=" << status.message() << "\n";
  return 0;
}

using Report = std::map<std::string, std::string>;

// Replaces the environment entirely: nothing inherited can select a runtime.
Report Run(const std::string& executable, const char* mode, const std::vector<std::string>& environment) {
  std::array<int, 2> output{};
  Check(::pipe(output.data()) == 0, "pipe failed");
  const pid_t child = ::fork();
  Check(child >= 0, "fork failed");
  if (child == 0) {
    ::dup2(output[1], STDOUT_FILENO);
    ::close(output[0]);
    ::close(output[1]);
    std::vector<char*> variables;
    for (const auto& variable : environment)
      variables.push_back(const_cast<char*>(variable.c_str()));
    variables.push_back(nullptr);
    char name[] = "runtime-child";
    char argument[] = "kept argument";
    char* arguments[] = {name, const_cast<char*>(mode), argument, nullptr};
    ::execve(executable.c_str(), arguments, variables.data());
    ::_exit(127);
  }
  ::close(output[1]);
  std::string text;
  std::array<char, 4096> buffer{};
  for (ssize_t count; (count = ::read(output[0], buffer.data(), buffer.size())) > 0;)
    text.append(buffer.data(), static_cast<size_t>(count));
  ::close(output[0]);
  int state = 0;
  Check(::waitpid(child, &state, 0) == child && WIFEXITED(state) && WEXITSTATUS(state) == 0, "child failed: " + text);
  Report report;
  size_t reports = 0;
  for (size_t begin = 0; begin < text.size();) {
    const auto end = std::min(text.find('\n', begin), text.size());
    const auto line = text.substr(begin, end - begin);
    const auto equals = line.find('=');
    Check(equals != std::string::npos, "malformed report line: " + line);
    reports += line.compare(0, equals, "ok") == 0;
    report[line.substr(0, equals)] = line.substr(equals + 1);
    begin = end + 1;
  }
  Check(reports == 1, "expected exactly one report, got " + std::to_string(reports));
  Check(report["argument"] == "kept argument", "the program arguments were not preserved");
  return report;
}

std::string OsVersion() {
  std::ifstream release("/etc/os-release");
  for (std::string line; std::getline(release, line);) {
    if (line.rfind("VERSION_ID=", 0) != 0)
      continue;
    auto value = line.substr(sizeof("VERSION_ID=") - 1);
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
      value = value.substr(1, value.size() - 2);
    return value;
  }
  return "";
}

// Placeholders. The child links neither library and never starts GStreamer.
fs::path VaRuntime(const fs::path& prefix) {
  fs::create_directories(prefix / "lib");
  fs::create_directories(prefix / "plugins");
  std::ofstream(prefix / "lib/libgstva-1.0.so.0") << "library";
  std::ofstream(prefix / "plugins/libgstva.so") << "plugin";
  std::ofstream(prefix / "build-info.txt") << "GStreamer core: " << GstreamerCore() << "\n";
  return prefix;
}

void TestVa(const std::string& executable, const fs::path& root) {
  const auto runtime = VaRuntime(root / "runtime");
  const auto library = (runtime / "lib").string(), plugins = (runtime / "plugins").string();
  const auto select = "HSTREAM_AMD_VA_RUNTIME=" + runtime.string();

  auto report = Run(executable, "--process", {select});
  Check(report["ok"] == "1" && report["reexecuted"] == "1", "a selected runtime must re-execute once");
  Check(report["active"] == "1", "the re-executed process was not marked");
  Check(report["library"] == library && report["plugins"] == plugins, "the runtime is not first on both paths");

  // Existing entries follow the runtime. The legacy plugin variable is
  // inherited because GStreamer ignores it once the versioned one is set.
  report = Run(executable, "--process", {select, "LD_LIBRARY_PATH=/opt/a:/opt/b", "GST_PLUGIN_PATH=/legacy"});
  Check(report["reexecuted"] == "1", "existing search paths must not prevent selection");
  Check(report["library"] == library + ":/opt/a:/opt/b", "existing library paths were lost or reordered");
  Check(report["plugins"] == plugins + ":/legacy", "the legacy plugin path was not inherited");
  report = Run(executable, "--process", {select, "GST_PLUGIN_PATH_1_0=/versioned", "GST_PLUGIN_PATH=/legacy"});
  Check(report["plugins"] == plugins + ":/versioned", "the versioned plugin path must win over the legacy one");

  // Launched through the runtime's own `run` script: nothing to change.
  report = Run(
      executable, "--process", {select, "LD_LIBRARY_PATH=/opt/a:" + library, "GST_PLUGIN_PATH_1_0=" + plugins + ":/x"});
  Check(report["ok"] == "1" && report["reexecuted"] == "0", "a supplied runtime must not re-execute");
  Check(report["active"] == "1", "a supplied runtime must still be marked active");
  Check(report["library"] == "/opt/a:" + library, "a supplied runtime's paths must be left as given");
  // Only one of the two paths supplied is not the runtime's launcher.
  report = Run(executable, "--process", {select, "LD_LIBRARY_PATH=/opt/a:" + library});
  Check(report["reexecuted"] == "1" && report["plugins"] == plugins, "a half-supplied runtime must be completed");
  Check(report["library"] == "/opt/a:" + library, "an entry already present must not be duplicated");

  // An unusable explicit runtime stops startup and names the variable.
  report = Run(executable, "--process", {"HSTREAM_AMD_VA_RUNTIME=" + (root / "missing").string()});
  Check(report["ok"] == "0" && report["reexecuted"] == "0", "an unusable explicit runtime must fail");
  Check(report["error"].find("HSTREAM_AMD_VA_RUNTIME") != std::string::npos, "the failure must name the variable");
  Check(report["active"].empty() && report["library"].empty(), "a failed selection must not change the process");

  // Nothing installed: the installed plugin is used and the caller is told why.
  const auto empty = root / "empty";
  fs::create_directories(empty / "hstream");
  report = Run(executable, "--process", {"XDG_CACHE_HOME=" + empty.string()});
  Check(report["ok"] == "1" && report["reexecuted"] == "0" && report["active"].empty(), "no runtime, no change");
  Check(report["notes"].find("none is installed") != std::string::npos, "the caller must learn why");
  report = Run(executable, "--process", {});
  Check(report["ok"] == "1" && report["reexecuted"] == "0" && !report["notes"].empty(), "no cache location");

  // The per-user cache, as `make private-amd-gstreamer` lays it out.
  const auto release = OsVersion();
  Check(!release.empty(), "this host's os-release has no VERSION_ID");
  const auto cached = VaRuntime(root / "home/.cache/hstream" / ("gstva-" + release + "-r3"));
  report = Run(executable, "--process", {"HOME=" + (root / "home").string()});
  Check(report["reexecuted"] == "1" && report["library"] == (cached / "lib").string(), "the cached runtime was missed");
  const auto xdg = VaRuntime(root / "xdg/hstream" / ("gstva-" + release + "-r1"));
  report =
      Run(executable, "--process", {"HOME=" + (root / "home").string(), "XDG_CACHE_HOME=" + (root / "xdg").string()});
  Check(report["library"] == (xdg / "lib").string(), "XDG_CACHE_HOME must win over HOME");
}

void TestMigraphx(const std::string& executable, const fs::path& root) {
  const std::string name = "libmigraphx.so.2012000";
  const auto sdk = root / "sdk";
  fs::create_directories(sdk / "lib/migraphx/lib");
  std::ofstream(sdk / "lib/migraphx/lib" / name) << "core";
  const auto loaded = "TEST_MIGRAPHX_CORE=" + (sdk / "lib/migraphx/lib" / name).string();
  const auto cache = root / "core-cache";
  const auto core = cache / "migraphx-core-r1";
  fs::create_directories(core / "lib");
  std::ofstream(core / "lib" / name) << "private core";
  std::ofstream(core / "build-info.txt") << "SDK: " << sdk.string() << "\n";
  const auto search = "TEST_CACHE_ROOT=" + cache.string();
  // The order the core's own launcher uses: private core, then the SDK's
  // MIGraphX libraries, then the SDK.
  const auto core_path =
      (core / "lib").string() + ":" + (sdk / "lib/migraphx/lib").string() + ":" + (sdk / "lib").string();

  auto report = Run(executable, "--core", {search, loaded});
  Check(report["ok"] == "1" && report["reexecuted"] == "1", "a matching private core must re-execute once");
  Check(report["library"] == core_path, "the private core and its SDK are not first on the library path");
  Check(report["plugins"].empty(), "a core alone must not invent a plugin path");

  report = Run(executable, "--core", {search, loaded, "LD_LIBRARY_PATH=/opt/a"});
  Check(report["library"] == core_path + ":/opt/a", "existing library paths must follow the core");

  // Launched through the core's own `run` script.
  report = Run(executable, "--core", {search, loaded, "LD_LIBRARY_PATH=" + core_path + ":/opt/a"});
  Check(report["reexecuted"] == "0" && report["active"] == "1", "a supplied core must not re-execute");

  // Both runtimes: VA leads, the core and its SDK follow, then the caller's.
  const auto va = VaRuntime(cache / "gstva-test-r1");
  report = Run(executable, "--core", {search, loaded, "LD_LIBRARY_PATH=/opt/a"});
  Check(report["reexecuted"] == "1", "both runtimes must be applied in one re-execution");
  Check(report["library"] == (va / "lib").string() + ":" + core_path + ":/opt/a", "the combined library path is wrong");
  Check(report["plugins"] == (va / "plugins").string(), "the VA plugin path is missing");
  // One launcher used, the other not: complete it without disturbing the first.
  report = Run(executable, "--core", {search, loaded, "LD_LIBRARY_PATH=" + core_path});
  Check(
      report["reexecuted"] == "1" && report["library"] == (va / "lib").string() + ":" + core_path,
      "a supplied core must be kept while the VA runtime is added");

  // A program that does not load MIGraphX never gets a core.
  report = Run(executable, "--core", {search});
  Check(report["library"] == (va / "lib").string(), "a program without MIGraphX was given a core");

  // An explicit core for another SDK stops startup and names the variable.
  fs::create_directories(root / "other/lib/migraphx/lib");
  std::ofstream(root / "other/lib/migraphx/lib" / name) << "core";
  report =
      Run(executable,
          "--core",
          {search,
           "TEST_MIGRAPHX_CORE=" + (root / "other/lib/migraphx/lib" / name).string(),
           "HSTREAM_AMD_MIGRAPHX_RUNTIME=" + core.string()});
  Check(report["ok"] == "0" && report["reexecuted"] == "0", "a core for another SDK must fail");
  Check(report["error"].find("HSTREAM_AMD_MIGRAPHX_RUNTIME") != std::string::npos, "the failure must name it");
  Check(report["library"].empty(), "a failed selection must not change the process");
}
} // namespace

int main(int argc, char** argv) {
  if (argc == 3 && (std::strcmp(argv[1], "--process") == 0 || std::strcmp(argv[1], "--core") == 0))
    return Child(argv);
  char directory[] = "/tmp/hstream-amd-runtime-exec-XXXXXX";
  if (!::mkdtemp(directory)) {
    std::cerr << "Cannot create a temporary directory\n";
    return 1;
  }
  const fs::path root(directory);
  int result = 0;
  try {
    std::error_code error;
    const auto executable = fs::read_symlink("/proc/self/exe", error).string();
    Check(!error, "cannot resolve the test executable");
    TestVa(executable, root);
    TestMigraphx(executable, root);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    result = 1;
  }
  std::error_code ignored;
  fs::remove_all(root, ignored);
  return result;
}
