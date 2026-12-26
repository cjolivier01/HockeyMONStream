// NVIDIA's side of the backend's identity (DeepStreamBackendIdentity.cpp) with a CUDA whose two questions
// about a device are this test's own, and a loader whose answers about the runtime's library it can count.
//
// On an x86 host every CUDA device is a discrete one, and a question that fails is answered as a discrete
// device answers it: not integrated. So what DeviceIsIntegrated makes of CUDA's two answers cannot be told
// there from what it makes of none, and backend_identity_test, which asks the host's device, holds it only
// where the device is integrated. Here cudaGetDevice and cudaGetDeviceProperties are defined by the test. The
// program's own definitions are the ones its objects are linked with, as the select() of
// pipeline_seek_admission_test is, and NVIDIA's side and the identity library are objects of this program. The
// device they describe is what a case sets: an integrated one, a discrete one, one whose properties cannot be
// read, and no current device at all.
//
// The same two answers give the runtime's record its unique id and its name, and a device its name, so those
// are held here to the byte too. The runtime's version is the SDK's own library's: the test asks it as the
// application does.
//
// NVIDIA's side also asks the C library which file the runtime's function is in, and closes the runtime's
// library when it has answered. dladdr and dlclose are the test's own in the same way and hand each question
// on: a case makes the first answer as it does for an address it knows no file for, and counts the second.
#include "BackendIdentity.h"

#include <cuda_runtime_api.h>
#include <dlfcn.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <regex>
#include <string>
#include <vector>

namespace {

// The CUDA of this test: the device the calling thread uses, if it has one, and the devices that exist.
struct Devices {
  bool has_current = false;
  int current = 0;
  std::map<int, cudaDeviceProp> known;
  int current_asked = 0;
  // The devices whose properties were asked for, in order.
  std::vector<int> asked;
};
Devices devices;

// The loader of this test: what dladdr answers, and how often the runtime's library was closed.
struct Loader {
  enum class Address { kAsItIs, kUnknown, kWithoutAFile };
  Address address = Address::kAsItIs;
  // The handle of the runtime's library, which the test holds open from its first question to its end.
  void* runtime = nullptr;
  int closed = 0;
};
Loader loader;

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

std::string listed(const std::vector<int>& values) {
  std::string text;
  for (const int value : values)
    text += (text.empty() ? "" : ", ") + std::to_string(value);
  return "[" + text + "]";
}

cudaDeviceProp device_named(const char* name, int integrated) {
  cudaDeviceProp properties{};
  std::snprintf(properties.name, sizeof properties.name, "%s", name);
  properties.integrated = integrated;
  for (size_t index = 0; index < sizeof properties.uuid.bytes; ++index)
    properties.uuid.bytes[index] = static_cast<char>(index * 17);
  return properties;
}

void set_devices(bool has_current, int current, std::map<int, cudaDeviceProp> known) {
  devices = Devices{};
  devices.has_current = has_current;
  devices.current = current;
  devices.known = std::move(known);
}

// Ones where the frames of the calls that follow will lie, so that a value read there without having been
// written is not zero by chance.
[[gnu::noinline]] void fill_the_stack_below() {
  volatile unsigned char bytes[1 << 16];
  for (size_t index = 0; index < sizeof bytes; ++index)
    bytes[index] = 0xff;
}

void test_integrated() {
  for (const int integrated : {1, 0}) {
    const std::string kind = integrated ? "an integrated device" : "a discrete device";
    set_devices(
        true, 3, {{3, device_named("Device Three", integrated)}, {0, device_named("Device Zero", !integrated)}});
    fill_the_stack_below();
    expect_equal(hm::application::DeviceIsIntegrated(), integrated != 0, kind + " is answered as CUDA describes it");
    expect_equal(devices.current_asked, 1, kind + ": the thread's device is asked for once");
    expect_equal(listed(devices.asked), "[3]", kind + ": the properties asked for are that device's");
  }
  // No device for this thread: the question for it fails and writes nothing. The properties are then asked for
  // of device -1, as they were where these statements stood, which no CUDA has.
  set_devices(false, 0, {{0, device_named("Device Zero", 1)}});
  fill_the_stack_below();
  expect_equal(hm::application::DeviceIsIntegrated(), false, "without a device for the thread the answer is false");
  expect_equal(
      listed(devices.asked), "[-1]", "without a device for the thread the properties asked for are of device -1");
  // A device whose properties cannot be read: nothing is written, and the answer is false whatever the stack holds.
  set_devices(true, 3, {{0, device_named("Device Zero", 1)}});
  fill_the_stack_below();
  expect_equal(
      hm::application::DeviceIsIntegrated(), false, "a device whose properties cannot be read is not integrated");
  expect_equal(listed(devices.asked), "[3]", "a device whose properties cannot be read is asked once");
}

void test_device_name() {
  set_devices(false, 0, {{5, device_named("Device (Five) 5.0", 0)}});
  const auto name = hm::application::DeviceName(5);
  if (expect(name.ok(), "device 5 has a name: " + name.status().ToString()))
    expect_equal(
        *name,
        "Device__Five__5_0",
        "a device's name is CUDA's with every other character than a letter or a digit replaced");
  expect_equal(listed(devices.asked), "[5]", "the device named is the one that was asked for");
  const auto absent = hm::application::DeviceName(6);
  expect(!absent.ok(), "a device CUDA does not have has no name");
  expect(
      std::string(absent.status().message()).rfind("Cannot identify CUDA GPU 6: ", 0) == 0,
      "the refusal names device 6: " + std::string(absent.status().message()));
}

struct Output {
  std::string out;
  std::string err;
};

// What `call` writes to the process's standard output and standard error, through C's streams, C++'s or the
// descriptors themselves.
Output captured(const std::filesystem::path& scratch, const std::function<void()>& call) {
  std::string names[2];
  int kept[2];
  for (int stream = 0; stream < 2; ++stream) {
    names[stream] = (scratch / "identity-XXXXXX").string();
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
  // A stream that the call left failed prints the checks that follow all the same.
  std::cout.clear();
  std::cerr.clear();
  return output;
}

// What the runtime's library answers for its version when this program asks it as the application does, or
// -1 where there is no such library or function. The library stays open: the loader gives NVIDIA's side the
// same handle for the same name, which is how its closing is counted.
long runtime_version_asked_here() {
  loader.runtime = dlopen("libnvds_infer.so", RTLD_NOW | RTLD_LOCAL);
  auto version = loader.runtime ? reinterpret_cast<int (*)()>(dlsym(loader.runtime, "getInferLibVersion")) : nullptr;
  return version ? version() : -1;
}

void test_inference_runtime(const std::filesystem::path& scratch) {
  const long version = runtime_version_asked_here();
  if (!expect(version > 0, "the SDK's inference library answers for its version"))
    return;
  // Device 0 as the test describes it: the record is its unique id in hexadecimal and its name.
  const std::string wanted = "HSTREAM_TENSORRT_RUNTIME version=" + std::to_string(version) +
      " gpu_uuid=00112233445566778899aabbccddeeff gpu_name=Device__Zero_\n";
  set_devices(false, 0, {{0, device_named("Device (Zero)", 0)}, {1, device_named("Device One", 0)}});
  loader.closed = 0;
  int status = -1;
  const Output record = captured(scratch, [&] { status = hm::application::PrintInferenceRuntime(); });
  expect_equal(status, 0, "with device 0 and the runtime the status is 0");
  expect_equal(record.out, wanted, "the record is the runtime's version, device 0's unique id and its name");
  expect_equal(listed(devices.asked), "[0]", "the record's device is device 0");
  std::smatch named;
  if (expect(
          std::regex_match(record.err, named, std::regex("DeepStream TensorRT library: (/[^\n]+)\n")),
          "standard error is one line that names the library's file:\n" + record.err))
    expect(std::filesystem::exists(named[1].str()), "the file it names is there: " + named[1].str());
  expect_equal(loader.closed, 1, "the runtime's library is closed once after the record");
  // An address the loader knows no file for, in dladdr's two ways of saying so: the record is the same, and no
  // line names a file.
  for (const auto address : {Loader::Address::kUnknown, Loader::Address::kWithoutAFile}) {
    const std::string how = address == Loader::Address::kUnknown ? "dladdr failing" : "dladdr naming no file";
    loader.address = address;
    loader.closed = 0;
    status = -1;
    const Output nameless = captured(scratch, [&] { status = hm::application::PrintInferenceRuntime(); });
    loader.address = Loader::Address::kAsItIs;
    expect_equal(status, 0, "with " + how + " the status is 0");
    expect_equal(nameless.out, wanted, "with " + how + " the record is the same");
    expect_equal(nameless.err, "", "with " + how + " nothing is printed on standard error");
    expect_equal(loader.closed, 1, "with " + how + " the runtime's library is closed once");
  }
  // Without device 0 the runtime's identity is refused, whatever other device there is.
  set_devices(true, 1, {{1, device_named("Device One", 0)}});
  loader.closed = 0;
  status = -1;
  const Output refused = captured(scratch, [&] { status = hm::application::PrintInferenceRuntime(); });
  expect_equal(status, 1, "without device 0 the status is 1");
  expect_equal(refused.out, "", "without device 0 nothing is printed on standard output");
  expect_equal(
      refused.err,
      "Cannot inspect DeepStream TensorRT runtime and GPU 0\n",
      "without device 0 the refusal is this line");
  expect_equal(listed(devices.asked), "[0]", "the refusal asked for device 0");
  expect_equal(loader.closed, 1, "the runtime's library is closed once after the refusal");
}

} // namespace

extern "C" {

cudaError_t cudaGetDevice(int* device) {
  ++devices.current_asked;
  if (!devices.has_current)
    return cudaErrorNoDevice;
  *device = devices.current;
  return cudaSuccess;
}

cudaError_t cudaGetDeviceProperties(cudaDeviceProp* properties, int device) {
  devices.asked.push_back(device);
  const auto found = devices.known.find(device);
  if (found == devices.known.end())
    return cudaErrorInvalidDevice;
  *properties = found->second;
  return cudaSuccess;
}

int dladdr(const void* address, Dl_info* information) noexcept {
  static const auto next = reinterpret_cast<int (*)(const void*, Dl_info*)>(dlsym(RTLD_NEXT, "dladdr"));
  if (loader.address == Loader::Address::kUnknown)
    return 0;
  const int found = next(address, information);
  if (found && loader.address == Loader::Address::kWithoutAFile)
    information->dli_fname = nullptr;
  return found;
}

int dlclose(void* handle) noexcept {
  static const auto next = reinterpret_cast<int (*)(void*)>(dlsym(RTLD_NEXT, "dlclose"));
  if (handle == loader.runtime)
    ++loader.closed;
  return next(handle);
}

} // extern "C"

int main() {
  const char* directory = std::getenv("TEST_TMPDIR");
  const std::filesystem::path scratch = std::filesystem::path(directory && *directory ? directory : "/tmp") /
      ("identity-device-" + std::to_string(getpid()));
  std::filesystem::create_directories(scratch / "home");
  // A refusal's text is CUDA's own (cudaGetErrorString), and asking for it starts CUDA: cache and home are the test's.
  setenv("HOME", (scratch / "home").c_str(), 1);
  setenv("CUDA_CACHE_PATH", (scratch / "cuda-cache").c_str(), 1);
  test_integrated();
  test_device_name();
  test_inference_runtime(scratch);
  std::error_code ignored;
  std::filesystem::remove_all(scratch, ignored);
  if (failures) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "backend identity with the test's devices: all checks passed\n";
  return 0;
}
