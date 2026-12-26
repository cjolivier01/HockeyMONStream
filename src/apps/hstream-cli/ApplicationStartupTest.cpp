// NVIDIA's side of the application's start-up (DeepStreamApplicationStartup.cpp), without a GPU and without
// GStreamer: what it exports to the process it executes again, what it stages, when it ends the launch, and
// its three answers.
//
// The test copies itself into a made-up tree and starts the copy as a launch, so that the start-up finds the
// tree it is given and nothing of the build that made the test. The trees are the three a launch can start
// from: a Bazel output tree with its source root, an installation, and a program that is in neither.
#include "ApplicationStartup.h"

#include <glib.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int failures = 0;
int launches = 0;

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
// Set for the copy of this program that a test starts: it is the launch, not the tests.
const char* const kLaunch = "APPLICATION_STARTUP_TEST_LAUNCH";
// Set for a launch whose copy hands the start-up other arguments than it was started with: "nothing" (no
// arguments at all), "count" (a count of one and no name) or "name" (its own name and a count of none).
const char* const kGiven = "APPLICATION_STARTUP_TEST_GIVEN";
const char* const kParser = "libnvdsinfer_custom_impl_Yolo.so";
// A launch takes some hundredths of a second. One that has not ended by then does not end.
const int kLaunchSeconds = 30;
const char* const kRefused = "hstream-cli runtime setup failed: ";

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
  for (size_t index = 0; index < parts.size(); ++index)
    text += (index ? ":" : "") + parts[index];
  return text;
}

std::string host_key() {
  gchar* digest = g_compute_checksum_for_string(G_CHECKSUM_SHA256, g_get_host_name(), -1);
  const std::string key(digest, 16);
  g_free(digest);
  return key;
}

std::string launch_key(pid_t pid) {
  return "launch-" + host_key() + "-" + std::to_string(pid);
}

bool deepstream_installed() {
  return fs::is_directory(std::string(kDeepStream) + "/lib");
}

// DeepStream's two directories where the host has them, as the loader's path has them: plugins first.
std::vector<std::string> deepstream_directories() {
  if (!deepstream_installed())
    return {};
  return {std::string(kDeepStream) + "/lib/gst-plugins", std::string(kDeepStream) + "/lib"};
}

// A tree with this program in it, as select_runtime_paths knows the three: a Bazel output tree with a source
// root, an installation (ROOT/bin and ROOT/configs), and a program in neither, whose root is the directory
// the launch works in. Beside it stand the launch's home and its temporary directory.
struct Tree {
  enum class Kind { kBazel, kInstallation, kWorkspace };
  fs::path root, bin, application, home, temporary, recorder, record;
  std::string configuration;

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

  fs::path onnxruntime() const {
    return bin / kSolib / "_U_Aonnxruntime";
  }

  explicit Tree(const fs::path& directory, Kind kind = Kind::kBazel) {
    home = directory / "home";
    temporary = directory / "tmp";
    recorder = directory / "recorder.sh";
    record = directory / "record";
    fs::create_directories(home);
    fs::create_directories(temporary);
    if (kind == Kind::kBazel) {
      root = directory / "workspace";
      bin = root / "bazel-out/k8-opt/bin";
      application = bin / "src/apps/hstream-cli/hstream-cli";
      configuration = "k8-opt";
      touch(root / "MODULE.bazel");
      fs::create_directories(root / "configs");
      fs::create_directories(root / "lib/gst-plugins");
      fs::create_directories(root / "pretrained/native-calibration");
      // An installed parser library beside a tree's own: the tree's is the one that is named.
      touch(root / "lib" / kParser);
      for (const std::string& artifact : Artifacts())
        touch(bin / artifact);
      // What the staging has to leave out: a test's helper, objects, headers, runfiles, a support library
      // that is no plugin, a file with a plugin's prefix that is no library, a directory with a plugin's
      // name, and a directory that holds no library.
      touch(bin / "src/gst-plugins/testutils/libgstleftout.so");
      touch(bin / "src/gst-plugins/gst-videoprep/_objs/videoprep/libgstobject.so");
      touch(bin / "src/gst-plugins/gst-videoprep/_virtual_includes/videoprep/libgstheader.so");
      touch(bin / "src/gst-plugins/gst-videoprep/tool.runfiles/libgstinrunfiles.so");
      touch(bin / "src/gst-plugins/gst-videoprep/libsupport.so");
      touch(bin / "src/gst-plugins/gst-videoprep/libgstnotes.txt");
      fs::create_directories(bin / "src/gst-plugins/gst-fieldmask/libgstdirectory.so");
      touch(bin / "src/gst-plugins/notes/readme.txt");
      for (const char* library :
           {"libonnxruntime.so.1", "libonnxruntime_providers_shared.so", "libonnxruntime_providers_cuda.so"})
        touch(onnxruntime() / library);
    } else if (kind == Kind::kInstallation) {
      root = directory / "installation";
      bin = root / "bazel-bin";
      application = root / "bin/hstream-cli";
      configuration = "installed";
      fs::create_directories(root / "configs");
    } else {
      root = directory / "cwd";
      bin = root / "bazel-bin";
      application = directory / "plain/hstream-cli";
      configuration = "workspace";
      fs::create_directories(root);
    }
    fs::create_directories(application.parent_path());
    fs::copy_file(fs::read_symlink("/proc/self/exe"), application);
    // What the start-up executes again stands in for the application: it writes down what it was given.
    std::ofstream(recorder) << "#!/bin/sh\n{ printf 'argument=%s\\n' \"$@\"; env; } > '" << record.string() << "'\n";
    fs::permissions(recorder, fs::perms::owner_all);
  }

  // Where a launch with the process number `pid` and the runtime cache `cache` stages what it found.
  fs::path staged(const fs::path& cache, const char* what, pid_t pid) const {
    return cache / what / kArchitecture / configuration / launch_key(pid);
  }
};

struct Launch {
  int status = -1;
  pid_t pid = 0;
  std::string output;
  std::vector<std::string> arguments;
  std::map<std::string, std::string> environment;
  bool executed = false;

  std::string value(const char* name) const {
    const auto found = environment.find(name);
    return found == environment.end() ? std::string("(unset)") : found->second;
  }
};

struct Options {
  std::map<std::string, std::string> environment;
  // Variables of the default environment that the launch does not get.
  std::set<std::string> without;
  // HSTREAM_RUNTIME_ENV_PID names the launch's own process.
  bool own_pid = false;
  // Runs in the launch's process before the program is executed: what a launch finds that only its own
  // process number names.
  std::function<void(pid_t)> before;
};

// Starts the tree's application with `arguments` (the first is argv[0]), in the tree's root, with the
// environment `options` gives and nothing else, and waits for it. What the recorder wrote, if the start-up
// executed it, is read back.
Launch launch(const Tree& tree, const std::vector<std::string>& arguments, const Options& options = {}) {
  const fs::path output = tree.home.parent_path() / "output";
  std::map<std::string, std::string> environment = options.environment;
  environment.emplace("HOME", tree.home.string());
  environment.emplace("PATH", "/usr/bin:/bin");
  // A start-up that finds no place for its cache makes one under the temporary directory. That is the tree's
  // own unless the case names another: no launch leaves anything in the host's.
  environment.emplace("TMPDIR", tree.temporary.string());
  environment.emplace(kLaunch, "1");
  for (const std::string& name : options.without)
    environment.erase(name);
  fs::remove(tree.record);
  ++launches;
  Launch result;
  result.pid = fork();
  if (result.pid == 0) {
    if (!std::freopen(output.c_str(), "w", stdout) || dup2(fileno(stdout), fileno(stderr)) < 0 ||
        chdir(tree.root.c_str()) != 0)
      _exit(125);
    clearenv();
    for (const auto& [name, value] : environment)
      setenv(name.c_str(), value.c_str(), 1);
    if (options.own_pid)
      setenv("HSTREAM_RUNTIME_ENV_PID", std::to_string(getpid()).c_str(), 1);
    if (options.before)
      options.before(getpid());
    std::vector<char*> argv;
    for (const std::string& argument : arguments)
      argv.push_back(const_cast<char*>(argument.c_str()));
    argv.push_back(nullptr);
    execv(tree.application.c_str(), argv.data());
    _exit(126);
  }
  int status = 0;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(kLaunchSeconds);
  while (waitpid(result.pid, &status, WNOHANG) == 0) {
    if (std::chrono::steady_clock::now() > deadline) {
      // A start-up that executes itself for ever. Every other launch would wait as long: the test ends here.
      kill(result.pid, SIGKILL);
      waitpid(result.pid, &status, 0);
      std::cerr << "FAILED: A launch did not end in " << kLaunchSeconds << " s:";
      for (const std::string& argument : arguments)
        std::cerr << ' ' << argument;
      std::cerr << "\n  in " << tree.root.string() << "\n  its output: " << read(output) << '\n';
      std::cout << "FAILED: " << launches << " launches\n";
      std::exit(1);
    }
    usleep(2000);
  }
  result.status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
  result.output = read(output);
  result.executed = fs::exists(tree.record);
  for (const std::string& line : split(read(tree.record), '\n')) {
    const auto equals = line.find('=');
    if (equals == std::string::npos)
      continue;
    if (line.compare(0, equals, "argument") == 0)
      result.arguments.push_back(line.substr(equals + 1));
    else
      result.environment[line.substr(0, equals)] = line.substr(equals + 1);
  }
  return result;
}

std::set<std::string> names(const fs::path& directory) {
  std::set<std::string> found;
  std::error_code error;
  for (const fs::directory_entry& entry : fs::directory_iterator(directory, error))
    found.insert(entry.path().filename().string());
  return found;
}

std::string listed(const std::set<std::string>& entries) {
  return join(std::vector<std::string>(entries.begin(), entries.end()));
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

// What the application prints when the start-up let the launch go on in the process `pid` with `cache`.
std::string goes_on(pid_t pid, const std::string& cache) {
  return "start-up: goes on\nHSTREAM_RUNTIME_ENV_READY=1\nHSTREAM_RUNTIME_ENV_PID=" + std::to_string(pid) +
      "\nHSTREAM_RUNTIME_CACHE_DIR=" + cache + "\n";
}

void test_prepared_and_executed_again(const fs::path& scratch) {
  const Tree tree(scratch / "again");
  // A plugin of a Bazel tree can be a link to a file elsewhere: what is staged names the file.
  const fs::path linked = tree.bin / "src/gst-plugins/gst-playtracker/libgstplaytracker.so";
  const fs::path elsewhere = scratch / "again/elsewhere/libgstplaytracker.so";
  touch(elsewhere);
  fs::remove(linked);
  fs::create_symlink(elsewhere, linked);
  // ... and so can the parser library.
  const fs::path linked_parser = tree.bin / Tree::Artifacts().back();
  const fs::path parser_elsewhere = scratch / "again/elsewhere" / kParser;
  touch(parser_elsewhere);
  fs::remove(linked_parser);
  fs::create_symlink(parser_elsewhere, linked_parser);
  Options options;
  options.environment = {{"GST_PLUGIN_PATH", "/inherited/plugins"}, {"LD_LIBRARY_PATH", "/inherited/libraries"}};
  const Launch started = launch(tree, {tree.recorder.string(), "--start-up", "one", "two words"}, options);
  expect_equal(started.status, 0, "The process the start-up executes again ends the launch");
  expect_equal(started.output, "", "A start-up that prepares and executes again prints nothing");
  expect_equal(
      join(started.arguments), "--start-up:one:two words", "The process executed again gets the launch's own arguments");

  const fs::path cache = tree.home / ".hstream";
  const std::string plugins = tree.staged(cache, "gst-plugin-path", started.pid).string();
  const std::string libraries = tree.staged(cache, "runtime-lib-path", started.pid).string();
  expect_equal(started.value("USE_NEW_NVSTREAMMUX"), "yes", "The replacement mux is selected");
  expect_equal(started.value("HSTREAM_RUNTIME_CACHE_DIR"), cache.string(), "The runtime cache is exported");
  // The two marks are set one after the other. Nothing reads which of them is set first, so that is not held.
  expect_equal(started.value("HSTREAM_RUNTIME_ENV_READY"), "1", "The prepared environment is marked");
  expect_equal(started.value("HSTREAM_RUNTIME_ENV_PID"), std::to_string(started.pid), "The mark names the process");
  expect_equal(
      started.value("HM_PACKAGED_NATIVE_MODEL_DIR"),
      (tree.root / "pretrained/native-calibration").string(),
      "The installation's calibration models are named");
  expect_equal(
      started.value("GST_REGISTRY"),
      (cache / "gstreamer-1.0").string() + "/registry.hstream.native-onnx-v1." + kArchitecture + "." + host_key() +
          ".k8-opt.bin",
      "The registry is the launch's own, named for the host and the output configuration");
  expect(fs::is_directory(cache / "gstreamer-1.0"), "The registry's directory is made");
  expect_equal(started.value("HSTREAM_NVINFER_CUSTOM_LIBRARY_DIR"), libraries, "The staged parser library is named");
  expect_equal(listed(names(cache)), "gst-plugin-path:gstreamer-1.0:runtime-lib-path", "What a launch leaves in its cache");

  // The order is the order of the steps: the installation's directory, DeepStream's, then what was staged.
  std::vector<std::string> plugin_path = {plugins};
  if (deepstream_installed())
    plugin_path.push_back(std::string(kDeepStream) + "/lib/gst-plugins");
  plugin_path.push_back((tree.root / "lib/gst-plugins").string());
  plugin_path.push_back("/inherited/plugins");
  expect_equal(started.value("GST_PLUGIN_PATH"), join(plugin_path), "The plugin path");

  // The loader's path: the staged libraries, each plugin's own directory in the order the tree was
  // walked, DeepStream's two directories, the installation's two, and what the launch inherited.
  const std::vector<std::string> library_path = split(started.value("LD_LIBRARY_PATH"), ':');
  std::set<std::string> plugin_directories;
  for (const char* plugin : {"gst-dsxvideoconvert", "gst-fieldmask", "gst-player-analytics", "gst-playtracker"})
    plugin_directories.insert((tree.bin / "src/gst-plugins" / plugin).string());
  plugin_directories.insert((tree.bin / "src/gst-plugins/gst-videoprep").string());
  std::vector<std::string> tail = deepstream_directories();
  tail.push_back((tree.root / "lib/gst-plugins").string());
  tail.push_back((tree.root / "lib").string());
  tail.push_back("/inherited/libraries");
  if (expect_equal(
          library_path.size(), 1 + plugin_directories.size() + tail.size(), "The loader's path has every directory")) {
    expect_equal(library_path.front(), libraries, "The staged libraries come first on the loader's path");
    expect(
        std::set<std::string>(library_path.begin() + 1, library_path.begin() + 6) == plugin_directories,
        "The plugins' own directories follow the staged libraries, and no directory without a library");
    expect_equal(
        join(std::vector<std::string>(library_path.begin() + 6, library_path.end())),
        join(tail),
        "The loader's path ends with DeepStream's, the installation's and the inherited directories");
  }

  expect_equal(
      listed(names(plugins)),
      "libgstdsxvideoconvert.so:libgsthmplayeranalytics.so:libgstplaytracker.so:libnvdsgst_dsfieldmask.so:"
      "libnvdsgst_videoprep.so",
      "Every plugin of the tree is staged, and no test helper, object, header, runfile, support library or "
      "directory");
  expect_equal(
      listed(names(libraries)),
      "libnvdsinfer_custom_impl_Yolo.so:libonnxruntime.so.1:libonnxruntime_providers_cuda.so:"
      "libonnxruntime_providers_shared.so",
      "ONNX Runtime, its two providers and the parser library are staged");
  std::error_code error;
  expect_equal(
      fs::read_symlink(fs::path(libraries) / kParser, error).string(),
      fs::canonical(parser_elsewhere).string(),
      "A staged library is a link to the file itself, not to the tree's link to it");
  expect_equal(
      fs::read_symlink(fs::path(libraries) / "libonnxruntime.so.1", error).string(),
      fs::canonical(tree.onnxruntime() / "libonnxruntime.so.1").string(),
      "Staged ONNX Runtime is a link to the tree's own file");
  expect_equal(
      fs::read_symlink(fs::path(plugins) / "libgstplaytracker.so", error).string(),
      fs::canonical(elsewhere).string(),
      "A staged plugin is a link to the file itself, not to a link to it");
}

void test_ends_the_launch_without_an_artifact(const fs::path& scratch) {
  for (size_t missing = 0; missing <= Tree::Artifacts().size(); ++missing) {
    // The last round: an artifact that is there, as a directory.
    const bool directory = missing == Tree::Artifacts().size();
    const std::string& relative = Tree::Artifacts()[directory ? 0 : missing];
    const Tree tree(scratch / ("missing-" + std::to_string(missing)));
    const fs::path artifact = tree.bin / relative;
    fs::remove(artifact);
    if (directory)
      fs::create_directories(artifact);
    const Launch started = launch(tree, {tree.recorder.string(), "--start-up"});
    expect_equal(started.status, 78, "A Bazel tree without " + relative + " ends the launch");
    // An absl status prints a path as the stream does: in quotes.
    expect_equal(
        started.output,
        std::string(kRefused) + "NOT_FOUND: Matching Bazel runtime artifact is missing: \"" + artifact.string() +
            "\"\n",
        "The launch says which artifact is missing, and its application is not reached");
    expect(!started.executed, "A launch that ended in the start-up executes nothing");
    expect(!fs::exists(tree.home / ".hstream"), "A launch refused for an artifact has chosen no runtime cache");
  }
  // Two are missing: the launch names the one that the list has first. Each pair of neighbours holds the
  // order of the whole list.
  for (size_t first = 0; first + 1 < Tree::Artifacts().size(); ++first) {
    const Tree tree(scratch / ("missing-two-" + std::to_string(first)));
    fs::remove(tree.bin / Tree::Artifacts()[first]);
    fs::remove(tree.bin / Tree::Artifacts()[first + 1]);
    const Launch started = launch(tree, {tree.recorder.string()});
    expect_equal(
        started.output,
        std::string(kRefused) + "NOT_FOUND: Matching Bazel runtime artifact is missing: \"" +
            (tree.bin / Tree::Artifacts()[first]).string() + "\"\n",
        "Of two missing artifacts the launch names the first of the list");
  }
}

void test_ends_the_launch_without_its_libraries(const fs::path& scratch) {
  {
    const Tree tree(scratch / "no-solib");
    fs::remove_all(tree.bin / kSolib);
    const Launch started = launch(tree, {tree.recorder.string()});
    expect_equal(started.status, 78, "A Bazel tree without its shared-library tree ends the launch");
    expect_equal(
        started.output,
        std::string(kRefused) + "NOT_FOUND: Matching Bazel shared-library tree is missing: \"" +
            (tree.bin / kSolib).string() + "\"\n",
        "The launch says that the shared-library tree is missing");
    expect(!started.executed, "A launch without its shared-library tree executes nothing");
  }
  {
    // ... and a file at its place is not the tree.
    const Tree tree(scratch / "solib-a-file");
    fs::remove_all(tree.bin / kSolib);
    touch(tree.bin / kSolib);
    const Launch started = launch(tree, {tree.recorder.string()});
    expect_equal(started.status, 78, "A Bazel tree with a file where its shared-library tree is ends the launch");
    expect_equal(
        started.output,
        std::string(kRefused) + "NOT_FOUND: Matching Bazel shared-library tree is missing: \"" +
            (tree.bin / kSolib).string() + "\"\n",
        "A file at the shared-library tree's place is a missing tree");
  }
  {
    // ... and a directory of its name is not the library.
    const Tree tree(scratch / "no-onnxruntime");
    fs::remove(tree.onnxruntime() / "libonnxruntime.so.1");
    fs::create_directories(tree.onnxruntime() / "libonnxruntime.so.1");
    const Launch started = launch(tree, {tree.recorder.string()});
    expect_equal(started.status, 78, "A Bazel tree without ONNX Runtime ends the launch");
    expect_equal(
        started.output,
        std::string(kRefused) + "NOT_FOUND: Matching Bazel ONNX Runtime library is missing below \"" +
            tree.bin.string() + "\"\n",
        "The launch says that ONNX Runtime is missing");
    expect(!started.executed, "A launch without ONNX Runtime executes nothing");
  }
  {
    // ONNX Runtime loads its providers from beside itself: one that is not there cannot be staged.
    const Tree tree(scratch / "no-provider");
    const fs::path provider = tree.onnxruntime() / "libonnxruntime_providers_cuda.so";
    fs::remove(provider);
    const Launch started = launch(tree, {tree.recorder.string()});
    expect_equal(started.status, 78, "A Bazel tree without one of ONNX Runtime's providers ends the launch");
    expect_equal(
        started.output,
        std::string(kRefused) + "INTERNAL: Could not resolve runtime library \"" + provider.string() +
            "\": No such file or directory\n",
        "The launch says which provider it could not find");
  }
  {
    // The runtime cache cannot hold the staged libraries: a file is where their directory would be.
    const Tree tree(scratch / "no-library-cache");
    touch(tree.home / ".hstream/runtime-lib-path");
    const Launch started = launch(tree, {tree.recorder.string()});
    expect_equal(started.status, 78, "A launch that cannot make its library directory ends");
    expect_equal(
        started.output,
        std::string(kRefused) + "INTERNAL: Could not create runtime-library cache \"" +
            tree.staged(tree.home / ".hstream", "runtime-lib-path", started.pid).string() + "\": Not a directory\n",
        "The launch says that it could not make the library directory, and why");
  }
  if (geteuid() != 0) {
    // A shared-library tree that cannot be read.
    const Tree tree(scratch / "unreadable-solib");
    fs::permissions(tree.bin / kSolib, fs::perms::none);
    const Launch started = launch(tree, {tree.recorder.string()});
    fs::permissions(tree.bin / kSolib, fs::perms::owner_all);
    expect_equal(started.status, 78, "A Bazel tree whose shared-library tree cannot be read ends the launch");
    expect_equal(
        started.output,
        std::string(kRefused) + "INTERNAL: Could not inspect Bazel runtime libraries: Permission denied\n",
        "The launch says that it could not read the shared-library tree");
  }
}

// What a launch finds in the directories that only its own process number names: left by a process that had
// the number before it.
void test_staging_over_what_was_left(const fs::path& scratch) {
  {
    const Tree tree(scratch / "left-plugins");
    const fs::path cache = tree.home / ".hstream";
    Options options;
    options.before = [&](pid_t pid) {
      const fs::path plugins = tree.staged(cache, "gst-plugin-path", pid);
      const fs::path libraries = tree.staged(cache, "runtime-lib-path", pid);
      fs::create_directories(plugins);
      fs::create_directories(libraries);
      fs::create_symlink("/no/such/plugin", plugins / "libgststale.so");
      fs::create_symlink("/no/such/file", plugins / "kept-link");
      touch(plugins / "kept-file.so");
      touch(plugins / "libnvdsgst_videoprep.so");
      fs::create_symlink("/no/such/library", libraries / "libonnxruntime.so.1");
    };
    const Launch started = launch(tree, {tree.recorder.string()}, options);
    expect_equal(started.status, 0, "A launch over what an earlier process left goes on: " + started.output);
    expect_equal(
        listed(names(tree.staged(cache, "gst-plugin-path", started.pid))),
        "kept-file.so:kept-link:libgstdsxvideoconvert.so:libgsthmplayeranalytics.so:libgstplaytracker.so:"
        "libnvdsgst_dsfieldmask.so:libnvdsgst_videoprep.so",
        "A stale plugin link is removed, and what is no link to a library stays");
    std::error_code error;
    expect_equal(
        fs::read_symlink(tree.staged(cache, "gst-plugin-path", started.pid) / "libnvdsgst_videoprep.so", error).string(),
        fs::canonical(tree.bin / "src/gst-plugins/gst-videoprep/libnvdsgst_videoprep.so").string(),
        "A file that stands where a plugin's link goes is replaced by the link");
    expect_equal(
        fs::read_symlink(tree.staged(cache, "runtime-lib-path", started.pid) / "libonnxruntime.so.1", error).string(),
        fs::canonical(tree.onnxruntime() / "libonnxruntime.so.1").string(),
        "A stale library link is replaced by a link to the tree's own file");
  }
  for (const char* library : {"libonnxruntime.so.1", "libonnxruntime_providers_shared.so", kParser}) {
    // A directory with something in it stands where the link would be: it cannot be replaced.
    const Tree tree(scratch / (std::string("left-directory-") + library));
    const fs::path cache = tree.home / ".hstream";
    Options options;
    options.before = [&](pid_t pid) {
      touch(tree.staged(cache, "runtime-lib-path", pid) / library / "something");
    };
    const Launch started = launch(tree, {tree.recorder.string()}, options);
    expect_equal(started.status, 78, std::string("A launch that cannot stage ") + library + " ends");
    expect(
        started.output.rfind(
            std::string(kRefused) + "INTERNAL: Could not stage runtime library \"" +
                (tree.staged(cache, "runtime-lib-path", started.pid) / library).string() + "\": ",
            0) == 0,
        std::string("The launch says that it could not stage ") + library + ": " + started.output);
  }
  if (geteuid() != 0) {
    // The links are there already and cannot be replaced, and they name the tree's own files: that will do.
    const Tree tree(scratch / "left-right-links");
    const fs::path cache = tree.home / ".hstream";
    Options options;
    options.before = [&](pid_t pid) {
      const fs::path libraries = tree.staged(cache, "runtime-lib-path", pid);
      fs::create_directories(libraries);
      for (const char* library :
           {"libonnxruntime.so.1", "libonnxruntime_providers_shared.so", "libonnxruntime_providers_cuda.so"})
        fs::create_symlink(fs::canonical(tree.onnxruntime() / library), libraries / library);
      fs::create_symlink(fs::canonical(tree.bin / Tree::Artifacts().back()), libraries / kParser);
      fs::permissions(libraries, fs::perms::owner_read | fs::perms::owner_exec);
    };
    const Launch started = launch(tree, {tree.recorder.string()}, options);
    const fs::path libraries = tree.staged(cache, "runtime-lib-path", started.pid);
    fs::permissions(libraries, fs::perms::owner_all);
    expect_equal(started.status, 0, "Links that are already right and cannot be replaced will do: " + started.output);
    expect_equal(
        started.value("HSTREAM_NVINFER_CUSTOM_LIBRARY_DIR"), libraries.string(), "... and the launch is handed them");
  }
  {
    // The runtime cache cannot hold the staged plugins: the launch goes on without them, and without the
    // plugins' own directories on the loader's path.
    const Tree tree(scratch / "no-plugin-cache");
    const fs::path cache = tree.home / ".hstream";
    touch(cache / "gst-plugin-path");
    const Launch started = launch(tree, {tree.recorder.string()});
    expect_equal(started.status, 0, "A launch that cannot make its plugin directory goes on: " + started.output);
    std::vector<std::string> plugin_path;
    if (deepstream_installed())
      plugin_path.push_back(std::string(kDeepStream) + "/lib/gst-plugins");
    plugin_path.push_back((tree.root / "lib/gst-plugins").string());
    expect_equal(started.value("GST_PLUGIN_PATH"), join(plugin_path), "No staged plugins on the plugin path");
    std::vector<std::string> library_path = {tree.staged(cache, "runtime-lib-path", started.pid).string()};
    for (const std::string& directory : deepstream_directories())
      library_path.push_back(directory);
    library_path.push_back((tree.root / "lib/gst-plugins").string());
    library_path.push_back((tree.root / "lib").string());
    expect_equal(started.value("LD_LIBRARY_PATH"), join(library_path), "No plugin's directory on the loader's path");
  }
}

// What the launch was given stays where the start-up has a rule for it.
void test_what_the_launch_was_given(const fs::path& scratch) {
  {
    const Tree tree(scratch / "given");
    Options options;
    options.environment = {
        {"USE_NEW_NVSTREAMMUX", "no"},
        {"HM_PACKAGED_NATIVE_MODEL_DIR", "/elsewhere"},
        // What the start-up names itself: the launch's own value takes the place of a given one.
        {"GST_REGISTRY", "/given/registry.bin"},
        {"HSTREAM_NVINFER_CUSTOM_LIBRARY_DIR", "/given/parser"},
        // Another process's number, without the mark.
        {"HSTREAM_RUNTIME_ENV_PID", "1"},
        // An empty list is no list, and a directory that is in the list is not put there again.
        {"GST_PLUGIN_PATH", ""},
        {"LD_LIBRARY_PATH", "/first:" + (tree.root / "lib").string() + ":/last"}};
    const Launch started = launch(tree, {tree.recorder.string()}, options);
    const fs::path cache = tree.home / ".hstream";
    expect_equal(started.status, 0, "A launch with variables of its own goes on: " + started.output);
    expect_equal(started.value("USE_NEW_NVSTREAMMUX"), "no", "The caller's choice of mux stays");
    expect_equal(started.value("HM_PACKAGED_NATIVE_MODEL_DIR"), "/elsewhere", "The caller's model directory stays");
    expect_equal(
        started.value("GST_REGISTRY"),
        (cache / "gstreamer-1.0").string() + "/registry.hstream.native-onnx-v1." + kArchitecture + "." + host_key() +
            ".k8-opt.bin",
        "A registry the launch was given is replaced by the launch's own");
    expect_equal(
        started.value("HSTREAM_NVINFER_CUSTOM_LIBRARY_DIR"),
        tree.staged(cache, "runtime-lib-path", started.pid).string(),
        "A parser directory the launch was given is replaced by the staged one");
    expect_equal(
        started.value("HSTREAM_RUNTIME_ENV_PID"),
        std::to_string(started.pid),
        "Another process's number is replaced by the launch's own");
    std::vector<std::string> plugin_path = {tree.staged(cache, "gst-plugin-path", started.pid).string()};
    if (deepstream_installed())
      plugin_path.push_back(std::string(kDeepStream) + "/lib/gst-plugins");
    plugin_path.push_back((tree.root / "lib/gst-plugins").string());
    expect_equal(started.value("GST_PLUGIN_PATH"), join(plugin_path), "An empty plugin path is given no empty entry");
    const std::vector<std::string> library_path = split(started.value("LD_LIBRARY_PATH"), ':');
    std::vector<std::string> tail = deepstream_directories();
    tail.push_back((tree.root / "lib/gst-plugins").string());
    tail.push_back("/first");
    tail.push_back((tree.root / "lib").string());
    tail.push_back("/last");
    expect(
        library_path.size() == 6 + tail.size() &&
            join(std::vector<std::string>(library_path.begin() + 6, library_path.end())) == join(tail),
        "A directory the loader's path has already is not put there again: " + started.value("LD_LIBRARY_PATH"));
  }
  {
    const Tree tree(scratch / "given-nothing");
    fs::remove_all(tree.root / "pretrained");
    fs::remove_all(tree.root / "lib");
    Options options;
    options.environment = {{"HM_PACKAGED_NATIVE_MODEL_DIR", ""}};
    Launch started = launch(tree, {tree.recorder.string()}, options);
    expect_equal(started.value("HM_PACKAGED_NATIVE_MODEL_DIR"), "", "A model directory set to nothing stays so");
    started = launch(tree, {tree.recorder.string()});
    expect_equal(
        started.value("HM_PACKAGED_NATIVE_MODEL_DIR"), "(unset)", "No model directory in the tree, none named");
    // Directories that are not there are not put on a path.
    std::vector<std::string> plugin_path = {tree.staged(tree.home / ".hstream", "gst-plugin-path", started.pid).string()};
    if (deepstream_installed())
      plugin_path.push_back(std::string(kDeepStream) + "/lib/gst-plugins");
    expect_equal(started.value("GST_PLUGIN_PATH"), join(plugin_path), "No installation directory, none on the path");
    const std::vector<std::string> library_path = split(started.value("LD_LIBRARY_PATH"), ':');
    expect_equal(
        join(std::vector<std::string>(library_path.begin() + std::min<size_t>(6, library_path.size()), library_path.end())),
        join(deepstream_directories()),
        "No installation directory, none on the loader's path");
  }
}

void test_the_runtime_cache(const fs::path& scratch) {
  const auto cache_of = [](const Launch& started) { return started.value("HSTREAM_RUNTIME_CACHE_DIR"); };
  {
    // The order of the candidates: the one the launch names, the test's directory, the home's, the root's.
    const Tree tree(scratch / "cache-order");
    const fs::path named = scratch / "cache-order/named", test = scratch / "cache-order/test";
    Options options;
    options.environment = {{"HSTREAM_RUNTIME_CACHE_DIR", named.string()}, {"TEST_TMPDIR", test.string()}};
    // The cache a launch names is exported as it was joined: as a directory, with the separator.
    expect_equal(
        cache_of(launch(tree, {tree.recorder.string()}, options)), named.string() + "/", "The named cache is first");
    expect_equal(listed(names(named)), "gst-plugin-path:gstreamer-1.0:runtime-lib-path", "No probe is left in a cache");
    options.environment.erase("HSTREAM_RUNTIME_CACHE_DIR");
    expect_equal(
        cache_of(launch(tree, {tree.recorder.string()}, options)),
        (test / "hstream-runtime-cache").string(),
        "A test's temporary directory is second");
    options.environment = {{"HSTREAM_RUNTIME_CACHE_DIR", ""}, {"TEST_TMPDIR", ""}};
    expect_equal(
        cache_of(launch(tree, {tree.recorder.string()}, options)),
        (tree.home / ".hstream").string(),
        "Variables set to nothing name no cache: the home's is third");
    options.environment.clear();
    options.without = {"HOME"};
    expect_equal(
        cache_of(launch(tree, {tree.recorder.string()}, options)), (tree.root / ".cache").string(),
        "The root's is last");
  }
  {
    // A probe that a process with this launch's number left in a candidate does not rule the candidate out.
    const Tree tree(scratch / "cache-probe-left");
    const fs::path cache = tree.home / ".hstream";
    Options options;
    options.before = [&](pid_t pid) { fs::create_directories(cache / (".write-probe-" + launch_key(pid))); };
    expect_equal(
        cache_of(launch(tree, {tree.recorder.string()}, options)), cache.string(),
        "A candidate with a probe left in it is still the cache");
    expect_equal(listed(names(cache)), "gst-plugin-path:gstreamer-1.0:runtime-lib-path", "... and the probe is gone");
  }
  if (geteuid() != 0) {
    // A candidate in which nothing can be made is passed over, though it is there.
    const Tree tree(scratch / "cache-read-only");
    const fs::path named = scratch / "cache-read-only/named";
    fs::create_directories(named);
    fs::permissions(named, fs::perms::owner_read | fs::perms::owner_exec);
    Options options;
    options.environment = {{"HSTREAM_RUNTIME_CACHE_DIR", named.string()}};
    expect_equal(
        cache_of(launch(tree, {tree.recorder.string()}, options)),
        (tree.home / ".hstream").string(),
        "A cache that cannot be written is passed over");
    fs::permissions(named, fs::perms::owner_all);
  }
  {
    // No candidate can be made: a new directory under the temporary directory, and without one the launch ends.
    const Tree tree(scratch / "cache-nowhere");
    touch(tree.root / ".cache");
    Options options;
    options.environment = {{"HOME", "/proc/1/no-home"}};
    // mkdtemp reads the directory's pattern as a C string, which the start-up ends itself. Behind a pattern
    // that was not ended would stand whatever the allocator left there, and that follows the pattern's
    // length. So the cache is made under sixteen lengths of the temporary directory in a row: at one of
    // them glibc's block ends where the pattern does, and what follows is the allocator's own, never an end.
    for (size_t longer = 0; longer < 16; ++longer) {
      const fs::path temporary = tree.temporary.string() + std::string(longer, '+');
      fs::create_directories(temporary);
      options.environment["TMPDIR"] = temporary.string();
      const Launch made = launch(tree, {tree.recorder.string()}, options);
      expect_equal(
          made.status,
          0,
          "A launch without a candidate makes a cache of its own under " + temporary.filename().string() + ": " +
              made.output);
      expect(
          cache_of(made).rfind((temporary / "hstream-runtime-").string(), 0) == 0 && fs::is_directory(cache_of(made)),
          "The cache of last resort is a new directory under the temporary directory " + temporary.string() + ": " +
              cache_of(made));
    }
    options.environment["TMPDIR"] = "/proc/1/no-directory";
    Launch started = launch(tree, {tree.recorder.string()}, options);
    expect_equal(started.status, 78, "A launch that can make no cache ends");
    expect_equal(
        started.output,
        std::string(kRefused) + "PERMISSION_DENIED: Could not find a writable hstream runtime cache directory\n",
        "The launch says that it found no cache");
    expect(!started.executed, "A launch without a cache executes nothing");
  }
  if (geteuid() != 0) {
    // The temporary directory is there and nothing can be made in it: the same end.
    const Tree tree(scratch / "cache-nowhere-closed");
    touch(tree.root / ".cache");
    const fs::path temporary = scratch / "cache-nowhere-closed/tmp";
    fs::create_directories(temporary);
    fs::permissions(temporary, fs::perms::owner_read | fs::perms::owner_exec);
    Options options;
    options.environment = {{"HOME", "/proc/1/no-home"}, {"TMPDIR", temporary.string()}};
    const Launch started = launch(tree, {tree.recorder.string()}, options);
    fs::permissions(temporary, fs::perms::owner_all);
    expect_equal(started.status, 78, "A launch whose temporary directory cannot be written ends");
    expect_equal(
        started.output,
        std::string(kRefused) + "PERMISSION_DENIED: Could not find a writable hstream runtime cache directory\n",
        "... and says that it found no cache");
  }
}

void test_the_registry(const fs::path& scratch) {
  const Tree tree(scratch / "registry");
  const std::string name =
      std::string("/registry.hstream.native-onnx-v1.") + kArchitecture + "." + host_key() + ".k8-opt.bin";
  const fs::path named = scratch / "registry/named";
  Options options;
  options.environment = {{"HSTREAM_GST_REGISTRY_DIR", named.string()}};
  expect_equal(
      launch(tree, {tree.recorder.string()}, options).value("GST_REGISTRY"), named.string() + name,
      "A registry directory the launch names is used");
  // The cache cannot hold the registry: the home's can. Without a home the launch is given no registry.
  const fs::path cache = scratch / "registry/cache";
  touch(cache / "gstreamer-1.0");
  options.environment = {{"HSTREAM_RUNTIME_CACHE_DIR", cache.string()}};
  expect_equal(
      launch(tree, {tree.recorder.string()}, options).value("GST_REGISTRY"),
      (tree.home / ".hstream/gstreamer-1.0").string() + name,
      "A registry that the cache cannot hold goes to the home");
  expect(fs::is_directory(tree.home / ".hstream/gstreamer-1.0"), "... whose directory is made");
  options.without = {"HOME"};
  Launch started = launch(tree, {tree.recorder.string()}, options);
  expect_equal(started.status, 0, "A launch that can make no registry directory goes on: " + started.output);
  expect_equal(started.value("GST_REGISTRY"), "(unset)", "... and is given no registry");
  options.without.clear();
  options.environment["HOME"] = "";
  started = launch(tree, {tree.recorder.string()}, options);
  expect_equal(started.value("GST_REGISTRY"), "(unset)", "A home set to nothing is no home for the registry");
  expect(!fs::exists(tree.root / ".hstream"), "... and nothing is made where the launch works");
}

void test_other_layouts(const fs::path& scratch) {
  {
    // An installation: nothing is required of it and nothing is staged. Its own directories go on the paths,
    // and its parser library is named where it is.
    const Tree tree(scratch / "installed", Tree::Kind::kInstallation);
    fs::create_directories(tree.root / "lib/gst-plugins");
    touch(tree.root / "lib" / kParser);
    Options options;
    options.environment = {{"HSTREAM_NVINFER_CUSTOM_LIBRARY_DIR", "/given/parser"}};
    const Launch started = launch(tree, {tree.recorder.string(), "-t", "5"}, options);
    const fs::path cache = tree.home / ".hstream";
    expect_equal(started.status, 0, "An installed program prepares and is executed again: " + started.output);
    expect_equal(join(started.arguments), "-t:5", "The installed program's arguments");
    expect_equal(
        started.value("HSTREAM_NVINFER_CUSTOM_LIBRARY_DIR"),
        (tree.root / "lib").string(),
        "An installation's parser library is named where it is installed, in place of a given directory");
    expect_equal(
        started.value("GST_REGISTRY"),
        (cache / "gstreamer-1.0").string() + "/registry.hstream.native-onnx-v1." + kArchitecture + "." + host_key() +
            ".installed.bin",
        "An installation's registry is named for it");
    std::vector<std::string> plugin_path;
    if (deepstream_installed())
      plugin_path.push_back(std::string(kDeepStream) + "/lib/gst-plugins");
    plugin_path.push_back((tree.root / "lib/gst-plugins").string());
    expect_equal(started.value("GST_PLUGIN_PATH"), join(plugin_path), "An installation's plugin path");
    std::vector<std::string> library_path = deepstream_directories();
    library_path.push_back((tree.root / "lib/gst-plugins").string());
    library_path.push_back((tree.root / "lib").string());
    expect_equal(started.value("LD_LIBRARY_PATH"), join(library_path), "An installation's loader path");
    expect_equal(listed(names(cache)), "gstreamer-1.0", "An installation stages nothing");
  }
  {
    const Tree tree(scratch / "installed-bare", Tree::Kind::kInstallation);
    Launch started = launch(tree, {tree.recorder.string()});
    expect_equal(started.status, 0, "An installation without a parser library goes on: " + started.output);
    expect_equal(
        started.value("HSTREAM_NVINFER_CUSTOM_LIBRARY_DIR"), "(unset)", "No parser library, no directory named for it");
    Options options;
    options.environment = {{"HSTREAM_NVINFER_CUSTOM_LIBRARY_DIR", "/given/parser"}};
    started = launch(tree, {tree.recorder.string()}, options);
    expect_equal(
        started.value("HSTREAM_NVINFER_CUSTOM_LIBRARY_DIR"),
        "/given/parser",
        "No parser library: the directory the launch was given stays");
  }
  {
    // A program in neither kind of tree: the directory it works in is its root, and a bazel-bin there is
    // staged from as far as it goes. Nothing is required of it.
    const Tree tree(scratch / "workspace", Tree::Kind::kWorkspace);
    Launch started = launch(tree, {tree.recorder.string()});
    const fs::path cache = tree.home / ".hstream";
    expect_equal(started.status, 0, "A program in no tree goes on: " + started.output);
    expect_equal(listed(names(cache)), "gstreamer-1.0", "... and stages nothing");
    fs::create_directories(tree.bin);
    started = launch(tree, {tree.recorder.string()});
    expect_equal(started.status, 0, "A bazel-bin without a shared-library tree is no fault there: " + started.output);
    fs::create_directories(tree.bin / kSolib);
    started = launch(tree, {tree.recorder.string()});
    expect_equal(started.status, 0, "Nor is one without ONNX Runtime and without a parser library: " + started.output);
    expect_equal(listed(names(cache)), "gstreamer-1.0", "... and nothing is staged from it");
    expect_equal(
        started.value("LD_LIBRARY_PATH"),
        deepstream_installed() ? join(deepstream_directories()) : "(unset)",
        "... nor put on the loader's path");
    // The parser library alone is staged alone.
    touch(tree.bin / Tree::Artifacts().back());
    started = launch(tree, {tree.recorder.string()});
    const fs::path libraries = tree.staged(cache, "runtime-lib-path", started.pid);
    expect_equal(started.status, 0, "A bazel-bin with the parser library alone: " + started.output);
    expect_equal(listed(names(libraries)), kParser, "The parser library is staged without ONNX Runtime");
    expect_equal(started.value("HSTREAM_NVINFER_CUSTOM_LIBRARY_DIR"), libraries.string(), "... and named");
  }
  {
    // ONNX Runtime alone is staged alone too, with its providers, and no parser library is asked for.
    const Tree tree(scratch / "workspace-onnxruntime", Tree::Kind::kWorkspace);
    for (const char* library :
         {"libonnxruntime.so.1", "libonnxruntime_providers_shared.so", "libonnxruntime_providers_cuda.so"})
      touch(tree.bin / kSolib / "x" / library);
    const Launch started = launch(tree, {tree.recorder.string()});
    const fs::path libraries = tree.staged(tree.home / ".hstream", "runtime-lib-path", started.pid);
    expect_equal(started.status, 0, "A bazel-bin with ONNX Runtime and no parser library: " + started.output);
    expect_equal(
        listed(names(libraries)),
        "libonnxruntime.so.1:libonnxruntime_providers_cuda.so:libonnxruntime_providers_shared.so",
        "ONNX Runtime and its providers are staged without a parser library");
    expect_equal(
        split(started.value("LD_LIBRARY_PATH"), ':').front(),
        libraries.string(),
        "... and are first on the loader's path");
    expect_equal(
        started.value("HSTREAM_NVINFER_CUSTOM_LIBRARY_DIR"), "(unset)", "... and no parser directory is named");
  }
  {
    // The plugins of a bazel-bin there are staged too, under the name of the directory the bazel-bin is in.
    const Tree tree(scratch / "workspace-plugin", Tree::Kind::kWorkspace);
    touch(tree.bin / "src/gst-plugins/gst-x/libgstx.so");
    const Launch started = launch(tree, {tree.recorder.string()});
    const fs::path plugins =
        tree.home / ".hstream/gst-plugin-path" / kArchitecture / tree.root.filename() / launch_key(started.pid);
    expect_equal(started.status, 0, "A bazel-bin with a plugin, beside a program in no tree: " + started.output);
    expect_equal(listed(names(plugins)), "libgstx.so", "The plugin of a bazel-bin where the program works is staged");
    expect_equal(
        split(started.value("GST_PLUGIN_PATH"), ':').front(), plugins.string(), "... and is first on the plugin path");
    expect_equal(
        split(started.value("LD_LIBRARY_PATH"), ':').front(),
        (tree.bin / "src/gst-plugins/gst-x").string(),
        "... and its directory is first on the loader's path");
  }
}

// A Bazel tree links what it did not build: ONNX Runtime stands in the shared-library tree as a link to a
// file elsewhere, and its providers are beside the file, not beside the link.
void test_linked_onnxruntime(const fs::path& scratch) {
  const Tree tree(scratch / "linked-onnxruntime");
  const fs::path elsewhere = scratch / "linked-onnxruntime/elsewhere";
  for (const char* library :
       {"libonnxruntime.so.1", "libonnxruntime_providers_shared.so", "libonnxruntime_providers_cuda.so"}) {
    touch(elsewhere / library);
    fs::remove(tree.onnxruntime() / library);
  }
  fs::create_symlink(elsewhere / "libonnxruntime.so.1", tree.onnxruntime() / "libonnxruntime.so.1");
  const Launch started = launch(tree, {tree.recorder.string()});
  const fs::path libraries = tree.staged(tree.home / ".hstream", "runtime-lib-path", started.pid);
  expect_equal(started.status, 0, "A tree that links ONNX Runtime goes on: " + started.output);
  expect_equal(
      listed(names(libraries)),
      "libnvdsinfer_custom_impl_Yolo.so:libonnxruntime.so.1:libonnxruntime_providers_cuda.so:"
      "libonnxruntime_providers_shared.so",
      "A linked ONNX Runtime is staged with the providers that stand beside the file it is");
  std::error_code error;
  for (const char* library :
       {"libonnxruntime.so.1", "libonnxruntime_providers_shared.so", "libonnxruntime_providers_cuda.so"})
    expect_equal(
        fs::read_symlink(libraries / library, error).string(),
        fs::canonical(elsewhere / library).string(),
        std::string("What is staged as ") + library + " is the file beside the linked ONNX Runtime");
}

// Two new directories in `parent`, in the order in which a walk of `parent` meets them. The order of a
// directory's entries is the file system's: a case that needs one entry before another asks which is first.
std::pair<fs::path, fs::path> in_walk_order(const fs::path& parent) {
  fs::create_directories(parent / "one");
  fs::create_directories(parent / "two");
  std::vector<fs::path> order;
  for (const fs::directory_entry& entry : fs::directory_iterator(parent))
    order.push_back(entry.path());
  return {order.at(0), order.at(1)};
}

// The walk of the shared-library tree takes the first file named for ONNX Runtime and stops.
void test_the_walk_for_onnxruntime(const fs::path& scratch) {
  const char* const libraries[] = {
      "libonnxruntime.so.1", "libonnxruntime_providers_shared.so", "libonnxruntime_providers_cuda.so"};
  std::error_code error;
  {
    // A file of another name that the walk meets first is not ONNX Runtime.
    const Tree tree(scratch / "walk-other-file-first");
    fs::remove_all(tree.onnxruntime());
    const auto [first, second] = in_walk_order(tree.bin / kSolib);
    touch(first / "libother.so");
    for (const char* library : libraries)
      touch(second / library);
    const Launch started = launch(tree, {tree.recorder.string()});
    const fs::path staged = tree.staged(tree.home / ".hstream", "runtime-lib-path", started.pid);
    expect_equal(
        started.status, 0, "A shared-library tree with another library before ONNX Runtime: " + started.output);
    expect_equal(
        fs::read_symlink(staged / "libonnxruntime.so.1", error).string(),
        fs::canonical(second / "libonnxruntime.so.1").string(),
        "ONNX Runtime is the file of its name, not the first file of the tree");
  }
  {
    // Of two, the one the walk meets first is taken, with the providers beside it.
    const Tree tree(scratch / "walk-two");
    fs::remove_all(tree.onnxruntime());
    const auto [first, second] = in_walk_order(tree.bin / kSolib);
    for (const char* library : libraries) {
      touch(first / library);
      touch(second / library);
    }
    const Launch started = launch(tree, {tree.recorder.string()});
    const fs::path staged = tree.staged(tree.home / ".hstream", "runtime-lib-path", started.pid);
    expect_equal(started.status, 0, "A shared-library tree with ONNX Runtime twice: " + started.output);
    for (const char* library : libraries)
      expect_equal(
          fs::read_symlink(staged / library, error).string(),
          fs::canonical(first / library).string(),
          std::string("Of two, the first ") + library + " the walk meets is staged");
  }
  {
    // One that cannot be examined, a link to nothing, ends the launch when the walk goes on after it: the
    // one that follows is not looked at.
    const Tree tree(scratch / "walk-broken-first");
    fs::remove_all(tree.onnxruntime());
    const auto [first, second] = in_walk_order(tree.bin / kSolib);
    fs::create_symlink(scratch / "walk-broken-first/nothing", first / "libonnxruntime.so.1");
    for (const char* library : libraries)
      touch(second / library);
    const Launch started = launch(tree, {tree.recorder.string()});
    expect_equal(
        started.status, 78, "A shared-library tree whose first ONNX Runtime is a link to nothing ends the launch");
    expect_equal(
        started.output,
        std::string(kRefused) + "INTERNAL: Could not inspect Bazel runtime libraries: No such file or directory\n",
        "The launch says that it could not examine the shared-library tree");
    expect(!started.executed, "... and executes nothing");
  }
}

// A library of the tree that is no plugin: its directory goes on the loader's path, and it is not staged.
void test_a_library_that_is_no_plugin(const fs::path& scratch) {
  const Tree tree(scratch / "support-library");
  const fs::path support = tree.bin / "src/gst-plugins/gst-support/libsupport.so";
  touch(support);
  const Launch started = launch(tree, {tree.recorder.string()});
  const fs::path cache = tree.home / ".hstream";
  const std::vector<std::string> library_path = split(started.value("LD_LIBRARY_PATH"), ':');
  expect(
      std::set<std::string>(library_path.begin(), library_path.end()).count(support.parent_path().string()) == 1,
      "The directory of a library that is no plugin is on the loader's path: " + started.value("LD_LIBRARY_PATH"));
  expect_equal(
      listed(names(tree.staged(cache, "gst-plugin-path", started.pid))),
      "libgstdsxvideoconvert.so:libgsthmplayeranalytics.so:libgstplaytracker.so:libnvdsgst_dsfieldmask.so:"
      "libnvdsgst_videoprep.so",
      "... and the library is not staged as a plugin");
}

// The staging leaves out a file whose own path holds /testutils/ or .runfiles/, wherever in the path it is:
// a tree that itself stands below a directory of such a name stages no plugin and puts no plugin's directory
// on the loader's path. That is what this code did before it was moved, and it is kept.
void test_a_tree_below_a_rejected_name(const fs::path& scratch) {
  for (const char* below : {"testutils", "tool.runfiles"}) {
    const Tree tree(scratch / "below" / below / "case");
    const Launch started = launch(tree, {tree.recorder.string()});
    const fs::path cache = tree.home / ".hstream";
    expect_equal(
        started.status, 0, std::string("A tree below a directory named ") + below + " goes on: " + started.output);
    expect_equal(
        listed(names(tree.staged(cache, "gst-plugin-path", started.pid))),
        "",
        std::string("A tree below a directory named ") + below + " stages no plugin");
    std::vector<std::string> library_path = {tree.staged(cache, "runtime-lib-path", started.pid).string()};
    for (const std::string& directory : deepstream_directories())
      library_path.push_back(directory);
    library_path.push_back((tree.root / "lib/gst-plugins").string());
    library_path.push_back((tree.root / "lib").string());
    expect_equal(
        started.value("LD_LIBRARY_PATH"), join(library_path), "... and no plugin's directory is on the loader's path");
  }
  if (geteuid() != 0) {
    // A rejected subtree is not entered: one that cannot be read does not end the walk. Each plugin's
    // directory holds one of each name, so that whichever the walk meets first, a plugin is still to come.
    const Tree tree(scratch / "closed-subtrees");
    std::vector<fs::path> closed;
    for (const char* plugin :
         {"gst-dsxvideoconvert", "gst-fieldmask", "gst-player-analytics", "gst-playtracker", "gst-videoprep"})
      for (const char* name : {"testutils", "_objs", "_virtual_includes", "closed.runfiles"}) {
        closed.push_back(tree.bin / "src/gst-plugins" / plugin / name);
        fs::create_directories(closed.back());
        fs::permissions(closed.back(), fs::perms::none);
      }
    const Launch started = launch(tree, {tree.recorder.string()});
    for (const fs::path& directory : closed)
      fs::permissions(directory, fs::perms::owner_all);
    expect_equal(started.status, 0, "A tree with subtrees that cannot be read goes on: " + started.output);
    expect_equal(
        listed(names(tree.staged(tree.home / ".hstream", "gst-plugin-path", started.pid))),
        "libgstdsxvideoconvert.so:libgsthmplayeranalytics.so:libgstplaytracker.so:libnvdsgst_dsfieldmask.so:"
        "libnvdsgst_videoprep.so",
        "A rejected subtree is not entered: one that cannot be read does not end the walk");
  }
  {
    // Nor is anything asked about an entry of a rejected name: one that is a link to itself, of which no
    // kind can be read, is passed over like the others. Each plugin's directory holds one of each name.
    const Tree tree(scratch / "rejected-links");
    for (const char* plugin :
         {"gst-dsxvideoconvert", "gst-fieldmask", "gst-player-analytics", "gst-playtracker", "gst-videoprep"})
      for (const char* name : {"testutils", "_objs", "_virtual_includes", "loop.runfiles"}) {
        const fs::path link = tree.bin / "src/gst-plugins" / plugin / name;
        fs::remove_all(link);
        fs::create_symlink(name, link);
      }
    const Launch started = launch(tree, {tree.recorder.string()});
    expect_equal(started.status, 0, "A tree with rejected names that link to themselves goes on: " + started.output);
    expect_equal(
        listed(names(tree.staged(tree.home / ".hstream", "gst-plugin-path", started.pid))),
        "libgstdsxvideoconvert.so:libgsthmplayeranalytics.so:libgstplaytracker.so:libnvdsgst_dsfieldmask.so:"
        "libnvdsgst_videoprep.so",
        "A rejected name is not examined: one whose kind cannot be read does not end the walk");
  }
}

// A start-up that is not given a launch's arguments. None at all is what a program started with an empty
// argument list was given before Linux 5.18; a count without a name and a name without a count are what no
// main is given, and the start-up asks for both before it executes anything. In each it prepares, marks the
// environment, executes nothing and goes on in the process it has.
void test_without_a_command_to_execute(const fs::path& scratch) {
  const std::pair<const char*, const char*> cases[] = {
      {"nothing", "no arguments at all"}, {"count", "a count and no name"}, {"name", "a name and no count"}};
  for (const auto& [given, words] : cases) {
    const Tree tree(scratch / "given" / given);
    Options options;
    options.environment = {{kGiven, given}};
    const Launch started = launch(tree, {tree.recorder.string()}, options);
    const std::string what = std::string("A start-up given ") + words;
    expect_equal(started.status, 0, what + " goes on: " + started.output);
    expect_equal(
        started.output,
        goes_on(started.pid, (tree.home / ".hstream").string()),
        what + " prepares and marks the environment, in the process it has");
    expect(!started.executed, what + " executes nothing");
  }
}

void test_prepares_once(const fs::path& scratch) {
  {
    // The process that prepared the environment is the one that runs again: it prepares nothing.
    const Tree tree(scratch / "own");
    Options options;
    options.environment = {{"HSTREAM_RUNTIME_ENV_READY", "1"}};
    options.own_pid = true;
    const Launch started = launch(tree, {tree.recorder.string(), "--start-up"}, options);
    expect_equal(started.status, 0, "A prepared process goes on");
    expect_equal(started.output, goes_on(started.pid, "(unset)"), "A process that finds its own number prepares nothing");
    expect(!started.executed, "A prepared process is not executed again");
    expect(!fs::exists(tree.home / ".hstream"), "A prepared process chooses no runtime cache");
  }
  {
    // Another process's mark: this one prepares its own environment, and is not executed again.
    const Tree tree(scratch / "inherited");
    const fs::path cache = scratch / "inherited/named-cache";
    Options options;
    options.environment = {
        {"HSTREAM_RUNTIME_ENV_READY", "1"},
        {"HSTREAM_RUNTIME_ENV_PID", "1"},
        {"HSTREAM_RUNTIME_CACHE_DIR", cache.string()}};
    const Launch started = launch(tree, {tree.recorder.string(), "--start-up"}, options);
    expect_equal(started.status, 0, "A process with an inherited mark goes on");
    expect_equal(
        started.output,
        "start-up: goes on\nHSTREAM_RUNTIME_ENV_READY=1\nHSTREAM_RUNTIME_ENV_PID=1\nHSTREAM_RUNTIME_CACHE_DIR=" +
            cache.string() + "/\n",
        "A process with another's mark prepares, and exports the cache it was given, as a directory");
    expect(!started.executed, "A process that finds the mark is not executed again");
    expect(fs::is_directory(cache / "gstreamer-1.0"), "The named runtime cache holds the registry's directory");
    expect(!fs::exists(tree.home / ".hstream"), "A named runtime cache is used in place of the home's");
  }
  {
    // A mark that is set to nothing is a mark: the process prepares, and is not executed again.
    const Tree tree(scratch / "ready-empty");
    Options options;
    options.environment = {{"HSTREAM_RUNTIME_ENV_READY", ""}};
    const Launch started = launch(tree, {tree.recorder.string(), "--start-up"}, options);
    expect_equal(started.status, 0, "A process with a mark set to nothing goes on");
    expect_equal(
        started.output,
        "start-up: goes on\nHSTREAM_RUNTIME_ENV_READY=\nHSTREAM_RUNTIME_ENV_PID=(unset)\nHSTREAM_RUNTIME_CACHE_DIR=" +
            (tree.home / ".hstream").string() + "\n",
        "A mark set to nothing is a mark: the process prepares and names no process");
    expect(!started.executed, "A process with a mark set to nothing is not executed again");
  }
  {
    // Its own number without the mark: the process prepares nothing, marks the environment and is executed
    // again.
    const Tree tree(scratch / "own-number-no-mark");
    Options options;
    options.own_pid = true;
    const Launch started = launch(tree, {tree.recorder.string(), "--start-up"}, options);
    expect_equal(started.status, 0, "A process with its own number and no mark goes on: " + started.output);
    expect(started.executed, "A process that finds its own number and no mark is executed again");
    expect(!fs::exists(tree.home / ".hstream"), "... and has prepared nothing");
    expect_equal(started.value("HSTREAM_RUNTIME_ENV_READY"), "1", "... with the mark");
    expect_equal(started.value("HSTREAM_RUNTIME_ENV_PID"), std::to_string(started.pid), "... and its number");
    expect_equal(started.value("HSTREAM_RUNTIME_CACHE_DIR"), "(unset)", "... and no runtime cache");
  }
}

void test_what_is_executed(const fs::path& scratch) {
  const Tree tree(scratch / "executed");
  const std::string cache = (tree.home / ".hstream").string();
  {
    // A command that cannot be executed again: the launch says so and goes on in the process it has.
    const Launch started = launch(tree, {(scratch / "executed/no-such-command").string(), "--start-up"});
    expect_equal(started.status, 0, "A launch that cannot execute itself again goes on");
    expect_equal(
        started.output,
        "hstream-cli re-exec failed: No such file or directory\n" + goes_on(started.pid, cache),
        "The failed execution is reported and the environment stays marked");
  }
  {
    // A name without a directory is looked for as the shell looks for a command.
    Options options;
    options.environment = {{"PATH", tree.recorder.parent_path().string() + ":/usr/bin:/bin"}};
    const Launch started = launch(tree, {"recorder.sh", "found"}, options);
    expect_equal(started.status, 0, "A launch by its bare name is executed again: " + started.output);
    expect_equal(join(started.arguments), "found", "... the command of that name on the path, with the arguments");
  }
  {
    // A name with a directory is executed as it is: a text file that is no script is not handed to a shell,
    // which is what looking for the name on the path would do with it.
    // The name is relative to where the launch works, so that it is the same wherever the test runs.
    const fs::path text = tree.root / "no-format", ran = scratch / "executed/ran";
    std::ofstream(text) << "echo run-by-a-shell > '" << ran.string() << "'\n";
    fs::permissions(text, fs::perms::owner_all);
    const Launch started = launch(tree, {"./no-format"});
    expect_equal(started.status, 0, "A launch named for a file of no format the kernel knows goes on");
    expect_equal(
        started.output,
        "hstream-cli re-exec failed: Exec format error\n" + goes_on(started.pid, cache),
        "... says so, in the process it has");
    expect(!fs::exists(ran), "... and no shell ran the file");
  }
  {
    // A launch whose name for itself is empty cannot be executed again either. (Linux 5.18 and later give a
    // program that is started with no name at all an empty one: test_without_a_command_to_execute has the
    // start-up that is given none.)
    const Launch started = launch(tree, {""});
    expect_equal(started.status, 0, "A launch with an empty name for itself goes on");
    expect_equal(
        started.output,
        "hstream-cli re-exec failed: No such file or directory\n" + goes_on(started.pid, cache),
        "... prepared and marked, in the process it has");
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
  expect_equal(hm::application::TimeLimitNanoseconds(), uint64_t{0}, "No table was read: no limit");
  const GOptionEntry entry = hm::application::TimeLimitOption();
  expect_equal(std::string(entry.long_name), "time-limit", "The option's long name");
  expect_equal(entry.short_name, 't', "The option's short name");
  expect_equal(entry.flags, 0, "The option's flags");
  expect(entry.arg == G_OPTION_ARG_INT, "NVIDIA's time limit is GLib's integer option");
  expect_equal(std::string(entry.description), "Stop after processing this many seconds of video", "The option's help");
  expect_equal(std::string(entry.arg_description), "N", "The option's argument in the help");

  expect_equal(time_limit({}).nanoseconds, uint64_t{0}, "No option is no limit");
  expect_equal(time_limit({"-t", "5"}).nanoseconds, 5 * second, "-t 5");
  expect_equal(time_limit({"-t", "1"}).nanoseconds, second, "One second is a limit");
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
  if (const char* given = std::getenv(kGiven)) {
    char* none[] = {nullptr};
    if (std::strcmp(given, "nothing") == 0)
      return application(0, none);
    if (std::strcmp(given, "count") == 0)
      return application(1, none);
    return application(0, argv);
  }
  if (std::getenv(kLaunch))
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
  test_ends_the_launch_without_its_libraries(scratch);
  test_staging_over_what_was_left(scratch);
  test_what_the_launch_was_given(scratch);
  test_the_runtime_cache(scratch);
  test_the_registry(scratch);
  test_other_layouts(scratch);
  test_linked_onnxruntime(scratch);
  test_the_walk_for_onnxruntime(scratch);
  test_a_library_that_is_no_plugin(scratch);
  test_a_tree_below_a_rejected_name(scratch);
  test_without_a_command_to_execute(scratch);
  test_prepares_once(scratch);
  test_what_is_executed(scratch);
  if (failures == 0)
    fs::remove_all(scratch);
  std::cout << (failures ? "FAILED" : "PASSED") << ": " << launches << " launches\n";
  return failures ? 1 : 0;
}
