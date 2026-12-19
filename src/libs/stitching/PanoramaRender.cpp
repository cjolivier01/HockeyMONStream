#include "hstream/src/libs/stitching/PanoramaRender.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <future>
#include <limits>
#include <mutex>
#include <optional>
#include <sstream>
#include <system_error>
#include <thread>
#include <utility>

#include <fcntl.h>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <signal.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <tiffio.h>
#include <unistd.h>
#include <zlib.h>

#include "absl/strings/numbers.h"
#include "hstream/src/libs/common/StepTiming.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"

extern "C" char** environ;

namespace hm::stitching {
namespace {

namespace fs = std::filesystem;

constexpr uint16_t kUnmapped = std::numeric_limits<uint16_t>::max();
// About this many transform evaluations a camera. 16 pixels is where the 8K
// projects sit; a smaller canvas gets a finer grid, because one of its pixels
// spans more of the source image.
constexpr double kGridNodes = 150000.0;
constexpr int kMaximumGridStep = 16;
// No source image is this large. Hugin prints coordinates of this size and far
// beyond where a ray passes behind a rectilinear camera.
constexpr double kMaximumCoordinate = 1.0e6;
// The grid reaches a few nodes past the crop, and every panorama coordinate is an int.
constexpr int kMaximumCanvasDimension = 1 << 30;
// Transform evaluations a camera: the 16-pixel grid of a crop of about 536 million pixels, twice
// what an image may have. A project's crop is its whole canvas when it has none, and an automatic
// canvas holds more than the cameras cover: the reference pair leveled at (0, -34, 4.3) asks for
// 22421x15219, which is 1,341,775 nodes that pano_trafo answers in 1.6 s, and its cameras cover
// 21471x11612 of it.
constexpr int64_t kMaximumGridNodes = int64_t{1} << 21;
// What the artifact validators and the live stitcher's loaders accept of a decoded image.
constexpr int kMaximumImageSide = 65536;
constexpr int64_t kMaximumImagePixels = int64_t{256} * 1024 * 1024;
constexpr size_t kGuardSamples = 4096;
constexpr int kMaximumSeamScale = 8;
// The cameras' low-frequency difference is blended on a lattice of pixels kMaximumSeamScale apart,
// this many lattice columns on each side of the seam. Five reductions spread the lowest band over
// about a quarter of that reach (some 600 pixels at 8K, as enblend does), so both ends of the
// window are exact copies.
constexpr int kBlendHalfColumns = 256;
constexpr int kBlendReductions = 5;
// Detail finer than the lattice cross-fades over this many pixels on each side of the seam.
constexpr int kSeamRamp = 4;
constexpr size_t kStripBytes = 4ULL * 1024 * 1024;
// The classic form's files are the ones release 1 of the renderer wrote, byte for byte.
constexpr char kClassicSoftware[] = "hstream panorama render 1";
constexpr char kCompactSoftware[] = "hstream panorama render 2";
// zlib's level for the coordinate maps and the coverage samples of the compact form.
constexpr int kMapDeflateLevel = 6;
// Threads that fill and compress the strips of one coordinate map. Four maps are written at once.
constexpr int kMapWorkers = 2;
// Threads that compose the strips of the panorama. The classic form writes two RGBA remaps on
// four threads each beside it; the compact form has none, and the panorama, which the render
// ends with, takes those threads.
constexpr int kClassicPanoramaWorkers = 4;
constexpr int kCompactPanoramaWorkers = 8;
constexpr const char* kOutputs[] = {
    "mapping_0000.tif",
    "mapping_0000_x.tif",
    "mapping_0000_y.tif",
    "mapping_0001.tif",
    "mapping_0001_x.tif",
    "mapping_0001_y.tif",
    "seam_file.png",
    "panorama.tif",
    "s.png",
};

absl::Status Declined(std::string reason) {
  return PanoramaRenderDeclined(std::move(reason));
}

absl::Status Cancelled() {
  return absl::CancelledError("Panorama render cancelled");
}

int machine_threads() {
  return std::clamp<int>(static_cast<int>(std::thread::hardware_concurrency()), 1, 64);
}

// Runs body(index) for every index below count on up to `workers` threads.
// Bodies write disjoint memory, so the result does not depend on the schedule.
// A body that throws stops the indices not yet begun, and what it threw leaves
// this call once every thread has ended.
void parallel_for(int count, int workers, const std::function<void(int)>& body) {
  workers = std::min(workers, count);
  if (workers <= 1) {
    for (int index = 0; index < count; ++index)
      body(index);
    return;
  }
  std::atomic<int> next{0};
  std::mutex mutex;
  std::exception_ptr thrown;
  const auto run = [&] {
    try {
      for (int index = next.fetch_add(1); index < count; index = next.fetch_add(1))
        body(index);
    } catch (...) {
      next.store(count);
      std::lock_guard<std::mutex> lock(mutex);
      if (!thrown)
        thrown = std::current_exception();
    }
  };
  std::vector<std::thread> threads;
  threads.reserve(static_cast<size_t>(workers) - 1);
  try {
    for (int worker = 1; worker < workers; ++worker)
      threads.emplace_back(run);
  } catch (...) {
    // The threads that did start, and this one, still finish the work.
  }
  run();
  for (std::thread& thread : threads)
    thread.join();
  if (thrown)
    std::rethrow_exception(thrown);
}

// The concurrent file writers of one render. The first failure stops the rest.
class Tasks {
 public:
  explicit Tasks(std::function<bool()> cancelled) : cancelled_(std::move(cancelled)) {}
  ~Tasks() {
    failed_ = true;
    Join(threads_.size());
  }
  Tasks(const Tasks&) = delete;
  Tasks& operator=(const Tasks&) = delete;

  bool stopped() const {
    return failed_.load() || (cancelled_ && cancelled_());
  }

  void Start(std::function<absl::Status()> task) {
    auto run = [this, task = std::move(task)] {
      absl::Status status;
      try {
        status = task();
      } catch (const std::exception& error) {
        status = absl::InternalError(std::string("Panorama render step failed: ") + error.what());
      }
      if (!status.ok()) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (first_.ok())
          first_ = status;
        failed_ = true;
      }
    };
    try {
      threads_.emplace_back(run);
    } catch (const std::system_error&) {
      // Without a thread of its own the task has ended by the time Start returns.
      run();
    }
  }

  // The tasks that run on a thread of their own, in the order they were started.
  size_t started() const {
    return threads_.size();
  }

  // Waits for the first `count` of them. Returns the first failure of any task so far.
  absl::Status WaitFor(size_t count) {
    Join(count);
    std::lock_guard<std::mutex> lock(mutex_);
    return first_;
  }

  absl::Status Wait() {
    return WaitFor(threads_.size());
  }

 private:
  void Join(size_t count) {
    for (size_t index = 0; index < std::min(count, threads_.size()); ++index)
      if (threads_[index].joinable())
        threads_[index].join();
  }

  std::function<bool()> cancelled_;
  std::atomic<bool> failed_{false};
  std::mutex mutex_;
  absl::Status first_;
  std::vector<std::thread> threads_;
};

std::string size_text(int width, int height) {
  return std::to_string(width) + "x" + std::to_string(height);
}

// ---------------------------------------------------------------- project ---

// Fields of one PTO line. A quoted value such as n"TIFF_m c:LZW r:CROP" keeps its spaces.
std::vector<std::string> pto_fields(const std::string& line) {
  std::vector<std::string> fields;
  std::string field;
  bool quoted = false;
  for (const char character : line) {
    if (character == '"')
      quoted = !quoted;
    if (!quoted && (character == ' ' || character == '\t' || character == '\r')) {
      if (!field.empty())
        fields.push_back(std::move(field));
      field.clear();
    } else {
      field.push_back(character);
    }
  }
  if (!field.empty())
    fields.push_back(std::move(field));
  return fields;
}

// Parses the comma-separated non-negative integers after a field's letter.
bool field_numbers(const std::string& field, std::vector<int>* values) {
  values->clear();
  const char* cursor = field.data() + 1;
  const char* const end = field.data() + field.size();
  while (cursor < end) {
    int value = 0;
    const auto parsed = std::from_chars(cursor, end, value);
    if (parsed.ec != std::errc() || value < 0)
      return false;
    values->push_back(value);
    cursor = parsed.ptr;
    if (cursor < end && *cursor++ != ',')
      return false;
  }
  return !values->empty();
}

// --------------------------------------------------------------- transform ---

struct Descriptor {
  int value{-1};
  ~Descriptor() {
    if (value >= 0)
      ::close(value);
  }
};

absl::Status write_all(int descriptor, const std::string& data) {
  for (size_t written = 0; written < data.size();) {
    const ssize_t count = ::write(descriptor, data.data() + written, data.size() - written);
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      return absl::InternalError(std::string("Unable to write pano_trafo input: ") + std::strerror(errno));
    written += static_cast<size_t>(count);
  }
  return ::lseek(descriptor, 0, SEEK_SET) == 0 ? absl::OkStatus()
                                               : absl::InternalError("Unable to rewind pano_trafo input");
}

absl::StatusOr<std::string> read_all(int descriptor, size_t maximum) {
  const off_t size = ::lseek(descriptor, 0, SEEK_END);
  if (size < 0 || static_cast<uint64_t>(size) > maximum)
    return absl::InternalError("pano_trafo printed more than its points allow");
  std::string data(static_cast<size_t>(size), '\0');
  for (size_t done = 0; done < data.size();) {
    const ssize_t count = ::pread(descriptor, data.data() + done, data.size() - done, static_cast<off_t>(done));
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      return absl::InternalError(std::string("Unable to read pano_trafo output: ") + std::strerror(errno));
    done += static_cast<size_t>(count);
  }
  return data;
}

// The first line of what a tool printed, short enough for the one log line that quotes it.
std::string first_line(const std::string& text) {
  constexpr size_t kLongest = 240;
  std::string line = text.substr(0, text.find_first_of("\r\n"));
  if (line.size() > kLongest) {
    line.resize(kLongest);
    line += "...";
  }
  return line;
}

// Runs a tool to completion with memory files for its three standard streams, so neither side
// waits on a pipe: pano_trafo flushes a line a point. Cancellation ends the tool's process group.
absl::Status run_with_memory_streams(
    const std::vector<std::string>& command,
    const std::string& input,
    size_t maximum_output,
    std::string* output,
    std::string* errors,
    const std::function<bool()>& is_cancelled) {
  Descriptor in{::memfd_create("hstream-tool-input", MFD_CLOEXEC)};
  Descriptor out{::memfd_create("hstream-tool-output", MFD_CLOEXEC)};
  Descriptor err{::memfd_create("hstream-tool-errors", MFD_CLOEXEC)};
  if (in.value < 0 || out.value < 0 || err.value < 0)
    return absl::InternalError(std::string("Unable to create tool streams: ") + std::strerror(errno));
  absl::Status status = write_all(in.value, input);
  if (!status.ok())
    return status;

  std::vector<std::string> environment;
  for (char** entry = environ; entry != nullptr && *entry != nullptr; ++entry)
    if (std::strncmp(*entry, "LC_ALL=", 7) != 0)
      environment.emplace_back(*entry);
  // pano_trafo prints its coordinates with the locale's decimal separator.
  environment.emplace_back("LC_ALL=C");
  std::vector<char*> arguments, variables;
  for (const std::string& argument : command)
    arguments.push_back(const_cast<char*>(argument.c_str()));
  arguments.push_back(nullptr);
  for (std::string& variable : environment)
    variables.push_back(variable.data());
  variables.push_back(nullptr);

  posix_spawn_file_actions_t actions;
  posix_spawnattr_t attributes;
  if (::posix_spawn_file_actions_init(&actions) != 0)
    return absl::InternalError("Unable to prepare tool streams");
  if (::posix_spawnattr_init(&attributes) != 0) {
    ::posix_spawn_file_actions_destroy(&actions);
    return absl::InternalError("Unable to prepare tool attributes");
  }
  int result = ::posix_spawn_file_actions_adddup2(&actions, in.value, STDIN_FILENO);
  if (result == 0)
    result = ::posix_spawn_file_actions_adddup2(&actions, out.value, STDOUT_FILENO);
  if (result == 0)
    result = ::posix_spawn_file_actions_adddup2(&actions, err.value, STDERR_FILENO);
  if (result == 0)
    result = ::posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
  if (result == 0)
    result = ::posix_spawnattr_setpgroup(&attributes, 0);
  pid_t child = -1;
  if (result == 0)
    result = ::posix_spawn(&child, command.front().c_str(), &actions, &attributes, arguments.data(), variables.data());
  ::posix_spawn_file_actions_destroy(&actions);
  ::posix_spawnattr_destroy(&attributes);
  if (result != 0)
    return absl::InternalError("Unable to start " + command.front() + ": " + std::strerror(result));

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
  std::optional<std::chrono::steady_clock::time_point> terminated;
  auto pause = std::chrono::microseconds(200);
  int exit_status = 0;
  for (;;) {
    const pid_t waited = ::waitpid(child, &exit_status, WNOHANG);
    if (waited == child)
      break;
    if (waited < 0 && errno != EINTR)
      return absl::InternalError(std::string("Unable to wait for a tool: ") + std::strerror(errno));
    const auto now = std::chrono::steady_clock::now();
    if (!terminated && ((is_cancelled && is_cancelled()) || now > deadline)) {
      ::kill(-child, SIGTERM);
      terminated = now;
    } else if (terminated && now - *terminated > std::chrono::milliseconds(500)) {
      ::kill(-child, SIGKILL);
    }
    std::this_thread::sleep_for(pause);
    pause = std::min(pause * 2, std::chrono::microseconds(2000));
  }
  if (is_cancelled && is_cancelled())
    return Cancelled();
  auto printed = read_all(err.value, 65536);
  *errors = printed.ok() ? *printed : std::string();
  if (terminated)
    return absl::InternalError(command.front() + " did not finish");
  if (!WIFEXITED(exit_status) || WEXITSTATUS(exit_status) != 0) {
    const std::string reason = first_line(*errors);
    return absl::InternalError(command.front() + " failed" + (reason.empty() ? std::string() : ": " + reason));
  }
  printed = read_all(out.value, maximum_output);
  if (!printed.ok())
    return printed.status();
  *output = std::move(*printed);
  return absl::OkStatus();
}

bool usable(const cv::Point2d& value) {
  return std::isfinite(value.x) && std::isfinite(value.y) && std::abs(value.x) < kMaximumCoordinate &&
      std::abs(value.y) < kMaximumCoordinate && !(value.x == -1.0 && value.y == -1.0);
}

// nona rounds a source coordinate half up and maps the pixel when the result is a source pixel.
bool source_pixel(const cv::Point2d& value, const cv::Size& source, cv::Point* pixel) {
  const double x = std::floor(value.x + 0.5);
  const double y = std::floor(value.y + 0.5);
  if (!(x >= 0.0 && x < source.width && y >= 0.0 && y < source.height))
    return false;
  *pixel = cv::Point(static_cast<int>(x), static_cast<int>(y));
  return true;
}

// -------------------------------------------------------------------- grid ---

// The transform at the nodes of a regular grid over the crop, with one node of padding before the
// first pixel and two after the last, which is what a four-point stencil needs at the borders.
struct Grid {
  int step{0};
  int nx{0};
  int ny{0};
  std::vector<double> x;
  std::vector<double> y;
  std::vector<uint8_t> valid;
  // How far the node is from the cubic through its neighbours at twice the step, in source pixels:
  // the interpolation error of a grid twice as coarse. For a smooth transform that is about
  // sixteen times this grid's own error. It does not bound the error where the slope jumps
  // between two nodes: a crease halfway between them is interpolated 1.5 times as far off as the
  // largest residual among the cell's nodes. The exactly evaluated samples are the guard there.
  // Negative where a neighbour is missing.
  std::vector<float> error;

  size_t at(int column, int row) const {
    return static_cast<size_t>(row) * nx + column;
  }
};

int grid_step(const cv::Rect& crop) {
  const double pixels = static_cast<double>(crop.width) * crop.height;
  return std::clamp(static_cast<int>(std::floor(std::sqrt(pixels / kGridNodes))), 1, kMaximumGridStep);
}

std::vector<cv::Point> grid_nodes(const cv::Rect& crop, int step, int nx, int ny) {
  std::vector<cv::Point> nodes;
  nodes.reserve(static_cast<size_t>(nx) * ny);
  for (int row = 0; row < ny; ++row)
    for (int column = 0; column < nx; ++column)
      nodes.emplace_back(crop.x + (column - 1) * step, crop.y + (row - 1) * step);
  return nodes;
}

Grid make_grid(int step, int nx, int ny, const std::vector<cv::Point2d>& source) {
  Grid grid;
  grid.step = step;
  grid.nx = nx;
  grid.ny = ny;
  const size_t count = source.size();
  grid.x.assign(count, 0.0);
  grid.y.assign(count, 0.0);
  grid.valid.assign(count, 0);
  grid.error.assign(count, -1.0f);
  for (size_t index = 0; index < count; ++index)
    grid.valid[index] = usable(source[index]) ? 1 : 0;
  // A transform that sends two neighbouring nodes to the same source point is not one-to-one
  // there. That is also what a failure marker looks like, whatever value a Hugin release prints.
  std::vector<uint8_t> repeated(count, 0);
  for (int row = 0; row < ny; ++row) {
    for (int column = 0; column < nx; ++column) {
      const size_t index = grid.at(column, row);
      if (column + 1 < nx && source[index] == source[index + 1])
        repeated[index] = repeated[index + 1] = 1;
      if (row + 1 < ny && source[index] == source[index + static_cast<size_t>(nx)])
        repeated[index] = repeated[index + static_cast<size_t>(nx)] = 1;
    }
  }
  for (size_t index = 0; index < count; ++index) {
    if (repeated[index])
      grid.valid[index] = 0;
    if (grid.valid[index]) {
      grid.x[index] = source[index].x;
      grid.y[index] = source[index].y;
    }
  }
  const auto residual = [&](const std::vector<double>& values, size_t index, size_t stride) {
    return std::abs(
        values[index] -
        (9.0 * (values[index - stride] + values[index + stride]) - values[index - 3 * stride] -
         values[index + 3 * stride]) /
            16.0);
  };
  for (int row = 0; row < ny; ++row) {
    for (int column = 0; column < nx; ++column) {
      const size_t index = grid.at(column, row);
      if (!grid.valid[index])
        continue;
      double error = -1.0;
      for (const size_t stride : {size_t{1}, static_cast<size_t>(nx)}) {
        const int position = stride == 1 ? column : row;
        const int limit = stride == 1 ? nx : ny;
        if (position < 3 || position + 3 >= limit || !grid.valid[index - stride] || !grid.valid[index + stride] ||
            !grid.valid[index - 3 * stride] || !grid.valid[index + 3 * stride]) {
          continue;
        }
        error = std::max({error, residual(grid.x, index, stride), residual(grid.y, index, stride)});
      }
      grid.error[index] = static_cast<float>(error);
    }
  }
  return grid;
}

// Cubic Lagrange weights for a point `offset` pixels after the second of four nodes `step` apart.
std::vector<std::array<double, 4>> lagrange_weights(int step) {
  std::vector<std::array<double, 4>> weights(static_cast<size_t>(step));
  for (int offset = 0; offset < step; ++offset) {
    const double u = static_cast<double>(offset) / step;
    weights[static_cast<size_t>(offset)] = {
        -u * (u - 1.0) * (u - 2.0) / 6.0,
        (u + 1.0) * (u - 1.0) * (u - 2.0) / 2.0,
        -(u + 1.0) * u * (u - 2.0) / 2.0,
        (u + 1.0) * u * (u - 1.0) / 6.0,
    };
  }
  return weights;
}

enum : uint8_t {
  kReliable = 1, // all sixteen nodes of the cell's stencil are valid
  kCandidate = 2, // the stencil's values come close enough to the image for a pixel to land in it
  kCovered = 4, // at least one pixel of the cell is mapped
};

// One camera while its maps are being made. Pixels are relative to the crop; cell (cx, cy) holds
// the pixels [cx * step, (cx + 1) * step) x [cy * step, (cy + 1) * step) and its stencil is the
// nodes [cx, cx + 3] x [cy, cy + 3].
struct CameraWork {
  int camera{0};
  cv::Size source;
  cv::Size crop;
  Grid grid;
  int cells_x{0};
  int cells_y{0};
  std::vector<uint8_t> cells;
  std::vector<std::array<double, 4>> weights;
  // Pixels of the candidate cells' bounding box, and the maps allocated for them.
  cv::Rect area;
  cv::Mat x;
  cv::Mat y;
  cv::Rect covered;

  uint8_t cell(int cx, int cy) const {
    return cells[static_cast<size_t>(cy) * cells_x + cx];
  }
};

void classify_cells(CameraWork* work) {
  const Grid& grid = work->grid;
  work->cells_x = grid.nx - 3;
  work->cells_y = grid.ny - 3;
  work->cells.assign(static_cast<size_t>(work->cells_x) * work->cells_y, 0);
  int first_x = work->cells_x, first_y = work->cells_y, last_x = -1, last_y = -1;
  for (int cy = 0; cy < work->cells_y; ++cy) {
    for (int cx = 0; cx < work->cells_x; ++cx) {
      double minimum_x = std::numeric_limits<double>::max(), maximum_x = std::numeric_limits<double>::lowest();
      double minimum_y = minimum_x, maximum_y = maximum_x;
      bool reliable = true;
      for (int row = cy; row < cy + 4 && reliable; ++row) {
        for (int column = cx; column < cx + 4; ++column) {
          const size_t index = grid.at(column, row);
          if (!grid.valid[index]) {
            reliable = false;
            break;
          }
          minimum_x = std::min(minimum_x, grid.x[index]);
          maximum_x = std::max(maximum_x, grid.x[index]);
          minimum_y = std::min(minimum_y, grid.y[index]);
          maximum_y = std::max(maximum_y, grid.y[index]);
        }
      }
      if (!reliable)
        continue;
      uint8_t state = kReliable;
      // The cubic's weights sum to one with an absolute sum of at most 1.5625 in two dimensions,
      // so a value never leaves the stencil's range by more than 0.29 of that range.
      const double margin_x = 0.3 * (maximum_x - minimum_x) + 1.0;
      const double margin_y = 0.3 * (maximum_y - minimum_y) + 1.0;
      if (maximum_x + margin_x >= -0.5 && minimum_x - margin_x < work->source.width - 0.5 &&
          maximum_y + margin_y >= -0.5 && minimum_y - margin_y < work->source.height - 0.5) {
        state |= kCandidate;
        first_x = std::min(first_x, cx);
        last_x = std::max(last_x, cx);
        first_y = std::min(first_y, cy);
        last_y = std::max(last_y, cy);
      }
      work->cells[static_cast<size_t>(cy) * work->cells_x + cx] = state;
    }
  }
  if (last_x < 0) {
    work->area = cv::Rect();
    return;
  }
  const int step = grid.step;
  work->area = cv::Rect(first_x * step, first_y * step, (last_x - first_x + 1) * step, (last_y - first_y + 1) * step) &
      cv::Rect(0, 0, work->crop.width, work->crop.height);
}

// The interpolated source coordinate of a crop pixel inside a candidate cell.
cv::Point2d interpolate_pixel(const CameraWork& work, const cv::Point& pixel) {
  const Grid& grid = work.grid;
  const int cx = pixel.x / grid.step, cy = pixel.y / grid.step;
  const auto& horizontal = work.weights[static_cast<size_t>(pixel.x - cx * grid.step)];
  const auto& vertical = work.weights[static_cast<size_t>(pixel.y - cy * grid.step)];
  cv::Point2d value(0.0, 0.0);
  for (int column = 0; column < 4; ++column) {
    double x = 0.0, y = 0.0;
    for (int row = 0; row < 4; ++row) {
      const size_t index = grid.at(cx + column, cy + row);
      x += vertical[static_cast<size_t>(row)] * grid.x[index];
      y += vertical[static_cast<size_t>(row)] * grid.y[index];
    }
    value.x += horizontal[static_cast<size_t>(column)] * x;
    value.y += horizontal[static_cast<size_t>(column)] * y;
  }
  return value;
}

// Fills the maps of one row of cells and marks the cells that hold a mapped pixel.
void interpolate_cell_row(CameraWork* work, int cy, std::vector<int>* row_first, std::vector<int>* row_last) {
  const Grid& grid = work->grid;
  const int step = grid.step;
  const int first_row = std::max(cy * step, work->area.y);
  const int last_row = std::min((cy + 1) * step, work->area.br().y);
  const int first_cell = work->area.x / step;
  const int last_cell = (work->area.br().x - 1) / step;
  std::vector<double> column_x(static_cast<size_t>(grid.nx)), column_y(static_cast<size_t>(grid.nx));
  uint8_t* const states = work->cells.data() + static_cast<size_t>(cy) * work->cells_x;
  for (int row = first_row; row < last_row; ++row) {
    uint16_t* const out_x = work->x.ptr<uint16_t>(row - work->area.y);
    uint16_t* const out_y = work->y.ptr<uint16_t>(row - work->area.y);
    std::fill_n(out_x, work->area.width, kUnmapped);
    std::fill_n(out_y, work->area.width, kUnmapped);
    const auto& vertical = work->weights[static_cast<size_t>(row - cy * step)];
    const double* const node_x = grid.x.data() + grid.at(0, cy);
    const double* const node_y = grid.y.data() + grid.at(0, cy);
    for (int column = first_cell; column <= last_cell + 3; ++column) {
      column_x[static_cast<size_t>(column)] = vertical[0] * node_x[column] + vertical[1] * node_x[column + grid.nx] +
          vertical[2] * node_x[column + 2 * grid.nx] + vertical[3] * node_x[column + 3 * grid.nx];
      column_y[static_cast<size_t>(column)] = vertical[0] * node_y[column] + vertical[1] * node_y[column + grid.nx] +
          vertical[2] * node_y[column + 2 * grid.nx] + vertical[3] * node_y[column + 3 * grid.nx];
    }
    int first = std::numeric_limits<int>::max(), last = -1;
    for (int cx = first_cell; cx <= last_cell; ++cx) {
      if (!(states[cx] & kCandidate))
        continue;
      const double* const x4 = column_x.data() + cx;
      const double* const y4 = column_y.data() + cx;
      const int begin = std::max(cx * step, work->area.x);
      const int end = std::min((cx + 1) * step, work->area.br().x);
      bool covered = false;
      for (int column = begin; column < end; ++column) {
        const auto& horizontal = work->weights[static_cast<size_t>(column - cx * step)];
        const cv::Point2d value(
            horizontal[0] * x4[0] + horizontal[1] * x4[1] + horizontal[2] * x4[2] + horizontal[3] * x4[3],
            horizontal[0] * y4[0] + horizontal[1] * y4[1] + horizontal[2] * y4[2] + horizontal[3] * y4[3]);
        cv::Point pixel;
        if (!source_pixel(value, work->source, &pixel))
          continue;
        out_x[column - work->area.x] = static_cast<uint16_t>(pixel.x);
        out_y[column - work->area.x] = static_cast<uint16_t>(pixel.y);
        first = std::min(first, column);
        last = std::max(last, column);
        covered = true;
      }
      if (covered)
        states[cx] |= kCovered;
    }
    (*row_first)[static_cast<size_t>(row)] = first;
    (*row_last)[static_cast<size_t>(row)] = last;
  }
}

absl::Status interpolate_maps(CameraWork* work, const std::function<bool()>& is_cancelled) {
  hm::ScopedStepTimer timer("calibration", "render-maps");
  if (work->area.empty())
    return Declined("camera " + std::to_string(work->camera) + " covers no panorama pixel");
  // The maps are allocated for this rectangle, and the camera's placement lies inside it.
  if (static_cast<int64_t>(work->area.width) * work->area.height > kMaximumImagePixels)
    return Declined(
        "camera " + std::to_string(work->camera) + " would cover " + size_text(work->area.width, work->area.height) +
        " panorama pixels, more than an image may have");
  try {
    work->x.create(work->area.size(), CV_16UC1);
    work->y.create(work->area.size(), CV_16UC1);
  } catch (const cv::Exception&) {
    return absl::ResourceExhaustedError("Unable to allocate panorama coordinate maps");
  }
  std::vector<int> row_first(static_cast<size_t>(work->crop.height), std::numeric_limits<int>::max());
  std::vector<int> row_last(static_cast<size_t>(work->crop.height), -1);
  const int step = work->grid.step;
  const int first_cell_row = work->area.y / step;
  const int cell_rows = (work->area.br().y - 1) / step - first_cell_row + 1;
  std::atomic<bool> stopped{false};
  parallel_for(cell_rows, machine_threads(), [&](int index) {
    if (stopped.load() || (is_cancelled && is_cancelled())) {
      stopped = true;
      return;
    }
    interpolate_cell_row(work, first_cell_row + index, &row_first, &row_last);
  });
  if (stopped.load())
    return Cancelled();
  int left = std::numeric_limits<int>::max(), right = -1, top = -1, bottom = -1;
  for (int row = 0; row < work->crop.height; ++row) {
    if (row_last[static_cast<size_t>(row)] < 0)
      continue;
    left = std::min(left, row_first[static_cast<size_t>(row)]);
    right = std::max(right, row_last[static_cast<size_t>(row)]);
    if (top < 0)
      top = row;
    bottom = row;
  }
  if (right < 0)
    return Declined("camera " + std::to_string(work->camera) + " covers no panorama pixel");
  work->covered = cv::Rect(left, top, right - left + 1, bottom - top + 1);
  timer.set_detail(
      "camera " + std::to_string(work->camera) + " " + size_text(work->covered.width, work->covered.height) + " grid " +
      std::to_string(step));
  return absl::OkStatus();
}

bool mapped(const CameraWork& work, const cv::Point& pixel) {
  return work.area.contains(pixel) && work.x.at<uint16_t>(pixel.y - work.area.y, pixel.x - work.area.x) != kUnmapped;
}

std::string at_pixel(const CameraWork& work, const cv::Rect& crop, const cv::Point& pixel) {
  return "camera " + std::to_string(work.camera) + " at panorama pixel (" + std::to_string(crop.x + pixel.x) + ", " +
      std::to_string(crop.y + pixel.y) + ")";
}

// The grid alone says where interpolating is unsafe: a cell that holds mapped pixels, or touches
// one, must be smooth, and Hugin must be able to transform every node around it.
absl::Status check_grid(const CameraWork& work, const cv::Rect& crop) {
  const Grid& grid = work.grid;
  const int step = grid.step;
  const auto near_coverage = [&](int cx, int cy) {
    for (int row = std::max(cy - 1, 0); row <= std::min(cy + 1, work.cells_y - 1); ++row)
      for (int column = std::max(cx - 1, 0); column <= std::min(cx + 1, work.cells_x - 1); ++column)
        if (work.cell(column, row) & kCovered)
          return true;
    return false;
  };
  for (int cy = 0; cy < work.cells_y; ++cy) {
    for (int cx = 0; cx < work.cells_x; ++cx) {
      const cv::Point pixel(cx * step, cy * step);
      if (!(work.cell(cx, cy) & kReliable)) {
        // Nothing was interpolated here, so nothing here may be an image pixel.
        if (near_coverage(cx, cy))
          return Declined("Hugin cannot transform panorama pixels next to the image of " + at_pixel(work, crop, pixel));
        for (int row = cy + 1; row <= cy + 2; ++row) {
          for (int column = cx + 1; column <= cx + 2; ++column) {
            const size_t index = grid.at(column, row);
            cv::Point source;
            if (grid.valid[index] && source_pixel(cv::Point2d(grid.x[index], grid.y[index]), work.source, &source))
              return Declined(
                  "Hugin cannot transform panorama pixels next to the image of " + at_pixel(work, crop, pixel));
          }
        }
        continue;
      }
      // With a node on every pixel nothing is interpolated.
      if (step == 1 || !near_coverage(cx, cy))
        continue;
      float error = -1.0f;
      for (int row = cy; row < cy + 4; ++row)
        for (int column = cx; column < cx + 4; ++column)
          error = std::max(error, grid.error[grid.at(column, row)]);
      if (error < 0.0f)
        return Declined("the panorama is too small to check the transform of " + at_pixel(work, crop, pixel));
      if (error > kMaximumMapError) {
        std::ostringstream message;
        message << "the transform is not smooth enough for a " << step << "-pixel grid (" << error
                << " source pixels) for " << at_pixel(work, crop, pixel);
        return Declined(message.str());
      }
    }
  }
  return absl::OkStatus();
}

// Crop pixels whose exact transform is compared with the interpolation: a fixed pseudo-random
// sample of the camera's rectangle, pixels on both sides of the coverage boundary, and the centre
// of every cell that borders a region Hugin cannot transform.
std::vector<cv::Point> guard_pixels(const CameraWork& work) {
  std::vector<cv::Point> pixels;
  pixels.reserve(3 * kGuardSamples);
  uint64_t state = 0x9e3779b97f4a7c15ULL * static_cast<uint64_t>(work.camera + 1);
  const auto random = [&state] {
    // splitmix64
    uint64_t value = (state += 0x9e3779b97f4a7c15ULL);
    value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
    value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
    return value ^ (value >> 31);
  };
  for (size_t sample = 0; sample < kGuardSamples; ++sample) {
    pixels.emplace_back(
        work.covered.x + static_cast<int>(random() % static_cast<uint64_t>(work.covered.width)),
        work.covered.y + static_cast<int>(random() % static_cast<uint64_t>(work.covered.height)));
  }
  const cv::Rect bounds(0, 0, work.crop.width, work.crop.height);
  const auto add = [&](int x, int y) {
    if (bounds.contains(cv::Point(x, y)))
      pixels.emplace_back(x, y);
  };
  const auto is_mapped = [&](int x, int y) {
    return work.x.at<uint16_t>(y - work.area.y, x - work.area.x) != kUnmapped;
  };
  const int row_stride = std::max(1, work.covered.height / 512);
  for (int row = work.covered.y; row < work.covered.br().y; row += row_stride) {
    int first = -1, last = -1;
    for (int column = work.covered.x; column < work.covered.br().x; ++column) {
      if (!is_mapped(column, row))
        continue;
      if (first < 0)
        first = column;
      last = column;
    }
    if (first < 0)
      continue;
    add(first - 1, row);
    add(first, row);
    add(last, row);
    add(last + 1, row);
  }
  const int column_stride = std::max(1, work.covered.width / 512);
  for (int column = work.covered.x; column < work.covered.br().x; column += column_stride) {
    int first = -1, last = -1;
    for (int row = work.covered.y; row < work.covered.br().y; ++row) {
      if (!is_mapped(column, row))
        continue;
      if (first < 0)
        first = row;
      last = row;
    }
    if (first < 0)
      continue;
    add(column, first - 1);
    add(column, first);
    add(column, last);
    add(column, last + 1);
  }
  std::vector<cv::Point> fringe;
  const int step = work.grid.step;
  for (int cy = 0; cy < work.cells_y; ++cy) {
    for (int cx = 0; cx < work.cells_x; ++cx) {
      if (work.cell(cx, cy) & kReliable)
        continue;
      bool any = false;
      for (int row = cy; row < cy + 4 && !any; ++row)
        for (int column = cx; column < cx + 4 && !any; ++column)
          any = work.grid.valid[work.grid.at(column, row)] != 0;
      if (any)
        fringe.emplace_back(
            std::min(cx * step + step / 2, work.crop.width - 1), std::min(cy * step + step / 2, work.crop.height - 1));
    }
  }
  const size_t fringe_stride = std::max<size_t>(1, fringe.size() / kGuardSamples);
  for (size_t index = 0; index < fringe.size(); index += fringe_stride)
    pixels.push_back(fringe[index]);
  return pixels;
}

absl::Status check_samples(
    const CameraWork& work,
    const cv::Rect& crop,
    const std::vector<cv::Point>& pixels,
    const std::vector<cv::Point2d>& exact) {
  for (size_t index = 0; index < pixels.size(); ++index) {
    const cv::Point& pixel = pixels[index];
    const bool is_mapped = mapped(work, pixel);
    if (!usable(exact[index])) {
      if (is_mapped)
        return Declined("the interpolation maps a pixel Hugin cannot transform for " + at_pixel(work, crop, pixel));
      continue;
    }
    const bool interpolated = (work.cell(pixel.x / work.grid.step, pixel.y / work.grid.step) & kCandidate) != 0;
    if (!interpolated) {
      cv::Point source;
      if (source_pixel(exact[index], work.source, &source))
        return Declined("the interpolation misses an image pixel of " + at_pixel(work, crop, pixel));
      continue;
    }
    const cv::Point2d value = interpolate_pixel(work, pixel);
    cv::Point source;
    // Where both leave the pixel unmapped there is nothing to compare, however steep the transform.
    if (!source_pixel(value, work.source, &source) && !source_pixel(exact[index], work.source, &source))
      continue;
    const double error = std::max(std::abs(value.x - exact[index].x), std::abs(value.y - exact[index].y));
    if (!(error <= kMaximumMapError)) {
      std::ostringstream message;
      message << "the interpolation is " << error << " source pixels from Hugin's transform for "
              << at_pixel(work, crop, pixel);
      return Declined(message.str());
    }
  }
  return absl::OkStatus();
}

// Runs one step for each camera at once and returns the first failure.
absl::Status for_both_cameras(const std::function<absl::Status(int)>& step) {
  std::array<absl::Status, 2> statuses;
  parallel_for(2, 2, [&](int camera) {
    try {
      statuses[static_cast<size_t>(camera)] = step(camera);
    } catch (const std::exception& error) {
      statuses[static_cast<size_t>(camera)] =
          absl::InternalError(std::string("Panorama render step failed: ") + error.what());
    }
  });
  return statuses[0].ok() ? statuses[1] : statuses[0];
}

absl::Status evaluate(
    const PanoramaTransform& transform,
    int camera,
    const std::vector<cv::Point>& panorama,
    std::vector<cv::Point2d>* source) {
  absl::Status status = transform(camera, panorama, source);
  if (absl::IsCancelled(status))
    return status;
  if (!status.ok())
    return Declined("the transform of camera " + std::to_string(camera) + " failed: " + std::string(status.message()));
  if (source->size() != panorama.size()) {
    return Declined(
        "the transform of camera " + std::to_string(camera) + " returned " + std::to_string(source->size()) + " of " +
        std::to_string(panorama.size()) + " coordinates");
  }
  return absl::OkStatus();
}

// -------------------------------------------------------------------- seam ---

// One camera's pixels on the canvas.
struct Remap {
  const PanoramaCameraMap* map{nullptr};
  const cv::Mat* still{nullptr};
  // The rectangle's corner relative to the canvas.
  cv::Point origin;

  bool covers(int x, int y) const {
    const int column = x - origin.x, row = y - origin.y;
    return static_cast<unsigned>(column) < static_cast<unsigned>(map->x.cols) &&
        static_cast<unsigned>(row) < static_cast<unsigned>(map->x.rows) &&
        map->x.at<uint16_t>(row, column) != kUnmapped;
  }
};

std::array<Remap, 2> remaps(const PanoramaMaps& maps, const std::array<cv::Mat, 2>* stills) {
  std::array<Remap, 2> result;
  for (size_t camera = 0; camera < 2; ++camera) {
    result[camera].map = &maps.cameras[camera];
    result[camera].still = stills ? &(*stills)[camera] : nullptr;
    result[camera].origin = maps.cameras[camera].rectangle.tl() - maps.canvas.tl();
  }
  return result;
}

// Where the seam can run: the columns both rectangles share, sampled every `scale` pixels.
struct Layout {
  int left{0};
  // Columns the two rectangles share, over the whole canvas height, in canvas pixels.
  cv::Rect shared;
  int scale{1};
  // CV_8UC1 at the reduced size: 255 where both cameras cover the sampled pixel.
  cv::Mat both;

  cv::Point pixel(int column, int row) const {
    return cv::Point(
        shared.x + std::min(column * scale + scale / 2, shared.width - 1),
        std::min(row * scale + scale / 2, shared.height - 1));
  }
};

absl::StatusOr<Layout> seam_layout(const PanoramaMaps& maps) {
  const cv::Rect& first = maps.cameras[0].rectangle;
  const cv::Rect& second = maps.cameras[1].rectangle;
  Layout layout;
  layout.left = first.x <= second.x ? 0 : 1;
  const cv::Rect& left = maps.cameras[static_cast<size_t>(layout.left)].rectangle;
  const cv::Rect& right = maps.cameras[static_cast<size_t>(1 - layout.left)].rectangle;
  // Each camera then has a column of its own, so the seam always has both labels.
  if (!(left.x < right.x && left.br().x < right.br().x))
    return Declined("the cameras are not side by side on the panorama");
  if ((left & right).empty())
    return Declined("the cameras do not overlap on the panorama");
  layout.shared = cv::Rect(right.x - maps.canvas.x, 0, left.br().x - right.x, maps.canvas.height);
  layout.scale = std::clamp(layout.shared.width / 64, 1, kMaximumSeamScale);
  const cv::Size size(
      (layout.shared.width + layout.scale - 1) / layout.scale,
      (layout.shared.height + layout.scale - 1) / layout.scale);
  layout.both = cv::Mat(size, CV_8UC1, cv::Scalar(0));
  const auto cameras = remaps(maps, nullptr);
  bool any = false;
  for (int row = 0; row < size.height; ++row) {
    uint8_t* const values = layout.both.ptr<uint8_t>(row);
    for (int column = 0; column < size.width; ++column) {
      const cv::Point pixel = layout.pixel(column, row);
      if (cameras[0].covers(pixel.x, pixel.y) && cameras[1].covers(pixel.x, pixel.y)) {
        values[column] = 255;
        any = true;
      }
    }
  }
  if (!any)
    return Declined("the cameras do not overlap on the panorama");
  return layout;
}

absl::Status check_stills(const PanoramaMaps& maps, const std::array<cv::Mat, 2>& stills) {
  for (size_t camera = 0; camera < 2; ++camera) {
    const cv::Mat& still = stills[camera];
    if (still.empty() || (still.type() != CV_8UC3 && still.type() != CV_16UC3) || still.type() != stills[0].type())
      return absl::InvalidArgumentError("Panorama stills must both be 8-bit or both be 16-bit BGR images");
    const PanoramaCameraMap& map = maps.cameras[camera];
    if (map.x.type() != CV_16UC1 || map.y.type() != CV_16UC1 || map.x.size() != map.rectangle.size() ||
        map.y.size() != map.rectangle.size() || (map.rectangle & maps.canvas) != map.rectangle) {
      return absl::InvalidArgumentError("Panorama maps do not match their rectangles");
    }
    // The maps index the still without a bounds check of their own.
    if (still.size() != map.source)
      return absl::InvalidArgumentError("Panorama stills must have the size their maps were made for");
  }
  return absl::OkStatus();
}

// The still pixel (BGR) a camera shows at a canvas pixel, or null where it does not cover it.
template <typename T>
const T* covered_pixel(const Remap& remap, int x, int y) {
  const int column = x - remap.origin.x, row = y - remap.origin.y;
  if (static_cast<unsigned>(column) >= static_cast<unsigned>(remap.map->x.cols) ||
      static_cast<unsigned>(row) >= static_cast<unsigned>(remap.map->x.rows))
    return nullptr;
  const uint16_t source_x = remap.map->x.at<uint16_t>(row, column);
  if (source_x == kUnmapped)
    return nullptr;
  return remap.still->ptr<T>(remap.map->y.at<uint16_t>(row, column)) + 3 * static_cast<size_t>(source_x);
}

// The gain-compensated difference of the two cameras at a canvas pixel both cover, as a fraction
// of full scale summed over the channels.
template <typename T>
bool pixel_difference(const std::array<Remap, 2>& cameras, const cv::Vec3f& gain, int x, int y, float* difference) {
  const T* const first = covered_pixel<T>(cameras[0], x, y);
  const T* const second = first != nullptr ? covered_pixel<T>(cameras[1], x, y) : nullptr;
  if (second == nullptr)
    return false;
  float sum = 0.0f;
  for (int channel = 0; channel < 3; ++channel)
    sum += std::abs(static_cast<float>(first[channel]) - gain[channel] * static_cast<float>(second[channel]));
  *difference = sum / static_cast<float>(std::numeric_limits<T>::max());
  return true;
}

// The cheapest top-to-bottom path through `cost`, moving at most one column a row. `shift`, when
// given, is how far each row's first column lies right of the previous row's, for a window that
// follows another path: moves are then limited in true columns, not window columns.
std::vector<int> cheapest_path(const cv::Mat& cost, const std::vector<int>* shift = nullptr) {
  const int rows = cost.rows, columns = cost.cols;
  cv::Mat total(rows, columns, CV_64FC1);
  cv::Mat from(rows, columns, CV_32SC1, cv::Scalar(0));
  for (int column = 0; column < columns; ++column)
    total.at<double>(0, column) = cost.at<float>(0, column);
  for (int row = 1; row < rows; ++row) {
    const double* const above = total.ptr<double>(row - 1);
    const int offset = shift != nullptr ? (*shift)[static_cast<size_t>(row)] : 0;
    for (int column = 0; column < columns; ++column) {
      // Straight on wins a tie, then left: rows that cost the same everywhere keep the seam still.
      int previous = -1;
      double best = std::numeric_limits<double>::infinity();
      for (const int step : {0, -1, 1}) {
        const int candidate = column + offset + step;
        if (candidate >= 0 && candidate < columns && above[candidate] < best) {
          best = above[candidate];
          previous = candidate;
        }
      }
      // A window that moved by more than its width has no predecessor; restart from its nearest edge.
      if (previous < 0) {
        previous = std::clamp(column + offset, 0, columns - 1);
        best = above[previous];
      }
      total.at<double>(row, column) = best + cost.at<float>(row, column);
      from.at<int>(row, column) = previous;
    }
  }
  std::vector<int> path(static_cast<size_t>(rows));
  // Below the overlap every column costs the same, and the cheapest total fans out by a column a
  // row. The middle of that fan is the path that came straight down.
  const double* const last = total.ptr<double>(rows - 1);
  int first = 0;
  for (int candidate = 1; candidate < columns; ++candidate)
    if (last[candidate] < last[first])
      first = candidate;
  int end = first;
  while (end + 1 < columns && last[end + 1] == last[first])
    ++end;
  int column = (first + end) / 2;
  for (int row = rows - 1; row >= 0; --row) {
    path[static_cast<size_t>(row)] = column;
    if (row > 0)
      column = from.at<int>(row, column);
  }
  return path;
}

// Averages `values` over the 3x3 neighbours that have a weight, in place.
void average_known(cv::Mat* values, const cv::Mat& known) {
  cv::Mat weight, sum;
  known.convertTo(weight, CV_32FC1, 1.0 / 255.0);
  cv::Mat masked;
  cv::multiply(*values, weight, masked);
  cv::boxFilter(masked, sum, CV_32FC1, cv::Size(3, 3), cv::Point(-1, -1), false, cv::BORDER_CONSTANT);
  cv::boxFilter(weight, weight, CV_32FC1, cv::Size(3, 3), cv::Point(-1, -1), false, cv::BORDER_CONSTANT);
  for (int row = 0; row < values->rows; ++row)
    for (int column = 0; column < values->cols; ++column)
      if (known.at<uint8_t>(row, column))
        values->at<float>(row, column) = sum.at<float>(row, column) / weight.at<float>(row, column);
}

// Inclusive bounds on the first column assigned to the right camera. The overlap
// can continue past the crossing of the outlines, with the same camera alone
// on both sides of it. In those rows the seam must pass outside that overlap.
struct SeamRange {
  int first;
  int last;

  void restrict_cost(cv::Mat& cost, int row) const {
    float* const values = cost.ptr<float>(row);
    const float forbidden = std::numeric_limits<float>::infinity();
    std::fill(values, values + std::clamp(first, 0, cost.cols), forbidden);
    std::fill(values + std::clamp(last + 1, 0, cost.cols), values + cost.cols, forbidden);
  }

  void reachable_from(const SeamRange& neighbour) {
    first = std::max(first, neighbour.first - 1);
    last = std::min(last, neighbour.last + 1);
  }
};

// Keep every pixel covered by just one camera on that camera's side of the
// path. Where the outlines cross, the last left-only pixel and the first
// right-only pixel pinch the path down to the crossing. A crop through the
// overlap leaves the endpoint free. Propagate the one-column step limit both
// ways so the search can start turning well before it reaches a narrow tip.
bool constrain_to_outlines(const std::array<Remap, 2>& sides, const Layout& layout, std::vector<SeamRange>* ranges) {
  const int height = layout.shared.height;
  ranges->assign(static_cast<size_t>(height), {layout.shared.x, layout.shared.br().x});
  parallel_for(height, machine_threads(), [&](int y) {
    SeamRange& range = (*ranges)[static_cast<size_t>(y)];
    for (int x = range.last - 1; x >= range.first; --x) {
      if (sides[0].covers(x, y) && !sides[1].covers(x, y)) {
        range.first = x + 1;
        break;
      }
    }
    for (int x = layout.shared.x; x < range.last; ++x) {
      if (sides[1].covers(x, y) && !sides[0].covers(x, y)) {
        range.last = x;
        break;
      }
    }
  });
  for (size_t y = 1; y < ranges->size(); ++y)
    (*ranges)[y].reachable_from((*ranges)[y - 1]);
  for (size_t y = ranges->size() - 1; y > 0; --y)
    (*ranges)[y - 1].reachable_from((*ranges)[y]);
  return std::all_of(ranges->begin(), ranges->end(), [](const SeamRange& row) { return row.first <= row.last; });
}

// The seam columns for stills of one depth.
template <typename T>
absl::Status find_seam(
    const PanoramaMaps& maps,
    const std::array<Remap, 2>& cameras,
    const Layout& layout,
    const std::vector<SeamRange>& ranges,
    const std::function<bool()>& is_cancelled,
    std::vector<int>* seam) {
  const int scale = layout.scale;
  const cv::Size size = layout.both.size();
  const int height = maps.canvas.height, width = maps.canvas.width;
  // One gain a channel takes the cameras' exposure and white balance out of the difference.
  cv::Vec3d sums[2] = {};
  for (int row = 0; row < size.height; ++row) {
    const uint8_t* const both = layout.both.ptr<uint8_t>(row);
    for (int column = 0; column < size.width; ++column) {
      if (!both[column])
        continue;
      const cv::Point pixel = layout.pixel(column, row);
      for (size_t camera = 0; camera < 2; ++camera) {
        const T* const colour = covered_pixel<T>(cameras[camera], pixel.x, pixel.y);
        sums[camera] += cv::Vec3d(colour[0], colour[1], colour[2]);
      }
    }
  }
  cv::Vec3f gain(1.0f, 1.0f, 1.0f);
  for (int channel = 0; channel < 3; ++channel)
    if (sums[0][channel] > 0.0 && sums[1][channel] > 0.0)
      gain[channel] = static_cast<float>(sums[0][channel] / sums[1][channel]);

  // Coarse: the mean difference of each block of `scale` x `scale` pixels, from sixteen of them.
  // Leaving the overlap costs more than any path through it.
  const float outside = 16.0f * static_cast<float>(std::max(size.height, height));
  cv::Mat cost(size, CV_32FC1, cv::Scalar(0.0f));
  cv::Mat known(size, CV_8UC1, cv::Scalar(0));
  const int stride = std::max(1, scale / 4);
  std::atomic<bool> stopped{false};
  parallel_for(size.height, machine_threads(), [&](int row) {
    if (stopped.load() || (is_cancelled && is_cancelled())) {
      stopped = true;
      return;
    }
    for (int column = 0; column < size.width; ++column) {
      float sum = 0.0f;
      int count = 0;
      for (int y = row * scale + stride / 2; y < std::min((row + 1) * scale, height); y += stride) {
        for (int x = layout.shared.x + column * scale + stride / 2;
             x < std::min(layout.shared.x + (column + 1) * scale, layout.shared.br().x);
             x += stride) {
          float difference = 0.0f;
          if (pixel_difference<T>(cameras, gain, x, y, &difference)) {
            sum += difference;
            ++count;
          }
        }
      }
      if (count > 0) {
        cost.at<float>(row, column) = sum / static_cast<float>(count);
        known.at<uint8_t>(row, column) = 255;
      }
    }
  });
  if (stopped.load())
    return Cancelled();
  average_known(&cost, known);
  cost.setTo(outside, known == 0);
  // At block centres admit every block touched by the range, including the
  // last block for a seam one past the shared columns. A feasible pixel path
  // then has a feasible block path (one block per block row).
  if (!ranges.empty()) {
    const auto block = [&](int x) { return std::min((x - layout.shared.x) / scale, size.width - 1); };
    for (int row = 0; row < size.height; ++row) {
      const SeamRange& range = ranges[static_cast<size_t>(layout.pixel(0, row).y)];
      SeamRange{block(range.first), block(range.last)}.restrict_cost(cost, row);
    }
  }
  const std::vector<int> coarse = cheapest_path(cost);

  // Straight lines between the block rows' centres, then to the pixel: the cheapest path through
  // the full-resolution difference in a corridor two blocks to each side.
  std::vector<int> centre(static_cast<size_t>(height));
  for (int y = 0; y < height; ++y) {
    const double position = (y + 0.5) / scale - 0.5;
    const int above = std::clamp(static_cast<int>(std::floor(position)), 0, size.height - 1);
    const int below = std::min(above + 1, size.height - 1);
    const double fraction = std::clamp(position - above, 0.0, 1.0);
    const double column = coarse[static_cast<size_t>(above)] +
        (coarse[static_cast<size_t>(below)] - coarse[static_cast<size_t>(above)]) * fraction;
    int x = layout.shared.x + static_cast<int>(std::floor((column + 0.5) * scale + 0.5));
    // Keep a feasible path down the centre of the fine window, including
    // where rounding the interpolated block position moves it a pixel.
    if (!ranges.empty()) {
      SeamRange range = ranges[static_cast<size_t>(y)];
      if (y > 0) {
        const int previous = centre[static_cast<size_t>(y - 1)];
        range.reachable_from({previous, previous});
      }
      x = std::clamp(x, range.first, range.last);
    }
    centre[static_cast<size_t>(y)] = x;
  }
  const int reach = 2 * scale;
  cv::Mat fine(height, 2 * reach + 1, CV_32FC1, cv::Scalar(0.0f));
  cv::Mat fine_known(fine.size(), CV_8UC1, cv::Scalar(0));
  std::vector<int> shift(static_cast<size_t>(height), 0);
  for (int y = 0; y < height; ++y) {
    if (y > 0)
      shift[static_cast<size_t>(y)] = centre[static_cast<size_t>(y)] - centre[static_cast<size_t>(y - 1)];
    for (int column = 0; column <= 2 * reach; ++column) {
      const int x = centre[static_cast<size_t>(y)] - reach + column;
      float difference = 0.0f;
      // The seam column is the first pixel of the right camera, so it may be one past the canvas.
      if (x >= 0 && x < width && pixel_difference<T>(cameras, gain, x, y, &difference)) {
        fine.at<float>(y, column) = difference;
        fine_known.at<uint8_t>(y, column) = 255;
      }
    }
  }
  if (is_cancelled && is_cancelled())
    return Cancelled();
  average_known(&fine, fine_known);
  fine.setTo(outside, fine_known == 0);
  for (size_t y = 0; y < ranges.size(); ++y) {
    const int start = centre[y] - reach;
    SeamRange{ranges[y].first - start, ranges[y].last - start}.restrict_cost(fine, static_cast<int>(y));
  }
  const std::vector<int> refined = cheapest_path(fine, &shift);
  seam->resize(static_cast<size_t>(height));
  for (int y = 0; y < height; ++y)
    (*seam)[static_cast<size_t>(y)] =
        std::clamp(centre[static_cast<size_t>(y)] - reach + refined[static_cast<size_t>(y)], 0, width);
  return absl::OkStatus();
}

// Changes of label between neighbouring canvas pixels that a camera covers: the picture's camera
// boundary. `inside` has both cameras on both sides, which is the seam where it runs through the
// overlap. `on_edge` has a pixel only one camera covers, with that camera alone for `depth` pixels
// beyond it: a camera's image edge with the other camera's picture on its far side. A thinner
// strip of single coverage, as two outlines that cross at a shallow angle leave between them, is
// counted in neither: it is below what the seam's corridor can aim at and what a picture shows.
struct CameraBoundary {
  int64_t inside{0};
  int64_t on_edge{0};
};

CameraBoundary camera_boundary(
    const PanoramaMaps& maps,
    const std::array<Remap, 2>& cameras,
    const cv::Mat& labels,
    int depth) {
  // A covered pixel's label names a camera that covers it, so two neighbours with different labels
  // lie in different rectangles, a pixel apart: both are in the rectangles' intersection widened
  // by one pixel.
  const cv::Rect shared =
      cv::Rect(cameras[0].origin, cameras[0].map->x.size()) & cv::Rect(cameras[1].origin, cameras[1].map->x.size());
  const cv::Rect window = cv::Rect(shared.x - 1, shared.y - 1, shared.width + 2, shared.height + 2) &
      cv::Rect(0, 0, maps.canvas.width, maps.canvas.height);
  // 1 where camera 0 covers the pixel, 2 where camera 1 does.
  const auto coverage = [&cameras](int x, int y) {
    return static_cast<uint8_t>((cameras[0].covers(x, y) ? 1 : 0) | (cameras[1].covers(x, y) ? 2 : 0));
  };
  // Whether the single coverage of the pixel (x, y) goes on for `depth` pixels in a direction.
  const auto deep = [&](int x, int y, int dx, int dy, uint8_t single) {
    for (int step = 1; step < depth; ++step)
      if (coverage(x + step * dx, y + step * dy) != single)
        return false;
    return true;
  };
  std::atomic<int64_t> inside{0}, on_edge{0};
  const int chunk = 64;
  parallel_for((window.height + chunk - 1) / chunk, machine_threads(), [&](int index) {
    std::vector<uint8_t> above(static_cast<size_t>(window.width)), current(above.size());
    const auto cover = [&](int y, std::vector<uint8_t>* row) {
      for (int column = 0; column < window.width; ++column)
        (*row)[static_cast<size_t>(column)] = coverage(window.x + column, y);
    };
    // Counts the label change between a pixel and its neighbour one step back along (dx, dy).
    int64_t counted[2] = {0, 0};
    const auto count = [&](int x, int y, int dx, int dy, uint8_t here, uint8_t before) {
      if (here == 3 && before == 3)
        ++counted[0];
      else if ((here == 3 || deep(x, y, dx, dy, here)) && (before == 3 || deep(x - dx, y - dy, -dx, -dy, before)))
        ++counted[1];
    };
    const int first = window.y + index * chunk;
    if (index > 0)
      cover(first - 1, &above);
    for (int y = first; y < std::min(first + chunk, window.br().y); ++y) {
      cover(y, &current);
      const uint8_t* const row = labels.ptr<uint8_t>(y) + window.x;
      const uint8_t* const row_above = y > window.y ? labels.ptr<uint8_t>(y - 1) + window.x : nullptr;
      for (int column = 0; column < window.width; ++column) {
        const uint8_t here = current[static_cast<size_t>(column)];
        if (here == 0)
          continue;
        if (column > 0 && current[static_cast<size_t>(column) - 1] != 0 && row[column - 1] != row[column])
          count(window.x + column, y, 1, 0, here, current[static_cast<size_t>(column) - 1]);
        if (row_above != nullptr && above[static_cast<size_t>(column)] != 0 && row_above[column] != row[column])
          count(window.x + column, y, 0, 1, here, above[static_cast<size_t>(column)]);
      }
      std::swap(above, current);
    }
    inside += counted[0];
    on_edge += counted[1];
  });
  return {inside.load(), on_edge.load()};
}

// -------------------------------------------------------------------- blend ---

template <typename T>
constexpr T opaque() {
  return std::numeric_limits<T>::max();
}

// RGBA for the canvas pixels [begin, end) of one row: the first camera where it covers, else the
// second, else transparent black. `source`, when given, receives 0, 1 or 2 for those three cases.
template <typename T>
void prefer_span(
    const Remap& first,
    const Remap& second,
    int y,
    int begin,
    int end,
    T* out,
    uint8_t* source = nullptr) {
  struct Row {
    const uint16_t* x{nullptr};
    const uint16_t* y{nullptr};
    int begin{0};
    int end{0};
    const cv::Mat* still{nullptr};
    uint8_t index{0};
  };
  std::array<Row, 2> rows;
  size_t count = 0;
  uint8_t index = 0;
  for (const Remap* remap : {&first, &second}) {
    const int row = y - remap->origin.y;
    if (row >= 0 && row < remap->map->x.rows) {
      rows[count].x = remap->map->x.ptr<uint16_t>(row);
      rows[count].y = remap->map->y.ptr<uint16_t>(row);
      rows[count].begin = remap->origin.x;
      rows[count].end = remap->origin.x + remap->map->x.cols;
      rows[count].still = remap->still;
      rows[count].index = index;
      ++count;
    }
    ++index;
  }
  for (int x = begin; x < end; ++x, out += 4) {
    out[0] = out[1] = out[2] = out[3] = 0;
    uint8_t used = 2;
    for (size_t candidate = 0; candidate < count; ++candidate) {
      const Row& row = rows[candidate];
      if (x < row.begin || x >= row.end || row.x[x - row.begin] == kUnmapped)
        continue;
      const T* const pixel =
          row.still->template ptr<T>(row.y[x - row.begin]) + 3 * static_cast<size_t>(row.x[x - row.begin]);
      out[0] = pixel[2];
      out[1] = pixel[1];
      out[2] = pixel[0];
      out[3] = opaque<T>();
      used = row.index;
      break;
    }
    if (source != nullptr)
      source[x - begin] = used;
  }
}

// One still through its maps: the RGBA rows [first, first + rows) of the camera's rectangle.
template <typename T>
void remap_rows(const PanoramaCameraMap& map, const cv::Mat& still, int first, int rows, T* out) {
  for (int row = first; row < first + rows; ++row) {
    const uint16_t* const x = map.x.ptr<uint16_t>(row);
    const uint16_t* const y = map.y.ptr<uint16_t>(row);
    for (int column = 0; column < map.x.cols; ++column, out += 4) {
      if (x[column] == kUnmapped) {
        out[0] = out[1] = out[2] = out[3] = 0;
        continue;
      }
      const T* const pixel = still.ptr<T>(y[column]) + 3 * static_cast<size_t>(x[column]);
      out[0] = pixel[2];
      out[1] = pixel[1];
      out[2] = pixel[0];
      out[3] = opaque<T>();
    }
  }
}

// The canvas as rows of RGBA. Each camera's pixels are copies through its maps plus that camera's
// low-frequency correction, which fades to nothing away from the seam; at the seam the two
// corrected cameras differ only in detail finer than the lattice, and that cross-fades.
struct Composer {
  std::array<Remap, 2> cameras;
  cv::Size canvas;
  const PanoramaSeam* seam{nullptr};
  // Pixels between lattice cells.
  int scale{1};
  // CV_32FC3 in RGB order, one row a lattice row and 2 * kBlendHalfColumns columns: what a pixel
  // of the left camera adds and what a pixel of the right camera adds.
  cv::Mat left_add;
  cv::Mat right_add;
  // Per lattice row: the canvas column where its first lattice cell begins.
  std::vector<int> origin;

  const Remap& left() const {
    return cameras[static_cast<size_t>(seam->left_camera)];
  }
  const Remap& right() const {
    return cameras[static_cast<size_t>(1 - seam->left_camera)];
  }
};

// Laplacian-pyramid blend of the cameras' difference on the lattice, in the window's own
// coordinates, where the seam is the straight line down the middle: left_add is the sum over the
// bands of (band of (right - left)) x (low-pass of the step mask), and right_add is left_add minus
// the difference. Far left the first is exactly zero and far right the second is.
template <typename T>
absl::Status blend_lattice(Composer* composer, const std::function<bool()>& is_cancelled) {
  const int scale = composer->scale;
  const int rows = (composer->canvas.height + scale - 1) / scale;
  const int columns = 2 * kBlendHalfColumns;
  cv::Mat difference(rows, columns, CV_32FC3, cv::Scalar::all(0));
  std::vector<uint8_t> has_known(static_cast<size_t>(rows), 0);
  composer->origin.resize(static_cast<size_t>(rows));
  const Remap& left = composer->left();
  const Remap& right = composer->right();
  const int stride = std::max(1, scale / 4);
  std::atomic<bool> stopped{false};
  parallel_for(rows, machine_threads(), [&](int row) {
    if (stopped.load() || (is_cancelled && is_cancelled())) {
      stopped = true;
      return;
    }
    const int top = row * scale;
    const int origin =
        composer->seam->column[static_cast<size_t>(std::min(top + scale / 2, composer->canvas.height - 1))] -
        kBlendHalfColumns * scale;
    composer->origin[static_cast<size_t>(row)] = origin;
    cv::Vec3f* const values = difference.ptr<cv::Vec3f>(row);
    // The difference is only known where both cameras cover. Elsewhere in the row it continues
    // with the nearest known value, so a correction does not stop at the edge of the overlap.
    int last_known = -1;
    for (int column = 0; column < columns; ++column) {
      // The mean of (right - left) over sixteen pixels of the cell, as RGB.
      cv::Vec3f sum(0.0f, 0.0f, 0.0f);
      int count = 0;
      for (int y = top + stride / 2; y < std::min(top + scale, composer->canvas.height); y += stride) {
        for (int x = origin + column * scale + stride / 2; x < origin + (column + 1) * scale; x += stride) {
          const T* const first = covered_pixel<T>(left, x, y);
          const T* const second = first != nullptr ? covered_pixel<T>(right, x, y) : nullptr;
          if (second == nullptr)
            continue;
          for (int channel = 0; channel < 3; ++channel)
            sum[channel] += static_cast<float>(second[2 - channel]) - static_cast<float>(first[2 - channel]);
          ++count;
        }
      }
      if (count > 0) {
        values[column] = sum * (1.0f / static_cast<float>(count));
        if (last_known < 0)
          std::fill(values, values + column, values[column]);
        last_known = column;
      } else if (last_known >= 0) {
        values[column] = values[last_known];
      }
    }
    has_known[static_cast<size_t>(row)] = last_known >= 0 ? 1 : 0;
  });
  if (stopped.load())
    return Cancelled();
  // Rows without any overlap continue the nearest row above that has one, or else the first below.
  int nearest = -1;
  for (int row = 0; row < rows; ++row) {
    if (has_known[static_cast<size_t>(row)])
      nearest = row;
    else if (nearest >= 0)
      difference.row(nearest).copyTo(difference.row(row));
  }
  for (int row = 0; row < rows && !has_known[static_cast<size_t>(row)]; ++row) {
    int below = row + 1;
    while (below < rows && !has_known[static_cast<size_t>(below)])
      ++below;
    if (below < rows)
      difference.row(below).copyTo(difference.row(row));
  }

  int reductions = 0;
  while (reductions < kBlendReductions && (std::min(rows, columns) >> (reductions + 3)) > 0)
    ++reductions;
  std::vector<cv::Mat> levels(static_cast<size_t>(reductions) + 1);
  std::vector<cv::Mat> masks(levels.size());
  levels[0] = difference.clone();
  masks[0] = cv::Mat(1, columns, CV_32FC1, cv::Scalar(0.0f));
  masks[0].colRange(kBlendHalfColumns, columns).setTo(1.0f);
  for (size_t level = 1; level < levels.size(); ++level) {
    cv::pyrDown(levels[level - 1], levels[level]);
    cv::pyrDown(masks[level - 1], masks[level]);
  }
  cv::Mat expanded;
  for (size_t level = 0; level + 1 < levels.size(); ++level) {
    cv::pyrUp(levels[level + 1], expanded, levels[level].size());
    levels[level] -= expanded;
  }
  for (size_t level = 0; level < levels.size(); ++level) {
    const float* const mask = masks[level].ptr<float>(0);
    for (int row = 0; row < levels[level].rows; ++row) {
      cv::Vec3f* const values = levels[level].ptr<cv::Vec3f>(row);
      for (int column = 0; column < levels[level].cols; ++column)
        values[column] *= mask[column];
    }
  }
  for (size_t level = levels.size() - 1; level > 0; --level) {
    cv::pyrUp(levels[level], expanded, levels[level - 1].size());
    levels[level - 1] += expanded;
  }
  composer->left_add = levels[0];
  composer->right_add = levels[0] - difference;
  return absl::OkStatus();
}

// The correction at one canvas pixel: bilinear between the two nearest lattice rows, each of
// which has its own origin because the window follows the seam.
struct LatticeRows {
  const cv::Vec3f* rows[2]{nullptr, nullptr};
  int origins[2]{0, 0};
  float weight{0.0f};
  int columns{0};
  float pitch{1.0f};

  cv::Vec3f at(int x) const {
    cv::Vec3f values[2];
    for (int index = 0; index < 2; ++index) {
      const float position = (static_cast<float>(x - origins[index]) + 0.5f) * pitch - 0.5f;
      const int column = std::clamp(static_cast<int>(std::floor(position)), 0, columns - 1);
      const float fraction = std::clamp(position - static_cast<float>(column), 0.0f, 1.0f);
      const cv::Vec3f& near = rows[index][column];
      const cv::Vec3f& far = rows[index][std::min(column + 1, columns - 1)];
      values[index] = near + (far - near) * fraction;
    }
    return values[0] + (values[1] - values[0]) * weight;
  }
};

LatticeRows lattice_rows(const Composer& composer, const cv::Mat& field, int y) {
  LatticeRows result;
  const float position = (static_cast<float>(y) + 0.5f) / static_cast<float>(composer.scale) - 0.5f;
  const int above = std::clamp(static_cast<int>(std::floor(position)), 0, field.rows - 1);
  const int below = std::min(above + 1, field.rows - 1);
  result.rows[0] = field.ptr<cv::Vec3f>(above);
  result.rows[1] = field.ptr<cv::Vec3f>(below);
  result.origins[0] = composer.origin[static_cast<size_t>(above)];
  result.origins[1] = composer.origin[static_cast<size_t>(below)];
  result.weight = std::clamp(position - static_cast<float>(above), 0.0f, 1.0f);
  result.columns = field.cols;
  result.pitch = 1.0f / static_cast<float>(composer.scale);
  return result;
}

template <typename T>
void store(const cv::Vec3f& value, T* pixel) {
  for (int channel = 0; channel < 3; ++channel)
    pixel[channel] =
        static_cast<T>(std::clamp(std::floor(value[channel] + 0.5f), 0.0f, static_cast<float>(opaque<T>())));
}

template <typename T>
void compose_rows(const Composer& composer, int first, int rows, T* out) {
  const int width = composer.canvas.width;
  const int reach = kBlendHalfColumns * composer.scale;
  std::vector<uint8_t> source(2 * static_cast<size_t>(reach));
  T both[2][4];
  for (int y = first; y < first + rows; ++y, out += 4 * static_cast<size_t>(width)) {
    const int seam = composer.seam->column[static_cast<size_t>(y)];
    const int begin = std::clamp(seam - reach, 0, width);
    const int end = std::clamp(seam + reach, 0, width);
    prefer_span<T>(composer.left(), composer.right(), y, 0, begin, out);
    prefer_span<T>(
        composer.left(), composer.right(), y, begin, seam, out + 4 * static_cast<size_t>(begin), source.data());
    prefer_span<T>(
        composer.right(),
        composer.left(),
        y,
        seam,
        end,
        out + 4 * static_cast<size_t>(seam),
        source.data() + (seam - begin));
    prefer_span<T>(composer.right(), composer.left(), y, end, width, out + 4 * static_cast<size_t>(end));
    if (end <= begin)
      continue;
    const LatticeRows left_add = lattice_rows(composer, composer.left_add, y);
    const LatticeRows right_add = lattice_rows(composer, composer.right_add, y);
    for (int x = begin; x < end; ++x) {
      T* const pixel = out + 4 * static_cast<size_t>(x);
      if (pixel[3] == 0)
        continue;
      // Left of the seam the first choice was the left camera; right of it the right camera.
      const bool from_left = (source[static_cast<size_t>(x - begin)] == 0) == (x < seam);
      cv::Vec3f value(pixel[0], pixel[1], pixel[2]);
      value += from_left ? left_add.at(x) : right_add.at(x);
      if (x >= seam - kSeamRamp && x < seam + kSeamRamp) {
        // Where both cameras have the pixel, fine detail cross-fades across the seam.
        prefer_span<T>(composer.left(), composer.left(), y, x, x + 1, both[0]);
        prefer_span<T>(composer.right(), composer.right(), y, x, x + 1, both[1]);
        if (both[0][3] != 0 && both[1][3] != 0) {
          const float fraction = (static_cast<float>(x - (seam - kSeamRamp)) + 0.5f) / (2.0f * kSeamRamp);
          const cv::Vec3f from_first = cv::Vec3f(both[0][0], both[0][1], both[0][2]) + left_add.at(x);
          const cv::Vec3f from_second = cv::Vec3f(both[1][0], both[1][1], both[1][2]) + right_add.at(x);
          value = from_first + (from_second - from_first) * fraction;
        }
      }
      store<T>(value, pixel);
    }
  }
}

absl::StatusOr<Composer> make_composer(
    const PanoramaMaps& maps,
    const PanoramaSeam& seam,
    const std::array<cv::Mat, 2>& stills,
    const std::function<bool()>& is_cancelled) {
  hm::ScopedStepTimer timer("calibration", "render-blend");
  auto status = check_stills(maps, stills);
  if (!status.ok())
    return status;
  if (seam.column.size() != static_cast<size_t>(maps.canvas.height) || seam.left_camera < 0 || seam.left_camera > 1)
    return absl::InvalidArgumentError("Panorama seam does not match its canvas");
  for (const int column : seam.column)
    if (column < 0 || column > maps.canvas.width)
      return absl::InvalidArgumentError("Panorama seam leaves its canvas");
  Composer composer;
  composer.cameras = remaps(maps, &stills);
  composer.canvas = maps.canvas.size();
  composer.seam = &seam;
  composer.scale = std::clamp(std::min(maps.canvas.width, maps.canvas.height) / 64, 1, kMaximumSeamScale);
  try {
    status = stills[0].depth() == CV_8U ? blend_lattice<uint8_t>(&composer, is_cancelled)
                                        : blend_lattice<uint16_t>(&composer, is_cancelled);
  } catch (const cv::Exception& error) {
    return absl::InternalError(std::string("Unable to blend the panorama seam: ") + error.what());
  } catch (const std::bad_alloc&) {
    return absl::ResourceExhaustedError("Unable to allocate the panorama blend");
  }
  if (!status.ok())
    return status;
  return composer;
}

// ------------------------------------------------------------------- files ---

struct TiffImage {
  fs::path path;
  int width{0};
  int height{0};
  // 1: a coordinate map, or a camera's coverage. 4: RGB with unassociated alpha.
  int samples{1};
  int bits{16};
  // The panorama pixel of the image's corner.
  cv::Point position;
  // Strips filled at once.
  int workers{1};
  // zlib's level for the strips, or 0 for uncompressed strips.
  int deflate_level{0};
  const char* software{kClassicSoftware};
  // Fills `rows` rows from `first` into a contiguous buffer.
  std::function<void(int first, int rows, uint8_t* out)> fill;

  size_t stride() const {
    return static_cast<size_t>(width) * samples * (bits / 8);
  }
};

// Strips written in order by one thread while `workers` threads fill them, and synced: the
// validators that follow compare timestamps, which NFS only settles on commit. With a deflate
// level each worker also compresses its strip, as the one zlib stream libtiff's Adobe Deflate
// codec stores for it, so the file's bytes do not depend on the number of workers.
absl::Status write_tiff(const TiffImage& image, const std::function<bool()>& stopped) {
  hm::ScopedStepTimer timer("calibration", "render-write", image.path.filename().string());
  TIFF* const tiff = TIFFOpen(image.path.c_str(), "w");
  if (tiff == nullptr)
    return absl::InternalError("Unable to create " + image.path.string());
  struct Close {
    TIFF* tiff;
    ~Close() {
      if (tiff != nullptr)
        TIFFClose(tiff);
    }
  } close{tiff};
  const size_t stride = image.stride();
  const int rows_per_strip = std::clamp(static_cast<int>(kStripBytes / stride), 1, image.height);
  TIFFSetField(tiff, TIFFTAG_IMAGEWIDTH, static_cast<uint32_t>(image.width));
  TIFFSetField(tiff, TIFFTAG_IMAGELENGTH, static_cast<uint32_t>(image.height));
  TIFFSetField(tiff, TIFFTAG_BITSPERSAMPLE, image.bits);
  TIFFSetField(tiff, TIFFTAG_SAMPLESPERPIXEL, image.samples);
  TIFFSetField(tiff, TIFFTAG_SAMPLEFORMAT, SAMPLEFORMAT_UINT);
  const bool deflate = image.deflate_level > 0;
  TIFFSetField(tiff, TIFFTAG_COMPRESSION, deflate ? COMPRESSION_ADOBE_DEFLATE : COMPRESSION_NONE);
  TIFFSetField(tiff, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tiff, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tiff, TIFFTAG_PHOTOMETRIC, image.samples == 1 ? PHOTOMETRIC_MINISBLACK : PHOTOMETRIC_RGB);
  TIFFSetField(tiff, TIFFTAG_ROWSPERSTRIP, static_cast<uint32_t>(rows_per_strip));
  // One pixel a unit keeps the placement an exact integer for every reader that multiplies the
  // position by the resolution.
  TIFFSetField(tiff, TIFFTAG_RESOLUTIONUNIT, RESUNIT_NONE);
  TIFFSetField(tiff, TIFFTAG_XRESOLUTION, 1.0);
  TIFFSetField(tiff, TIFFTAG_YRESOLUTION, 1.0);
  TIFFSetField(tiff, TIFFTAG_XPOSITION, static_cast<double>(image.position.x));
  TIFFSetField(tiff, TIFFTAG_YPOSITION, static_cast<double>(image.position.y));
  TIFFSetField(tiff, TIFFTAG_SOFTWARE, image.software);
  if (image.samples == 4) {
    const uint16_t alpha = EXTRASAMPLE_UNASSALPHA;
    TIFFSetField(tiff, TIFFTAG_EXTRASAMPLES, 1, &alpha);
  }
  const int strips = (image.height + rows_per_strip - 1) / rows_per_strip;
  const int workers = std::clamp(image.workers, 1, strips);
  const size_t strip_bytes = stride * static_cast<size_t>(rows_per_strip);
  // The strips are written as they will be stored, in the file's byte order, which is the host's:
  // libtiff neither compresses nor swaps a raw strip.
  std::vector<std::vector<uint8_t>> buffers, compressed;
  std::vector<uLongf> compressed_bytes(static_cast<size_t>(workers), 0);
  try {
    buffers.assign(static_cast<size_t>(workers), std::vector<uint8_t>(strip_bytes));
    if (deflate)
      compressed.assign(static_cast<size_t>(workers), std::vector<uint8_t>(::compressBound(strip_bytes)));
  } catch (const std::bad_alloc&) {
    return absl::ResourceExhaustedError("Unable to allocate panorama strips");
  }
  std::atomic<bool> failed{false};
  for (int strip = 0; strip < strips; strip += workers) {
    if (stopped && stopped())
      return Cancelled();
    const int group = std::min(workers, strips - strip);
    parallel_for(group, group, [&](int index) {
      const size_t worker = static_cast<size_t>(index);
      const int first = (strip + index) * rows_per_strip;
      const int rows = std::min(rows_per_strip, image.height - first);
      image.fill(first, rows, buffers[worker].data());
      if (!deflate)
        return;
      compressed_bytes[worker] = compressed[worker].size();
      if (::compress2(
              compressed[worker].data(),
              &compressed_bytes[worker],
              buffers[worker].data(),
              stride * static_cast<size_t>(rows),
              image.deflate_level) != Z_OK)
        failed = true;
    });
    if (failed.load())
      return absl::InternalError("Unable to compress " + image.path.string());
    for (int index = 0; index < group; ++index) {
      const size_t worker = static_cast<size_t>(index);
      const int first = (strip + index) * rows_per_strip;
      const tmsize_t bytes = deflate ? static_cast<tmsize_t>(compressed_bytes[worker])
                                     : static_cast<tmsize_t>(stride) * std::min(rows_per_strip, image.height - first);
      if (TIFFWriteRawStrip(
              tiff,
              static_cast<uint32_t>(strip + index),
              deflate ? compressed[worker].data() : buffers[worker].data(),
              bytes) != bytes)
        return absl::InternalError("Unable to write " + image.path.string());
    }
  }
  struct stat written{};
  if (TIFFFlush(tiff) != 1 || ::fsync(TIFFFileno(tiff)) != 0 || ::fstat(TIFFFileno(tiff), &written) != 0)
    return absl::InternalError("Unable to finish " + image.path.string() + ": " + std::strerror(errno));
  timer.set_detail(image.path.filename().string() + " " + std::to_string(written.st_size) + " bytes");
  close.tiff = nullptr;
  TIFFClose(tiff);
  return absl::OkStatus();
}

absl::Status write_file(const fs::path& path, const std::vector<unsigned char>& bytes) {
  const int descriptor = ::open(path.c_str(), O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0666);
  if (descriptor < 0)
    return absl::InternalError("Unable to create " + path.string() + ": " + std::strerror(errno));
  size_t written = 0;
  bool ok = true;
  while (ok && written < bytes.size()) {
    const ssize_t count = ::write(descriptor, bytes.data() + written, bytes.size() - written);
    if (count < 0 && errno == EINTR)
      continue;
    ok = count > 0;
    written += ok ? static_cast<size_t>(count) : 0;
  }
  ok = ok && ::fsync(descriptor) == 0;
  const std::string message = ok ? std::string() : std::strerror(errno);
  if (::close(descriptor) != 0 && ok)
    return absl::InternalError("Unable to close " + path.string() + ": " + std::strerror(errno));
  return ok ? absl::OkStatus() : absl::InternalError("Unable to write " + path.string() + ": " + message);
}

// 8-bit grey, or one bit a pixel for labels that are 0 and 255: every reader expands those to
// the same two values.
absl::Status encode_seam(const cv::Mat& labels, bool bilevel, std::vector<unsigned char>* encoded) {
  hm::ScopedStepTimer timer("calibration", "render-encode", "seam_file.png");
  try {
    const std::vector<int> parameters = bilevel ? std::vector<int>{cv::IMWRITE_PNG_BILEVEL, 1} : std::vector<int>{};
    if (!cv::imencode(".png", labels, *encoded, parameters) || encoded->empty())
      return absl::InternalError("Unable to encode seam_file.png");
  } catch (const cv::Exception& error) {
    return absl::InternalError(std::string("Unable to encode seam_file.png: ") + error.what());
  }
  return absl::OkStatus();
}

absl::Status write_seam(const fs::path& path, const std::vector<unsigned char>& encoded) {
  hm::ScopedStepTimer timer(
      "calibration", "render-write", path.filename().string() + " " + std::to_string(encoded.size()) + " bytes");
  return write_file(path, encoded);
}

// The canvas the scoreboard selector shows the operator, as 8-bit BGR. It is
// composed here, from the maps and the seam this render publishes, so corners
// picked on it are corners the cropper samples. The alternative this replaces
// captured a frame from a running graph, which can belong to another
// calibration: neither the canvas size nor the stitched-output generation
// catches that when the two calibrations agree on both, and the overlay then
// samples a window beside the scoreboard.
absl::Status write_scoreboard_canvas(
    const fs::path& path,
    const Composer& composer,
    const cv::Size& size,
    bool narrow,
    const std::function<bool()>& stopped) {
  hm::ScopedStepTimer timer("calibration", "render-write", "s.png");
  cv::Mat picture;
  try {
    picture.create(size, CV_8UC3);
  } catch (const cv::Exception&) {
    return absl::ResourceExhaustedError("Unable to allocate the scoreboard selector canvas");
  }
  // One band a task, as the panorama's own writer takes them, so the rows a
  // thread composes stay small beside the picture itself.
  constexpr int kChunk = 64;
  try {
    parallel_for((size.height + kChunk - 1) / kChunk, machine_threads(), [&](int index) {
      if (stopped && stopped())
        return;
      const int first = index * kChunk;
      const int rows = std::min(kChunk, size.height - first);
      cv::Mat band(rows, size.width, narrow ? CV_8UC4 : CV_16UC4);
      if (narrow)
        compose_rows<uint8_t>(composer, first, rows, band.ptr<uint8_t>());
      else
        compose_rows<uint16_t>(composer, first, rows, band.ptr<uint16_t>());
      cv::Mat narrowed;
      if (narrow)
        narrowed = band;
      else
        band.convertTo(narrowed, CV_8UC4, 1.0 / 257.0);
      cv::Mat destination = picture.rowRange(first, first + rows);
      cv::cvtColor(narrowed, destination, cv::COLOR_RGBA2BGR);
    });
  } catch (const std::bad_alloc&) {
    return absl::ResourceExhaustedError("Unable to allocate the scoreboard selector canvas rows");
  } catch (const cv::Exception& error) {
    return absl::InternalError(std::string("Unable to compose the scoreboard selector canvas: ") + error.what());
  } catch (const std::exception& error) {
    return absl::InternalError(std::string("Unable to compose the scoreboard selector canvas: ") + error.what());
  }
  if (stopped && stopped())
    return Cancelled();
  std::vector<unsigned char> encoded;
  try {
    if (!cv::imencode(".png", picture, encoded) || encoded.empty())
      return absl::InternalError("Unable to encode s.png");
  } catch (const cv::Exception& error) {
    return absl::InternalError(std::string("Unable to encode s.png: ") + error.what());
  } catch (const std::bad_alloc&) {
    return absl::ResourceExhaustedError("Unable to allocate the s.png encoder state");
  }
  return write_file(path, encoded);
}

struct PngHeader {
  cv::Size size;
  int bits{0};
};

absl::StatusOr<PngHeader> read_png_header(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  unsigned char bytes[26] = {};
  static constexpr unsigned char kSignature[8] = {137, 80, 78, 71, 13, 10, 26, 10};
  if (!input.read(reinterpret_cast<char*>(bytes), sizeof(bytes)) || std::memcmp(bytes, kSignature, 8) != 0 ||
      std::memcmp(bytes + 12, "IHDR", 4) != 0) {
    return Declined(path.filename().string() + " is not a PNG still");
  }
  const auto number = [&](int offset) {
    return (static_cast<uint32_t>(bytes[offset]) << 24) | (static_cast<uint32_t>(bytes[offset + 1]) << 16) |
        (static_cast<uint32_t>(bytes[offset + 2]) << 8) | static_cast<uint32_t>(bytes[offset + 3]);
  };
  const uint32_t width = number(16), height = number(20);
  if (width == 0 || height == 0 || width > 65535 || height > 65535)
    return Declined(path.filename().string() + " has an unsupported size");
  PngHeader header;
  header.size = cv::Size(static_cast<int>(width), static_cast<int>(height));
  header.bits = bytes[24];
  return header;
}

// The size and depth of a still: of the image a caller handed over, or from its file's header.
absl::StatusOr<PngHeader> still_header(const cv::Mat& handed, const fs::path& path) {
  if (handed.empty())
    return read_png_header(path);
  if (handed.type() != CV_8UC3 && handed.type() != CV_8UC4 && handed.type() != CV_16UC3)
    return Declined(path.filename().string() + " was handed over as an image no still is encoded from");
  PngHeader header;
  header.size = handed.size();
  header.bits = handed.depth() == CV_8U ? 8 : 16;
  return header;
}

void remove_outputs(const fs::path& directory) {
  for (const char* name : kOutputs) {
    std::error_code ignored;
    fs::remove(directory / name, ignored);
  }
}

absl::Status render_artifacts(
    const fs::path& directory,
    const PanoramaArtifactOptions& options,
    bool compact,
    hm::ScopedStepTimer* total) {
  std::string project;
  {
    std::ifstream input(directory / "autooptimiser_out.pto", std::ios::binary);
    std::ostringstream contents;
    contents << input.rdbuf();
    if (!input)
      return Declined("the optimized project cannot be read");
    project = contents.str();
  }
  PanoramaGeometry geometry;
  {
    auto parsed = ReadPanoramaGeometry(project);
    if (!parsed.ok())
      return parsed.status();
    geometry = *parsed;
  }
  const std::array<fs::path, 2> still_paths{directory / "left.png", directory / "right.png"};
  int bits = 0;
  for (size_t camera = 0; camera < 2; ++camera) {
    auto header = still_header(options.stills[camera], still_paths[camera]);
    if (!header.ok())
      return header.status();
    if (header->size != geometry.sources[camera])
      return Declined(still_paths[camera].filename().string() + " is not the size its project line gives");
    if ((header->bits != 8 && header->bits != 16) || (camera == 1 && header->bits != bits))
      return Declined("the stills are not both 8-bit or both 16-bit");
    bits = header->bits;
  }

  // The stills decode while the maps are made; nothing else needs them until the seam. A still
  // that was handed over is not decoded and prints no record. It becomes what cv::imread gives for
  // its PNG: the same BGR samples, without an alpha channel.
  std::array<cv::Mat, 2> stills;
  std::array<std::future<absl::Status>, 2> decoded;
  const auto decode = [&](size_t camera) -> absl::Status {
    const cv::Mat& handed = options.stills[camera];
    std::optional<hm::ScopedStepTimer> timer;
    if (handed.empty())
      timer.emplace("calibration", "render-decode", still_paths[camera].filename().string());
    try {
      if (handed.empty())
        stills[camera] = cv::imread(still_paths[camera].string(), cv::IMREAD_COLOR | cv::IMREAD_ANYDEPTH);
      else if (handed.channels() == 4)
        cv::cvtColor(handed, stills[camera], cv::COLOR_BGRA2BGR);
      else
        stills[camera] = handed;
    } catch (const cv::Exception& error) {
      return Declined(still_paths[camera].filename().string() + " cannot be decoded: " + error.what());
    }
    if (stills[camera].size() != geometry.sources[camera] || stills[camera].type() != (bits == 8 ? CV_8UC3 : CV_16UC3))
      return Declined(still_paths[camera].filename().string() + " cannot be decoded as its header describes");
    return absl::OkStatus();
  };
  for (size_t camera = 0; camera < 2; ++camera) {
    try {
      decoded[camera] = std::async(std::launch::async, decode, camera);
    } catch (const std::system_error&) {
      // Without a thread for it the still is decoded here, before the maps.
      std::promise<absl::Status> here;
      here.set_value(decode(camera));
      decoded[camera] = here.get_future();
    }
  }

  PanoramaMaps maps;
  {
    auto computed = ComputePanoramaMaps(geometry, options.transform, options.is_cancelled);
    if (!computed.ok())
      return computed.status();
    maps = std::move(*computed);
  }
  // What is published must pass the validators that read it back: the sides and pixels of an
  // image, and the bytes of an uncompressed TIFF with its header.
  const int64_t pixel_bytes = 4 * bits / 8;
  const int64_t limit = static_cast<int64_t>(maximum_stitch_artifact_bytes("panorama.tif")) - 1024 * 1024;
  for (const cv::Rect& rectangle : {maps.cameras[0].rectangle, maps.cameras[1].rectangle, maps.canvas}) {
    const int64_t pixels = static_cast<int64_t>(rectangle.width) * rectangle.height;
    if (rectangle.width > kMaximumImageSide || rectangle.height > kMaximumImageSide || pixels > kMaximumImagePixels ||
        pixels * pixel_bytes > limit)
      return Declined(
          "an uncompressed " + size_text(rectangle.width, rectangle.height) +
          " image exceeds the artifact size limits");
  }
  {
    // These are the last reasons to decline before a file exists. A still that does not decode
    // and a seam that would follow an image edge are found once the first writers have started,
    // and RenderPanoramaArtifacts removes what they wrote.
    auto layout = seam_layout(maps);
    if (!layout.ok())
      return layout.status();
  }
  total->set_detail(
      "canvas " + size_text(maps.canvas.width, maps.canvas.height) + "+" + std::to_string(maps.canvas.x) + "+" +
      std::to_string(maps.canvas.y) + " grid " + std::to_string(maps.grid_step) + (compact ? " compact" : " classic"));

  // Declared before the writers: their threads read both until they are joined.
  PanoramaSeam seam;
  std::optional<Composer> composer;
  Tasks writers(options.is_cancelled);
  const auto stopped = [&writers] { return writers.stopped(); };
  const char* const software = compact ? kCompactSoftware : kClassicSoftware;
  for (size_t camera = 0; camera < 2; ++camera) {
    const std::string prefix = "mapping_000" + std::to_string(camera);
    for (const bool vertical : {false, true}) {
      TiffImage image;
      image.path = directory / (prefix + (vertical ? "_y.tif" : "_x.tif"));
      image.width = maps.cameras[camera].rectangle.width;
      image.height = maps.cameras[camera].rectangle.height;
      image.position = maps.cameras[camera].rectangle.tl();
      image.software = software;
      if (compact) {
        image.deflate_level = kMapDeflateLevel;
        image.workers = kMapWorkers;
      }
      const cv::Mat values = vertical ? maps.cameras[camera].y : maps.cameras[camera].x;
      image.fill = [values, bytes = image.stride()](int first, int rows, uint8_t* out) {
        for (int row = 0; row < rows; ++row)
          std::memcpy(out + static_cast<size_t>(row) * bytes, values.ptr(first + row), bytes);
      };
      writers.Start([image, stopped] { return write_tiff(image, stopped); });
    }
    if (!compact)
      continue;
    // The compact mapping_000N.tif: the camera's rectangle and placement over one sample a pixel,
    // which says where the camera has a source pixel. It needs the maps alone, so all six
    // mapping files are under way before the stills have decoded.
    TiffImage image;
    image.path = directory / (prefix + ".tif");
    image.width = maps.cameras[camera].rectangle.width;
    image.height = maps.cameras[camera].rectangle.height;
    image.bits = 8;
    image.position = maps.cameras[camera].rectangle.tl();
    image.software = software;
    image.deflate_level = kMapDeflateLevel;
    const cv::Mat columns = maps.cameras[camera].x;
    image.fill = [columns](int first, int rows, uint8_t* out) {
      for (int row = first; row < first + rows; ++row) {
        const uint16_t* const x = columns.ptr<uint16_t>(row);
        for (int column = 0; column < columns.cols; ++column)
          *out++ = x[column] == kUnmapped ? 0 : 255;
      }
    };
    writers.Start([image, stopped] { return write_tiff(image, stopped); });
  }

  for (size_t camera = 0; camera < 2; ++camera) {
    const absl::Status status = decoded[camera].get();
    if (!status.ok()) {
      if (camera == 0)
        (void)decoded[1].get();
      return status;
    }
  }
  if (writers.stopped())
    return writers.Wait().ok() ? Cancelled() : writers.Wait();
  // The classic mapping_000N.tif: the camera's still through its maps.
  for (size_t camera = 0; camera < 2 && !compact; ++camera) {
    TiffImage image;
    image.path = directory / ("mapping_000" + std::to_string(camera) + ".tif");
    image.width = maps.cameras[camera].rectangle.width;
    image.height = maps.cameras[camera].rectangle.height;
    image.samples = 4;
    image.bits = bits;
    image.position = maps.cameras[camera].rectangle.tl();
    image.workers = 4;
    const PanoramaCameraMap* const map = &maps.cameras[camera];
    const cv::Mat* const still = &stills[camera];
    image.fill = [map, still, bits](int first, int rows, uint8_t* out) {
      if (bits == 8)
        remap_rows<uint8_t>(*map, *still, first, rows, out);
      else
        remap_rows<uint16_t>(*map, *still, first, rows, reinterpret_cast<uint16_t*>(out));
    };
    writers.Start([image, stopped] { return write_tiff(image, stopped); });
  }
  // Every writer so far writes a mapping file.
  const size_t mapping_writers = writers.started();

  {
    auto computed = ComputePanoramaSeam(maps, stills, stopped);
    if (!computed.ok()) {
      const absl::Status failed = writers.Wait();
      return failed.ok() ? computed.status() : failed;
    }
    seam = std::move(*computed);
  }
  {
    auto made = make_composer(maps, seam, stills, stopped);
    if (!made.ok()) {
      const absl::Status failed = writers.Wait();
      return failed.ok() ? made.status() : failed;
    }
    composer = std::move(*made);
  }
  {
    TiffImage image;
    image.path = directory / "panorama.tif";
    image.width = maps.canvas.width;
    image.height = maps.canvas.height;
    image.samples = 4;
    image.bits = bits;
    image.position = maps.canvas.tl();
    image.workers = compact ? std::min(kCompactPanoramaWorkers, machine_threads()) : kClassicPanoramaWorkers;
    image.software = software;
    const Composer* const rows_of = &*composer;
    image.fill = [rows_of, bits](int first, int rows, uint8_t* out) {
      if (bits == 8)
        compose_rows<uint8_t>(*rows_of, first, rows, out);
      else
        compose_rows<uint16_t>(*rows_of, first, rows, reinterpret_cast<uint16_t*>(out));
    };
    writers.Start([image, stopped] { return write_tiff(image, stopped); });
  }
  // One bit a pixel in the compact form, when the labels hold both cameras: a uniform seam
  // keeps the 8-bit form its readers require of one.
  const int right_pixels = compact ? cv::countNonZero(seam.labels) : 0;
  const bool bilevel = right_pixels > 0 && static_cast<size_t>(right_pixels) < seam.labels.total();
  // HockeyMON's blender takes a mapping file newer than the seam for a stale seam and builds its
  // own. The seam is therefore written once all six mapping files are complete and synced. It is
  // encoded meanwhile, and the panorama is still being written when it lands.
  std::vector<unsigned char> encoded_seam;
  absl::Status status = encode_seam(seam.labels, bilevel, &encoded_seam);
  const absl::Status mapped = writers.WaitFor(mapping_writers);
  if (status.ok())
    status = mapped;
  if (status.ok() && !writers.stopped())
    status = write_seam(directory / "seam_file.png", encoded_seam);
  const absl::Status finished = writers.Wait();
  if (status.ok())
    status = finished;
  if (status.ok() && options.is_cancelled && options.is_cancelled())
    status = Cancelled();
  // After the writers, not beside them: the picture is composed a second time
  // rather than held through the panorama's own streaming write, which keeps
  // that write's peak memory where it was. Calibration pays the pass once.
  if (status.ok())
    status = write_scoreboard_canvas(directory / "s.png", *composer, maps.canvas.size(), bits == 8, stopped);
  // Every writer has ended: nothing reads the maps or the labels any more.
  if (status.ok() && options.rendered != nullptr) {
    options.rendered->maps = std::move(maps);
    options.rendered->labels = std::move(seam.labels);
  }
  return status;
}

} // namespace

absl::Status PanoramaRenderDeclined(std::string reason) {
  return absl::UnimplementedError(std::move(reason));
}

bool IsPanoramaRenderDeclined(const absl::Status& status) {
  return absl::IsUnimplemented(status);
}

PanoramaTransform PanoTrafoTransform(
    std::string executable,
    std::filesystem::path project,
    std::function<bool()> is_cancelled) {
  return [executable = std::move(executable), project = std::move(project), is_cancelled = std::move(is_cancelled)](
             int camera, const std::vector<cv::Point>& panorama, std::vector<cv::Point2d>* source) -> absl::Status {
    hm::ScopedStepTimer timer(
        "calibration",
        "render-transform",
        "camera " + std::to_string(camera) + " " + std::to_string(panorama.size()) + " points");
    std::string points;
    points.reserve(panorama.size() * 14);
    for (const cv::Point& point : panorama) {
      char line[32];
      const int length = std::snprintf(line, sizeof(line), "%d %d\n", point.x, point.y);
      points.append(line, static_cast<size_t>(length));
    }
    std::string printed, errors;
    const absl::Status status = run_with_memory_streams(
        {executable, "-r", project.string(), std::to_string(camera)},
        points,
        panorama.size() * 128 + 4096,
        &printed,
        &errors,
        is_cancelled);
    if (!status.ok())
      return status;
    source->clear();
    source->reserve(panorama.size());
    const char* cursor = printed.data();
    const char* const end = cursor + printed.size();
    const auto number = [&](double* value) {
      while (cursor < end && (*cursor == ' ' || *cursor == '\t' || *cursor == '\r' || *cursor == '\n'))
        ++cursor;
      const char* const begin = cursor;
      while (cursor < end && *cursor != ' ' && *cursor != '\t' && *cursor != '\r' && *cursor != '\n')
        ++cursor;
      // Hugin prints nan and inf for rays a projection cannot reach.
      return cursor > begin && absl::SimpleAtod(absl::string_view(begin, static_cast<size_t>(cursor - begin)), value);
    };
    for (;;) {
      cv::Point2d value;
      if (!number(&value.x)) {
        if (cursor == end)
          break;
        return absl::InternalError("pano_trafo printed something other than coordinates");
      }
      if (!number(&value.y))
        return absl::InternalError("pano_trafo printed something other than coordinates");
      source->push_back(value);
    }
    return absl::OkStatus();
  };
}

absl::StatusOr<PanoramaGeometry> ReadPanoramaGeometry(const std::string& pto) {
  PanoramaGeometry geometry;
  cv::Size canvas;
  bool have_panorama = false, have_crop = false;
  size_t images = 0;
  std::vector<int> numbers;
  std::istringstream lines(pto);
  for (std::string line; std::getline(lines, line);) {
    if (line.rfind("k ", 0) == 0)
      return Declined("the project masks its images");
    if (line.rfind("#-hugin", 0) == 0 && line.find(" disabled") != std::string::npos)
      return Declined("the project disables an image");
    const bool panorama = line.rfind("p ", 0) == 0;
    if (!panorama && line.rfind("i ", 0) != 0)
      continue;
    if (panorama && have_panorama)
      return Declined("the project has more than one panorama line");
    if (!panorama && images == 2)
      return Declined("the project does not have exactly two images");
    cv::Size size;
    for (const std::string& field : pto_fields(line)) {
      if (field.size() < 2)
        continue;
      if (field[0] == 'w' && field_numbers(field, &numbers) && numbers.size() == 1)
        size.width = numbers[0];
      else if (field[0] == 'h' && field_numbers(field, &numbers) && numbers.size() == 1)
        size.height = numbers[0];
      else if (!panorama && (field[0] == 'S' || field[0] == 'C'))
        return Declined("the project crops a source image");
      else if (panorama && field[0] == 'S') {
        if (!field_numbers(field, &numbers) || numbers.size() != 4 || numbers[0] >= numbers[1] ||
            numbers[2] >= numbers[3])
          return Declined("the project has an invalid crop");
        geometry.crop = cv::Rect(numbers[0], numbers[2], numbers[1] - numbers[0], numbers[3] - numbers[2]);
        have_crop = true;
      }
    }
    if (size.width <= 0 || size.height <= 0)
      return Declined("the project has a line without a size");
    if (panorama) {
      canvas = size;
      have_panorama = true;
    } else {
      // 65535 is the maps' unmapped value, so the last addressable source pixel is 65534.
      if (size.width > 65535 || size.height > 65535)
        return Declined("a source image is too large for uint16 coordinate maps");
      geometry.sources[images++] = size;
    }
  }
  if (!have_panorama || images != 2)
    return Declined("the project does not have one panorama and two images");
  if (canvas.width > kMaximumCanvasDimension || canvas.height > kMaximumCanvasDimension)
    return Declined("the project's canvas is too large for integer panorama coordinates");
  const cv::Rect whole(0, 0, canvas.width, canvas.height);
  if (!have_crop)
    geometry.crop = whole;
  if ((geometry.crop & whole) != geometry.crop)
    return Declined("the project's crop lies outside its canvas");
  return geometry;
}

absl::StatusOr<PanoramaMaps> ComputePanoramaMaps(
    const PanoramaGeometry& geometry,
    const PanoramaTransform& transform,
    const std::function<bool()>& is_cancelled) {
  const cv::Rect& crop = geometry.crop;
  if (!transform || crop.width <= 0 || crop.height <= 0)
    return absl::InvalidArgumentError("Panorama maps need a transform and a non-empty crop");
  if (crop.x < 0 || crop.y < 0 || crop.x > kMaximumCanvasDimension - crop.width ||
      crop.y > kMaximumCanvasDimension - crop.height)
    return absl::InvalidArgumentError("Panorama maps need a crop inside a canvas of at most 2^30 pixels a side");
  for (const cv::Size& source : geometry.sources)
    if (source.width <= 0 || source.height <= 0 || source.width > 65535 || source.height > 65535)
      return absl::InvalidArgumentError("Panorama source images must fit uint16 coordinate maps");

  const int step = grid_step(crop);
  const int nx = (crop.width - 1) / step + 4;
  const int ny = (crop.height - 1) / step + 4;
  // The crop bounds the grid, not the maps: those are sized by what each camera covers.
  if (static_cast<int64_t>(nx) * ny > kMaximumGridNodes)
    return Declined(
        "a " + size_text(crop.width, crop.height) + " panorama needs " + std::to_string(static_cast<int64_t>(nx) * ny) +
        " transform evaluations a camera, more than " + std::to_string(kMaximumGridNodes));
  std::array<CameraWork, 2> work;
  try {
    const std::vector<cv::Point> nodes = grid_nodes(crop, step, nx, ny);
    absl::Status status = for_both_cameras([&](int camera) -> absl::Status {
      std::vector<cv::Point2d> source;
      const absl::Status evaluated = evaluate(transform, camera, nodes, &source);
      if (!evaluated.ok())
        return evaluated;
      CameraWork& current = work[static_cast<size_t>(camera)];
      current.camera = camera;
      current.source = geometry.sources[static_cast<size_t>(camera)];
      current.crop = crop.size();
      current.grid = make_grid(step, nx, ny, source);
      current.weights = lagrange_weights(step);
      classify_cells(&current);
      return absl::OkStatus();
    });
    if (!status.ok())
      return status;
    for (CameraWork& current : work) {
      if (is_cancelled && is_cancelled())
        return Cancelled();
      status = interpolate_maps(&current, is_cancelled);
      if (!status.ok())
        return status;
      status = check_grid(current, crop);
      if (!status.ok())
        return status;
    }
    hm::ScopedStepTimer guard("calibration", "render-guard");
    status = for_both_cameras([&](int camera) -> absl::Status {
      const CameraWork& current = work[static_cast<size_t>(camera)];
      const std::vector<cv::Point> pixels = guard_pixels(current);
      std::vector<cv::Point> panorama;
      panorama.reserve(pixels.size());
      for (const cv::Point& pixel : pixels)
        panorama.push_back(crop.tl() + pixel);
      std::vector<cv::Point2d> exact;
      const absl::Status evaluated = evaluate(transform, camera, panorama, &exact);
      if (!evaluated.ok())
        return evaluated;
      return check_samples(current, crop, pixels, exact);
    });
    if (!status.ok())
      return status;
  } catch (const std::bad_alloc&) {
    return absl::ResourceExhaustedError("Unable to allocate the panorama transform grid");
  } catch (const std::exception& error) {
    return absl::InternalError(std::string("Unable to compute the panorama maps: ") + error.what());
  }
  if (is_cancelled && is_cancelled())
    return Cancelled();

  PanoramaMaps maps;
  maps.grid_step = step;
  for (size_t camera = 0; camera < 2; ++camera) {
    const CameraWork& current = work[camera];
    const cv::Rect within(current.covered.tl() - current.area.tl(), current.covered.size());
    maps.cameras[camera].rectangle = cv::Rect(crop.tl() + current.covered.tl(), current.covered.size());
    maps.cameras[camera].source = current.source;
    maps.cameras[camera].x = current.x(within);
    maps.cameras[camera].y = current.y(within);
  }
  maps.canvas = maps.cameras[0].rectangle | maps.cameras[1].rectangle;
  return maps;
}

absl::StatusOr<PanoramaSeam> ComputePanoramaSeam(
    const PanoramaMaps& maps,
    const std::array<cv::Mat, 2>& stills,
    const std::function<bool()>& is_cancelled) {
  hm::ScopedStepTimer timer("calibration", "render-seam");
  auto status = check_stills(maps, stills);
  if (!status.ok())
    return status;
  PanoramaSeam seam;
  try {
    Layout layout;
    {
      auto found = seam_layout(maps);
      if (!found.ok())
        return found.status();
      layout = std::move(*found);
    }
    const auto cameras = remaps(maps, &stills);
    seam.left_camera = layout.left;
    // Left and right, not first and second: which camera is which must not move the seam.
    const std::array<Remap, 2> sides{
        cameras[static_cast<size_t>(layout.left)], cameras[static_cast<size_t>(1 - layout.left)]};
    std::vector<SeamRange> ranges;
    const auto search = [&]() -> absl::Status {
      const auto path = stills[0].depth() == CV_8U
          ? find_seam<uint8_t>(maps, sides, layout, ranges, is_cancelled, &seam.column)
          : find_seam<uint16_t>(maps, sides, layout, ranges, is_cancelled, &seam.column);
      if (!path.ok())
        return path;
      const int height = maps.canvas.height, width = maps.canvas.width;
      seam.labels.create(height, width, CV_8UC1);
      const uint8_t left_label = layout.left == 0 ? 0 : 255;
      std::atomic<bool> stopped{false};
      const int chunk = 64;
      parallel_for((height + chunk - 1) / chunk, machine_threads(), [&](int index) {
        if (stopped.load() || (is_cancelled && is_cancelled())) {
          stopped = true;
          return;
        }
        for (int y = index * chunk; y < std::min(height, (index + 1) * chunk); ++y) {
          uint8_t* const labels = seam.labels.ptr<uint8_t>(y);
          const int column = seam.column[static_cast<size_t>(y)];
          std::fill_n(labels, column, left_label);
          std::fill_n(labels + column, width - column, static_cast<uint8_t>(255 - left_label));
          // Coverage decides wherever exactly one camera has the pixel.
          std::array<const uint16_t*, 2> rows{nullptr, nullptr};
          for (size_t camera = 0; camera < 2; ++camera) {
            const int row = y - cameras[camera].origin.y;
            if (row >= 0 && row < cameras[camera].map->x.rows)
              rows[camera] = cameras[camera].map->x.ptr<uint16_t>(row);
          }
          for (size_t camera = 0; camera < 2; ++camera) {
            if (rows[camera] == nullptr)
              continue;
            const int begin = cameras[camera].origin.x;
            const int other_begin = cameras[1 - camera].origin.x;
            const int other_end = other_begin + cameras[1 - camera].map->x.cols;
            const uint16_t* const other = rows[1 - camera];
            for (int x = begin; x < begin + cameras[camera].map->x.cols; ++x) {
              if (rows[camera][x - begin] == kUnmapped)
                continue;
              if (other != nullptr && x >= other_begin && x < other_end && other[x - other_begin] != kUnmapped)
                continue;
              labels[x] = camera == 0 ? 0 : 255;
            }
          }
        }
      });
      if (stopped.load())
        return Cancelled();
      const CameraBoundary boundary = camera_boundary(maps, cameras, seam.labels, 2 * layout.scale);
      seam.boundary_pixels = boundary.inside + boundary.on_edge;
      seam.edge_pixels = boundary.on_edge;
      return absl::OkStatus();
    };
    const auto follows_edge = [&] {
      return seam.edge_pixels > kMaximumSeamEdgePixels ||
          seam.edge_pixels * 100 > seam.boundary_pixels * kMaximumSeamEdgePercent;
    };
    status = search();
    if (!status.ok())
      return status;
    // Preserve every accepted seam. Only retry an unsafe one, measuring the
    // new labels against exactly the same limits as the first attempt.
    if (follows_edge()) {
      const bool reachable = constrain_to_outlines(sides, layout, &ranges);
      if (is_cancelled && is_cancelled())
        return Cancelled();
      if (reachable) {
        status = search();
        if (!status.ok())
          return status;
      }
    }
    timer.set_detail(
        "boundary " + std::to_string(seam.boundary_pixels) + " px, " + std::to_string(seam.edge_pixels) +
        " on an image edge");
    if (follows_edge())
      return Declined(
          "the seam would follow a camera's image edge for " + std::to_string(seam.edge_pixels) + " of " +
          std::to_string(seam.boundary_pixels) + " pixels");
  } catch (const std::bad_alloc&) {
    return absl::ResourceExhaustedError("Unable to allocate the panorama seam");
  } catch (const std::exception& error) {
    return absl::InternalError(std::string("Unable to compute the panorama seam: ") + error.what());
  }
  return seam;
}

absl::StatusOr<cv::Mat> ComposePanorama(
    const PanoramaMaps& maps,
    const PanoramaSeam& seam,
    const std::array<cv::Mat, 2>& stills,
    const std::function<bool()>& is_cancelled) {
  auto composer = make_composer(maps, seam, stills, is_cancelled);
  if (!composer.ok())
    return composer.status();
  const bool narrow = stills[0].depth() == CV_8U;
  cv::Mat panorama;
  try {
    panorama.create(maps.canvas.size(), narrow ? CV_8UC4 : CV_16UC4);
  } catch (const cv::Exception&) {
    return absl::ResourceExhaustedError("Unable to allocate the panorama");
  }
  const int chunk = 64;
  try {
    parallel_for((panorama.rows + chunk - 1) / chunk, machine_threads(), [&](int index) {
      const int first = index * chunk;
      const int rows = std::min(chunk, panorama.rows - first);
      // Each row is contiguous; a chunk of rows of a freshly created Mat is too.
      if (narrow)
        compose_rows<uint8_t>(*composer, first, rows, panorama.ptr<uint8_t>(first));
      else
        compose_rows<uint16_t>(*composer, first, rows, panorama.ptr<uint16_t>(first));
    });
  } catch (const std::bad_alloc&) {
    return absl::ResourceExhaustedError("Unable to allocate the panorama rows");
  } catch (const std::exception& error) {
    return absl::InternalError(std::string("Unable to compose the panorama: ") + error.what());
  }
  if (is_cancelled && is_cancelled())
    return Cancelled();
  return panorama;
}

absl::StatusOr<PanoramaArtifactFormat> PanoramaArtifactFormatFromEnvironment() {
  const char* const value = std::getenv("HM_STITCH_ARTIFACT_FORMAT");
  if (value == nullptr || *value == '\0' || std::strcmp(value, "compact") == 0)
    return PanoramaArtifactFormat::kCompact;
  if (std::strcmp(value, "classic") == 0)
    return PanoramaArtifactFormat::kClassic;
  return absl::InvalidArgumentError("HM_STITCH_ARTIFACT_FORMAT must be \"compact\" or \"classic\"");
}

absl::Status RenderPanoramaArtifacts(const std::filesystem::path& directory, const PanoramaArtifactOptions& options) {
  if (!options.transform)
    return absl::InvalidArgumentError("Rendering panorama artifacts needs a transform");
  PanoramaArtifactFormat format = PanoramaArtifactFormat::kCompact;
  if (options.format.has_value()) {
    format = *options.format;
  } else {
    auto chosen = PanoramaArtifactFormatFromEnvironment();
    if (!chosen.ok())
      return chosen.status();
    format = *chosen;
  }
  // A libtiff built without the Deflate codec could not read the compact maps back.
  const bool compact = format == PanoramaArtifactFormat::kCompact && TIFFIsCODECConfigured(COMPRESSION_ADOBE_DEFLATE);
  hm::ScopedStepTimer total("calibration", "render-native");
  absl::Status status;
  try {
    status = render_artifacts(directory, options, compact, &total);
  } catch (const std::bad_alloc&) {
    status = absl::ResourceExhaustedError("Unable to allocate the panorama render");
  } catch (const std::exception& error) {
    status = absl::InternalError(std::string("Panorama render failed: ") + error.what());
  }
  if (!status.ok()) {
    remove_outputs(directory);
    total.Cancel();
  }
  return status;
}

} // namespace hm::stitching
