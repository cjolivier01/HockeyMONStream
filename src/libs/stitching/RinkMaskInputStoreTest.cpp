#include "hstream/src/libs/stitching/RinkMaskInputStore.h"

#include <openssl/evp.h>
#include <tiffio.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using namespace hm::stitching;
namespace {
std::filesystem::path saved_state(const std::filesystem::path& game) {
  const auto state = game / "_hockeymon";
  std::filesystem::create_directories(state);
  return state;
}
} // namespace

namespace {
bool expect(bool ok, const char* message) {
  if (!ok)
    std::cerr << "FAIL: " << message << '\n';
  return ok;
}

std::string read_bytes(const fs::path& path) {
  std::ifstream stream(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

std::string sha256_hex(const std::string& bytes) {
  unsigned char digest[EVP_MAX_MD_SIZE];
  unsigned int size = 0;
  EVP_Digest(bytes.data(), bytes.size(), digest, &size, EVP_sha256(), nullptr);
  static const char* const kHex = "0123456789abcdef";
  std::string text;
  for (unsigned int i = 0; i < size; ++i) {
    text += kHex[digest[i] >> 4];
    text += kHex[digest[i] & 15];
  }
  return text;
}

fs::path payload_path(const fs::path& game, const std::string& id) {
  return saved_state(game) / "rink-mask-input" / id / "input.tiff";
}

// A capture that failed or was cancelled keeps neither a bundle nor its staging.
bool store_is_empty(const fs::path& game) {
  const fs::path store = saved_state(game) / "rink-mask-input";
  return !fs::exists(store) || fs::is_empty(store);
}

RinkMaskInputReadRows rows_from(const std::vector<unsigned char>& pixels) {
  return [&pixels](uint32_t first, uint32_t rows, void* out, size_t row_bytes) {
    std::memcpy(out, pixels.data() + size_t(first) * row_bytes, size_t(rows) * row_bytes);
    return absl::OkStatus();
  };
}

absl::Status decodes_to(const RinkMaskInput& input, const std::vector<unsigned char>& pixels) {
  return ReadRinkMaskInputRows(input, [&](uint32_t y, const void* row, size_t bytes) {
    return std::memcmp(row, pixels.data() + size_t(y) * bytes, bytes) == 0 ? absl::OkStatus()
                                                                           : absl::DataLossError("changed pixels");
  });
}

// Deterministic bytes. `mask` keeps the low bits only, which leaves the rows
// compressible; 0xff makes them incompressible.
std::vector<unsigned char> noise(size_t bytes, unsigned char mask) {
  std::vector<unsigned char> values(bytes);
  uint32_t state = 0x2545f491u;
  for (unsigned char& value : values) {
    state = state * 1664525u + 1013904223u;
    value = static_cast<unsigned char>(state >> 24) & mask;
  }
  return values;
}

// The payload as released builds wrote it: libtiff's own encoder at its default
// level, a scanline at a time. Half-float inputs only.
bool write_scanline_tiff(const fs::path& path, uint32_t width, uint32_t height, const unsigned char* pixels) {
  TIFF* tiff = TIFFOpen(path.c_str(), "w");
  if (!tiff)
    return false;
  uint16_t extra = EXTRASAMPLE_UNASSALPHA;
  bool ok = TIFFSetField(tiff, TIFFTAG_IMAGEWIDTH, width) && TIFFSetField(tiff, TIFFTAG_IMAGELENGTH, height) &&
      TIFFSetField(tiff, TIFFTAG_SAMPLESPERPIXEL, 4) && TIFFSetField(tiff, TIFFTAG_BITSPERSAMPLE, 16) &&
      TIFFSetField(tiff, TIFFTAG_SAMPLEFORMAT, SAMPLEFORMAT_UINT) &&
      TIFFSetField(tiff, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG) &&
      TIFFSetField(tiff, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB) && TIFFSetField(tiff, TIFFTAG_EXTRASAMPLES, 1, &extra) &&
      TIFFSetField(tiff, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT) && TIFFSetField(tiff, TIFFTAG_ROWSPERSTRIP, 1) &&
      TIFFSetField(tiff, TIFFTAG_COMPRESSION, COMPRESSION_ADOBE_DEFLATE);
  std::vector<uint16_t> row(size_t(width) * 4);
  for (uint32_t y = 0; ok && y < height; ++y) {
    std::memcpy(row.data(), pixels + size_t(y) * width * 8, size_t(width) * 8);
    ok = TIFFWriteScanline(tiff, row.data(), y, 0) >= 0;
  }
  TIFFClose(tiff);
  return ok;
}

// TMPDIR can put this game on NFS, where the exclusive lock that finds an
// unleased bundle needs a writable descriptor and an open file cannot be unlinked.
// A local disk needs neither, and `bazel test` gives the test a local TMPDIR, so
// this case guards the NFS behaviour only when the built test is run by hand:
//   TMPDIR=<a directory on NFS> bazel-bin/src/libs/stitching/rink_mask_input_store_test
bool test_pruning(const RinkMaskInputLimits& limits) {
  std::string pattern = (fs::temp_directory_path() / "rink-mask-prune-test-XXXXXX").string();
  if (!::mkdtemp(pattern.data()))
    return false;
  const fs::path game = pattern;
  struct Cleanup {
    fs::path path;
    ~Cleanup() {
      std::error_code ignored;
      fs::remove_all(path, ignored);
    }
  } cleanup{game};
  std::ofstream(game / "left.mp4") << "left camera content";
  std::ofstream(game / "right.mp4") << "right camera content";
  RinkMaskInputDescription d;
  d.width = 9;
  d.height = 6;
  d.format = "rgba8";
  d.hugin_generation = "logical-hugin-generation";
  d.hugin_fingerprint = std::string(64, 'a');
  d.frame.selection = "-00:00:01";
  d.frame.sources = {{{game / "left.mp4", 12.5}, {game / "right.mp4", 13.5}}};
  const auto pixels = noise(size_t(d.width) * d.height * 4, 0x0f);
  // A different sampled position is a different manifest, so a different bundle.
  const auto publish = [&](uint64_t recording_time_ns) {
    d.frame.recording_time_ns = recording_time_ns;
    return PublishRinkMaskInput(game, d, limits, rows_from(pixels));
  };
  auto leased = publish(1000), obsolete = publish(2000), referenced = publish(3000);
  if (!expect(leased.ok() && obsolete.ok() && referenced.ok(), "publish three inputs to prune"))
    return false;
  const std::string leased_id = leased->id, obsolete_id = obsolete->id, referenced_id = referenced->id;
  const auto exists = [&](const std::string& id) { return fs::exists(saved_state(game) / "rink-mask-input" / id); };
  obsolete = absl::CancelledError("release lease");
  referenced = absl::CancelledError("release lease");
  bool ok = expect(
      PruneRinkMaskInputs(game, referenced_id).ok() && exists(leased_id) && !exists(obsolete_id) &&
          exists(referenced_id),
      "pruning removes an unleased obsolete bundle and keeps the leased and the referenced ones");
  leased = absl::CancelledError("release lease");
  ok &= expect(
      PruneRinkMaskInputs(game, referenced_id).ok() && !exists(leased_id) && exists(referenced_id) &&
          InspectRinkMaskInput(game, referenced_id, limits).ok(),
      "a bundle is pruned once its lease is released, and the referenced one stays readable");
  return ok;
}

// Bands, threads, limits and failures of the capture's encoder.
bool test_encoding(const fs::path& root, const RinkMaskInputLimits& limits) {
  bool ok = true;
  const fs::path cameras = root / "cameras";
  fs::create_directory(cameras);
  std::ofstream(cameras / "left.mp4") << "left camera content";
  std::ofstream(cameras / "right.mp4") << "right camera content";
  const auto new_game = [&](const char* name) {
    const fs::path game = root / name;
    fs::create_directory(game);
    return game;
  };
  RinkMaskInputDescription d;
  d.hugin_generation = "logical-hugin-generation";
  d.hugin_fingerprint = std::string(64, 'a');
  d.frame.selection = "-00:00:01";
  d.frame.recording_time_ns = 12345678900ULL;
  d.frame.sources = {{{cameras / "left.mp4", 12.5}, {cameras / "right.mp4", 13.5}}};

  // The layout every reader checks, and a payload from before this encoder.
  {
    d.width = 61;
    d.height = 47;
    d.format = "half4-bits";
    const auto pixels = noise(size_t(d.width) * d.height * 8, 0x1f);
    const fs::path game = new_game("layout");
    const auto current = PublishRinkMaskInput(game, d, limits, rows_from(pixels));
    ok &= expect(current.ok() && decodes_to(*current, pixels).ok(), "a published payload decodes to its pixels");
    if (current.ok()) {
      TIFF* tiff = TIFFOpen(payload_path(game, current->id).c_str(), "r");
      uint32_t rows_per_strip = 0;
      uint16_t compression = 0;
      ok &= expect(
          tiff && TIFFGetField(tiff, TIFFTAG_ROWSPERSTRIP, &rows_per_strip) && rows_per_strip == 1 &&
              TIFFGetField(tiff, TIFFTAG_COMPRESSION, &compression) && compression == COMPRESSION_ADOBE_DEFLATE &&
              TIFFNumberOfStrips(tiff) == d.height,
          "the payload keeps one Adobe Deflate strip per row");
      if (tiff)
        TIFFClose(tiff);
      // The same manifest around a scanline-written payload, as an older build left it.
      const fs::path store = saved_state(game) / "rink-mask-input";
      const fs::path scanline = store / "scanline.tiff";
      ok &= expect(write_scanline_tiff(scanline, d.width, d.height, pixels.data()), "write a scanline payload");
      const std::string old_payload = read_bytes(scanline);
      YAML::Node manifest = YAML::LoadFile((store / current->id / "manifest.yaml").string());
      manifest["payload"]["bytes"] = old_payload.size();
      manifest["payload"]["sha256"] = sha256_hex(old_payload);
      const std::string text = YAML::Dump(manifest) + "\n";
      const std::string old_id = sha256_hex(text);
      if (old_id == current->id) {
        fs::remove(scanline); // Both encoders wrote the same bytes: nothing older to read.
      } else {
        fs::create_directory(store / old_id);
        fs::rename(scanline, store / old_id / "input.tiff");
        std::ofstream(store / old_id / "manifest.yaml") << text;
        std::ofstream(store / old_id / ".rink-mask-input") << "hstream-rink-mask-input-v1\n";
        const auto old = InspectRinkMaskInput(game, old_id, limits);
        ok &= expect(
            old.ok() && old->file_bytes == old_payload.size() && decodes_to(*old, pixels).ok(),
            "a payload written a scanline at a time still inspects and decodes to the same pixels");
      }
    }
  }

  // Rows are compressed independently, so the bytes cannot depend on how many threads did it.
  {
    d.width = 96;
    d.height = 600;
    d.format = "rgba8";
    const auto pixels = noise(size_t(d.width) * d.height * 4, 0x07);
    const fs::path one_game = new_game("one-thread"), eight_game = new_game("eight-threads");
    ::setenv("HSTREAM_RINK_MASK_INPUT_THREADS", "1", 1);
    const auto one = PublishRinkMaskInput(one_game, d, limits, rows_from(pixels));
    ::setenv("HSTREAM_RINK_MASK_INPUT_THREADS", "8", 1);
    const auto eight = PublishRinkMaskInput(eight_game, d, limits, rows_from(pixels));
    ::unsetenv("HSTREAM_RINK_MASK_INPUT_THREADS");
    ok &= expect(
        one.ok() && eight.ok() && one->id == eight->id && !read_bytes(payload_path(one_game, one->id)).empty() &&
            read_bytes(payload_path(one_game, one->id)) == read_bytes(payload_path(eight_game, eight->id)) &&
            decodes_to(*eight, pixels).ok(),
        "one thread and eight write the same payload bytes");

    // Nor on the band: the diagnostic switch lowers it to seven of these rows,
    // which is how a pipeline test makes its small canvas arrive in several.
    std::vector<uint32_t> band_rows;
    const fs::path small_bands_game = new_game("small-bands");
    ::setenv("HSTREAM_RINK_MASK_INPUT_BAND_BYTES", std::to_string(7 * d.width * 4).c_str(), 1);
    const auto small_bands = PublishRinkMaskInput(
        small_bands_game, d, limits, [&](uint32_t first, uint32_t rows, void* out, size_t row_bytes) {
          band_rows.push_back(rows);
          return rows_from(pixels)(first, rows, out, row_bytes);
        });
    ::unsetenv("HSTREAM_RINK_MASK_INPUT_BAND_BYTES");
    ok &= expect(
        small_bands.ok() && one.ok() && small_bands->id == one->id && band_rows.size() == 86 &&
            band_rows.front() == 7 && band_rows.back() == 5 &&
            read_bytes(payload_path(small_bands_game, small_bands->id)) == read_bytes(payload_path(one_game, one->id)),
        "a lowered band delivers the rows in more calls and writes the same payload bytes");

    // Stop arrives after three strips of the only band have been written.
    int checks = 0;
    const fs::path stopped_game = new_game("stopped");
    const auto stopped = PublishRinkMaskInput(stopped_game, d, limits, rows_from(pixels), [&] { return ++checks > 5; });
    ok &= expect(
        absl::IsCancelled(stopped.status()) && store_is_empty(stopped_game),
        "a capture stopped mid-write leaves nothing");
  }

  // Incompressible rows meet the encoded-size limit before the file is complete.
  {
    d.width = 64;
    d.height = 64;
    d.format = "half4-bits";
    const auto pixels = noise(size_t(d.width) * d.height * 8, 0xff);
    const fs::path game = new_game("too-large");
    const auto too_large = PublishRinkMaskInput(game, d, {limits.max_raw_bytes, 8192}, rows_from(pixels));
    ok &= expect(
        absl::IsResourceExhausted(too_large.status()) && store_is_empty(game),
        "an encoded size over its limit fails and leaves nothing");
  }

  // A capture of pixels already retained returns the bundle that owns their id.
  // Publication hashed only the copy it staged, so the earlier payload is read
  // in full before it is leased: one changed byte of it refuses the capture.
  {
    d.width = 33;
    d.height = 21;
    d.format = "rgba8";
    const auto pixels = noise(size_t(d.width) * d.height * 4, 0x0f);
    const fs::path game = new_game("duplicate");
    auto first = PublishRinkMaskInput(game, d, limits, rows_from(pixels));
    const auto again = PublishRinkMaskInput(game, d, limits, rows_from(pixels));
    ok &= expect(
        first.ok() && again.ok() && again->id == first->id && decodes_to(*again, pixels).ok(),
        "an identical capture returns the bundle published before it");
    if (first.ok()) {
      const fs::path payload = payload_path(game, first->id);
      {
        // One byte in the middle of the strips; the size stays.
        std::fstream file(payload, std::ios::in | std::ios::out | std::ios::binary);
        const auto middle = static_cast<std::streamoff>(fs::file_size(payload) / 2);
        file.seekg(middle);
        const char byte = static_cast<char>(file.get());
        file.seekp(middle);
        file.put(static_cast<char>(byte ^ 0x55));
      }
      const auto damaged = PublishRinkMaskInput(game, d, limits, rows_from(pixels));
      bool only_the_bundle = true;
      for (const auto& entry : fs::directory_iterator(saved_state(game) / "rink-mask-input"))
        only_the_bundle &= entry.path().filename() == first->id;
      ok &= expect(
          absl::IsDataLoss(damaged.status()) && only_the_bundle,
          "a capture whose earlier bundle is damaged is refused and leaves no staging");
    }
  }

  // More than one band: 4096 rows of 16 KiB fill 64 MiB, and 37 more follow.
  // Row y is a ramp from y, so a misplaced band, strip or thread block shows.
  {
    d.width = 2048;
    d.height = 4096 + 37;
    d.format = "half4-bits";
    const auto ramp = [&](uint32_t y, void* out) {
      auto* samples = static_cast<uint16_t*>(out);
      for (uint32_t i = 0; i < d.width * 4; ++i)
        samples[i] = static_cast<uint16_t>(y * 7 + (i >> 5));
    };
    std::vector<std::pair<uint32_t, uint32_t>> bands;
    size_t largest_band = 0;
    const RinkMaskInputReadRows producer = [&](uint32_t first, uint32_t rows, void* out, size_t row_bytes) {
      bands.emplace_back(first, rows);
      largest_band = std::max(largest_band, size_t(rows) * row_bytes);
      for (uint32_t row = 0; row < rows; ++row)
        ramp(first + row, static_cast<unsigned char*>(out) + size_t(row) * row_bytes);
      return absl::OkStatus();
    };
    const fs::path game = new_game("bands");
    const auto banded = PublishRinkMaskInput(game, d, limits, producer);
    ok &= expect(
        banded.ok() && bands == std::vector<std::pair<uint32_t, uint32_t>>({{0, 4096}, {4096, 37}}) &&
            largest_band == 64u * 1024 * 1024,
        "rows arrive in order, a band of at most 64 MiB at a time");
    std::vector<uint16_t> expected(size_t(d.width) * 4);
    ok &= expect(
        banded.ok() &&
            ReadRinkMaskInputRows(
                *banded,
                [&](uint32_t y, const void* row, size_t bytes) {
                  ramp(y, expected.data());
                  return std::memcmp(row, expected.data(), bytes) == 0 ? absl::OkStatus()
                                                                       : absl::DataLossError("changed row");
                })
                .ok(),
        "an image of several bands round-trips exactly");
    // The first band is on disk when the second cannot be read.
    const fs::path failed_game = new_game("failed");
    const auto failed = PublishRinkMaskInput(
        failed_game, d, limits, [&](uint32_t first, uint32_t rows, void* out, size_t row_bytes) -> absl::Status {
          if (first != 0)
            return absl::UnavailableError("the frame went away");
          return producer(first, rows, out, row_bytes);
        });
    ok &= expect(
        absl::IsUnavailable(failed.status()) && store_is_empty(failed_game),
        "a capture whose source fails part way leaves nothing");
  }
  return ok;
}
} // namespace
int main() {
  char pattern[] = "/tmp/rink-mask-input-test-XXXXXX";
  const fs::path root = ::mkdtemp(pattern);
  struct Cleanup {
    fs::path path;
    ~Cleanup() {
      std::error_code e;
      fs::remove_all(path, e);
    }
  } cleanup{root};
  // TMPDIR can place the destination on NFS while the original game stays on local storage.
  std::string copy_pattern = (fs::temp_directory_path() / "rink-mask-copy-test-XXXXXX").string();
  if (!::mkdtemp(copy_pattern.data()))
    return 1;
  const fs::path copy = copy_pattern;
  Cleanup copy_cleanup{copy};
  const fs::path game = root / "game";
  fs::create_directory(game);
  std::ofstream(root / "physical-left.mp4") << "left camera content";
  fs::create_symlink(root / "physical-left.mp4", game / "left.mp4");
  std::ofstream(game / "right.mp4") << "right camera content";
  const RinkMaskInputLimits limits{2147483648ULL, 2214592512ULL};
  RinkMaskInputDescription d;
  d.width = 7;
  d.height = 5;
  d.format = "half4-bits";
  d.hugin_generation = "logical-hugin-generation";
  d.hugin_fingerprint = std::string(64, 'a');
  d.frame.selection = "-00:00:01";
  d.frame.recording_time_ns = 12345678900ULL;
  d.frame.sources = {{{game / "left.mp4", 12.5}, {game / "right.mp4", 13.5}}};
  // Includes signed zeros, subnormals, infinities and NaN payloads. A conversion
  // to float or 8-bit would lose bits and fail this round-trip.
  const uint16_t values[] = {0, 0x8000, 1, 0x3c01, 0x7c00, 0xfc00, 0x7e73, 0xffff};
  std::vector<uint16_t> pixels(d.width * d.height * 4);
  for (size_t i = 0; i < pixels.size(); ++i)
    pixels[i] = values[i % 8];
  auto reader = [&](uint32_t first, uint32_t rows, void* out, size_t row_bytes) {
    std::memcpy(out, pixels.data() + first * d.width * 4, rows * row_bytes);
    return absl::OkStatus();
  };
  auto published = PublishRinkMaskInput(game, d, limits, reader);
  if (!published.ok()) {
    std::cerr << published.status() << '\n';
    return 1;
  }
  bool ok = expect(CopyRinkMaskInput(game, copy, published->id, limits).ok(), "copy preserves immutable evidence");
  {
    const auto duplicate = PublishRinkMaskInput(copy, d, limits, reader);
    ok &= expect(duplicate.ok() && duplicate->id == published->id, "duplicate publication reuses immutable input");
    const auto inventory = YAML::LoadFile((saved_state(copy) / "manifest.json").string());
    bool inventory_current = true;
    for (const auto& entry : inventory["files"]) {
      const auto relative = entry["path"].as<std::string>();
      inventory_current &= fs::exists(copy / relative) && relative.find(".pending-") == std::string::npos;
    }
    ok &= expect(inventory_current, "duplicate input publication must not retain retired staging in its inventory");
  }
  auto compare = [&](const RinkMaskInput& input) {
    return ReadRinkMaskInputRows(input, [&](uint32_t y, const void* row, size_t bytes) {
      return std::memcmp(row, pixels.data() + y * d.width * 4, bytes) == 0 ? absl::OkStatus()
                                                                           : absl::DataLossError("changed half bits");
    });
  };
  ok &= expect(compare(*published).ok(), "symlink source aliases capture and all half encodings round-trip exactly");
  ok &= expect(CopyRinkMaskInput(game, copy, published->id, limits).ok(), "duplicate copy reuses immutable input");
  YAML::Node selected;
  selected["stitching"]["rink_mask_input"]["max_raw_bytes"] = limits.max_raw_bytes;
  selected["stitching"]["rink_mask_input"]["max_file_bytes"] = limits.max_file_bytes;
  selected["stitching"]["rink_mask_frame_time"] = d.frame.selection;
  selected["rink"]["mask_frame"]["input_id"] = published->id;
  selected["rink"]["mask_frame"]["selection"] = d.frame.selection;
  selected["rink"]["mask_frame"]["recording_time_ns"] = *d.frame.recording_time_ns;
  for (const auto& source : d.frame.sources) {
    YAML::Node item;
    item["video"] = source.video.string();
    item["seconds"] = source.seconds;
    selected["rink"]["mask_frame"]["sources"].push_back(item);
  }
  int cancellation_checks = 0;
  auto stopped_load =
      LoadRinkMaskInputForConfig(game, selected, d.hugin_generation, d.hugin_fingerprint, d.width, d.height, [&] {
        return ++cancellation_checks > 1;
      });
  ok &= expect(
      absl::IsCancelled(stopped_load.status()) && cancellation_checks == 2,
      "active cancellation reaches the retained-input checksum loop");
  fs::remove(game / "left.mp4");
  fs::remove(game / "right.mp4");
  auto copied = InspectRinkMaskInput(copy, published->id, limits);
  ok &= expect(copied.ok() && compare(*copied).ok(), "new inodes and absent original source paths remain valid");
  ok &= expect(
      copied.ok() && copied->description.frame.sources[0].video == d.frame.sources[0].video &&
          copied->description.frame.recording_time_ns == d.frame.recording_time_ns,
      "copy preserves original provenance");
  ok &= expect(!InspectRinkMaskInput(copy, "../escape", limits).ok(), "invalid reference rejected");
  ok &= expect(!InspectRinkMaskInput(copy, published->id, {1, limits.max_file_bytes}).ok(), "raw byte bound enforced");
  ok &=
      expect(!InspectRinkMaskInput(copy, published->id, {limits.max_raw_bytes, 1}).ok(), "encoded byte bound enforced");
  ok &= expect(
      absl::IsCancelled(ReadRinkMaskInputRows(
          *published, [](uint32_t, const void*, size_t) { return absl::OkStatus(); }, [] { return true; })),
      "decode cancellation honored");
  ok &= expect(
      absl::IsCancelled(PublishRinkMaskInput(game, d, limits, reader, [] { return true; }).status()),
      "capture cancellation does not publish");
  auto oversized = d;
  oversized.width = 65537;
  ok &= expect(!PublishRinkMaskInput(game, oversized, limits, reader).ok(), "existing native geometry limit enforced");
  ok &= expect(
      PruneRinkMaskInputs(game, "").ok() && fs::exists(saved_state(game) / "rink-mask-input" / published->id),
      "in-flight lease protects a candidate from pruning");
  const std::string id = published->id;
  published = absl::CancelledError("release lease");
  ok &= expect(
      PruneRinkMaskInputs(game, "").ok() && !fs::exists(saved_state(game) / "rink-mask-input" / id),
      "unreferenced unleased evidence is pruned");
  // A same-size mutation must fail checksum validation before any row is consumed.
  const fs::path payload = saved_state(copy) / "rink-mask-input" / id / "input.tiff";
  {
    std::fstream file(payload, std::ios::in | std::ios::out | std::ios::binary);
    file.seekp(16);
    file.put('!');
  }
  ok &= expect(!InspectRinkMaskInput(copy, id, limits).ok(), "corrupt encoded bytes rejected");
  fs::resize_file(payload, 12);
  ok &= expect(!InspectRinkMaskInput(copy, id, limits).ok(), "truncated input rejected");
  fs::remove(payload);
  fs::create_symlink("/dev/zero", payload);
  ok &= expect(!InspectRinkMaskInput(copy, id, limits).ok(), "payload symlink rejected without following it");
  YAML::Node config;
  config["stitching"]["rink_mask_input"]["max_raw_bytes"] = limits.max_raw_bytes;
  config["stitching"]["rink_mask_input"]["max_file_bytes"] = limits.max_file_bytes;
  auto configured = ReadRinkMaskInputLimits(config);
  ok &=
      expect(configured.ok() && configured->max_raw_bytes == limits.max_raw_bytes, "explicit effective limits resolve");
  config["stitching"]["rink_mask_input"]["max_file_bytes"] = 0;
  ok &= expect(!ReadRinkMaskInputLimits(config).ok(), "invalid effective limit fails");
  ok &= test_encoding(root, limits);
  ok &= test_pruning(limits);
  return ok ? 0 : 1;
}
