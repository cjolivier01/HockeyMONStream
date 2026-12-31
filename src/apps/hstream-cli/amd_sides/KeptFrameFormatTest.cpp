// The format of the frame a game's rink mask keeps, from the frame's manifest (KeptFrameFormat.h), on frames
// the stitching library's own store publishes: both formats; the states this reader shares with the library's,
// each in the library's own words and by both readers (a name that is no reference, no store, no bundle, a
// manifest that is not its name's, another version, a format the store does not know, a length of nought, a
// payload of another length); a manifest with no format and no payload beside the manifest, in this reader's
// words; and what this reader does not see, a payload whose bytes changed under their length. No launch and
// no GPU.
// docs/gpu-backend-one-application-plan.md, unit 30k.
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <string>
#include <tuple>
#include <vector>

#include "hstream/src/libs/stitching/RinkMaskInputStore.h"
#include "src/apps/hstream-cli/amd_sides/KeptFrameFormat.h"

namespace {
namespace fs = std::filesystem;
namespace amd = hm::application::amd;

int failures = 0;
int checks = 0;

void Expect(bool held, const std::string& what) {
  ++checks;
  if (!held) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

const hm::stitching::RinkMaskInputLimits kLimits{1 << 20, 1 << 20};

// A frame published into `game` by the store's own writer; its name.
std::string Publish(const fs::path& game, const std::string& format, const std::string& generation) {
  hm::stitching::RinkMaskInputDescription description;
  description.width = 4;
  description.height = 2;
  description.format = format;
  description.hugin_generation = generation;
  description.hugin_fingerprint = std::string(64, 'a');
  description.frame.selection = "-00:00:01";
  description.frame.recording_time_ns = 1000;
  description.frame.sources[0] = {game / "left.mp4", 0.1};
  description.frame.sources[1] = {game / "right.mp4", 0.1};
  const auto kept = hm::stitching::PublishRinkMaskInput(
      game, description, kLimits, [](uint32_t, uint32_t count, void* pixels, size_t row_bytes) {
        std::fill_n(static_cast<unsigned char*>(pixels), size_t(count) * row_bytes, 7);
        return absl::OkStatus();
      });
  if (!kept.ok()) {
    std::cout << "FAILED: the store publishes the test's frame: " << kept.status().ToString() << std::endl;
    std::exit(1);
  }
  return kept->id;
}

// A new game with the two files a kept frame's record names.
fs::path Game(const fs::path& root, const std::string& name) {
  const fs::path game = root / name;
  fs::create_directories(game);
  for (const char* camera : {"left.mp4", "right.mp4"})
    std::ofstream(game / camera) << "camera";
  return game;
}

fs::path Bundle(const fs::path& game, const std::string& id) {
  return game / "_hockeymon" / "rink-mask-input" / id;
}

std::string Read(const fs::path& file) {
  std::ifstream stream(file, std::ios::binary);
  return {std::istreambuf_iterator<char>(stream), {}};
}

void Write(const fs::path& file, const std::string& text) {
  fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write);
  std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
}

// Every path below a game with its size and its time of change: what a reader that writes nothing leaves.
std::map<std::string, std::string> Listing(const fs::path& game) {
  std::map<std::string, std::string> found;
  for (const auto& entry : fs::recursive_directory_iterator(game)) {
    struct stat status{};
    ::lstat(entry.path().c_str(), &status);
    found[entry.path().lexically_relative(game).string()] = std::to_string(status.st_size) + "/" +
        std::to_string(status.st_mtim.tv_sec) + "." + std::to_string(status.st_mtim.tv_nsec) + "/" +
        std::to_string(status.st_mode);
  }
  return found;
}

// The SHA-256 of a file, by the system's own tool: the name a store gives a manifest of that text.
std::string NameOf(const fs::path& file) {
  std::string name;
  if (FILE* pipe = ::popen(("sha256sum " + file.string()).c_str(), "r")) {
    char digits[65] = {};
    if (std::fread(digits, 1, 64, pipe) == 64)
      name = digits;
    ::pclose(pipe);
  }
  return name;
}

// What this reader says and what the library's own says, for one state.
struct Said {
  std::string mine;
  std::string library;
};
Said Both(const fs::path& game, const std::string& id) {
  const auto mine = amd::KeptFrameFormat(game, id);
  const auto library = hm::stitching::InspectRinkMaskInput(game, id, kLimits);
  return {
      mine.ok() ? "format " + *mine : std::string(mine.status().message()),
      library.ok() ? "format " + library->description.format : std::string(library.status().message())};
}

void TheTwoFormats(const fs::path& root) {
  const fs::path game = Game(root, "formats");
  const std::string eight = Publish(game, "rgba8", "generation-eight");
  const std::string ten = Publish(game, "half4-bits", "generation-ten");
  Expect(eight != ten, "the two frames have two names");
  const auto before = Listing(game);
  for (const auto& [id, format] : std::map<std::string, std::string>{{eight, "rgba8"}, {ten, "half4-bits"}}) {
    const Said said = Both(game, id);
    Expect(
        said.mine == "format " + format, "a frame published as " + format + " reads as " + format + ": " + said.mine);
    Expect(said.mine == said.library, "and the library's reader says the same of it: " + said.library);
  }
  Expect(
      std::string(amd::kKeptAtTenBits) == "half4-bits" && std::string(amd::kKeptAtEightBits) == "rgba8",
      "the two formats' names are the store's");
  // Read only: this reader's own passes leave every path as it was. (The library's lease touches nothing
  // either; a listing after this reader alone says it of this reader.)
  const auto alone = Listing(game);
  (void)amd::KeptFrameFormat(game, eight);
  (void)amd::KeptFrameFormat(game, ten);
  Expect(Listing(game) == alone && before.size() == alone.size(), "reading a kept frame's format changes no path");
}

void TheStatesTheLibraryNames(const fs::path& root) {
  // No store, and no bundle of that name in a store.
  const fs::path empty = Game(root, "no-store");
  const std::string absent(64, 'b');
  // A game that has no state directory at all has no store either. The library names the directory it
  // could not open there; a launch that asks has read the game's settings from that very directory.
  Expect(
      Both(empty, absent).mine == "No retained rink-mask input store", "a game with no state directory has no store");
  fs::create_directories(empty / "_hockeymon");
  Said said = Both(empty, absent);
  Expect(said.mine == "No retained rink-mask input store", "a game without a store: " + said.mine);
  Expect(said.mine == said.library, "in the library's words: " + said.library);
  const fs::path game = Game(root, "states");
  const std::string id = Publish(game, "rgba8", "generation-states");
  said = Both(game, absent);
  Expect(said.mine == "Retained rink-mask input is missing", "a name the store does not have: " + said.mine);
  Expect(said.mine == said.library, "in the library's words: " + said.library);
  // A name that is no reference: too short, upper case, a path.
  for (const std::string& name : {std::string("abc"), std::string(64, 'A'), "../" + std::string(61, 'a')}) {
    said = Both(game, name);
    Expect(
        said.mine == "Invalid rink-mask input reference",
        "a name that is no reference (" + name.substr(0, 8) + "): " + said.mine);
    Expect(said.mine == said.library, "in the library's words: " + said.library);
  }
  // A manifest that is not the one the name was made from: another format written into it.
  const fs::path manifest = Bundle(game, id) / "manifest.yaml";
  const std::string text = Read(manifest);
  Expect(text.find("format: rgba8") != std::string::npos, "the manifest names its format in a line of its own");
  std::string other = text;
  other.replace(other.find("format: rgba8"), 13, "format: half4-bits");
  Write(manifest, other);
  said = Both(game, id);
  Expect(
      said.mine == "Rink-mask input manifest differs from its reference",
      "a manifest whose format was changed is not believed: " + said.mine);
  Expect(said.mine == said.library, "in the library's words: " + said.library);
  Write(manifest, text + " ");
  said = Both(game, id);
  Expect(
      said.mine == "Rink-mask input manifest differs from its reference", "a manifest with a byte more: " + said.mine);
  Write(manifest, text);
  Expect(Both(game, id).mine == "format rgba8", "the manifest put back reads again");
  // A payload of another length than the manifest says: a byte more, and none.
  const fs::path payload = Bundle(game, id) / "input.tiff";
  const std::string bytes = Read(payload);
  Write(payload, bytes + "x");
  said = Both(game, id);
  Expect(
      said.mine == "Retained rink-mask input size differs from its manifest",
      "a payload with a byte more: " + said.mine);
  Expect(said.mine == said.library, "in the library's words: " + said.library);
  Write(payload, "");
  Expect(Both(game, id).mine == "Retained rink-mask input size differs from its manifest", "a payload of no bytes");
  Write(payload, bytes);
  Expect(Both(game, id).mine == "format rgba8", "the payload put back reads again");
}

void WhatIsNotRead(const fs::path& root) {
  const fs::path game = Game(root, "payload");
  const std::string id = Publish(game, "half4-bits", "generation-payload");
  const fs::path payload = Bundle(game, id) / "input.tiff";
  // THE REACH THAT MOVES: a payload whose bytes changed under their length. The library's reader hashes the
  // payload and refuses it; this one reads no byte of it and answers the manifest's format. The configurator's
  // own load finds such a frame once the game is claimed.
  std::string bytes = Read(payload);
  bytes[bytes.size() / 2] = static_cast<char>(bytes[bytes.size() / 2] ^ 1);
  Write(payload, bytes);
  const Said said = Both(game, id);
  Expect(
      said.library == "Retained rink-mask input checksum mismatch",
      "the library's reader finds a changed payload: " + said.library);
  Expect(said.mine == "format half4-bits", "this reader does not: it reads the manifest alone: " + said.mine);
  // No byte of the payload is read: a payload that cannot be opened is told by its length all the same.
  fs::permissions(payload, fs::perms::none);
  const auto closed = amd::KeptFrameFormat(game, id);
  Expect(::geteuid() == 0 || (closed.ok() && *closed == "half4-bits"), "a payload that cannot be opened is not opened");
  fs::permissions(payload, fs::perms::owner_read | fs::perms::owner_write);
  // No link is followed: a payload, a manifest or a bundle that is a link to the real one is not the frame.
  const fs::path elsewhere = root / "elsewhere.tiff";
  fs::rename(payload, elsewhere);
  fs::create_symlink(elsewhere, payload);
  Expect(
      amd::KeptFrameFormat(game, id).status().message() == "Retained rink-mask input size differs from its manifest",
      "a payload that is a link is no payload of that length");
  fs::remove(payload);
  fs::rename(elsewhere, payload);
  const fs::path manifest = Bundle(game, id) / "manifest.yaml";
  const fs::path moved = root / "elsewhere.yaml";
  fs::rename(manifest, moved);
  fs::create_symlink(moved, manifest);
  Expect(!amd::KeptFrameFormat(game, id).ok(), "a manifest that is a link is not read");
  fs::remove(manifest);
  fs::rename(moved, manifest);
  const fs::path bundle = Bundle(game, id);
  const fs::path away = root / "elsewhere-bundle";
  fs::rename(bundle, away);
  fs::create_directory_symlink(away, bundle);
  Expect(
      amd::KeptFrameFormat(game, id).status().message() == "Retained rink-mask input is missing",
      "a bundle that is a link is no bundle");
  fs::remove(bundle);
  fs::rename(away, bundle);
  Expect(amd::KeptFrameFormat(game, id).ok(), "the bundle put back reads again");
  // A manifest the store would not have written. Edited in its place, under the bundle's old name, the name
  // refuses it before any field is read; under a name that is its own SHA-256, the bundle renamed as a store
  // that had written it would hold it, the name vouches for the text and the fields answer: another version
  // and a format the store does not know, by both readers in the library's words; a manifest with no format;
  // a length of nought; and no payload beside the manifest, which this reader says in a sentence of its own
  // (the library's ends in the system's words for the file).
  const std::string text = Read(manifest);
  const auto edited_as = [&](const std::string& from, const std::string& to) {
    std::string edited = text;
    if (edited.find(from) == std::string::npos) {
      Expect(false, "the manifest holds `" + from + "`");
      return edited;
    }
    edited.replace(edited.find(from), from.size(), to);
    return edited;
  };
  // The bundle with `edited` for its manifest, under the edited text's own name. Returns that name.
  const auto under_its_own_name = [&](const std::string& edited) {
    Write(manifest, edited);
    const std::string name = NameOf(manifest);
    Expect(name.size() == 64 && name != id, "the edited manifest has a name of its own");
    fs::rename(Bundle(game, id), Bundle(game, name));
    return name;
  };
  const auto put_back = [&](const std::string& name) {
    fs::rename(Bundle(game, name), Bundle(game, id));
    Write(manifest, text);
  };
  for (const auto& [from, to, words] : std::vector<std::tuple<std::string, std::string, std::string>>{
           {"format: half4-bits", "format: rgb565", "Unsupported rink-mask input pixel format"},
           {"version: 1", "version: 2", "Unsupported rink-mask input version"}}) {
    const std::string edited = edited_as(from, to);
    Write(manifest, edited);
    Expect(
        amd::KeptFrameFormat(game, id).status().message() == "Rink-mask input manifest differs from its reference",
        "an edited manifest (" + to + ") under the bundle's old name is refused by its name");
    const std::string name = under_its_own_name(edited);
    const Said said = Both(game, name);
    Expect(said.mine == words, "an edited manifest (" + to + ") under its own name: " + said.mine);
    Expect(said.mine == said.library, "in the library's words: " + said.library);
    put_back(name);
  }
  {
    // No format at all: the manifest is no such YAML.
    const std::string name = under_its_own_name(edited_as("format: half4-bits\n", ""));
    const std::string said = std::string(amd::KeptFrameFormat(game, name).status().message());
    Expect(said.rfind("Invalid rink-mask input manifest: ", 0) == 0, "a manifest with no format: " + said);
    put_back(name);
  }
  {
    // A length of nought.
    const size_t at = text.find("payload:");
    const size_t bytes = at == std::string::npos ? at : text.find("bytes: ", at);
    Expect(bytes != std::string::npos, "the manifest names its payload's length");
    if (bytes != std::string::npos) {
      const size_t end = text.find('\n', bytes);
      const std::string name = under_its_own_name(text.substr(0, bytes) + "bytes: 0" + text.substr(end));
      const Said said = Both(game, name);
      Expect(said.mine == "Rink-mask input payload identity exceeds its limits", "a length of nought: " + said.mine);
      Expect(said.mine == said.library, "in the library's words: " + said.library);
      put_back(name);
    }
  }
  {
    // No payload beside the manifest.
    const fs::path aside = root / "aside.tiff";
    fs::rename(payload, aside);
    const std::string said = std::string(amd::KeptFrameFormat(game, id).status().message());
    Expect(
        said == "Cannot open retained rink-mask input: no payload beside its manifest",
        "no payload beside the manifest: " + said);
    const auto library = hm::stitching::InspectRinkMaskInput(game, id, kLimits);
    Expect(
        !library.ok() &&
            std::string(library.status().message()).rfind("Cannot open retained rink-mask input: ", 0) == 0,
        "the library's reader begins as this one does and ends in the system's words");
    fs::rename(aside, payload);
  }
  Expect(Both(game, id).mine == "format half4-bits", "the bundle put back reads again, by its own name");
}

} // namespace

int main() {
  char pattern[] = "/tmp/kept-frame-format-XXXXXX";
  const char* made = ::mkdtemp(pattern);
  if (!made) {
    std::cout << "FAILED: no directory for the test" << std::endl;
    return 1;
  }
  const fs::path root(made);
  TheTwoFormats(root);
  TheStatesTheLibraryNames(root);
  WhatIsNotRead(root);
  std::error_code ignored;
  fs::remove_all(root, ignored);
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
