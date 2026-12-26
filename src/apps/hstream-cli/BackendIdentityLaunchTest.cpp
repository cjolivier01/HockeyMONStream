// What the built application answers about its identity, launched as its callers launch it: the two version
// options, the inference runtime's identity, an engine's path, and what the configurator makes of the
// device's memory. No pipeline starts. Where the host has a CUDA device the answers are that device's, which
// the test asks for itself; without one, and with CUDA told to use none, they are the refusals.
//
// The runtime's identity and an engine's path are answered before the option table is read, each for its
// option alone, and end through the application's diagnostics as every launch does: the launch's session
// keeps the status it ended with.
//
// Every launch has directories of its own for what it writes, a home among them. CUDA keeps a cache of
// compiled kernels under the account's home unless it is told where: this program, which asks CUDA what the
// device is, and the launches are told, under the test's own directory.
//
// argv: the built hstream-cli, and the baseline configuration.
#include "hstream/src/libs/common/GpuMemoryProfile.h"
#include "hstream/src/libs/common/TensorRtGpuIdentity.h"

#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <regex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

int failures = 0;
int launches = 0;
fs::path root;
fs::path cli;

struct Answer {
  int status = -1;
  std::string out;
  std::string err;
};

std::string read_file(const fs::path& path) {
  std::ifstream file(path);
  std::stringstream text;
  text << file.rdbuf();
  return text.str();
}

std::string shown(const std::vector<std::string>& arguments, const Answer& answer);

// The longest one launch may take. All the launches of this test together take a fraction of it, on the Jetson
// too. A launch that has not ended by then is taken for one that hangs: the test stops there, with what the
// launch had printed.
const int kLaunchSeconds = 60;

enum class Wait { kEnded, kLimit, kLost };

// Waits for `child`, `seconds` at most. kEnded with how it ended in `status`; kLimit when it had not ended by
// then, and it is killed and reaped; kLost when the system has no such child to wait for.
Wait wait_for(pid_t child, int seconds, int* status) {
  const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  for (;;) {
    const pid_t waited = waitpid(child, status, WNOHANG);
    if (waited == child)
      return Wait::kEnded;
    if (waited < 0 && errno != EINTR)
      return Wait::kLost;
    if (std::chrono::steady_clock::now() > limit) {
      kill(child, SIGKILL);
      waitpid(child, status, 0);
      return Wait::kLimit;
    }
    usleep(2000);
  }
}

// One launch of the application with private directories for everything it writes. A variable given with no
// value is taken out of the launch's environment.
Answer launch(
    const std::vector<std::pair<const char*, std::optional<std::string>>>& environment,
    const std::vector<std::string>& arguments) {
  const fs::path out = root / ("out-" + std::to_string(launches)), err = root / ("err-" + std::to_string(launches));
  ++launches;
  std::cout.flush();
  std::cerr.flush();
  const pid_t child = fork();
  if (child == 0) {
    for (const char* name : {"HSTREAM_UI_PARENT_PID", "HSTREAM_RUNTIME_ENV_READY", "HSTREAM_RUNTIME_ENV_PID"})
      unsetenv(name);
    setenv("HOME", (root / "home").c_str(), 1);
    setenv("XDG_CONFIG_HOME", (root / "xdg-config").c_str(), 1);
    setenv("XDG_STATE_HOME", (root / "xdg-state").c_str(), 1);
    setenv("XDG_CACHE_HOME", (root / "xdg-cache").c_str(), 1);
    setenv("TMPDIR", (root / "tmp").c_str(), 1);
    setenv("HM_GAME_DIR", (root / "games").c_str(), 1);
    setenv("HM_CONFIG_ROOT", (root / "config-root").c_str(), 1);
    setenv("HSTREAM_TENSORRT_CACHE_DIR", (root / "tensorrt").c_str(), 1);
    setenv("HSTREAM_RUNTIME_CACHE_DIR", (root / "runtime").c_str(), 1);
    setenv("HTTP_PROXY", "http://127.0.0.1:1", 1);
    setenv("HTTPS_PROXY", "http://127.0.0.1:1", 1);
    for (const auto& [name, value] : environment) {
      if (value)
        setenv(name, value->c_str(), 1);
      else
        unsetenv(name);
    }
    if (!std::freopen(out.c_str(), "w", stdout) || !std::freopen(err.c_str(), "w", stderr) ||
        !std::freopen("/dev/null", "r", stdin))
      _exit(125);
    std::vector<char*> argv = {const_cast<char*>(cli.c_str())};
    for (const std::string& argument : arguments)
      argv.push_back(const_cast<char*>(argument.c_str()));
    argv.push_back(nullptr);
    execv(cli.c_str(), argv.data());
    _exit(127);
  }
  int status = 0;
  Answer answer;
  const Wait waited = child > 0 ? wait_for(child, kLaunchSeconds, &status) : Wait::kLost;
  if (waited == Wait::kEnded && WIFEXITED(status) && WEXITSTATUS(status) < 125)
    answer.status = WEXITSTATUS(status);
  answer.out = read_file(out);
  answer.err = read_file(err);
  if (waited == Wait::kLimit) {
    // Every launch after this one would wait as long: the test ends here.
    std::cerr << "FAILED: a launch ends within " << kLaunchSeconds << " s\n" << shown(arguments, answer) << '\n';
    std::cout << "FAILED: " << launches << " launches, the last of which did not end\n";
    std::exit(1);
  }
  return answer;
}

std::string shown(const std::vector<std::string>& arguments, const Answer& answer) {
  std::string text = "hstream-cli";
  for (const std::string& argument : arguments)
    text += " " + argument;
  return text + "\n--- status " + std::to_string(answer.status) + "\n--- standard output\n" + answer.out +
      "--- standard error\n" + answer.err + "---";
}

int lines_like(const std::string& text, const std::string& pattern) {
  const std::regex expression(pattern);
  int count = 0;
  std::stringstream stream(text);
  for (std::string line; std::getline(stream, line);)
    count += std::regex_match(line, expression) ? 1 : 0;
  return count;
}

bool holds(const std::string& text, const std::string& part) {
  return text.find(part) != std::string::npos;
}

// A launch and what is expected of it; a failure prints the whole answer once.
struct Case {
  std::vector<std::string> arguments;
  Answer answer;
  bool printed = false;
  void expect(bool condition, const std::string& message) {
    if (condition)
      return;
    ++failures;
    std::cerr << "FAILED: " << message << '\n';
    if (!printed)
      std::cerr << shown(arguments, answer) << '\n';
    printed = true;
  }
};

Case run(
    const std::vector<std::pair<const char*, std::optional<std::string>>>& environment,
    std::vector<std::string> arguments) {
  Case result;
  result.answer = launch(environment, arguments);
  result.arguments = std::move(arguments);
  return result;
}

// The statuses a launch's session keeps of how the launch ended: one line of its breadcrumbs for each time
// the application's diagnostics were told that the process ends. The launch names the session's directory on
// standard error.
std::vector<std::string> ended_with(const Answer& answer) {
  std::vector<std::string> statuses;
  std::smatch match;
  if (!std::regex_search(answer.err, match, std::regex("(^|\n)HStream diagnostics: ([^\n]+)\n")))
    return statuses;
  std::stringstream breadcrumbs(read_file(fs::path(match[2].str()) / "breadcrumbs.log"));
  const std::regex exit_line("[0-9]+ tid=[0-9]+ process-exit (.*)");
  for (std::string line; std::getline(breadcrumbs, line);)
    if (std::regex_match(line, match, exit_line))
      statuses.push_back(match[1].str());
  return statuses;
}

// A launch that ends through the application's diagnostics. They hand the line to a thread that writes it and
// wait a tenth of a second for it, so on a loaded host a launch can end with the line not on disk: such a
// launch is made again, twice at most. A launch that does not end through them never leaves the line.
Case run_to_its_end(
    const std::vector<std::pair<const char*, std::optional<std::string>>>& environment,
    const std::vector<std::string>& arguments,
    const std::string& what) {
  Case result = run(environment, arguments);
  for (int again = 0; again < 2 && ended_with(result.answer).empty(); ++again) {
    std::cout << what << ": the session does not hold how the launch ended; launched again\n";
    result = run(environment, arguments);
  }
  const std::vector<std::string> statuses = ended_with(result.answer);
  result.expect(
      statuses.size() == 1 && statuses[0] == std::to_string(result.answer.status),
      what + ": the launch's session holds, once, the status the launch ended with, and holds " +
          std::to_string(statuses.size()) + " such lines" + (statuses.empty() ? "" : ", the first " + statuses[0]));
  return result;
}

const char* const kApplicationLine = "deepstream-app version [0-9]+\\.[0-9]+\\.[0-9]+";
const char* const kSdkLine = "DeepStreamSDK [0-9]+\\.[0-9]+\\.[0-9]+";
const char* const kNoDevices = "";

void expect_version(Case& launch, bool dependencies, const std::string& what) {
  launch.expect(launch.answer.status == 0, what + " ends with status 0");
  launch.expect(lines_like(launch.answer.out, kApplicationLine) == 1, what + " prints the application's version once");
  launch.expect(lines_like(launch.answer.out, kSdkLine) == 1, what + " prints the SDK's version once");
  launch.expect(
      holds(launch.answer.out, "TensorRT Version: ") == dependencies &&
          holds(launch.answer.out, "CUDA Runtime Version") == dependencies,
      what + (dependencies ? " prints the versions of what the SDK runs on" : " prints no other version"));
}

void test_versions() {
  for (const char* option : {"--version", "-v"}) {
    Case launch = run({}, {option});
    expect_version(launch, false, option);
  }
  Case all = run({}, {"--version-all"});
  expect_version(all, true, "--version-all");
  Case both = run({}, {"--version", "--version-all"});
  expect_version(both, false, "--version with --version-all");
  Case reversed = run({}, {"--version-all", "--version"});
  expect_version(reversed, false, "--version-all with --version");
}

void expect_runtime_refused(Case& launch, const std::string& what) {
  launch.expect(launch.answer.status == 1, what + ": the runtime's identity is refused with status 1");
  launch.expect(
      holds(launch.answer.err, "Cannot inspect DeepStream TensorRT runtime and GPU 0\n"), what + ": in these words");
  launch.expect(!holds(launch.answer.out, "HSTREAM_TENSORRT_RUNTIME"), what + ": and no record is printed");
}

void expect_engine_refused(Case& launch, const std::string& what) {
  launch.expect(launch.answer.status == 9, what + ": an engine's path is refused with status 9");
  launch.expect(holds(launch.answer.err, "Cannot identify CUDA GPU 0: "), what + ": and the refusal names device 0");
  launch.expect(!holds(launch.answer.out, ".engine"), what + ": and no path is printed");
}

void test_runtime_and_engine(const absl::StatusOr<std::string>& device) {
  const std::string path = "/models/detector_{gpu}_fp16.engine";
  Case runtime_none = run_to_its_end(
      {{"CUDA_VISIBLE_DEVICES", kNoDevices}}, {"--tensorrt-runtime-info"}, "the runtime's identity refused");
  expect_runtime_refused(runtime_none, "with CUDA told to use no device");
  Case engine_none = run_to_its_end(
      {{"CUDA_VISIBLE_DEVICES", kNoDevices}}, {"--resolve-engine-path", path}, "an engine's path refused");
  expect_engine_refused(engine_none, "with CUDA told to use no device");

  Case runtime = run_to_its_end({}, {"--tensorrt-runtime-info"}, "the runtime's identity");
  Case engine = run_to_its_end({}, {"--resolve-engine-path", path}, "an engine's path");
  if (!device.ok()) {
    expect_runtime_refused(runtime, "on a host without a CUDA device");
    expect_engine_refused(engine, "on a host without a CUDA device");
    return;
  }
  runtime.expect(runtime.answer.status == 0, "the runtime's identity ends with status 0");
  runtime.expect(
      lines_like(
          runtime.answer.out, "HSTREAM_TENSORRT_RUNTIME version=[0-9]+ gpu_uuid=[0-9a-f]{32} gpu_name=" + *device) == 1,
      "the record names device 0, " + *device);
  runtime.expect(holds(runtime.answer.err, "DeepStream TensorRT library: /"), "the library's file is named");
  engine.expect(engine.answer.status == 0, "an engine's path ends with status 0");
  engine.expect(
      lines_like(engine.answer.out, "/models/detector_" + *device + "_fp16\\.engine") == 1,
      "the path carries device 0's name, " + *device);
  Case plain = run({}, {"--resolve-engine-path", "/models/detector.engine"});
  plain.expect(
      plain.answer.status == 0 && lines_like(plain.answer.out, "/models/detector\\.engine") == 1,
      "a path without {gpu} is answered as it was given");
}

// Each of the two is its option and nothing after it. With one argument more the command line is the option
// table's, which knows neither option, and nothing is answered.
void test_one_argument_more() {
  const char* const refusal = "the option table refuses the command line with status 13";
  Case runtime = run({}, {"--tensorrt-runtime-info", "more"});
  runtime.expect(runtime.answer.status == 13, std::string("the runtime's identity with an argument more: ") + refusal);
  runtime.expect(
      holds(runtime.answer.err, "Unknown option --tensorrt-runtime-info\n"), "which names the option it does not know");
  runtime.expect(
      !holds(runtime.answer.out, "HSTREAM_TENSORRT_RUNTIME") &&
          !holds(runtime.answer.err, "Cannot inspect DeepStream TensorRT runtime"),
      "and the runtime's identity is neither printed nor refused");
  Case engine = run({}, {"--resolve-engine-path", "/models/detector_{gpu}_fp16.engine", "more"});
  engine.expect(engine.answer.status == 13, std::string("an engine's path with an argument more: ") + refusal);
  engine.expect(
      holds(engine.answer.err, "Unknown option --resolve-engine-path\n"), "which names the option it does not know");
  engine.expect(
      !holds(engine.answer.out, "/models/detector_") && !holds(engine.answer.err, "Cannot identify CUDA GPU"),
      "and no path is printed or refused");
}

// A launch that configures and then ends for want of its calibration model: the configurator has asked for
// the device's memory by then.
Case configured(
    const std::vector<std::pair<const char*, std::optional<std::string>>>& environment,
    const std::vector<std::string>& more) {
  std::vector<std::string> arguments = {
      "-g",
      "identity",
      "-c",
      (root / "application.yaml").string(),
      "--enable-sources=URI-MULTIPLE",
      "--enable-sinks=FAKE"};
  arguments.insert(arguments.end(), more.begin(), more.end());
  return run(environment, std::move(arguments));
}

void test_memory(const absl::StatusOr<uint64_t>& memory) {
  const std::string warning = "Warning: Cannot query GPU ";
  // A device that does not exist, under the automatic profile: the configurator says which device it asked
  // about, and the answer it got names the same one.
  Case absent = configured({}, {"--gpu-id", "7"});
  absent.expect(
      holds(absent.answer.err, warning + "7 memory for the automatic profile: Cannot query GPU 7: ") &&
          holds(absent.answer.err, "; retaining standard buffer sizes\n"),
      "the automatic profile says that device 7's memory cannot be asked for");
  absent.expect(!holds(absent.answer.out, "GPU memory profile: low"), "and keeps the standard profile");
  // The same device under a forced profile: asked, and nothing is said of the failure.
  Case forced = configured({}, {"--gpu-id", "7", "--options=runtime.gpu_memory_profile=low"});
  forced.expect(
      lines_like(forced.answer.out, "GPU memory profile: low \\(GPU 7\\)") == 1,
      "a forced low profile names device 7 and no memory");
  forced.expect(!holds(forced.answer.err, warning), "and does not warn");
  // Device 0, as the host has it or has it not.
  Case low = configured({}, {"--options=runtime.gpu_memory_profile=low"});
  Case automatic = configured({}, {});
  if (!memory.ok()) {
    low.expect(
        lines_like(low.answer.out, "GPU memory profile: low \\(GPU 0\\)") == 1,
        "without a device a forced low profile names device 0 and no memory");
    automatic.expect(
        holds(automatic.answer.err, warning + "0 memory for the automatic profile: Cannot query GPU 0: "),
        "without a device the automatic profile says that device 0's memory cannot be asked for");
    return;
  }
  const std::string megabytes = std::to_string(*memory / (1024ULL * 1024ULL));
  low.expect(
      lines_like(low.answer.out, "GPU memory profile: low \\(GPU 0, " + megabytes + " MiB\\)") == 1,
      "a forced low profile names device 0 and its " + megabytes + " MiB");
  automatic.expect(!holds(automatic.answer.err, warning), "the automatic profile asks device 0 and does not warn");
  automatic.expect(
      (lines_like(automatic.answer.out, "GPU memory profile: low \\(GPU 0, " + megabytes + " MiB\\)") == 1) ==
          hm::inference::UseLowMemoryProfile(*memory),
      "the automatic profile is low exactly when the device has 8 GiB or less");
  // CUDA told to use no device: the question fails as on a host without one.
  Case none = configured({{"CUDA_VISIBLE_DEVICES", kNoDevices}}, {});
  none.expect(
      holds(none.answer.err, warning + "0 memory for the automatic profile: Cannot query GPU 0: "),
      "with CUDA told to use no device the automatic profile says that device 0's memory cannot be asked for");
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc != 3) {
    std::cerr << "expected the built hstream-cli and the baseline configuration\n";
    return 2;
  }
  cli = fs::absolute(argv[1]);
  const char* directory = std::getenv("TEST_TMPDIR");
  root = fs::path(directory && *directory ? directory : "/tmp") / ("identity-launch-" + std::to_string(getpid()));
  for (const char* name :
       {"home",
        "xdg-config",
        "xdg-state",
        "xdg-cache",
        "tmp",
        "tensorrt",
        "runtime",
        "config-root",
        "games/identity/_hockeymon"})
    fs::create_directories(root / name);
  // Before this program's own questions to CUDA, and for every launch.
  setenv("HOME", (root / "home").c_str(), 1);
  setenv("CUDA_CACHE_PATH", (root / "cuda-cache").c_str(), 1);
  fs::copy_file(argv[2], root / "config-root" / "baseline.yaml");
  std::ofstream(root / "application.yaml") << "application: {stage: 0, complete-configuration: 1}\n"
                                           << "hmstitcher: {enable: 1, one-pass-mode: 1}\n";
  std::ofstream(root / "games/identity/_hockeymon/config.yaml")
      << "hstream_ui: {stitching_calibration: {status: complete, invalidation_id: solve, control_points: 750,"
         " frame_count: 3}}\n";

  // What this host's device 0 is, asked as the application asks it.
  const auto device = hm::inference::TensorRtGpuName(0);
  const auto memory = hm::inference::GpuTotalMemoryBytes(0);
  std::cout << "device 0: " << (device.ok() ? *device : std::string(device.status().message())) << '\n';

  test_versions();
  test_runtime_and_engine(device);
  test_one_argument_more();
  test_memory(memory);

  std::error_code ignored;
  fs::remove_all(root, ignored);
  if (failures) {
    std::cerr << failures << " checks failed in " << launches << " launches\n";
    return 1;
  }
  std::cout << "backend identity: " << launches << " launches answered as expected\n";
  return 0;
}
