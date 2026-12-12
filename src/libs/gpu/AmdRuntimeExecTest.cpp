// Runs this binary as a child once per scenario. The child selects and applies
// a runtime and, when that returns, reports the environment it ended up with.
// Every process image that enters main() appends a byte to a counter file, so
// the parent knows how many times the program was executed, not just that it
// finished.
#include "hstream/src/libs/gpu/AmdRuntime.h"

#include <glib.h>
#include <gst/gst.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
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
constexpr char kMarker[] = "HSTREAM_AMD_RUNTIME_PID";
constexpr char kCore[] = "libmigraphx.so.2012000";
constexpr char kSdkCoreContent[] = "the SDK core";

void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}

std::string Value(const char* name) {
  const char* value = std::getenv(name);
  return value ? value : "";
}

void Write(const fs::path& path, const std::string& content) {
  fs::create_directories(path.parent_path());
  std::ofstream(path) << content;
}

std::string GstreamerCore() {
  guint major = 0, minor = 0, micro = 0, nano = 0;
  gst_version(&major, &minor, &micro, &nano);
  return std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(micro);
}

// What the dynamic loader would map for `name`: the first LD_LIBRARY_PATH
// entry that has it, else the installed copy. This test binary links neither
// library, so "--linked" stands in for a program that does.
fs::path Loaded(const std::string& name, const std::string& installed) {
  if (installed.empty())
    return {};
  if (Value("TEST_LOADER_IGNORES_PATH").empty()) {
    const auto search = Value("LD_LIBRARY_PATH");
    for (size_t begin = 0; begin <= search.size() && !search.empty();) {
      const auto end = std::min(search.find(':', begin), search.size());
      const auto candidate = fs::path(search.substr(begin, end - begin)) / name;
      if (fs::is_regular_file(candidate))
        return candidate;
      begin = end + 1;
    }
  }
  return installed;
}

// "--process" selects exactly as a program does. "--linked" supplies what a
// program that links the VA library and MIGraphX would have loaded.
int Child(char** argv) {
  if (const auto entries = Value("TEST_ENTRIES"); !entries.empty())
    std::ofstream(entries, std::ios::app) << 'x';
  std::vector<std::string> notes;
  absl::Status status;
  if (std::strcmp(argv[1], "--process") == 0) {
    fs::path va_plugin;
    status = hm::gpu::UseAmdRuntime(argv, &notes, &va_plugin);
    if (status.ok() && !Value("TEST_CHECK_PLUGIN").empty()) {
      gst_init(nullptr, nullptr);
      const std::string name = Value("TEST_CHECK_PLUGIN");
      status = hm::gpu::RequireAmdGstPlugin(name.c_str(), name == "va" ? va_plugin : fs::path());
      if (status.ok()) {
        auto* plugin = gst_registry_find_plugin(gst_registry_get(), name.c_str());
        std::cout << "module=" << gst_plugin_get_filename(plugin) << '\n';
        gst_object_unref(plugin);
      }
    }
  } else {
    hm::gpu::AmdRuntimeQuery query;
    query.explicit_va = Value("HSTREAM_AMD_VA_RUNTIME");
    query.explicit_migraphx = Value("HSTREAM_AMD_MIGRAPHX_RUNTIME");
    query.cache_root = Value("TEST_CACHE_ROOT");
    query.os_version = "test";
    query.gstreamer_core = GstreamerCore();
    query.library_path = Value("LD_LIBRARY_PATH");
    query.loaded.gstva = Loaded("libgstva-1.0.so.0", Value("TEST_INSTALLED_GSTVA"));
    query.loaded.migraphx_api = Value("TEST_MIGRAPHX_API");
    query.loaded.migraphx_core = Loaded(kCore, Value("TEST_INSTALLED_CORE"));
    status = hm::gpu::ApplyAmdRuntime(query, argv, &notes);
  }
  std::cout << "registry=" << Value("GST_REGISTRY") << "\nversioned=" << Value("GST_REGISTRY_1_0") << "\n";
  std::cout << "ok=" << status.ok() << "\nmarker=" << Value(kMarker) << "\nlibrary=" << Value("LD_LIBRARY_PATH")
            << "\nplugins=" << Value("GST_PLUGIN_PATH_1_0") << "\nlegacy=" << Value("GST_PLUGIN_PATH")
            << "\nargument=" << argv[2] << "\nnotes=";
  for (const auto& note : notes)
    std::cout << note << "; ";
  std::cout << "\nerror=" << status.message() << "\n";
  return 0;
}

using Report = std::map<std::string, std::string>;

// Replaces the environment entirely: nothing inherited can select a runtime.
// `executions` is how many process images must have entered main().
Report Run(
    const std::string& executable,
    const fs::path& root,
    const char* mode,
    std::vector<std::string> environment,
    int executions,
    bool ok = true) {
  const auto entries = root / "entries";
  fs::remove(entries);
  environment.push_back("TEST_ENTRIES=" + entries.string());
  if (std::none_of(
          environment.begin(), environment.end(), [](const auto& value) { return value.rfind("HOME=", 0) == 0; }))
    environment.push_back("HOME=" + root.string());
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
  for (size_t begin = 0; begin < text.size();) {
    const auto end = std::min(text.find('\n', begin), text.size());
    const auto line = text.substr(begin, end - begin);
    const auto equals = line.find('=');
    Check(equals != std::string::npos, "malformed report line: " + line);
    report[line.substr(0, equals)] = line.substr(equals + 1);
    begin = end + 1;
  }
  std::error_code error;
  const auto entered = fs::file_size(entries, error);
  Check(!error, "the child never started: " + text);
  Check(
      entered == static_cast<uintmax_t>(executions),
      "expected " + std::to_string(executions) + " executions, saw " + std::to_string(entered) + ": " + text);
  Check(report["ok"] == (ok ? "1" : "0"), "unexpected status: " + text);
  Check(report["argument"] == "kept argument", "the program arguments were not preserved");
  // Whatever happened, the marker never reaches this program's own children.
  Check(report["marker"].empty(), "the re-execution marker was left in the environment");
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

// Placeholders: no process in this test maps them.
fs::path VaRuntime(const fs::path& prefix) {
  Write(prefix / "lib/libgstva-1.0.so.0", "library");
  Write(prefix / "plugins/libgstva.so", "plugin");
  Write(prefix / "build-info.txt", "GStreamer core: " + GstreamerCore() + "\n");
  return prefix;
}

// A program that links neither library: only the search paths can be judged.
void TestProcess(const std::string& executable, const fs::path& root) {
  const auto runtime = VaRuntime(root / "runtime");
  const auto library = (runtime / "lib").string(), plugins = (runtime / "plugins").string();
  const auto select = "HSTREAM_AMD_VA_RUNTIME=" + runtime.string();

  auto report = Run(executable, root, "--process", {select}, 2);
  Check(report["library"] == library && report["plugins"] == plugins, "the runtime is not first on both paths");

  Check(
      fs::path(report["registry"]).parent_path() == root / ".hstream/gstreamer-1.0",
      "standalone AMD launch used the wrong registry directory");
  Check(
      fs::path(report["registry"]).filename().string().find("registry.hstream.amd.") == 0,
      "standalone AMD launch used a shared registry");
  report = Run(executable, root, "--process", {select, "HSTREAM_RUNTIME_CACHE_DIR=" + (root / "managed").string()}, 2);
  Check(fs::path(report["registry"]).parent_path() == root / "managed/gstreamer-1.0", "ignored managed cache root");
  report = Run(executable, root, "--process", {select, "HOME="}, 2, false);
  Check(report["error"].find("requires HOME") != std::string::npos, "missing HOME must not create a relative registry");
  for (const char* key : {"GST_REGISTRY", "GST_REGISTRY_1_0"}) {
    const auto override = (root / key).string();
    report = Run(executable, root, "--process", {select, std::string(key) + "=" + override}, 2);
    Check(report[std::string(key) == "GST_REGISTRY" ? "registry" : "versioned"] == override, "lost registry override");
  }

  // Existing entries follow the runtime. The legacy plugin variable is carried
  // over because GStreamer ignores it once the versioned one is set.
  report = Run(executable, root, "--process", {select, "LD_LIBRARY_PATH=/opt/a:/opt/b", "GST_PLUGIN_PATH=/legacy"}, 2);
  Check(report["library"] == library + ":/opt/a:/opt/b", "existing library paths were lost or reordered");
  Check(report["plugins"] == plugins + ":/legacy", "the legacy plugin path was not carried over");
  report = Run(executable, root, "--process", {select, "GST_PLUGIN_PATH_1_0=/versioned", "GST_PLUGIN_PATH=/legacy"}, 2);
  Check(report["plugins"] == plugins + ":/versioned", "the versioned plugin path must win over the legacy one");

  // An empty versioned variable is still the one GStreamer reads. A runtime
  // listed only in the legacy variable is therefore not in effect.
  report =
      Run(executable,
          root,
          "--process",
          {select, "LD_LIBRARY_PATH=" + library, "GST_PLUGIN_PATH_1_0=", "GST_PLUGIN_PATH=" + plugins},
          2);
  Check(report["plugins"] == plugins, "an empty versioned plugin path must be replaced, not trusted");

  // Launched through the runtime's own `run` script: nothing to change.
  report =
      Run(executable,
          root,
          "--process",
          {select, "LD_LIBRARY_PATH=/opt/a:" + library, "GST_PLUGIN_PATH_1_0=" + plugins + ":/x"},
          1);
  Check(report["library"] == "/opt/a:" + library, "a supplied runtime's paths must be left as given");
  // The library is not mapped yet; a plugin will load it later through this
  // path. An earlier directory with its own copy would win, so being listed
  // behind it is not enough.
  const auto other = root / "other-copy";
  Write(other / "libgstva-1.0.so.0", "an unpatched copy");
  report =
      Run(executable,
          root,
          "--process",
          {select, "LD_LIBRARY_PATH=" + other.string() + ":" + library, "GST_PLUGIN_PATH_1_0=" + plugins},
          2);
  Check(report["library"] == library + ":" + other.string(), "the runtime must be moved ahead of another copy");
  // Behind a directory that does not have the library, it already leads.
  report = Run(
      executable,
      root,
      "--process",
      {select, "LD_LIBRARY_PATH=" + (root / "unrelated").string() + ":" + library, "GST_PLUGIN_PATH_1_0=" + plugins},
      1);
  // The plugin directory must lead: plugins of one name are taken in order.
  report =
      Run(executable,
          root,
          "--process",
          {select, "LD_LIBRARY_PATH=" + library, "GST_PLUGIN_PATH_1_0=/other:" + plugins},
          2);
  Check(report["plugins"] == plugins + ":/other", "the runtime's plugins must be moved ahead of other plugins");
  Check(report["library"] == library, "a library path that needs no change must be left alone");

  // The scanner records this invalid private module under its basename. The
  // next process reads the same blacklist without rescanning the unchanged
  // file. Both report the exact private copy, even on hosts with a system VA.
  const auto registry = (root / "scanner.bin").string();
  const std::vector<std::string> scanner{
      select, "GST_REGISTRY_1_0=" + registry, "GST_PLUGIN_SYSTEM_PATH_1_0=", "TEST_CHECK_PLUGIN=va"};
  for (int attempt = 0; attempt < 2; ++attempt) {
    report = Run(executable, root, "--process", scanner, 2, false);
    Check(fs::is_regular_file(registry), "scanner failed to write the registry");
    Check(
        report["error"].find("va is blacklisted: " + plugins + "/libgstva.so") != std::string::npos,
        "blacklisted private VA plugin was not diagnosed: " + report["error"]);
  }
  report =
      Run(executable,
          root,
          "--process",
          {"GST_REGISTRY_1_0=" + registry, "GST_PLUGIN_SYSTEM_PATH_1_0=", "TEST_CHECK_PLUGIN=vacant"},
          1,
          false);
  Check(report["error"].find("vacant is missing") != std::string::npos, "missing plugin was not named");

  // An installed dependency can be repaired without changing the plugin's
  // stat data. Reproduce the same cache key by repairing the ELF magic and
  // restoring its modification time. A fresh registry proves the repair.
  const auto probe =
      Run(executable,
          root,
          "--process",
          {"GST_REGISTRY_1_0=" + (root / "discover.bin").string(), "TEST_CHECK_PLUGIN=coreelements"},
          1);
  const auto stage = root / "stale";
  fs::create_directories(stage);
  const fs::path module = stage / "libgstcoreelements.so";
  fs::copy_file(probe.at("module"), module);
  const auto mtime = fs::last_write_time(module);
  const auto magic = [&](char byte) {
    std::fstream file(module, std::ios::binary | std::ios::in | std::ios::out);
    Check(static_cast<bool>(file.put(byte)), "could not change staged ELF magic");
    file.close();
    fs::last_write_time(module, mtime);
  };
  auto isolated = [&](const char* registry_file) {
    return std::vector<std::string>{
        "GST_PLUGIN_PATH_1_0=" + stage.string(),
        "GST_PLUGIN_SYSTEM_PATH_1_0=",
        "GST_REGISTRY_1_0=" + (root / registry_file).string(),
        "TEST_CHECK_PLUGIN=coreelements"};
  };
  magic('x');
  report = Run(executable, root, "--process", isolated("stale.bin"), 1, false);
  Check(report["error"].find("coreelements is blacklisted") != std::string::npos, "scanner missed broken module");
  magic('\x7f');
  report = Run(executable, root, "--process", isolated("stale.bin"), 1, false);
  Check(report["error"].find("coreelements is blacklisted") != std::string::npos, "stale entry must fail by name");
  report = Run(executable, root, "--process", isolated("repaired.bin"), 1);
  Check(fs::equivalent(report["module"], module), "fresh registry did not load repaired staged file");

  // The marker names one process. A child that inherits it, or a program
  // started later with a different runtime, still selects for itself.
  report = Run(executable, root, "--process", {select, std::string(kMarker) + "=1"}, 2);
  Check(report["library"] == library, "an inherited marker suppressed selection");
  const auto second = VaRuntime(root / "second");
  report =
      Run(executable,
          root,
          "--process",
          {"HSTREAM_AMD_VA_RUNTIME=" + second.string(),
           std::string(kMarker) + "=1",
           "LD_LIBRARY_PATH=" + library,
           "GST_PLUGIN_PATH_1_0=" + plugins},
          2);
  Check(report["library"] == (second / "lib").string() + ":" + library, "a later explicit runtime was not selected");
  Check(report["plugins"] == (second / "plugins").string() + ":" + plugins, "a later runtime's plugins did not lead");

  // An unusable explicit runtime stops startup and names the variable.
  report = Run(executable, root, "--process", {"HSTREAM_AMD_VA_RUNTIME=" + (root / "missing").string()}, 1, false);
  Check(report["error"].find("HSTREAM_AMD_VA_RUNTIME") != std::string::npos, "the failure must name the variable");
  Check(report["library"].empty() && report["plugins"].empty(), "a failed selection must not change the process");
  // Run() requires the marker to be gone in every case. Here selection fails
  // before anything is applied, and an inherited marker must still be removed.
  Run(executable,
      root,
      "--process",
      {"HSTREAM_AMD_VA_RUNTIME=" + (root / "missing").string(), std::string(kMarker) + "=1"},
      1,
      false);

  // The re-execution itself fails. One environment string may not exceed 32
  // pages; LD_LIBRARY_PATH is filled to just under that, so adding the
  // runtime's directory makes exec refuse the new image. The program stays in
  // the first one and must find its environment exactly as it was.
  const size_t budget = static_cast<size_t>(::sysconf(_SC_PAGESIZE)) * 32 - 1 - std::strlen("LD_LIBRARY_PATH=") - 8;
  const std::string filler = "/nonexistent/" + std::string(3000, 'a');
  std::string crowded = filler;
  while (crowded.size() + filler.size() + 1 <= budget)
    crowded += ":" + filler;
  if (budget - crowded.size() > 14)
    crowded += ":/nonexistent/" + std::string(budget - crowded.size() - 14, 'b');
  report = Run(executable, root, "--process", {select, "LD_LIBRARY_PATH=" + crowded}, 1, false);
  Check(
      report["error"].find("Cannot re-execute") != std::string::npos,
      "a refused exec must be reported: " + report["error"]);
  Check(
      report["library"] == crowded && report["plugins"].empty(),
      "a failed re-execution must leave the search paths as they were");

  // Nothing installed: the installed plugin is used and the caller is told why.
  const auto empty = root / "empty";
  fs::create_directories(empty / ".hstream");
  report = Run(executable, root, "--process", {"HOME=" + empty.string()}, 1);
  Check(report["library"].empty() && report["notes"].find("none is installed") != std::string::npos, "no runtime");
  report = Run(executable, root, "--process", {}, 1);
  Check(!report["notes"].empty(), "a missing cache location must be explained");

  // The per-user cache, as `make private-amd-gstreamer` lays it out.
  const auto release = OsVersion();
  Check(!release.empty(), "this host's os-release has no VERSION_ID");
  const auto cached = VaRuntime(root / "home/.hstream" / ("gstva-" + release + "-r3"));
  report = Run(executable, root, "--process", {"HOME=" + (root / "home").string()}, 2);
  Check(report["library"] == (cached / "lib").string(), "the cached runtime was missed");
  const auto xdg = VaRuntime(root / "xdg/hstream" / ("gstva-" + release + "-r1"));
  report =
      Run(executable,
          root,
          "--process",
          {"HOME=" + (root / "home").string(), "XDG_CACHE_HOME=" + (root / "xdg").string()},
          2);
  Check(report["library"] == (cached / "lib").string(), "XDG_CACHE_HOME must not redirect shared HStream storage");
  // A cache location spelled with a dot component. The first pass and the
  // re-executed one must agree on the prefix, or the second would report that
  // the runtime it is already running on was lost.
  report = Run(executable, root, "--process", {"HOME=" + (root / "home/.").string()}, 2);
  Check(report["library"] == (cached / "lib").string(), "a cache path with a dot component was not resolved");
  // Paths a launcher wrote through a symlinked prefix name the same runtime.
  fs::create_directory_symlink(runtime, root / "runtime-link");
  report =
      Run(executable,
          root,
          "--process",
          {select,
           "LD_LIBRARY_PATH=" + (root / "runtime-link/lib").string(),
           "GST_PLUGIN_PATH_1_0=" + (root / "runtime-link/plugins").string()},
          1);

  // A runtime outside the cache, started through its own `run` script with no
  // variable naming it. It is usable and already in effect, so it is kept
  // instead of being swapped for the cached one.
  report =
      Run(executable,
          root,
          "--process",
          {"HOME=" + (root / "home").string(), "LD_LIBRARY_PATH=" + library, "GST_PLUGIN_PATH_1_0=" + plugins},
          1);
  Check(report["library"] == library && report["plugins"] == plugins, "a launcher's runtime was replaced");
  Check(report["notes"].empty(), "a runtime in effect needs no explanation");

  // One built for another GStreamer core, in effect the same way. The cached
  // runtime replaces it.
  const auto outdated = root / "outdated";
  Write(outdated / "lib/libgstva-1.0.so.0", "library");
  Write(outdated / "plugins/libgstva.so", "plugin");
  Write(outdated / "build-info.txt", "GStreamer core: 0.0.0\n");
  const auto outdated_library = (outdated / "lib").string();
  report = Run(
      executable, root, "--process", {"HOME=" + (root / "home").string(), "LD_LIBRARY_PATH=" + outdated_library}, 2);
  Check(
      report["library"] == (cached / "lib").string() + ":" + outdated_library,
      "a stale runtime in effect was not replaced by the cached one");
  // With nothing to replace it, startup stops and says why.
  report =
      Run(executable,
          root,
          "--process",
          {"XDG_CACHE_HOME=" + empty.string(), "LD_LIBRARY_PATH=" + outdated_library},
          1,
          false);
  Check(
      report["error"].find("cannot be used") != std::string::npos && report["error"].find("0.0.0") != std::string::npos,
      "a stale runtime in effect must be named with its mismatch");
  Check(report["library"] == outdated_library, "a failed selection must not change the process");
}

// The library really mapped. LD_PRELOAD maps a shared object under the VA
// library's name before main(), so this goes through the loader query that the
// other cases bypass: discovery, selection and re-execution together.
void TestMapped(const std::string& executable, const fs::path& root, const fs::path& fixture) {
  const auto runtime = VaRuntime(root / "mapped-runtime");
  const auto own = runtime / "lib/libgstva-1.0.so.0";
  fs::copy_file(fixture, own, fs::copy_options::overwrite_existing);
  const auto other = root / "mapped-installed/libgstva-1.0.so.0";
  fs::create_directories(other.parent_path());
  fs::copy_file(fixture, other);
  const auto plugins = "GST_PLUGIN_PATH_1_0=" + (runtime / "plugins").string();
  const auto select = "HSTREAM_AMD_VA_RUNTIME=" + runtime.string();

  // The runtime's own library is mapped. LD_LIBRARY_PATH does not name it, so
  // only the mapping can say it is in use.
  auto report = Run(executable, root, "--process", {select, "LD_PRELOAD=" + own.string(), plugins}, 1);
  Check(report["library"].empty(), "a mapped runtime library must need no search path");
  // The same with no variable: the mapping alone identifies the runtime.
  const auto empty = root / "mapped-empty";
  fs::create_directories(empty / "hstream");
  report = Run(
      executable, root, "--process", {"XDG_CACHE_HOME=" + empty.string(), "LD_PRELOAD=" + own.string(), plugins}, 1);
  Check(report["notes"].empty(), "a runtime recognised from its mapping needs no explanation");
  // Another copy is mapped. The runtime is put first and the program
  // re-executes, but a preload outranks the search path: the result is
  // checked and the loss reported.
  report = Run(executable, root, "--process", {select, "LD_PRELOAD=" + other.string(), plugins}, 2, false);
  Check(report["error"].find("still did not get the VA library") != std::string::npos, "a lost mapping must be named");
}

// A program that links both libraries: what the loader mapped is the answer.
void TestLinked(const std::string& executable, const fs::path& root) {
  const auto cache = root / "linked-cache";
  const auto va = VaRuntime(cache / "gstva-test-r1");
  const auto va_library = (va / "lib").string(), va_plugins = (va / "plugins").string();
  // The installed VA library, and another directory that also has a copy.
  const auto installed = root / "usr/lib/libgstva-1.0.so.0";
  Write(installed, "installed");
  const auto elsewhere = root / "elsewhere";
  Write(elsewhere / "libgstva-1.0.so.0", "another copy");

  const auto sdk = root / "sdk";
  Write(sdk / "lib/libmigraphx_c.so.3", "api");
  Write(sdk / "lib/migraphx/lib" / kCore, kSdkCoreContent);
  gchar* digest = g_compute_checksum_for_string(G_CHECKSUM_SHA256, kSdkCoreContent, -1);
  const std::string build_info = "SDK: " + sdk.string() + "\nSDK core: " + (sdk / "lib/migraphx/lib" / kCore).string() +
      "\nSDK core SHA256: " + digest + "\n";
  g_free(digest);
  const auto core = cache / "migraphx-core-r1";
  Write(core / "lib" / kCore, "private core");
  Write(core / "build-info.txt", build_info);
  // The order the core's own launcher uses: private core, then the SDK's
  // MIGraphX libraries, then the SDK.
  const auto core_path =
      (core / "lib").string() + ":" + (sdk / "lib/migraphx/lib").string() + ":" + (sdk / "lib").string();

  const std::vector<std::string> base = {"TEST_CACHE_ROOT=" + cache.string()};
  const auto with = [&base](std::vector<std::string> extra) {
    extra.insert(extra.begin(), base.begin(), base.end());
    return extra;
  };
  const auto gstva = "TEST_INSTALLED_GSTVA=" + installed.string();
  const auto api = "TEST_MIGRAPHX_API=" + (sdk / "lib/libmigraphx_c.so.3").string();
  const auto mgx = "TEST_INSTALLED_CORE=" + (sdk / "lib/migraphx/lib" / kCore).string();

  // Both runtimes are applied in one re-execution: VA leads, the core and its
  // SDK follow, then whatever the caller had.
  auto report = Run(executable, root, "--linked", with({gstva, api, mgx, "LD_LIBRARY_PATH=/opt/a"}), 2);
  Check(report["library"] == va_library + ":" + core_path + ":/opt/a", "the combined library path is wrong");
  Check(report["plugins"] == va_plugins, "the VA plugin path is missing");

  // The runtime is on the path but an earlier directory has its own copy, so
  // the loader took that one. Being listed is not being chosen.
  report = Run(
      executable,
      root,
      "--linked",
      with({gstva, "LD_LIBRARY_PATH=" + elsewhere.string() + ":" + va_library, "GST_PLUGIN_PATH_1_0=" + va_plugins}),
      2);
  Check(report["library"] == va_library + ":" + elsewhere.string(), "the runtime was not moved ahead of another copy");

  // Launched through both launchers, in either order: nothing to change.
  report = Run(
      executable,
      root,
      "--linked",
      with({gstva, api, mgx, "LD_LIBRARY_PATH=" + core_path + ":" + va_library, "GST_PLUGIN_PATH_1_0=" + va_plugins}),
      1);
  Check(report["library"] == core_path + ":" + va_library, "launcher-supplied paths must be left as given");
  // One launcher used, the other not: complete it without disturbing the first.
  report = Run(executable, root, "--linked", with({gstva, api, mgx, "LD_LIBRARY_PATH=" + core_path}), 2);
  Check(report["library"] == va_library + ":" + core_path, "a supplied core must be kept while VA is added");

  // An explicit core, started through that core's own launcher. The loaded
  // core is already the private one; that must not read as a mismatch.
  report =
      Run(executable,
          root,
          "--linked",
          with({api, mgx, "HSTREAM_AMD_MIGRAPHX_RUNTIME=" + core.string(), "LD_LIBRARY_PATH=" + core_path}),
          2);
  Check(report["library"] == va_library + ":" + core_path, "an explicit core rejected its own launcher");

  // A core outside the cache, started through its own launcher with no
  // variable naming it. It is kept, not swapped for the cached one, and the
  // VA runtime is added in front of it.
  const auto custom = root / "custom-core";
  Write(custom / "lib" / kCore, "private core");
  Write(custom / "build-info.txt", build_info);
  const auto custom_path =
      (custom / "lib").string() + ":" + (sdk / "lib/migraphx/lib").string() + ":" + (sdk / "lib").string();
  report = Run(executable, root, "--linked", with({gstva, api, mgx, "LD_LIBRARY_PATH=" + custom_path}), 2);
  Check(report["library"] == va_library + ":" + custom_path, "a launcher's core was replaced by the cached one");
  // With no cache at all it is still the core in use: nothing to change.
  report =
      Run(executable,
          root,
          "--linked",
          {"TEST_CACHE_ROOT=" + (root / "no-cache").string(), api, mgx, "LD_LIBRARY_PATH=" + custom_path},
          1);
  Check(report["library"] == custom_path, "a launcher's core outside the cache must be left as given");

  // A program that does not load MIGraphX never gets a core.
  report = Run(executable, root, "--linked", with({gstva}), 2);
  Check(report["library"] == va_library, "a program without MIGraphX was given a core");

  // The paths were put first and the loader still chose something else, as a
  // DT_RPATH or a setuid loader would cause. Say so instead of running on.
  report = Run(executable, root, "--linked", with({gstva, "TEST_LOADER_IGNORES_PATH=1"}), 2, false);
  Check(report["error"].find("still did not get the VA library") != std::string::npos, "a lost runtime must be named");
  report = Run(executable, root, "--linked", with({api, mgx, "TEST_LOADER_IGNORES_PATH=1"}), 2, false);
  Check(report["error"].find("the MIGraphX core") != std::string::npos, "a lost core must be named");

  // Started through the launcher of a core whose SDK has since changed. That
  // core is mapped and nothing usable replaces it: stop, do not run with it.
  const auto stale_cache = root / "stale-cache";
  const auto stale = stale_cache / "migraphx-core-r1";
  Write(stale / "lib" / kCore, "private core");
  Write(stale / "build-info.txt", "SDK: " + sdk.string() + "\nSDK core SHA256: 0000\n");
  report =
      Run(executable,
          root,
          "--linked",
          {"TEST_CACHE_ROOT=" + stale_cache.string(), api, mgx, "LD_LIBRARY_PATH=" + (stale / "lib").string()},
          1,
          false);
  Check(report["error"].find("cannot be used") != std::string::npos, "a mapped stale core must stop startup");
  Check(report["library"] == (stale / "lib").string(), "a failed selection must not change the process");

  // An explicit core for another SDK stops startup and names the variable.
  Write(root / "other/lib/libmigraphx_c.so.3", "api");
  Write(root / "other/lib/migraphx/lib" / kCore, kSdkCoreContent);
  report =
      Run(executable,
          root,
          "--linked",
          with(
              {"TEST_MIGRAPHX_API=" + (root / "other/lib/libmigraphx_c.so.3").string(),
               "TEST_INSTALLED_CORE=" + (root / "other/lib/migraphx/lib" / kCore).string(),
               "HSTREAM_AMD_MIGRAPHX_RUNTIME=" + core.string()}),
          1,
          false);
  Check(report["error"].find("HSTREAM_AMD_MIGRAPHX_RUNTIME") != std::string::npos, "the failure must name it");
  Check(report["library"].empty(), "a failed selection must not change the process");
}
} // namespace

int main(int argc, char** argv) {
  if (argc == 3 && (std::strcmp(argv[1], "--process") == 0 || std::strcmp(argv[1], "--linked") == 0))
    return Child(argv);
  if (argc != 2) {
    std::cerr << "usage: amd_runtime_exec_test FIXTURE_SHARED_OBJECT\n";
    return 2;
  }
  char directory[] = "/tmp/hstream-amd-runtime-exec-XXXXXX";
  if (!::mkdtemp(directory)) {
    std::cerr << "Cannot create a temporary directory\n";
    return 1;
  }
  // Selections are reported as the filesystem resolves them.
  const fs::path root = fs::canonical(directory);
  int result = 0;
  try {
    std::error_code error;
    const auto executable = fs::read_symlink("/proc/self/exe", error).string();
    Check(!error, "cannot resolve the test executable");
    const auto fixture = fs::canonical(argv[1]);
    TestProcess(executable, root);
    TestMapped(executable, root, fixture);
    TestLinked(executable, root);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    result = 1;
  }
  std::error_code ignored;
  fs::remove_all(root, ignored);
  return result;
}
