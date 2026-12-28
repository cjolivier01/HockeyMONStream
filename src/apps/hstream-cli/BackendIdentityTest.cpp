// NVIDIA's side of the backend's identity (DeepStreamBackendIdentity.cpp), linked without the
// application: the version text, the inference runtime's text and its status, a device's name, the path of
// an engine for it, and whether the device is integrated.
//
// It runs on a host with a CUDA device and on one without. What a device answers is compared with what
// CUDA, the identity library and the runtime's library answer when they are asked directly, so the test
// holds on any device.
//
// The runtime's identity is asked in a child of this program, as a launch asks it: once, in a process that
// then ends. Its refusal has two halves, and a host with the SDK reaches only the device's. For the other the
// child is given a library path that holds, under the runtime's name, a shared object without the runtime's
// function, and then a file that is no shared object: argv[1] is that shared object.
//
// Whether the device is integrated is asked in a child too, one that CUDA gives no device: the answer is
// then false, whatever the stack holds where the device's properties would have been written.
//
// CUDA keeps a cache of compiled kernels under the account's home unless it is told where. This program and
// its children are told, and are given a home, both under the test's own directory.
#include "BackendIdentity.h"

#include "hstream/src/apps/apps-common/deepstream_app_version.h"
#include "hstream/src/libs/common/TensorRtGpuIdentity.h"

#include <cuda_runtime_api.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

#include "nvds_version.h"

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

struct Output {
  std::string out;
  std::string err;
};

// What `call` writes to the process's standard output and standard error, through C's streams, C++'s or
// the descriptors themselves.
Output captured(const std::function<void()>& call) {
  const char* directory = std::getenv("TEST_TMPDIR");
  std::string names[2];
  int kept[2];
  for (int stream = 0; stream < 2; ++stream) {
    names[stream] = std::string(directory && *directory ? directory : "/tmp") + "/identity-XXXXXX";
    const int file = mkstemp(names[stream].data());
    if (file < 0) {
      std::perror("mkstemp");
      std::exit(2);
    }
    std::cout.flush();
    std::cerr.flush();
    std::fflush(nullptr);
    kept[stream] = dup(stream + 1);
    dup2(file, stream + 1);
    close(file);
  }
  call();
  Output output;
  for (int stream = 0; stream < 2; ++stream) {
    std::cout.flush();
    std::cerr.flush();
    std::fflush(nullptr);
    dup2(kept[stream], stream + 1);
    close(kept[stream]);
    std::string& text = stream == 0 ? output.out : output.err;
    if (FILE* file = std::fopen(names[stream].c_str(), "r")) {
      char buffer[4096];
      for (size_t count; (count = std::fread(buffer, 1, sizeof buffer, file)) > 0;)
        text.append(buffer, count);
      std::fclose(file);
    }
    unlink(names[stream].c_str());
  }
  return output;
}

std::vector<std::string> lines_of(const std::string& text) {
  std::vector<std::string> lines;
  std::stringstream stream(text);
  for (std::string line; std::getline(stream, line);)
    lines.push_back(line);
  return lines;
}

void test_engine_path() {
  expect_equal(
      hm::application::EnginePath("/models/detector_{gpu}_fp16.engine", "NVIDIA_GeForce_RTX_4090"),
      "/models/detector_NVIDIA_GeForce_RTX_4090_fp16.engine",
      "the device's name stands where {gpu} stood");
  expect_equal(
      hm::application::EnginePath("{gpu}/detector_{gpu}.engine", "Orin"),
      "Orin/detector_Orin.engine",
      "every {gpu} is replaced");
  expect_equal(
      hm::application::EnginePath("/models/detector.engine", "Orin"),
      "/models/detector.engine",
      "a path without {gpu} is the same file for every device");
  expect_equal(
      hm::application::EnginePath("a_{gpu}_b", "x{gpu}y"), "a_x{gpu}y_b", "a name is put in once and not read again");
}

void test_version() {
  // What --help says the program is: the sample application's words, as the application's own file had them.
  expect_equal(std::string(hm::application::OptionsSummary()), "Nvidia DeepStream Demo", "the summary --help prints");
  const Output plain = captured([] { hm::application::PrintVersion(false); });
  const Output all = captured([] { hm::application::PrintVersion(true); });
  unsigned major = 0;
  unsigned minor = 0;
  nvds_version(&major, &minor);
  const auto lines = lines_of(plain.out);
  if (expect_equal(lines.size(), 2u, "--version prints two lines")) {
    expect_equal(
        lines[0],
        "deepstream-app version " + std::to_string(NVDS_APP_VERSION_MAJOR) + "." +
            std::to_string(NVDS_APP_VERSION_MINOR) + "." + std::to_string(NVDS_APP_VERSION_MICRO),
        "the application's version comes first");
    expect(
        std::regex_match(
            lines[1],
            std::regex("DeepStreamSDK " + std::to_string(major) + "\\." + std::to_string(minor) + "\\.[0-9]+")),
        "the SDK's version comes second: " + lines[1]);
  }
  expect_equal(plain.err, "", "--version prints nothing on standard error");
  if (expect(
          all.out.size() > plain.out.size() && all.out.compare(0, plain.out.size(), plain.out) == 0,
          "--version-all begins with what --version prints and goes on:\n" + all.out)) {
    const std::string more = all.out.substr(plain.out.size());
    expect(more.find("CUDA Runtime Version") != std::string::npos, "--version-all names the CUDA runtime:\n" + more);
    expect(more.find("TensorRT Version: ") != std::string::npos, "--version-all names TensorRT:\n" + more);
    expect(more.find("deepstream-app version") == std::string::npos, "the application's version is printed once");
  }
}

void test_device_name() {
  for (unsigned device : {0u, 7u}) {
    const auto name = hm::application::DeviceName(device);
    const auto wanted = hm::inference::TensorRtGpuName(device);
    const std::string which = "device " + std::to_string(device);
    if (!expect_equal(name.ok(), wanted.ok(), which + " has a name exactly when the identity library gives one"))
      continue;
    if (name.ok()) {
      expect_equal(*name, *wanted, which + "'s name is the identity library's");
      expect(
          std::regex_match(*name, std::regex("[A-Za-z0-9_]+")), which + "'s name can stand in a file name: " + *name);
    } else {
      expect_equal(name.status().ToString(), wanted.status().ToString(), which + " is refused in the library's words");
      expect(
          std::string(name.status().message()).find("GPU " + std::to_string(device)) != std::string::npos,
          "the refusal names " + which + ": " + std::string(name.status().message()));
    }
  }
}

std::string read_file(const std::filesystem::path& path) {
  std::ifstream file(path);
  std::stringstream text;
  text << file.rdbuf();
  return text.str();
}

// How a child ended and what it printed.
struct Child {
  bool ended = false;
  int status = -1;
  Output output;
};

const char* const kInferenceRuntime = "--inference-runtime";
const char* const kDeviceIntegrated = "--device-integrated";

// The longest one child may take. The whole test takes a fraction of it, on the Jetson too. A child that has
// not ended by then is taken for one that hangs: the test stops there, with what the child had printed.
const int kChildSeconds = 30;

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

// One question in a child of this program, as a launch asks it: once, in a process that then ends. `question`
// is kInferenceRuntime for PrintInferenceRuntime or kDeviceIntegrated for DeviceIsIntegrated. With
// `libraries`, that directory is searched for libraries before every other; with `no_devices`, CUDA is told
// to use none.
Child asked_in_a_child(
    const char* question,
    const std::filesystem::path& scratch,
    const std::string& libraries,
    bool no_devices = false) {
  namespace fs = std::filesystem;
  fs::create_directories(scratch);
  const fs::path out = scratch / "out", err = scratch / "err";
  const char* inherited = std::getenv("LD_LIBRARY_PATH");
  const std::string path = libraries + (inherited && *inherited ? std::string(":") + inherited : "");
  std::cout.flush();
  std::cerr.flush();
  const pid_t child = fork();
  if (child == 0) {
    if (!libraries.empty())
      setenv("LD_LIBRARY_PATH", path.c_str(), 1);
    if (no_devices)
      setenv("CUDA_VISIBLE_DEVICES", "", 1);
    if (!std::freopen(out.c_str(), "w", stdout) || !std::freopen(err.c_str(), "w", stderr))
      _exit(125);
    execl("/proc/self/exe", "backend_identity_test", question, static_cast<char*>(nullptr));
    _exit(127);
  }
  Child answer;
  int status = 0;
  const Wait waited = child > 0 ? wait_for(child, kChildSeconds, &status) : Wait::kLost;
  answer.ended = waited == Wait::kEnded && WIFEXITED(status) && WEXITSTATUS(status) < 125;
  if (answer.ended)
    answer.status = WEXITSTATUS(status);
  answer.output.out = read_file(out);
  answer.output.err = read_file(err);
  if (waited == Wait::kLimit) {
    // Every child after this one would wait as long: the test ends here.
    std::cerr << "FAILED: the child asked " << question << " ends within " << kChildSeconds << " s\n"
              << "--- its standard output\n"
              << answer.output.out << "--- its standard error\n"
              << answer.output.err << "---\n";
    std::exit(1);
  }
  return answer;
}

// Ones where the frames of the calls that follow will lie, so that a value read there without having been
// written is not zero by chance.
[[gnu::noinline]] void fill_the_stack_below() {
  volatile unsigned char bytes[1 << 16];
  for (size_t index = 0; index < sizeof bytes; ++index)
    bytes[index] = 0xff;
}

// The child's side of kDeviceIntegrated.
int print_device_integrated() {
  fill_the_stack_below();
  const bool integrated = hm::application::DeviceIsIntegrated();
  std::cout << "integrated=" << (integrated ? 1 : 0) << '\n';
  return 0;
}

void test_integrated(const std::filesystem::path& scratch) {
  // Without a device the query for its properties writes nothing: the answer is false, and not what the
  // stack holds.
  const Child none = asked_in_a_child(kDeviceIntegrated, scratch / "integrated-none", "", /*no_devices=*/true);
  if (expect(none.ended && none.status == 0, "with CUDA told to use no device the question ends by itself"))
    expect_equal(none.output.out, "integrated=0\n", "with CUDA told to use no device the device is not integrated");
  int current = -1;
  cudaDeviceProp properties{};
  if (cudaGetDevice(&current) != cudaSuccess || cudaGetDeviceProperties(&properties, current) != cudaSuccess) {
    std::cout << "no CUDA device: whether one is integrated was asked only of none\n";
    return;
  }
  expect_equal(
      hm::application::DeviceIsIntegrated(),
      properties.integrated != 0,
      "the device is integrated exactly when CUDA says so");
  // The same in a child whose stack holds ones where the properties are written.
  const Child host = asked_in_a_child(kDeviceIntegrated, scratch / "integrated-host", "");
  if (expect(host.ended && host.status == 0, "the question ends by itself"))
    expect_equal(
        host.output.out,
        std::string("integrated=") + (properties.integrated ? "1" : "0") + "\n",
        "asked once in a process, the device is integrated exactly when CUDA says so");
  std::cout << "device " << current << " (" << properties.name << ") integrated=" << properties.integrated << '\n';
}

// What the runtime's library answers for its version when this program asks it as the application does, or
// -1 where there is no such library or function.
long runtime_version_asked_here() {
  void* library = dlopen("libnvds_infer.so", RTLD_NOW | RTLD_LOCAL);
  auto version = library ? reinterpret_cast<int (*)()>(dlsym(library, "getInferLibVersion")) : nullptr;
  return version ? version() : -1;
}

const char* const kRefusal = "Cannot inspect DeepStream TensorRT runtime and GPU 0\n";

void test_inference_runtime(const std::filesystem::path& scratch) {
  // The device's half of the refusal, on any host: CUDA told to use no device.
  const Child none = asked_in_a_child(kInferenceRuntime, scratch / "none", "", /*no_devices=*/true);
  if (expect(none.ended, "with CUDA told to use no device the runtime's identity ends by itself")) {
    expect_equal(none.status, 1, "with CUDA told to use no device the status is 1");
    expect_equal(none.output.out, "", "and nothing is printed on standard output");
    expect_equal(none.output.err, kRefusal, "and the refusal is this line");
  }
  cudaDeviceProp device{};
  const bool has_device = cudaGetDeviceProperties(&device, 0) == cudaSuccess;
  const Child runtime = asked_in_a_child(kInferenceRuntime, scratch / "host", "");
  if (!expect(runtime.ended, "the runtime's identity ends by itself"))
    return;
  const Output& output = runtime.output;
  if (!has_device) {
    expect_equal(runtime.status, 1, "without device 0 the status is 1");
    expect_equal(output.out, "", "and nothing is printed on standard output");
    expect_equal(output.err, kRefusal, "and the refusal is this line");
    std::cout << "no CUDA device: the runtime's refusal was checked\n";
    return;
  }
  expect_equal(runtime.status, 0, "with device 0 and the runtime the status is 0");
  std::string id;
  const char* hex = "0123456789abcdef";
  for (unsigned char byte : device.uuid.bytes) {
    id += hex[byte >> 4];
    id += hex[byte & 15];
  }
  const auto name = hm::inference::TensorRtGpuName(0);
  std::smatch match;
  if (expect(
          std::regex_match(
              output.out,
              match,
              std::regex(
                  "HSTREAM_TENSORRT_RUNTIME version=([0-9]+) gpu_uuid=([0-9a-f]{32}) gpu_name=([A-Za-z0-9_]+)\n")),
          "the record is one line of three fields:\n" + output.out)) {
    expect_equal(std::stol(match[1].str()), runtime_version_asked_here(), "the version is the runtime library's");
    expect_equal(match[2].str(), id, "the unique id is CUDA's for device 0");
    expect_equal(match[3].str(), name.ok() ? *name : std::string(), "the name is device 0's");
  }
  std::smatch named;
  if (expect(
          std::regex_match(output.err, named, std::regex("DeepStream TensorRT library: (/[^\n]+)\n")),
          "standard error is one line that names the library's file:\n" + output.err))
    expect(std::filesystem::exists(named[1].str()), "the file it names is there: " + named[1].str());
}

// The refusal's other half: the runtime's library is found and lacks the function, or is not loaded at all.
// A process reads its library path when it starts, which is one more reason to ask in a child.
void test_inference_runtime_without_library(const std::filesystem::path& scratch, const std::string& empty_library) {
  namespace fs = std::filesystem;
  for (const bool loads : {true, false}) {
    const std::string which = loads ? "a library without the function" : "a file that is no library";
    const fs::path libraries = scratch / (loads ? "loads" : "refused");
    fs::create_directories(libraries);
    if (loads) {
      fs::copy_file(empty_library, libraries / "libnvds_infer.so", fs::copy_options::overwrite_existing);
    } else {
      std::ofstream(libraries / "libnvds_infer.so") << "not a shared object\n";
    }
    const Child runtime = asked_in_a_child(kInferenceRuntime, libraries / "answer", libraries.string());
    if (!expect(runtime.ended, which + ": the child ends by itself"))
      continue;
    expect_equal(runtime.status, 1, which + ": the status is 1");
    expect_equal(runtime.output.out, "", which + ": nothing on standard output");
    expect_equal(runtime.output.err, kRefusal, which + ": the refusal is this line");
  }
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc == 2 && std::string(argv[1]) == kInferenceRuntime)
    return hm::application::PrintInferenceRuntime();
  if (argc == 2 && std::string(argv[1]) == kDeviceIntegrated)
    return print_device_integrated();
  if (argc != 2) {
    std::cerr << "expected the path of a shared object without the runtime's function\n";
    return 2;
  }
  const char* directory = std::getenv("TEST_TMPDIR");
  const std::filesystem::path scratch = std::filesystem::path(directory && *directory ? directory : "/tmp") /
      ("identity-runtime-" + std::to_string(getpid()));
  // Before the first question to CUDA, for this process and for the children it starts.
  std::filesystem::create_directories(scratch / "home");
  setenv("HOME", (scratch / "home").c_str(), 1);
  setenv("CUDA_CACHE_PATH", (scratch / "cuda-cache").c_str(), 1);
  test_engine_path();
  test_version();
  test_device_name();
  test_integrated(scratch);
  test_inference_runtime(scratch);
  test_inference_runtime_without_library(scratch, argv[1]);
  std::error_code ignored;
  std::filesystem::remove_all(scratch, ignored);
  if (failures) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "backend identity: all checks passed\n";
  return 0;
}
