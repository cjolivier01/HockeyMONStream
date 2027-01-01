// ONNX Runtime's event client, when it is on, keeps a store under the home, leaves files in TMPDIR and asks
// for Microsoft's collector nine seconds after the process's first environment. A process that makes its
// sessions through this library has none of that.
//
// The runtime decides once, at a process's first environment, so each way to make that first session has a
// process of its own. Each starts with a home and a TMPDIR of its own and with ORT_DISABLE_TELEMETRY=0, the
// wish to keep the client on, and names a loopback listener of its own as the proxy: a client that is on
// shows there and reaches nothing else.
#include "hstream/src/libs/onnx/OnnxSession.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr unsigned char kIdentityModel[] = {
    0x08, 0x09, 0x3a, 0x58, 0x0a, 0x19, 0x0a, 0x05, 0x69, 0x6e, 0x70, 0x75, 0x74, 0x12, 0x06, 0x6f, 0x75,
    0x74, 0x70, 0x75, 0x74, 0x22, 0x08, 0x49, 0x64, 0x65, 0x6e, 0x74, 0x69, 0x74, 0x79, 0x12, 0x08, 0x69,
    0x64, 0x65, 0x6e, 0x74, 0x69, 0x74, 0x79, 0x5a, 0x17, 0x0a, 0x05, 0x69, 0x6e, 0x70, 0x75, 0x74, 0x12,
    0x0e, 0x0a, 0x0c, 0x08, 0x01, 0x12, 0x08, 0x0a, 0x02, 0x08, 0x01, 0x0a, 0x02, 0x08, 0x02, 0x62, 0x18,
    0x0a, 0x06, 0x6f, 0x75, 0x74, 0x70, 0x75, 0x74, 0x12, 0x0e, 0x0a, 0x0c, 0x08, 0x01, 0x12, 0x08, 0x0a,
    0x02, 0x08, 0x01, 0x0a, 0x02, 0x08, 0x02, 0x42, 0x04, 0x0a, 0x00, 0x10, 0x11,
};

constexpr char kSwitch[] = "ORT_DISABLE_TELEMETRY";

// A client that is on asks for the collector nine seconds after its environment is made (ONNX Runtime 1.30.0
// and 1.32.0), so a session is watched for longer than that.
constexpr int kWatchSeconds = 12;

// The runtime's own reasons to leave its client unmade (1.30.0): thirteen build services' variables and the
// variable of its own tests. A process that had one would show nothing with the switch missing.
constexpr const char* kRuntimeReasonsToStayQuiet[] = {
    "CI",
    "TF_BUILD",
    "GITHUB_ACTIONS",
    "GITLAB_CI",
    "CIRCLECI",
    "TRAVIS",
    "JENKINS_URL",
    "CODEBUILD_BUILD_ID",
    "BUILDKITE",
    "TEAMCITY_VERSION",
    "APPVEYOR",
    "BITBUCKET_BUILD_NUMBER",
    "SYSTEM_TEAMFOUNDATIONCOLLECTIONURI",
    "ORT_RUNNING_UNIT_TESTS",
};

// One write a line: the cases run side by side and share the stream.
bool expect(bool condition, const std::string& name, const std::string& message) {
  if (!condition)
    std::cerr << "FAIL [" + name + "]: " + message + "\n";
  return condition;
}

bool switch_reads_one() {
  const char* value = std::getenv(kSwitch);
  return value != nullptr && std::string(value) == "1";
}

// The names of everything below a directory, on one line; empty for an empty directory. Names alone: the
// store a client makes holds an identifier of the account.
std::string left_under(const std::filesystem::path& directory) {
  std::string names;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(directory))
    names += (names.empty() ? "" : " ") + entry.path().lexically_relative(directory).string();
  return names;
}

// Stands on the loopback where a proxy would. It answers nothing, so whatever asks it gets nowhere.
class Listener {
 public:
  Listener() {
    fd_ = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t size = sizeof(address);
    if (fd_ < 0 || ::bind(fd_, reinterpret_cast<sockaddr*>(&address), size) != 0 || ::listen(fd_, 8) != 0 ||
        ::getsockname(fd_, reinterpret_cast<sockaddr*>(&address), &size) != 0)
      return;
    port_ = ntohs(address.sin_port);
  }
  ~Listener() {
    if (fd_ >= 0)
      ::close(fd_);
  }
  Listener(const Listener&) = delete;
  Listener& operator=(const Listener&) = delete;

  int port() const {
    return port_;
  }

  // The first line of what the first client within the time sends; empty when none comes.
  std::string first_request(int seconds) const {
    if (!readable(fd_, seconds * 1000))
      return {};
    const int client = ::accept(fd_, nullptr, nullptr);
    if (client < 0)
      return "a connection";
    char text[256];
    const ssize_t count = readable(client, 2000) ? ::read(client, text, sizeof(text)) : 0;
    ::close(client);
    const std::string request(text, count > 0 ? static_cast<size_t>(count) : 0);
    const std::string line = request.substr(0, request.find('\r'));
    return line.empty() ? "a connection" : line;
  }

 private:
  static bool readable(int fd, int milliseconds) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    for (;;) {
      const auto left =
          std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
      if (left <= 0)
        return false;
      pollfd waiting{fd, POLLIN, 0};
      if (::poll(&waiting, 1, static_cast<int>(left)) > 0)
        return true;
    }
  }

  int fd_{-1};
  int port_{0};
};

hm::onnx::TensorContract tensor(const char* name) {
  return {name, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, {1, 2}};
}

// One process's first session, made the way the case names, and what the process has left and asked for by
// the end of the watch.
bool first_session_leaves_nothing(const std::string& name, const std::filesystem::path& directory) {
  bool ok = expect(
      switch_reads_one(),
      name,
      "the library must write the switch when it is loaded, over a value that keeps the client on");

  const Listener listener;
  if (!expect(listener.port() != 0, name, "a loopback listener must be made"))
    return false;
  const std::string proxy = "http://127.0.0.1:" + std::to_string(listener.port());
  for (const char* variable : {"http_proxy", "https_proxy", "all_proxy", "HTTP_PROXY", "HTTPS_PROXY", "ALL_PROXY"})
    ::setenv(variable, proxy.c_str(), 1);
  ::unsetenv("no_proxy");
  ::unsetenv("NO_PROXY");
  // Changed again after the load, as a caller of this library could.
  ::setenv(kSwitch, "0", 1);

  absl::StatusOr<std::unique_ptr<hm::onnx::Session>> session = absl::UnknownError("no such case");
  if (name == "bytes") {
    session = hm::onnx::Session::CreateFromBytes(
        kIdentityModel, sizeof(kIdentityModel), {tensor("input")}, {tensor("output")});
  } else if (name == "file") {
    const auto model = directory / "identity.onnx";
    std::ofstream(model, std::ios::binary).write(reinterpret_cast<const char*>(kIdentityModel), sizeof(kIdentityModel));
    session = hm::onnx::Session::Create(model.string(), {tensor("input")}, {tensor("output")});
  }
  if (!session.ok())
    std::cerr << session.status() << '\n';
  if (!expect(session.ok(), name, "the first session must be made"))
    return false;
  const float input[] = {3.25f, -7.5f};
  ok &= expect((*session)->RunFloat("input", {1, 2}, input, 2).ok(), name, "the first session must run");

  ok &= expect(switch_reads_one(), name, "the switch must be written again where the environment is made");
  const std::string request = listener.first_request(kWatchSeconds);
  ok &= expect(request.empty(), name, "nothing may ask the proxy while a session is held; asked: " + request);
  const std::string in_home = left_under(directory / "home");
  ok &= expect(in_home.empty(), name, "nothing may be left under the home; left: " + in_home);
  const std::string in_tmp = left_under(directory / "tmp");
  ok &= expect(in_tmp.empty(), name, "nothing may be left in TMPDIR; left: " + in_tmp);
  return ok;
}

} // namespace

int main(int argc, char** argv) {
  if (argc == 4 && std::string(argv[1]) == "first-session")
    return first_session_leaves_nothing(argv[2], argv[3]) ? 0 : 1;

  const char* given = std::getenv("TEST_TMPDIR");
  std::string made = ((given ? std::filesystem::path(given) : std::filesystem::temp_directory_path()) /
                      "hstream-onnx-telemetry-XXXXXX")
                         .string();
  if (!::mkdtemp(made.data()))
    return 1;
  const std::filesystem::path base = made;

  // The two ways this library makes a session, each as a process's first, side by side.
  std::vector<std::pair<std::string, pid_t>> started;
  for (const char* name : {"bytes", "file"}) {
    const auto directory = base / name;
    std::filesystem::create_directories(directory / "home");
    std::filesystem::create_directories(directory / "tmp");
    const pid_t child = ::fork();
    if (child == 0) {
      ::setenv("HOME", (directory / "home").c_str(), 1);
      ::setenv("TMPDIR", (directory / "tmp").c_str(), 1);
      ::unsetenv("XDG_CACHE_HOME");
      ::setenv(kSwitch, "0", 1);
      for (const char* reason : kRuntimeReasonsToStayQuiet)
        ::unsetenv(reason);
      ::execl("/proc/self/exe", argv[0], "first-session", name, directory.c_str(), static_cast<char*>(nullptr));
      ::_exit(127);
    }
    started.emplace_back(name, child);
  }
  bool ok = true;
  for (const auto& [name, child] : started) {
    int status = 0;
    const bool ended = child > 0 && ::waitpid(child, &status, 0) == child;
    ok &=
        expect(ended && WIFEXITED(status) && WEXITSTATUS(status) == 0, name, "the process of this case must end well");
  }
  std::filesystem::remove_all(base);
  return ok ? 0 : 1;
}
