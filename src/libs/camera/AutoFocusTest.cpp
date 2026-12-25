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

// What the stand-in writes down for one move of the lens on `bus` to focus value 10, where a sweep and a search
// for the bus both begin: the two bytes 0 and 160 at the lens driver's address.
std::string move(int bus) {
  return "-y " + std::to_string(bus) + " 0xC 0 160\n";
}

std::string moves(int first_bus, int last_bus) {
  std::string all;
  for (int bus = first_bus; bus <= last_bus; ++bus)
    all += move(bus);
  return all;
}

// Which buses have a lens that answers: the stand-in fails for every other one.
void lenses(const char* buses) {
  setenv("LENSES", buses, 1);
}

} // namespace

// The lens is moved by the `i2cset` program and the picture comes from a Jetson CSI camera behind
// `nvarguscamerasrc`. The test stands in for both, so that no host writes to a bus or opens a camera, a Jetson
// included: its own program is the only `i2cset` on PATH, and GStreamer is given a directory with no plugin in
// it, so that the camera's pipeline cannot be made at all. What the library does with the plugins of a host
// that has no such camera, and what a sweep over pictures writes to the lens, are not held here.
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
    // It writes down what it was asked, and succeeds for the buses the test says have a lens.
    tool << "#!/bin/sh\necho \"$*\" >> \"$0.log\"\ncase \"$LENSES\" in *\" $2 \"*) exit 0 ;; esac\nexit 1\n";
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
  // A camera whose bus is not known is given -1, and the library looks for the bus.
  hm::camera::CameraConnection searched = first;
  searched.sensor_id = 5;
  searched.i2c_bus = -1;
  hm::camera::CameraConnection found = searched;
  found.i2c_bus = 250;

  bool ok = true;
  std::string written;

  // No camera: nothing is run.
  ok &= expect(hm::camera::auto_focus_cameras({}, /*verbose=*/false, /*force=*/true).ok(), "No camera must be success");
  ok &= expect(!fs::exists(log), "No camera must move no lens");

  // The lens moves to where the sweep begins, and a camera that then does not open is an error that says so.
  lenses(" 250 251 ");
  ok &= expect(
      fails_with(hm::camera::auto_focus_cameras({first}, /*verbose=*/false, /*force=*/true), "Unable to open camera"),
      "A camera that does not open must fail by name");
  written += move(250);
  ok &= expect(contents(log) == written, "The lens must be sent to the start of the sweep on the camera's bus");

  // The first camera's lens does not move and the second camera does not open. Each fails by its own name, the
  // second still gets its turn, and the first failure is the one reported.
  lenses(" 251 ");
  ok &= expect(
      fails_with(
          hm::camera::auto_focus_cameras({first, second}, /*verbose=*/false, /*force=*/true), "Could not focus camera"),
      "The first camera's failure must be the one reported, by name");
  written += move(250) + move(251);
  ok &= expect(contents(log) == written, "A failure must not keep the next camera from its turn");

  // A failure is not remembered: asked again without force, the camera is tried again.
  lenses(" 250 251 ");
  ok &= expect(
      fails_with(hm::camera::auto_focus_cameras({first}, /*verbose=*/false, /*force=*/false), "Unable to open camera"),
      "A camera that failed must fail again when asked without force");
  written += move(250);
  ok &= expect(contents(log) == written, "A camera that failed must be tried again when asked without force");

  // Without a bus the library tries each in turn and is content with the first whose lens answers. That is a
  // success, though no picture was looked at.
  lenses(" 2 ");
  ok &= expect(
      hm::camera::auto_focus_cameras({searched}, /*verbose=*/false, /*force=*/false).ok(),
      "A camera without a bus must be content with the first bus that answers");
  written += moves(0, 2);
  ok &= expect(contents(log) == written, "The search for a bus must begin at bus 0 and stop at the one that answers");

  // A success is remembered: asked again without force, nothing is run.
  ok &= expect(
      hm::camera::auto_focus_cameras({searched}, /*verbose=*/false, /*force=*/false).ok(),
      "A camera that was focused must be success when asked again");
  ok &= expect(contents(log) == written, "A camera that was focused must not be focused again without force");

  // Force focuses it again.
  ok &= expect(
      hm::camera::auto_focus_cameras({searched}, /*verbose=*/false, /*force=*/true).ok(),
      "A forced focus of a camera that was focused must be success");
  written += moves(0, 2);
  ok &= expect(contents(log) == written, "Force must focus a camera that was focused again");

  // What is remembered is the camera on the bus it was given with: on another bus it is focused anew.
  lenses(" 2 250 ");
  ok &= expect(
      fails_with(hm::camera::auto_focus_cameras({found}, /*verbose=*/false, /*force=*/false), "Unable to open camera"),
      "A camera that was focused under another bus must be focused anew");
  written += move(250);
  ok &= expect(contents(log) == written, "A camera given another bus must have its lens moved on that bus");

  // No bus answers: every one of the sixteen is tried, and the failure says what was not found.
  lenses(" ");
  ok &= expect(
      fails_with(hm::camera::auto_focus_cameras({searched}, /*verbose=*/false, /*force=*/true), "Could not find bus"),
      "A camera whose bus is not found must fail by name");
  written += moves(0, 15);
  ok &= expect(contents(log) == written, "The search for a bus must try all sixteen");

  std::error_code ignored;
  fs::remove_all(directory, ignored);
  if (!ok)
    return 1;
  std::cout << "AutoFocusTest passed\n";
  return 0;
}
