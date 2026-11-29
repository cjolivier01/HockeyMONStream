// Runs this binary as a child once per scenario. The child calls UseVaRuntime
// and, when that returns, reports the environment it ended up with. A pass that
// re-executes never returns, so each scenario yields exactly one report.
#include "hstream/src/libs/gpu/vaapi/VaRuntime.h"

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
constexpr char kActive[] = "HSTREAM_AMD_VA_RUNTIME_ACTIVE";

void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}

std::string Value(const char* name) {
  const char* value = std::getenv(name);
  return value ? value : "";
}

int Child(char** argv) {
  const bool reexecuted = !Value(kActive).empty();
  std::string note;
  const auto status = hm::gpu::UseVaRuntime(argv, &note);
  std::cout << "ok=" << status.ok() << "\nreexecuted=" << reexecuted << "\nactive=" << Value(kActive)
            << "\nlibrary=" << Value("LD_LIBRARY_PATH") << "\nplugins=" << Value("GST_PLUGIN_PATH_1_0")
            << "\nargument=" << argv[2] << "\nnote=" << note << "\nerror=" << status.message() << "\n";
  return 0;
}

using Report = std::map<std::string, std::string>;

// Replaces the environment entirely: nothing inherited can select a runtime.
Report Run(const std::string& executable, const std::vector<std::string>& environment) {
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
    char mode[] = "--child";
    char argument[] = "kept argument";
    char* arguments[] = {name, mode, argument, nullptr};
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

fs::path Runtime(const fs::path& prefix) {
  guint major = 0, minor = 0, micro = 0, nano = 0;
  gst_version(&major, &minor, &micro, &nano);
  fs::create_directories(prefix / "lib");
  fs::create_directories(prefix / "plugins");
  // Placeholders. The child links neither, and never initializes GStreamer.
  std::ofstream(prefix / "lib/libgstva-1.0.so.0") << "library";
  std::ofstream(prefix / "plugins/libgstva.so") << "plugin";
  std::ofstream(prefix / "build-info.txt") << "GStreamer core: " << major << "." << minor << "." << micro << "\n";
  return prefix;
}
} // namespace

int main(int argc, char** argv) {
  if (argc == 3 && std::strcmp(argv[1], "--child") == 0)
    return Child(argv);
  char directory[] = "/tmp/hstream-va-runtime-exec-XXXXXX";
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
    const auto runtime = Runtime(root / "runtime");
    const auto library = (runtime / "lib").string(), plugins = (runtime / "plugins").string();
    const auto select = "HSTREAM_AMD_VA_RUNTIME=" + runtime.string();

    auto report = Run(executable, {select});
    Check(report["ok"] == "1" && report["reexecuted"] == "1", "a selected runtime must re-execute once");
    Check(report["active"] == runtime.string(), "the active runtime was not recorded");
    Check(report["library"] == library && report["plugins"] == plugins, "the runtime is not first on both paths");

    // Existing entries follow the runtime. The legacy plugin variable is
    // inherited because GStreamer ignores it once the versioned one is set.
    report = Run(executable, {select, "LD_LIBRARY_PATH=/opt/a:/opt/b", "GST_PLUGIN_PATH=/legacy/plugins"});
    Check(report["reexecuted"] == "1", "existing search paths must not prevent selection");
    Check(report["library"] == library + ":/opt/a:/opt/b", "existing library paths were lost or reordered");
    Check(report["plugins"] == plugins + ":/legacy/plugins", "the legacy plugin path was not inherited");
    report = Run(executable, {select, "GST_PLUGIN_PATH_1_0=/versioned", "GST_PLUGIN_PATH=/legacy/plugins"});
    Check(report["plugins"] == plugins + ":/versioned", "the versioned plugin path must win over the legacy one");

    // Launched through the runtime's own `run` script: nothing to change.
    report =
        Run(executable, {select, "LD_LIBRARY_PATH=/opt/a:" + library, "GST_PLUGIN_PATH_1_0=" + plugins + ":/other"});
    Check(report["ok"] == "1" && report["reexecuted"] == "0", "a supplied runtime must not re-execute");
    Check(report["active"] == runtime.string(), "a supplied runtime must still be recorded as active");
    Check(report["library"] == "/opt/a:" + library, "a supplied runtime's paths must be left as given");
    // Only one of the two paths supplied is not the runtime's launcher.
    report = Run(executable, {select, "LD_LIBRARY_PATH=" + library});
    Check(report["reexecuted"] == "1" && report["plugins"] == plugins, "a half-supplied runtime must be completed");

    // An unusable explicit runtime stops startup and names the variable.
    report = Run(executable, {"HSTREAM_AMD_VA_RUNTIME=" + (root / "missing").string()});
    Check(report["ok"] == "0" && report["reexecuted"] == "0", "an unusable explicit runtime must fail");
    Check(report["error"].find("HSTREAM_AMD_VA_RUNTIME") != std::string::npos, "the failure must name the variable");
    Check(report["active"].empty() && report["library"].empty(), "a failed selection must not change the process");

    // Nothing installed: the installed plugin is used and the caller is told why.
    const auto empty = root / "empty";
    fs::create_directories(empty / "hstream");
    report = Run(executable, {"XDG_CACHE_HOME=" + empty.string()});
    Check(report["ok"] == "1" && report["reexecuted"] == "0" && report["active"].empty(), "no runtime, no change");
    Check(report["note"].find("none is installed") != std::string::npos, "the caller must learn why");
    report = Run(executable, {});
    Check(report["ok"] == "1" && report["reexecuted"] == "0" && !report["note"].empty(), "no cache location");

    // The per-user cache, as `make private-amd-gstreamer` lays it out.
    const auto release = OsVersion();
    Check(!release.empty(), "this host's os-release has no VERSION_ID");
    const auto cached = Runtime(root / "home/.cache/hstream" / ("gstva-" + release + "-r3"));
    report = Run(executable, {"HOME=" + (root / "home").string()});
    Check(report["reexecuted"] == "1" && report["active"] == cached.string(), "the cached runtime was not selected");
    const auto xdg = Runtime(root / "xdg/hstream" / ("gstva-" + release + "-r1"));
    report = Run(executable, {"HOME=" + (root / "home").string(), "XDG_CACHE_HOME=" + (root / "xdg").string()});
    Check(report["active"] == xdg.string(), "XDG_CACHE_HOME must win over HOME");
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    result = 1;
  }
  std::error_code ignored;
  fs::remove_all(root, ignored);
  return result;
}
