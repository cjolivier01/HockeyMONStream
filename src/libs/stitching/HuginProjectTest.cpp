#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"
#include "hstream/src/libs/stitching/TransactionState.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <opencv2/imgcodecs.hpp>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <tiffio.h>
#include <unistd.h>

namespace {
std::filesystem::path saved_state(const std::filesystem::path& game) {
  const auto state = game / "_hockeymon";
  std::filesystem::create_directories(state);
  return state;
}
} // namespace

namespace {

bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

// A fake nona's loop over the remap files it writes: one camera's three when asked with -i, as
// calibration asks, otherwise all six. Two processes then never write the same file.
const std::string kNonaFilesLoop =
    "if [ \"${1:-}\" = -i ]; then files=\"mapping_000$2.tif mapping_000${2}_x.tif mapping_000${2}_y.tif\"; "
    "else files='mapping_0000.tif mapping_0000_x.tif mapping_0000_y.tif mapping_0001.tif mapping_0001_x.tif "
    "mapping_0001_y.tif'; fi\n"
    "for file in $files; do ";

bool write_tool(const std::filesystem::path& path, const std::string& body) {
  std::ofstream output(path);
  output << "#!/bin/sh\nset -eu\n" << body;
  output.close();
  std::error_code error;
  std::filesystem::permissions(
      path,
      std::filesystem::perms::owner_read | std::filesystem::perms::owner_write | std::filesystem::perms::owner_exec,
      std::filesystem::perm_options::replace,
      error);
  return output.good() && !error;
}

bool write_spatial_tiff_tags(
    const std::filesystem::path& path,
    uint32_t width,
    uint32_t height,
    float x_position,
    float resolution) {
  TIFF* tif = TIFFOpen(path.c_str(), "w");
  if (tif == nullptr)
    return false;
  TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, width);
  TIFFSetField(tif, TIFFTAG_IMAGELENGTH, height);
  TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 1);
  TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8);
  TIFFSetField(tif, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_MINISBLACK);
  TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, height);
  TIFFSetField(tif, TIFFTAG_XRESOLUTION, resolution);
  TIFFSetField(tif, TIFFTAG_YRESOLUTION, resolution);
  TIFFSetField(tif, TIFFTAG_XPOSITION, x_position);
  TIFFSetField(tif, TIFFTAG_YPOSITION, 0.0f);
  std::vector<unsigned char> row(width, 127);
  bool ok = true;
  for (uint32_t y = 0; y < height; ++y)
    ok &= TIFFWriteScanline(tif, row.data(), y, 0) >= 0;
  TIFFClose(tif);
  return ok;
}

bool write_remap_pair(
    const std::filesystem::path& directory,
    const std::string& prefix,
    int width,
    int height,
    bool degenerate = false) {
  cv::Mat x(height, width, CV_16U);
  cv::Mat y(height, width, CV_16U);
  for (int row = 0; row < height; ++row) {
    for (int column = 0; column < width; ++column) {
      x.at<uint16_t>(row, column) = static_cast<uint16_t>(degenerate ? 12 : column);
      y.at<uint16_t>(row, column) = static_cast<uint16_t>(degenerate ? 12 : row);
    }
  }
  return cv::imwrite((directory / (prefix + "_x.tif")).string(), x) &&
      cv::imwrite((directory / (prefix + "_y.tif")).string(), y);
}

bool write_positioned_tiff(const std::filesystem::path& path, const cv::Mat& pixels, float x, float y) {
  if (!cv::imwrite(path.string(), pixels))
    return false;
  TIFF* tif = TIFFOpen(path.c_str(), "r+");
  if (!tif)
    return false;
  TIFFSetField(tif, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tif, TIFFTAG_XRESOLUTION, 1.0f);
  TIFFSetField(tif, TIFFTAG_YRESOLUTION, 1.0f);
  TIFFSetField(tif, TIFFTAG_XPOSITION, x);
  TIFFSetField(tif, TIFFTAG_YPOSITION, y);
  const bool ok = TIFFRewriteDirectory(tif) != 0;
  TIFFClose(tif);
  return ok;
}

// Native OpenCV fits can round an integer translation to either side of a pixel boundary.
// Like enblend, size this fixture from the emitted TIFF rectangles, not a guessed fitted canvas.
bool write_native_enblend_fixture() {
  std::array<cv::Rect, 2> bounds;
  for (size_t index = 0; index < bounds.size(); ++index) {
    const std::string path = "mapping_000" + std::to_string(index) + ".tif";
    TIFF* tif = TIFFOpen(path.c_str(), "r");
    if (!tif)
      return false;
    uint32_t width = 0;
    uint32_t height = 0;
    float x = 0.0f;
    float y = 0.0f;
    float x_resolution = 0.0f;
    float y_resolution = 0.0f;
    const bool valid = TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &width) &&
        TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &height) && TIFFGetField(tif, TIFFTAG_XPOSITION, &x) &&
        TIFFGetField(tif, TIFFTAG_YPOSITION, &y) && TIFFGetField(tif, TIFFTAG_XRESOLUTION, &x_resolution) &&
        TIFFGetField(tif, TIFFTAG_YRESOLUTION, &y_resolution);
    TIFFClose(tif);
    // These small native fixtures use integer pixel positions and unit resolution.
    if (!valid || width == 0 || width > 256 || height == 0 || height > 256 || x_resolution != 1.0f ||
        y_resolution != 1.0f || !std::isfinite(x) || !std::isfinite(y) || x < 0 || x > 256 || y < 0 || y > 256 ||
        x != std::floor(x) || y != std::floor(y)) {
      return false;
    }
    bounds[index] =
        cv::Rect(static_cast<int>(x), static_cast<int>(y), static_cast<int>(width), static_cast<int>(height));
  }
  const cv::Rect canvas = bounds[0] | bounds[1];
  cv::Mat seam(canvas.size(), CV_8UC1, cv::Scalar(0));
  seam.colRange(seam.cols / 2, seam.cols).setTo(cv::Scalar(255));
  return write_positioned_tiff("seam_file.tif", seam, 0.0f, 0.0f) &&
      cv::imwrite("panorama.tif", cv::Mat(canvas.size(), CV_8UC3, cv::Scalar(1, 2, 3)));
}

uint32_t png_crc32(const unsigned char* data, size_t size) {
  uint32_t crc = 0xffffffffU;
  for (size_t index = 0; index < size; ++index) {
    crc ^= data[index];
    for (int bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));
  }
  return crc ^ 0xffffffffU;
}

void append_big_endian_u32(std::vector<unsigned char>* output, uint32_t value) {
  output->push_back(static_cast<unsigned char>(value >> 24));
  output->push_back(static_cast<unsigned char>(value >> 16));
  output->push_back(static_cast<unsigned char>(value >> 8));
  output->push_back(static_cast<unsigned char>(value));
}

bool add_png_pixel_offset(const std::filesystem::path& path, int32_t x, int32_t y) {
  std::ifstream input(path, std::ios::binary);
  std::vector<unsigned char> png((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  if (png.size() < 33 || std::string(png.begin() + 12, png.begin() + 16) != "IHDR")
    return false;
  std::vector<unsigned char> chunk;
  append_big_endian_u32(&chunk, 9);
  chunk.insert(chunk.end(), {'o', 'F', 'F', 's'});
  append_big_endian_u32(&chunk, static_cast<uint32_t>(x));
  append_big_endian_u32(&chunk, static_cast<uint32_t>(y));
  chunk.push_back(0); // pixel units
  append_big_endian_u32(&chunk, png_crc32(chunk.data() + 4, 13));
  png.insert(png.begin() + 33, chunk.begin(), chunk.end());
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
  return output.good();
}

std::vector<unsigned char> read_binary_file(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  return std::vector<unsigned char>(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

std::string read_text_file(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

bool test_publication_file_pins(const std::filesystem::path& root, const std::filesystem::path& source) {
  namespace fs = std::filesystem;
  using namespace hm::stitching;
  bool ok = true;
  for (const std::string scenario : {"rename", "buffered", "symlink", "replacement", "write"}) {
    const fs::path game = root / ("publication-pin-" + scenario);
    const fs::path staging = saved_state(game) / "staging";
    fs::create_directory(staging);
    for (const std::string& name : stitch_artifact_names()) {
      if (name != kStitchGenerationArtifact && fs::exists(saved_state(source) / name))
        fs::copy_file(saved_state(source) / name, staging / name);
    }
    if (scenario == "buffered") {
      // Valid TIFF readers ignore trailing padding. Leave a sizeable payload
      // dirty, as map producers do, so this also exercises NFS writeback when
      // the test's temporary directory is on the shared deployment mount.
      std::ofstream output(staging / "mapping_0000.tif", std::ios::binary | std::ios::app);
      const std::string padding(1024 * 1024, 'x');
      for (int index = 0; index < 32; ++index)
        output.write(padding.data(), padding.size());
      ok &= expect(output.good(), "buffered publication fixture must write its map payload");
    }
    auto prepared = prepare_stitch_generation_publication(staging, game);
    ok &= expect(prepared.ok(), "publication pin fixture must prepare a complete generation");
    if (!prepared.ok())
      continue;
    const std::string name = "mapping_0000.tif";
    const fs::path published = saved_state(game) / name;
    ok &= expect(
        validate_prepared_stitch_generation_artifact(*prepared, staging, name).ok(),
        "staged artifact must match its preparation pin");
    fs::rename(staging / name, published);
    if (scenario == "symlink" || scenario == "replacement") {
      fs::rename(published, staging / "original.tif");
      if (scenario == "symlink") {
        fs::create_symlink(staging / "original.tif", published);
      } else {
        fs::copy_file(staging / "original.tif", published);
        fs::last_write_time(published, fs::last_write_time(staging / "original.tif"));
      }
    } else if (scenario == "write") {
      std::ofstream(published, std::ios::app) << "changed";
    }
    if (scenario == "buffered")
      ok &= expect(fsync_stitch_path(published).ok(), "publication writeback must complete");
    const auto recorded = record_published_stitch_generation_artifact(*prepared, game, name);
    const bool unchanged = scenario == "rename" || scenario == "buffered";
    ok &= expect(
        unchanged ? recorded.ok() : absl::IsAborted(recorded),
        "publication must accept its renamed inode and reject symlinks, same-byte replacements, and changed payloads");
    if (unchanged != recorded.ok())
      std::cerr << "Publication pin scenario " << scenario << ": " << recorded << '\n';
    prepared->Reset();
    fs::remove_all(game);
  }
  return ok;
}

// On a filesystem with untrusted metadata every identity query reads the
// whole generation. These callers read it once where they read it twice: a
// caller that needs the generation and its fingerprint, and a publication over
// a generation that already has a version-3 identity.
bool test_identity_reads_the_generation_once(const std::filesystem::path& root, const std::filesystem::path& source) {
  namespace fs = std::filesystem;
  using namespace hm::stitching;
  bool ok = true;
  const fs::path game = root / "identity-single-pass";
  const fs::path sidecar = saved_state(game) / kStitchGenerationArtifact;
  for (const std::string& name : stitch_artifact_names()) {
    if (fs::exists(saved_state(source) / name))
      fs::copy_file(saved_state(source) / name, saved_state(game) / name);
  }
  const auto passes = [] { return stitch_artifact_fingerprint_passes_for_testing(); };
  const auto write_version_2_sidecar = [&]() {
    const auto bindings = stitch_artifact_binding_revision_locked(game);
    if (!bindings.ok())
      return false;
    const std::string logical_id = "legacy-version-2-generation";
    std::ofstream output(sidecar, std::ios::binary | std::ios::trunc);
    output << "version=2\nlogical-size=" << logical_id.size() << "\nbindings-size=" << bindings->size() << '\n'
           << logical_id << *bindings;
    output.close();
    return output.good();
  };
  ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
  auto lock = HuginProject::RecoverAndLock(game);
  ok &= expect(lock.ok(), "single-pass identity fixture must lock");
  if (lock.ok()) {
    // The values a caller got from the two separate queries.
    const auto generation = HuginProject::GenerationId(game, **lock);
    const auto content = stitch_artifact_content_identity_locked(saved_state(game));
    uint64_t before = passes();
    const auto identity = stitch_artifact_identity_locked(game);
    ok &= expect(
        generation.ok() && content.ok() && identity.ok() && identity->generation_id == *generation &&
            identity->fingerprint == content->fingerprint && passes() - before == 1,
        "the generation and its fingerprint must come from one pass over a version-3 generation");

    // An older sidecar is upgraded first, and the pair costs what it did.
    ok &= expect(write_version_2_sidecar(), "single-pass identity fixture must write a version-2 sidecar");
    before = passes();
    const auto upgraded = stitch_artifact_identity_locked(game);
    const uint64_t upgrade_passes = passes() - before;
    const auto upgraded_generation = HuginProject::GenerationId(game, **lock);
    ok &= expect(
        upgraded.ok() && upgraded_generation.ok() && upgraded->generation_id == *upgraded_generation &&
            upgraded->fingerprint == content->fingerprint && upgrade_passes == 2 &&
            read_text_file(sidecar).rfind("version=3\n", 0) == 0,
        "a version-2 sidecar must be upgraded before its content identity is read");

    // A publication reads the staged generation only when the published one has a version-3 identity.
    const fs::path staging = saved_state(game) / "staging";
    fs::create_directory(staging);
    for (const std::string& name : stitch_artifact_names()) {
      if (name != kStitchGenerationArtifact && fs::exists(saved_state(source) / name))
        fs::copy_file(saved_state(source) / name, staging / name);
    }
    const std::string published_identity = read_text_file(sidecar);
    before = passes();
    auto prepared = prepare_stitch_generation_publication(staging, game);
    ok &= expect(
        prepared.ok() && passes() - before == 1 && read_text_file(sidecar) == published_identity,
        "preparing a publication must not read a generation that already has a version-3 identity");
    if (prepared.ok())
      prepared->Reset();

    // An older sidecar is still upgraded before its generation is backed up.
    ok &= expect(write_version_2_sidecar(), "single-pass identity fixture must rewrite a version-2 sidecar");
    fs::remove(staging / kStitchGenerationArtifact);
    before = passes();
    prepared = prepare_stitch_generation_publication(staging, game);
    ok &= expect(
        prepared.ok() && passes() - before == 2 && read_text_file(sidecar).rfind("version=3\n", 0) == 0,
        "preparing a publication must still upgrade an older identity before replacing its generation");
    if (prepared.ok())
      prepared->Reset();

    // Contents that no longer match their version-3 sidecar get a new
    // generation, as the two separate queries gave them.
    const auto recorded = stitch_artifact_identity_locked(game);
    std::ofstream(saved_state(game) / "mapping_0000.tif", std::ios::binary | std::ios::app) << "changed";
    const auto changed = stitch_artifact_identity_locked(game);
    const auto changed_generation = HuginProject::GenerationId(game, **lock);
    const auto changed_content = stitch_artifact_content_identity_locked(saved_state(game));
    ok &= expect(
        recorded.ok() && changed.ok() && changed_generation.ok() && changed_content.ok() &&
            changed->generation_id != recorded->generation_id && changed->generation_id == *changed_generation &&
            changed->fingerprint != recorded->fingerprint && changed->fingerprint == changed_content->fingerprint,
        "contents that no longer match their sidecar must get a new generation and their own fingerprint");

    // A generation without a sidecar gets the id that resolving it then records.
    fs::remove(sidecar);
    const auto unrecorded = stitch_artifact_identity_locked(game);
    const auto adopted_generation = HuginProject::GenerationId(game, **lock);
    ok &= expect(
        changed.ok() && unrecorded.ok() && adopted_generation.ok() &&
            unrecorded->generation_id == *adopted_generation && unrecorded->fingerprint == changed->fingerprint &&
            read_text_file(sidecar).rfind("version=3\n", 0) == 0,
        "a generation without a sidecar must get the identity that resolving it records");
    lock->reset();
  }
  ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
  fs::remove_all(game);
  return ok;
}

bool test_fresh_metadata_keeps_descriptor_and_symlink_identity(const std::filesystem::path& root) {
  namespace fs = std::filesystem;
  using namespace hm::stitching;
  const fs::path path = root / "fresh-metadata";
  const fs::path link = root / "fresh-metadata-link";
  const fs::path moved = root / "fresh-metadata-moved";
  std::ofstream(path) << "original";
  fs::create_symlink(path, link);
  const int descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (descriptor < 0)
    return false;
  struct stat pinned {
  }, followed{}, unfollowed{}, replacement{}, changed{};
  bool ok = fresh_stitch_fstat(descriptor, &pinned) == 0 && fresh_stitch_stat(link.c_str(), &followed) == 0 &&
      fresh_stitch_lstat(link.c_str(), &unfollowed) == 0 && S_ISREG(pinned.st_mode) &&
      pinned.st_ino == followed.st_ino && pinned.st_dev == followed.st_dev && S_ISLNK(unfollowed.st_mode);
  fs::rename(path, moved);
  std::ofstream(path) << "replacement";
  ok &= fresh_stitch_fstat(descriptor, &followed) == 0 && fresh_stitch_stat(path.c_str(), &replacement) == 0 &&
      followed.st_ino == pinned.st_ino && replacement.st_ino != pinned.st_ino;
  std::ofstream(moved, std::ios::app) << "changed";
  ok &= fsync_stitch_path(moved).ok() && fresh_stitch_fstat(descriptor, &changed) == 0 &&
      changed.st_size > pinned.st_size;
  ::close(descriptor);
  errno = 0;
  ok &= fresh_stitch_fstat(-1, &changed) == -1 && errno == EBADF;
  fs::remove(path);
  fs::remove(link);
  fs::remove(moved);
  return expect(ok, "fresh metadata must retain descriptor ownership and distinguish symlinks and replacements");
}

bool test_partial_publication_rollback(const std::filesystem::path& root, const std::filesystem::path& source) {
  namespace fs = std::filesystem;
  const fs::path game = root / "partial-publication-rollback";
  std::ofstream(saved_state(game) / "config.yaml") << "unrelated: preserved\n";
  ::setenv("HM_TEST_STITCH_FAIL_AFTER_PUBLISH", "mapping_0000.tif", 1);
  const auto result = hm::stitching::HuginProject::PromoteArtifacts(source, game);
  ::unsetenv("HM_TEST_STITCH_FAIL_AFTER_PUBLISH");
  bool clean = true;
  for (const auto& entry : fs::directory_iterator(saved_state(game)))
    clean &= entry.path().filename().string().rfind("hstream-stitch-", 0) != 0;
  for (const std::string& name : hm::stitching::stitch_artifact_names())
    clean &= !fs::exists(saved_state(game) / name);
  const bool ok = expect(
      absl::IsInternal(result) && result.message() == "Injected stitch failure after publishing mapping_0000.tif" &&
          clean && read_text_file(saved_state(game) / "config.yaml") == "unrelated: preserved\n",
      "partial publication must release staged pins and finish rollback immediately, including on NFS");
  if (!ok)
    std::cerr << "Partial publication rollback: " << result << '\n';
  return ok;
}

std::string generation_stat_identity(const std::filesystem::path& directory, bool portable) {
  static constexpr std::array<const char*, 10> names = {
      "hm_project.pto",
      "autooptimiser_out.pto",
      "mapping_0000.tif",
      "mapping_0000_x.tif",
      "mapping_0000_y.tif",
      "mapping_0001.tif",
      "mapping_0001_x.tif",
      "mapping_0001_y.tif",
      "seam_file.png",
      "stitching_canvas_provenance",
  };
  std::ostringstream identity;
  for (size_t index = 0; index < names.size(); ++index) {
    struct stat metadata{};
    if (::stat((saved_state(directory) / names[index]).c_str(), &metadata) != 0) {
      if (index + 1 == names.size() && errno == ENOENT)
        continue;
      return {};
    }
    identity << names[index] << ':';
    if (!portable) {
      identity << static_cast<uint64_t>(metadata.st_dev) << ':' << static_cast<uint64_t>(metadata.st_ino) << ':';
    }
    identity << static_cast<uint64_t>(metadata.st_size) << ':' << metadata.st_mtim.tv_sec << ':'
             << metadata.st_mtim.tv_nsec;
    if (!portable)
      identity << ':' << metadata.st_ctim.tv_sec << ':' << metadata.st_ctim.tv_nsec;
    identity << '\n';
  }
  return identity.str();
}

bool generation_matches_in_child(const std::filesystem::path& game_dir, const std::string& expected) {
  int descriptors[2] = {-1, -1};
  if (::pipe(descriptors) != 0)
    return false;
  const pid_t child = ::fork();
  if (child == 0) {
    ::close(descriptors[0]);
    auto lock = hm::stitching::HuginProject::RecoverAndLock(game_dir);
    const auto generation = lock.ok() ? hm::stitching::HuginProject::GenerationId(game_dir, **lock)
                                      : absl::StatusOr<std::string>(lock.status());
    size_t written = 0;
    while (generation.ok() && written < generation->size()) {
      const ssize_t count = ::write(descriptors[1], generation->data() + written, generation->size() - written);
      if (count < 0 && errno == EINTR)
        continue;
      if (count <= 0)
        break;
      written += static_cast<size_t>(count);
    }
    ::close(descriptors[1]);
    _exit(generation.ok() && written == generation->size() ? 0 : 1);
  }
  ::close(descriptors[1]);
  if (child < 0) {
    ::close(descriptors[0]);
    return false;
  }
  std::string actual;
  std::array<char, 2048> buffer{};
  while (true) {
    const ssize_t count = ::read(descriptors[0], buffer.data(), buffer.size());
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      break;
    actual.append(buffer.data(), static_cast<size_t>(count));
  }
  ::close(descriptors[0]);
  int child_status = 0;
  while (::waitpid(child, &child_status, 0) < 0 && errno == EINTR) {
  }
  return WIFEXITED(child_status) && WEXITSTATUS(child_status) == 0 && actual == expected;
}

bool corrupt_png_pixel_offset_without_updating_crc(const std::filesystem::path& path) {
  std::vector<unsigned char> png = read_binary_file(path);
  const std::array<unsigned char, 4> type = {'o', 'F', 'F', 's'};
  const auto found = std::search(png.begin(), png.end(), type.begin(), type.end());
  if (found == png.end() || std::distance(found, png.end()) < 17)
    return false;
  *(found + 7) ^= 1U;
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
  return output.good();
}

bool move_png_pixel_offset_after_first_image_data(const std::filesystem::path& path) {
  std::vector<unsigned char> png = read_binary_file(path);
  const std::array<unsigned char, 4> offset_type = {'o', 'F', 'F', 's'};
  auto offset = std::search(png.begin(), png.end(), offset_type.begin(), offset_type.end());
  if (offset == png.end() || std::distance(png.begin(), offset) < 4 || std::distance(offset, png.end()) < 17)
    return false;
  auto chunk_begin = offset - 4;
  std::vector<unsigned char> chunk(chunk_begin, chunk_begin + 21);
  png.erase(chunk_begin, chunk_begin + 21);

  const std::array<unsigned char, 4> image_data_type = {'I', 'D', 'A', 'T'};
  const auto image_data = std::search(png.begin(), png.end(), image_data_type.begin(), image_data_type.end());
  if (image_data == png.end() || std::distance(png.begin(), image_data) < 4)
    return false;
  const auto length = static_cast<size_t>(static_cast<uint32_t>(*(image_data - 4)) << 24) |
      static_cast<size_t>(static_cast<uint32_t>(*(image_data - 3)) << 16) |
      static_cast<size_t>(static_cast<uint32_t>(*(image_data - 2)) << 8) |
      static_cast<size_t>(static_cast<uint32_t>(*(image_data - 1)));
  if (length > static_cast<size_t>(std::distance(image_data, png.end())) - 8)
    return false;
  png.insert(image_data + 8 + static_cast<std::ptrdiff_t>(length), chunk.begin(), chunk.end());
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
  return output.good();
}

bool test_player_selection_provenance(const std::filesystem::path& source, const std::filesystem::path& directory) {
  namespace fs = std::filesystem;
  fs::copy(source, directory, fs::copy_options::recursive);
  for (const auto& item : fs::directory_iterator(saved_state(source))) {
    if (item.is_regular_file())
      fs::last_write_time(saved_state(directory) / item.path().filename(), item.last_write_time());
  }
  fs::remove(saved_state(directory) / hm::stitching::kStitchGenerationArtifact);
  std::istringstream input(read_text_file(saved_state(directory) / "stitching_canvas_provenance"));
  std::vector<std::string> lines;
  for (std::string line; std::getline(input, line);)
    lines.push_back(std::move(line));
  if (!expect(
          lines.size() == 38 && lines[0] == "version=22" && lines[32] == "control-point-filtering=1,1" &&
              lines[33] == "control-point-selection=legacy" && lines[34] == "source-0-width=64" &&
              lines[37] == "source-1-height=48",
          "new Hugin output must record geometric filters and match selection"))
    return false;
  lines.resize(33);
  lines[0] = "version=14";
  // Keep this parser fixture compatible with the generated mapping dimensions
  // independently of the machine's optional live canvas cap.
  lines[1] = "max-output-width=0";
  lines[2] = "max-canvas-dimension=0";
  lines[7] = "max-output-width-applied=0";
  lines[8] = "max-canvas-dimension-applied=0";
  const std::string fingerprint(64, 'a');
  const std::string diagnostics = "representative=1;pooled=0;accepted=42,87,31";
  lines[28] = "control-point-resolution=1k";
  lines[29] = "calibration-frame-selection=" + fingerprint;
  lines[30] = "calibration-frame-diagnostics=" + diagnostics;
  auto check = [&](const std::vector<std::string>& fields, bool valid, bool selected) {
    {
      std::ofstream output(saved_state(directory) / "stitching_canvas_provenance", std::ios::trunc);
      for (const auto& field : fields)
        output << field << '\n';
    }
    auto lock = hm::stitching::HuginProject::RecoverAndLock(directory);
    if (!lock.ok())
      return expect(false, "provenance parser fixture must lock");
    const auto parsed = hm::stitching::HuginProject::ReadCanvasProvenance(directory, **lock);
    const auto constraints = hm::stitching::check_canvas_constraint_locked(directory, 0);
    if (valid && (!parsed.ok() || !constraints.ok() || !constraints->artifacts_compatible)) {
      std::cerr << "Provenance fixture " << fields.front() << ": parser=" << parsed.status()
                << ", constraints=" << constraints.status();
      if (constraints.ok())
        std::cerr << ", regeneration=" << constraints->requires_regeneration;
      std::cerr << '\n';
    }
    if (!valid)
      return expect(
          !parsed.ok() && constraints.ok() && constraints->requires_regeneration,
          "both provenance readers must reject malformed selected-frame state");
    return expect(
        parsed.ok() && parsed->has_value() && constraints.ok() && constraints->artifacts_compatible &&
            (fields.size() <= 28 ||
             (*parsed)->control_point_resolution == hm::stitching::ControlPointResolution::k1K) &&
            (*parsed)->calibration_frame_selection_fingerprint == (selected ? fingerprint : std::string()) &&
            (*parsed)->manual_control_point_fingerprint ==
                ((fields[0] == "version=11" || fields[0] == "version=13" || fields[0] == "version=15" ||
                  fields[0] == "version=17")
                     ? fields
                           [fields[0] == "version=17"       ? 32
                                : fields[0] == "version=15" ? fields.size() - 2
                                                            : fields.size() - 1]
                               .substr(std::string("manual-control-points=").size())
                     : std::string()) &&
            (!selected || (*parsed)->calibration_frame_diagnostics == diagnostics),
        "both readers must accept supported provenance and preserve the exact plan identity/diagnostics");
  };
  bool ok = check(lines, true, true);
  for (int version = 18; version <= 21; ++version) {
    for (const std::string mode : {"legacy", "quality-coverage", "both"}) {
      auto fields = lines;
      fields[0] = "version=" + std::to_string(version);
      if (version % 2)
        fields.insert(fields.end() - 1, "manual-control-points=" + std::string(64, 'b'));
      if (version >= 20)
        fields.insert(
            fields.end() - 1,
            "input-cameras=" +
                hm::stitching::SerializeStitchInputCameras(
                    {{"left.mp4", {109, 64, {}}}, {"right.mp4", {109, 64, {}}}}));
      fields.push_back("control-point-selection=" + mode);
      {
        std::ofstream output(saved_state(directory) / "stitching_canvas_provenance");
        for (const auto& field : fields)
          output << field << '\n';
      }
      const auto parsed = hm::stitching::HuginProject::ReadCanvasProvenanceLocked(directory);
      const auto constraints = hm::stitching::check_canvas_constraint_locked(directory, 0);
      const bool valid = mode != "both";
      ok &= expect(
          parsed.ok() == valid && constraints.ok() && constraints->artifacts_compatible == valid,
          "both readers validate every match-selection provenance layout");
      if (valid && parsed.ok() && parsed->has_value())
        ok &= expect(
            hm::stitching::ControlPointSelectionName(*(*parsed)->control_point_selection) == mode,
            "match-selection provenance retains the exact mode");
    }
  }
  for (const std::string value : {"0,0", "0,1", "1,0", "1,1", "true,false", "2,1", "1,1extra"}) {
    auto filtering_fields = lines;
    filtering_fields.back() = "control-point-filtering=" + value;
    const bool valid = value.size() == 3 && value[0] != '2';
    ok &= check(filtering_fields, valid, true);
    if (valid) {
      const auto parsed = hm::stitching::HuginProject::ReadCanvasProvenanceLocked(directory);
      ok &= expect(
          parsed.ok() && parsed->has_value() && (*parsed)->control_point_filtering &&
              (*parsed)->control_point_filtering->epipolar_ransac == (value[0] == '1') &&
              (*parsed)->control_point_filtering->homography_consistency == (value[2] == '1'),
          "filter provenance must preserve both independent switches");
      filtering_fields[0] = "version=15";
      filtering_fields.insert(filtering_fields.end() - 1, "manual-control-points=" + std::string(64, 'b'));
      ok &= check(filtering_fields, true, true);
    }
  }
  hm::stitching::StitchInputCameras cameras{
      {"cam1/GX010103.MP4", {125.12273264892974, 70.3657608, {}}},
      {"cam2/GX010104.MP4", {97.07757133353692, 54.5934677, {}}}};
  cameras.begin()->second.input_lens.distortion[1] = 0.040574376563952526;
  auto separate = lines;
  separate[0] = "version=16";
  separate.insert(separate.end() - 1, "input-cameras=" + hm::stitching::SerializeStitchInputCameras(cameras));
  ok &= check(separate, true, true);
  const auto independent = hm::stitching::HuginProject::ReadCanvasProvenanceLocked(directory);
  ok &= expect(
      independent.ok() && independent->has_value() && (*independent)->camera->input_cameras == cameras,
      "Independent provenance must retain both source identities and exact prescriptions");
  separate[0] = "version=17";
  separate.insert(separate.begin() + 32, "manual-control-points=" + std::string(64, 'b'));
  ok &= check(separate, true, true);
  separate[separate.size() - 2] = "input-cameras={}";
  ok &= check(separate, false, true);
  // Continue exercising all older provenance formats.
  lines.resize(31);
  lines[0] = "version=10";
  hm::stitching::StitchInputLens lens;
  lens.projection = "full-frame-fisheye";
  lens.optimization = "fixed";
  lens.distortion[1] = 0.0208293582808693;
  auto lens_fields = lines;
  lens_fields[0] = "version=12";
  lens_fields.push_back("input-lens=" + hm::stitching::SerializeStitchInputLens(lens));
  ok &= check(lens_fields, true, true);
  auto lens_parsed = hm::stitching::HuginProject::ReadCanvasProvenanceLocked(directory);
  ok &= expect(
      lens_parsed.ok() && lens_parsed->has_value() && (*lens_parsed)->camera->input_lens == lens,
      "lens provenance must preserve exact source optics");
  lens_fields[0] = "version=13";
  lens_fields.push_back("manual-control-points=" + std::string(64, 'b'));
  ok &= check(lens_fields, true, true);
  for (const std::string invalid : {"", "null", "{projection: bad}"}) {
    lens_fields[31] = "input-lens=" + invalid;
    ok &= check(lens_fields, false, true);
  }
  auto ordinary = lines;
  ordinary[29] = "calibration-frame-selection=none";
  ordinary[30] = "calibration-frame-diagnostics=none";
  ok &= check(ordinary, true, false);
  auto manual = lines;
  manual[0] = "version=11";
  manual.push_back("manual-control-points=" + std::string(64, 'b'));
  ok &= check(manual, true, true);
  manual[29] = "calibration-frame-selection=none";
  manual[30] = "calibration-frame-diagnostics=none";
  ok &= check(manual, true, false);
  for (const std::string& invalid : std::vector<std::string>{"", "none", "invalid", std::string(64, 'B')}) {
    auto malformed = manual;
    malformed.back() = "manual-control-points=" + invalid;
    ok &= check(malformed, false, false);
  }
  auto malformed_manual = manual;
  malformed_manual.back() = "wrong-manual-key=" + std::string(64, 'b');
  ok &= check(malformed_manual, false, false);
  malformed_manual = manual;
  malformed_manual.push_back("unexpected=value");
  ok &= check(malformed_manual, false, false);
  for (int version : {8, 9}) {
    auto legacy = lines;
    legacy.resize(version == 8 ? 28 : 29);
    legacy[0] = "version=" + std::to_string(version);
    ok &= check(legacy, true, false);
  }
  for (int corruption = 0; corruption < 6; ++corruption) {
    auto malformed = lines;
    if (corruption == 0)
      malformed[0] = "version=11";
    else if (corruption == 1)
      malformed[28] = "control-point-resolution=unknown";
    else if (corruption == 2)
      malformed[29] = "calibration-frame-selection=not-a-fingerprint";
    else if (corruption == 3)
      malformed[30] = "calibration-frame-diagnostics=";
    else if (corruption == 4)
      malformed.pop_back();
    else
      malformed.push_back("unexpected=value");
    ok &= check(malformed, false, false);
  }
  fs::remove_all(directory);
  return ok;
}

absl::StatusOr<YAML::Node> selected_frame_config(
    const std::filesystem::path& left,
    const std::filesystem::path& right) {
  using namespace hm::stitching;
  YAML::Node config;
  PlayerFrameSelectionPlan plan;
  plan.settings.frame_count = 1;
  PlayerFrameObservation observation;
  size_t index = 0;
  for (const auto& path : {left, right}) {
    auto source = BindPlayerFrameSource(path);
    if (!source.ok())
      return source.status();
    plan.sources.push_back(*source);
    observation.pair.cameras[index] = {source->path, 0, static_cast<uint32_t>(index), 0};
    config["game"]["videos"][index ? "right" : "left"].push_back(path.string());
    config["game"]["stitching"]["frame_offsets"][index ? "right" : "left"] = 0.0;
    ++index;
  }
  plan.selected.push_back(observation);
  for (const char* key :
       {"baseline_generation",
        "output_generation",
        "detector_identity",
        "rink_mask_sha256",
        "rink_mask_revision",
        "fieldmask_settings",
        "output_rotation_degrees"})
    plan.context[key] = "fixture";
  plan.context["decode_anchor_ns"] = "0";
  const auto context = player_frame_source_context(config, 0);
  if (!context.ok())
    return context.status();
  plan.context["source_context"] = *context;
  const auto fingerprint = PlayerFrameSelectionFingerprint(plan);
  if (!fingerprint.ok())
    return fingerprint.status();
  plan.fingerprint = *fingerprint;
  config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(plan);
  return config;
}

// The identity the published sidecar of `game` names, when its bindings are the files' own.
std::optional<hm::stitching::StitchArtifactContentIdentity> published_identity(const std::filesystem::path& game) {
  auto lock = hm::stitching::HuginProject::RecoverAndLock(game);
  if (!lock.ok())
    return std::nullopt;
  auto bound = hm::stitching::stitch_artifact_bound_identity_locked(game);
  return bound.ok() ? *bound : std::nullopt;
}

// A value each of the four diagnostic switches of an in-process render refuses.
constexpr std::array<std::pair<const char*, const char*>, 4> kUnknownRenderSwitches{{
    {"HM_STITCH_ARTIFACT_FORMAT", "tiny"},
    {"HM_STITCH_VALIDATE_STAGED_FILES", "true"},
    {"HM_STITCH_HANDOFF", "true"},
    {"HM_STITCH_VERIFY_HANDOFF", "true"},
}};

// The same Configure with the native renderer. The fake Hugin tools author the project, a fake
// pano_trafo is its geometry, and nona and enblend stay out of it until the renderer declines.
bool test_native_renderer(
    const std::filesystem::path& root,
    const std::vector<hm::stitching::FeatureMatch>& matches,
    const hm::stitching::HuginProject::Options& hugin_options,
    const std::filesystem::path& nona_invocations,
    const std::filesystem::path& enblend_invocations) {
  namespace fs = std::filesystem;
  using hm::stitching::HuginProject;
  bool ok = true;
  const std::string working_nona = std::getenv("HM_NONA"), working_enblend = std::getenv("HM_ENBLEND");
  const fs::path left = root / "private-inputs" / "left.png", right = root / "private-inputs" / "right.png";
  const fs::path pano_trafo = root / "native-pano-trafo";
  const fs::path forbidden = root / "native-forbidden-tool";
  const fs::path forbidden_ran = root / "native-forbidden-tool.ran";
  // Camera 0 shows panorama columns 5 to 68 of the 100x50 canvas and camera 1 columns 35 to 98.
  ok &= expect(
      write_tool(
          pano_trafo,
          "test \"$1\" = -r\n"
          "LC_ALL=C awk -v camera=\"$3\" '{ printf \"%.6f %.6f\\n\", $1 - 5 - 30 * camera, 0.9 * $2 + 1 }'\n") &&
          write_tool(forbidden, "touch '" + forbidden_ran.string() + "'\nexit 1\n"),
      "native renderer tool fixtures must be created");
  ::setenv("HM_PANO_TRAFO", pano_trafo.c_str(), 1);
  ::setenv("HM_NONA", forbidden.c_str(), 1);
  ::setenv("HM_ENBLEND", forbidden.c_str(), 1);
  HuginProject::Options options;
  options.mapping_backend = hm::stitching::MappingBackend::kNona;
  options.canvas_renderer = hm::stitching::CanvasRenderer::kNative;
  options.run_autooptimizer = true;
  // Configure as the stitcher calls it: asking for the images of the render it publishes.
  const auto configure_asking = [&](const fs::path& target, const HuginProject::Options& how) {
    const HuginProject::RenderedImagesRequest request;
    return HuginProject::Configure(target, left, right, matches, how);
  };
  const fs::path game = root / "native-render-game";
  fs::create_directories(game);
  const auto rendered = configure_asking(game, options);
  if (!rendered.ok())
    std::cerr << rendered << '\n';
  ok &= expect(
      rendered.ok() && !fs::exists(forbidden_ran),
      "the native renderer must publish a calibration without running nona or enblend");
  if (rendered.ok()) {
    const fs::path state = saved_state(game);
    auto lock = HuginProject::RecoverAndLock(game);
    const auto provenance = lock.ok() ? HuginProject::ReadCanvasProvenance(game, **lock)
                                      : absl::StatusOr<std::optional<HuginProject::CanvasProvenance>>(lock.status());
    ok &= expect(
        provenance.ok() && provenance->has_value() && (**provenance).canvas_width == 94 &&
            (**provenance).canvas_height == 50 &&
            (**provenance).mapping_backend == hm::stitching::MappingBackend::kNona,
        "native maps must publish the union of the cameras' rectangles under the nona geometry");
    for (int camera = 0; camera < 2; ++camera) {
      const std::string prefix = "mapping_000" + std::to_string(camera);
      TIFF* tiff = TIFFOpen((state / (prefix + ".tif")).c_str(), "r");
      uint32_t width = 0, height = 0;
      uint16_t samples = 0, bits = 0;
      float xres = 0, yres = 0, x = -1, y = -1;
      const bool tagged = tiff != nullptr && TIFFGetField(tiff, TIFFTAG_IMAGEWIDTH, &width) &&
          TIFFGetField(tiff, TIFFTAG_IMAGELENGTH, &height) && TIFFGetField(tiff, TIFFTAG_XRESOLUTION, &xres) &&
          TIFFGetField(tiff, TIFFTAG_YRESOLUTION, &yres) && TIFFGetField(tiff, TIFFTAG_XPOSITION, &x) &&
          TIFFGetField(tiff, TIFFTAG_YPOSITION, &y) && TIFFGetField(tiff, TIFFTAG_SAMPLESPERPIXEL, &samples) &&
          TIFFGetField(tiff, TIFFTAG_BITSPERSAMPLE, &bits);
      if (tiff != nullptr)
        TIFFClose(tiff);
      // The compact form a render has by default: the rectangle over one coverage sample a pixel.
      ok &= expect(
          tagged && width == 64 && height == 50 && x * xres == 5 + 30 * camera && y * yres == 0 && samples == 1 &&
              bits == 8,
          "a native placement file must carry its camera's rectangle over 8-bit coverage");
      const cv::Mat columns = cv::imread((state / (prefix + "_x.tif")).string(), cv::IMREAD_UNCHANGED);
      const cv::Mat rows = cv::imread((state / (prefix + "_y.tif")).string(), cv::IMREAD_UNCHANGED);
      ok &= expect(
          columns.type() == CV_16UC1 && columns.size() == cv::Size(64, 50) && columns.at<uint16_t>(10, 0) == 0 &&
              columns.at<uint16_t>(10, 63) == 63 && rows.size() == columns.size() && rows.at<uint16_t>(10, 20) == 10 &&
              rows.at<uint16_t>(49, 20) == 45,
          "native coordinate maps must hold the rounded transform");
    }
    const cv::Mat seam = cv::imread((state / "seam_file.png").string(), cv::IMREAD_UNCHANGED);
    const int right_pixels = seam.empty() ? 0 : cv::countNonZero(seam);
    ok &= expect(
        seam.type() == CV_8UC1 && seam.size() == cv::Size(94, 50) && right_pixels > 0 && right_pixels < 94 * 50 &&
            cv::countNonZero(seam == 255) == right_pixels && seam.at<uint8_t>(25, 0) == 0 &&
            seam.at<uint8_t>(25, 93) == 255,
        "the native seam must be a two-valued full-canvas mask with camera 0 on the left");
    const cv::Mat panorama = cv::imread((state / "panorama.tif").string(), cv::IMREAD_UNCHANGED);
    ok &= expect(
        panorama.type() == CV_8UC4 && panorama.size() == cv::Size(94, 50) &&
            panorama.at<cv::Vec4b>(25, 0) == cv::Vec4b(11, 12, 13, 255) &&
            panorama.at<cv::Vec4b>(25, 93) == cv::Vec4b(21, 22, 23, 255),
        "the native panorama must show each camera's pixels on its own side");

    // The publication offers what it rendered to the stitcher's first load, under the identity
    // its sidecar carries, and the offer is taken once.
    lock = absl::UnknownError("released");
    const auto identity = published_identity(game);
    ok &= expect(
        identity.has_value() && HuginProject::HasRenderedImages(identity->generation_id, identity->fingerprint) &&
            !HuginProject::HasRenderedImages(identity->generation_id, std::string(64, '0')),
        "a native publication must offer its rendered images under its published identity");
    const auto images = identity ? HuginProject::TakeRenderedImages(identity->generation_id, identity->fingerprint)
                                 : std::shared_ptr<const hm::stitching::PanoramaRendered>();
    bool faithful = images != nullptr && images->maps.canvas.size() == cv::Size(94, 50) &&
        images->labels.size() == seam.size() && cv::norm(images->labels, seam, cv::NORM_INF) == 0;
    for (int camera = 0; camera < 2 && faithful; ++camera) {
      const std::string prefix = "mapping_000" + std::to_string(camera);
      const cv::Mat columns = cv::imread((state / (prefix + "_x.tif")).string(), cv::IMREAD_UNCHANGED);
      const cv::Mat rows = cv::imread((state / (prefix + "_y.tif")).string(), cv::IMREAD_UNCHANGED);
      const auto& map = images->maps.cameras[static_cast<size_t>(camera)];
      faithful = map.x.size() == columns.size() && cv::norm(map.x, columns, cv::NORM_INF) == 0 &&
          cv::norm(map.y, rows, cv::NORM_INF) == 0;
    }
    ok &= expect(faithful, "the offered images must be what the published maps and seam decode to");
    ok &= expect(
        identity.has_value() && !HuginProject::HasRenderedImages(identity->generation_id, identity->fingerprint) &&
            HuginProject::TakeRenderedImages(identity->generation_id, identity->fingerprint) == nullptr,
        "offered images must be taken once");
  }

  // A caller that did not ask, as a web job's saved-view edit or stitching-replay, publishes
  // the same generation and keeps nothing: not its own render's images, and not an offer that
  // was still pending when it rendered. Such a process never runs the load that takes them.
  {
    const fs::path unasked_game = root / "native-unasked-game";
    fs::create_directories(unasked_game);
    const std::string pending_fingerprint(64, 'a');
    HuginProject::OfferRenderedImages("pending-generation", pending_fingerprint, hm::stitching::PanoramaRendered{});
    const bool pending = HuginProject::HasRenderedImages("pending-generation", pending_fingerprint);
    const auto published = HuginProject::Configure(unasked_game, left, right, matches, options);
    const auto identity = published.ok() ? published_identity(unasked_game) : std::nullopt;
    ok &= expect(
        pending && published.ok() && identity.has_value() &&
            !HuginProject::HasRenderedImages(identity->generation_id, identity->fingerprint) &&
            !HuginProject::HasRenderedImages("pending-generation", pending_fingerprint),
        "a native publication for a caller that did not ask must leave no rendered images in the process");
  }

  // HM_STITCH_HANDOFF=0 keeps nothing of a render: every stitcher load then decodes the files.
  ::setenv("HM_STITCH_HANDOFF", "0", 1);
  {
    const fs::path file_load_game = root / "native-file-load-game";
    fs::create_directories(file_load_game);
    const auto published = configure_asking(file_load_game, options);
    const auto identity = published.ok() ? published_identity(file_load_game) : std::nullopt;
    ok &= expect(
        published.ok() && identity.has_value() &&
            !HuginProject::HasRenderedImages(identity->generation_id, identity->fingerprint),
        "HM_STITCH_HANDOFF=0 must publish a native render without offering its images");
  }
  ::unsetenv("HM_STITCH_HANDOFF");

  // Promotion copies a generation and validates the copy from its files, as an experiment's
  // selection does: the compact maps, placement files and seam have to pass as nona's do.
  if (rendered.ok()) {
    const fs::path promoted_game = root / "native-promoted-game";
    fs::create_directories(promoted_game);
    const auto promoted = HuginProject::PromoteArtifacts(game, promoted_game);
    if (!promoted.ok())
      std::cerr << promoted << '\n';
    bool same = promoted.ok() && !fs::exists(forbidden_ran);
    for (const char* name :
         {"mapping_0000.tif",
          "mapping_0000_x.tif",
          "mapping_0000_y.tif",
          "mapping_0001.tif",
          "mapping_0001_x.tif",
          "mapping_0001_y.tif",
          "seam_file.png",
          "panorama.tif"})
      same = same && !read_binary_file(saved_state(game) / name).empty() &&
          read_binary_file(saved_state(promoted_game) / name) == read_binary_file(saved_state(game) / name);
    ok &= expect(same, "a native generation must be promoted with its compact files as they are");
  }

  // HM_STITCH_ARTIFACT_FORMAT=classic is the diagnostic switch back to the files a render wrote
  // before the compact form.
  ::setenv("HM_STITCH_ARTIFACT_FORMAT", "classic", 1);
  {
    const fs::path classic_game = root / "native-classic-form-game";
    fs::create_directories(classic_game);
    const auto classic = HuginProject::Configure(classic_game, left, right, matches, options);
    TIFF* tiff = classic.ok() ? TIFFOpen((saved_state(classic_game) / "mapping_0000.tif").c_str(), "r") : nullptr;
    uint16_t samples = 0, compression = 0;
    const bool tagged = tiff != nullptr && TIFFGetField(tiff, TIFFTAG_SAMPLESPERPIXEL, &samples) &&
        TIFFGetField(tiff, TIFFTAG_COMPRESSION, &compression);
    if (tiff != nullptr)
      TIFFClose(tiff);
    if (!classic.ok())
      std::cerr << classic << '\n';
    ok &= expect(
        classic.ok() && !fs::exists(forbidden_ran) && tagged && samples == 4 && compression == COMPRESSION_NONE,
        "the classic form must publish each camera's uncompressed RGBA remap");
  }
  ::unsetenv("HM_STITCH_ARTIFACT_FORMAT");

  // The form has two values, and the three switches that act on what follows a native render
  // are 0 or 1. Any other value of one of the four is refused where a solve begins: read as
  // unset, or as a failed render that nona finishes, it would let a run that was meant to
  // compare pass without comparing, and found at the render it would cost the solve and the
  // operator's dialogs first. Every tool is the forbidden one here, pto_gen included, which a
  // solve asks first. An Auto Crop solve is refused as a plain one is, although nona and
  // enblend render it.
  {
    const std::string working_pto_gen = std::getenv("HM_PTO_GEN");
    ::setenv("HM_PTO_GEN", forbidden.c_str(), 1);
    ::setenv("HM_PANO_TRAFO", forbidden.c_str(), 1);
    for (const auto& [name, value] : kUnknownRenderSwitches) {
      for (const bool auto_crop : {false, true}) {
        HuginProject::Options refusing = options;
        refusing.projection_framing.auto_crop = auto_crop;
        const fs::path refused_game =
            root / (std::string("native-refused-") + name + (auto_crop ? "-auto-crop" : "-plain"));
        fs::create_directories(refused_game);
        ::setenv(name, value, 1);
        const auto refused = configure_asking(refused_game, refusing);
        ::unsetenv(name);
        // No staging directory either: nothing of the game was touched.
        bool staged = false;
        std::error_code listing;
        for (fs::directory_iterator entry(saved_state(refused_game), listing), end; !listing && entry != end;
             entry.increment(listing))
          staged = staged || entry->path().filename().string().rfind("hstream-stitch-", 0) == 0;
        const std::string message = std::string("an unknown value of ") + name + " must fail " +
            (auto_crop ? "an Auto Crop solve" : "a solve") + " before pto_gen is asked: " + refused.ToString();
        ok &= expect(
            absl::IsInvalidArgument(refused) && refused.message().find(name) != std::string_view::npos &&
                !fs::exists(forbidden_ran) && !staged && !fs::exists(saved_state(refused_game) / "mapping_0000.tif"),
            message.c_str());
      }
    }
    ::setenv("HM_PTO_GEN", working_pto_gen.c_str(), 1);
    ::setenv("HM_PANO_TRAFO", pano_trafo.c_str(), 1);
  }
  // The switch itself: the caller's default when unset or empty, 0 and 1, and nothing else.
  {
    const char* const name = "HM_STITCH_TEST_SWITCH";
    const auto value = [&](const char* text, bool unset) {
      if (text == nullptr)
        ::unsetenv(name);
      else
        ::setenv(name, text, 1);
      return HuginProject::DiagnosticSwitch(name, unset);
    };
    bool defaults = true;
    for (const char* text : {static_cast<const char*>(nullptr), ""})
      for (const bool unset : {false, true}) {
        const auto read = value(text, unset);
        defaults = defaults && read.ok() && *read == unset;
      }
    bool spelled = true;
    for (const bool unset : {false, true}) {
      const auto off = value("0", unset), on = value("1", unset);
      spelled = spelled && off.ok() && !*off && on.ok() && *on;
    }
    bool refused = true;
    for (const char* text : {"true", "yes", "01", " 1", "2", "on"}) {
      const auto read = value(text, false);
      refused = refused && absl::IsInvalidArgument(read.status()) &&
          read.status().message().find(name) != std::string_view::npos;
    }
    ::unsetenv(name);
    ok &= expect(defaults, "an unset or empty diagnostic switch must be the caller's default");
    ok &= expect(spelled, "a diagnostic switch must read 0 as off and 1 as on, whatever the default");
    ok &= expect(refused, "a diagnostic switch must refuse every other value and name the variable");
  }

  // Images that are still on their way when Configure is called: it is handed stand-ins and a
  // function that waits. No pixels come with them here, so the renderer decodes the files, and
  // has to wait for the images first. These stand-ins are whole pictures of another colour,
  // which a render that did not wait would show. pto_gen is asked twice, for the stand-ins and
  // again for the images, each time for the file -o names.
  {
    const std::string working_pto_gen = std::getenv("HM_PTO_GEN");
    const fs::path pto_gen = root / "native-waiting-pto-gen", asked = root / "native-waiting-pto-gen.asked";
    const std::array<fs::path, 2> stand_ins{
        root / "private-inputs" / "left.stand-in.png", root / "private-inputs" / "right.stand-in.png"};
    ok &= expect(
        write_tool(
            pto_gen,
            "echo run >> '" + asked.string() +
                "'\nwhile [ \"$#\" -gt 0 ]; do case \"$1\" in -o) shift; output=$1 ;; esac; shift; done\n"
                "printf '%s\\n' '# hugin project file' 'p f2 w100 h50 v180 n\"TIFF_m c:LZW r:CROP\"' "
                "'# control points' '#hugin_optimizeReferenceImage 0' 'i w64 h48 f0 v108 r0 p0 y10 n\"left.png\"' "
                "'i w64 h48 f0 v=0 r0 p0 y30 n\"right.png\"' > \"$output\"\n") &&
            cv::imwrite(stand_ins[0].string(), cv::Mat(48, 64, CV_8UC3, cv::Scalar(1, 2, 3))) &&
            cv::imwrite(stand_ins[1].string(), cv::Mat(48, 64, CV_8UC3, cv::Scalar(4, 5, 6))),
        "fixtures for images on their way must be created");
    ::setenv("HM_PTO_GEN", pto_gen.c_str(), 1);
    HuginProject::Options waiting = options;
    int waits = 0;
    waiting.await_images = [&waits] {
      ++waits;
      return absl::OkStatus();
    };
    waiting.image_stand_ins = stand_ins;
    const fs::path waiting_game = root / "native-waiting-game";
    fs::create_directories(waiting_game);
    const auto waited = HuginProject::Configure(waiting_game, left, right, matches, waiting);
    ::setenv("HM_PTO_GEN", working_pto_gen.c_str(), 1);
    if (!waited.ok())
      std::cerr << waited << '\n';
    const cv::Mat panorama = cv::imread((saved_state(waiting_game) / "panorama.tif").string(), cv::IMREAD_UNCHANGED);
    ok &= expect(
        waited.ok() && waits > 0 && !fs::exists(forbidden_ran) && panorama.type() == CV_8UC4 &&
            panorama.size() == cv::Size(94, 50) && panorama.at<cv::Vec4b>(25, 0) == cv::Vec4b(11, 12, 13, 255) &&
            panorama.at<cv::Vec4b>(25, 93) == cv::Vec4b(21, 22, 23, 255),
        "a render that decodes its images must wait for them instead of reading their stand-ins");
    ok &= expect(
        read_binary_file(saved_state(waiting_game) / "left.png") == read_binary_file(left) &&
            read_binary_file(saved_state(waiting_game) / "right.png") == read_binary_file(right) &&
            read_text_file(asked) == "run\nrun\n",
        "images on their way must be published themselves, once pto_gen has been asked about them too");

    // Scratch images of the caller's are written once: each is published as the caller's file
    // itself where the file system links, at once or in place of its stand-in, and then with the
    // stand-in's time, which is not after the project's. Any other image is copied, and so is a
    // scratch image on another file system than the game.
    const auto file = [](const fs::path& path) {
      struct stat status{};
      if (::stat(path.c_str(), &status) != 0)
        status = {};
      return status;
    };
    const auto same_file = [](const struct stat& a, const struct stat& b) {
      return a.st_ino != 0 && a.st_ino == b.st_ino && a.st_dev == b.st_dev;
    };
    const auto no_later = [&file](const fs::path& first, const fs::path& second) {
      const struct stat a = file(first), b = file(second);
      return a.st_mtim.tv_sec < b.st_mtim.tv_sec ||
          (a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec <= b.st_mtim.tv_nsec);
    };
    ::setenv("HM_PTO_GEN", pto_gen.c_str(), 1);
    // Images on their way without stand-ins: there is nothing to start on, so they are waited
    // for before pto_gen is asked, and it is asked once.
    {
      fs::remove(asked);
      HuginProject::Options alone = options;
      alone.await_images = [&asked] {
        std::ofstream(asked, std::ios::app) << "wait\n";
        return absl::OkStatus();
      };
      const fs::path game = root / "native-waited-first-game";
      fs::create_directories(game);
      const auto status = HuginProject::Configure(game, left, right, matches, alone);
      const std::string order = read_text_file(asked);
      ok &= expect(
          status.ok() && order.rfind("wait\nrun\n", 0) == 0 && order.find("run\n", 9) == std::string::npos,
          "images on their way without stand-ins must be waited for before pto_gen is asked, once");
    }
    // An attempt can end before it has a staging directory: cancelled as it begins, here. It
    // waits for the images on its way out all the same, so that nothing is writing them when
    // Configure has returned, and reports how it ended, not what the wait gave.
    {
      HuginProject::Options early = options;
      int waits = 0;
      early.await_images = [&waits] {
        ++waits;
        return absl::InternalError("a still could not be written");
      };
      early.image_stand_ins = stand_ins;
      early.is_cancelled = [] { return true; };
      const fs::path game = root / "native-ended-early-game";
      fs::create_directories(game);
      const auto status = HuginProject::Configure(game, left, right, matches, early);
      ok &= expect(
          absl::IsCancelled(status) && waits == 1 && !fs::exists(saved_state(game) / "left.png"),
          "an attempt that ends before its staging directory must wait for images on their way and report its own end");
    }
    int case_number = 0;
    for (const bool on_their_way : {false, true}) {
      for (const bool scratch : {false, true}) {
        const fs::path inputs = root / ("native-staged-inputs-" + std::to_string(case_number));
        const fs::path game = root / ("native-staged-game-" + std::to_string(case_number++));
        fs::create_directories(inputs);
        fs::create_directories(game);
        fs::copy_file(left, inputs / "left.png");
        fs::copy_file(right, inputs / "right.png");
        const std::array<fs::path, 2> names{inputs / "left.png", inputs / "right.png"};
        const std::array<struct stat, 2> given{file(names[0]), file(names[1])};
        HuginProject::Options staged = options;
        staged.images_are_scratch = scratch;
        if (on_their_way) {
          staged.await_images = [] { return absl::OkStatus(); };
          staged.image_stand_ins = stand_ins;
        }
        // The last thing Configure tells its caller, after publication and with the stitch lock
        // still held: what the published images and the caller's names of them are then.
        const fs::path state = saved_state(game);
        std::array<struct stat, 2> told{};
        bool names_when_told = false;
        staged.progress = [&](const std::string& stage, const std::string& phase, const std::string&) {
          if (stage != "canvas" || phase != "complete")
            return;
          told = {file(state / "left.png"), file(state / "right.png")};
          names_when_told = fs::exists(names[0]) || fs::exists(names[1]);
        };
        const auto status = HuginProject::Configure(game, names[0], names[1], matches, staged);
        if (!status.ok())
          std::cerr << status << '\n';
        const std::array<struct stat, 2> published{file(state / "left.png"), file(state / "right.png")};
        ok &= expect(
            status.ok() && same_file(given[0], published[0]) == scratch &&
                same_file(given[1], published[1]) == scratch &&
                read_binary_file(state / "left.png") == read_binary_file(left) &&
                read_binary_file(state / "right.png") == read_binary_file(right),
            "an image must be published as the caller's scratch file itself, and as a copy of any other");
        // Nothing changes a published file once its transaction has let the stitch lock go: the
        // caller's name of a scratch image is gone before then, and a copied image keeps its own.
        bool final_when_told =
            names_when_told == !scratch && fs::exists(names[0]) == !scratch && fs::exists(names[1]) == !scratch;
        for (size_t camera = 0; camera < published.size(); ++camera) {
          final_when_told = final_when_told && told[camera].st_nlink == 1 && published[camera].st_nlink == 1 &&
              told[camera].st_ctim.tv_sec == published[camera].st_ctim.tv_sec &&
              told[camera].st_ctim.tv_nsec == published[camera].st_ctim.tv_nsec;
        }
        ok &= expect(
            final_when_told,
            "a published image must have its one name, and its last change, before the stitch lock is released");
        ok &= expect(
            no_later(state / "left.png", state / "hm_project.pto") &&
                no_later(state / "right.png", state / "hm_project.pto"),
            "a published image must not be newer than the project made of it");
      }
    }
    // /dev/shm is another file system than the game's where it is one at all.
    const fs::path elsewhere = fs::path("/dev/shm") / ("hstream-hugin-test-" + std::to_string(::getpid()));
    std::error_code error;
    fs::create_directories(elsewhere, error);
    if (!error && file(elsewhere).st_dev != file(root).st_dev) {
      fs::copy_file(left, elsewhere / "left.png");
      fs::copy_file(right, elsewhere / "right.png");
      const fs::path game = root / "native-staged-game-elsewhere";
      fs::create_directories(game);
      HuginProject::Options staged = options;
      staged.images_are_scratch = true;
      const auto status =
          HuginProject::Configure(game, elsewhere / "left.png", elsewhere / "right.png", matches, staged);
      ok &= expect(
          status.ok() && !same_file(file(elsewhere / "left.png"), file(saved_state(game) / "left.png")) &&
              fs::exists(elsewhere / "left.png") && fs::exists(elsewhere / "right.png") &&
              read_binary_file(saved_state(game) / "left.png") == read_binary_file(left) &&
              read_binary_file(saved_state(game) / "right.png") == read_binary_file(right),
          "a scratch image that cannot be linked must be copied, and stays the caller's");
    } else {
      std::cout << "SKIP: a scratch image on another file system was NOT staged: /dev/shm is not one here\n";
    }
    fs::remove_all(elsewhere, error);
    ::setenv("HM_PTO_GEN", working_pto_gen.c_str(), 1);
  }

  // A renderer that declines hands the same staging directory to nona and enblend.
  ::setenv("HM_NONA", working_nona.c_str(), 1);
  ::setenv("HM_ENBLEND", working_enblend.c_str(), 1);
  const fs::path failing_pano_trafo = root / "native-failing-pano-trafo";
  ok &= expect(write_tool(failing_pano_trafo, "cat > /dev/null\nexit 4\n"), "failing pano_trafo must be created");
  const auto count = [](const fs::path& path) {
    const std::string runs = read_text_file(path);
    return std::count(runs.begin(), runs.end(), '\n');
  };
  int fallback = 0;
  for (const std::string& tool : {failing_pano_trafo.string(), (root / "native-missing-pano-trafo").string()}) {
    ::setenv("HM_PANO_TRAFO", tool.c_str(), 1);
    // The second fallback runs under a wait policy of the operator's own, which enblend keeps.
    const std::string policy = fallback == 0 ? "passive" : "active";
    if (fallback != 0)
      ::setenv("OMP_WAIT_POLICY", policy.c_str(), 1);
    const auto nona_before = count(nona_invocations), enblend_before = count(enblend_invocations);
    const fs::path fallback_game = root / ("native-fallback-game-" + std::to_string(fallback++));
    fs::create_directories(fallback_game);
    HuginProject::Options native_options = hugin_options;
    native_options.canvas_renderer = hm::stitching::CanvasRenderer::kNative;
    const auto declined = configure_asking(fallback_game, native_options);
    ::unsetenv("OMP_WAIT_POLICY");
    if (!declined.ok())
      std::cerr << declined << '\n';
    ok &= expect(
        declined.ok() && count(nona_invocations) == nona_before + 2 &&
            count(enblend_invocations) == enblend_before + 1 && fs::exists(saved_state(fallback_game) / "panorama.tif"),
        "a declined native render must fall back to one nona pass and one enblend pass");
    const auto fallback_identity = declined.ok() ? published_identity(fallback_game) : std::nullopt;
    ok &= expect(
        fallback_identity.has_value() &&
            !HuginProject::HasRenderedImages(fallback_identity->generation_id, fallback_identity->fingerprint),
        "a generation nona and enblend rendered must offer no images");
    const std::string enblend_runs = read_text_file(enblend_invocations);
    const std::string last_run = "run wait=" + policy + "\n";
    ok &= expect(
        enblend_runs.size() >= last_run.size() &&
            enblend_runs.compare(enblend_runs.size() - last_run.size(), last_run.size(), last_run) == 0,
        "enblend must get a passive wait policy unless the process was started with one");
  }

  // What calibration writes to std::clog while it runs, which is where it says why it changed
  // renderer.
  const auto configure_logged = [&](const fs::path& game, const HuginProject::Options& with, absl::Status* status) {
    fs::create_directories(game);
    std::ostringstream log;
    std::streambuf* const previous = std::clog.rdbuf(log.rdbuf());
    *status = HuginProject::Configure(game, left, right, matches, with);
    std::clog.rdbuf(previous);
    return log.str();
  };
  const std::string geometry =
      "LC_ALL=C awk -v camera=\"$3\" '{ printf \"%.6f %.6f\\n\", $1 - 5 - 30 * camera, 0.9 * $2 + 1 }'\n";

  // A failure inside the renderer that is not a decline. The tool leaves a directory where the
  // first coordinate map belongs, so the renderer cannot create that file. nona and enblend still
  // finish the calibration, after one line that says what failed.
  const fs::path blocking_pano_trafo = root / "native-blocking-pano-trafo";
  ok &= expect(
      write_tool(
          blocking_pano_trafo, "test \"$1\" = -r\nmkdir -p \"$(dirname \"$2\")/mapping_0000_x.tif\"\n" + geometry),
      "blocking pano_trafo must be created");
  ::setenv("HM_PANO_TRAFO", blocking_pano_trafo.c_str(), 1);
  {
    const auto nona_before = count(nona_invocations), enblend_before = count(enblend_invocations);
    absl::Status failed;
    const std::string log = configure_logged(root / "native-failed-render-game", options, &failed);
    if (!failed.ok())
      std::cerr << failed << '\n';
    ok &= expect(
        failed.ok() && count(nona_invocations) == nona_before + 2 && count(enblend_invocations) == enblend_before + 1 &&
            fs::exists(saved_state(root / "native-failed-render-game") / "panorama.tif"),
        "a native render that fails must fall back to one nona pass and one enblend pass");
    const size_t start = log.find("Native stitch render failed (");
    const std::string line =
        start == std::string::npos ? std::string() : log.substr(start, log.find('\n', start) - start);
    const std::string ending = "); rendering with nona and enblend";
    ok &= expect(
        line.find("mapping_0000_x.tif") != std::string::npos && line.size() > ending.size() &&
            line.compare(line.size() - ending.size(), ending.size(), ending) == 0 &&
            log.find("Native stitch render", start + 1) == std::string::npos,
        "a failed native render must say what failed, once, on one line");
    // The failure synthesis reports a line with a status code in upper case as what ended a
    // calibration (stitching/CalibrationFailure). This render ended nothing.
    bool coded = false;
    for (int code = 1; code <= 16; ++code)
      coded |= line.find(absl::StatusCodeToString(static_cast<absl::StatusCode>(code)) + ":") != std::string::npos;
    if (coded || line.find("Native stitch render failed (internal: Unable to create ") != 0)
      std::cerr << line << '\n';
    ok &= expect(
        !coded && line.find("Native stitch render failed (internal: Unable to create ") == 0,
        "a failed native render must name its status in lower case");
  }

  // A reason with a line break in it is still one line. The missing tool's path has one here; an
  // OpenCV message has several.
  const fs::path broken_pano_trafo = root / "native-missing\npano-trafo";
  ::setenv("HM_PANO_TRAFO", broken_pano_trafo.c_str(), 1);
  {
    absl::Status declined;
    const std::string log = configure_logged(root / "native-declined-line-game", options, &declined);
    const std::string expected = "Native stitch render declined (HM_PANO_TRAFO is not executable: " +
        (root / "native-missing pano-trafo").string() + "); rendering with nona and enblend\n";
    const size_t start = log.find("Native stitch render");
    ok &= expect(
        declined.ok() && start != std::string::npos && log.compare(start, expected.size(), expected) == 0 &&
            log.find("Native stitch render", start + 1) == std::string::npos,
        "a declined native render must give its reason once, on one line");
  }

  // Cancellation is neither: it ends the calibration, and the two tools are not started.
  const fs::path slow_pano_trafo = root / "native-slow-pano-trafo";
  const fs::path slow_started = root / "native-slow-pano-trafo.started";
  ok &= expect(
      write_tool(slow_pano_trafo, "touch '" + slow_started.string() + "'\nsleep 30\n"),
      "slow pano_trafo must be created");
  ::setenv("HM_PANO_TRAFO", slow_pano_trafo.c_str(), 1);
  {
    const auto nona_before = count(nona_invocations);
    HuginProject::Options cancellable = options;
    cancellable.is_cancelled = [&] { return fs::exists(slow_started); };
    absl::Status cancelled;
    const auto begin = std::chrono::steady_clock::now();
    const std::string log = configure_logged(root / "native-cancelled-render-game", cancellable, &cancelled);
    ok &= expect(
        absl::IsCancelled(cancelled) && fs::exists(slow_started) && count(nona_invocations) == nona_before &&
            log.find("rendering with nona and enblend") == std::string::npos &&
            std::chrono::steady_clock::now() - begin < std::chrono::seconds(20),
        "a cancelled native render must cancel the calibration, not fall back");
  }

  // Auto Crop never reaches the renderer, whatever it would have made of the project: its canvas
  // carries margins no camera covers. nona runs for it as one process, and here its fake maps
  // hold no pixel of the crop, which is where this solve ends.
  const fs::path marking_pano_trafo = root / "native-marking-pano-trafo";
  const fs::path marked = root / "native-marking-pano-trafo.ran";
  ok &= expect(
      write_tool(marking_pano_trafo, "touch '" + marked.string() + "'\ntest \"$1\" = -r\n" + geometry),
      "marking pano_trafo must be created");
  ::setenv("HM_PANO_TRAFO", marking_pano_trafo.c_str(), 1);
  {
    const auto nona_before = count(nona_invocations);
    HuginProject::Options cropped = options;
    cropped.projection_framing.auto_crop = true;
    absl::Status status;
    const std::string log = configure_logged(root / "native-auto-crop-game", cropped, &status);
    ok &= expect(
        !fs::exists(marked) && count(nona_invocations) == nona_before + 1 &&
            log.find("Native stitch render") == std::string::npos && absl::IsFailedPrecondition(status) &&
            status.message().find("No NONA camera covers") != std::string_view::npos,
        "Auto Crop must render with one nona process, without asking the native renderer");
  }

  // With nona and enblend chosen the native renderer is not asked at all, whatever it would have
  // made of the project: the same pano_trafo that would mark its run stays unrun.
  {
    const auto nona_before = count(nona_invocations), enblend_before = count(enblend_invocations);
    HuginProject::Options chosen = hugin_options;
    chosen.canvas_renderer = hm::stitching::CanvasRenderer::kHugin;
    absl::Status status;
    const std::string log = configure_logged(root / "native-hugin-chosen-game", chosen, &status);
    if (!status.ok())
      std::cerr << status << '\n';
    ok &= expect(
        status.ok() && !fs::exists(marked) && count(nona_invocations) == nona_before + 2 &&
            count(enblend_invocations) == enblend_before + 1 && log.find("Native stitch render") == std::string::npos &&
            fs::exists(saved_state(root / "native-hugin-chosen-game") / "panorama.tif"),
        "choosing nona and enblend must render with them without asking the native renderer");
  }
  ::unsetenv("HM_PANO_TRAFO");
  // A solve whose renderer is nona and enblend never reads the in-process render's switches:
  // values that render refuses stop nothing here.
  {
    for (const auto& [name, value] : kUnknownRenderSwitches)
      ::setenv(name, value, 1);
    const fs::path hugin_game = root / "hugin-renderer-unread-switches-game";
    fs::create_directories(hugin_game);
    HuginProject::Options chosen = hugin_options;
    chosen.canvas_renderer = hm::stitching::CanvasRenderer::kHugin;
    const auto published = HuginProject::Configure(hugin_game, left, right, matches, chosen);
    for (const auto& [name, value] : kUnknownRenderSwitches)
      ::unsetenv(name);
    if (!published.ok())
      std::cerr << published << '\n';
    ok &= expect(
        published.ok() && fs::exists(saved_state(hugin_game) / "mapping_0000.tif"),
        "a solve that renders with nona and enblend must not read the native render's switches");
  }
  return ok;
}

bool test_owned_solve_publication(
    const std::filesystem::path& root,
    const std::vector<hm::stitching::FeatureMatch>& matches,
    hm::stitching::HuginProject::Options options) {
  namespace fs = std::filesystem;
  using namespace hm::stitching;
  const fs::path game = root / "owned-solve-game";
  fs::create_directory(game);
  if (!expect(HuginProject::PromoteArtifacts(root / "game", game).ok(), "owned solve fixture must promote artifacts"))
    return false;
  const std::string previous_project = read_text_file(saved_state(game) / "autooptimiser_out.pto");
  const std::string optimizer = std::getenv("HM_AUTOOPTIMISER");
  const fs::path owned_optimizer = root / "owned-solve-autooptimiser";
  if (!expect(
          write_tool(
              owned_optimizer,
              "'" + optimizer +
                  "' \"$@\"\n"
                  "sed -i '/^i /d' autooptimiser_out.pto\n"
                  "printf '%s\\n' 'i w64 h48 f0 v127.2 r0 p0 y10 n\"left.png\"' "
                  "'i w64 h48 f0 v127.2 r0 p0 y30 n\"right.png\"' >> autooptimiser_out.pto\n"),
          "owned solve optimizer must retain representative camera geometry"))
    return false;
  StitchingBackendChoices choices{
      ControlPointMatcherName(options.control_point_matcher),
      "nona",
      "general-panini",
      true,
      DefaultStitchProjectionParameters(*options.projection),
      options.projection_framing};
  choices.camera = {options.camera_configuration, options.horizontal_fov, options.vertical_fov, options.input_lens};
  choices.control_point_resolution = options.control_point_resolution;
  options.expected_invalidation_id = "owned-solve";
  options.expected_backend_choices = choices;
  options.projection_parameters = choices.projection_parameters;
  YAML::Node config = YAML::Load(
      "unrelated: preserved\n"
      "stitching: {control_points: [old], frame_offsets: [0, 1]}\n"
      "game: {stitching: {control_points: [old]}}\n"
      "rink:\n"
      "  scoreboard: {perspective_polygon: [old], name: retained}\n"
      "  ice_contours_mask_count: 1\n"
      "  ice_contours_mask_centroid: [1, 2]\n"
      "  ice_contours_combined_bbox: [0, 0, 3, 4]\n"
      "  stitched_output_generation: old\n"
      "  stitched_output_persisted_rotation_degrees: 0\n"
      "hstream_ui:\n"
      "  stitching_calibration:\n"
      "    status: pending\n"
      "    rink_mask_status: complete\n"
      "    invalidation_id: owned-solve\n"
      "    stale_from: input\n"
      "    reframe: null\n"
      "    control_point_count: 2000\n"
      "    calibration_frame_count: 16\n");
  config["stitching"]["control_point_selection"] = "legacy";
  config["stitching"]["control_point_matcher"] = choices.control_point_matcher;
  config["stitching"]["control_point_resolution"] = ControlPointResolutionName(choices.control_point_resolution);
  config["stitching"]["mapping_backend"] = choices.mapping_backend;
  config["stitching"]["projection"] = choices.projection;
  config["stitching"]["run_autooptimizer"] = true;
  write_stitch_camera_selection(config, choices.camera);
  write_stitch_projection_framing(config, choices.projection_framing);
  const auto claimed = reserve_stitching_backend_generation_in_config(config, "owned-solve", choices);
  if (!expect(claimed.ok(), "owned solve fixture must reserve the full worker tuple")) {
    std::cerr << claimed << '\n';
    return false;
  }
  const std::string previous_config = YAML::Dump(config) + "\n";
  // A supported 16-pair solve can exceed the old 1 MiB project-reader limit.
  std::vector<FeatureMatch> large_matches;
  for (size_t i = 0; i < 16 * 2000; ++i) {
    auto match = matches[i % matches.size()];
    match.left += cv::Point2f(0.123456f, 0.234567f);
    match.right += cv::Point2f(0.345678f, 0.456789f);
    large_matches.push_back(match);
  }
  std::ofstream(saved_state(game) / "config.yaml") << previous_config;
  std::ofstream(saved_state(game) / "rink_mask_0.png") << "previous mask";
  std::ofstream(saved_state(game) / "s.png") << "previous snapshot";
  ::setenv("HM_AUTOOPTIMISER", owned_optimizer.c_str(), 1);
  ::setenv("HM_TEST_STITCH_PROMOTION_FAIL_BEFORE_CONFIG", "1", 1);
  const auto failed = HuginProject::Configure(game, large_matches, options);
  ::unsetenv("HM_TEST_STITCH_PROMOTION_FAIL_BEFORE_CONFIG");
  bool ok = expect(
      !failed.ok() && HuginProject::Recover(game).ok() &&
          read_text_file(saved_state(game) / "config.yaml") == previous_config &&
          read_text_file(saved_state(game) / "autooptimiser_out.pto") == previous_project &&
          fs::exists(saved_state(game) / "rink_mask_0.png"),
      "owned solve publication failure rolls back maps, config, and the previous rink mask");
  ::setenv("HM_TEST_STITCH_PROMOTION_INTERRUPT_AFTER_CONFIG", "1", 1);
  const auto interrupted = HuginProject::Configure(game, large_matches, options);
  ::unsetenv("HM_TEST_STITCH_PROMOTION_INTERRUPT_AFTER_CONFIG");
  const auto recovered = HuginProject::Recover(game);
  ::setenv("HM_AUTOOPTIMISER", optimizer.c_str(), 1);
  const bool interrupted_at_commit =
      interrupted.message().find("Injected stitching promotion interruption after config") != std::string::npos;
  if (!interrupted_at_commit)
    std::cerr << "Owned solve publication did not reach commit: " << interrupted << '\n';
  ok &= expect(interrupted_at_commit && recovered.ok(), "owned solve recovery completes config-aware publication");
  const auto published_project = HuginProject::ReadProject(saved_state(game) / "autooptimiser_out.pto");
  ok &= expect(
      published_project.ok() && published_project->size() > 1024 * 1024 &&
          std::count(published_project->begin(), published_project->end(), '\n') >=
              static_cast<std::ptrdiff_t>(large_matches.size()),
      "owned multi-frame solve must publish and read back all points in a project larger than 1 MiB");
  const fs::path oversized = root / "oversized-project.pto";
  std::ofstream(oversized) << "p f2 w100 h50 v180\n";
  fs::resize_file(oversized, HuginProject::kMaximumProjectBytes + 1);
  ok &= expect(
      absl::IsFailedPrecondition(HuginProject::ReadProject(oversized).status()),
      "shared PTO reader must reject oversized files before allocating their contents");
  fs::remove(oversized);
  const YAML::Node saved = YAML::LoadFile((saved_state(game) / "config.yaml").string());
  const YAML::Node calibration = saved["hstream_ui"]["stitching_calibration"];
  const std::string geometry =
      projection_crop_geometry(read_text_file(saved_state(game) / "autooptimiser_out.pto"), options.projection_framing);
  ok &= expect(
      calibration["status"].as<std::string>("") == "complete" &&
          calibration["rink_mask_status"].as<std::string>("") == "pending" &&
          calibration["artifacts_invalidated"].as<bool>(false) && !calibration["stale_from"] &&
          !calibration["reframe"] && calibration["control_point_count"].as<int>(0) == 2000 &&
          calibration["calibration_frame_count"].as<int>(0) == 16 &&
          validate_stitching_backend_generation(saved, "owned-solve", choices).ok() &&
          projection_crop_reviewed(saved, geometry),
      "a published owned solve remains complete and keeps its accepted crop while rink-mask work is pending");
  ok &= expect(
      !saved["stitching"]["control_points"] && !saved["game"]["stitching"]["control_points"] &&
          saved["stitching"]["frame_offsets"].size() == 2 &&
          saved["rink"]["scoreboard"]["perspective_polygon"].IsNull() && !saved["rink"]["ice_contours_mask_count"] &&
          !saved["rink"]["ice_contours_mask_centroid"] && !saved["rink"]["ice_contours_combined_bbox"] &&
          !saved["rink"]["stitched_output_generation"] &&
          !saved["rink"]["stitched_output_persisted_rotation_degrees"] &&
          saved["rink"]["scoreboard"]["name"].as<std::string>("") == "retained" &&
          saved["unrelated"].as<std::string>("") == "preserved" && !fs::exists(saved_state(game) / "rink_mask_0.png") &&
          !fs::exists(saved_state(game) / "s.png"),
      "owned solve publication removes only geometry and masks tied to the previous canvas");
  return ok;
}

const char kReframePendingConfig[] =
    "hstream_ui:\n  stitching_calibration:\n    invalidation_id: reframe-fixture\n    status: pending\n"
    "    reframe: {version: 1}\n";

hm::stitching::StitchInputCameras reframe_source_optics() {
  return {{"left.mp4", {125.12, 70.36, {}}}, {"right.mp4", {97.07, 54.59, {}}}};
}

// Promotes the solved fixture into `game` as a generation a reframe can start from: its project
// names the two 64x48 stills, its provenance carries a published rotation and both cameras'
// prescriptions, and its config holds a pending reframe request. Returns the generation to name.
std::optional<std::string> prepare_reframe_game(const std::filesystem::path& root, const std::filesystem::path& game) {
  namespace fs = std::filesystem;
  using hm::stitching::HuginProject;
  fs::create_directory(game);
  auto promoted = HuginProject::PromoteArtifacts(root / "game", game);
  if (!expect(promoted.ok(), "reframe fixture must promote a complete version-10 generation"))
    return std::nullopt;
  std::istringstream source_project(read_text_file(saved_state(game) / "autooptimiser_out.pto"));
  std::ofstream reframe_project(saved_state(game) / "autooptimiser_out.pto");
  std::string source_line;
  while (std::getline(source_project, source_line)) {
    if (source_line.rfind("i ", 0) != 0)
      reframe_project << source_line << '\n';
  }
  reframe_project << "i w64 h48 f0 v100 r0 p0 y10 n\"left.png\"\n"
                     "i w64 h48 f0 v100 r0 p0 y30 n\"right.png\"\n";
  reframe_project.close();
  std::string provenance = read_text_file(saved_state(game) / "stitching_canvas_provenance");
  for (size_t index = 0; index < 3; ++index) {
    const std::string key = "projection-rotation-" + std::to_string(index) + '=';
    const size_t start = provenance.find(key);
    if (!expect(start != std::string::npos, "reframe source must record its published rotation"))
      return std::nullopt;
    provenance.replace(start, provenance.find('\n', start) - start, key + (index == 0 ? "10" : "0"));
  }
  provenance.replace(0, std::string("version=22").size(), "version=24");
  provenance.insert(
      provenance.find("control-point-filtering="),
      "input-cameras=" + SerializeStitchInputCameras(reframe_source_optics()) + "\n");
  std::ofstream(saved_state(game) / "stitching_canvas_provenance") << provenance;
  std::ofstream(saved_state(game) / "config.yaml") << kReframePendingConfig;
  auto lock = HuginProject::RecoverAndLock(game);
  if (!expect(lock.ok(), "reframe source must be locked"))
    return std::nullopt;
  auto source_generation = HuginProject::GenerationId(game, **lock);
  lock->reset();
  if (!expect(source_generation.ok(), "reframe fixture must have a content-bound generation"))
    return std::nullopt;
  return *source_generation;
}

// pano_modify for a reframe: a projection gives the 100x50 General Panini canvas, a canvas size
// replaces it, and a rotation turns both cameras.
bool write_reframe_pano_modify(const std::filesystem::path& tool) {
  return write_tool(
      tool,
      "projection=; canvas=; output=; input=; yaw=0\n"
      "while test \"$#\" -gt 0; do case \"$1\" in --projection=*) projection=${1#*=} ;; --canvas=*) canvas=${1#*=} ;; "
      "--output=*) output=${1#*=} ;; --rotate=*) rotation=${1#*=}; yaw=${rotation%%,*} ;; "
      "--*) ;; -o) shift; output=$1 ;; *) input=$1 ;; esac; shift; done\n"
      "if test -n \"$projection\"; then\n"
      "  awk '/^p / { print \"p f19 w100 h50 v180 P\\\"100 0 0\\\"\"; next } {print}' \"$input\" > \"$output\"\n"
      "elif test -n \"$canvas\"; then\n"
      "  width=${canvas%x*}; height=${canvas#*x}\n"
      "  awk -v width=$width -v height=$height '/^p / {sub(/w[0-9]+/, \"w\" width); "
      "sub(/h[0-9]+/, \"h\" height)} {print}' \"$input\" > \"$output\"\n"
      "else cp \"$input\" \"$output\"; fi\n"
      "awk -v yaw=$yaw '/^i / {for (i=1;i<=NF;i++) if ($i ~ /^y[-+0-9.]+$/) $i=\"y\" (substr($i,2)+yaw)} "
      "{print}' \"$output\" > .rotated.pto\nmv .rotated.pto \"$output\"\n");
}

bool test_reframe_publication(const std::filesystem::path& root) {
  namespace fs = std::filesystem;
  using hm::stitching::HuginProject;
  bool ok = true;
  const fs::path game = root / "reframe-game";
  const auto source_generation = prepare_reframe_game(root, game);
  if (!source_generation)
    return false;
  const hm::stitching::StitchInputCameras source_optics = reframe_source_optics();
  const std::string pending_config = kReframePendingConfig;

  std::map<std::string, std::vector<unsigned char>> original;
  for (const auto& name : hm::stitching::stitch_artifact_names()) {
    if (name != hm::stitching::kStitchGenerationArtifact)
      original.emplace(name, read_binary_file(saved_state(game) / name));
  }
  auto unchanged = [&] {
    for (const auto& [name, bytes] : original) {
      if (read_binary_file(saved_state(game) / name) != bytes)
        return false;
    }
    return read_text_file(saved_state(game) / "config.yaml") == pending_config;
  };
  const std::string previous_pano = std::getenv("HM_PANO_MODIFY");
  const std::string previous_pto = std::getenv("HM_PTO_GEN");
  const std::string previous_optimizer = std::getenv("HM_AUTOOPTIMISER");
  const std::string previous_nona = std::getenv("HM_NONA");
  const fs::path tool = root / "reframe-pano-modify";
  ok &= expect(write_reframe_pano_modify(tool), "reframe-only pano_modify fixture must be created");
  const fs::path reframe_nona = root / "reframe-nona";
  ok &= expect(
      write_tool(
          reframe_nona, kNonaFilesLoop + "cp '" + (root / "fixtures").string() + "/'\"$file\" \"$file\"; done\n"),
      "reframe-only NONA fixture must be created");
  ::setenv("HM_PANO_MODIFY", tool.c_str(), 1);
  ::setenv("HM_NONA", reframe_nona.c_str(), 1);
  ::setenv("HM_PTO_GEN", (root / "forbidden-reframe-pto-gen").c_str(), 1);
  ::setenv("HM_AUTOOPTIMISER", (root / "forbidden-reframe-autooptimiser").c_str(), 1);
  std::vector<hm::stitching::FeatureMatch> forbidden_matches(16, {{10, 12}, {11, 12}, 1.0f});
  const auto forbidden_solve = HuginProject::Configure(game, forbidden_matches, HuginProject::Options{});
  ok &= expect(
      absl::IsFailedPrecondition(forbidden_solve) &&
          forbidden_solve.message().find("pending reframe") != std::string::npos && unchanged(),
      "full Hugin calibration cannot bypass an active reframe request");
  std::ofstream(saved_state(game) / "config.yaml") << "hstream_ui: {stitching_calibration: {reframe: null}}\n";
  const auto no_request = HuginProject::Configure(game, forbidden_matches, HuginProject::Options{});
  std::ofstream(saved_state(game) / "config.yaml") << pending_config;
  ok &= expect(
      absl::IsNotFound(no_request) && no_request.message().find("pending reframe") == std::string::npos && unchanged(),
      "a null reframe marker permits ordinary calibration to reach the unavailable optimizer tools");

  HuginProject::ReframeOptions request;
  request.expected_source_generation = *source_generation;
  request.projection = hm::stitching::StitchProjection::kGeneralPanini;
  request.projection_parameters = {100, 0, 0};
  request.projection_framing.auto_canvas = true;
  request.projection_framing.rotation_degrees = {25, 0, 0};
  request.max_canvas_dimension = 64;
  size_t validations = 0;
  bool reject_commit = false;
  request.validate_source = [&]() -> absl::Status {
    ++validations;
    if (reject_commit && validations == 2)
      return absl::AbortedError("Reframe request superseded during rendering");
    return absl::OkStatus();
  };
  bool config_saw_final_geometry = false;
  request.build_config = [&](const fs::path& staging,
                             const hm::stitching::StitchProjectionFraming&) -> absl::StatusOr<std::string> {
    const auto pose = HuginProject::ParseCameraPose(read_text_file(staging / "autooptimiser_out.pto"), 0);
    config_saw_final_geometry = pose.ok() && std::abs(pose->yaw - 25) < 1e-9 && fs::exists(staging / "panorama.tif");
    return "hstream_ui:\n  stitching_calibration:\n    invalidation_id: reframe-fixture\n    status: complete\n"
           "    rink_mask_status: pending\n";
  };
  int review_order = 0;
  request.select_leveling =
      [&](const fs::path& staging,
          const hm::stitching::StitchProjectionFraming&) -> absl::StatusOr<std::optional<std::array<double, 3>>> {
    const auto neutral = HuginProject::ParseCameraPose(read_text_file(staging / ".autooptimiser_out.aligned.pto"), 0);
    if (!neutral.ok() || std::abs(neutral->yaw) > 1e-9 ||
        read_binary_file(staging / "left.png") != original["left.png"] ||
        read_binary_file(staging / "right.png") != original["right.png"])
      return absl::FailedPreconditionError("Review dialogs require the neutral alignment and original stills");
    review_order = 1;
    return std::optional<std::array<double, 3>>({25, 0, 0});
  };
  request.select_crop = [&](const fs::path& staging, const hm::stitching::StitchProjectionFraming& framing)
      -> absl::StatusOr<hm::stitching::StitchProjectionFraming> {
    const auto pose = HuginProject::ParseCameraPose(read_text_file(staging / "autooptimiser_out.pto"), 0);
    if (review_order != 1 || !pose.ok() || std::abs(pose->yaw - 25) > 1e-9 ||
        framing.rotation_degrees != std::array<double, 3>{25, 0, 0})
      return absl::FailedPreconditionError("Crop must follow leveling against the selected rotation");
    review_order = 2;
    return framing;
  };
  auto cancelled_review = request;
  cancelled_review.projection_framing.rotation_degrees = {0, 0, 0};
  cancelled_review.select_crop = [&](const fs::path& staging, const hm::stitching::StitchProjectionFraming& framing)
      -> absl::StatusOr<hm::stitching::StitchProjectionFraming> {
    const auto checked = request.select_crop(staging, framing);
    if (!checked.ok())
      return checked.status();
    return absl::CancelledError("operator cancelled crop");
  };
  ok &= expect(
      absl::IsCancelled(HuginProject::Reframe(game, cancelled_review)) && review_order == 2 && unchanged(),
      "Cancelling crop after edited leveling must preserve promoted maps, config and retained review");
  // This request's renderer is nona and enblend, so the reframe never reads the native render's
  // switches: with values that render refuses it still reaches the crop dialog.
  for (const auto& [name, value] : kUnknownRenderSwitches)
    ::setenv(name, value, 1);
  review_order = 0;
  const auto unread = HuginProject::Reframe(game, cancelled_review);
  for (const auto& [name, value] : kUnknownRenderSwitches)
    ::unsetenv(name);
  ok &= expect(
      absl::IsCancelled(unread) && review_order == 2 && unchanged(),
      "a reframe that renders with nona and enblend must not read the native render's switches");
  auto rejected = request;
  rejected.projection_framing.auto_canvas = false;
  ok &= expect(
      absl::IsFailedPrecondition(HuginProject::Reframe(game, rejected)) && unchanged(),
      "unsupported legacy fixed-canvas reframing preserves all published artifacts");
  rejected = request;
  rejected.expected_source_generation += "-superseded";
  ok &= expect(
      absl::IsAborted(HuginProject::Reframe(game, rejected)) && unchanged(),
      "reframing rejects a replaced source generation before running tools");
  reject_commit = true;
  validations = 0;
  const auto superseded = HuginProject::Reframe(game, request);
  ok &= expect(
      absl::IsAborted(superseded) && validations == 2 && unchanged(),
      "reframing revalidates ownership after rendering and preserves the complete source on conflict");
  if (!superseded.ok() && !absl::IsAborted(superseded))
    std::cerr << "Reframe fixture failed before commit validation: " << superseded << '\n';
  reject_commit = false;
  bool cancelled = false;
  auto cancel_request = request;
  cancel_request.is_cancelled = [&] { return cancelled; };
  cancel_request.progress = [&](const std::string& stage, const std::string& phase, const std::string&) {
    if (stage == "projection" && phase == "complete")
      cancelled = true;
  };
  ok &= expect(
      absl::IsCancelled(HuginProject::Reframe(game, cancel_request)) && unchanged(),
      "cancelling the staged view preserves every source artifact and pending request");
  ::setenv("HM_TEST_STITCH_PROMOTION_FAIL_BEFORE_CONFIG", "1", 1);
  const auto failed = HuginProject::Reframe(game, request);
  ::unsetenv("HM_TEST_STITCH_PROMOTION_FAIL_BEFORE_CONFIG");
  ok &= expect(
      !failed.ok() && HuginProject::Recover(game).ok() && unchanged(),
      "reframe publication failure rolls back maps and config together");
  ::setenv("HM_TEST_STITCH_PROMOTION_INTERRUPT_AFTER_CONFIG", "1", 1);
  const auto interrupted = HuginProject::Reframe(game, request);
  ::unsetenv("HM_TEST_STITCH_PROMOTION_INTERRUPT_AFTER_CONFIG");
  const auto recovered = HuginProject::Recover(game);
  ok &= expect(
      !interrupted.ok() && recovered.ok() && config_saw_final_geometry,
      "reframe recovery commits the complete view after interrupted config-aware publication");
  const auto reframed_provenance = HuginProject::ReadCanvasProvenanceLocked(game);
  ok &= expect(
      reframed_provenance.ok() && reframed_provenance->has_value() &&
          (*reframed_provenance)->camera->input_cameras == source_optics,
      "Reframing must preserve both independent prescriptions and source identities");
  const std::string reframed = read_text_file(saved_state(game) / "autooptimiser_out.pto");
  const auto left = HuginProject::ParseCameraPose(reframed, 0);
  const auto right = HuginProject::ParseCameraPose(reframed, 1);
  ok &= expect(
      left.ok() && right.ok() && left->yaw == 25 && right->yaw == 45 &&
          read_binary_file(saved_state(game) / "hm_project.pto") == original["hm_project.pto"] &&
          read_binary_file(saved_state(game) / "left.png") == original["left.png"] &&
          read_binary_file(saved_state(game) / "right.png") == original["right.png"] &&
          YAML::LoadFile((saved_state(game) / "config.yaml").string())["hstream_ui"]["stitching_calibration"]["status"]
                  .as<std::string>() == "complete",
      "reframing retains solved alignment and exact inputs without calling pto_gen or autooptimiser");
  ok &= expect(
      absl::IsAborted(HuginProject::Reframe(game, request)),
      "a consumed source generation cannot authorize another reframe after commit");
  auto accept_existing = request;
  accept_existing.expected_source_generation = *hm::stitching::stitch_artifact_generation_id_locked(game);
  accept_existing.projection_framing = *(*reframed_provenance)->projection_framing;
  decltype(original) reviewed_artifacts;
  for (const auto& [name, bytes] : original)
    reviewed_artifacts[name] = read_binary_file(saved_state(game) / name);
  ::setenv("HM_NONA", (root / "forbidden-review-nona").c_str(), 1);
  const auto accepted_existing = HuginProject::Reframe(game, accept_existing);
  bool retained = accepted_existing.ok();
  for (const auto& [name, bytes] : reviewed_artifacts)
    retained &= read_binary_file(saved_state(game) / name) == bytes;
  ok &= expect(retained, "Accepting unchanged framing must retain every map, seam and generation without rendering");
  if (!accepted_existing.ok())
    std::cerr << accepted_existing << '\n';
  const auto fixed_game = root / "fixed-review-game";
  fs::copy(game, fixed_game, fs::copy_options::recursive);
  auto fixed_provenance = read_text_file(saved_state(fixed_game) / "stitching_canvas_provenance");
  const auto auto_canvas = fixed_provenance.find("projection-auto-canvas=1");
  if (!expect(auto_canvas != std::string::npos, "Fixed review must start from valid canvas provenance"))
    return false;
  fixed_provenance.replace(auto_canvas, std::string("projection-auto-canvas=1").size(), "projection-auto-canvas=0");
  std::ofstream(saved_state(fixed_game) / "stitching_canvas_provenance") << fixed_provenance;
  auto fixed_lock = HuginProject::RecoverAndLock(fixed_game);
  if (!fixed_lock.ok())
    return expect(false, "Fixed review fixture must lock");
  auto fixed_generation = HuginProject::GenerationId(fixed_game, **fixed_lock);
  fixed_lock->reset();
  if (!expect(fixed_generation.ok(), "Fixed review must bind a valid source generation"))
    return false;
  auto fixed_request = accept_existing;
  fixed_request.review_saved_view = true;
  fixed_request.projection_framing.auto_canvas = false;
  fixed_request.expected_source_generation = *fixed_generation;
  const auto fixed_result = HuginProject::Reframe(fixed_game, fixed_request);
  ok &= expect(fixed_result.ok(), "Reviewing an unchanged fixed canvas must provide neutral previews without new maps");
  if (!fixed_result.ok())
    std::cerr << fixed_result << '\n';
  ::setenv("HM_PANO_MODIFY", previous_pano.c_str(), 1);
  ::setenv("HM_PTO_GEN", previous_pto.c_str(), 1);
  ::setenv("HM_AUTOOPTIMISER", previous_optimizer.c_str(), 1);
  ::setenv("HM_NONA", previous_nona.c_str(), 1);
  return ok;
}

// The same reframe with the in-process renderer, which its request names. Reframe shares its
// render with a solve; here it also runs under a canvas cap, which scales the project before the
// render, and nona and enblend must stay out of it.
bool test_native_reframe(const std::filesystem::path& root) {
  namespace fs = std::filesystem;
  using hm::stitching::HuginProject;
  bool ok = true;
  const fs::path game = root / "native-reframe-game";
  const auto source_generation = prepare_reframe_game(root, game);
  if (!source_generation)
    return false;
  const fs::path pano_modify = root / "native-reframe-pano-modify";
  const fs::path pano_trafo = root / "native-reframe-pano-trafo";
  const fs::path forbidden = root / "native-reframe-forbidden-tool";
  const fs::path forbidden_ran = root / "native-reframe-forbidden-tool.ran";
  // The geometry follows the project's canvas, as Hugin's does once a cap has scaled it: camera 0
  // shows the left six tenths of the canvas and camera 1 the right six tenths, each as its whole
  // 64x48 still.
  ok &= expect(
      write_reframe_pano_modify(pano_modify) &&
          write_tool(
              pano_trafo,
              "test \"$1\" = -r\n"
              "size=$(awk '/^p / { for (i = 1; i <= NF; i++) { if ($i ~ /^w[0-9]+$/) w = substr($i, 2); "
              "if ($i ~ /^h[0-9]+$/) h = substr($i, 2) } } END { print w \" \" h }' \"$2\")\n"
              "LC_ALL=C awk -v camera=\"$3\" -v size=\"$size\" 'BEGIN { split(size, canvas, \" \") } "
              "{ printf \"%.6f %.6f\\n\", ($1 - 0.4 * canvas[1] * camera) * 64 / (0.6 * canvas[1]), "
              "$2 * 48 / canvas[2] }'\n") &&
          write_tool(forbidden, "touch '" + forbidden_ran.string() + "'\nexit 1\n"),
      "native reframe tool fixtures must be created");
  const std::string previous_pano = std::getenv("HM_PANO_MODIFY"), previous_pto = std::getenv("HM_PTO_GEN");
  const std::string previous_optimizer = std::getenv("HM_AUTOOPTIMISER"), previous_nona = std::getenv("HM_NONA");
  const std::string previous_enblend = std::getenv("HM_ENBLEND");
  ::setenv("HM_PANO_MODIFY", pano_modify.c_str(), 1);
  ::setenv("HM_PANO_TRAFO", pano_trafo.c_str(), 1);
  for (const char* tool : {"HM_NONA", "HM_ENBLEND", "HM_PTO_GEN", "HM_AUTOOPTIMISER"})
    ::setenv(tool, forbidden.c_str(), 1);

  HuginProject::ReframeOptions request;
  request.canvas_renderer = hm::stitching::CanvasRenderer::kNative;
  request.expected_source_generation = *source_generation;
  request.projection = hm::stitching::StitchProjection::kGeneralPanini;
  request.projection_parameters = {100, 0, 0};
  request.projection_framing.auto_canvas = true;
  request.projection_framing.rotation_degrees = {25, 0, 0};
  request.max_canvas_dimension = 64;
  request.validate_source = [] { return absl::OkStatus(); };
  request.build_config = [](const fs::path&,
                            const hm::stitching::StitchProjectionFraming&) -> absl::StatusOr<std::string> {
    return "hstream_ui:\n  stitching_calibration:\n    invalidation_id: reframe-fixture\n    status: complete\n"
           "    rink_mask_status: pending\n";
  };
  // An unknown value of one of the four switches is refused where a reframe begins: before the
  // source is validated, before pano_modify is asked, which a reframe asks first, and before a
  // dialog opens.
  {
    ::setenv("HM_PANO_MODIFY", forbidden.c_str(), 1);
    ::setenv("HM_PANO_TRAFO", forbidden.c_str(), 1);
    int validations = 0, dialogs = 0;
    auto refusing = request;
    refusing.validate_source = [&validations] {
      ++validations;
      return absl::OkStatus();
    };
    refusing.select_leveling = [&dialogs](const fs::path&, const hm::stitching::StitchProjectionFraming&)
        -> absl::StatusOr<std::optional<std::array<double, 3>>> {
      ++dialogs;
      return std::optional<std::array<double, 3>>();
    };
    for (const auto& [name, value] : kUnknownRenderSwitches) {
      ::setenv(name, value, 1);
      const auto refused = HuginProject::Reframe(game, refusing);
      ::unsetenv(name);
      const std::string message = std::string("an unknown value of ") + name +
          " must fail a reframe before its source is read and a tool is asked: " + refused.ToString();
      ok &= expect(
          absl::IsInvalidArgument(refused) && refused.message().find(name) != std::string_view::npos &&
              !fs::exists(forbidden_ran) && validations == 0 && dialogs == 0,
          message.c_str());
    }
    ::setenv("HM_PANO_MODIFY", pano_modify.c_str(), 1);
    ::setenv("HM_PANO_TRAFO", pano_trafo.c_str(), 1);
  }

  // Reframed as the stitcher reframes: asking for the images of the render it publishes.
  const auto reframed = [&] {
    const HuginProject::RenderedImagesRequest asking;
    return HuginProject::Reframe(game, request);
  }();
  if (!reframed.ok())
    std::cerr << reframed << '\n';
  ok &= expect(
      reframed.ok() && !fs::exists(forbidden_ran),
      "a reframe must render its view natively, without nona, enblend or a new solve");
  if (reframed.ok()) {
    const fs::path state = saved_state(game);
    const auto provenance = HuginProject::ReadCanvasProvenanceLocked(game);
    // The cap scaled the 100x50 canvas to 63x32 before the render, and the cameras fill it.
    ok &= expect(
        provenance.ok() && provenance->has_value() && (**provenance).canvas_width == 63 &&
            (**provenance).canvas_height == 32,
        "a natively reframed view must publish the capped canvas its cameras cover");
    const auto pose = HuginProject::ParseCameraPose(read_text_file(state / "autooptimiser_out.pto"), 0);
    ok &= expect(pose.ok() && pose->yaw == 25, "a natively reframed view must carry the requested rotation");
    TIFF* tiff = TIFFOpen((state / "mapping_0001.tif").c_str(), "r");
    char* software = nullptr;
    uint32_t width = 0;
    float xres = 0, x = -1;
    const bool tagged = tiff != nullptr && TIFFGetField(tiff, TIFFTAG_SOFTWARE, &software) && software != nullptr &&
        std::string(software).rfind("hstream panorama render", 0) == 0 &&
        TIFFGetField(tiff, TIFFTAG_IMAGEWIDTH, &width) && TIFFGetField(tiff, TIFFTAG_XRESOLUTION, &xres) &&
        TIFFGetField(tiff, TIFFTAG_XPOSITION, &x);
    if (tiff != nullptr)
      TIFFClose(tiff);
    ok &= expect(
        tagged && width == 38 && x * xres == 25, "the published remap must be the renderer's, placed at its camera");
    const cv::Mat seam = cv::imread((state / "seam_file.png").string(), cv::IMREAD_UNCHANGED);
    ok &= expect(
        seam.type() == CV_8UC1 && seam.size() == cv::Size(63, 32) && seam.at<uint8_t>(16, 0) == 0 &&
            seam.at<uint8_t>(16, 62) == 255,
        "the native seam of a reframed view must cover its canvas with camera 0 on the left");
    // The fixture's stills are one colour each, whichever solve published them last.
    const cv::Mat panorama = cv::imread((state / "panorama.tif").string(), cv::IMREAD_UNCHANGED);
    const cv::Mat left = cv::imread((state / "left.png").string(), cv::IMREAD_COLOR);
    const cv::Mat right = cv::imread((state / "right.png").string(), cv::IMREAD_COLOR);
    const auto opaque = [](const cv::Mat& still) {
      const cv::Vec3b colour = still.at<cv::Vec3b>(0, 0);
      return cv::Vec4b(colour[0], colour[1], colour[2], 255);
    };
    ok &= expect(
        panorama.type() == CV_8UC4 && panorama.size() == cv::Size(63, 32) && left.size() == cv::Size(64, 48) &&
            right.size() == left.size() && opaque(left) != opaque(right) &&
            panorama.at<cv::Vec4b>(16, 0) == opaque(left) && panorama.at<cv::Vec4b>(16, 62) == opaque(right),
        "the native panorama of a reframed view must show each camera on its own side");

    // A reframe offers what it rendered as a solve does.
    const auto reframed_identity = published_identity(game);
    ok &= expect(
        reframed_identity.has_value() &&
            HuginProject::HasRenderedImages(reframed_identity->generation_id, reframed_identity->fingerprint),
        "a native reframe must offer its rendered images under its published identity");

    // A second reframe starts from the compact generation the first one published: its maps are
    // not read, and its stills and project are, as they are of any other generation. Its caller
    // does not ask for the images, as a web job's saved-view edit does not.
    auto lock = HuginProject::RecoverAndLock(game);
    const auto native_generation =
        lock.ok() ? HuginProject::GenerationId(game, **lock) : absl::StatusOr<std::string>(lock.status());
    if (lock.ok())
      lock->reset();
    request.expected_source_generation = native_generation.ok() ? *native_generation : std::string();
    request.projection_framing.rotation_degrees = {15, 0, 0};
    const auto again = HuginProject::Reframe(game, request);
    if (!again.ok())
      std::cerr << again << '\n';
    const auto second_pose = HuginProject::ParseCameraPose(read_text_file(state / "autooptimiser_out.pto"), 0);
    uint16_t samples = 0, compression = 0;
    TIFF* placement = again.ok() ? TIFFOpen((state / "mapping_0000.tif").c_str(), "r") : nullptr;
    const bool compact = placement != nullptr && TIFFGetField(placement, TIFFTAG_SAMPLESPERPIXEL, &samples) &&
        TIFFGetField(placement, TIFFTAG_COMPRESSION, &compression) && samples == 1 &&
        compression == COMPRESSION_ADOBE_DEFLATE;
    if (placement != nullptr)
      TIFFClose(placement);
    ok &= expect(
        native_generation.ok() && again.ok() && !fs::exists(forbidden_ran) && second_pose.ok() &&
            second_pose->yaw == 15 && compact,
        "a view must reframe again from the compact generation a native render published");
    // The first reframe's offer was still pending. The second one's render withdrew it and,
    // for a caller that did not ask, made none of its own.
    const auto again_identity = again.ok() ? published_identity(game) : std::nullopt;
    ok &= expect(
        again_identity.has_value() && reframed_identity.has_value() &&
            again_identity->generation_id != reframed_identity->generation_id &&
            !HuginProject::HasRenderedImages(again_identity->generation_id, again_identity->fingerprint) &&
            !HuginProject::HasRenderedImages(reframed_identity->generation_id, reframed_identity->fingerprint),
        "a native reframe for a caller that did not ask must leave no rendered images in the process");
  }
  ::setenv("HM_PANO_MODIFY", previous_pano.c_str(), 1);
  ::setenv("HM_PTO_GEN", previous_pto.c_str(), 1);
  ::setenv("HM_AUTOOPTIMISER", previous_optimizer.c_str(), 1);
  ::setenv("HM_NONA", previous_nona.c_str(), 1);
  ::setenv("HM_ENBLEND", previous_enblend.c_str(), 1);
  ::unsetenv("HM_PANO_TRAFO");
  return ok;
}

// A staged in-process render and what it was encoded from: two 120x80 cameras side by side on
// a 200x80 canvas, 40 columns of overlap. The quarter pixel keeps every coordinate off (-1, -1),
// which is how Hugin says it cannot transform a pixel.
bool stage_render(const std::filesystem::path& directory, std::optional<hm::stitching::PanoramaRendered>* rendered) {
  namespace fs = std::filesystem;
  using namespace hm::stitching;
  fs::remove_all(directory);
  fs::create_directories(directory);
  const std::string project = "p f2 w200 h80 v200\ni w120 h80 f0 v70 n\"left.png\"\ni w120 h80 f0 v70 n\"right.png\"\n";
  std::ofstream(directory / "autooptimiser_out.pto") << project;
  std::ofstream(directory / "hm_project.pto") << project;
  std::ofstream(directory / "stitching_canvas_provenance") << "version=2\n";
  for (int camera = 0; camera < 2; ++camera) {
    cv::Mat still(80, 120, CV_8UC3);
    for (int y = 0; y < still.rows; ++y)
      for (int x = 0; x < still.cols; ++x)
        still.at<cv::Vec3b>(y, x) = cv::Vec3b(
            static_cast<uint8_t>(40 + x + 80 * camera),
            static_cast<uint8_t>(60 + y),
            static_cast<uint8_t>(90 + 40 * camera));
    if (!cv::imwrite((directory / (camera == 0 ? "left.png" : "right.png")).string(), still))
      return false;
  }
  PanoramaArtifactOptions options;
  options.transform = [](int camera, const std::vector<cv::Point>& panorama, std::vector<cv::Point2d>* source) {
    source->clear();
    for (const cv::Point& pixel : panorama)
      source->emplace_back(pixel.x - 80.0 * camera + 0.25, pixel.y + 0.25);
    return absl::OkStatus();
  };
  options.rendered = &rendered->emplace();
  const absl::Status status = RenderPanoramaArtifacts(directory, options);
  if (!status.ok())
    std::cerr << status << '\n';
  return status.ok();
}

// The validation a staged in-process render gets before publication: on the renderer's images,
// with the rules and statuses the decoded files get.
bool test_staged_render_validation(const std::filesystem::path& root) {
  namespace fs = std::filesystem;
  using hm::stitching::HuginProject;
  using hm::stitching::PanoramaRendered;
  bool ok = true;
  const fs::path directory = root / "staged-render";
  std::optional<PanoramaRendered> rendered;
  ::unsetenv("HM_STITCH_VALIDATE_STAGED_FILES");
  if (!expect(stage_render(directory, &rendered), "the staged render fixture must render"))
    return false;

  // A sound render passes on its images, without a decode of its seam, and keeps them.
  uint64_t decodes = HuginProject::SeamDecodesForTesting();
  absl::Status status = HuginProject::ValidateStagedRender(directory, &rendered);
  if (!status.ok())
    std::cerr << status << '\n';
  ok &= expect(
      status.ok() && rendered.has_value() && HuginProject::SeamDecodesForTesting() == decodes,
      "a staged render must validate on its images, without decoding its seam");
  // The same files alone, as promotion and a Hugin render are validated, decode it.
  std::optional<PanoramaRendered> none;
  decodes = HuginProject::SeamDecodesForTesting();
  status = HuginProject::ValidateStagedRender(directory, &none);
  ok &= expect(
      status.ok() && HuginProject::SeamDecodesForTesting() == decodes + 1,
      "the staged files of a render must validate by themselves, with one decode of the seam");

  // Each rule that rejects decoded maps and a decoded seam rejects the images with the same
  // status. The defect is put in the images, where the files stay sound, and then in the files.
  // The images' rows are scanned in bands, one a thread: two bands for these 80 rows on a host
  // with more than one processor, rows 0 to 39 and 40 to 79. `inside` lies in the first band and
  // `late` in the second.
  const cv::Rect inside(10, 10, 1, 1);
  const cv::Rect late(10, 70, 1, 1);
  struct Defect {
    const char* name;
    const char* message;
    std::function<void(PanoramaRendered*)> damage;
  };
  const std::vector<Defect> defects{
      {"a pair with one coordinate unmapped",
       "Hugin remap has inconsistent unmapped coordinates",
       [&](PanoramaRendered* images) { images->maps.cameras[1].x(inside).setTo(65535); }},
      {"a coordinate outside the source image",
       "Hugin remap coordinate lies outside its source image",
       [&](PanoramaRendered* images) { images->maps.cameras[0].y(inside).setTo(80); }},
      {"a coordinate outside the source image in the last rows alone",
       "Hugin remap coordinate lies outside its source image",
       [&](PanoramaRendered* images) { images->maps.cameras[0].y(late).setTo(80); }},
      // Two rules broken in rows of different bands: the earlier row decides, as it does when
      // the rows are decoded one after the other.
      {"an unmapped coordinate in an early row and one outside the source in a late row",
       "Hugin remap has inconsistent unmapped coordinates",
       [&](PanoramaRendered* images) {
         images->maps.cameras[0].x(inside).setTo(65535);
         images->maps.cameras[0].y(late).setTo(80);
       }},
      {"maps that copy one source pixel",
       "Hugin remap coordinate coverage is empty or geometrically degenerate for camera 1",
       [](PanoramaRendered* images) {
         images->maps.cameras[1].x.setTo(12);
         images->maps.cameras[1].y.setTo(12);
       }},
      {"a seam that names one camera",
       "PNG seam is uniform",
       [](PanoramaRendered* images) { images->labels.setTo(255); }},
  };
  const auto write_images = [&](const PanoramaRendered& images) {
    bool written = cv::imwrite((directory / "seam_file.png").string(), images.labels);
    for (int camera = 0; camera < 2; ++camera) {
      const std::string prefix = "mapping_000" + std::to_string(camera);
      written = written && cv::imwrite((directory / (prefix + "_x.tif")).string(), images.maps.cameras[camera].x) &&
          cv::imwrite((directory / (prefix + "_y.tif")).string(), images.maps.cameras[camera].y);
    }
    return written;
  };
  // The render's images with pixels of their own, to alter while the staged files stay as they are.
  const auto copy_of = [](const PanoramaRendered& images) {
    std::optional<PanoramaRendered> copy = PanoramaRendered{};
    for (size_t camera = 0; camera < 2; ++camera) {
      copy->maps.cameras[camera] = images.maps.cameras[camera];
      copy->maps.cameras[camera].x = images.maps.cameras[camera].x.clone();
      copy->maps.cameras[camera].y = images.maps.cameras[camera].y.clone();
    }
    copy->maps.canvas = images.maps.canvas;
    copy->labels = images.labels.clone();
    return copy;
  };
  for (const Defect& defect : defects) {
    if (!expect(stage_render(directory, &rendered), "the staged render fixture must render again"))
      return false;
    std::optional<PanoramaRendered> damaged = copy_of(*rendered);
    defect.damage(&*damaged);
    const PanoramaRendered kept = *damaged;
    const absl::Status in_memory = HuginProject::ValidateStagedRender(directory, &damaged);
    none.reset();
    const absl::Status files =
        write_images(kept) ? HuginProject::ValidateStagedRender(directory, &none) : absl::UnknownError("not written");
    if (in_memory.code() != files.code() || in_memory.message() != files.message())
      std::cerr << "images: " << in_memory << "\nfiles: " << files << '\n';
    ok &= expect(
        absl::IsFailedPrecondition(in_memory) && in_memory.message().find(defect.message) != std::string_view::npos &&
            in_memory.code() == files.code() && in_memory.message() == files.message(),
        defect.name);
  }

  // A camera whose pairs are mapped in the later rows alone covers enough of its still, on the
  // images as in the files: what the bands after the first count is added to the first's.
  if (!expect(stage_render(directory, &rendered), "the staged render fixture must render again"))
    return false;
  {
    std::optional<PanoramaRendered> lower = copy_of(*rendered);
    for (cv::Mat* map : {&lower->maps.cameras[1].x, &lower->maps.cameras[1].y})
      map->rowRange(0, 40).setTo(65535);
    const PanoramaRendered kept = *lower;
    const absl::Status in_memory = HuginProject::ValidateStagedRender(directory, &lower);
    none.reset();
    const absl::Status files =
        write_images(kept) ? HuginProject::ValidateStagedRender(directory, &none) : absl::UnknownError("not written");
    if (!in_memory.ok() || !files.ok())
      std::cerr << "images: " << in_memory << "\nfiles: " << files << '\n';
    ok &= expect(
        in_memory.ok() && files.ok(),
        "coverage in the later rows alone must pass on the images as it does in the files");
  }

  // Cancelled while the pairs are scanned.
  if (!expect(stage_render(directory, &rendered), "the staged render fixture must render again"))
    return false;
  status = HuginProject::ValidateStagedRender(directory, &rendered, [] { return true; });
  ok &= expect(absl::IsCancelled(status), "a validation cancelled during the scan must report the cancellation");

  // Images that are not the staged files' own are not used, and not kept for anything later.
  rendered->maps.cameras[1].rectangle.x += 1;
  decodes = HuginProject::SeamDecodesForTesting();
  status = HuginProject::ValidateStagedRender(directory, &rendered);
  ok &= expect(
      status.ok() && !rendered.has_value() && HuginProject::SeamDecodesForTesting() == decodes + 1,
      "images placed elsewhere than the staged files must be dropped and the files validated");

  // HM_STITCH_VALIDATE_STAGED_FILES=1 decodes the staged files as well and holds them to the
  // images. A staged map or seam that is sound by itself and is not what was rendered passes
  // without the switch and fails with it.
  for (const char* altered : {"mapping_0001_y.tif", "seam_file.png"}) {
    if (!expect(stage_render(directory, &rendered), "the staged render fixture must render again"))
      return false;
    ::setenv("HM_STITCH_VALIDATE_STAGED_FILES", "1", 1);
    decodes = HuginProject::SeamDecodesForTesting();
    status = HuginProject::ValidateStagedRender(directory, &rendered);
    ok &= expect(
        status.ok() && rendered.has_value() && HuginProject::SeamDecodesForTesting() > decodes,
        "the staged-file switch must decode the files of a sound render and pass it");
    PanoramaRendered other = *rendered;
    if (std::string(altered) == "seam_file.png") {
      other.labels = rendered->labels.clone();
      other.labels(cv::Rect(100, 40, 4, 4)).setTo(rendered->labels.at<uint8_t>(40, 100) == 0 ? 255 : 0);
    } else {
      other.maps.cameras[1].y = rendered->maps.cameras[1].y.clone();
      other.maps.cameras[1].y.at<uint16_t>(20, 30) =
          static_cast<uint16_t>(other.maps.cameras[1].y.at<uint16_t>(20, 30) + 1);
    }
    ok &= expect(write_images(other), "an altered staged file must be written");
    status = HuginProject::ValidateStagedRender(directory, &rendered);
    ok &= expect(
        absl::IsDataLoss(status), "the staged-file switch must catch a staged file that is not the rendered image");
    ::unsetenv("HM_STITCH_VALIDATE_STAGED_FILES");
    status = HuginProject::ValidateStagedRender(directory, &rendered);
    ok &= expect(status.ok(), "without the switch the staged files are not decoded");
  }

  // The switch is 0 or 1. 0 is the default spelled out. Any other value is an error while there
  // are images to validate, not a validation without the decode that was asked for. A generation
  // that is validated from its files never reads it.
  if (!expect(stage_render(directory, &rendered), "the staged render fixture must render again"))
    return false;
  ::setenv("HM_STITCH_VALIDATE_STAGED_FILES", "0", 1);
  decodes = HuginProject::SeamDecodesForTesting();
  status = HuginProject::ValidateStagedRender(directory, &rendered);
  ok &= expect(
      status.ok() && rendered.has_value() && HuginProject::SeamDecodesForTesting() == decodes,
      "the staged-file switch at 0 must validate on the images alone");
  ::setenv("HM_STITCH_VALIDATE_STAGED_FILES", "yes", 1);
  status = HuginProject::ValidateStagedRender(directory, &rendered);
  ok &= expect(
      absl::IsInvalidArgument(status) &&
          status.message().find("HM_STITCH_VALIDATE_STAGED_FILES") != std::string_view::npos,
      "the staged-file switch must refuse a value that is neither 0 nor 1");
  none.reset();
  status = HuginProject::ValidateStagedRender(directory, &none);
  ok &= expect(status.ok(), "a generation validated from its files must not read the staged-file switch");
  ::unsetenv("HM_STITCH_VALIDATE_STAGED_FILES");
  return ok;
}

} // namespace

bool test_readonly_source_promotion(const std::filesystem::path& root) {
  namespace fs = std::filesystem;
  namespace operation = hm::game_operation;
  using hm::stitching::HuginProject;
  const fs::path source = root / "owned-promotion-source";
  const fs::path destination = root / "owned-promotion-destination";
  fs::create_directories(source);
  fs::create_directories(destination);
  std::ofstream(saved_state(source) / "config.yaml") << "{}\n";
  std::ofstream(saved_state(destination) / "config.yaml") << "{}\n";
  if (!expect(HuginProject::PromoteArtifacts(root / "game", source).ok(), "source snapshot fixture must publish"))
    return false;
  const fs::path seam_path = saved_state(source) / "seam_file.png";
  const cv::Mat seam = cv::imread(seam_path.string(), cv::IMREAD_GRAYSCALE);
  if (!expect(!seam.empty() && seam.cols > 2 && seam.rows > 2, "source snapshot seam must permit a positioned crop"))
    return false;
  if (!cv::imwrite(seam_path.string(), seam(cv::Rect(1, 1, seam.cols - 2, seam.rows - 2))) ||
      !add_png_pixel_offset(seam_path, 1, 1))
    return false;
  auto owner = operation::LocalOwner("pipeline", "retained-preview", "retained-preview-token");
  {
    auto lock = operation::Lock::Acquire(source);
    if (!expect(lock.ok() && (*lock)->Claim(owner).ok(), "source preview owner fixture must be retained"))
      return false;
  }
  const auto owner_bytes = read_binary_file(saved_state(source) / "game-operation.yaml");
  const auto seam_bytes = read_binary_file(seam_path);
  const auto seam_time = fs::last_write_time(seam_path);
  const auto config_bytes = read_binary_file(saved_state(source) / "config.yaml");
  // Hold a real main-game snapshot until the first refusal. The candidate
  // must be free while waiting, even for a selection in the reverse direction.
  auto reader = hm::stitching::try_lock_canvas_constraint_snapshot(destination);
  if (!expect(reader.ok() && *reader, "main game reader must acquire its snapshot"))
    return false;
  bool source_free = false;
  const auto release_reader = [&] {
    auto snapshot = hm::stitching::try_lock_canvas_constraint_snapshot(source);
    source_free = snapshot.ok() && *snapshot;
    reader->reset();
    return false;
  };
  operation::Asking retry{std::chrono::seconds(5), release_reader};
  int builds = 0;
  const auto build = [&]() -> absl::StatusOr<std::string> {
    ++builds;
    return read_text_file(saved_state(source) / "config.yaml");
  };
  const auto promoted = HuginProject::PromoteArtifactsAndConfig(source, destination, build, &retry);
  if (!expect(source_free && builds == 1, "promotion must release the candidate between tries and publish once"))
    return false;
  if (!expect(
          promoted.ok() && cv::imread((saved_state(destination) / "seam_file.png").string()).size() == seam.size() &&
              read_binary_file(seam_path) == seam_bytes && fs::last_write_time(seam_path) == seam_time &&
              read_binary_file(saved_state(source) / "game-operation.yaml") == owner_bytes &&
              read_binary_file(saved_state(source) / "config.yaml") == config_bytes,
          "promotion must normalize only its staging copy while preserving the source owner, config and seam"))
    return false;
  const auto destination_generation = read_binary_file(saved_state(destination) / "stitching_generation_id");
  for (const char* marker : {".hstream-stitch-recovery-pending", ".hstream-rink-recovery-pending"}) {
    const auto pending = saved_state(source) / marker;
    std::ofstream(pending).close();
    const auto rejected = HuginProject::PromoteArtifacts(source, destination);
    if (!expect(
            absl::IsUnavailable(rejected) && fs::exists(pending) &&
                read_binary_file(saved_state(destination) / "stitching_generation_id") == destination_generation,
            "source journals must block promotion without being recovered or changing the destination"))
      return false;
    fs::remove(pending);
  }
  for (const auto& game : {source, destination}) {
    const int writer = ::open((saved_state(game) / ".hstream-stitch.lock").c_str(), O_RDWR | O_CLOEXEC);
    if (!expect(writer >= 0 && ::flock(writer, LOCK_EX | LOCK_NB) == 0, "writer fixture must lock artifacts"))
      return false;
    const auto busy = HuginProject::PromoteArtifacts(source, destination);
    operation::Asking bounded{std::chrono::milliseconds(25), {}};
    const auto refused = HuginProject::PromoteArtifactsAndConfig(source, destination, build, &bounded);
    ::close(writer);
    if (!expect(absl::IsUnavailable(busy), "an active publication must reject promotion without waiting"))
      return false;
    const bool waited = bounded.refused >= bounded.patience;
    if (!expect(
            absl::IsUnavailable(refused) && builds == 1 && waited == (game == destination) &&
                read_binary_file(saved_state(destination) / "stitching_generation_id") == destination_generation,
            "only a busy destination may be retried and it must still block publication at the limit"))
      return false;
  }
  {
    auto lock = operation::Lock::Acquire(destination);
    auto destination_owner = operation::LocalOwner("pipeline", "destination-run", "destination-token");
    if (!expect(lock.ok() && (*lock)->Claim(destination_owner).ok(), "destination owner fixture must be reserved"))
      return false;
  }
  return expect(
      !HuginProject::PromoteArtifacts(source, destination).ok() &&
          read_binary_file(saved_state(destination) / "stitching_generation_id") == destination_generation &&
          read_binary_file(saved_state(source) / "game-operation.yaml") == owner_bytes,
      "read-only source access must never bypass destination ownership");
}

int main(int argc, char** argv) {
  if (argc == 2 && std::string(argv[1]) == "--native-enblend-fixture")
    return write_native_enblend_fixture() ? 0 : 1;
  ::setenv("HM_TEST_FORCE_TRANSACTION_RECOVERY_SCAN", "1", 1);
  // These cases drive nona and enblend through fake tools and check what the Hugin path makes
  // of their output, so their options keep the reference renderer the options start with. The
  // two native cases above ask for the native renderer, which has its own test,
  // PanoramaRenderTest.cpp.
  // The native cases render the form a process gets by default unless they name one.
  ::unsetenv("HM_STITCH_ARTIFACT_FORMAT");
  // The fake tools record the wait policy calibration gives them, not one this test inherited.
  ::unsetenv("OMP_WAIT_POLICY");
  bool ok = true;
  const auto lens_project = [](const std::string& left, const std::string& right) {
    return "p f2 w3600 h1800 v360\ni w7680 h4320 f0 v140.814531700907 " + left +
        " n\"left e19950752.png\"\ni w7680 h4320 f0 v=0 " + right + " n\"right.png\"\n";
  };
  for (const auto& centers : {
           std::pair{"", ""},
           std::pair{"d-10.102540338009 e620.178405843678", "d=0 e=0"},
           std::pair{"d=1 e=1", "d3840 e-2160"},
       }) {
    ok &= expect(
        hm::stitching::HuginProject::ValidateLensCenters(lens_project(centers.first, centers.second)).ok(),
        "valid, omitted, and linked lens centers must accept real offsets and ignore quoted filenames");
  }
  for (const auto& centers : {
           std::pair{"d-5994.05661772679 e19950752.8660212", "d=0 e=0"},
           std::pair{"e19950752.8660212", "e=0"},
           std::pair{"d3840.01", ""},
           std::pair{"e-2160.01", ""},
           std::pair{"", "e2161"},
           std::pair{"e=1", "e=0"},
           std::pair{"e=0", ""},
           std::pair{"e=9", ""},
           std::pair{"e=-1", ""},
           std::pair{"e=1junk", ""},
           std::pair{"e1e999", ""},
           std::pair{"enan", ""},
           std::pair{"e1junk", ""},
           std::pair{"e0 e10", ""},
       }) {
    ok &= expect(
        absl::IsFailedPrecondition(
            hm::stitching::HuginProject::ValidateLensCenters(lens_project(centers.first, centers.second))),
        "runaway, nonfinite, malformed, duplicate, and cyclic lens centers must reject the calibration");
  }
  const std::string alignment_source =
      "p f2 w100 h50 v180\n"
      "i w64 h48 f0 v100 r0 p0 y10 n\"left.png\"\n"
      "i w64 h48 f0 v100 r0 p0 y30 n\"right.png\"\n"
      "c n0 N1 x10 y12 X11 Y12 t0\n";
  // Recorded output from pano_modify --rotate=7,-4,3. Noncommuting rotations
  // exercise the matrix convention rather than comparing Euler differences.
  const std::string alignment_rotated =
      "p f2 w200 h100 v180\n"
      "i w64 h48 f0 v100 r2.25927630047816 p-4.45997267347576 y17.0167980111179 n\"left.png\"\n"
      "i w64 h48 f0 v100 r0.594426988455201 p-4.96315542054792 y37.0790242342401 n\"right.png\"\n"
      "c n0 N1 x10 y12 X11 Y12 t0\n";
  ok &= expect(
      hm::stitching::HuginProject::ValidateReframeAlignment(alignment_source, alignment_rotated, {0, 0, 0}, {7, -4, 3})
          .ok(),
      "reframe validation accepts a common Hugin rotation without changing relative camera alignment");
  ok &= expect(
      hm::stitching::HuginProject::ValidateReframeAlignment(alignment_rotated, alignment_source, {7, -4, 3}, {0, 0, 0})
          .ok(),
      "reframe validation accepts undoing a noncommuting published rotation");
  ok &= expect(
      !hm::stitching::HuginProject::ValidateReframeAlignment(alignment_source, alignment_source, {0, 0, 0}, {7, -4, 3})
           .ok(),
      "a projection tool that ignores requested view rotation is rejected");
  for (const auto& change : std::vector<std::pair<std::string, std::string>>{
           {"v100", "v101"}, {"x10", "x11"}, {"y30", "y31"}, {"right.png", "wrong.png"}}) {
    std::string changed = alignment_source;
    changed.replace(changed.find(change.first), change.first.size(), change.second);
    ok &= expect(
        !hm::stitching::HuginProject::ValidateReframeAlignment(alignment_source, changed, {0, 0, 0}, {0, 0, 0}).ok(),
        "reframe validation rejects changed intrinsics, control points, relative pose, or image identity");
  }
  std::vector<hm::stitching::FeatureMatch> matches;
  for (int i = 0; i < 16; ++i) {
    matches.push_back({{i + 0.25f, i + 1.5f}, {i + 2.75f, i + 3.125f}, 0.9f});
  }
  const std::string base =
      "# hugin project file\n"
      "p f2 w12092 h9267 v360\n"
      "# control points\n"
      "c n0 N1 x999 y999 X999 Y999 t0\n"
      "#hugin_optimizeReferenceImage 0\n";
  auto inserted = hm::stitching::HuginProject::InsertControlPoints(base, matches);
  ok &= expect(inserted.ok(), "valid control points must insert");
  if (inserted.ok()) {
    ok &= expect(
        inserted->find("x0.25 y1.5 X2.75 Y3.125 t0") != std::string::npos, "PTO decimals must be locale independent");
    ok &= expect(inserted->find("x999") == std::string::npos, "old PTO control points must be removed");
    size_t count = 0;
    for (size_t at = 0; (at = inserted->find("\nc n0 N1 ", at)) != std::string::npos; at += 2)
      ++count;
    ok &= expect(count == matches.size(), "every selected match must produce one control point");
  }
  auto canvas = hm::stitching::HuginProject::ParseCanvasSize(base);
  ok &= expect(canvas.ok() && canvas->first == 12092 && canvas->second == 9267, "PTO canvas dimensions must parse");
  auto projection = hm::stitching::HuginProject::ParseProjection(base);
  ok &= expect(projection.ok() && *projection == 2, "PTO panorama projection must parse");
  auto horizontal_fov = hm::stitching::HuginProject::ParseHorizontalFov(base);
  ok &= expect(horizontal_fov.ok() && *horizontal_fov == 360.0, "PTO panorama horizontal FOV must parse");
  ok &= expect(!hm::stitching::HuginProject::ParseProjection("p w12 h6\n").ok(), "missing projection must fail");
  ok &= expect(!hm::stitching::HuginProject::ParseHorizontalFov("p f2 w12 h6\n").ok(), "missing FOV must fail");
  ok &= expect(!hm::stitching::HuginProject::ParseCanvasSize("p f2 w12 v360\n").ok(), "missing height must fail");
  const std::string pose_project =
      "i w5312 h2988 f0 r-1.25e-2 p2.5 y-43.75 Tpy0 n\"left.png\"\n"
      "i w5312 h2988 f0 r=0 p=0 y=0 r0.125 p-4.25 y43.5 n\"right.png\"\n";
  auto pose = hm::stitching::HuginProject::ParseCameraPose(pose_project, 1);
  ok &= expect(
      pose.ok() && std::abs(pose->roll - 0.125) < 1e-12 && std::abs(pose->pitch + 4.25) < 1e-12 &&
          std::abs(pose->yaw - 43.5) < 1e-12,
      "PTO camera pose must parse without confusing linked or translation tokens");
  ok &= expect(
      !hm::stitching::HuginProject::ParseCameraPose("i w1 h1 rnan p0 y0 n\"bad.png\"\n", 0).ok(),
      "non-finite PTO camera pose must fail");
  ok &=
      expect(!hm::stitching::HuginProject::ParseCameraPose(pose_project, 2).ok(), "missing PTO image index must fail");
  matches.resize(10);
  ok &= expect(hm::stitching::HuginProject::InsertControlPoints(base, matches).ok(), "ten control points must insert");
  matches.resize(9);
  ok &=
      expect(!hm::stitching::HuginProject::InsertControlPoints(base, matches).ok(), "too few control points must fail");
  matches.resize(16, hm::stitching::FeatureMatch{{0.0f, 0.0f}, {1.0f, 1.0f}, 1.0f});
  matches[0].left.x = std::nanf("");
  ok &=
      expect(!hm::stitching::HuginProject::InsertControlPoints(base, matches).ok(), "non-finite coordinates must fail");

  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / ("hstream-hugin-test-" + std::to_string(::getpid()));
  fs::remove_all(root);
  fs::create_directories(root / "game");
  ok &= test_fresh_metadata_keeps_descriptor_and_symlink_identity(root);
  ok &= expect(
      cv::imwrite((saved_state(root / "game") / "left.png").string(), cv::Mat(48, 64, CV_8UC3, cv::Scalar(1, 2, 3))),
      "left source fixture must exist");
  ok &= expect(
      cv::imwrite((saved_state(root / "game") / "right.png").string(), cv::Mat(48, 64, CV_8UC3, cv::Scalar(4, 5, 6))),
      "right source fixture must exist");
  const fs::path pto_gen = root / "pto_gen";
  const fs::path pto_gen_args = root / "pto_gen.args";
  const fs::path autooptimiser = root / "autooptimiser";
  const fs::path autooptimiser_args = root / "autooptimiser.args";
  const fs::path pano_modify = root / "pano_modify";
  const fs::path pano_modify_args = root / "pano_modify.args";
  const fs::path nona = root / "nona";
  const fs::path nona_invocations = root / "nona.invocations";
  const fs::path enblend = root / "enblend";
  const fs::path enblend_invocations = root / "enblend.invocations";
  const fs::path fixtures = root / "fixtures";
  const fs::path rounding_overflow_fixtures = root / "rounding-overflow-fixtures";
  fs::create_directories(fixtures);
  fs::create_directories(rounding_overflow_fixtures);
  constexpr float boundary_resolution = 8033.26416015625f;
  ok &= expect(
      write_spatial_tiff_tags(fixtures / "mapping_0000.tif", 40, 32, 3490.974853515625f, boundary_resolution),
      "first fake mapping must exist");
  ok &= expect(
      write_spatial_tiff_tags(fixtures / "mapping_0001.tif", 40, 32, 3490.97509765625f, boundary_resolution),
      "second fake mapping must exist");
  ok &= expect(write_remap_pair(fixtures, "mapping_0000", 40, 32), "first fake CV_16U remap must exist");
  ok &= expect(write_remap_pair(fixtures, "mapping_0001", 40, 32), "second fake CV_16U remap must exist");
  ok &= expect(
      write_spatial_tiff_tags(rounding_overflow_fixtures / "mapping_0000.tif", 32, 32, 0.0f, 1.0f) &&
          write_spatial_tiff_tags(rounding_overflow_fixtures / "mapping_0001.tif", 33, 32, 32.0f, 1.0f) &&
          write_remap_pair(rounding_overflow_fixtures, "mapping_0000", 32, 32) &&
          write_remap_pair(rounding_overflow_fixtures, "mapping_0001", 33, 32),
      "rounding overflow fixtures must describe a 65-pixel canvas");
  cv::Mat seam(30, 40, CV_8U, cv::Scalar(0));
  seam.colRange(20, 40).setTo(255);
  ok &= expect(cv::imwrite((fixtures / "seam_file.png").string(), seam), "fake seam must exist");
  ok &= expect(
      add_png_pixel_offset(fixtures / "seam_file.png", 1, 1), "fake cropped enblend seam must carry an oFFs origin");

  ok &= expect(write_positioned_tiff(fixtures / "seam_file.tif", seam, 1.0f, 1.0f), "positioned TIFF mask must exist");
  const fs::path seam_validation = root / "seam-validation";
  fs::create_directories(seam_validation);
  const fs::path corrupt_offset = seam_validation / "corrupt-offset.png";
  ok &= expect(cv::imwrite(corrupt_offset.string(), seam), "corrupt-offset fixture must be encoded");
  ok &= expect(
      add_png_pixel_offset(corrupt_offset, 1, 1) && corrupt_png_pixel_offset_without_updating_crc(corrupt_offset),
      "corrupt-offset fixture must retain a stale oFFs CRC");
  ok &= expect(
      absl::IsFailedPrecondition(hm::stitching::HuginProject::ValidateAndNormalizeSeam(corrupt_offset, 42, 32)),
      "a corrupt oFFs payload must fail closed even when libpng can decode the pixels");

  const fs::path duplicate_offset = seam_validation / "duplicate-offset.png";
  ok &= expect(cv::imwrite(duplicate_offset.string(), seam), "duplicate-offset fixture must be encoded");
  ok &= expect(
      add_png_pixel_offset(duplicate_offset, 1, 1) && add_png_pixel_offset(duplicate_offset, 1, 1),
      "duplicate-offset fixture must contain two valid oFFs chunks");
  ok &= expect(
      absl::IsFailedPrecondition(hm::stitching::HuginProject::ValidateAndNormalizeSeam(duplicate_offset, 42, 32)),
      "duplicate oFFs chunks must fail closed");

  const fs::path late_offset = seam_validation / "late-offset.png";
  ok &= expect(cv::imwrite(late_offset.string(), seam), "late-offset fixture must be encoded");
  ok &= expect(
      add_png_pixel_offset(late_offset, 1, 1) && move_png_pixel_offset_after_first_image_data(late_offset),
      "late-offset fixture must carry its oFFs chunk after IDAT");
  ok &= expect(
      absl::IsFailedPrecondition(hm::stitching::HuginProject::ValidateAndNormalizeSeam(late_offset, 42, 32)),
      "an oFFs chunk after image data must fail closed instead of being ignored");

  const fs::path interrupted_normalization = seam_validation / "interrupted-normalization.png";
  ok &= expect(
      cv::imwrite(interrupted_normalization.string(), seam) && add_png_pixel_offset(interrupted_normalization, 1, 1),
      "interrupted-normalization fixture must carry an oFFs origin");
  const std::vector<unsigned char> original_interrupted_seam = read_binary_file(interrupted_normalization);
  ::setenv("HM_TEST_SEAM_NORMALIZATION_FAIL_BEFORE_RENAME", "1", 1);
  const auto interrupted_normalization_status =
      hm::stitching::HuginProject::ValidateAndNormalizeSeam(interrupted_normalization, 42, 32);
  ::unsetenv("HM_TEST_SEAM_NORMALIZATION_FAIL_BEFORE_RENAME");
  bool temporary_remains = false;
  for (const auto& entry : fs::directory_iterator(seam_validation)) {
    if (entry.path().filename().string().rfind(".interrupted-normalization.png.normalize-", 0) == 0)
      temporary_remains = true;
  }
  ok &= expect(
      !interrupted_normalization_status.ok() &&
          read_binary_file(interrupted_normalization) == original_interrupted_seam && !temporary_remains,
      "failed normalization must preserve the published seam and remove its temporary file");
  ok &= expect(
      hm::stitching::HuginProject::ValidateAndNormalizeSeam(interrupted_normalization, 42, 32).ok() &&
          cv::imread(interrupted_normalization.string(), cv::IMREAD_GRAYSCALE).size() == cv::Size(42, 32),
      "successful normalization must atomically publish the full-canvas seam");

  const fs::path missing_offset_edge = seam_validation / "missing-offset-edge.png";
  cv::Mat one_pixel_short_seam(31, 42, CV_8U, cv::Scalar(0));
  one_pixel_short_seam.colRange(21, 42).setTo(255);
  ok &= expect(cv::imwrite(missing_offset_edge.string(), one_pixel_short_seam), "edge-cropped seam must be encoded");
  const auto missing_offset_status = hm::stitching::HuginProject::ValidateAndNormalizeSeam(missing_offset_edge, 42, 32);
  const cv::Mat normalized_missing_offset = cv::imread(missing_offset_edge.string(), cv::IMREAD_GRAYSCALE);
  cv::Mat expected_missing_offset;
  cv::copyMakeBorder(one_pixel_short_seam, expected_missing_offset, 0, 1, 0, 0, cv::BORDER_REPLICATE);
  ok &= expect(
      missing_offset_status.ok() && normalized_missing_offset.size() == cv::Size(42, 32) &&
          cv::norm(normalized_missing_offset, expected_missing_offset, cv::NORM_INF) == 0,
      "one-pixel origin-zero enblend seam without oFFs metadata must be normalized");

  const fs::path missing_offset_large = seam_validation / "missing-offset-large.png";
  cv::Mat large_mismatch_seam(30, 40, CV_8U, cv::Scalar(0));
  large_mismatch_seam.colRange(20, 40).setTo(255);
  ok &=
      expect(cv::imwrite(missing_offset_large.string(), large_mismatch_seam), "large mismatched seam must be encoded");
  ok &= expect(
      absl::IsFailedPrecondition(hm::stitching::HuginProject::ValidateAndNormalizeSeam(missing_offset_large, 42, 32)),
      "larger origin-zero enblend seam mismatch without oFFs metadata must still fail closed");
  const fs::path cropped_maps = root / "cropped-nona-coordinates";
  fs::create_directories(cropped_maps);
  cv::Mat full_x(365, 730, CV_16U), full_y(365, 730, CV_16U);
  for (int row = 0; row < full_x.rows; ++row)
    for (int column = 0; column < full_x.cols; ++column) {
      full_x.at<uint16_t>(row, column) = static_cast<uint16_t>(column);
      full_y.at<uint16_t>(row, column) = static_cast<uint16_t>(row);
    }
  full_x.at<uint16_t>(50, 80) = full_y.at<uint16_t>(50, 80) = 65535;
  for (int camera = 0; camera < 2; ++camera) {
    const std::string prefix = "mapping_000" + std::to_string(camera);
    ok &= expect(
        write_positioned_tiff(
            cropped_maps / (prefix + ".tif"), cv::Mat(292, 584, CV_8UC4, cv::Scalar(1, 2, 3, 255)), 73, 36) &&
            write_positioned_tiff(cropped_maps / (prefix + "_x.tif"), full_x, 0, 0) &&
            write_positioned_tiff(cropped_maps / (prefix + "_y.tif"), full_y, 0, 0),
        "explicit PTO crop must have full-canvas coordinate fixtures");
  }
  const auto rgba_before_crop = read_binary_file(cropped_maps / "mapping_0000.tif");
  const auto normalized_coordinates = hm::stitching::HuginProject::NormalizeNonaCoordinateMaps(cropped_maps);
  if (!normalized_coordinates.ok())
    std::cerr << normalized_coordinates << '\n';
  ok &= expect(normalized_coordinates.ok(), "nona full-canvas coordinate maps must crop to their RGBA rectangle");
  for (int camera = 0; camera < 2; ++camera) {
    const std::string prefix = "mapping_000" + std::to_string(camera);
    for (const auto& axis : {std::make_pair("_x.tif", full_x), std::make_pair("_y.tif", full_y)}) {
      const auto path = cropped_maps / (prefix + axis.first);
      const auto actual = cv::imread(path.string(), cv::IMREAD_UNCHANGED);
      const cv::Mat expected = axis.second(cv::Rect(73, 36, 584, 292));
      ok &= expect(
          actual.type() == CV_16U && actual.size() == expected.size() && cv::norm(actual, expected, cv::NORM_INF) == 0,
          "coordinate crop must preserve all uint16 pixels, including unmapped sentinels");
      TIFF* tif = TIFFOpen(path.c_str(), "r");
      float x = -1, y = -1;
      const bool positioned =
          tif && TIFFGetField(tif, TIFFTAG_XPOSITION, &x) && TIFFGetField(tif, TIFFTAG_YPOSITION, &y);
      if (tif)
        TIFFClose(tif);
      ok &= expect(positioned && x == 73 && y == 36, "normalized coordinate TIFFs must carry the RGBA placement");
    }
  }
  ok &= expect(
      read_binary_file(cropped_maps / "mapping_0000.tif") == rgba_before_crop,
      "coordinate normalization must not rewrite the generated RGBA image");
  const auto normalized_before = read_binary_file(cropped_maps / "mapping_0000_x.tif");
  ok &= expect(
      hm::stitching::HuginProject::NormalizeNonaCoordinateMaps(cropped_maps).ok() &&
          read_binary_file(cropped_maps / "mapping_0000_x.tif") == normalized_before,
      "already normalized coordinate maps must remain byte-for-byte unchanged");
  ok &= expect(
      write_positioned_tiff(
          cropped_maps / "mapping_0000.tif", cv::Mat(292, 584, CV_8UC4, cv::Scalar(1, 2, 3, 255)), 700, 36) &&
          write_positioned_tiff(cropped_maps / "mapping_0000_x.tif", full_x, 0, 0),
      "out-of-bounds coordinate crop fixture must exist");
  const auto invalid_before = read_binary_file(cropped_maps / "mapping_0000_x.tif");
  ok &= expect(
      !hm::stitching::HuginProject::NormalizeNonaCoordinateMaps(cropped_maps).ok() &&
          read_binary_file(cropped_maps / "mapping_0000_x.tif") == invalid_before,
      "a crop outside its coordinate canvas must fail without changing its map");

  const fs::path positioned_mask = seam_validation / "enblend-origin-zero.tif";
  const fs::path positioned_png = seam_validation / "enblend-normalized.png";
  ok &= expect(
      write_positioned_tiff(positioned_mask, large_mismatch_seam, 0.0f, 0.0f),
      "cropped mask TIFF must retain its explicit zero origin");
  const auto positioned_status =
      hm::stitching::HuginProject::NormalizeEnblendMask(positioned_mask, positioned_png, 48, 32);
  cv::Mat positioned_expected;
  cv::copyMakeBorder(large_mismatch_seam, positioned_expected, 0, 2, 0, 8, cv::BORDER_REPLICATE);
  ok &= expect(
      positioned_status.ok() &&
          cv::norm(cv::imread(positioned_png.string(), cv::IMREAD_GRAYSCALE), positioned_expected, cv::NORM_INF) == 0,
      "explicit TIFF crop must preserve every mask pixel and normalize the actual mapping canvas");
  const auto prior_positioned = read_binary_file(positioned_png);
  ok &= expect(
      write_positioned_tiff(positioned_mask, large_mismatch_seam, 20.0f, 0.0f),
      "outside-canvas TIFF fixture must exist");
  ok &= expect(
      !hm::stitching::HuginProject::NormalizeEnblendMask(positioned_mask, positioned_png, 48, 32).ok() &&
          prior_positioned == read_binary_file(positioned_png),
      "invalid TIFF placement must never replace the accepted seam PNG");

  // Nona's 9801/150-inch TIFF position reads back as 9800.9990234375
  // pixels. The runtime truncates the union while enblend rounds it, leaving
  // one extra mask column (15356 versus 15355 for caha-kings).
  cv::Mat rounding_mask(33, 49, CV_8UC1);
  for (int row = 0; row < rounding_mask.rows; ++row)
    for (int column = 0; column < rounding_mask.cols; ++column)
      rounding_mask.at<uint8_t>(row, column) = static_cast<uint8_t>((row * 7 + column * 3) % 256);
  for (const cv::Point origin : {cv::Point(0, 0), cv::Point(2, 3)}) {
    for (const cv::Size excess : {cv::Size(1, 0), cv::Size(0, 1), cv::Size(1, 1)}) {
      const cv::Mat input = rounding_mask(cv::Rect(0, 0, 48 - origin.x + excess.width, 32 - origin.y + excess.height));
      ok &= expect(
          write_positioned_tiff(positioned_mask, input, origin.x, origin.y),
          "one-pixel enblend rounding fixture must exist");
      const auto normalized =
          hm::stitching::HuginProject::NormalizeEnblendMask(positioned_mask, positioned_png, 48, 32);
      cv::Mat expected;
      cv::copyMakeBorder(
          input(cv::Rect(0, 0, 48 - origin.x, 32 - origin.y)),
          expected,
          origin.y,
          0,
          origin.x,
          0,
          cv::BORDER_REPLICATE);
      const cv::Mat actual = cv::imread(positioned_png.string(), cv::IMREAD_GRAYSCALE);
      ok &= expect(
          normalized.ok() && actual.size() == expected.size() && cv::norm(actual, expected, cv::NORM_INF) == 0,
          "one-pixel right/bottom excess must clip to the runtime canvas without shifting or scaling seam pixels");
    }
  }
  const auto accepted_rounding_seam = read_binary_file(positioned_png);
  for (const cv::Point2f origin : {cv::Point2f(1, 0), cv::Point2f(0, 1), cv::Point2f(48, 0), cv::Point2f(0.5f, 0)}) {
    ok &= expect(
        write_positioned_tiff(positioned_mask, rounding_mask, origin.x, origin.y),
        "invalid enblend rounding fixture must exist");
    ok &= expect(
        !hm::stitching::HuginProject::NormalizeEnblendMask(positioned_mask, positioned_png, 48, 32).ok() &&
            read_binary_file(positioned_png) == accepted_rounding_seam,
        "larger excess, outside-canvas and fractional offsets must fail without replacing the seam");
  }

  ok &= expect(
      cv::imwrite((fixtures / "panorama.tif").string(), cv::Mat(32, 42, CV_8UC3, cv::Scalar(1, 2, 3))),
      "fake panorama must exist");
  ok &= expect(
      write_tool(
          pto_gen,
          "printf '%s\\n' \"$*\" > '" + pto_gen_args.string() +
              "'\n"
              "printf '%s\\n' '# hugin project file' 'p f2 w100 h50 v180 n\"TIFF_m c:LZW r:CROP\"' '# control points' "
              "'#hugin_optimizeReferenceImage 0' 'i w64 h48 f0 v108 r0 p0 y10 n\"left.png\"' "
              "'i w64 h48 f0 v=0 r0 p0 y30 n\"right.png\"' > hm_project.pto\n"),
      "fake pto_gen must be created");
  ok &= expect(
      write_tool(
          autooptimiser,
          "args=\"$*\"; align=0; level=0; select=0; quiet=0; output=; input=\n"
          "while [ \"$#\" -gt 0 ]; do case \"$1\" in -a) align=1 ;; -l) level=1 ;; -s) select=1 ;; "
          "-q) quiet=1 ;; -x|-n) exit 91 ;; -o) shift; output=$1 ;; *) input=$1 ;; "
          "esac; shift; done\n"
          "test \"$align:$level:$select:$quiet:$output:$input\" = "
          "'1:1:1:1:autooptimiser_out.pto:hm_project.pto'\n"
          "awk '/^p / { sub(/w[0-9]+/, \"w100\"); sub(/h[0-9]+/, \"h50\") } { print }' "
          "\"$input\" > \"$output\"\n"
          "printf '%s\\n' \"$args\" >> '" +
              autooptimiser_args.string() +
              "'\n"
              "printf '%s\\n' 'Average (rms) distance between Controlpoints' 'after 1 iteration(s): 1.25 units'\n"),
      "fake autooptimiser must be created");
  ok &= expect(
      write_tool(
          pano_modify,
          "args=\"$*\"; projection=; parameters=; fov=; canvas=; crop=0; output=; input=\n"
          "while [ \"$#\" -gt 0 ]; do case \"$1\" in --projection=*) projection=${1#*=} ;; "
          "--projection-parameter=*) parameters=${1#*=} ;; --canvas=*) canvas=${1#--canvas=} ;; "
          "--fov=*) fov=${1#*=} ;; --crop=AUTO) crop=1 ;; --crop=0,100,0,100%) crop=0 ;; "
          "--crop=10,90,20,80%) crop=2 ;; --crop=*) exit 93 ;; --rotate=*) ;; --output=*) output=${1#*=} ;; "
          "-o) shift; output=$1 ;; *) input=$1 ;; esac; shift; done\n"
          "test \"$input\" = autooptimiser_out.pto\n"
          "if test -n \"${HM_TEST_DROP_CROP:-}\"; then crop=0; fi\n"
          "if test -n \"${HM_TEST_PANO_FOV_CLAMP:-}\" && test \"$fov\" != AUTO; then "
          "fov=$HM_TEST_PANO_FOV_CLAMP; fi\n"
          "if test \"$projection\" = 19; then\n"
          "  test -n \"$fov\"\n"
          "  if test -n \"${HM_TEST_PANINI_PARAMETERS:-}\"; then parameters=$HM_TEST_PANINI_PARAMETERS; fi\n"
          "  test -n \"$parameters\"\n"
          "  if test \"$canvas\" = AUTO; then width=200; height=100; elif test -z \"$canvas\"; then "
          "width=62; height=31; else "
          "case \"$canvas\" in *%) ;; *) exit 92 ;; esac; width=62; height=31; fi\n"
          "  awk -v parameters=\"$parameters\" -v fov=\"$fov\" -v width=$width -v height=$height -v crop=$crop '/^p / { "
          "sub(/f[0-9]+/, \"f19\"); sub(/w[0-9]+/, \"w\" width); sub(/h[0-9]+/, \"h\" height); "
          "if (fov != \"AUTO\") sub(/v[-+0-9.eE]+/, \"v\" fov); "
          "if (crop == 1) $0 = $0 \" S0,\" width \",0,\" height; "
          "if (crop == 2) $0 = $0 \" S20,180,20,80\"; $0 = $0 \" P\\\"\" parameters \"\\\"\" } { print }' "
          "\"$input\" > \"$output\"\n"
          "elif test -n \"$projection\"; then\n"
          "  test -n \"$fov\"\n"
          "  if test \"$canvas\" = AUTO; then width=100000; height=50000; elif test -z \"$canvas\"; then "
          "width=62; height=31; else "
          "case \"$canvas\" in *x*) width=${canvas%x*}; height=${canvas#*x} ;; *) exit 92 ;; esac; fi\n"
          "  awk -v projection=\"$projection\" -v fov=\"$fov\" -v width=$width -v height=$height -v crop=$crop '/^p / { "
          "sub(/f[0-9]+/, \"f\" projection); sub(/w[0-9]+/, \"w\" width); sub(/h[0-9]+/, \"h\" height); "
          "if (fov != \"AUTO\") sub(/v[-+0-9.eE]+/, \"v\" fov); "
          "if (crop) $0 = $0 \" S0,\" width \",0,\" height } { print }' \"$input\" > \"$output\"\n"
          "else\n"
          "  test \"$output\" = .autooptimiser_out.resize.pto\n"
          "  width=${canvas%x*}; height=${canvas#*x}\n"
          "  if test -n \"${HM_TEST_PANO_ROUND_WIDTH:-}\"; then width=$((width + 1)); fi\n"
          "  awk -v width=\"$width\" -v height=\"$height\" "
          "'/^p / { sub(/w[0-9]+/, \"w\" width); sub(/h[0-9]+/, \"h\" height) } { print }' "
          "\"$input\" > \"$output\"\n"
          "fi\n"
          "printf '%s\\n' \"$args\" >> '" +
              pano_modify_args.string() + "'\n"),
      "fake pano_modify must be created");
  ok &= expect(
      write_tool(
          nona,
          "printf '%s\\n' \"run wait=${OMP_WAIT_POLICY:-none}\" >> '" + nona_invocations.string() +
              "'\n"
              "fixtures='" +
              fixtures.string() +
              "'\n"
              "if grep -q '^p .* w64 ' autooptimiser_out.pto; then fixtures='" +
              rounding_overflow_fixtures.string() + "'; fi\n" + kNonaFilesLoop +
              "cp \"$fixtures/$file\" \"$file\"; done\n"),
      "fake nona must be created");
  ok &= expect(
      write_tool(
          enblend,
          "printf '%s\\n' \"run wait=${OMP_WAIT_POLICY:-none}\" >> '" + enblend_invocations.string() +
              "'\n"
              "cp '" +
              fixtures.string() +
              "/seam_file.tif' seam_file.tif\n"
              "cp '" +
              fixtures.string() + "/panorama.tif' panorama.tif\n"),
      "fake enblend must be created");
  ::setenv("HM_PTO_GEN", pto_gen.c_str(), 1);
  ::setenv("HM_AUTOOPTIMISER", autooptimiser.c_str(), 1);
  ::setenv("HM_PANO_MODIFY", pano_modify.c_str(), 1);
  ::setenv("HM_NONA", nona.c_str(), 1);
  ::setenv("HM_ENBLEND", enblend.c_str(), 1);
  matches.clear();
  for (int i = 0; i < 16; ++i) {
    matches.push_back({{i + 0.25f, i + 1.5f}, {i + 2.75f, i + 3.125f}, 0.9f});
  }
  hm::stitching::HuginProject::Options options;
  options.calibration_frame_diagnostics = "representative=0;pooled=1;accepted=16";
  options.max_canvas_dimension = 64;
  options.mapping_backend = hm::stitching::MappingBackend::kNona;
  options.run_autooptimizer = true;
  options.projection_framing = {true, 180.0, true, false};
  options.projection_framing.rotation_degrees = {0, -35, 3};
  fs::create_directories(root / "private-inputs");
  ok &= expect(
      cv::imwrite((root / "private-inputs" / "left.png").string(), cv::Mat(48, 64, CV_8UC3, cv::Scalar(11, 12, 13))),
      "private left calibration input must exist");
  ok &= expect(
      cv::imwrite((root / "private-inputs" / "right.png").string(), cv::Mat(48, 64, CV_8UC3, cv::Scalar(21, 22, 23))),
      "private right calibration input must exist");
  std::vector<std::string> failure_progress;
  options.progress = [&failure_progress](const std::string& stage, const std::string& status, const std::string&) {
    failure_progress.push_back(stage + ":" + status);
  };
  ::setenv("HM_PTO_GEN", (root / "missing-pto-gen").c_str(), 1);
  const auto missing_optimizer_setup = hm::stitching::HuginProject::Configure(
      root / "game", root / "private-inputs" / "left.png", root / "private-inputs" / "right.png", matches, options);
  ok &= expect(!missing_optimizer_setup.ok(), "missing Hugin setup tool must fail calibration");
  ok &= expect(
      !failure_progress.empty() && failure_progress.front() == "optimizer:started",
      "optimizer stage must become active before Hugin setup can fail");
  ::setenv("HM_PTO_GEN", pto_gen.c_str(), 1);
  options.progress = {};
  const fs::path slow_autooptimiser = root / "slow-autooptimiser";
  const fs::path slow_optimizer_started = root / "slow-autooptimiser.started";
  ok &= expect(
      write_tool(
          slow_autooptimiser,
          "printf started > '" + slow_optimizer_started.string() +
              "'\n"
              "sleep 30\n"),
      "slow fake autooptimiser must be created");
  ::setenv("HM_AUTOOPTIMISER", slow_autooptimiser.c_str(), 1);
  std::atomic<bool> cancel_optimizer{false};
  options.is_cancelled = [&] { return cancel_optimizer.load(); };
  std::thread optimizer_interrupt([&] {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!fs::exists(slow_optimizer_started) && std::chrono::steady_clock::now() < deadline)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    cancel_optimizer = true;
  });
  const auto cancellation_started = std::chrono::steady_clock::now();
  const auto cancelled_optimizer = hm::stitching::HuginProject::Configure(
      root / "game", root / "private-inputs" / "left.png", root / "private-inputs" / "right.png", matches, options);
  const auto cancellation_elapsed = std::chrono::steady_clock::now() - cancellation_started;
  optimizer_interrupt.join();
  options.is_cancelled = {};
  ::setenv("HM_AUTOOPTIMISER", autooptimiser.c_str(), 1);
  ok &= expect(
      absl::IsCancelled(cancelled_optimizer) && cancellation_elapsed < std::chrono::seconds(5),
      "optimizer cancellation must terminate the Hugin process group before pipeline shutdown times out");
  const fs::path inaccurate_autooptimiser = root / "inaccurate-autooptimiser";
  ok &= expect(
      write_tool(inaccurate_autooptimiser, "printf '%s\\n' 'after 14 iteration(s): 100.549635 units'\n"),
      "inaccurate optimizer fixture must exist");
  ::setenv("HM_AUTOOPTIMISER", inaccurate_autooptimiser.c_str(), 1);
  for (bool manual : {false, true}) {
    for (bool epipolar : {false, true}) {
      for (bool homography : {false, true}) {
        auto rejected_options = options;
        rejected_options.control_point_filtering = {epipolar, homography};
        if (manual)
          rejected_options.manual_control_point_fingerprint = std::string(64, 'a');
        bool alignment_complete = false;
        rejected_options.alignment_complete = [&] { alignment_complete = true; };
        const auto rejected = hm::stitching::HuginProject::Configure(
            root / "game",
            root / "private-inputs" / "left.png",
            root / "private-inputs" / "right.png",
            matches,
            rejected_options);
        const std::string message(rejected.message());
        ok &= expect(
            absl::IsFailedPrecondition(rejected) && !alignment_complete &&
                message.find("RMS is too large: 100.549635 pixels") != std::string::npos,
            "inaccurate alignment must retain its failure and must not accept geometry");
        ok &= expect(
            (message.find("Epipolar RANSAC") != std::string::npos) == (!manual && !epipolar) &&
                (message.find("Homography consistency check") != std::string::npos) == (!manual && !homography) &&
                (message.find("under Advanced geometric filtering") != std::string::npos) ==
                    (!manual && (!epipolar || !homography)),
            "alignment failure must suggest only disabled automatic filters, never manual-match filtering");
      }
    }
  }
  ::setenv("HM_AUTOOPTIMISER", autooptimiser.c_str(), 1);
  options.camera_configuration = "gopro-mission-1";
  options.horizontal_fov = 127.2;
  options.vertical_fov = 95.0;
  options.projection = hm::stitching::StitchProjection::kGeneralPanini;
  const std::vector<hm::stitching::FeatureMatch> nine_matches(matches.begin(), matches.begin() + 9);
  const auto too_few = hm::stitching::HuginProject::Configure(
      root / "nine-point-game",
      root / "private-inputs" / "left.png",
      root / "private-inputs" / "right.png",
      nine_matches,
      options);
  ok &= expect(
      absl::IsFailedPrecondition(too_few) && !fs::exists(root / "nine-point-game"),
      "nine control points must fail general calibration before creating artifacts");
  const std::vector<hm::stitching::FeatureMatch> ten_matches(matches.begin(), matches.begin() + 10);
  const auto configured = hm::stitching::HuginProject::Configure(
      root / "game", root / "private-inputs" / "left.png", root / "private-inputs" / "right.png", ten_matches, options);
  if (!configured.ok())
    std::cerr << configured << '\n';
  ok &= expect(configured.ok(), "fake Hugin toolchain must complete orchestration with ten control points");
  if (configured.ok()) {
    auto lock = hm::stitching::HuginProject::RecoverAndLock(root / "game");
    if (!lock.ok())
      return 1;
    auto provenance = hm::stitching::HuginProject::ReadCanvasProvenance(root / "game", **lock);
    ok &= expect(
        provenance.ok() && provenance->has_value() && (**provenance).projection_framing == options.projection_framing,
        "published projection view provenance must round-trip the camera-space rotation");
  }
  if (configured.ok()) {
    std::ifstream pto_gen_invocation(pto_gen_args);
    const std::string pto_gen_arguments(
        (std::istreambuf_iterator<char>(pto_gen_invocation)), std::istreambuf_iterator<char>());
    ok &= expect(
        pto_gen_arguments == "-p 0 -o hm_project.pto -f 127.2 left.png right.png\n",
        "Hugin input images must use the selected camera's horizontal FOV and rectilinear projection");
    std::ifstream optimized(saved_state(root / "game") / "autooptimiser_out.pto");
    const std::string contents((std::istreambuf_iterator<char>(optimized)), std::istreambuf_iterator<char>());
    const auto scaled = hm::stitching::HuginProject::ParseCanvasSize(contents);
    ok &= expect(
        scaled.ok() && scaled->first == 63 && scaled->second == 32,
        "explicit max canvas dimension must resize General Panini AUTO geometry after projection conversion");
    ok &= expect(
        contents.find("p f19 ") != std::string::npos && contents.find("P\"100 0 0\"") != std::string::npos,
        "single-pass calibration must publish the selected General Panini projection");
    std::ifstream optimizer_invocations(autooptimiser_args);
    const std::string optimizer_args(
        (std::istreambuf_iterator<char>(optimizer_invocations)), std::istreambuf_iterator<char>());
    ok &= expect(
        optimizer_args.find("-a -l -s -q -o autooptimiser_out.pto hm_project.pto") != std::string::npos,
        "Hugin orchestration must request automatic alignment and projection selection");
    ok &= expect(
        std::count(optimizer_args.begin(), optimizer_args.end(), '\n') == 1 &&
            optimizer_args.find("-x") == std::string::npos && optimizer_args.find("-n") == std::string::npos,
        "Hugin orchestration must optimize once without requesting unsupported output scaling");
    const std::string pano_modify_invocations = read_text_file(pano_modify_args);
    ok &= expect(
        pano_modify_invocations.find("--projection=19 --projection-parameter=100 0 0") != std::string::npos &&
            pano_modify_invocations.find("--fov=AUTO --canvas=AUTO --crop=0,100,0,100%") != std::string::npos &&
            pano_modify_invocations.find("--canvas=63x32 -o .autooptimiser_out.resize.pto autooptimiser_out.pto") !=
                std::string::npos,
        "General Panini conversion must preserve automatic geometry until the explicit max-dimension cap runs");
    const std::string nona_runs = read_text_file(nona_invocations);
    ok &= expect(
        std::count(nona_runs.begin(), nona_runs.end(), '\n') == 2,
        "Nona must render the selected projection exactly once, with one process a camera");
    const std::string enblend_runs = read_text_file(enblend_invocations);
    ok &= expect(
        std::count(enblend_runs.begin(), enblend_runs.end(), '\n') == 1,
        "enblend must stitch the selected projection exactly once");
    // enblend's OpenMP threads spin while they wait unless told otherwise; nona's do not.
    ok &= expect(
        enblend_runs == "run wait=passive\n" && nona_runs == "run wait=none\nrun wait=none\n",
        "enblend, and only enblend, must be run with a passive OpenMP wait policy");
    const cv::Mat published_seam =
        cv::imread((saved_state(root / "game") / "seam_file.png").string(), cv::IMREAD_GRAYSCALE);
    cv::Mat expected_seam;
    cv::copyMakeBorder(seam, expected_seam, 1, 1, 1, 1, cv::BORDER_REPLICATE);
    ok &= expect(
        published_seam.size() == cv::Size(42, 32) && cv::norm(published_seam, expected_seam, cv::NORM_INF) == 0,
        "Hugin validation must place an oFFs-cropped enblend mask onto hm-cupano's full mapping canvas");
    const cv::Mat published_left = cv::imread((saved_state(root / "game") / "left.png").string(), cv::IMREAD_COLOR);
    const cv::Mat published_right = cv::imread((saved_state(root / "game") / "right.png").string(), cv::IMREAD_COLOR);
    ok &= expect(
        !published_left.empty() && published_left.at<cv::Vec3b>(0, 0) == cv::Vec3b(11, 12, 13),
        "Hugin publication must atomically install its private left input");
    ok &= expect(
        !published_right.empty() && published_right.at<cv::Vec3b>(0, 0) == cv::Vec3b(21, 22, 23),
        "Hugin publication must atomically install its private right input");
  }

  ok &= test_native_renderer(root, ten_matches, options, nona_invocations, enblend_invocations);

  // Explicit camera prescriptions must initialize relative poses before the
  // full fit, without handing lens-variable selection back to Hugin -a.
  const fs::path pairwise_optimizer = root / "pairwise-autooptimiser";
  const fs::path pairwise_input = root / "pairwise-input.pto";
  ok &= expect(
      write_tool(
          pairwise_optimizer,
          "test \"$*\" = '-p -l -s -q -o autooptimiser_out.pto hm_project.pto'\n"
          "cp hm_project.pto '" +
              pairwise_input.string() +
              "'\n"
              "cp hm_project.pto autooptimiser_out.pto\n"
              "printf '%s\\n' 'after 3 iteration(s): 1.25 units'\n"),
      "pairwise optimizer fixture must exist");
  ::setenv("HM_AUTOOPTIMISER", pairwise_optimizer.c_str(), 1);
  for (const auto& policies : {std::array<std::string, 2>{"auto", "auto"}, {"fixed", "refine"}, {"refine", "fixed"}}) {
    auto explicit_options = options;
    std::array<hm::stitching::StitchCameraOptics, 2> cameras{{{108, 90, {}}, {97, 75, {}}}};
    std::string variables = "v r0 p0 r1 p1 y1";
    for (size_t i = 0; i < cameras.size(); ++i) {
      cameras[i].input_lens.optimization = policies[i];
      if (policies[i] != "fixed") {
        const auto index = std::to_string(i);
        variables += " v" + index + " b" + index + " d" + index + " e" + index;
        if (policies[i] == "auto")
          variables += " a" + index + " c" + index;
      }
    }
    explicit_options.input_cameras = {{"left.png", cameras[0]}, {"right.png", cameras[1]}};
    explicit_options.ordered_input_cameras = cameras;
    const auto game = root / ("pairwise-" + policies[0] + "-" + policies[1]);
    fs::create_directory(game);
    const auto aligned = hm::stitching::HuginProject::Configure(
        game,
        root / "private-inputs" / "left.png",
        root / "private-inputs" / "right.png",
        matches,
        explicit_options);
    if (!aligned.ok())
      std::cerr << aligned << '\n';
    const auto input = read_text_file(pairwise_input);
    ok &= expect(
        aligned.ok() && input.find(variables + "\nv\n") != std::string::npos &&
            input.find("v=0") == std::string::npos && input.find("a=0") == std::string::npos &&
            input.find("v97 ") != std::string::npos,
        "pairwise alignment must retain distinct source optics and each Fixed/Refine/Auto variable selection");
  }
  {
    // A broad overlap contaminated by one gross mismatch, as in an 8K
    // MegaView recording whose factory coefficients predate dewarping.
    std::vector<hm::stitching::FeatureMatch> points;
    for (float x : {36, 43, 50, 57})
      for (float y : {6, 18, 30, 42})
        points.push_back({{x, y}, {x - 32, y}, 1});
    points.push_back({{37, 10}, {59, 40}, 1});
    auto automatic = options;
    std::array<hm::stitching::StitchCameraOptics, 2> cameras{{{108, 90, {}}, {108, 90, {}}}};
    for (auto& camera : cameras) {
      camera.auto_fov = camera.auto_lens = true;
      camera.configuration = "auto";
    }
    const auto try_fit = [&](const std::string& name) {
      const auto game = root / name;
      fs::create_directory(game);
      automatic.input_cameras = {{"left.png", cameras[0]}, {"right.png", cameras[1]}};
      automatic.ordered_input_cameras = cameras;
      return hm::stitching::HuginProject::Configure(
          game, root / "private-inputs" / "left.png", root / "private-inputs" / "right.png", points, automatic);
    };
    const auto optimizer = root / "pinhole-autooptimiser";
    ok &= expect(
        write_tool(
            optimizer,
            "test \"$*\" = '-p -l -s -q -o autooptimiser_out.pto hm_project.pto'\n"
            "if grep -qx 'v r0 p0 r1 p1 y1 v0 v1' hm_project.pto; then\n"
            "  test ! -e autooptimiser_out.pto\n"
            "  test $(grep -c '^c ' hm_project.pto) = 16\n"
            "  cp hm_project.pto autooptimiser_out.pto\n"
            "else\n"
            "  test $(grep -c '^c ' hm_project.pto) = 17\n"
            "  sed 's/ d0 / d-111478 /' hm_project.pto > autooptimiser_out.pto\n"
            "fi\n"
            "printf '%s\\n' 'after 3 iteration(s): 1.25 units'\n"),
        "collapsed optimizer fixture must exist");
    ::setenv("HM_AUTOOPTIMISER", optimizer.c_str(), 1);
    const auto recovered = try_fit("pinhole");
    if (!recovered.ok())
      std::cerr << recovered << '\n';
    ok &= expect(
        recovered.ok() &&
            read_text_file(saved_state(root / "pinhole") / "hm_project.pto").find("v r0 p0 r1 p1 y1 v0 v1\nv\n") !=
                std::string::npos,
        "a collapsed automatic lens can recover both focal lengths without publishing its bad project");
    const auto refused = [&](const std::string& name) {
      const auto failure = try_fit(name);
      return absl::IsFailedPrecondition(failure) && failure.message().find("lens center") != std::string::npos;
    };
    cameras[0].auto_lens = false;
    ok &= expect(refused("manual-lens"), "even a neutral manual lens must preclude the automatic retry");
    cameras[0].auto_lens = true;
    cameras[0].auto_fov = false;
    ok &= expect(refused("manual-fov"), "manual FOV must preclude the automatic retry");
    cameras[0].auto_fov = true;
    cameras[1].input_lens.optimization = "fixed";
    ok &= expect(refused("fixed-lens"), "a fixed lens must preclude the automatic retry");
    cameras[1].input_lens.optimization = "auto";
    automatic.manual_control_point_fingerprint = std::string(64, 'a');
    ok &= expect(refused("manual-points"), "never discard an edited point in a retry");
    automatic.manual_control_point_fingerprint.clear();
    ok &= expect(
        write_tool(
            optimizer,
            "sed 's/ d0 / d-111478 /' hm_project.pto > autooptimiser_out.pto\n"
            "printf '%s\\n' 'after 3 iteration(s): 1.25 units'\n") &&
            refused("collapsed-retry") && !fs::exists(saved_state(root / "collapsed-retry") / "autooptimiser_out.pto"),
        "a bad second solution must still fail validation before publication");
    ::setenv("HM_AUTOOPTIMISER", pairwise_optimizer.c_str(), 1);
  }
  for (const std::string policy : {"fixed", "refine"}) {
    auto explicit_options = options;
    explicit_options.input_lens.optimization = policy;
    const auto game = root / ("pairwise-shared-" + policy);
    fs::create_directory(game);
    const auto aligned = hm::stitching::HuginProject::Configure(
        game,
        root / "private-inputs" / "left.png",
        root / "private-inputs" / "right.png",
        matches,
        explicit_options);
    const auto variables = policy == "fixed" ? "v r0 p0 r1 p1 y1\nv\n" : "v r0 p0 r1 p1 y1 v0 b0 d0 e0\nv\n";
    ok &= expect(
        aligned.ok() && read_text_file(pairwise_input).find(variables) != std::string::npos,
        "shared explicit optics must retain their fitting policy through pairwise initialization");
  }
  ::setenv("HM_AUTOOPTIMISER", autooptimiser.c_str(), 1);

  ok &= test_owned_solve_publication(root, matches, options);

  const fs::path leveling_selection_game = root / "leveling-selection-game";
  fs::create_directories(leveling_selection_game);
  std::ofstream(pano_modify_args, std::ios::trunc).close();
  std::ofstream(nona_invocations, std::ios::trunc).close();
  std::ofstream(enblend_invocations, std::ios::trunc).close();
  hm::stitching::HuginProject::Options leveling_selection_options = options;
  const std::array<double, 3> selected_rotation{12.0, -30.0, 1.5};
  bool leveling_selection_called = false;
  bool leveling_selection_preceded_rendering = false;
  std::vector<std::string> leveling_progress;
  leveling_selection_options.progress = [&](const std::string& stage, const std::string& status, const std::string&) {
    leveling_progress.push_back(stage + ":" + status);
  };
  leveling_selection_options.select_leveling = [&](const fs::path& staging,
                                                   const hm::stitching::StitchProjectionFraming& initial_framing)
      -> absl::StatusOr<std::optional<std::array<double, 3>>> {
    leveling_selection_called = initial_framing.rotation_degrees == options.projection_framing.rotation_degrees &&
        fs::is_regular_file(staging / "autooptimiser_out.pto") &&
        fs::is_regular_file(staging / ".autooptimiser_out.aligned.pto");
    leveling_selection_preceded_rendering = !fs::exists(staging / "mapping_0000.tif") &&
        read_text_file(nona_invocations).empty() && read_text_file(enblend_invocations).empty();
    return std::optional<std::array<double, 3>>(selected_rotation);
  };
  bool crop_selection_called = false;
  leveling_selection_options.select_crop = [&](const fs::path& staging,
                                               const hm::stitching::StitchProjectionFraming& current)
      -> absl::StatusOr<hm::stitching::StitchProjectionFraming> {
    crop_selection_called = current.rotation_degrees == selected_rotation &&
        !read_text_file(staging / "autooptimiser_out.pto").empty() && read_text_file(nona_invocations).empty() &&
        read_text_file(enblend_invocations).empty();
    auto chosen = current;
    chosen.auto_crop = false;
    chosen.crop = {0.1, 0.9, 0.2, 0.8};
    return chosen;
  };
  const auto leveling_selected = hm::stitching::HuginProject::Configure(
      leveling_selection_game,
      root / "private-inputs" / "left.png",
      root / "private-inputs" / "right.png",
      matches,
      leveling_selection_options);
  if (!leveling_selected.ok())
    std::cerr << "crop calibration: " << leveling_selected << "\n";
  auto leveling_selection_lock = hm::stitching::HuginProject::RecoverAndLock(leveling_selection_game);
  std::optional<hm::stitching::HuginProject::CanvasProvenance> leveling_selection_provenance;
  if (leveling_selection_lock.ok()) {
    const auto read =
        hm::stitching::HuginProject::ReadCanvasProvenance(leveling_selection_game, **leveling_selection_lock);
    if (read.ok())
      leveling_selection_provenance = *read;
    leveling_selection_lock->reset();
  }
  const std::string leveling_projection_runs = read_text_file(pano_modify_args);
  const std::string leveling_nona_runs = read_text_file(nona_invocations);
  const std::string leveling_enblend_runs = read_text_file(enblend_invocations);
  const auto leveling_started = std::find(leveling_progress.begin(), leveling_progress.end(), "leveling:started");
  const auto leveling_complete = std::find(leveling_progress.begin(), leveling_progress.end(), "leveling:complete");
  const auto canvas_started = std::find(leveling_progress.begin(), leveling_progress.end(), "canvas:started");
  ok &= expect(
      leveling_selected.ok() && leveling_selection_called && crop_selection_called &&
          leveling_selection_preceded_rendering && leveling_selection_provenance.has_value() &&
          leveling_selection_provenance->projection_framing.has_value() &&
          leveling_selection_provenance->projection_framing->rotation_degrees == selected_rotation &&
          !leveling_selection_provenance->projection_framing->auto_crop &&
          leveling_selection_provenance->projection_framing->crop == std::array<double, 4>{0.1, 0.9, 0.2, 0.8} &&
          leveling_projection_runs.find("--rotate=0,-35,3") != std::string::npos &&
          leveling_projection_runs.find("--rotate=12,-30,1.5") != std::string::npos &&
          std::count(leveling_nona_runs.begin(), leveling_nona_runs.end(), '\n') == 2 &&
          std::count(leveling_enblend_runs.begin(), leveling_enblend_runs.end(), '\n') == 1 &&
          leveling_started < leveling_complete && leveling_complete < canvas_started &&
          canvas_started != leveling_progress.end(),
      "interactive leveling must run after alignment but before one final Nona/Enblend pass and publish its rotation");

  const fs::path leveling_skip_game = root / "leveling-skip-game";
  fs::create_directories(leveling_skip_game);
  hm::stitching::HuginProject::Options leveling_skip_options = options;
  bool leveling_skip_called = false;
  leveling_skip_options.select_leveling = [&](const fs::path&, const hm::stitching::StitchProjectionFraming&) {
    leveling_skip_called = true;
    return absl::StatusOr<std::optional<std::array<double, 3>>>(std::optional<std::array<double, 3>>{});
  };
  const auto leveling_skipped = hm::stitching::HuginProject::Configure(
      leveling_skip_game,
      root / "private-inputs" / "left.png",
      root / "private-inputs" / "right.png",
      matches,
      leveling_skip_options);
  auto leveling_skip_lock = hm::stitching::HuginProject::RecoverAndLock(leveling_skip_game);
  std::optional<hm::stitching::HuginProject::CanvasProvenance> leveling_skip_provenance;
  if (leveling_skip_lock.ok()) {
    const auto read = hm::stitching::HuginProject::ReadCanvasProvenance(leveling_skip_game, **leveling_skip_lock);
    if (read.ok())
      leveling_skip_provenance = *read;
    leveling_skip_lock->reset();
  }
  ok &= expect(
      leveling_skipped.ok() && leveling_skip_called && leveling_skip_provenance.has_value() &&
          leveling_skip_provenance->projection_framing == options.projection_framing,
      "skipping interactive leveling must preserve the configured projection framing");

  for (const char* artifact : {
           "hm_project.pto",
           "autooptimiser_out.pto",
           "mapping_0000.tif",
           "mapping_0000_x.tif",
           "mapping_0000_y.tif",
           "mapping_0001.tif",
           "mapping_0001_x.tif",
           "mapping_0001_y.tif",
           "seam_file.png",
           "panorama.tif",
           "left.png",
           "right.png",
           "stitching_canvas_provenance",
       }) {
    ok &= expect(
        fs::is_regular_file(saved_state(root / "game") / artifact), "configured Hugin artifact must be published");
  }
  auto provenance_lock = hm::stitching::HuginProject::RecoverAndLock(root / "game");
  ok &= expect(provenance_lock.ok(), "published Hugin provenance must be readable under the artifact lock");
  if (provenance_lock.ok()) {
    const auto provenance = hm::stitching::HuginProject::ReadCanvasProvenance(root / "game", **provenance_lock);
    ok &= expect(
        provenance.ok() && provenance->has_value() && (*provenance)->max_output_width == 0 &&
            (*provenance)->max_canvas_dimension == 64 && (*provenance)->source_canvas_width == 200 &&
            (*provenance)->source_canvas_height == 102 && (*provenance)->canvas_width == 42 &&
            (*provenance)->canvas_height == 32 && !(*provenance)->max_output_width_applied &&
            (*provenance)->max_canvas_dimension_applied &&
            (*provenance)->mapping_backend == hm::stitching::MappingBackend::kNona &&
            (*provenance)->projection == hm::stitching::StitchProjection::kGeneralPanini &&
            (*provenance)->projection_parameters == std::vector<double>({100.0, 0.0, 0.0}) &&
            (*provenance)->projection_framing == options.projection_framing &&
            (*provenance)->camera == hm::stitching::StitchCameraSelection{"gopro-mission-1", 127.2, 95.0} &&
            (*provenance)->control_point_matcher == hm::stitching::ControlPointMatcher::kSuperPointLightGlue &&
            (*provenance)->control_point_resolution == hm::stitching::ControlPointResolution::kNative &&
            (*provenance)->calibration_frame_selection_fingerprint.empty() &&
            (*provenance)->calibration_frame_diagnostics == options.calibration_frame_diagnostics &&
            (*provenance)->akaze_calibration_fingerprint == "not-applicable",
        "published Hugin provenance must record canvas, camera/FOV, matcher, calibration, algorithm, parameters, and "
        "framing");
    provenance_lock->reset();
  }
  ok &= test_player_selection_provenance(root / "game", root / "player-provenance-formats");
  const fs::path changed_plan_game = root / "ordinary-worker-changed-plan";
  fs::create_directories(changed_plan_game);
  const auto selected_config =
      selected_frame_config(root / "private-inputs" / "left.png", root / "private-inputs" / "right.png");
  ok &= expect(selected_config.ok(), "changed selected-frame publication fixture must validate");
  if (selected_config.ok()) {
    std::ofstream(saved_state(changed_plan_game) / "config.yaml") << YAML::Dump(*selected_config);
    const auto rejected = hm::stitching::HuginProject::Configure(
        changed_plan_game,
        root / "private-inputs" / "left.png",
        root / "private-inputs" / "right.png",
        matches,
        options);
    ok &= expect(
        absl::IsAborted(rejected) && !fs::exists(saved_state(changed_plan_game) / "hm_project.pto"),
        "an ordinary worker must not publish geometry after a selected-frame plan was added");
  }

  const fs::path promoted_game = root / "promoted-game";
  fs::create_directories(promoted_game);
  std::ofstream(saved_state(promoted_game) / "config.yaml") << "{}\n";
  auto source_generation_lock = hm::stitching::HuginProject::RecoverAndLock(root / "game");
  absl::StatusOr<std::string> source_generation = absl::NotFoundError("source generation was not read");
  if (source_generation_lock.ok()) {
    source_generation = hm::stitching::stitch_artifact_generation_id_locked(root / "game");
    source_generation_lock->reset();
  }
  const auto promoted = hm::stitching::HuginProject::PromoteArtifacts(root / "game", promoted_game);
  auto promoted_generation_lock = hm::stitching::HuginProject::RecoverAndLock(promoted_game);
  absl::StatusOr<std::string> promoted_generation = absl::NotFoundError("promoted generation was not read");
  if (promoted_generation_lock.ok()) {
    promoted_generation = hm::stitching::stitch_artifact_generation_id_locked(promoted_game);
    promoted_generation_lock->reset();
  }
  ok &= expect(
      source_generation_lock.ok() && source_generation.ok() && promoted.ok() && promoted_generation_lock.ok() &&
          promoted_generation.ok() && *source_generation != *promoted_generation &&
          read_binary_file(saved_state(root / "game") / "seam_file.png") ==
              read_binary_file(saved_state(promoted_game) / "seam_file.png") &&
          read_binary_file(saved_state(root / "game") / "panorama.tif") ==
              read_binary_file(saved_state(promoted_game) / "panorama.tif"),
      "experiment promotion must republish validated maps and seam under a fresh generation without rerendering");

  ok &= test_publication_file_pins(root, root / "game");
  ok &= test_identity_reads_the_generation_once(root, root / "game");
  ok &= test_readonly_source_promotion(root);
  ok &= test_partial_publication_rollback(root, root / "game");
  ok &= test_reframe_publication(root);
  ok &= test_native_reframe(root);
  ok &= test_staged_render_validation(root);

  const std::string config_before_failed_selection = read_text_file(saved_state(promoted_game) / "config.yaml");
  const std::string generation_before_failed_selection = promoted_generation.ok() ? *promoted_generation : "";
  ::setenv("HM_TEST_STITCH_PROMOTION_FAIL_BEFORE_CONFIG", "1", 1);
  const auto failed_selection = hm::stitching::HuginProject::PromoteArtifactsAndConfig(
      root / "game", promoted_game, []() -> absl::StatusOr<std::string> {
        return "hstream_ui:\n  stitching_calibration:\n    invalidation_id: failed\n    status: complete\n";
      });
  ::unsetenv("HM_TEST_STITCH_PROMOTION_FAIL_BEFORE_CONFIG");
  auto failed_selection_lock = hm::stitching::HuginProject::RecoverAndLock(promoted_game);
  absl::StatusOr<std::string> generation_after_failed_selection = absl::NotFoundError("generation was not read");
  if (failed_selection_lock.ok()) {
    generation_after_failed_selection = hm::stitching::stitch_artifact_generation_id_locked(promoted_game);
    failed_selection_lock->reset();
  }
  ok &= expect(
      !failed_selection.ok() && failed_selection_lock.ok() && generation_after_failed_selection.ok() &&
          *generation_after_failed_selection == generation_before_failed_selection &&
          read_text_file(saved_state(promoted_game) / "config.yaml") == config_before_failed_selection,
      "failed experiment selection must preserve the previous complete artifact and config generation");

  std::ofstream(saved_state(promoted_game) / "rink_mask_0.png") << "previous mask\n";
  ::setenv("HM_TEST_RINK_INVALIDATION_INTERRUPT_AFTER_CONFIG_SYNC", "1", 1);
  const auto interrupted_rink_selection = hm::stitching::HuginProject::PromoteArtifactsAndConfig(
      root / "game", promoted_game, []() -> absl::StatusOr<std::string> {
        return "hstream_ui:\n  stitching_calibration:\n    invalidation_id: interrupted-rink\n    status: complete\n";
      });
  ::unsetenv("HM_TEST_RINK_INVALIDATION_INTERRUPT_AFTER_CONFIG_SYNC");
  auto interrupted_rink_lock = hm::stitching::HuginProject::RecoverAndLock(promoted_game);
  absl::StatusOr<std::string> generation_after_rink_recovery = absl::NotFoundError("generation was not read");
  if (interrupted_rink_lock.ok()) {
    generation_after_rink_recovery = hm::stitching::stitch_artifact_generation_id_locked(promoted_game);
    interrupted_rink_lock->reset();
  }
  ok &= expect(
      !interrupted_rink_selection.ok() && interrupted_rink_lock.ok() && generation_after_rink_recovery.ok() &&
          *generation_after_rink_recovery == generation_before_failed_selection &&
          read_text_file(saved_state(promoted_game) / "config.yaml") == config_before_failed_selection &&
          read_text_file(saved_state(promoted_game) / "rink_mask_0.png") == "previous mask\n",
      "stitch recovery must resolve an interrupted nested config/rink publication before choosing artifacts");

  const auto selected = hm::stitching::HuginProject::PromoteArtifactsAndConfig(
      root / "game", promoted_game, []() -> absl::StatusOr<std::string> {
        return "hstream_ui:\n  stitching_calibration:\n    invalidation_id: selected\n    status: complete\n";
      });
  auto selected_generation_lock = hm::stitching::HuginProject::RecoverAndLock(promoted_game);
  absl::StatusOr<std::string> selected_generation = absl::NotFoundError("selected generation was not read");
  if (selected_generation_lock.ok()) {
    selected_generation = hm::stitching::stitch_artifact_generation_id_locked(promoted_game);
    selected_generation_lock->reset();
  }
  ok &= expect(
      selected.ok() && selected_generation_lock.ok() && selected_generation.ok() &&
          *selected_generation != generation_before_failed_selection &&
          YAML::LoadFile((saved_state(promoted_game) / "config.yaml")
                             .string())["hstream_ui"]["stitching_calibration"]["invalidation_id"]
                  .as<std::string>() == "selected",
      "successful experiment selection must publish config and artifacts as one recoverable generation");

  const std::string generation_before_recovery = selected_generation.ok() ? *selected_generation : "";
  ::setenv("HM_TEST_STITCH_PROMOTION_INTERRUPT_AFTER_CONFIG", "1", 1);
  const auto interrupted_selection = hm::stitching::HuginProject::PromoteArtifactsAndConfig(
      root / "game", promoted_game, []() -> absl::StatusOr<std::string> {
        return "hstream_ui:\n  stitching_calibration:\n    invalidation_id: recovered\n    status: complete\n";
      });
  ::unsetenv("HM_TEST_STITCH_PROMOTION_INTERRUPT_AFTER_CONFIG");
  std::ofstream(saved_state(promoted_game) / "config.yaml", std::ios::app) << "unrelated: changed\n";
  auto recovered_selection_lock = hm::stitching::HuginProject::RecoverAndLock(promoted_game);
  absl::StatusOr<std::string> recovered_selection_generation = absl::NotFoundError("generation was not read");
  if (recovered_selection_lock.ok()) {
    recovered_selection_generation = hm::stitching::stitch_artifact_generation_id_locked(promoted_game);
    recovered_selection_lock->reset();
  }
  ok &= expect(
      !interrupted_selection.ok() && recovered_selection_lock.ok() && recovered_selection_generation.ok() &&
          *recovered_selection_generation != generation_before_recovery &&
          YAML::LoadFile((saved_state(promoted_game) / "config.yaml")
                             .string())["hstream_ui"]["stitching_calibration"]["invalidation_id"]
                  .as<std::string>() == "recovered" &&
          YAML::LoadFile((saved_state(promoted_game) / "config.yaml").string())["unrelated"].as<std::string>() ==
              "changed",
      "recovery must retain promoted artifacts when the selected config identity survives an unrelated save");

  options.camera_configuration = "gopro-hero-11";
  options.horizontal_fov = 108.0;
  options.vertical_fov = 90.0;

  const fs::path custom_panini = root / "custom-panini";
  fs::create_directories(custom_panini);
  std::error_code custom_copy_error;
  fs::copy_file(
      saved_state(root / "game") / "hm_project.pto",
      custom_panini / "autooptimiser_out.pto",
      fs::copy_options::overwrite_existing,
      custom_copy_error);
  ok &= expect(!custom_copy_error, "custom Panini fixture PTO must be copied");
  const auto custom_parameters = hm::stitching::HuginProject::ApplyProjection(
      custom_panini, hm::stitching::StitchProjection::kGeneralPanini, {120.0, 25.0, -40.0});
  ok &= expect(custom_parameters.ok(), "custom General Panini parameters must be accepted");
  const std::string custom_panini_pto = read_text_file(custom_panini / "autooptimiser_out.pto");
  ok &= expect(
      custom_panini_pto.find("P\"120 25 -40\"") != std::string::npos,
      "pano_modify must receive and preserve the selected General Panini values");
  const auto unsupported_parameter_precision = hm::stitching::HuginProject::ApplyProjection(
      custom_panini, hm::stitching::StitchProjection::kGeneralPanini, {100.123456789, 0.0, 0.0});
  ok &= expect(
      absl::IsInvalidArgument(unsupported_parameter_precision) &&
          unsupported_parameter_precision.message().find("increments of 0.01") != std::string::npos,
      "projection conversion must reject precision that pano_modify cannot preserve before invoking Hugin");

  const fs::path rink_view = root / "rink-view";
  fs::create_directories(rink_view);
  const std::string rink_input = read_text_file(saved_state(root / "game") / "hm_project.pto");
  std::ofstream(rink_view / "autooptimiser_out.pto") << rink_input;
  hm::stitching::StitchProjectionFraming rink_framing;
  rink_framing.horizontal_fov = 160;
  rink_framing.rotation_degrees = {0, -35, 3};
  rink_framing.crop = {0.1, 0.9, 0.2, 0.8};
  const auto rink_status = hm::stitching::HuginProject::ApplyProjection(
      rink_view, hm::stitching::StitchProjection::kGeneralPanini, {100, 0, 0}, rink_framing);
  ok &= expect(
      rink_status.ok() && read_text_file(pano_modify_args).find("--rotate=0,-35,3 --fov=160") != std::string::npos &&
          read_text_file(rink_view / "autooptimiser_out.pto").find("S20,180,20,80") != std::string::npos,
      "rink leveling must rotate the camera rays before generating a correctly cropped projection");
  std::ofstream(rink_view / "autooptimiser_out.pto") << rink_input;
  ::setenv("HM_TEST_DROP_CROP", "1", 1);
  const auto dropped_crop = hm::stitching::HuginProject::ApplyProjection(
      rink_view, hm::stitching::StitchProjection::kGeneralPanini, {100, 0, 0}, rink_framing);
  ::unsetenv("HM_TEST_DROP_CROP");
  ok &= expect(
      !dropped_crop.ok() && read_text_file(rink_view / "autooptimiser_out.pto") == rink_input,
      "a tool that ignores the requested rink crop must fail without replacing the calibrated project");

  std::ofstream(pano_modify_args, std::ios::trunc).close();
  for (unsigned mask = 0; mask < 8; ++mask) {
    const fs::path framing_dir = root / ("framing-" + std::to_string(mask));
    fs::create_directories(framing_dir);
    std::error_code framing_copy_error;
    fs::copy_file(
        saved_state(root / "game") / "hm_project.pto",
        framing_dir / "autooptimiser_out.pto",
        fs::copy_options::overwrite_existing,
        framing_copy_error);
    const hm::stitching::StitchProjectionFraming framing{(mask & 1U) != 0, 185.0, (mask & 2U) != 0, (mask & 4U) != 0};
    const auto framed = framing_copy_error
        ? absl::Status(absl::StatusCode::kInternal, framing_copy_error.message())
        : hm::stitching::HuginProject::ApplyProjection(
              framing_dir, hm::stitching::StitchProjection::kGeneralPanini, {100.0, 0.0, 0.0}, framing);
    const std::string expected_arguments = std::string("--projection=19 --projection-parameter=100 0 0 --fov=") +
        (framing.auto_fov ? "AUTO" : "185") + (framing.auto_canvas ? " --canvas=AUTO" : "") + " --crop=0,100,0,100%" +
        " --output=.autooptimiser_out.projection.pto";
    const std::string framed_project = read_text_file(framing_dir / "autooptimiser_out.pto");
    ok &= expect(
        framed.ok() && read_text_file(pano_modify_args).find(expected_arguments) != std::string::npos &&
            framed_project.find(" S") == std::string::npos,
        "Projection starts with a full canvas before the separate content crop step");
  }

  const fs::path rounded_fixed_fov = root / "rounded-fixed-fov";
  fs::create_directories(rounded_fixed_fov);
  std::error_code rounded_fixed_fov_copy_error;
  fs::copy_file(
      saved_state(root / "game") / "hm_project.pto",
      rounded_fixed_fov / "autooptimiser_out.pto",
      fs::copy_options::overwrite_existing,
      rounded_fixed_fov_copy_error);
  ::setenv("HM_TEST_PANO_FOV_CLAMP", "185.123", 1);
  const auto rounded_fixed_fov_status = hm::stitching::HuginProject::ApplyProjection(
      rounded_fixed_fov,
      hm::stitching::StitchProjection::kGeneralPanini,
      {100.0, 0.0, 0.0},
      hm::stitching::StitchProjectionFraming{false, 185.123456789, true, false});
  ::unsetenv("HM_TEST_PANO_FOV_CLAMP");
  ok &= expect(
      !rounded_fixed_fov_copy_error && rounded_fixed_fov_status.ok(),
      "fixed FOV validation must accept pano_modify's three-decimal PTO serialization");

  const fs::path unsupported_rectilinear = root / "unsupported-rectilinear-fov";
  fs::create_directories(unsupported_rectilinear);
  std::error_code rectilinear_copy_error;
  fs::copy_file(
      saved_state(root / "game") / "hm_project.pto",
      unsupported_rectilinear / "autooptimiser_out.pto",
      fs::copy_options::overwrite_existing,
      rectilinear_copy_error);
  ::setenv("HM_TEST_PANO_FOV_CLAMP", "179", 1);
  const auto unsupported_fov = hm::stitching::HuginProject::ApplyProjection(
      unsupported_rectilinear,
      hm::stitching::StitchProjection::kRectilinear,
      {},
      hm::stitching::StitchProjectionFraming{false, 180.0, false, false});
  ::unsetenv("HM_TEST_PANO_FOV_CLAMP");
  ok &= expect(
      !rectilinear_copy_error && absl::IsInvalidArgument(unsupported_fov) &&
          unsupported_fov.message().find("at most 179 degrees") != std::string::npos,
      "Hugin must reject an unsupported fixed Rectilinear field of view before invoking pano_modify");

  const fs::path extreme_stereographic = root / "extreme-stereographic";
  fs::create_directories(extreme_stereographic);
  std::error_code extreme_copy_error;
  fs::copy_file(
      saved_state(root / "game") / "hm_project.pto",
      extreme_stereographic / "autooptimiser_out.pto",
      fs::copy_options::overwrite_existing,
      extreme_copy_error);
  ok &= expect(!extreme_copy_error, "extreme Stereographic fixture PTO must be copied");
  const auto extreme_projection = hm::stitching::HuginProject::ApplyProjection(
      extreme_stereographic, hm::stitching::StitchProjection::kStereographic);
  ok &= expect(extreme_projection.ok(), "an AUTO projection must preserve Hugin's projection canvas");
  const std::string extreme_stereographic_pto = read_text_file(extreme_stereographic / "autooptimiser_out.pto");
  const auto extreme_stereographic_canvas = hm::stitching::HuginProject::ParseCanvasSize(extreme_stereographic_pto);
  ok &= expect(
      extreme_stereographic_canvas.ok() && extreme_stereographic_canvas->first == 100000 &&
          extreme_stereographic_canvas->second == 50000 &&
          read_text_file(pano_modify_args).find("--projection=4 --fov=AUTO --canvas=AUTO --crop=0,100,0,100%") !=
              std::string::npos,
      "Stereographic conversion must keep Hugin's automatic canvas");

  const fs::path nonfinite_panini = root / "nonfinite-panini";
  fs::create_directories(nonfinite_panini);
  std::error_code copy_error;
  fs::copy_file(
      saved_state(root / "game") / "hm_project.pto",
      nonfinite_panini / "autooptimiser_out.pto",
      fs::copy_options::overwrite_existing,
      copy_error);
  ok &= expect(!copy_error, "non-finite Panini fixture PTO must be copied");
  ::setenv("HM_TEST_PANINI_PARAMETERS", "nan 0 0", 1);
  const auto nonfinite_parameters =
      hm::stitching::HuginProject::ApplyProjection(nonfinite_panini, hm::stitching::StitchProjection::kGeneralPanini);
  ::unsetenv("HM_TEST_PANINI_PARAMETERS");
  ok &= expect(
      absl::IsFailedPrecondition(nonfinite_parameters),
      "non-finite parameters emitted by pano_modify must fail before remap publication");
  options.projection.reset();

  const fs::path width_headroom_game = root / "nona-width-headroom-game";
  fs::create_directories(width_headroom_game);
  hm::stitching::HuginProject::Options width_headroom_options = options;
  width_headroom_options.max_canvas_dimension.reset();
  width_headroom_options.max_output_width = 64;
  width_headroom_options.progress = {};
  const std::string width_headroom_nona_runs_before = read_text_file(nona_invocations);
  const auto width_headroom_nona_before =
      std::count(width_headroom_nona_runs_before.begin(), width_headroom_nona_runs_before.end(), '\n');
  const auto width_headroom_configured = hm::stitching::HuginProject::Configure(
      width_headroom_game,
      root / "private-inputs" / "left.png",
      root / "private-inputs" / "right.png",
      matches,
      width_headroom_options);
  ok &= expect(width_headroom_configured.ok(), "Nona width cap must complete with initial placement headroom");
  const std::string width_headroom_nona_runs = read_text_file(nona_invocations);
  ok &= expect(
      std::count(width_headroom_nona_runs.begin(), width_headroom_nona_runs.end(), '\n') ==
          width_headroom_nona_before + 2,
      "width-cap placement headroom must avoid repeating expensive Nona map generation");

  const fs::path rounded_canvas_game = root / "nona-rounded-canvas-game";
  fs::create_directories(rounded_canvas_game);
  hm::stitching::HuginProject::Options rounded_canvas_options = options;
  rounded_canvas_options.max_canvas_dimension.reset();
  rounded_canvas_options.max_output_width = 80;
  rounded_canvas_options.progress = {};
  ::setenv("HM_TEST_PANO_ROUND_WIDTH", "1", 1);
  const auto rounded_canvas_configured = hm::stitching::HuginProject::Configure(
      rounded_canvas_game,
      root / "private-inputs" / "left.png",
      root / "private-inputs" / "right.png",
      matches,
      rounded_canvas_options);
  ::unsetenv("HM_TEST_PANO_ROUND_WIDTH");
  ok &= expect(
      rounded_canvas_configured.ok(),
      "pano_modify may round a guarded odd canvas request upward by one pixel without invalidating calibration");

  const fs::path retry_native_fixtures = root / "retry-native-fixtures";
  const fs::path retry_capped_fixtures = root / "retry-capped-fixtures";
  fs::create_directories(retry_native_fixtures);
  fs::create_directories(retry_capped_fixtures);
  ok &= expect(
      write_spatial_tiff_tags(retry_native_fixtures / "mapping_0000.tif", 50, 32, 0.0f, 1.0f) &&
          write_spatial_tiff_tags(retry_native_fixtures / "mapping_0001.tif", 51, 32, 50.0f, 1.0f) &&
          write_remap_pair(retry_native_fixtures, "mapping_0000", 50, 32) &&
          write_remap_pair(retry_native_fixtures, "mapping_0001", 51, 32) &&
          write_spatial_tiff_tags(retry_capped_fixtures / "mapping_0000.tif", 50, 32, 0.0f, 1.0f) &&
          write_spatial_tiff_tags(retry_capped_fixtures / "mapping_0001.tif", 50, 32, 50.0f, 1.0f) &&
          write_remap_pair(retry_capped_fixtures, "mapping_0000", 50, 32) &&
          write_remap_pair(retry_capped_fixtures, "mapping_0001", 50, 32),
      "Nona retry fixtures must describe 101-pixel native and 100-pixel capped canvases");
  cv::Mat retry_seam(32, 100, CV_8U, cv::Scalar(0));
  retry_seam.colRange(50, retry_seam.cols).setTo(255);
  ok &= expect(
      write_positioned_tiff(retry_capped_fixtures / "seam_file.tif", retry_seam, 0.0f, 0.0f) &&
          cv::imwrite(
              (retry_capped_fixtures / "panorama.tif").string(), cv::Mat(32, 100, CV_8UC3, cv::Scalar(1, 2, 3))),
      "Nona retry preview fixtures must match the capped canvas");
  ok &= expect(
      write_tool(
          nona,
          "fixtures='" + retry_capped_fixtures.string() +
              "'\n"
              "if grep -q ' w100 ' autooptimiser_out.pto; then fixtures='" +
              retry_native_fixtures.string() + "'; fi\n" + kNonaFilesLoop +
              "cp \"$fixtures/$file\" \"$file\"; done\n") &&
          write_tool(
              enblend,
              "cp '" + retry_capped_fixtures.string() +
                  "/seam_file.tif' seam_file.tif\n"
                  "cp '" +
                  retry_capped_fixtures.string() + "/panorama.tif' panorama.tif\n"),
      "Nona retry tools must switch from measured native output to capped output");
  const fs::path retry_game = root / "nona-retry-game";
  fs::create_directories(retry_game);
  hm::stitching::HuginProject::Options retry_options = options;
  retry_options.max_canvas_dimension.reset();
  retry_options.max_output_width = 100;
  retry_options.progress = {};
  const auto retry_configured = hm::stitching::HuginProject::Configure(
      retry_game, root / "private-inputs" / "left.png", root / "private-inputs" / "right.png", matches, retry_options);
  ok &= expect(retry_configured.ok(), "Nona placement-only width overflow must succeed after a constrained retry");
  auto retry_lock = hm::stitching::HuginProject::RecoverAndLock(retry_game);
  ok &= expect(retry_lock.ok(), "Nona retry provenance must be readable");
  if (retry_lock.ok()) {
    const auto retry_provenance = hm::stitching::HuginProject::ReadCanvasProvenance(retry_game, **retry_lock);
    ok &= expect(
        retry_provenance.ok() && retry_provenance->has_value() && (*retry_provenance)->source_canvas_width == 101 &&
            (*retry_provenance)->source_canvas_height == 50 && (*retry_provenance)->canvas_width == 100 &&
            (*retry_provenance)->canvas_height == 32 && (*retry_provenance)->max_output_width_applied,
        "Nona retry provenance must record the measured unconstrained remap canvas, not only the PTO canvas");
    retry_lock->reset();
  }
  ok &= expect(
      write_tool(nona, kNonaFilesLoop + "cp '" + fixtures.string() + "/'$file \"$file\"; done\n") &&
          write_tool(
              enblend,
              "cp '" + fixtures.string() +
                  "/seam_file.tif' seam_file.tif\n"
                  "cp '" +
                  fixtures.string() + "/panorama.tif' panorama.tif\n"),
      "working fake Nona and enblend tools must be restored after retry provenance validation");

  const fs::path integer_overflow_fixtures = root / "integer-overflow-fixtures";
  fs::create_directories(integer_overflow_fixtures);
  ok &= expect(
      write_spatial_tiff_tags(integer_overflow_fixtures / "mapping_0000.tif", 40, 32, 0.0f, 1.0f) &&
          write_spatial_tiff_tags(integer_overflow_fixtures / "mapping_0001.tif", 40, 32, 2147483648.0f, 1.0f) &&
          write_remap_pair(integer_overflow_fixtures, "mapping_0000", 40, 32) &&
          write_remap_pair(integer_overflow_fixtures, "mapping_0001", 40, 32) &&
          write_tool(nona, kNonaFilesLoop + "cp '" + integer_overflow_fixtures.string() + "/'$file \"$file\"; done\n"),
      "integer-overflow Nona fixtures must be created");
  const fs::path integer_overflow_game = root / "integer-overflow-game";
  fs::create_directories(integer_overflow_game);
  hm::stitching::HuginProject::Options integer_overflow_options = options;
  integer_overflow_options.max_canvas_dimension.reset();
  integer_overflow_options.max_output_width.reset();
  integer_overflow_options.progress = {};
  const auto integer_overflow_status = hm::stitching::HuginProject::Configure(
      integer_overflow_game,
      root / "private-inputs" / "left.png",
      root / "private-inputs" / "right.png",
      matches,
      integer_overflow_options);
  ok &= expect(
      absl::IsResourceExhausted(integer_overflow_status),
      "a placement-derived canvas above integer dimensions must be fatal");
  ok &= expect(
      write_tool(nona, kNonaFilesLoop + "cp '" + fixtures.string() + "/'$file \"$file\"; done\n"),
      "working fake Nona must be restored after integer-overflow validation");

  const auto optimizer_args_size = fs::file_size(autooptimiser_args);
  hm::stitching::HuginProject::Options optimizer_disabled_options;
  optimizer_disabled_options.mapping_backend = hm::stitching::MappingBackend::kOpenCvMagsac;
  optimizer_disabled_options.run_autooptimizer = false;
  std::string optimizer_disabled_message;
  fs::create_directories(root / "optimizer-disabled-game");
  std::vector<hm::stitching::FeatureMatch> optimizer_disabled_matches;
  for (int y : {6, 36}) {
    for (int x = 16; x < 64; x += 10) {
      optimizer_disabled_matches.push_back(
          {{static_cast<float>(x), static_cast<float>(y)},
           {static_cast<float>(x - 8), static_cast<float>(y + 3)},
           0.9f});
    }
  }
  const std::string native_enblend_command =
      "'" + fs::read_symlink("/proc/self/exe").string() + "' --native-enblend-fixture\n";
  ok &= expect(
      write_tool(enblend, native_enblend_command),
      "optimizer-disabled fake enblend must use the emitted mapping geometry");
  optimizer_disabled_options.progress =
      [&](const std::string& stage, const std::string& status, const std::string& message) {
        if (stage == "optimizer" && status == "complete")
          optimizer_disabled_message = message;
      };
  ::setenv("HM_AUTOOPTIMISER", (root / "missing-autooptimiser-explicitly-disabled").c_str(), 1);
  const auto optimizer_disabled = hm::stitching::HuginProject::Configure(
      root / "optimizer-disabled-game",
      root / "private-inputs" / "left.png",
      root / "private-inputs" / "right.png",
      optimizer_disabled_matches,
      optimizer_disabled_options);
  ::setenv("HM_AUTOOPTIMISER", autooptimiser.c_str(), 1);
  if (!optimizer_disabled.ok())
    std::cerr << optimizer_disabled << '\n';
  ok &= expect(optimizer_disabled.ok(), "OpenCV calibration must succeed with the optimizer explicitly disabled");
  ok &= expect(
      fs::file_size(autooptimiser_args) == optimizer_args_size,
      "OpenCV calibration must skip the disabled autooptimiser");
  ok &= expect(
      optimizer_disabled_message.find("disabled") != std::string::npos,
      "Optimizer-disabled calibration progress must explain that the stage was skipped");
  if (optimizer_disabled.ok()) {
    std::ifstream generated(root / "optimizer-disabled-game" / "hm_project.pto", std::ios::binary);
    std::ifstream published(root / "optimizer-disabled-game" / "autooptimiser_out.pto", std::ios::binary);
    const std::string generated_project((std::istreambuf_iterator<char>(generated)), std::istreambuf_iterator<char>());
    const std::string published_project((std::istreambuf_iterator<char>(published)), std::istreambuf_iterator<char>());
    ok &= expect(
        generated_project == published_project,
        "optimizer-disabled calibration must publish the generated Hugin project without modifying its geometry");
  }

  hm::stitching::HuginProject::Options six_point_akaze_options = optimizer_disabled_options;
  six_point_akaze_options.progress = {};
  six_point_akaze_options.control_point_matcher = hm::stitching::ControlPointMatcher::kAkazeHamming;
  std::vector<hm::stitching::FeatureMatch> six_point_akaze_matches;
  for (const int y : {6, 36}) {
    for (const int x : {16, 36, 56}) {
      six_point_akaze_matches.push_back(
          {{static_cast<float>(x), static_cast<float>(y)},
           {static_cast<float>(x - 8), static_cast<float>(y + 3)},
           0.9f});
    }
  }
  fs::create_directories(root / "six-point-akaze-game");
  ::setenv("HM_ALLOW_HARD_SEAM_FALLBACK", "1", 1);
  const auto six_point_akaze = hm::stitching::HuginProject::Configure(
      root / "six-point-akaze-game",
      root / "private-inputs" / "left.png",
      root / "private-inputs" / "right.png",
      six_point_akaze_matches,
      six_point_akaze_options);
  ::unsetenv("HM_ALLOW_HARD_SEAM_FALLBACK");
  if (!six_point_akaze.ok())
    std::cerr << six_point_akaze << '\n';
  ok &= expect(six_point_akaze.ok(), "native AKAZE mapping must honor its six-control-point minimum");
  six_point_akaze_matches.pop_back();
  const auto five_point_akaze = hm::stitching::HuginProject::Configure(
      root / "five-point-akaze-game",
      root / "private-inputs" / "left.png",
      root / "private-inputs" / "right.png",
      six_point_akaze_matches,
      six_point_akaze_options);
  ok &= expect(
      absl::IsFailedPrecondition(five_point_akaze) && !fs::exists(root / "five-point-akaze-game"),
      "AKAZE must reject five control points before creating artifacts");

  hm::stitching::HuginProject::Options invalid_nona_options;
  invalid_nona_options.run_autooptimizer = false;
  const auto invalid_nona = hm::stitching::HuginProject::Configure(
      root / "optimizer-disabled-game",
      root / "private-inputs" / "left.png",
      root / "private-inputs" / "right.png",
      matches,
      invalid_nona_options);
  ok &= expect(
      absl::IsInvalidArgument(invalid_nona) &&
          std::string(invalid_nona.message()).find("requires stitching.run_autooptimizer=true") != std::string::npos,
      "NONA must reject optimizer-disabled calibration instead of publishing unaligned camera geometry");

  hm::stitching::HuginProject::Options calibrated_nona_options;
  calibrated_nona_options.mapping_backend = hm::stitching::MappingBackend::kNona;
  calibrated_nona_options.run_autooptimizer = true;
  hm::stitching::FisheyeLensCalibration nona_lens;
  nona_lens.resolution = {64, 48};
  nona_lens.fx = 40.0;
  nona_lens.fy = 40.0;
  nona_lens.cx = 32.0;
  nona_lens.cy = 24.0;
  calibrated_nona_options.akaze_calibration = {.left = nona_lens, .right = nona_lens};
  const auto calibrated_nona = hm::stitching::HuginProject::Configure(
      root / "calibrated-nona-game",
      root / "private-inputs" / "left.png",
      root / "private-inputs" / "right.png",
      matches,
      calibrated_nona_options);
  ok &= expect(
      absl::IsInvalidArgument(calibrated_nona) &&
          std::string(calibrated_nona.message()).find("does not consume the GoPro KB4 lens profile") !=
              std::string::npos,
      "NONA must reject rectified calibrated AKAZE control points");

  const fs::path fallback_game = root / "fallback-game";
  fs::create_directories(fallback_game);
  ok &= expect(write_tool(enblend, "exit 44\n"), "failing fake enblend must be created");
  ::unsetenv("HM_ALLOW_HARD_SEAM_FALLBACK");
  const auto fallback_disabled = hm::stitching::HuginProject::Configure(
      fallback_game, root / "private-inputs" / "left.png", root / "private-inputs" / "right.png", matches, options);
  ok &= expect(
      absl::IsFailedPrecondition(fallback_disabled) &&
          std::string(fallback_disabled.message()).find("HM_ALLOW_HARD_SEAM_FALLBACK=1") != std::string::npos &&
          !fs::exists(saved_state(fallback_game) / "seam_file.png"),
      "failed enblend must fail closed without publishing a hard seam");
  ::setenv("HM_ALLOW_HARD_SEAM_FALLBACK", "1", 1);
  const auto fallback_enabled = hm::stitching::HuginProject::Configure(
      fallback_game, root / "private-inputs" / "left.png", root / "private-inputs" / "right.png", matches, options);
  ::unsetenv("HM_ALLOW_HARD_SEAM_FALLBACK");
  ok &= expect(
      fallback_enabled.ok() && fs::is_regular_file(saved_state(fallback_game) / "seam_file.png"),
      "HM_ALLOW_HARD_SEAM_FALLBACK=1 must permit transactional hard-seam generation");
  ok &= expect(
      write_tool(
          enblend,
          "cp '" + fixtures.string() +
              "/seam_file.tif' seam_file.tif\n"
              "cp '" +
              fixtures.string() + "/panorama.tif' panorama.tif\n"),
      "working fake enblend must be restored");

  const fs::path opencv_game = root / "opencv-game";
  const fs::path opencv_enblend_args = root / "opencv-enblend.args";
  fs::create_directories(opencv_game);
  ok &= expect(
      write_tool(
          enblend,
          "printf '%s\\n' \"$*\" > '" + opencv_enblend_args.string() +
              "'\n"
              "test -f seam_file.png\n" +
              native_enblend_command),
      "OpenCV fake enblend must use the emitted mapping geometry");
  ::setenv("HM_AUTOOPTIMISER", (root / "missing-autooptimiser-for-opencv").c_str(), 1);
  hm::stitching::HuginProject::Options opencv_options;
  opencv_options.mapping_backend = hm::stitching::MappingBackend::kOpenCvAffineRansac;
  opencv_options.max_canvas_dimension = 96;
  bool opencv_canvas_started = false;
  bool opencv_alignment_complete = false;
  opencv_options.progress = [&](const std::string& stage, const std::string& status, const std::string&) {
    opencv_canvas_started |= stage == "canvas" && status == "started";
  };
  opencv_options.alignment_complete = [&] { opencv_alignment_complete = true; };
  std::vector<hm::stitching::FeatureMatch> opencv_matches;
  for (int y = 6; y < 48; y += 10) {
    for (int x = 16; x < 64; x += 10) {
      opencv_matches.push_back(
          {{static_cast<float>(x), static_cast<float>(y)},
           {static_cast<float>(x - 8), static_cast<float>(y + 3)},
           0.9f});
    }
  }
  std::vector<hm::stitching::FeatureMatch> rejected_opencv_matches(16, {{20.0f, 20.0f}, {12.0f, 23.0f}, 0.9f});
  fs::create_directories(root / "opencv-rejected-game");
  const auto rejected_opencv = hm::stitching::HuginProject::Configure(
      root / "opencv-rejected-game",
      root / "private-inputs" / "left.png",
      root / "private-inputs" / "right.png",
      rejected_opencv_matches,
      opencv_options);
  ok &= expect(
      !rejected_opencv.ok() && opencv_canvas_started && !opencv_alignment_complete,
      "an OpenCV geometry rejection after canvas progress starts must remain before the alignment-complete boundary");
  opencv_canvas_started = false;
  const auto opencv_configured = hm::stitching::HuginProject::Configure(
      opencv_game,
      root / "private-inputs" / "left.png",
      root / "private-inputs" / "right.png",
      opencv_matches,
      opencv_options);
  if (!opencv_configured.ok())
    std::cerr << opencv_configured << '\n';
  ok &= expect(
      opencv_configured.ok() && opencv_canvas_started && opencv_alignment_complete,
      "OpenCV mapping backend must not require autooptimiser and must report accepted geometry before seam work");
  ok &= expect(
      fs::is_regular_file(saved_state(opencv_game) / "autooptimiser_out.pto") &&
          fs::is_regular_file(saved_state(opencv_game) / "mapping_0000.tif") &&
          fs::is_regular_file(saved_state(opencv_game) / "mapping_0001.tif") &&
          fs::is_regular_file(saved_state(opencv_game) / "seam_file.png"),
      "OpenCV mapping backend must publish project, maps, and seam artifacts");
  {
    std::ifstream input(saved_state(opencv_game) / "autooptimiser_out.pto", std::ios::binary);
    const std::string copied_project((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    ok &= expect(
        copied_project.find("# control points") != std::string::npos,
        "OpenCV mapping backend must publish the control-point PTO as autooptimiser_out.pto");
  }
  {
    std::ifstream input(opencv_enblend_args, std::ios::binary);
    const std::string opencv_enblend((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    ok &= expect(
        opencv_enblend.find("mapping_0000.tif") != std::string::npos &&
            opencv_enblend.find("mapping_0001.tif") != std::string::npos,
        "OpenCV mapping backend must still run enblend over native mapping TIFFs");
  }
  ::setenv("HM_AUTOOPTIMISER", autooptimiser.c_str(), 1);
  ok &= expect(
      write_tool(
          enblend,
          "cp '" + fixtures.string() +
              "/seam_file.tif' seam_file.tif\n"
              "cp '" +
              fixtures.string() + "/panorama.tif' panorama.tif\n"),
      "working fake enblend must be restored after OpenCV backend test");

  const auto previous_project = [&]() {
    std::ifstream input(saved_state(root / "game") / "autooptimiser_out.pto", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }();
  {
    std::ofstream config(saved_state(root / "game") / "config.yaml");
    config << "hstream_ui:\n"
              "  stitching_calibration:\n"
              "    status: pending\n"
              "    artifacts_invalidated: true\n"
              "    invalidation_id: hugin-run-a\n";
  }
  options.expected_invalidation_id = "hugin-run-a";
  bool superseded_during_hugin = false;
  options.progress = [&](const std::string& stage, const std::string& status, const std::string&) {
    if (stage != "canvas" || status != "started" || superseded_during_hugin)
      return;
    superseded_during_hugin = true;
    std::ofstream config(saved_state(root / "game") / "config.yaml");
    config << "hstream_ui:\n"
              "  stitching_calibration:\n"
              "    status: pending\n"
              "    artifacts_invalidated: false\n"
              "    invalidation_id: hugin-run-b\n";
  };
  const auto superseded_hugin = hm::stitching::HuginProject::Configure(root / "game", matches, options);
  ok &= expect(
      superseded_during_hugin && superseded_hugin.code() == absl::StatusCode::kAborted,
      "superseded Hugin calibration must abort at its publication transaction");
  const auto project_after_superseded_hugin = [&]() {
    std::ifstream input(saved_state(root / "game") / "autooptimiser_out.pto", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }();
  const auto config_after_superseded_hugin = [&]() {
    std::ifstream input(saved_state(root / "game") / "config.yaml", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }();
  ok &= expect(
      project_after_superseded_hugin == previous_project &&
          config_after_superseded_hugin.find("invalidation_id: hugin-run-b") != std::string::npos,
      "superseded Hugin publication must preserve both the prior artifacts and the newer invalidation");

  YAML::Node backend_claim(YAML::NodeType::Map);
  const hm::stitching::StitchingBackendChoices expected_backend_choices{
      "superpoint-lightglue",
      "nona",
      "equirectangular",
      true,
      {},
      hm::stitching::StitchProjectionFraming{true, 180.0, true, true}};
  backend_claim["stitching"]["control_point_selection"] = "legacy";
  backend_claim["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  backend_claim["stitching"]["mapping_backend"] = "nona";
  backend_claim["stitching"]["projection"] = "equirectangular";
  backend_claim["stitching"]["run_autooptimizer"] = true;
  hm::stitching::write_stitch_projection_framing(backend_claim, expected_backend_choices.projection_framing);
  backend_claim["hstream_ui"]["stitching_calibration"]["status"] = "pending";
  backend_claim["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = true;
  backend_claim["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "hugin-backend-a";
  backend_claim["hstream_ui"]["stitching_calibration"]["backend_generation"]["invalidation_id"] = "hugin-backend-a";
  backend_claim["hstream_ui"]["stitching_calibration"]["backend_generation"]["control_point_matcher"] =
      expected_backend_choices.control_point_matcher;
  backend_claim["hstream_ui"]["stitching_calibration"]["backend_generation"]["mapping_backend"] =
      expected_backend_choices.mapping_backend;
  backend_claim["hstream_ui"]["stitching_calibration"]["backend_generation"]["projection"] =
      expected_backend_choices.projection;
  backend_claim["hstream_ui"]["stitching_calibration"]["backend_generation"]["run_autooptimizer"] =
      expected_backend_choices.run_autooptimizer;
  backend_claim["hstream_ui"]["stitching_calibration"]["backend_generation"]["projection_parameters"] =
      YAML::Load("[]");
  YAML::Node backend_claim_framing =
      backend_claim["hstream_ui"]["stitching_calibration"]["backend_generation"]["projection_framing"];
  backend_claim_framing["auto_fov"] = expected_backend_choices.projection_framing.auto_fov;
  backend_claim_framing["horizontal_fov"] = expected_backend_choices.projection_framing.horizontal_fov;
  backend_claim_framing["auto_canvas"] = expected_backend_choices.projection_framing.auto_canvas;
  backend_claim_framing["auto_crop"] = expected_backend_choices.projection_framing.auto_crop;
  backend_claim["hstream_ui"]["stitching_calibration"]["backend_generation"]["camera_config"] =
      expected_backend_choices.camera.configuration;
  backend_claim["hstream_ui"]["stitching_calibration"]["backend_generation"]["camera_fov"]["horizontal_fov"] =
      expected_backend_choices.camera.horizontal_fov;
  backend_claim["hstream_ui"]["stitching_calibration"]["backend_generation"]["camera_fov"]["vertical_fov"] =
      expected_backend_choices.camera.vertical_fov;
  std::ofstream(saved_state(root / "game") / "config.yaml") << YAML::Dump(backend_claim) << '\n';
  options.expected_invalidation_id = "hugin-backend-a";
  options.expected_backend_choices = expected_backend_choices;
  bool backend_changed_during_hugin = false;
  options.progress = [&](const std::string& stage, const std::string& status, const std::string&) {
    if (stage != "canvas" || status != "started" || backend_changed_during_hugin)
      return;
    backend_changed_during_hugin = true;
    YAML::Node changed = YAML::LoadFile((saved_state(root / "game") / "config.yaml").string());
    changed["stitching"]["projection"] = "general-panini";
    std::ofstream(saved_state(root / "game") / "config.yaml") << YAML::Dump(changed) << '\n';
  };
  const auto mismatched_backend_hugin = hm::stitching::HuginProject::Configure(root / "game", matches, options);
  const auto project_after_mismatched_backend = [&]() {
    std::ifstream input(saved_state(root / "game") / "autooptimiser_out.pto", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }();
  ok &= expect(
      backend_changed_during_hugin && absl::IsAborted(mismatched_backend_hugin) &&
          project_after_mismatched_backend == previous_project,
      "Hugin publication must abort when the worker-visible projection changes under its generation claim");
  // The capture reader is already open. Keep its generation if synchronization
  // changes under the same owner while the replacement maps are being rendered.
  {
    const auto path = saved_state(root / "game") / "config.yaml";
    backend_claim["game"]["stitching"]["frame_offsets"]["left"] = 0;
    std::ofstream(path) << backend_claim << '\n';
    const auto fingerprint = hm::stitching::CalibrationCameraFingerprint(backend_claim);
    if (!expect(fingerprint.ok(), "Cannot fingerprint the original camera configuration"))
      return 1;
    options.expected_camera_fingerprint = *fingerprint;
    const auto sidecar = saved_state(root / "game") / hm::stitching::kStitchGenerationArtifact;
    const auto generation = read_binary_file(sidecar);
    options.expected_backend_choices.reset();
    bool edited = false;
    options.progress = [&](const std::string& stage, const std::string& status, const std::string&) {
      if (stage == "canvas" && status == "started" && !edited) {
        auto document = YAML::LoadFile(path.string());
        document["game"]["stitching"]["frame_offsets"]["left"] = 7;
        std::ofstream(path) << document << '\n';
        edited = true;
      }
    };
    const auto result = hm::stitching::HuginProject::Configure(root / "game", matches, options);
    const auto after = YAML::LoadFile(path.string());
    if (result.message().find("Camera sources changed") == std::string::npos)
      std::cerr << "Camera edit during Hugin publication: " << result << '\n';
    ok &= expect(
        edited && absl::IsAborted(result) && result.message().find("Camera sources changed") != std::string::npos &&
            after["game"]["stitching"]["frame_offsets"]["left"].as<int>() == 7 &&
            after["hstream_ui"]["stitching_calibration"]["status"].as<std::string>() == "pending" &&
            !generation.empty() && read_binary_file(sidecar) == generation,
        "Hugin must preserve the old maps and camera edit when its captured inputs change before publication");
    options.expected_camera_fingerprint.clear();
  }
  options.expected_invalidation_id.clear();
  options.expected_backend_choices.reset();
  {
    std::ofstream config(saved_state(root / "game") / "config.yaml");
    config << "hstream_ui:\n"
              "  stitching_calibration:\n"
              "    status: complete\n"
              "    invalidation_id: hugin-run-a\n";
  }
  options.expected_invalidation_id = "hugin-run-a";
  options.progress = {};
  const auto completed_owner_hugin = hm::stitching::HuginProject::Configure(root / "game", matches, options);
  const auto project_after_completed_owner = [&]() {
    std::ifstream input(saved_state(root / "game") / "autooptimiser_out.pto", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }();
  ok &= expect(
      completed_owner_hugin.code() == absl::StatusCode::kAborted && project_after_completed_owner == previous_project,
      "a Hugin producer must not replace completed calibration artifacts for the same invalidation owner");
  options.expected_invalidation_id.clear();
  const auto pending_live_owner = hm::stitching::current_live_stitched_output_owner_process();
  ok &= expect(pending_live_owner.ok(), "pending live authorization fixture must identify its owner process");
  {
    std::ofstream config(saved_state(root / "game") / "config.yaml");
    config << "rink:\n"
              "  stitched_output_pending_generation: pending-live-generation\n"
              "  stitched_output_pending_authorization_id: pending-live-authorization\n"
              "  stitched_output_pending_owner_process: "
           << (pending_live_owner.ok() ? *pending_live_owner : std::string("invalid")) << '\n';
  }
  const auto pending_live_authorization = hm::stitching::HuginProject::Configure(root / "game", matches, options);
  const auto project_after_pending_live_authorization = [&]() {
    std::ifstream input(saved_state(root / "game") / "autooptimiser_out.pto", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }();
  ok &= expect(
      pending_live_authorization.code() == absl::StatusCode::kAborted &&
          project_after_pending_live_authorization == previous_project,
      "pending live stitched-output authorization must prevent Hugin artifact replacement");
  std::ofstream(saved_state(root / "game") / "config.yaml") << "unrelated: preserved\n";
  ok &= expect(
      fs::remove(saved_state(root / "game") / "stitching_generation_id"),
      "legacy generation fixture must remove the logical identity sidecar");

  const fs::path symlinked_artifact = saved_state(root / "game") / "panorama.tif";
  const fs::path symlink_target = root / "symlink-target.tif";
  std::error_code symlink_error;
  fs::copy_file(symlinked_artifact, symlink_target, fs::copy_options::overwrite_existing, symlink_error);
  const std::vector<unsigned char> symlink_target_contents = read_binary_file(symlink_target);
  fs::remove(symlinked_artifact, symlink_error);
  fs::create_symlink(symlink_target, symlinked_artifact, symlink_error);
  const auto symlinked_publication = hm::stitching::HuginProject::Configure(root / "game", matches, options);
  const bool symlink_rejected = !symlink_error && absl::IsFailedPrecondition(symlinked_publication) &&
      fs::is_symlink(fs::symlink_status(symlinked_artifact)) &&
      read_binary_file(symlink_target) == symlink_target_contents;
  if (!symlink_rejected)
    std::cerr << "symlinked prior-artifact publication: " << symlinked_publication << '\n';
  ok &=
      expect(symlink_rejected, "Hugin publication must reject a symlinked prior artifact without mutating its target");
  fs::remove(symlinked_artifact, symlink_error);
  fs::copy_file(symlink_target, symlinked_artifact, fs::copy_options::overwrite_existing, symlink_error);
  fs::remove(symlink_target, symlink_error);
  ok &= expect(!symlink_error, "symlinked prior-artifact fixture must restore the regular artifact");
  ok &= expect(
      fs::remove(saved_state(root / "game") / "stitching_generation_id"),
      "sidecar-free legacy fixture must remove the identity sidecar recreated during rollback");
  std::string adopted_parent_generation;
  std::string adopted_parent_repeat;
  {
    auto adoption_lock = hm::stitching::HuginProject::RecoverAndLock(root / "game");
    ok &= expect(adoption_lock.ok(), "sidecar-free generation fixture must lock");
    if (adoption_lock.ok()) {
      const auto first = hm::stitching::HuginProject::GenerationId(root / "game", **adoption_lock);
      const auto second = hm::stitching::HuginProject::GenerationId(root / "game", **adoption_lock);
      if (first.ok())
        adopted_parent_generation = *first;
      if (second.ok())
        adopted_parent_repeat = *second;
    }
  }
  const bool adopted_child_matches = generation_matches_in_child(root / "game", adopted_parent_generation);
  const bool adopted_generation_stable = !adopted_parent_generation.empty() &&
      adopted_parent_generation == adopted_parent_repeat && adopted_child_matches &&
      read_text_file(saved_state(root / "game") / "stitching_generation_id").rfind("version=3\n", 0) == 0;
  if (!adopted_generation_stable) {
    std::cerr << "sidecar-free generation fixture: parent-bytes=" << adopted_parent_generation.size()
              << " repeat-bytes=" << adopted_parent_repeat.size() << " child-matches=" << adopted_child_matches
              << " sidecar=" << fs::exists(saved_state(root / "game") / "stitching_generation_id") << '\n';
  }
  ok &= expect(
      adopted_generation_stable,
      "sidecar-free generations must be content-adopted once and remain stable across processes");

  const fs::path full_digest_artifact = saved_state(root / "game") / "hm_project.pto";
  const std::vector<unsigned char> original_full_digest_artifact = read_binary_file(full_digest_artifact);
  {
    std::ofstream output(full_digest_artifact, std::ios::binary | std::ios::trunc);
    output.write(
        reinterpret_cast<const char*>(original_full_digest_artifact.data()),
        static_cast<std::streamsize>(original_full_digest_artifact.size()));
    const std::string padding(1024 * 1024, 'x');
    output.write(padding.data(), static_cast<std::streamsize>(padding.size()));
  }
  ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
  auto full_digest_lock = hm::stitching::HuginProject::RecoverAndLock(root / "game");
  const auto full_digest_before = full_digest_lock.ok()
      ? hm::stitching::HuginProject::GenerationId(root / "game", **full_digest_lock)
      : absl::StatusOr<std::string>(full_digest_lock.status());
  if (full_digest_lock.ok())
    full_digest_lock->reset();
  {
    std::fstream output(full_digest_artifact, std::ios::binary | std::ios::in | std::ios::out);
    output.seekp(400 * 1024);
    output.put('y');
  }
  full_digest_lock = hm::stitching::HuginProject::RecoverAndLock(root / "game");
  const auto full_digest_after = full_digest_lock.ok()
      ? hm::stitching::HuginProject::GenerationId(root / "game", **full_digest_lock)
      : absl::StatusOr<std::string>(full_digest_lock.status());
  if (full_digest_lock.ok())
    full_digest_lock->reset();
  ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
  ok &= expect(
      full_digest_before.ok() && full_digest_after.ok() && *full_digest_before != *full_digest_after,
      "weak-filesystem generations must detect same-size changes outside the former sampled regions");
  {
    std::ofstream output(full_digest_artifact, std::ios::binary | std::ios::trunc);
    output.write(
        reinterpret_cast<const char*>(original_full_digest_artifact.data()),
        static_cast<std::streamsize>(original_full_digest_artifact.size()));
  }

  std::string generation_before_interrupted_publication;
  {
    auto generation_lock = hm::stitching::HuginProject::RecoverAndLock(root / "game");
    ok &= expect(generation_lock.ok(), "Hugin generation fixture must lock before interrupted publication");
    if (generation_lock.ok()) {
      auto generation = hm::stitching::HuginProject::GenerationId(root / "game", **generation_lock);
      ok &= expect(generation.ok(), "Hugin generation fixture must be identifiable before interrupted publication");
      if (generation.ok())
        generation_before_interrupted_publication = *generation;
    }
  }
  ::setenv("HM_TEST_STITCH_INTERRUPT_AFTER_PREPARE_SYNC", "1", 1);
  const auto interrupted_before_publication = hm::stitching::HuginProject::Configure(root / "game", matches, options);
  ::unsetenv("HM_TEST_STITCH_INTERRUPT_AFTER_PREPARE_SYNC");
  ok &= expect(
      !interrupted_before_publication.ok(), "injected interruption after durable preparation must stop publication");
  bool durable_prepared_journal = false;
  for (const auto& entry : fs::directory_iterator(saved_state(root / "game"))) {
    if (entry.is_directory() && entry.path().filename().string().rfind("hstream-stitch-", 0) == 0)
      durable_prepared_journal = true;
  }
  ok &= expect(durable_prepared_journal, "durably prepared Hugin publication must retain its recovery journal");
  const auto project_before_recovery = [&]() {
    std::ifstream input(saved_state(root / "game") / "autooptimiser_out.pto", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }();
  ok &= expect(
      project_before_recovery == previous_project,
      "interruption after durable preparation must happen before replacing root artifacts");
  ok &= expect(
      hm::stitching::HuginProject::Recover(root / "game").ok(),
      "durably prepared Hugin publication must recover on the next owner");
  const auto project_after_recovery = [&]() {
    std::ifstream input(saved_state(root / "game") / "autooptimiser_out.pto", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }();
  ok &= expect(project_after_recovery == previous_project, "prepared-only Hugin recovery must preserve the generation");
  {
    auto generation_lock = hm::stitching::HuginProject::RecoverAndLock(root / "game");
    ok &= expect(generation_lock.ok(), "recovered Hugin generation must remain lockable");
    if (generation_lock.ok()) {
      auto generation = hm::stitching::HuginProject::GenerationId(root / "game", **generation_lock);
      ok &= expect(
          generation.ok() && *generation == generation_before_interrupted_publication,
          "Hugin rollback must preserve the logical generation identity");
    }
  }
  ::setenv("HM_TEST_STITCH_INTERRUPT_DURING_BACKUP", "1", 1);
  const auto interrupted_during_backup = hm::stitching::HuginProject::Configure(root / "game", matches, options);
  ::unsetenv("HM_TEST_STITCH_INTERRUPT_DURING_BACKUP");
  ok &= expect(!interrupted_during_backup.ok(), "injected interruption during artifact backup must stop publication");
  ok &= expect(
      fs::exists(saved_state(root / "game") / "hm_project.pto") &&
          fs::exists(saved_state(root / "game") / "autooptimiser_out.pto"),
      "backup-in-progress interruption must preserve every root artifact");
  bool durable_partial_backup = false;
  for (const auto& entry : fs::directory_iterator(saved_state(root / "game"))) {
    const fs::path backup = entry.path() / "previous" / "hm_project.pto";
    if (entry.is_directory() && entry.path().filename().string().rfind("hstream-stitch-", 0) == 0 &&
        fs::is_regular_file(backup)) {
      fs::remove(backup);
      std::ofstream(backup) << "partial\n";
      std::ofstream(backup.parent_path() / ".mapping_0000.tif.hstream-partial") << "partial\n";
      durable_partial_backup = true;
      break;
    }
  }
  ok &= expect(
      durable_partial_backup, "backup-in-progress recovery fixture must retain its first durable private backup");
  const auto partial_backup_recovery = hm::stitching::HuginProject::Recover(root / "game");
  ok &= expect(
      partial_backup_recovery.ok(),
      "backup-in-progress recovery must discard partial backups and keep a complete unchanged root generation");
  {
    auto generation_lock = hm::stitching::HuginProject::RecoverAndLock(root / "game");
    ok &= expect(generation_lock.ok(), "partially backed-up Hugin generation must remain lockable");
    if (generation_lock.ok()) {
      auto generation = hm::stitching::HuginProject::GenerationId(root / "game", **generation_lock);
      ok &= expect(
          generation.ok() && *generation == generation_before_interrupted_publication,
          "partial backup rollback must preserve the logical generation identity");
    }
  }
  ::setenv("HM_TEST_STITCH_INTERRUPT_AFTER_BACKUP_SYNC", "1", 1);
  const auto interrupted_after_backup = hm::stitching::HuginProject::Configure(root / "game", matches, options);
  ::unsetenv("HM_TEST_STITCH_INTERRUPT_AFTER_BACKUP_SYNC");
  ok &= expect(!interrupted_after_backup.ok(), "injected interruption after durable backup must stop publication");
  ok &= expect(
      fs::exists(saved_state(root / "game") / "hm_project.pto") &&
          fs::exists(saved_state(root / "game") / "autooptimiser_out.pto"),
      "durable backup completion must not remove root artifacts before replacement publication");
  fs::path rollback_transaction;
  for (const auto& entry : fs::directory_iterator(saved_state(root / "game"))) {
    if (entry.is_directory() && entry.path().filename().string().rfind("hstream-stitch-", 0) == 0) {
      rollback_transaction = entry.path();
      break;
    }
  }
  ok &= expect(!rollback_transaction.empty(), "backed-up interruption must retain its transaction journal");
  const auto journal_version_time = rollback_transaction.empty()
      ? fs::file_time_type::min()
      : fs::last_write_time(rollback_transaction / "journal_version");
  ::setenv("HM_TEST_STITCH_ROLLBACK_INTERRUPT_AFTER", "1", 1);
  ::setenv("HM_TEST_STITCH_DISABLE_LINK_CLONE", "1", 1);
  const auto interrupted_rollback = hm::stitching::HuginProject::Recover(root / "game");
  ::unsetenv("HM_TEST_STITCH_ROLLBACK_INTERRUPT_AFTER");
  ok &= expect(!interrupted_rollback.ok(), "interrupted Hugin rollback must retain a resumable journal");
  ::setenv("HM_TEST_STITCH_INTERRUPT_AFTER_RESTORED_SYNC", "1", 1);
  const auto interrupted_restored_cleanup = hm::stitching::HuginProject::Recover(root / "game");
  ::unsetenv("HM_TEST_STITCH_INTERRUPT_AFTER_RESTORED_SYNC");
  ok &= expect(
      !interrupted_restored_cleanup.ok(), "restored Hugin generation must retain its journal before backup cleanup");
  ok &= expect(
      !rollback_transaction.empty() &&
          fs::last_write_time(rollback_transaction / "journal_version") == journal_version_time,
      "rollback recovery must not rewrite an already-durable journal version");
  const fs::path rollback_state_target = root / "hugin-rollback-state-target";
  std::ofstream(rollback_state_target) << "preserved\n";
  if (!rollback_transaction.empty())
    fs::create_symlink(rollback_state_target, rollback_transaction / "state.rolled_back");
  ok &= expect(
      hm::stitching::HuginProject::Recover(root / "game").ok(),
      "durably backed-up Hugin publication must recover after interrupted restore and cleanup");
  ok &= expect(
      read_text_file(rollback_state_target) == "preserved\n",
      "Hugin rollback state publication must replace a journal symlink without following it");
  fs::remove(rollback_state_target);
  ::unsetenv("HM_TEST_STITCH_DISABLE_LINK_CLONE");
  {
    auto generation_lock = hm::stitching::HuginProject::RecoverAndLock(root / "game");
    ok &= expect(generation_lock.ok(), "fully backed-up Hugin generation must remain lockable");
    if (generation_lock.ok()) {
      auto generation = hm::stitching::HuginProject::GenerationId(root / "game", **generation_lock);
      ok &= expect(
          generation.ok() && *generation == generation_before_interrupted_publication,
          "complete backup rollback must preserve the logical generation identity");
    }
  }
  ok &= expect(
      write_remap_pair(fixtures, "mapping_0000", 40, 32, true) &&
          write_remap_pair(fixtures, "mapping_0001", 40, 32, true),
      "degenerate remap fixtures must exist");
  const fs::path symlinked_game = root / "symlinked-game";
  fs::create_directory_symlink(root / "game", symlinked_game);
  ok &= expect(
      hm::stitching::HuginProject::Recover(symlinked_game).ok(),
      "Hugin recovery must follow and pin a caller-selected symlinked game directory");
  fs::remove(symlinked_game);
  const auto degenerate = hm::stitching::HuginProject::Configure(root / "game", matches, options);
  ok &= expect(!degenerate.ok(), "constant Hugin remaps must be rejected before publication");
  ok &= expect(
      write_remap_pair(fixtures, "mapping_0000", 40, 32) && write_remap_pair(fixtures, "mapping_0001", 40, 32),
      "valid remap fixtures must be restored");
  const auto after_degenerate = [&]() {
    std::ifstream input(saved_state(root / "game") / "autooptimiser_out.pto", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }();
  ok &= expect(previous_project == after_degenerate, "degenerate remaps must preserve the prior Hugin generation");
  const fs::path collapsed_optimizer = root / "collapsed-autooptimiser";
  for (const std::string fields :
       {"v0.198047105780453",
        "vnan",
        "v180",
        "v=9",
        "v108 d-5994.05661772679 e19950752.8660212",
        "v108 e19950752.8660212"}) {
    ok &= expect(
        write_tool(
            collapsed_optimizer,
            "'" + autooptimiser.string() +
                "' \"$@\"\n"
                "sed -i 's/ v108 / " +
                fields + " /' autooptimiser_out.pto\n"),
        "degenerate optimizer fixture must exist");
    ::setenv("HM_AUTOOPTIMISER", collapsed_optimizer.c_str(), 1);
    auto collapsed_options = options;
    bool alignment_accepted = false;
    bool canvas_started = false;
    collapsed_options.alignment_complete = [&] { alignment_accepted = true; };
    collapsed_options.progress = [&](const std::string& stage, const std::string&, const std::string&) {
      canvas_started |= stage == "canvas";
    };
    const auto collapsed = hm::stitching::HuginProject::Configure(root / "game", matches, collapsed_options);
    ok &= expect(
        absl::IsFailedPrecondition(collapsed) &&
            collapsed.message().find("Degenerate Hugin camera") != std::string::npos && !alignment_accepted &&
            !canvas_started && read_text_file(saved_state(root / "game") / "autooptimiser_out.pto") == previous_project,
        "collapsed camera FOV or lens center must permit fallback before rendering and preserve published artifacts");
  }
  ::setenv("HM_AUTOOPTIMISER", autooptimiser.c_str(), 1);
  ok &= expect(write_tool(nona, kNonaFilesLoop + "printf x > \"$file\"; done\n"), "invalid fake nona must be created");
  const auto invalid = hm::stitching::HuginProject::Configure(root / "game", matches, options);
  ok &= expect(!invalid.ok(), "undecodable Hugin remaps must be rejected before publication");
  const auto preserved_project = [&]() {
    std::ifstream input(saved_state(root / "game") / "autooptimiser_out.pto", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }();
  ok &= expect(previous_project == preserved_project, "failed Hugin validation must preserve the prior generation");
  ok &= expect(
      fs::file_size(saved_state(root / "game") / "mapping_0000.tif") > 1,
      "failed Hugin validation must not publish a corrupt TIFF");

  const std::vector<std::string> artifact_names = {
      "left.png",
      "right.png",
      "hm_project.pto",
      "autooptimiser_out.pto",
      "mapping_0000.tif",
      "mapping_0000_x.tif",
      "mapping_0000_y.tif",
      "mapping_0001.tif",
      "mapping_0001_x.tif",
      "mapping_0001_y.tif",
      "seam_file.png",
      "panorama.tif",
      "stitching_canvas_provenance",
  };
  const fs::path visible_user_directory = saved_state(root / "game") / "hstream-stitch-ABC123";
  fs::create_directories(visible_user_directory);
  std::ofstream(visible_user_directory / "notes.txt") << "operator-owned\n";
  const fs::path visible_user_file = saved_state(root / "game") / "hstream-stitch-DEF456";
  std::ofstream(visible_user_file) << "operator-owned\n";
  const fs::path visible_user_symlink = saved_state(root / "game") / "hstream-stitch-GHI789";
  fs::create_symlink(visible_user_file, visible_user_symlink);
  ok &= expect(
      hm::stitching::mark_transaction_recovery_pending(
          saved_state(root / "game"), hm::stitching::TransactionJournalKind::kStitch)
              .ok() &&
          hm::stitching::HuginProject::Recover(root / "game").ok() &&
          fs::exists(visible_user_directory / "notes.txt") && fs::is_regular_file(visible_user_file) &&
          fs::is_symlink(visible_user_symlink),
      "stitch recovery must ignore unauthenticated visible directory, file, and symlink prefix collisions");
  const auto write_legacy_transaction_fixture = [&](const fs::path& game, const fs::path& transaction) {
    fs::create_directories(transaction / "previous");
    std::ofstream manifest(transaction / "artifacts");
    for (const std::string& name : artifact_names) {
      manifest << name << '\n';
      std::ofstream(saved_state(game) / name) << "old-" << name << '\n';
      std::ofstream(transaction / "previous" / name) << "old-" << name << '\n';
    }
  };

  const fs::path ambiguous_root = root / "legacy-complete-unversioned";
  const fs::path ambiguous_transaction = saved_state(ambiguous_root) / ".hstream-stitch-ambiguous";
  fs::create_directories(ambiguous_root);
  write_legacy_transaction_fixture(ambiguous_root, ambiguous_transaction);
  {
    std::ofstream prior(ambiguous_transaction / "previous_artifacts");
    for (const std::string& name : artifact_names)
      prior << name << '\n';
  }
  std::ofstream(saved_state(ambiguous_root) / "mapping_0000.tif", std::ios::trunc) << "replacement\n";
  for (const char* state : {"PREPARED\n", "LEGACY_MIGRATE\n", "ROLLING_BACK\n"}) {
    std::ofstream(ambiguous_transaction / "state", std::ios::trunc) << state;
    const auto recovery = hm::stitching::HuginProject::Recover(ambiguous_root);
    ok &= expect(
        !recovery.ok() && fs::exists(ambiguous_transaction) &&
            read_text_file(saved_state(ambiguous_root) / "mapping_0000.tif") == "replacement\n",
        "an unversioned active journal must fail closed without restoring ambiguous backups");
  }
  fs::remove_all(ambiguous_root);

  const fs::path historical_backing_root = root / "historical-partial-backing";
  const fs::path historical_backing_transaction = saved_state(historical_backing_root) / ".hstream-stitch-backing";
  fs::create_directories(historical_backing_root);
  write_legacy_transaction_fixture(historical_backing_root, historical_backing_transaction);
  {
    std::ofstream prior(historical_backing_transaction / "previous_artifacts");
    for (const std::string& name : artifact_names)
      prior << name << '\n';
  }
  fs::remove(saved_state(historical_backing_root) / "hm_project.pto");
  fs::remove(historical_backing_transaction / "previous" / "mapping_0000.tif");
  std::ofstream(historical_backing_transaction / "previous" / "mapping_0000.tif") << "partial\n";
  std::ofstream(historical_backing_transaction / "previous" / ".mapping_0001.tif.hstream-partial") << "partial\n";
  std::ofstream(historical_backing_transaction / "journal_version") << "2\n";
  std::ofstream(historical_backing_transaction / "state") << "BACKING_UP\n";
  ::setenv("HM_TEST_STITCH_DISABLE_LINK_CLONE", "1", 1);
  const auto historical_backing_recovery = hm::stitching::HuginProject::Recover(historical_backing_root);
  ::unsetenv("HM_TEST_STITCH_DISABLE_LINK_CLONE");
  if (!historical_backing_recovery.ok())
    std::cerr << "historical BACKING_UP recovery: " << historical_backing_recovery << '\n';
  ok &= expect(
      historical_backing_recovery.ok() && !fs::exists(historical_backing_transaction) &&
          read_text_file(saved_state(historical_backing_root) / "hm_project.pto") == "old-hm_project.pto\n" &&
          read_text_file(saved_state(historical_backing_root) / "mapping_0000.tif") == "old-mapping_0000.tif\n",
      "historical BACKING_UP recovery must recreate suspect backups before restoring a missing root artifact");
  fs::remove_all(historical_backing_root);

  const fs::path oversized_restore_root = root / "oversized-restore-backup";
  const fs::path oversized_restore_transaction =
      saved_state(oversized_restore_root) / ".hstream-stitch-oversized-restore";
  fs::create_directories(oversized_restore_root);
  write_legacy_transaction_fixture(oversized_restore_root, oversized_restore_transaction);
  {
    std::ofstream prior(oversized_restore_transaction / "previous_artifacts");
    for (const std::string& name : artifact_names)
      prior << name << '\n';
  }
  std::ofstream(saved_state(oversized_restore_root) / "mapping_0000.tif", std::ios::trunc) << "replacement\n";
  const bool oversized_restore_created = ::truncate(
                                             (oversized_restore_transaction / "previous" / "mapping_0000.tif").c_str(),
                                             2LL * 1024LL * 1024LL * 1024LL + 1) == 0;
  std::ofstream(oversized_restore_transaction / "journal_version") << "2\n";
  std::ofstream(oversized_restore_transaction / "state") << "BACKED_UP\n";
  const auto oversized_restore_recovery = hm::stitching::HuginProject::Recover(oversized_restore_root);
  ok &= expect(
      oversized_restore_created && !oversized_restore_recovery.ok() && fs::exists(oversized_restore_transaction) &&
          read_text_file(saved_state(oversized_restore_root) / "mapping_0000.tif") == "replacement\n",
      "stitch recovery must reject an oversized backup before mutating replacement root artifacts");
  fs::remove_all(oversized_restore_root);

  const fs::path symlinked_transaction_root = root / "symlinked-transaction-root";
  const fs::path stitch_transaction_target = root / "stitch-transaction-symlink-target";
  const fs::path symlinked_stitch_transaction = saved_state(symlinked_transaction_root) / ".hstream-stitch-external";
  fs::create_directories(symlinked_transaction_root);
  fs::create_directories(stitch_transaction_target / "previous");
  std::ofstream(stitch_transaction_target / "previous" / "sentinel") << "preserved\n";
  std::ofstream(stitch_transaction_target / "journal_version") << "2\n";
  std::ofstream(stitch_transaction_target / "state") << "RESTORED\n";
  fs::create_directory_symlink(stitch_transaction_target, symlinked_stitch_transaction);
  const auto symlinked_transaction_recovery = hm::stitching::HuginProject::Recover(symlinked_transaction_root);
  ok &= expect(
      absl::IsFailedPrecondition(symlinked_transaction_recovery) &&
          fs::is_symlink(fs::symlink_status(symlinked_stitch_transaction)) &&
          read_text_file(stitch_transaction_target / "state") == "RESTORED\n" &&
          read_text_file(stitch_transaction_target / "previous" / "sentinel") == "preserved\n",
      "Hugin recovery must reject a symlinked transaction directory without mutating its external target");
  fs::remove_all(symlinked_transaction_root);
  fs::remove_all(stitch_transaction_target);

  const fs::path fifo_transaction_root = root / "fifo-transaction-root";
  const fs::path fifo_transaction = saved_state(fifo_transaction_root) / ".hstream-stitch-fifo";
  fs::create_directories(fifo_transaction);
  ok &= expect(::mkfifo((fifo_transaction / "state").c_str(), 0600) == 0, "FIFO stitch-state fixture must be created");
  const auto fifo_transaction_recovery = hm::stitching::HuginProject::Recover(fifo_transaction_root);
  ok &= expect(
      absl::IsFailedPrecondition(fifo_transaction_recovery) && fs::exists(fifo_transaction),
      "Hugin recovery must reject a FIFO state without blocking");
  fs::remove_all(fifo_transaction_root);

  const fs::path symlink_rollback_root = root / "symlinked-rollback-source";
  const fs::path symlink_rollback_transaction = saved_state(symlink_rollback_root) / ".hstream-stitch-backing";
  const fs::path rollback_symlink_target = root / "rollback-symlink-target.tif";
  fs::create_directories(symlink_rollback_root);
  write_legacy_transaction_fixture(symlink_rollback_root, symlink_rollback_transaction);
  {
    std::ofstream prior(symlink_rollback_transaction / "previous_artifacts");
    for (const std::string& name : artifact_names)
      prior << name << '\n';
  }
  fs::remove(saved_state(symlink_rollback_root) / "hm_project.pto");
  std::ofstream(rollback_symlink_target) << "outside-target\n";
  std::error_code rollback_symlink_error;
  fs::remove(saved_state(symlink_rollback_root) / "mapping_0000.tif", rollback_symlink_error);
  fs::create_symlink(
      rollback_symlink_target, saved_state(symlink_rollback_root) / "mapping_0000.tif", rollback_symlink_error);
  std::ofstream(symlink_rollback_transaction / "journal_version") << "2\n";
  std::ofstream(symlink_rollback_transaction / "state") << "BACKING_UP\n";
  const auto symlink_rollback_recovery = hm::stitching::HuginProject::Recover(symlink_rollback_root);
  ok &= expect(
      !rollback_symlink_error && absl::IsFailedPrecondition(symlink_rollback_recovery) &&
          fs::exists(symlink_rollback_transaction) &&
          fs::is_symlink(fs::symlink_status(saved_state(symlink_rollback_root) / "mapping_0000.tif")) &&
          read_text_file(rollback_symlink_target) == "outside-target\n",
      "rollback recovery must reject a symlinked root artifact without following or backing up its target");
  fs::remove_all(symlink_rollback_root);
  fs::remove(rollback_symlink_target);

  const fs::path consumed_root = root / "legacy-consumed-rollback";
  const fs::path consumed_transaction = saved_state(consumed_root) / ".hstream-stitch-consumed";
  fs::create_directories(consumed_root);
  write_legacy_transaction_fixture(consumed_root, consumed_transaction);
  fs::remove(consumed_transaction / "previous" / "hm_project.pto");
  std::ofstream(consumed_transaction / "state") << "PREPARED\n";
  const auto consumed_recovery = hm::stitching::HuginProject::Recover(consumed_root);
  ok &= expect(
      !consumed_recovery.ok() && fs::exists(consumed_transaction) &&
          read_text_file(saved_state(consumed_root) / "hm_project.pto") == "old-hm_project.pto\n",
      "legacy PREPARED recovery must fail closed when a backup may already have been consumed");
  fs::remove_all(consumed_root);

  const fs::path root_inclusive = root / "legacy-root-inclusive-manifest";
  const fs::path root_inclusive_transaction = saved_state(root_inclusive) / ".hstream-stitch-root-inclusive";
  fs::create_directories(root_inclusive);
  write_legacy_transaction_fixture(root_inclusive, root_inclusive_transaction);
  fs::remove(root_inclusive_transaction / "previous" / "stitching_canvas_provenance");
  std::ofstream(saved_state(root_inclusive) / "stitching_canvas_provenance", std::ios::trunc) << "replacement\n";
  {
    std::ofstream prior(root_inclusive_transaction / "previous_artifacts");
    for (const std::string& name : artifact_names)
      prior << name << '\n';
    std::ofstream(root_inclusive_transaction / "state") << "PREPARED\n";
  }
  const auto root_inclusive_recovery = hm::stitching::HuginProject::Recover(root_inclusive);
  ok &= expect(
      !root_inclusive_recovery.ok() && fs::exists(root_inclusive_transaction) &&
          read_text_file(saved_state(root_inclusive) / "stitching_canvas_provenance") == "replacement\n",
      "legacy PREPARED recovery must not promote a root-inclusive manifest into the old generation");
  fs::remove_all(root_inclusive);

  const fs::path torn_root = root / "legacy-torn-manifest";
  const fs::path torn_transaction = saved_state(torn_root) / ".hstream-stitch-torn";
  fs::create_directories(torn_root);
  write_legacy_transaction_fixture(torn_root, torn_transaction);
  std::ofstream(saved_state(torn_root) / "mapping_0000.tif", std::ios::trunc) << "replacement\n";
  std::ofstream(torn_transaction / "previous_artifacts", std::ios::trunc) << "mapping_000";
  std::ofstream(torn_transaction / "state") << "PREPARED\n";
  const auto torn_recovery = hm::stitching::HuginProject::Recover(torn_root);
  ok &= expect(
      !torn_recovery.ok() && fs::exists(torn_transaction) &&
          read_text_file(saved_state(torn_root) / "mapping_0000.tif") == "replacement\n",
      "an unversioned PREPARED journal with a torn manifest must fail closed");
  fs::remove_all(torn_root);

  const fs::path unsafe_root = root / "legacy-unsafe-rollback";
  const fs::path unsafe_transaction = saved_state(unsafe_root) / ".hstream-stitch-unsafe";
  fs::create_directories(unsafe_root);
  write_legacy_transaction_fixture(unsafe_root, unsafe_transaction);
  fs::remove(unsafe_transaction / "previous" / "hm_project.pto");
  std::ofstream(saved_state(unsafe_root) / "hm_project.pto", std::ios::trunc) << "replacement\n";
  {
    std::ofstream prior(unsafe_transaction / "previous_artifacts");
    for (const std::string& name : artifact_names)
      prior << name << '\n';
    std::ofstream(unsafe_transaction / "state") << "ROLLING_BACK\n";
  }
  const auto unsafe_recovery = hm::stitching::HuginProject::Recover(unsafe_root);
  ok &= expect(
      !unsafe_recovery.ok() && fs::exists(unsafe_transaction) &&
          read_text_file(saved_state(unsafe_root) / "hm_project.pto") == "replacement\n",
      "legacy ROLLING_BACK recovery must fail closed instead of accepting a mixed generation");
  fs::remove_all(unsafe_root);

  const fs::path torn_version_root = root / "torn-journal-version";
  const fs::path torn_version_transaction = saved_state(torn_version_root) / ".hstream-stitch-torn-version";
  fs::create_directories(torn_version_root);
  write_legacy_transaction_fixture(torn_version_root, torn_version_transaction);
  {
    std::ofstream prior(torn_version_transaction / "previous_artifacts");
    for (const std::string& name : artifact_names)
      prior << name << '\n';
  }
  std::ofstream(saved_state(torn_version_root) / "mapping_0000.tif", std::ios::trunc) << "replacement\n";
  std::ofstream(torn_version_transaction / "journal_version") << '2';
  std::ofstream(torn_version_transaction / "state") << "ROLLING_BACK\n";
  const auto torn_version_recovery = hm::stitching::HuginProject::Recover(torn_version_root);
  ok &= expect(
      !torn_version_recovery.ok() && fs::exists(torn_version_transaction) &&
          read_text_file(saved_state(torn_version_root) / "mapping_0000.tif") == "replacement\n",
      "a torn journal version must fail closed without consuming intact backups");
  fs::remove_all(torn_version_root);

  const fs::path oversized_manifest_root = root / "oversized-stitch-manifest";
  const fs::path oversized_manifest_transaction = saved_state(oversized_manifest_root) / ".hstream-stitch-oversized";
  fs::create_directories(oversized_manifest_transaction / "previous");
  std::ofstream(oversized_manifest_root / "sentinel") << "preserved\n";
  std::ofstream(oversized_manifest_transaction / "artifacts") << std::string(65537, 'x');
  std::ofstream(oversized_manifest_transaction / "journal_version") << "2\n";
  std::ofstream(oversized_manifest_transaction / "state") << "PREPARED\n";
  const auto oversized_manifest_recovery = hm::stitching::HuginProject::Recover(oversized_manifest_root);
  ok &= expect(
      !oversized_manifest_recovery.ok() && fs::exists(oversized_manifest_transaction) &&
          read_text_file(oversized_manifest_root / "sentinel") == "preserved\n",
      "an oversized stitch artifact manifest must fail before parsing or root mutation");
  fs::remove_all(oversized_manifest_root);

  const fs::path oversized_prior_root = root / "oversized-prior-manifest";
  const fs::path oversized_prior_transaction = saved_state(oversized_prior_root) / ".hstream-stitch-oversized-prior";
  fs::create_directories(oversized_prior_root);
  write_legacy_transaction_fixture(oversized_prior_root, oversized_prior_transaction);
  std::ofstream(oversized_prior_transaction / "previous_artifacts") << std::string(65537, 'x');
  std::ofstream(oversized_prior_transaction / "journal_version") << "2\n";
  std::ofstream(oversized_prior_transaction / "state") << "PREPARED\n";
  const auto oversized_prior_recovery = hm::stitching::HuginProject::Recover(oversized_prior_root);
  ok &= expect(
      !oversized_prior_recovery.ok() && fs::exists(oversized_prior_transaction) &&
          read_text_file(saved_state(oversized_prior_root) / "hm_project.pto") == "old-hm_project.pto\n",
      "an oversized prior-artifact manifest must fail before rollback mutation");
  fs::remove_all(oversized_prior_root);

  const fs::path provenance_path = saved_state(root / "game") / "stitching_canvas_provenance";
  const std::string valid_provenance = read_text_file(provenance_path);
  const auto valid_provenance_time = fs::last_write_time(provenance_path);
  std::ofstream(provenance_path, std::ios::binary | std::ios::trunc) << std::string(65537, 'x');
  fs::last_write_time(provenance_path, valid_provenance_time);
  auto oversized_provenance_lock = hm::stitching::HuginProject::RecoverAndLock(root / "game");
  ok &= expect(oversized_provenance_lock.ok(), "oversized canvas provenance fixture must lock");
  if (oversized_provenance_lock.ok()) {
    const auto parsed = hm::stitching::HuginProject::ReadCanvasProvenance(root / "game", **oversized_provenance_lock);
    const auto compatible = hm::stitching::check_canvas_constraint_locked(root / "game", 0);
    ok &= expect(
        !parsed.ok() && compatible.ok() && compatible->requires_regeneration,
        "oversized canvas provenance must be rejected by both parsers without an unbounded read");
  }
  if (oversized_provenance_lock.ok())
    oversized_provenance_lock->reset();
  std::ofstream(provenance_path, std::ios::binary | std::ios::trunc) << valid_provenance;
  fs::last_write_time(provenance_path, valid_provenance_time);

  const fs::path oversized_generation_root = root / "oversized-generation-artifact";
  std::error_code oversized_copy_error;
  fs::copy(
      root / "game",
      oversized_generation_root,
      fs::copy_options::recursive | fs::copy_options::copy_symlinks,
      oversized_copy_error);
  const int oversized_mapping =
      ::open((saved_state(oversized_generation_root) / "mapping_0000_x.tif").c_str(), O_WRONLY | O_CLOEXEC);
  const bool oversized_mapping_written = oversized_mapping >= 0 && ::ftruncate(oversized_mapping, (2LL << 30) + 1) == 0;
  if (oversized_mapping >= 0)
    ::close(oversized_mapping);
  auto oversized_generation_lock = hm::stitching::HuginProject::RecoverAndLock(oversized_generation_root);
  const auto oversized_generation = oversized_generation_lock.ok()
      ? hm::stitching::HuginProject::GenerationId(oversized_generation_root, **oversized_generation_lock)
      : absl::StatusOr<std::string>(oversized_generation_lock.status());
  ::setenv("HM_TEST_STITCH_DISABLE_LINK_CLONE", "1", 1);
  const absl::Status oversized_rollback = hm::stitching::clone_or_copy_stitch_rollback_file(
      saved_state(oversized_generation_root) / "mapping_0000_x.tif",
      oversized_generation_root / "rollback-mapping.tif");
  ::unsetenv("HM_TEST_STITCH_DISABLE_LINK_CLONE");
  ok &= expect(
      !oversized_copy_error && oversized_mapping_written && absl::IsResourceExhausted(oversized_generation.status()) &&
          absl::IsFailedPrecondition(oversized_rollback) &&
          !fs::exists(oversized_generation_root / "rollback-mapping.tif"),
      "generation fingerprinting and rollback must reject oversized sparse TIFFs before reading their payload");
  if (oversized_generation_lock.ok())
    oversized_generation_lock->reset();
  fs::remove_all(oversized_generation_root);

  const fs::path padded_generation_root = root / "padded-generation-artifact";
  std::error_code padded_copy_error;
  fs::copy(
      root / "game",
      padded_generation_root,
      fs::copy_options::recursive | fs::copy_options::copy_symlinks,
      padded_copy_error);
  const bool padded_mapping_written = !padded_copy_error &&
      ::truncate((saved_state(padded_generation_root) / "mapping_0000_x.tif").c_str(), 32LL << 20) == 0;
  auto padded_generation_lock = hm::stitching::HuginProject::RecoverAndLock(padded_generation_root);
  const auto padded_bounds = padded_generation_lock.ok()
      ? hm::stitching::validate_stitch_generation_artifact_bounds_locked(padded_generation_root)
      : padded_generation_lock.status();
  const auto padded_generation = padded_generation_lock.ok()
      ? hm::stitching::HuginProject::GenerationId(padded_generation_root, **padded_generation_lock)
      : absl::StatusOr<std::string>(padded_generation_lock.status());
  ok &= expect(
      padded_mapping_written && padded_bounds.ok() && padded_generation.ok(),
      "TIFF validation must accept valid files above the removed payload-relative ceiling");
  if (padded_generation_lock.ok())
    padded_generation_lock->reset();
  fs::remove_all(padded_generation_root);

  const fs::path over_dimension_generation_root = root / "over-dimension-generation-artifact";
  std::error_code over_dimension_copy_error;
  fs::copy(
      root / "game",
      over_dimension_generation_root,
      fs::copy_options::recursive | fs::copy_options::copy_symlinks,
      over_dimension_copy_error);
  const bool over_dimension_mapping_written = !over_dimension_copy_error &&
      write_spatial_tiff_tags(saved_state(over_dimension_generation_root) / "mapping_0000_x.tif", 65537, 1, 0.0f, 1.0f);
  auto over_dimension_generation_lock = hm::stitching::HuginProject::RecoverAndLock(over_dimension_generation_root);
  const auto over_dimension_generation = over_dimension_generation_lock.ok()
      ? hm::stitching::HuginProject::GenerationId(over_dimension_generation_root, **over_dimension_generation_lock)
      : absl::StatusOr<std::string>(over_dimension_generation_lock.status());
  ok &= expect(
      over_dimension_mapping_written && absl::IsResourceExhausted(over_dimension_generation.status()),
      "generation fingerprinting must preserve fatal TIFF dimension-limit failures");
  if (over_dimension_generation_lock.ok())
    over_dimension_generation_lock->reset();
  fs::remove_all(over_dimension_generation_root);

  const fs::path growing_rollback_root = root / "growing-rollback-source";
  fs::create_directories(growing_rollback_root);
  const fs::path growing_source = growing_rollback_root / "source.bin";
  const fs::path growing_destination = growing_rollback_root / "rollback.bin";
  std::ofstream(growing_source, std::ios::binary | std::ios::trunc) << std::string(64 * 1024, 'a');
  absl::Status growing_rollback_status;
  ::setenv("HM_TEST_ROLLBACK_PRE_COPY_DELAY_MS", "100", 1);
  std::thread growing_rollback([&]() {
    growing_rollback_status = hm::stitching::snapshot_regular_file_for_rollback(
        growing_source, growing_destination, /*force_portable_fallback=*/true, 1024 * 1024);
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(25));
  const bool rollback_source_grew = ::truncate(growing_source.c_str(), 2LL * 1024LL * 1024LL) == 0;
  growing_rollback.join();
  ::unsetenv("HM_TEST_ROLLBACK_PRE_COPY_DELAY_MS");
  ok &= expect(
      rollback_source_grew && absl::IsAborted(growing_rollback_status) && !fs::exists(growing_destination),
      "portable rollback snapshots must reject concurrent growth without publishing the copied prefix");
  fs::remove_all(growing_rollback_root);

  const std::string portable_metadata = generation_stat_identity(root / "game", true);
  const std::string adopted_v1_generation = "adopted-v1-generation\n";
  std::ofstream(saved_state(root / "game") / "stitching_generation_id", std::ios::binary | std::ios::trunc)
      << "version=1\nlegacy-size=" << adopted_v1_generation.size() << "\nmetadata-size=" << portable_metadata.size()
      << '\n'
      << adopted_v1_generation << portable_metadata;
  auto v1_lock = hm::stitching::HuginProject::RecoverAndLock(root / "game");
  ok &= expect(v1_lock.ok(), "version-1 Hugin generation fixture must lock");
  if (v1_lock.ok()) {
    ::setenv("HM_TEST_STITCH_FCHMOD_UNSUPPORTED", "1", 1);
    const auto first = hm::stitching::HuginProject::GenerationId(root / "game", **v1_lock);
    ::unsetenv("HM_TEST_STITCH_FCHMOD_UNSUPPORTED");
    const auto second = hm::stitching::HuginProject::GenerationId(root / "game", **v1_lock);
    ok &= expect(
        first.ok() && second.ok() && *first == adopted_v1_generation && *second == adopted_v1_generation &&
            read_text_file(saved_state(root / "game") / "stitching_generation_id").rfind("version=3\n", 0) == 0,
        "version-1 generation identities must upgrade atomically without changing their effective generation");
  }
  if (v1_lock.ok())
    v1_lock->reset();

  const std::string token_v1_identity =
      "version=1\ntoken=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n";
  const std::string token_v1_generation =
      "hstream-stitch-generation-v1\nidentity-bytes=" + std::to_string(token_v1_identity.size()) + '\n' +
      token_v1_identity + "metadata-bytes=" + std::to_string(portable_metadata.size()) + '\n' + portable_metadata;
  std::ofstream(saved_state(root / "game") / "stitching_generation_id", std::ios::binary | std::ios::trunc)
      << token_v1_identity;
  auto token_v1_lock = hm::stitching::HuginProject::RecoverAndLock(root / "game");
  ok &= expect(token_v1_lock.ok(), "token-based version-1 Hugin generation fixture must lock");
  if (token_v1_lock.ok()) {
    const auto generation = hm::stitching::HuginProject::GenerationId(root / "game", **token_v1_lock);
    ok &= expect(
        generation.ok() && *generation == token_v1_generation &&
            read_text_file(saved_state(root / "game") / "stitching_generation_id").rfind("version=3\n", 0) == 0,
        "token-based version-1 identities must preserve their previous effective generation during upgrade");
  }
  if (token_v1_lock.ok())
    token_v1_lock->reset();

  const std::string current_bindings = generation_stat_identity(root / "game", false);
  const std::string preserved_v2_generation = "preserved-v2-generation\n";
  std::ofstream(saved_state(root / "game") / "stitching_generation_id", std::ios::binary | std::ios::trunc)
      << "version=2\nlogical-size=" << preserved_v2_generation.size() << "\nbindings-size=" << current_bindings.size()
      << '\n'
      << preserved_v2_generation << current_bindings;
  auto v2_lock = hm::stitching::HuginProject::RecoverAndLock(root / "game");
  ok &= expect(v2_lock.ok(), "version-2 Hugin generation fixture must lock");
  if (v2_lock.ok()) {
    const auto generation = hm::stitching::HuginProject::GenerationId(root / "game", **v2_lock);
    ok &= expect(
        generation.ok() && *generation == preserved_v2_generation &&
            read_text_file(saved_state(root / "game") / "stitching_generation_id").rfind("version=3\n", 0) == 0,
        "version-2 generation identities must upgrade without changing their effective generation");
  }
  if (v2_lock.ok())
    v2_lock->reset();

  ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
  auto weak_v3_lock = hm::stitching::HuginProject::RecoverAndLock(root / "game");
  const auto weak_v3_generation = weak_v3_lock.ok()
      ? hm::stitching::HuginProject::GenerationId(root / "game", **weak_v3_lock)
      : absl::StatusOr<std::string>(weak_v3_lock.status());
  if (weak_v3_lock.ok())
    weak_v3_lock->reset();
  const bool weak_v3_child_matches =
      weak_v3_generation.ok() && generation_matches_in_child(root / "game", *weak_v3_generation);
  ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
  ok &= expect(
      weak_v3_generation.ok() && *weak_v3_generation == preserved_v2_generation && weak_v3_child_matches &&
          read_text_file(saved_state(root / "game") / "stitching_generation_id").rfind("version=3\n", 0) == 0,
      "version-3 generations on weak filesystems must remain content-stable across processes");

  const fs::path replacement_root = root / "same-metadata-replacement";
  fs::create_directories(replacement_root);
  for (const std::string& name : artifact_names) {
    if (fs::is_regular_file(saved_state(root / "game") / name))
      fs::copy_file(saved_state(root / "game") / name, saved_state(replacement_root) / name);
  }
  fs::copy_file(
      saved_state(root / "game") / "stitching_generation_id",
      saved_state(replacement_root) / "stitching_generation_id");
  auto replacement_lock = hm::stitching::HuginProject::RecoverAndLock(replacement_root);
  ok &= expect(replacement_lock.ok(), "same-metadata replacement fixture must lock");
  if (replacement_lock.ok()) {
    const auto before = hm::stitching::HuginProject::GenerationId(replacement_root, **replacement_lock);

    const fs::path unreliable_root = root / "unreliable-metadata-replacement";
    fs::create_directories(unreliable_root);
    for (const std::string& name : artifact_names) {
      if (fs::is_regular_file(saved_state(replacement_root) / name))
        fs::copy_file(saved_state(replacement_root) / name, saved_state(unreliable_root) / name);
    }
    fs::copy_file(
        saved_state(replacement_root) / "stitching_generation_id",
        saved_state(unreliable_root) / "stitching_generation_id");
    auto unreliable_lock = hm::stitching::HuginProject::RecoverAndLock(unreliable_root);
    ok &= expect(unreliable_lock.ok(), "unreliable-metadata generation fixture must lock");
    if (unreliable_lock.ok()) {
      const auto unreliable_before = hm::stitching::HuginProject::GenerationId(unreliable_root, **unreliable_lock);
      const std::string old_bindings = generation_stat_identity(unreliable_root, false);
      const fs::path unreliable_target = saved_state(unreliable_root) / "hm_project.pto";
      struct stat unreliable_metadata{};
      const bool unreliable_metadata_read = ::stat(unreliable_target.c_str(), &unreliable_metadata) == 0;
      std::fstream changed_file(unreliable_target, std::ios::in | std::ios::out | std::ios::binary);
      char first_byte = '\0';
      changed_file.read(&first_byte, 1);
      changed_file.seekp(0);
      first_byte = first_byte == 'x' ? 'y' : 'x';
      changed_file.write(&first_byte, 1);
      changed_file.close();
      timespec unreliable_times[2] = {};
      unreliable_times[0].tv_nsec = UTIME_OMIT;
      unreliable_times[1] = unreliable_metadata.st_mtim;
      const bool unreliable_timestamp_preserved =
          unreliable_metadata_read && ::utimensat(AT_FDCWD, unreliable_target.c_str(), unreliable_times, 0) == 0;
      const std::string new_bindings = generation_stat_identity(unreliable_root, false);
      std::string forged_identity = read_text_file(saved_state(unreliable_root) / "stitching_generation_id");
      const size_t binding_offset = forged_identity.find(old_bindings);
      const std::string old_size = "bindings-size=" + std::to_string(old_bindings.size());
      const size_t size_offset = forged_identity.find(old_size);
      const bool identity_forgeable = binding_offset != std::string::npos && size_offset != std::string::npos;
      if (identity_forgeable) {
        forged_identity.replace(binding_offset, old_bindings.size(), new_bindings);
        forged_identity.replace(size_offset, old_size.size(), "bindings-size=" + std::to_string(new_bindings.size()));
        std::ofstream(saved_state(unreliable_root) / "stitching_generation_id", std::ios::binary | std::ios::trunc)
            << forged_identity;
      }
      ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
      const auto unreliable_after = hm::stitching::HuginProject::GenerationId(unreliable_root, **unreliable_lock);
      const auto unreliable_repeat = hm::stitching::HuginProject::GenerationId(unreliable_root, **unreliable_lock);
      ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
      ok &= expect(
          unreliable_before.ok() && unreliable_timestamp_preserved && identity_forgeable && unreliable_after.ok() &&
              unreliable_repeat.ok() && *unreliable_after != *unreliable_before &&
              *unreliable_repeat == *unreliable_after,
          "unreliable filesystems must use a stable content-verified generation instead of trusting artifact metadata");
    }
    if (unreliable_lock.ok())
      unreliable_lock->reset();
    fs::remove_all(unreliable_root);

    const fs::path target = saved_state(replacement_root) / "hm_project.pto";
    struct stat metadata{};
    const std::string original = read_text_file(target);
    std::string changed = original;
    if (!changed.empty())
      changed.front() = changed.front() == 'x' ? 'y' : 'x';
    const fs::path temporary = replacement_root / "hm_project.replacement";
    std::ofstream(temporary, std::ios::binary) << changed;
    const bool metadata_read = ::stat(target.c_str(), &metadata) == 0;
    timespec times[2] = {};
    times[0].tv_nsec = UTIME_OMIT;
    times[1] = metadata.st_mtim;
    const bool timestamp_preserved = metadata_read && ::utimensat(AT_FDCWD, temporary.c_str(), times, 0) == 0;
    std::error_code replace_error;
    fs::rename(temporary, target, replace_error);
    const auto rebound =
        hm::stitching::rebind_stitch_generation_artifact(replacement_root, saved_state(replacement_root));
    const auto after = hm::stitching::HuginProject::GenerationId(replacement_root, **replacement_lock);
    ok &= expect(
        before.ok() && *before == preserved_v2_generation && !original.empty() && changed.size() == original.size() &&
            timestamp_preserved && !replace_error && rebound.ok() && after.ok() && *after != *before,
        "rebinding must not certify a same-size same-mtime replacement under the old logical generation");
  }
  if (replacement_lock.ok())
    replacement_lock->reset();
  fs::remove_all(replacement_root);

  const fs::path unreadable_root = root / "unreadable-stitch-backups";
  const fs::path unreadable_transaction = saved_state(unreadable_root) / ".hstream-stitch-unreadable";
  fs::create_directories(unreadable_root);
  write_legacy_transaction_fixture(unreadable_root, unreadable_transaction);
  {
    std::ofstream prior(unreadable_transaction / "previous_artifacts");
    for (const std::string& name : artifact_names)
      prior << name << '\n';
  }
  std::ofstream(unreadable_transaction / "journal_version") << "2\n";
  std::ofstream(unreadable_transaction / "state") << "PREPARED\n";
  fs::permissions(unreadable_transaction / "previous", fs::perms::owner_exec, fs::perm_options::replace);
  const auto unreadable_recovery = hm::stitching::HuginProject::Recover(unreadable_root);
  ok &= expect(
      !unreadable_recovery.ok() && fs::exists(unreadable_transaction) &&
          read_text_file(saved_state(unreadable_root) / "hm_project.pto") == "old-hm_project.pto\n",
      "failed backup directory enumeration must preserve the journal and root generation");
  fs::permissions(unreadable_transaction / "previous", fs::perms::owner_all, fs::perm_options::replace);
  fs::remove_all(unreadable_root);

  const fs::path unreadable_journal_root = root / "unreadable-stitch-journal-root";
  const fs::path unreadable_journal = saved_state(unreadable_journal_root) / ".hstream-stitch-unreadable-root";
  fs::create_directories(unreadable_journal_root);
  write_legacy_transaction_fixture(unreadable_journal_root, unreadable_journal);
  std::ofstream(unreadable_journal / "state") << "PREPARED\n";
  fs::permissions(unreadable_journal_root, fs::perms::owner_write | fs::perms::owner_exec, fs::perm_options::replace);
  const auto unreadable_journal_recovery = hm::stitching::HuginProject::Recover(unreadable_journal_root);
  fs::permissions(unreadable_journal_root, fs::perms::owner_all, fs::perm_options::replace);
  ok &= expect(
      !unreadable_journal_recovery.ok() && fs::exists(unreadable_journal) &&
          read_text_file(saved_state(unreadable_journal_root) / "hm_project.pto") == "old-hm_project.pto\n",
      "failed journal directory enumeration must not skip a pending stitch transaction");
  fs::remove_all(unreadable_journal_root);

  const fs::path malformed = saved_state(root / "game") / ".hstream-stitch-malformed";
  fs::create_directories(malformed / "previous");
  std::ofstream(malformed / "state") << "PREPARE\n";
  const auto malformed_recovery = hm::stitching::HuginProject::Recover(root / "game");
  ok &= expect(!malformed_recovery.ok(), "unknown Hugin transaction state must fail closed");
  ok &= expect(fs::exists(malformed), "unknown Hugin transaction state must preserve its journal");
  ok &= expect(
      fs::is_regular_file(saved_state(root / "game") / "autooptimiser_out.pto"),
      "unknown Hugin transaction state must not touch the committed generation");
  fs::remove_all(malformed);

  const fs::path multiline = saved_state(root / "game") / ".hstream-stitch-multiline";
  fs::create_directories(multiline / "previous");
  std::ofstream(multiline / "state") << "PREPARED\n\nCOMMITTED\n";
  const auto multiline_recovery = hm::stitching::HuginProject::Recover(root / "game");
  ok &= expect(!multiline_recovery.ok(), "multiline Hugin transaction state must fail closed");
  ok &= expect(fs::exists(multiline), "multiline Hugin transaction state must preserve its journal");
  ok &= expect(
      fs::is_regular_file(saved_state(root / "game") / "autooptimiser_out.pto"),
      "multiline Hugin transaction state must not touch the committed generation");
  fs::remove_all(multiline);

  const fs::path nonregular = saved_state(root / "game") / ".hstream-stitch-nonregular";
  fs::create_directories(nonregular / "state");
  const auto nonregular_recovery = hm::stitching::HuginProject::Recover(root / "game");
  ok &= expect(!nonregular_recovery.ok(), "non-regular Hugin transaction state must fail closed");
  ok &= expect(fs::exists(nonregular), "non-regular Hugin transaction state must preserve its journal");
  fs::remove_all(nonregular);

  const fs::path unprepared = saved_state(root / "game") / ".hstream-stitch-unprepared";
  fs::create_directories(unprepared);
  std::ofstream(unprepared / "temporary") << "not published\n";
  ok &= expect(
      hm::stitching::HuginProject::Recover(root / "game").ok() && !fs::exists(unprepared),
      "unprepared Hugin staging without publication metadata must be cleaned");

  const fs::path committed = saved_state(root / "game") / ".hstream-stitch-committed";
  fs::create_directories(committed);
  std::ofstream(committed / "state") << "COMMITTED\n";
  ok &= expect(
      hm::stitching::HuginProject::Recover(root / "game").ok() && !fs::exists(committed),
      "committed Hugin journal must be cleaned without rollback");

  const fs::path rolled_back = saved_state(root / "game") / ".hstream-stitch-rolled-back";
  fs::create_directories(rolled_back / "previous");
  std::ofstream(rolled_back / "state") << "ROLLED_BACK\n";
  const auto project_before_rolled_back_cleanup = [&]() {
    std::ifstream input(saved_state(root / "game") / "autooptimiser_out.pto", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }();
  ok &= expect(
      hm::stitching::HuginProject::Recover(root / "game").ok() && !fs::exists(rolled_back),
      "rolled-back Hugin journal must be cleanup-only");
  const auto project_after_rolled_back_cleanup = [&]() {
    std::ifstream input(saved_state(root / "game") / "autooptimiser_out.pto", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }();
  ok &= expect(
      project_after_rolled_back_cleanup == project_before_rolled_back_cleanup,
      "rolled-back Hugin cleanup must not remove the restored generation");

  auto reader_lock = hm::stitching::HuginProject::RecoverAndLock(root / "game");
  ok &= expect(reader_lock.ok(), "Hugin reader must acquire the artifact lock");
  std::atomic<bool> second_reader_entered{false};
  std::atomic<bool> second_reader_ok{false};
  std::thread second_reader([&] {
    auto lock = hm::stitching::HuginProject::RecoverAndLock(root / "game");
    second_reader_ok = lock.ok();
    second_reader_entered = true;
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  ok &= expect(!second_reader_entered, "Hugin publication lock must remain held while a reader decodes artifacts");
  if (reader_lock.ok())
    reader_lock->reset();
  second_reader.join();
  ok &= expect(second_reader_entered && second_reader_ok, "waiting Hugin reader must proceed after lock release");
  bool staging_left_behind = false;
  for (const auto& entry : fs::directory_iterator(saved_state(root / "game"))) {
    if (entry.is_directory() && entry.path().filename().string().rfind("hstream-stitch-", 0) == 0 &&
        read_text_file(entry.path() / "journal_version") == "2\n") {
      staging_left_behind = true;
    }
  }
  ok &= expect(!staging_left_behind, "private Hugin staging directory must be cleaned");
  fs::remove_all(root);
  return ok ? 0 : 1;
}
