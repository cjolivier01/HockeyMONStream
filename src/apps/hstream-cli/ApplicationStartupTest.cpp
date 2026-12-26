// NVIDIA's side of the application's start-up (DeepStreamApplicationStartup.cpp), without a GPU and without
// GStreamer: what it exports to the process it executes again, what it stages, when it ends the launch, and
// its three answers.
//
// The test copies itself into a made-up Bazel output tree and starts the copy as a launch, so that the
// start-up finds the tree it is given and nothing of the build that made the test.
#include "ApplicationStartup.h"

#include <glib.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int failures = 0;

bool expect(bool condition, const std::string& message) {
  if (!condition) {
    ++failures;
    std::cerr << "FAILED: " << message << '\n';
  }
  return condition;
}

template <typename A, typename B>
bool expect_equal(const A& actual, const B& wanted, const std::string& message) {
  if (actual == wanted)
    return true;
  ++failures;
  std::cerr << "FAILED: " << message << "\n  got    " << actual << "\n  wanted " << wanted << '\n';
  return false;
}

#if defined(__aarch64__)
const char* const kArchitecture = "aarch64";
const char* const kSolib = "_solib_aarch64";
#else
const char* const kArchitecture = "x86_64";
const char* const kSolib = "_solib_k8";
#endif
const char* const kDeepStream = "/opt/nvidia/deepstream/deepstream";

void touch(const fs::path& path) {
  fs::create_directories(path.parent_path());
  std::ofstream(path) << "";
}

std::string read(const fs::path& path) {
  std::ifstream file(path);
  std::stringstream text;
  text << file.rdbuf();
  return text.str();
}

std::vector<std::string> split(const std::string& text, char separator) {
  std::vector<std::string> parts;
  std::stringstream stream(text);
  for (std::string part; std::getline(stream, part, separator);)
    parts.push_back(part);
  return parts;
}

std::string join(const std::vector<std::string>& parts) {
  std::string text;
  for (const std::string& part : parts)
    text += (text.empty() ? "" : ":") + part;
  return text;
}

std::string host_key() {
  gchar* digest = g_compute_checksum_for_string(G_CHECKSUM_SHA256, g_get_host_name(), -1);
  const std::string key(digest, 16);
  g_free(digest);
  return key;
}

// A Bazel output tree with a source root, as select_runtime_paths knows one, and this program in it.
struct Tree {
  fs::path root, bin, application, home, recorder, record;

  static const std::vector<std::string>& Artifacts() {
    static const std::vector<std::string> artifacts = {
        "src/gst-plugins/gst-dsxvideoconvert/libgstdsxvideoconvert.so",
        "src/gst-plugins/gst-fieldmask/libnvdsgst_dsfieldmask.so",
        "src/gst-plugins/gst-player-analytics/libgsthmplayeranalytics.so",
        "src/gst-plugins/gst-playtracker/libgstplaytracker.so",
        "src/gst-plugins/gst-videoprep/libnvdsgst_videoprep.so",
        "src/libs/nvdsinfer_custom_impl_Yolo/libnvdsinfer_custom_impl_Yolo.so",
    };
    return artifacts;
  }

  explicit Tree(const fs::path& directory) {
    root = directory / "workspace";
    bin = root / "bazel-out/k8-opt/bin";
    application = bin / "src/apps/hstream-cli/hstream-cli";
    home = directory / "home";
    recorder = directory / "recorder.sh";
    record = directory / "record";
    touch(root / "MODULE.bazel");
    fs::create_directories(root / "configs");
    fs::create_directories(root / "lib/gst-plugins");
    fs::create_directories(root / "pretrained/native-calibration");
    fs::create_directories(home);
    fs::create_directories(application.parent_path());
    fs::copy_file(fs::read_symlink("/proc/self/exe"), application);
    for (const std::string& artifact : Artifacts())
      touch(bin / artifact);
    // What the staging has to leave out: a test's helper, a support library that is no plugin, runfiles.
    touch(bin / "src/gst-plugins/testutils/libgstleftout.so");
    touch(bin / "src/gst-plugins/gst-videoprep/libsupport.so");
    touch(bin / "src/gst-plugins/gst-videoprep/tool.runfiles/libgstinrunfiles.so");
    const fs::path onnx = bin / kSolib / "_U_Aonnxruntime";
    for (const char* library :
         {"libonnxruntime.so.1", "libonnxruntime_providers_shared.so", "libonnxruntime_providers_cuda.so"})
      touch(onnx / library);
    // What the start-up executes again stands in for the application: it writes down what it was given.
    std::ofstream(recorder) << "#!/bin/sh\n{ printf 'argument=%s\\n' \"$@\"; env; } > '" << record.string() << "'\n";
    fs::permissions(recorder, fs::perms::owner_all);
  }
};

struct Launch {
  int status = -1;
  pid_t pid = 0;
  std::string output;
};

// Starts the tree's application with `arguments` (the first is argv[0]) and `environment` and nothing else,
// and waits for it. `own_pid` names the launch's own process in HSTREAM_RUNTIME_ENV_PID.
Launch launch(
    const Tree& tree,
    const std::vector<std::string>& arguments,
    std::map<std::string, std::string> environment,
    bool own_pid = false) {
  const fs::path output = tree.root.parent_path() / "output";
  environment.emplace("HOME", tree.home.string());
  environment.emplace("PATH", "/usr/bin:/bin");
  Launch result;
  result.pid = fork();
  if (result.pid == 0) {
    if (!std::freopen(output.c_str(), "w", stdout) || dup2(fileno(stdout), fileno(stderr)) < 0)
      _exit(125);
    clearenv();
    for (const auto& [name, value] : environment)
      setenv(name.c_str(), value.c_str(), 1);
    if (own_pid)
      setenv("HSTREAM_RUNTIME_ENV_PID", std::to_string(getpid()).c_str(), 1);
    std::vector<char*> argv;
    for (const std::string& argument : arguments)
      argv.push_back(const_cast<char*>(argument.c_str()));
    argv.push_back(nullptr);
    execv(tree.application.c_str(), argv.data());
    _exit(126);
  }
  int status = 0;
  waitpid(result.pid, &status, 0);
  result.status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
  result.output = read(output);
  return result;
}

std::map<std::string, std::string> recorded(const Tree& tree, std::vector<std::string>* arguments) {
  std::map<std::string, std::string> environment;
  for (const std::string& line : split(read(tree.record), '\n')) {
    const auto equals = line.find('=');
    if (equals == std::string::npos)
      continue;
    if (line.compare(0, equals, "argument") == 0)
      arguments->push_back(line.substr(equals + 1));
    else
      environment[line.substr(0, equals)] = line.substr(equals + 1);
  }
  return environment;
}

std::set<std::string> names(const fs::path& directory) {
  std::set<std::string> found;
  std::error_code error;
  for (const fs::directory_entry& entry : fs::directory_iterator(directory, error))
    found.insert(entry.path().filename().string());
  return found;
}

// The launch that the tests start: the start-up as main calls it, and what it left for the application.
int application(int argc, char* argv[]) {
  if (const auto finished = hm::application::StartUp(argc, argv))
    return *finished;
  std::cout << "start-up: goes on\n";
  for (const char* name : {"HSTREAM_RUNTIME_ENV_READY", "HSTREAM_RUNTIME_ENV_PID", "HSTREAM_RUNTIME_CACHE_DIR"}) {
    const char* value = std::getenv(name);
    std::cout << name << '=' << (value ? value : "(unset)") << '\n';
  }
  return 0;
}

void test_prepared_and_executed_again(const fs::path& scratch) {
  const Tree tree(scratch / "again");
  const bool deepstream = fs::is_directory(std::string(kDeepStream) + "/lib");
  const Launch started = launch(
      tree,
      {tree.recorder.string(), "--start-up", "one", "two words"},
      {{"GST_PLUGIN_PATH", "/inherited/plugins"}, {"LD_LIBRARY_PATH", "/inherited/libraries"}});
  expect_equal(started.status, 0, "The process the start-up executes again ends the launch");
  expect_equal(started.output, "", "A start-up that prepares and executes again prints nothing");
  std::vector<std::string> arguments;
  const auto environment = recorded(tree, &arguments);
  expect_equal(
      join(arguments), "--start-up:one:two words", "The process executed again gets the launch's own arguments");

  const std::string cache = (tree.home / ".hstream").string();
  const std::string launch_key = "launch-" + host_key() + "-" + std::to_string(started.pid);
  const std::string plugins = cache + "/gst-plugin-path/" + kArchitecture + "/k8-opt/" + launch_key;
  const std::string libraries = cache + "/runtime-lib-path/" + kArchitecture + "/k8-opt/" + launch_key;
  const auto value = [&environment](const char* name) {
    const auto found = environment.find(name);
    return found == environment.end() ? std::string("(unset)") : found->second;
  };
  expect_equal(value("USE_NEW_NVSTREAMMUX"), "yes", "The replacement mux is selected");
  expect_equal(value("HSTREAM_RUNTIME_CACHE_DIR"), cache, "The runtime cache is exported");
  expect_equal(value("HSTREAM_RUNTIME_ENV_READY"), "1", "The prepared environment is marked");
  expect_equal(value("HSTREAM_RUNTIME_ENV_PID"), std::to_string(started.pid), "The mark names the process");
  expect_equal(
      value("HM_PACKAGED_NATIVE_MODEL_DIR"),
      (tree.root / "pretrained/native-calibration").string(),
      "The installation's calibration models are named");
  expect_equal(
      value("GST_REGISTRY"),
      cache + "/gstreamer-1.0/registry.hstream.native-onnx-v1." + kArchitecture + "." + host_key() + ".k8-opt.bin",
      "The registry is the launch's own, named for the host and the output configuration");
  expect_equal(value("HSTREAM_NVINFER_CUSTOM_LIBRARY_DIR"), libraries, "The staged parser library is named");

  // The order is the order of the steps: the installation's directory, DeepStream's, then what was staged.
  std::vector<std::string> plugin_path = {plugins};
  if (deepstream)
    plugin_path.push_back(std::string(kDeepStream) + "/lib/gst-plugins");
  plugin_path.push_back((tree.root / "lib/gst-plugins").string());
  plugin_path.push_back("/inherited/plugins");
  expect_equal(value("GST_PLUGIN_PATH"), join(plugin_path), "The plugin path");

  // The loader's path: the staged libraries, each plugin's own directory in the order the tree was
  // walked, DeepStream's two directories, the installation's two, and what the launch inherited.
  const std::vector<std::string> library_path = split(value("LD_LIBRARY_PATH"), ':');
  std::set<std::string> plugin_directories;
  for (const char* plugin : {"gst-dsxvideoconvert", "gst-fieldmask", "gst-player-analytics", "gst-playtracker"})
    plugin_directories.insert((tree.bin / "src/gst-plugins" / plugin).string());
  plugin_directories.insert((tree.bin / "src/gst-plugins/gst-videoprep").string());
  std::vector<std::string> tail;
  if (deepstream) {
    tail.push_back(std::string(kDeepStream) + "/lib/gst-plugins");
    tail.push_back(std::string(kDeepStream) + "/lib");
  }
  tail.push_back((tree.root / "lib/gst-plugins").string());
  tail.push_back((tree.root / "lib").string());
  tail.push_back("/inherited/libraries");
  if (expect_equal(
          library_path.size(), 1 + plugin_directories.size() + tail.size(), "The loader's path has every directory")) {
    expect_equal(library_path.front(), libraries, "The staged libraries come first on the loader's path");
    expect(
        std::set<std::string>(library_path.begin() + 1, library_path.begin() + 6) == plugin_directories,
        "The plugins' own directories follow the staged libraries");
    expect_equal(
        join(std::vector<std::string>(library_path.begin() + 6, library_path.end())),
        join(tail),
        "The loader's path ends with DeepStream's, the installation's and the inherited directories");
  }

  expect(
      names(plugins) ==
          std::set<std::string>{
              "libgstdsxvideoconvert.so",
              "libnvdsgst_dsfieldmask.so",
              "libgsthmplayeranalytics.so",
              "libgstplaytracker.so",
              "libnvdsgst_videoprep.so"},
      "Every plugin of the tree is staged, and no test helper, support library or runfile");
  expect(
      names(libraries) ==
          std::set<std::string>{
              "libonnxruntime.so.1",
              "libonnxruntime_providers_shared.so",
              "libonnxruntime_providers_cuda.so",
              "libnvdsinfer_custom_impl_Yolo.so"},
      "ONNX Runtime, its two providers and the parser library are staged");
  std::error_code error;
  expect_equal(
      fs::read_symlink(fs::path(libraries) / "libnvdsinfer_custom_impl_Yolo.so", error).string(),
      fs::canonical(tree.bin / Tree::Artifacts().back()).string(),
      "A staged library is a link to the tree's own file");
}

void test_ends_the_launch_without_an_artifact(const fs::path& scratch) {
  for (size_t missing = 0; missing < Tree::Artifacts().size(); ++missing) {
    const Tree tree(scratch / ("missing-" + std::to_string(missing)));
    const fs::path artifact = tree.bin / Tree::Artifacts()[missing];
    fs::remove(artifact);
    const Launch started = launch(tree, {tree.recorder.string(), "--start-up"}, {});
    expect_equal(started.status, 78, "A Bazel tree without " + Tree::Artifacts()[missing] + " ends the launch");
    // An absl status prints a path as the stream does: in quotes.
    expect_equal(
        started.output,
        "hstream-cli runtime setup failed: NOT_FOUND: Matching Bazel runtime artifact is missing: \"" +
            artifact.string() + "\"\n",
        "The launch says which artifact is missing, and its application is not reached");
    expect(!fs::exists(tree.record), "A launch that ended in the start-up executes nothing");
    expect(!fs::exists(tree.home / ".hstream"), "A launch refused for an artifact has chosen no runtime cache");
  }
}

void test_prepares_once(const fs::path& scratch) {
  {
    // The process that prepared the environment is the one that runs again: it prepares nothing.
    const Tree tree(scratch / "own");
    const Launch started =
        launch(tree, {tree.recorder.string(), "--start-up"}, {{"HSTREAM_RUNTIME_ENV_READY", "1"}}, /*own_pid=*/true);
    expect_equal(started.status, 0, "A prepared process goes on");
    expect_equal(
        started.output,
        "start-up: goes on\nHSTREAM_RUNTIME_ENV_READY=1\nHSTREAM_RUNTIME_ENV_PID=" + std::to_string(started.pid) +
            "\nHSTREAM_RUNTIME_CACHE_DIR=(unset)\n",
        "A process that finds its own number prepares nothing");
    expect(!fs::exists(tree.record), "A prepared process is not executed again");
    expect(!fs::exists(tree.home / ".hstream"), "A prepared process chooses no runtime cache");
  }
  {
    // Another process's mark: this one prepares its own environment, and is not executed again.
    const Tree tree(scratch / "inherited");
    const fs::path cache = scratch / "inherited/named-cache";
    const Launch started = launch(
        tree,
        {tree.recorder.string(), "--start-up"},
        {{"HSTREAM_RUNTIME_ENV_READY", "1"},
         {"HSTREAM_RUNTIME_ENV_PID", "1"},
         {"HSTREAM_RUNTIME_CACHE_DIR", cache.string()}});
    expect_equal(started.status, 0, "A process with an inherited mark goes on");
    expect_equal(
        started.output,
        "start-up: goes on\nHSTREAM_RUNTIME_ENV_READY=1\nHSTREAM_RUNTIME_ENV_PID=1\nHSTREAM_RUNTIME_CACHE_DIR=" +
            cache.string() + "/\n",
        "A process with another's mark prepares, and exports the cache it was given, as a directory");
    expect(!fs::exists(tree.record), "A process that finds the mark is not executed again");
    expect(fs::is_directory(cache / "gstreamer-1.0"), "The named runtime cache holds the registry's directory");
    expect(!fs::exists(tree.home / ".hstream"), "A named runtime cache is used in place of the home's");
  }
  {
    // A command that cannot be executed again: the launch says so and goes on in the process it has.
    const Tree tree(scratch / "unexecutable");
    const Launch started = launch(tree, {(scratch / "unexecutable/no-such-command").string(), "--start-up"}, {});
    expect_equal(started.status, 0, "A launch that cannot execute itself again goes on");
    expect_equal(
        started.output,
        "hstream-cli re-exec failed: No such file or directory\nstart-up: goes on\nHSTREAM_RUNTIME_ENV_READY=1\n"
        "HSTREAM_RUNTIME_ENV_PID=" +
            std::to_string(started.pid) + "\nHSTREAM_RUNTIME_CACHE_DIR=" + (tree.home / ".hstream").string() + "\n",
        "The failed execution is reported and the environment stays marked");
  }
}

// One option table with the backend's --time-limit, and what it read from a command line.
struct TimeLimit {
  bool parsed = false;
  uint64_t nanoseconds = 0;
  std::string error;
};

TimeLimit time_limit(std::vector<std::string> arguments) {
  GOptionEntry entries[] = {hm::application::TimeLimitOption(), {nullptr}};
  GOptionContext* context = g_option_context_new("test");
  g_option_context_add_main_entries(context, entries, nullptr);
  arguments.insert(arguments.begin(), "test");
  std::vector<char*> argv;
  for (std::string& argument : arguments)
    argv.push_back(argument.data());
  argv.push_back(nullptr);
  int argc = static_cast<int>(arguments.size());
  char** data = argv.data();
  GError* error = nullptr;
  TimeLimit result;
  result.parsed = g_option_context_parse(context, &argc, &data, &error);
  if (error) {
    result.error = error->message;
    g_error_free(error);
  }
  result.nanoseconds = hm::application::TimeLimitNanoseconds();
  g_option_context_free(context);
  return result;
}

void test_time_limit() {
  const uint64_t second = 1000000000;
  const GOptionEntry entry = hm::application::TimeLimitOption();
  expect_equal(std::string(entry.long_name), "time-limit", "The option's long name");
  expect_equal(entry.short_name, 't', "The option's short name");
  expect(entry.arg == G_OPTION_ARG_INT, "NVIDIA's time limit is GLib's integer option");
  expect_equal(std::string(entry.description), "Stop after processing this many seconds of video", "The option's help");
  expect_equal(std::string(entry.arg_description), "N", "The option's argument in the help");

  expect_equal(time_limit({}).nanoseconds, uint64_t{0}, "No option is no limit");
  expect_equal(time_limit({"-t", "5"}).nanoseconds, 5 * second, "-t 5");
  expect_equal(time_limit({"--time-limit=5"}).nanoseconds, 5 * second, "--time-limit=5");
  expect_equal(time_limit({"--time-limit", "300"}).nanoseconds, 300 * second, "--time-limit 300");
  expect_equal(time_limit({"-t", "0"}).nanoseconds, uint64_t{0}, "-t 0 is no limit");
  expect_equal(time_limit({"-t", "-1"}).nanoseconds, uint64_t{0}, "A negative limit is no limit");
  expect_equal(time_limit({"-t", "0x10"}).nanoseconds, 16 * second, "GLib reads the integer in any C base");
  expect_equal(time_limit({"-t", "2147483647"}).nanoseconds, 2147483647 * second, "The largest whole seconds");
  expect_equal(time_limit({}).nanoseconds, uint64_t{0}, "A table reads nothing of the table before it");
  for (const char* refused : {"1.5", "00:00:05", "5s", "", "2147483648"}) {
    const TimeLimit limit = time_limit({"-t", refused});
    expect(!limit.parsed, std::string("-t ") + refused + " is refused");
    expect(
        limit.error.find("-t") != std::string::npos && (!*refused || limit.error.find(refused) != std::string::npos),
        std::string("The refusal of -t ") + refused + " names the option and the value: " + limit.error);
    expect_equal(limit.nanoseconds, uint64_t{0}, std::string("A refused -t ") + refused + " leaves no limit");
  }
}

void test_command_byte() {
  int input[2];
  if (!expect(pipe(input) == 0 && dup2(input[0], STDIN_FILENO) == STDIN_FILENO, "Could not make an input"))
    return;
  char byte = 0;
  expect(!hm::application::TakeCommandByte(&byte), "No input is no byte");
  // NVIDIA's application acts on a key when its byte arrives: no end of line is waited for.
  expect(write(input[1], "p", 1) == 1, "write");
  expect(hm::application::TakeCommandByte(&byte) && byte == 'p', "A key is taken at its byte");
  expect(!hm::application::TakeCommandByte(&byte), "One byte was taken");
  expect(write(input[1], "q\n", 2) == 2, "write");
  expect(hm::application::TakeCommandByte(&byte) && byte == 'q', "The key before a line's end");
  expect(hm::application::TakeCommandByte(&byte) && byte == '\n', "The line's end is a byte like any other");
  close(input[1]);
  expect(!hm::application::TakeCommandByte(&byte), "The end of the input is no byte");
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc >= 2 && std::strcmp(argv[1], "--start-up") == 0)
    return application(argc, argv);

  expect_equal(std::string(hm::application::BackendName()), "nvidia", "The backend's name");
  test_time_limit();
  test_command_byte();

  const char* test_directory = std::getenv("TEST_TMPDIR");
  std::string pattern = (fs::path(test_directory ? test_directory : "/tmp") / "application-startup-XXXXXX").string();
  if (!expect(mkdtemp(pattern.data()) != nullptr, "Could not make a scratch directory"))
    return 1;
  const fs::path scratch = fs::canonical(pattern);
  test_prepared_and_executed_again(scratch);
  test_ends_the_launch_without_an_artifact(scratch);
  test_prepares_once(scratch);
  if (failures == 0)
    fs::remove_all(scratch);
  std::cout << (failures ? "FAILED" : "PASSED") << '\n';
  return failures ? 1 : 0;
}
