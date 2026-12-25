#include "hstream/src/libs/camera/AutoFocus.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

std::string contents(const fs::path& path) {
  std::ifstream file(path);
  return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

bool fails_with(const absl::Status& status, const char* message) {
  return status.code() == absl::StatusCode::kInternal && status.message() == message;
}

} // namespace

// The lens is moved by the `i2cset` program and the picture comes from a Jetson CSI camera behind
// `nvarguscamerasrc`. The test stands in for both, so that no host writes to a bus or opens a camera, a Jetson
// included: its own program is the only `i2cset` on PATH, and GStreamer is given a directory with no plugin in it.
int main() {
  const char* scratch = std::getenv("TEST_TMPDIR");
  std::string made =
      (scratch && *scratch ? std::string(scratch) : fs::temp_directory_path().string()) + "/auto-focus-test-XXXXXX";
  if (!mkdtemp(made.data())) {
    std::cerr << "FAIL: cannot make a scratch directory\n";
    return 1;
  }
  const fs::path directory = made;
  const fs::path log = directory / "i2cset.log";
  fs::create_directory(directory / "plugins");
  {
    std::ofstream tool(directory / "i2cset");
    // It writes down what it was asked, and fails for the one bus the test names.
    tool << "#!/bin/sh\necho \"$*\" >> \"$0.log\"\n[ \"$2\" != \"$I2CSET_FAIL_BUS\" ]\n";
  }
  fs::permissions(directory / "i2cset", fs::perms::owner_all);
  setenv("PATH", directory.c_str(), 1);
  setenv("GST_PLUGIN_SYSTEM_PATH_1_0", (directory / "plugins").c_str(), 1);
  setenv("GST_PLUGIN_PATH_1_0", (directory / "plugins").c_str(), 1);
  setenv("GST_REGISTRY_1_0", (directory / "registry.bin").c_str(), 1);

  const hm::camera::CameraConnection first{
      .sensor_id = 3, .i2c_bus = 250, .width = 1920, .height = 1080, .fps_n = 30, .fps_d = 1};
  hm::camera::CameraConnection second = first;
  second.sensor_id = 4;
  second.i2c_bus = 251;
  // Focus value 10, where a sweep begins, is the two bytes 0 and 160 at the lens driver's address.
  const std::string first_move = "-y 250 0xC 0 160\n";
  const std::string second_move = "-y 251 0xC 0 160\n";

  bool ok = true;

  // No camera: nothing is run.
  ok &= expect(hm::camera::auto_focus_cameras({}, /*verbose=*/false, /*force=*/true).ok(), "No camera must be success");
  ok &= expect(!fs::exists(log), "No camera must move no lens");

  // The lens moves to where the sweep begins, and a camera that then does not open is an error that says so.
  ok &= expect(
      fails_with(hm::camera::auto_focus_cameras({first}, /*verbose=*/false, /*force=*/true), "Unable to open camera"),
      "A camera that does not open must fail by name");
  ok &= expect(contents(log) == first_move, "The lens must be sent to the start of the sweep on the camera's bus");

  // The first camera's lens does not move and the second camera does not open. Each fails by its own name, the
  // second still gets its turn, and the first failure is the one reported.
  setenv("I2CSET_FAIL_BUS", "250", 1);
  ok &= expect(
      fails_with(
          hm::camera::auto_focus_cameras({first, second}, /*verbose=*/false, /*force=*/true), "Could not focus camera"),
      "The first camera's failure must be the one reported, by name");
  ok &= expect(
      contents(log) == first_move + first_move + second_move, "A failure must not keep the next camera from its turn");

  std::error_code ignored;
  fs::remove_all(directory, ignored);
  if (!ok)
    return 1;
  std::cout << "AutoFocusTest passed\n";
  return 0;
}
